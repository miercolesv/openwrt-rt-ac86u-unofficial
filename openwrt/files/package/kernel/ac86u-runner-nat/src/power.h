/* SPDX-License-Identifier: GPL-2.0 */
/*
 * Reading the power controller, with its answers checked.
 */
#include <linux/bits.h>
#include <linux/delay.h>
#include <linux/io.h>
#include <linux/module.h>
#include <linux/moduleparam.h>
#include <linux/of.h>
#include <linux/reset/bcm63xx_pmb.h>
#include <linux/stop_machine.h>

#define PMB_BASE	0x802800c0	/* bus 0, bus 1 follows 0x20 later */
#define PMB_BUSES	2
#define PMB_BUS_SIZE	0x20

#define CAPS		1
#define ZONE(n)		(16 + 4 * (n))

enum { NOT_READ = 1 };

static struct reading {
	const char *name;
	u8 bus, dev, word;
	u8 zones;		/* word 1 has to say this, or the device is not what we think */
	int err;
	u32 val;
} readings[] = {
	/* First what is known to run, to compare with */
	{ "cpu_pll_control",	0,  9,  4 },
	{ "cpu_pll_status",	0,  9, 15 },
	{ "gmac_caps",		1, 21, CAPS, 1 },
	{ "gmac_z0",		1, 21, ZONE(0) },
	/* Seen before through cpuclock */
	{ "runner_pll_control",	0,  8,  4 },
	{ "runner_pll_ndiv",	0,  8,  7 },
	{ "runner_pll_pdiv",	0,  8,  8 },
	{ "runner_pll_mdiv",	0,  8, 11 },
	{ "runner_pll_status",	0,  8, 15 },
	/* New */
	{ "runner_caps",	0,  3, CAPS, 2 },
	{ "runner_z0",		0,  3, ZONE(0) },
	{ "runner_z1",		0,  3, ZONE(1) },
	{ "runner_reset",	0,  3, 10 },
	{ "fpm_caps",		0,  4, CAPS, 1 },
	{ "fpm_z0",		0,  4, ZONE(0) },
};

static void __iomem *pmb;

/*
 * bpcm_rd() returns 0 as soon as the start bit is gone and does not look at the error bits then,
 * so an unanswered read would pass off the previous value as the answer. ASUS's ReadBPCMRegister()
 * tests the timeout bit at that point. So does this.
 */
static int read_one(struct reading *r)
{
	void __iomem *bus = pmb + r->bus * PMB_BUS_SIZE;
	u32 ctrl;
	int err;

	err = bpcm_rd(bus, r->dev, r->word * 4, &r->val);
	if (err)
		return err;
	ctrl = readl(bus + PMB_CTRL);
	if (ctrl & PMC_PMBM_TIMEOUT)
		return -ETIMEDOUT;
	if (ctrl & PMC_PMBM_SLAVE_ERR)
		return -EIO;
	return 0;
}

/* Stops at the first thing that is not as expected. At most 1 ms per register. */
static int read_all(void *unused)
{
	unsigned int i;

	for (i = 0; i < PMB_BUSES; i++)
		if (readl(pmb + i * PMB_BUS_SIZE + PMB_CTRL) & PMC_PMBM_START)
			return -EBUSY;

	for (i = 0; i < ARRAY_SIZE(readings); i++) {
		struct reading *r = &readings[i];

		r->err = read_one(r);
		if (r->err)
			return r->err;
		if (r->zones && (r->val & 0xff) != r->zones)
			return -EPROTO;
	}
	return 0;
}

static int result;

#define RUNNER_BASE	0x82200000
#define ZONE_STATES	(BIT(31) | BIT(30) | BIT(27) | BIT(26) | BIT(25))
#define ZONE_ON		(BIT(27) | BIT(26))	/* power good, on; not off, isolated or in reset */

static bool __maybe_unused runner_is_on(void)
{
	unsigned int i, on = 0;

	for (i = 0; i < ARRAY_SIZE(readings); i++) {
		const struct reading *r = &readings[i];

		if (!r->bus && r->dev == 3 && r->word >= ZONE(0) && !r->err &&
		    (r->val & ZONE_STATES) == ZONE_ON)
			on++;
	}
	return !result && on == 2;
}

/* The one reading, when the module is loaded */
static int power_read(void)
{
	unsigned int i;

	if (!of_machine_is_compatible("asus,rt-ac86u"))
		return -ENODEV;
	for (i = 0; i < ARRAY_SIZE(readings); i++)
		readings[i].err = NOT_READ;
	pmb = ioremap(PMB_BASE, PMB_BUSES * PMB_BUS_SIZE);
	if (!pmb)
		return -ENOMEM;
	result = stop_machine(read_all, NULL, NULL);
	iounmap(pmb);
	return 0;
}
