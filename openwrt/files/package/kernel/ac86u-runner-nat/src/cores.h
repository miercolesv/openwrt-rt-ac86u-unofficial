/* SPDX-License-Identifier: GPL-2.0 */
/* The cores of the packet engine, for the modules that start them. */
#include "power.h"
#include <linux/irqflags.h>
#include <linux/swab.h>

#define CONTROL(n)	(0x99000 + 0x1000 * (n))
#define MAIN_ENABLE	(BIT(24) | BIT(2))	/* main_en and main_cntxt_reb_en, which ASUS sets with it */
#define PICO_ENABLE	BIT(25)
#define CORES_RUN	(BIT(24) | BIT(25))
#define MAIN_STATUS	0xb0
#define PICO_STATUS	0x1b0
#define BRIDGE_ON	BIT(24)			/* bit 0, big endian like all of the engine */

#define PROGRAM_WORDS	8192
#define NOTHING		0xfc000000
#define JUMP(n)		(0x10000000 | (n))
#define LOOP_WORDS	64

static const struct core {
	const char *name;
	u32 program, control, status, enable;
	unsigned int loop;
} cores[] = {
	{ "main_0", 0x20000, CONTROL(0), MAIN_STATUS, MAIN_ENABLE, 0x100 },
	{ "pico_0", 0x30000, CONTROL(0), PICO_STATUS, PICO_ENABLE, 0x200 },
	{ "main_1", 0x60000, CONTROL(1), MAIN_STATUS, MAIN_ENABLE, 0x300 },
	{ "pico_1", 0x70000, CONTROL(1), PICO_STATUS, PICO_ENABLE, 0x400 },
};

static const u32 bridges[] = { 0xd2000, 0xd2400, 0xd2800, 0xd3c00 };

static u32 look(u32 offset, int *err)
{
	void __iomem *p = ioremap(RUNNER_BASE + offset, 4);
	u32 v;

	if (!p) {
		*err = -ENOMEM;
		return 0;
	}
	v = readl(p);
	iounmap(p);
	return v;
}

/* Stopped cores and closed bridges, or an error. Prints what it saw. */
static int may_start(char *buf, int *len)
{
	unsigned int n;
	int err = 0;
	u32 v;

	if (!runner_is_on())
		return -EPERM;
	for (n = 0; n < 2; n++) {
		v = look(CONTROL(n), &err);
		if (!err && v & CORES_RUN)
			err = -EBUSY;
		if (err)
			return err;
		*len += sysfs_emit_at(buf, *len, "control %u %08x\n", n, v);
	}
	for (n = 0; n < ARRAY_SIZE(bridges); n++) {
		v = look(bridges[n], &err);
		if (!err && v & BRIDGE_ON)
			err = -EXDEV;
		if (err)
			return err;
		*len += sysfs_emit_at(buf, *len, "bridge %05x %08x\n", bridges[n], v);
	}
	return 0;
}

#ifndef OWN_RUN
/*
 * Interrupts are off, so that nothing makes this longer than the delays below: "samples" times 3 us.
 * stopped[]: the control register and twice the position after the stop.
 */
static void run_core(void __iomem *regs, const struct core *c, u32 *seen, unsigned int samples, u32 *stopped)
{
	unsigned long flags;
	unsigned int i;
	u32 control;

	local_irq_save(flags);
	control = readl(regs);
	writel(control | c->enable, regs);
	for (i = 0; i < samples; i++) {
		udelay(3);
		seen[i] = readl(regs + c->status);
	}
	writel(control, regs);
	stopped[0] = readl(regs);
	udelay(10);
	stopped[1] = readl(regs + c->status);
	udelay(10);
	stopped[2] = readl(regs + c->status);
	local_irq_restore(flags);
}
#endif
