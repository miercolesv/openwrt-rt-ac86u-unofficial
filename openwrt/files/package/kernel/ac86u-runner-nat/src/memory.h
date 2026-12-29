/* SPDX-License-Identifier: GPL-2.0 */
/* Shared and private memory of the packet engine: keep it, see what a core changed, put it back. */
#include <linux/sched.h>
#include <linux/vmalloc.h>

static unsigned int max_changes = 24;	/* lines */

static const struct memory {
	u32 offset, size;
} memories[] = {
	{ 0x00000, 0x8000 }, { 0x10000, 0xc000 }, { 0x40000, 0x8000 }, { 0x50000, 0xc000 },
};

struct kept {
	void __iomem *mem[ARRAY_SIZE(memories)];
	u32 *old[ARRAY_SIZE(memories)];		/* to put back */
	u32 *is[ARRAY_SIZE(memories)];		/* as last seen */
};

static void memory_close(struct kept *k)
{
	unsigned int m;

	for (m = 0; m < ARRAY_SIZE(memories); m++) {
		if (k->mem[m])
			iounmap(k->mem[m]);
		vfree(k->old[m]);
		vfree(k->is[m]);
	}
}

static void memory_see(struct kept *k, u32 **into)
{
	unsigned int m;
	u32 i;

	for (m = 0; m < ARRAY_SIZE(memories); m++) {
		for (i = 0; i < memories[m].size; i += 4)
			into[m][i / 4] = readl(k->mem[m] + i);
		cond_resched();
	}
}

static int memory_open(struct kept *k)
{
	unsigned int m;

	memset(k, 0, sizeof(*k));
	for (m = 0; m < ARRAY_SIZE(memories); m++) {
		k->mem[m] = ioremap(RUNNER_BASE + memories[m].offset, memories[m].size);
		k->old[m] = vmalloc(memories[m].size);
		k->is[m] = vmalloc(memories[m].size);
		if (!k->mem[m] || !k->old[m] || !k->is[m]) {
			memory_close(k);
			return -ENOMEM;
		}
	}
	memory_see(k, k->old);
	return 0;
}

/* One word, big endian as a core sees it */
static void __iomem *memory_at(struct kept *k, u32 offset)
{
	unsigned int m;

	for (m = 0; m < ARRAY_SIZE(memories); m++)
		if (offset - memories[m].offset < memories[m].size)
			return k->mem[m] + offset - memories[m].offset;
	return NULL;
}

/* Returns the number of words that did not come back */
static unsigned int memory_restore(struct kept *k)
{
	unsigned int m, bad = 0;
	u32 i;

	for (m = 0; m < ARRAY_SIZE(memories); m++) {
		for (i = 0; i < memories[m].size; i += 4)
			if (readl(k->mem[m] + i) != k->old[m][i / 4])
				writel(k->old[m][i / 4], k->mem[m] + i);
		for (i = 0; i < memories[m].size; i += 4)
			bad += readl(k->mem[m] + i) != k->old[m][i / 4];
		cond_resched();
	}
	return bad;
}

/* Lists words that differ from the last time, and takes them over */
static int find_changes(char *buf, int len, const char *name, struct kept *k, unsigned int *count)
{
	unsigned int m, found = 0;
	u32 i, v;

	for (m = 0; m < ARRAY_SIZE(memories); m++) {
		for (i = 0; i < memories[m].size; i += 4) {
			v = readl(k->mem[m] + i);
			if (v == k->is[m][i / 4])
				continue;
			if (found++ < max_changes)
				len += sysfs_emit_at(buf, len, "%s wrote %05x %08x\n", name,
						     memories[m].offset + i, swab32(v));
			k->is[m][i / 4] = v;
		}
		cond_resched();
	}
	*count = found;
	return len;
}

static int __maybe_unused changes(char *buf, int len, const char *name, struct kept *k)
{
	unsigned int found;

	len = find_changes(buf, len, name, k, &found);
	return len + sysfs_emit_at(buf, len, "%s changed %u words\n", name, found);
}

