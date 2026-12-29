/* SPDX-License-Identifier: GPL-2.0 */
/* The packet buffer manager (FPM): power, set up. */

#define FPM_BASE	0x82c00000	/* fpm_resources in rdp_fpm.ko */
#define FPM_DEVICE	4

/* Zone control, names as in drivers/pmdomain/bcm/bcm-pmb.c */
#define DPG_CTL_EN	BIT(8)
#define PWR_DN_REQ	BIT(9)
#define PWR_UP_REQ	BIT(10)
#define MEM_PWR_CTL_EN	BIT(11)
#define BLK_RESET	BIT(12)
#define PWR_OFF_STATE	BIT(25)
#define PWR_ON_STATE	BIT(26)

#define CTL		0x00
#define  CTL_INIT	(BIT(4) | BIT(3))	/* pools 0 and 1, the hardware clears it */
#define  CTL_BUS_RESET	BIT(14)
#define  CTL_POOLS	(BIT(17) | BIT(16))
#define WEIGHTS		0x08
#define CHUNKS		0x40
#define  CHUNKS_MASK	0x07000000
#define  CHUNKS_256	0x01000000
#define TIMERS		0x120
#define TOKEN(n)	(0x200 + 8 * (n))	/* read: 2048, 1024, 512, 256 bytes. The first takes them back */
#define VALID		BIT(31)

static struct reading zone = { "fpm_z0", 0, FPM_DEVICE, ZONE(0) };
static u32 zone_was;

static bool is_on(u32 v)
{
	return (v & ZONE_STATES) == ZONE_ON;
}

static bool is_off(u32 v)
{
	return (v & PWR_OFF_STATE) && !(v & PWR_ON_STATE);
}

static int write_zone(u32 v)
{
	u32 ctrl;
	int err = bpcm_wr(pmb, FPM_DEVICE, ZONE(0) * 4, v);

	if (err)
		return err;
	/* As in read_one(): the errors are not looked at there */
	ctrl = readl(pmb + PMB_CTRL);
	return ctrl & PMC_PMBM_TIMEOUT ? -ETIMEDOUT : ctrl & PMC_PMBM_SLAVE_ERR ? -EIO : 0;
}

/* Nobody else talks to the power controller meanwhile. At most a few ms */
static int switch_zone(void *want_on)
{
	bool on = want_on;
	unsigned int i;
	int err;

	if (readl(pmb + PMB_CTRL) & PMC_PMBM_START)
		return -EBUSY;
	err = read_one(&zone);
	if (err)
		return err;
	zone_was = zone.val;
	if (on && !is_off(zone.val))
		return -EALREADY;
	err = write_zone(on ? (zone.val & ~PWR_DN_REQ) | DPG_CTL_EN | PWR_UP_REQ | MEM_PWR_CTL_EN | BLK_RESET :
			 (zone.val & ~PWR_UP_REQ) | PWR_DN_REQ);
	for (i = 0; !err && i < 1000; i++) {
		udelay(1);
		err = read_one(&zone);
		if (!err && (on ? is_on(zone.val) : is_off(zone.val)))
			return 0;
	}
	return err ?: -ETIME;
}

/* fpm_probe(): both lists of free buffers. The connection to the engine stays in reset. Returns ms, 100: not ready */
static unsigned int fpm_lists(void __iomem *fpm)
{
	unsigned int wait;

	writel(readl(fpm + CTL) | CTL_BUS_RESET, fpm + CTL);
	writel(readl(fpm + CTL) | BIT(4), fpm + CTL);
	writel(readl(fpm + CTL) | BIT(3), fpm + CTL);
	for (wait = 0; wait < 100 && readl(fpm + CTL) & CTL_INIT; wait++)
		msleep(1);
	return wait;
}

static void fpm_pools(void __iomem *fpm)
{
	writel(readl(fpm + CTL) | BIT(16), fpm + CTL);
	writel(readl(fpm + CTL) | BIT(17), fpm + CTL);
	writel((readl(fpm + CHUNKS) & ~CHUNKS_MASK) | CHUNKS_256, fpm + CHUNKS);
	writel(0x00f00208, fpm + TIMERS);
	writel(0x01010101, fpm + WEIGHTS);
}
