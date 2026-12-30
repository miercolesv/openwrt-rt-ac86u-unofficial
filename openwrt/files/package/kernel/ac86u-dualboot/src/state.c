// SPDX-License-Identifier: GPL-2.0
/*
 * Read-only checks of the two installations on an RT-AC86U.
 *
 *   state < DATA            0, 1 or 2 and its version: which installation the bootloader starts,
 *                           0 the newer one, 1 the older one, 2 the newer one once: the bootloader
 *                           itself turns this into 1 before it starts the system
 *   state boot < BOOT       number of the installation, and what it is: "016 openwrt", "016 damaged" (OpenWrt,
 *                           but not complete), "007 other", or "none empty"
 *   state kernel < BOOT     version of the Linux in this boot area, read from the packed kernel itself
 *   state root UBI          is it a complete UBI with a complete system in it?
 *   state same IMAGE MTD    does the flash hold this UBI image? Bad blocks are left out
 *   state other N 0|1       number for the other installation, so that N stays the one that starts
 *   state tag N BOOT FILE   gives the installation in this boot area the number N: writes the one block that
 *                           changes to FILE and prints which one it is. BOOT itself is not changed
 */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <mtd/mtd-user.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>

#define BLOCK 131072u
#define PAGE 2048u
#define LEB (BLOCK - 2 * PAGE)
#define BOOT_BLOCKS 80u		/* the bootloader leaves up to 9 MiB, and stops at the first UBI block */
#define MAX_LEBS 1024u

static unsigned char block[BLOCK], other[BLOCK];

static uint32_t le(const unsigned char *p)
{
	return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24;
}

static uint32_t be(const unsigned char *p)
{
	return (uint32_t)p[0] << 24 | p[1] << 16 | p[2] << 8 | p[3];
}

static uint32_t crc(uint32_t v, const unsigned char *p, size_t n)
{
	while (n--) {
		v ^= *p++;
		for (int j = 0; j < 8; ++j)
			v = (v >> 1) ^ ((v & 1) ? 0xedb88320u : 0);
	}
	return v;
}

/* 1 a node, 0 the end of the nodes in this block, -1 damaged */
static int node(unsigned i, uint32_t *n)
{
	const unsigned char *p = block + i;

	if (i + 12 > BLOCK || p[0] != 0x85 || p[1] != 0x19)
		return 0;
	*n = le(p + 4);
	return *n < 12 || *n > BLOCK - i || crc(0, p, 8) != le(p + 8) ? -1 : 1;
}

static int is(const unsigned char *p, uint32_t type)
{
	return (uint32_t)(p[2] | p[3] << 8) == type;
}

static int digits(const unsigned char *p)
{
	return p[0] >= '0' && p[0] <= '9' && p[1] >= '0' && p[1] <= '9' && p[2] >= '0' && p[2] <= '9';
}

static int name_ok(const unsigned char *p, uint32_t n)
{
	return n >= 40 && n >= 40u + p[28] && crc(0, p, 32) == le(p + 32) &&
	       crc(0, p + 40, p[28]) == le(p + 36);
}

static int boot(void)
{
	static const char *const names[] = { "1-openwrt", "94908.dtb", "vmlinux.lz" };
	struct { uint32_t ino, size, have; } file[4] = { { 0, 0, 0 } };
	struct { uint32_t ino, size, have; } part[16];
	unsigned parts = 0, blocks = 0;
	char tag[4] = "";
	int whole = 1;

	while (blocks < BOOT_BLOCKS && fread(block, 1, BLOCK, stdin) == BLOCK) {
		uint32_t n;
		int r;

		if (!memcmp(block, "UBI#", 4))
			break;
		blocks++;
		for (unsigned i = 0; (r = node(i, &n)) == 1; i += (n + 3) & ~3u) {
			const unsigned char *p = block + i;

			if (is(p, 0xe001)) {
				if (!name_ok(p, n)) {
					whole = 0;
					continue;
				}
				if (!le(p + 20) || le(p + 12) != 1)
					continue;
				if (p[28] == 10 && !memcmp(p + 40, "cferam.", 7) && digits(p + 47)) {
					/* Two of them: which one the bootloader takes is not known */
					if (*tag && memcmp(tag, p + 47, 3))
						return 1;
					if (*tag)
						whole = 0;
					memcpy(tag, p + 47, 3);
					file[3].ino = le(p + 20);
				}
				for (unsigned k = 0; k < 3; k++) {
					if (p[28] != strlen(names[k]) || memcmp(p + 40, names[k], p[28]))
						continue;
					if (file[k].ino)
						whole = 0;
					file[k].ino = le(p + 20);
				}
			} else if (is(p, 0xe002)) {
				unsigned k;

				if (n < 68 || le(p + 48) != n - 68 || crc(0, p, 60) != le(p + 64) ||
				    crc(0, p + 68, n - 68) != le(p + 60)) {
					whole = 0;
					continue;
				}
				for (k = 0; k < parts && part[k].ino != le(p + 12); k++)
					;
				if (k == parts) {
					if (parts == 16) {
						whole = 0;
						continue;
					}
					part[parts].ino = le(p + 12);
					part[parts++].have = 0;
				}
				part[k].size = le(p + 28);
				part[k].have += le(p + 52);
			}
		}
		if (r < 0)
			whole = 0;
	}
	if (blocks < 64 || ferror(stdin))
		return 1;
	/* An image writes each file once, from start to end. If a part is missing, writing was cut off */
	for (unsigned k = 0; k < 4; k++) {
		unsigned j;

		for (j = 0; j < parts && part[j].ino != file[k].ino; j++)
			;
		if (!file[k].ino || (j == parts ? k != 0 : part[j].size != part[j].have))
			whole = 0;
	}
	printf("%s %s\n", *tag ? tag : "none",
	       !*tag ? "empty" : !file[0].ino ? "other" : whole ? "openwrt" : "damaged");
	return 0;
}

/*
 * The kernel is packed with LZMA, and no other tool on the router can unpack that. Unpacks to "out" until the
 * text "Linux version " is there. See lzma-specification.txt in the LZMA SDK for the names and numbers.
 */
#define LITERALS 1846u
#define UNPACKED (64u << 20)
static uint16_t prob[LITERALS + (768u << 4)];
static unsigned char packed[BOOT_BLOCKS * BLOCK], out[UNPACKED];
static uint32_t in, in_end, range, code;

static unsigned bit(uint16_t *p)
{
	uint32_t bound;

	if (range < 1u << 24) {
		range <<= 8;
		code = code << 8 | (in < in_end ? packed[in] : 0);
		in++;
	}
	bound = (range >> 11) * *p;
	if (code < bound) {
		range = bound;
		*p += (2048 - *p) >> 5;
		return 0;
	}
	range -= bound;
	code -= bound;
	*p -= *p >> 5;
	return 1;
}

static unsigned tree(uint16_t *p, unsigned bits)
{
	unsigned m = 1;

	for (unsigned i = 0; i < bits; i++)
		m = m << 1 | bit(p + m);
	return m - (1u << bits);
}

static unsigned reverse(uint16_t *p, unsigned bits)
{
	unsigned m = 1, v = 0;

	for (unsigned i = 0; i < bits; i++) {
		unsigned b = bit(p + m);

		m = m << 1 | b;
		v |= b << i;
	}
	return v;
}

static unsigned length(uint16_t *p, unsigned pos)
{
	if (!bit(p))
		return 2 + tree(p + 2 + (pos << 3), 3);
	if (!bit(p + 1))
		return 10 + tree(p + 130 + (pos << 3), 3);
	return 18 + tree(p + 258, 8);
}

static int banner(uint32_t from, uint32_t to)
{
	static const char text[] = "Linux version ";
	const unsigned char *p = out + from, *end = out + to;

	while ((p = memmem(p, end - p, text, 14))) {
		size_t n = 0;

		p += 14;
		while (p + n < end && n < 40 && ((p[n] >= '0' && p[n] <= '9') || (p[n] >= 'a' && p[n] <= 'z') ||
		       (p[n] >= 'A' && p[n] <= 'Z') || (n && strchr(".-+_", p[n] ? p[n] : ' '))))
			n++;
		if (n && p[0] >= '0' && p[0] <= '9' && p + n < end && p[n] == ' ') {
			printf("%.*s\n", (int)n, (const char *)p);
			return 0;
		}
	}
	return 1;
}

static int unpack(uint32_t size)
{
	/* Where the tables start: match, rep, rep0, rep1, rep2, rep0long, slot, place, align, len, replen */
	uint16_t *match = prob, *rep = prob + 192, *g0 = prob + 204, *g1 = prob + 216, *g2 = prob + 228,
		 *longer = prob + 240, *slots = prob + 432, *place = prob + 688, *align = prob + 802,
		 *len1 = prob + 818, *len2 = prob + 1332, *literal = prob + LITERALS;
	uint32_t r0 = 0, r1 = 0, r2 = 0, r3 = 0, at = 0, seen = 0;
	unsigned st = 0, lc, lp, pb, d = packed[0];

	if (size < 18 || d >= 9 * 5 * 5)
		return 1;
	lc = d % 9;
	lp = d / 9 % 5;
	pb = d / 45;
	if (lc + lp > 4)
		return 1;
	for (size_t i = 0; i < sizeof(prob) / sizeof(*prob); i++)
		prob[i] = 1024;
	in = 18;
	in_end = size;
	range = ~0u;
	code = be(packed + 14);
	while (at < UNPACKED && in < in_end + 5) {
		unsigned pos = at & ((1u << pb) - 1), n, m;

		if (at - seen >= 65536) {
			if (!banner(seen > 64 ? seen - 64 : 0, at))
				return 0;
			seen = at;
		}
		if (!bit(match + (st << 4) + pos)) {
			uint16_t *p = literal + 768 * (((at & ((1u << lp) - 1)) << lc) +
				      ((at ? out[at - 1] : 0) >> (8 - lc)));

			m = 1;
			if (st >= 7) {
				unsigned old = out[at - r0 - 1];

				while (m < 256) {
					unsigned want = old >> 7 & 1, b = bit(p + ((1 + want) << 8) + m);

					old <<= 1;
					m = m << 1 | b;
					if (b != want)
						break;
				}
			}
			while (m < 256)
				m = m << 1 | bit(p + m);
			out[at++] = m;
			st = st < 4 ? 0 : st < 10 ? st - 3 : st - 6;
			continue;
		}
		if (bit(rep + st)) {
			if (!at)
				return 1;
			if (!bit(g0 + st)) {
				if (!bit(longer + (st << 4) + pos)) {
					st = st < 7 ? 9 : 11;
					if (r0 >= at)
						return 1;
					out[at] = out[at - r0 - 1];
					at++;
					continue;
				}
			} else {
				uint32_t t;

				if (!bit(g1 + st)) {
					t = r1;
				} else {
					if (!bit(g2 + st)) {
						t = r2;
					} else {
						t = r3;
						r3 = r2;
					}
					r2 = r1;
				}
				r1 = r0;
				r0 = t;
			}
			n = length(len2, pos);
			st = st < 7 ? 8 : 11;
		} else {
			unsigned s;

			r3 = r2;
			r2 = r1;
			r1 = r0;
			n = length(len1, pos);
			st = st < 7 ? 7 : 10;
			s = tree(slots + ((n < 6 ? n - 2 : 3) << 6), 6);
			r0 = s;
			if (s >= 4) {
				unsigned bits = (s >> 1) - 1;

				r0 = (2 | (s & 1)) << bits;
				if (s < 14) {
					r0 += reverse(place + r0 - s, bits);
				} else {
					uint32_t v = 0;

					for (unsigned i = 0; i < bits - 4; i++) {
						if (range < 1u << 24) {
							range <<= 8;
							code = code << 8 | (in < in_end ? packed[in] : 0);
							in++;
						}
						range >>= 1;
						v <<= 1;
						if (code >= range) {
							code -= range;
							v |= 1;
						}
					}
					r0 += (v << 4) + reverse(align, 4);
				}
			}
			if (r0 == ~0u)		/* the end mark */
				break;
		}
		if (r0 >= at || n > UNPACKED - at)
			return 1;
		for (; n; n--, at++)
			out[at] = out[at - r0 - 1];
	}
	return banner(seen > 64 ? seen - 64 : 0, at);
}

static int kernel(void)
{
	uint32_t ino = 0, size = 0;

	/* As mkfs.jffs2 writes it, the name of a file comes before its content */
	for (unsigned b = 0; b < BOOT_BLOCKS && fread(block, 1, BLOCK, stdin) == BLOCK && memcmp(block, "UBI#", 4); b++) {
		uint32_t n;

		for (unsigned i = 0; node(i, &n) == 1; i += (n + 3) & ~3u) {
			const unsigned char *p = block + i;

			if (is(p, 0xe001) && name_ok(p, n) && p[28] == 10 && !memcmp(p + 40, "vmlinux.lz", 10))
				ino = le(p + 20);
			if (!is(p, 0xe002) || n < 68 || !ino || le(p + 12) != ino)
				continue;
			/* not packed again by JFFS2, and one piece after the other */
			if (p[56] || le(p + 44) != size || le(p + 48) != n - 68 || n - 68 > sizeof(packed) - size)
				return 1;
			memcpy(packed + size, p + 68, n - 68);
			size += n - 68;
		}
	}
	if (size < 20)
		return 1;
	/* 20 bytes for the bootloader, then LZMA */
	memmove(packed, packed + 20, size - 20);
	return unpack(size - 20);
}

static uint64_t be64(const unsigned char *p)
{
	return (uint64_t)be(p) << 32 | be(p + 4);
}

/* 1 a good block, 0 the end, -1 cannot be read. Bad blocks are left out; in a file there are none */
static int next_block(int fd, loff_t *at, unsigned char *to, size_t n)
{
	ssize_t r;
	int bad;

	while ((bad = ioctl(fd, MEMGETBADBLOCK, at)) > 0)
		*at += BLOCK;
	if (bad < 0 && errno != EINVAL && errno != ENOTTY && errno != EOPNOTSUPP)
		return -1;
	r = pread(fd, to, n, *at);
	*at += BLOCK;
	return r == (ssize_t)n ? 1 : r ? -1 : 0;
}

static int root(const char *name)
{
	static unsigned char have[MAX_LEBS];
	uint32_t seq = 0, used = 0;
	uint64_t newest = 0;
	loff_t at = 0;
	int r, fd = open(name, O_RDONLY);

	if (fd < 0)
		return 1;
	while ((r = next_block(fd, &at, block, 2 * PAGE + 64))) {
		const unsigned char *v = block + PAGE, *d = v + PAGE;
		uint32_t s, lnum;

		if (r < 0 || memcmp(block, "UBI#", 4) || crc(~0u, block, 60) != be(block + 60))
			continue;
		if (block[4] != 1 || be(block + 16) != PAGE || be(block + 20) != 2 * PAGE)
			return 1;
		/* ubiformat gives all blocks one number. Two: it was cut off, and Linux refuses such a UBI */
		s = be(block + 24);
		if (seq && s && s != seq)
			return 1;
		if (s)
			seq = s;
		if (memcmp(v, "UBI!", 4) || crc(~0u, v, 60) != be(v + 60) || be(v + 8))
			continue;
		lnum = be(v + 12);
		if (lnum >= MAX_LEBS)
			return 1;
		have[lnum] = 1;
		if (!lnum && (!used || be64(v + 40) >= newest)) {
			if (memcmp(d, "hsqs", 4))
				return 1;
			newest = be64(v + 40);
			used = le(d + 40);
		}
	}
	if (!used || used > MAX_LEBS * LEB)
		return 1;
	for (unsigned i = 0; i < (used + LEB - 1) / LEB; i++)
		if (!have[i])
			return 1;
	return 0;
}

static int same(const char *image, const char *mtd)
{
	FILE *f = fopen(image, "rb");
	int fd = open(mtd, O_RDONLY);
	loff_t at = 0;
	int blocks = 0;

	if (!f || fd < 0)
		return 1;
	while (fread(block, 1, BLOCK, f) == BLOCK) {
		/* The first 64 bytes say how often the block was erased */
		if (next_block(fd, &at, other, BLOCK) != 1 || memcmp(other, "UBI#", 4) ||
		    memcmp(block + 64, other + 64, BLOCK - 64))
			return 1;
		blocks++;
	}
	return ferror(f) || !blocks;
}

/* Of 000 and 999 the bootloader takes 000 for the newer one, otherwise the larger number */
static int number(const char *running, const char *state)
{
	int n;

	if (strlen(running) != 3 || strspn(running, "0123456789") != 3 ||
	    (strcmp(state, "0") && strcmp(state, "1")))
		return 1;
	n = atoi(running) + (*state == '0' ? 999 : 1);
	printf("%03d\n", n % 1000);
	return 0;
}

/* The bootloader finds the number in the name of a file. The name has a checksum of its own */
static int retag(const char *tag, const char *from, const char *to)
{
	static unsigned char keep[BLOCK];
	FILE *f = fopen(from, "rb");
	int found = -1;

	if (!f || strlen(tag) != 3 || !digits((const unsigned char *)tag))
		return 1;
	for (unsigned b = 0; b < BOOT_BLOCKS && fread(block, 1, BLOCK, f) == BLOCK && memcmp(block, "UBI#", 4); b++) {
		uint32_t n;

		for (unsigned i = 0; node(i, &n) == 1; i += (n + 3) & ~3u) {
			unsigned char *p = block + i;
			uint32_t c;

			if (!is(p, 0xe001) || !name_ok(p, n) || p[28] != 10 || memcmp(p + 40, "cferam.", 7) ||
			    !digits(p + 47))
				continue;
			if (found >= 0)
				return 1;
			found = b;
			memcpy(p + 47, tag, 3);
			c = crc(0, p + 40, 10);
			for (int k = 0; k < 4; k++)
				p[36 + k] = c >> (8 * k);
		}
		if (found == (int)b)
			memcpy(keep, block, BLOCK);
	}
	if (ferror(f) || found < 0)
		return 1;
	f = fopen(to, "wb");
	if (!f || fwrite(keep, 1, BLOCK, f) != BLOCK || fclose(f))
		return 1;
	printf("%d\n", found);
	return 0;
}

static int state(void)
{
	uint32_t best = 0;
	int tie = 0, choice = 0;

	for (unsigned b = 0; b < 64; b++) {
		uint32_t n;
		int r;

		if (fread(block, 1, BLOCK, stdin) != BLOCK || !memcmp(block, "UBI#", 4))
			return 1;
		for (unsigned i = 0; (r = node(i, &n)) == 1; i += (n + 3) & ~3u) {
			const unsigned char *p = block + i;
			uint32_t v;

			if (!is(p, 0xe001) || n < 52 || p[28] != 12 ||
			    memcmp(p + 40, "boot_state_", 11) || !le(p + 20))
				continue;
			if (!name_ok(p, n) || le(p + 12) != 1 || p[51] < '0' || p[51] > '2')
				return 1;
			v = le(p + 16);
			if (v == best)
				tie = 1;
			if (v > best) {
				best = v;
				choice = p[51];
				tie = 0;
			}
		}
		if (r < 0)
			return 1;
	}
	if (!best || tie || getchar() != EOF || ferror(stdin))
		return 1;
	printf("%c %u\n", choice, best);
	return 0;
}

int main(int argc, char **argv)
{
	if (argc == 1)
		return state();
	if (argc == 2 && !strcmp(argv[1], "boot"))
		return boot();
	if (argc == 2 && !strcmp(argv[1], "kernel"))
		return kernel();
	if (argc == 3 && !strcmp(argv[1], "root"))
		return root(argv[2]);
	if (argc == 4 && !strcmp(argv[1], "same"))
		return same(argv[2], argv[3]);
	if (argc == 4 && !strcmp(argv[1], "other"))
		return number(argv[2], argv[3]);
	if (argc == 5 && !strcmp(argv[1], "tag"))
		return retag(argv[2], argv[3], argv[4]);
	return 1;
}
