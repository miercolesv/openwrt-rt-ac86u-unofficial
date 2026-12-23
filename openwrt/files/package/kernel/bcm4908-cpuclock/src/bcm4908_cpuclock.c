// SPDX-License-Identifier: GPL-2.0
/*
 * CPU clock of the Broadcom BCM4906 and BCM4908
 *
 *   cat /sys/module/bcm4908_cpuclock/parameters/info	what the hardware runs, read-only
 *   echo N > .../parameters/probe; cat .../probe	one experiment, undone at once:
 *	1 PLL bypass	2 take over multiplier and divider with the same values	3 25 MHz faster and back
 *   echo 1900 > .../parameters/mhz			1800 to 2300; only after 3 has worked
 *   echo 125,100 > .../parameters/margin		voltage margin in mV, slow and fast
 *
 * Nothing is stored: a restart brings back 1800 MHz.
 *
 * The CPU's PLL is device 9 on bus 0 of the power controller (PMB_ADDR_B53PLL). Register names and
 * bits are those of Broadcom's own GPL header for its trusted firmware (BPCM.h, pmc_addr_4908.h).
 * Clock = 50 MHz * multiplier / divider / output divider = 50 * 72 / 1 / 2.
 *
 *  - The chip starts this PLL by itself, from values wired into it. The registers only count once
 *    ndiv_override and ndiv_pdiv_override are set. They are set with the present values first, so
 *    that taking over changes nothing.
 *  - The PLL is never stopped or reset: two more of its outputs are in use, and the router hangs
 *    without them (tried). They rise with the CPU: 514 and 1200 MHz at 1800.
 *  - While the multiplier changes, the CPU runs from a fixed 400 MHz clock. byp_wait does that, as in
 *    the stock kernel before it restarts the board and in the bootloader's "cpufreq 400".
 *  - Command 0x22 of the power controller's firmware (cmdCloseAVS) sets the margin above the voltage it
 *    finds necessary. Refused on the RT-AC86U: its bootloader leaves this voltage control off.
 */
#include <linux/delay.h>
#include <linux/io.h>
#include <linux/iopoll.h>
#include <linux/module.h>
#include <linux/moduleparam.h>
#include <linux/mutex.h>
#include <linux/of.h>
#include <linux/reset/bcm63xx_pmb.h>
#include <linux/stop_machine.h>
#include <linux/timex.h>

#define PMB_BASE		0x802800c0	/* bus 0 */
#define PMC_BASE		0x80200000
#define BIU_BASE		0x81062000
#define OTP_BASE		0xff802600

#define PLL_DEV			9
#define RDP_PLL_DEV		8	/* packet engine, only shown */
#define PLL_RESETS		(4 * 4)
#define  PLL_BYP_WAIT		BIT(20)
#define  PLL_RESETS_BOOT	0x20000014	/* as the chip starts it */
#define PLL_NDIV		(7 * 4)
#define  PLL_NDIV_MASK		0x3ff
#define  PLL_NDIV_OVERRIDE	BIT(31)
#define PLL_PDIV		(8 * 4)
#define  PLL_PDIV_MASK		0x7
#define  PLL_PDIV_OVERRIDE	BIT(31)
#define PLL_CH01		(11 * 4)
#define  PLL_MDIV0_MASK		0xff
#define PLL_STAT		(15 * 4)
#define  PLL_LOCK		BIT(31)

#define BIU_CLOCK		0x90
#define  BIU_CLOCK_MASK		0xf1f
#define  BIU_CLOCK_PLL		0x100

#define PMC_STATUS		0x1820
#define  PMC_REPLY		BIT(1)
#define PMC_SEND		0x1c00
#define PMC_RECV		0x1c10
#define  PMC_CMD_CLOSE_AVS	0x22
#define  PMC_CMD_GET_PVT	0x15
#define OTP_PMC_RUNS		BIT(11)

#define REF_MHZ			50
#define MIN_MHZ			1800
#define MAX_MHZ			2300

static void __iomem *pmb, *pmc, *biu, *otp;
static DEFINE_MUTEX(lock);
static u8 pmc_seq = 0x80;

struct pll {
	u32 resets, ndiv, pdiv, ch01, stat, biu;
};

static int pll_read(struct pll *p)
{
	int err;

	err = bpcm_rd(pmb, PLL_DEV, PLL_RESETS, &p->resets);
	err = err ?: bpcm_rd(pmb, PLL_DEV, PLL_NDIV, &p->ndiv);
	err = err ?: bpcm_rd(pmb, PLL_DEV, PLL_PDIV, &p->pdiv);
	err = err ?: bpcm_rd(pmb, PLL_DEV, PLL_CH01, &p->ch01);
	err = err ?: bpcm_rd(pmb, PLL_DEV, PLL_STAT, &p->stat);
	p->biu = readl(biu + BIU_CLOCK);
	return err;
}

static unsigned int pll_mhz(const struct pll *p)
{
	unsigned int div = (p->pdiv & PLL_PDIV_MASK) * (p->ch01 & PLL_MDIV0_MASK);

	return div ? REF_MHZ * (p->ndiv & PLL_NDIV_MASK) / div : 0;
}

/* 200 dependent additions take 200 cycles */
static unsigned int measure(unsigned long rounds)
{
	u64 best = U64_MAX, t0, t1;
	int i;

	for (i = 0; i < 3; i++) {
		unsigned long n = rounds, x = 0;

		preempt_disable();
		t0 = get_cycles();
		asm volatile("1:\n"
			     ".rept 200\n"
			     "add %0, %0, #1\n"
			     ".endr\n"
			     "subs %1, %1, #1\n"
			     "b.ne 1b\n" : "+r" (x), "+r" (n) : : "cc");
		t1 = get_cycles();
		preempt_enable();
		best = min(best, t1 - t0);
	}
	/* arch_timer_get_cntfrq() ticks per second */
	return best ? div64_u64((u64)rounds * arch_timer_get_cntfrq() / 5000, best) : 0;
}

static unsigned int measure_mhz(void)
{
	return measure(50000);
}

static bool near(unsigned int mhz, unsigned int want)
{
	return mhz * 100 >= want * 99 && mhz * 100 <= want * 101;
}

/* The registers mean what we think only if they explain the clock we have */
static int pll_check(struct pll *p)
{
	unsigned int calc, real;
	int err;

	err = pll_read(p);
	if (err)
		return err;
	calc = pll_mhz(p);
	real = measure_mhz();
	if ((p->biu & BIU_CLOCK_MASK) != BIU_CLOCK_PLL ||
	    p->resets != PLL_RESETS_BOOT || !(p->stat & PLL_LOCK) || !calc ||
	    !near(real, calc)) {
		pr_err("cpuclock: not touching this: resets %08x ndiv %08x pdiv %08x ch01 %08x stat %08x select %08x, calculated %u MHz, measured %u MHz\n",
		       p->resets, p->ndiv, p->pdiv, p->ch01, p->stat, p->biu,
		       calc, real);
		return -ENODEV;
	}
	return 0;
}

struct change {
	struct pll old;
	u32 ndiv, pdiv;		/* registers to end with */
	unsigned int away_mhz;	/* measured in bypass */
	int err;
};

static bool works;
static char report[256] = "no experiment yet\n";

/* Write the multiplier while the PLL runs and give it time to follow */
static int pll_move(u32 ndiv)
{
	u32 stat;
	int i, err;

	err = bpcm_wr(pmb, PLL_DEV, PLL_NDIV, ndiv);
	if (err)
		return err;
	udelay(300);
	/* Locked, and staying so */
	for (i = 0; i < 20; i++) {
		err = bpcm_rd(pmb, PLL_DEV, PLL_STAT, &stat);
		if (err)
			return err;
		if (!(stat & PLL_LOCK))
			return -ETIMEDOUT;
		udelay(10);
	}
	return 0;
}

static int pll_set(u32 ndiv, u32 pdiv, const struct pll *old)
{
	u32 held = old->ndiv | PLL_NDIV_OVERRIDE;
	int err;

	/* Take over with what the PLL runs now, move, and give back if asked to */
	err = pll_move(held);
	err = err ?: bpcm_wr(pmb, PLL_DEV, PLL_PDIV,
			     old->pdiv | PLL_PDIV_OVERRIDE);
	err = err ?: pll_move(held);
	if ((ndiv | PLL_NDIV_OVERRIDE) != held)
		err = err ?: pll_move(ndiv | PLL_NDIV_OVERRIDE);
	if (!(pdiv & PLL_PDIV_OVERRIDE)) {
		err = err ?: bpcm_wr(pmb, PLL_DEV, PLL_PDIV, pdiv);
		err = err ?: pll_move(ndiv);
	}
	return err;
}

/* One CPU does this, the other spins with interrupts off */
static int change_clock(void *data)
{
	struct change *c = data;
	bool lost = false;

	c->err = bpcm_wr(pmb, PLL_DEV, PLL_RESETS,
			 c->old.resets | PLL_BYP_WAIT);
	udelay(10);
	c->away_mhz = measure(500);
	/* Never move the PLL under a CPU that still runs from it */
	if (!c->err && c->away_mhz * 2 > pll_mhz(&c->old))
		c->err = -EPERM;

	if (!c->err && (c->ndiv != c->old.ndiv || c->pdiv != c->old.pdiv)) {
		c->err = pll_set(c->ndiv, c->pdiv, &c->old);
		if (c->err) {
			udelay(1000);
			lost = pll_move(c->old.ndiv) ||
			       bpcm_wr(pmb, PLL_DEV, PLL_PDIV, c->old.pdiv) ||
			       pll_move(c->old.ndiv);
		}
	}
	if (lost)
		return -EIO;	/* stay here: slow, but alive */

	if (bpcm_wr(pmb, PLL_DEV, PLL_RESETS, c->old.resets) &&
	    bpcm_wr(pmb, PLL_DEV, PLL_RESETS, c->old.resets))
		return -EIO;
	udelay(10);
	return 0;
}

static int run_change(struct change *c)
{
	int err = stop_machine(change_clock, c, NULL);

	if (err) {
		pr_err("cpuclock: the PLL does not come back, the CPU stays at 400 MHz. Restart the router.\n");
		return err;
	}
	return c->err;
}

static int probe(unsigned int step)
{
	struct change c = {};
	unsigned int real, want;
	struct pll p;
	int err;

	err = pll_check(&c.old);
	if (err)
		return err;
	c.ndiv = c.old.ndiv;
	c.pdiv = c.old.pdiv;
	if (step == 2 || step == 3)
		c.pdiv |= PLL_PDIV_OVERRIDE;
	if (step == 3)
		c.ndiv = (c.ndiv + 1) | PLL_NDIV_OVERRIDE;
	else if (step == 2)
		c.ndiv |= PLL_NDIV_OVERRIDE;
	else if (step != 1)
		return -EINVAL;

	err = run_change(&c);
	real = measure_mhz();
	pll_read(&p);
	want = pll_mhz(&p);
	snprintf(report, sizeof(report),
		 "%u MHz in bypass, %u MHz after; multiplier %08x -> %08x, divider %08x -> %08x, status %08x, error %d\n",
		 c.away_mhz, real, c.old.ndiv, p.ndiv, c.old.pdiv, p.pdiv,
		 p.stat, err);
	if (!err && step > 1) {
		struct change back = { .ndiv = c.old.ndiv, .pdiv = c.old.pdiv };

		back.old = p;
		err = run_change(&back);
		if (!err && !near(real, want))
			err = -EOPNOTSUPP;
		if (!err && step == 3)
			works = true;
	}
	return err;
}

static int set_mhz(unsigned int mhz)
{
	unsigned int div, target, m, now, want;
	struct change c;
	int err;

	if (mhz < MIN_MHZ || mhz > MAX_MHZ)
		return -ERANGE;
	do {
		memset(&c, 0, sizeof(c));
		err = pll_check(&c.old);
		if (err)
			return err;
		div = (c.old.pdiv & PLL_PDIV_MASK) * (c.old.ch01 & PLL_MDIV0_MASK);
		target = mhz * div / REF_MHZ;
		if (target * REF_MHZ != mhz * div || target > PLL_NDIV_MASK) {
			pr_err("cpuclock: %u MHz is not possible, the step is %u MHz\n",
			       mhz, REF_MHZ / div ?: 1);
			return -EINVAL;
		}
		m = c.old.ndiv & PLL_NDIV_MASK;
		if (m == target)
			break;
		if (!works) {
			pr_err("cpuclock: experiment 3 has not worked yet\n");
			return -EPERM;
		}
		m = m < target ? m + 1 : m - 1;
		want = REF_MHZ * m / div;
		c.ndiv = (c.old.ndiv & ~PLL_NDIV_MASK) | m | PLL_NDIV_OVERRIDE;
		c.pdiv = c.old.pdiv | PLL_PDIV_OVERRIDE;
		err = run_change(&c);
		now = measure_mhz();
		if (err || !near(now, want)) {
			pr_err("cpuclock: wanted %u MHz, error %d, runs at %u MHz\n",
			       want, err, now);
			return err ?: -EIO;
		}
	} while (m != target);
	pr_info("cpuclock: set %u MHz, measured %u MHz\n", mhz, measure_mhz());
	return 0;
}

/* A question to the power controller's own firmware, as SendAndWait() in the stock kernel */
static int pmc_ask(u8 cmd, u32 a, u32 b, u32 *answer)
{
	u32 w[4], status;
	int i, err;

	if (!(readl(otp) & OTP_PMC_RUNS))
		return -ENODEV;
	/* Answers nobody fetched */
	for (i = 0; i < 16 && (readl(pmc + PMC_STATUS) & PMC_REPLY); i++) {
		readl(pmc + PMC_RECV);
		readl(pmc + PMC_RECV + 4);
		readl(pmc + PMC_RECV + 8);
		readl(pmc + PMC_RECV + 12);
	}
	pmc_seq++;
	writel(cmd | pmc_seq << 16, pmc + PMC_SEND);
	writel(0, pmc + PMC_SEND + 4);
	writel(a, pmc + PMC_SEND + 8);
	writel(b, pmc + PMC_SEND + 12);
	/* Setting the margin takes long, the vendor waits up to 400 ms */
	err = readl_poll_timeout(pmc + PMC_STATUS, status, status & PMC_REPLY,
				 cmd == PMC_CMD_CLOSE_AVS ? 1000 : 10, 400000);
	if (err)
		return err;
	for (i = 0; i < 4; i++)
		w[i] = readl(pmc + PMC_RECV + 4 * i);
	if ((w[0] >> 16 & 0xff) != pmc_seq)
		return -EPROTO;
	if (w[0] >> 8 & 0xff) {
		pr_err("cpuclock: the power controller refuses command %02x, error %u\n",
		       cmd, w[0] >> 8 & 0xff);
		return -EIO;
	}
	if (answer)
		*answer = w[2];
	return 0;
}

static int mhz_set(const char *val, const struct kernel_param *kp)
{
	unsigned int mhz;
	int err = kstrtouint(val, 0, &mhz);

	if (err)
		return err;
	mutex_lock(&lock);
	err = pmb ? set_mhz(mhz) : -EINVAL;	/* not while loading */
	mutex_unlock(&lock);
	return err;
}

static int mhz_get(char *buf, const struct kernel_param *kp)
{
	return sysfs_emit(buf, "%u\n", measure_mhz());
}

static int margin_set(const char *val, const struct kernel_param *kp)
{
	unsigned int slow, fast;
	int err;

	if (sscanf(val, "%u,%u", &slow, &fast) != 2)
		return -EINVAL;
	/* The bootloader uses 95 and 70, the stock kernel down to 80 and 55 */
	if (slow < 80 || slow > 170 || fast < 55 || fast > 145)
		return -ERANGE;
	mutex_lock(&lock);
	err = pmb ? pmc_ask(PMC_CMD_CLOSE_AVS, slow, fast, NULL) : -EINVAL;
	mutex_unlock(&lock);
	if (!err)
		pr_info("cpuclock: voltage margin %u and %u mV\n", slow, fast);
	return err;
}

static int info_get(char *buf, const struct kernel_param *kp)
{
	static const char * const name[] = {
		"", "0.85 V (0)", "0.85 V (1)", "core supply", "1.0 V"
	};
	struct pll p = {};
	int err, i, n;
	u32 v;

	mutex_lock(&lock);
	err = pll_read(&p);
	n = sysfs_emit(buf, "calculated %u MHz, measured %u MHz\nresets %08x ndiv %08x pdiv %08x ch01 %08x stat %08x select %08x error %d\n",
		       pll_mhz(&p), measure_mhz(), p.resets, p.ndiv, p.pdiv,
		       p.ch01, p.stat, p.biu, err);
	/* All registers of the PLL: more outputs may be in use */
	for (i = 0; i < 32; i++) {
		if (i % 16 == 0)
			n += sysfs_emit_at(buf, n, "%s PLL:\n", i ? "packet engine" : "CPU");
		err = bpcm_rd(pmb, i < 16 ? PLL_DEV : RDP_PLL_DEV, 4 * (i % 16), &v);
		n += sysfs_emit_at(buf, n, "%s%08x", i % 8 ? " " : "", err ? ~0 : v);
		n += sysfs_emit_at(buf, n, "%s", i % 8 == 7 ? "\n" : "");
	}
	/* Names from pmc_drv.h; the scale is the one pvtmon_show() uses */
	for (i = 1; i < 5; i++) {
		err = pmc_ask(PMC_CMD_GET_PVT, i, 0, &v);
		if (err)
			n += sysfs_emit_at(buf, n, "%s: error %d\n", name[i], err);
		else
			n += sysfs_emit_at(buf, n, "%s: %u mV\n", name[i],
					   (v & 0xffff) * 8800 / (i < 3 ? 10240 : 7168));
	}
	mutex_unlock(&lock);
	return n;
}

static int probe_set(const char *val, const struct kernel_param *kp)
{
	unsigned int step;
	int err = kstrtouint(val, 0, &step);

	if (err)
		return err;
	mutex_lock(&lock);
	err = pmb ? probe(step) : -EINVAL;
	mutex_unlock(&lock);
	return err;
}

static int probe_get(char *buf, const struct kernel_param *kp)
{
	return sysfs_emit(buf, "%s", report);
}

static const struct kernel_param_ops probe_ops = { .set = probe_set, .get = probe_get };
static const struct kernel_param_ops mhz_ops = { .set = mhz_set, .get = mhz_get };
static const struct kernel_param_ops margin_ops = { .set = margin_set };
static const struct kernel_param_ops info_ops = { .get = info_get };
module_param_cb(mhz, &mhz_ops, NULL, 0600);
module_param_cb(margin, &margin_ops, NULL, 0200);
module_param_cb(probe, &probe_ops, NULL, 0600);
module_param_cb(info, &info_ops, NULL, 0400);

static int __init cpuclock_init(void)
{
	if (!of_machine_is_compatible("brcm,bcm4906") &&
	    !of_machine_is_compatible("brcm,bcm4908"))
		return -ENODEV;
	biu = ioremap(BIU_BASE, 0x100);
	pmc = ioremap(PMC_BASE, 0x2000);
	otp = ioremap(OTP_BASE, 4);
	pmb = ioremap(PMB_BASE, 0x20);
	if (biu && pmc && otp && pmb)
		return 0;
	if (biu)
		iounmap(biu);
	if (pmc)
		iounmap(pmc);
	if (otp)
		iounmap(otp);
	if (pmb)
		iounmap(pmb);
	return -ENOMEM;
}

static void __exit cpuclock_exit(void)
{
	iounmap(pmb);
	iounmap(otp);
	iounmap(pmc);
	iounmap(biu);
}

module_init(cpuclock_init);
module_exit(cpuclock_exit);
MODULE_DESCRIPTION("CPU clock of the Broadcom BCM4906/BCM4908");
MODULE_LICENSE("GPL");
