/* SPDX-License-Identifier: GPL-2.0 */
/* A row of 4 MiB pieces of RAM from the running system. */
#include <linux/gfp.h>
#include <linux/mm.h>
#include <linux/sort.h>

#define ORDER		10			/* 4 MiB */
#define PIECE		(PAGE_SIZE << ORDER)
#define NEEDED		12
#define MOST		128			/* 512 MiB */
#define LEAVE		(128UL << (20 - PAGE_SHIFT))	/* pages: 128 MiB stay available */

static struct page *pieces[MOST];

struct row {
	unsigned int taken, rows, longest, first;
};

static int by_number(const void *a, const void *b)
{
	unsigned long x = page_to_pfn(*(struct page **)a), y = page_to_pfn(*(struct page **)b);

	return x < y ? -1 : x > y;
}

/* Takes as many pieces as leave enough for everything else, and finds the longest row */
static struct row take_pieces(void)
{
	struct row r = {};
	unsigned int n, i, row = 0;

	for (n = 0; n < MOST && si_mem_available() > (long)(LEAVE + (1UL << ORDER)); n++) {
		/* Not by pushing others out of memory */
		pieces[n] = alloc_pages(GFP_KERNEL | __GFP_NORETRY | __GFP_NOWARN, ORDER);
		if (!pieces[n])
			break;
		cond_resched();
	}
	sort(pieces, n, sizeof(pieces[0]), by_number, NULL);
	for (i = 0; i < n; i++) {
		row = i && page_to_pfn(pieces[i]) == page_to_pfn(pieces[i - 1]) + (1UL << ORDER) ? row + 1 : 1;
		if (row == 1)
			r.rows++;
		if (row > r.longest) {
			r.longest = row;
			r.first = i + 1 - row;
		}
	}
	r.taken = n;
	return r;
}

static void give_back(unsigned int from, unsigned int to)
{
	for (; from < to; from++)
		__free_pages(pieces[from], ORDER);
}
