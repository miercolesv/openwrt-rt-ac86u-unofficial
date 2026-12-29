/* SPDX-License-Identifier: GPL-2.0 */
/* For the modules whose programs copy between RAM and the engine: a program and registers for every thread, the bridges
 * as ASUS's driver sets them, a page of RAM. A module defines make_program(), which
 * fills program[], and registers(), or NO_PROGRAM_OF_OWN. */
#include <linux/dma-mapping.h>
#include <linux/platform_device.h>

#define ASLEEP		BIT(21)
#define CONTEXTS	0x8000		/* behind the program */
#define ENTRY_WORD	10
#define WAKEUP		4		/* in the control block */
#define WAKE_PICO	0x20
#define THREADS		32		/* 16 on pico cores */
#define THREAD		1
#define PATIENCE	200		/* microseconds */
#define LOOKS		4
#define LOG		0x9000		/* private: 8 words per thread */
#define NAME(t)		(0xc0de0000 | (t))
#define NUMBER		20		/* registers of every thread: its NAME, its log */
#define LOG_AT		21

#define STORE_BASE(r, b, o)	(0x2a000006 | (r) << 20 | (b) << 14 | (o) / 2 << 4)
#define STORE_CORE(r, a)	(0xc2000002 | (r) << 14 | (a) << 4)
#define SLEEP(n)		(0x18000007 | (n) << 6)
#define SLEEP_START		0x18000000
#define UPPER(r, v)		(0xbc000008 | (r) << 20 | (v) << 4)	/* 16 bits into half a register */
#define LOWER(r, v)		(0xbc000000 | (r) << 20 | (v) << 4)

/* As Linux writes them, the engine is big endian */
static const u32 settings[ARRAY_SIZE(bridges)][2] = {
	{ 0x90010000, 0x00060601 }, { 0x90010000, 0x000f0d01 }, { 0x90010000, 0x000e0e01 }, { 0x90010000, 0x00090901 },
};

static bool is_pico(unsigned int core)
{
	return core & 1;
}

static unsigned int threads(unsigned int core)
{
	return is_pico(core) ? THREADS / 2 : THREADS;
}

static u32 pattern(unsigned int word)
{
	return (word + 1) * 0x9e3779b1;
}

static int bridges_switch(char *buf, int len, bool on, u32 (*old)[3])
{
	void __iomem *p[ARRAY_SIZE(bridges)];
	unsigned int n, i;

	for (n = 0; n < ARRAY_SIZE(bridges); n++) {
		p[n] = ioremap(RUNNER_BASE + bridges[n], 0x10);
		if (!p[n]) {
			while (n--)
				iounmap(p[n]);
			return -ENOMEM;
		}
	}
	if (on) {
		for (n = 0; n < ARRAY_SIZE(bridges); n++)
			for (i = 0; i < 3; i++)
				old[n][i] = readl(p[n] + (i == 2 ? 0xc : i * 4));
		for (n = 0; n < ARRAY_SIZE(bridges); n++) {
			writel(swab32(settings[n][1]), p[n] + 0xc);
			writel(swab32(settings[n][0]), p[n] + 4);
		}
		for (n = 0; n < ARRAY_SIZE(bridges); n++)
			writel(BRIDGE_ON, p[n]);
	} else {
		for (n = 0; n < ARRAY_SIZE(bridges); n++)
			writel(old[n][0], p[n]);
		udelay(10);
		for (n = 0; n < ARRAY_SIZE(bridges); n++) {
			writel(old[n][1], p[n] + 4);
			writel(old[n][2], p[n] + 0xc);
		}
	}
	for (n = 0; n < ARRAY_SIZE(bridges); n++) {
		len += sysfs_emit_at(buf, len, "bridge %05x %s", bridges[n], on ? "was" : "off");
		if (on)
			len += sysfs_emit_at(buf, len, " %08x %08x %08x is", old[n][0], old[n][1], old[n][2]);
		len += sysfs_emit_at(buf, len, " %08x %08x %08x\n", readl(p[n]), readl(p[n] + 4), readl(p[n] + 0xc));
		iounmap(p[n]);
	}
	return len;
}

/* May the engine start, and did no core run since the last start of the router? Threads that wait for something from
 * an earlier test would go on in the new one. 0: yes, else what to return */
static int fresh(char *buf, int *len)
{
	unsigned int n;
	int err = may_start(buf, len);

	if (err == -EXDEV)
		return *len + sysfs_emit_at(buf, *len, "refused: a bridge to the system bus is on\n");
	if (err)
		return err;
	for (n = 0; n < ARRAY_SIZE(cores); n++) {
		u32 is = swab32(look(cores[n].control + cores[n].status, &err));

		if (err)
			return err;
		*len += sysfs_emit_at(buf, *len, "%s waits at %04x%s\n", cores[n].name, is & 0x1fff, is & ASLEEP ? " asleep" : "");
		if (is & (0x1fff | ASLEEP))
			return *len + sysfs_emit_at(buf, *len, "refused: %s ran before, restart the router first\n",
						    cores[n].name);
	}
	return 0;
}

/* What gets the memory for the engine */
static struct platform_device *pdev;

static int device_open(const char *name)
{
	int err = power_read();

	if (err)
		return err;
	pdev = platform_device_register_simple(name, -1, NULL, 0);
	if (IS_ERR(pdev))
		return PTR_ERR(pdev);
	err = dma_coerce_mask_and_coherent(&pdev->dev, DMA_BIT_MASK(32));
	if (err)
		platform_device_unregister(pdev);
	return err;
}

#ifndef NO_PROGRAM_OF_OWN
static u32 private_offset(unsigned int core, u32 address)
{
	return (core < 2 ? 0x10000 : 0x50000) + address;
}

/* Pico 0 first: its program has the most uses of the copy instruction */
static const u8 order[] = { 1, 0, 3, 2 };

/* Where a copy to or from shared memory goes: to that of the own Runner. Seen for 7000 on all four cores, bit 15 is taken
 * to make no difference: ASUS's programs for Runner 1 use e100. Loads and stores are different, there 0 is Runner 0 and
 * 8000 is Runner 1 for all cores */
static u32 shared_offset(unsigned int core, u32 address)
{
	return (core < 2 ? 0 : 0x40000) + (address & 0x7fff);
}

static u32 program[PROGRAM_WORDS];

static unsigned int put_log(unsigned int i, unsigned int r, unsigned int n)
{
	program[i] = STORE_BASE(r, LOG_AT, n * 4);
	return i + 1;
}

static void make_program(unsigned int core, u32 page);
/* The words of the context of thread t. Word n of the 24 registers is at word_of(n) */
static void registers(unsigned int core, unsigned int t, u32 page, u32 *context);

/* A constant into a register */
static unsigned int constant(unsigned int i, unsigned int r, u32 value)
{
	program[i] = UPPER(r, value >> 16);
	program[i + 1] = LOWER(r, value & 0xffff);
	return i + 2;
}

#define START_END	6	/* The start routine goes on here: valid addresses in all registers, end_start() */
/* A thread that waits for a copy right after it was woken can lose the core to thread 0, which then has the registers that
 * the start routine left */
static void end_start(unsigned int i)
{
	i = constant(i, NUMBER, NAME(0));
	i = constant(i, LOG_AT, LOG);
	program[i] = SLEEP_START;
}

/* As in ASUS's start routines, words 9 to e: core registers 120 and 130. Everything else leads back to word 0 */
static void begin_program(unsigned int entry, unsigned int part)
{
	unsigned int i;

	for (i = 0; i < PROGRAM_WORDS; i++)
		program[i] = i % 256 == 128 && (i < entry || i >= entry + part) ? JUMP(0) : NOTHING;
	program[0] = STORE_CORE(0, 0x120);
	program[1] = STORE_CORE(0, 0x130);
	program[2] = 0xbc801000;		/* register 8 = 00010100 */
	program[3] = 0xbc800018;
	program[4] = STORE_CORE(8, 0x120);
	program[5] = STORE_CORE(8, 0x130);
	program[entry - 3] = JUMP(0);
}

/* Which context word a register is: every fourth word is none */
static unsigned int word_of(unsigned int r)
{
	return r - 8 + (r - 8) / 3;
}

static int load(unsigned int core, u32 page)
{
	void __iomem *p = ioremap(RUNNER_BASE + cores[core].program, PROGRAM_WORDS * 4 + 0x1000);
	unsigned int i, t;
	int err = 0;

	if (!p)
		return -ENOMEM;
	make_program(core, page);
	for (i = 0; i < PROGRAM_WORDS; i++)
		writel(swab32(program[i]), p + i * 4);
	for (i = 0; i < PROGRAM_WORDS; i++)
		if (readl(p + i * 4) != swab32(program[i]))
			err = -EIO;
	for (t = 0; t < threads(core); t++) {
		u32 context[32] = {};

		registers(core, t, page, context);
		/* Writing every fourth word damages its neighbours */
		for (i = 0; i < 32; i++)
			if (i % 4 != 3)
				writel(swab32(context[i]), p + CONTEXTS + (t * 32 + i) * 4);
	}
	iounmap(p);
	return err;
}

/* Interrupts are off, at most about PATIENCE. Returns the microseconds, PATIENCE: thread 1 did not come to its end */
static unsigned int run(void __iomem *regs, unsigned int core, void __iomem *last, u32 *seen)
{
	void __iomem *status = regs + cores[core].status;
	unsigned long flags;
	unsigned int wait, i;
	u32 control;

	local_irq_save(flags);
	control = readl(regs);
	writel(control | cores[core].enable, regs);
	udelay(2);
	writel(swab32(THREAD | (is_pico(core) ? WAKE_PICO : 0)), regs + WAKEUP);
	for (wait = 0; wait < PATIENCE && swab32(readl(last)) != NAME(THREAD); wait++)
		udelay(1);
	for (i = 0; i < LOOKS; i++) {
		udelay(1);
		seen[i] = readl(status);
	}
	writel(control, regs);
	(void)readl(regs);
	udelay(10);
	local_irq_restore(flags);
	return wait;
}

/* The core begins with word 0 by itself. Its sleep may save what thread 0 has in its registers */
static int run_start(unsigned int core)
{
	void __iomem *regs = ioremap(RUNNER_BASE + cores[core].control, 0x200);
	unsigned long flags;
	u32 control;

	if (!regs)
		return -ENOMEM;
	local_irq_save(flags);
	control = readl(regs);
	writel(control | cores[core].enable, regs);
	udelay(5);
	writel(control, regs);
	(void)readl(regs);
	udelay(10);
	local_irq_restore(flags);
	iounmap(regs);
	return 0;
}
#endif
