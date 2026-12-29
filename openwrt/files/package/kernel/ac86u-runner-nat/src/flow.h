/* SPDX-License-Identifier: GPL-2.0 */
/*
 * Dynamic NATC flow encoding, checksum deltas, hardware cache command offsets (from rdpa.ko
 * result_regs_addr), and UDP/TCP test frames for flow=1. All words as the engine sees them.
 */

#define NATC_CTX_TABLE		0x000000U	/* 65536 * 64 bytes */
#define NATC_CONT_TABLE		0x400000U	/* 65536 * 40 bytes */
#define NATC_KEY_TABLE		0x700000U	/* 65536 * 16 bytes */
#define NATC_EXT_TABLE		0x800000U	/* 7 * 16 bytes (mirror for slots 0..6) */

#define NATC_OP1_CMD		0xfc0b0U	/* lookup/stats: mask 0x50 */
#define NATC_OP1_PKTS		0xfc0bcU
#define NATC_OP1_BYTES		0xfc0c0U
#define NATC_OP1_KEY		0xfc0d0U	/* 4 words in reverse order: key[3]..key[0] */
#define NATC_OP3_CMD		0xfc1f0U	/* delete/evict: mask 0x30 */
#define NATC_OP3_KEY		0xfc210U

#define NATC_OP1_BUSY		0x50U
#define NATC_OP3_BUSY		0x30U
#define NATC_POLLS		200U

struct flow_spec {
	const char *name;
	u8 proto;
	bool to_wan;
	u8 dst_sw_port;
	u8 vport;
	u32 old_src, old_dst, new_src, new_dst;
	u16 old_sport, old_dport, new_sport, new_dport;
	u8 dst_mac[6], src_mac[6];
	bool no_in_brcm_tag;
	bool to_wifi;
	u8 wifi_radio;
	u8 wifi_ifidx;
	u8 wifi_prio;
	u16 wifi_flow_ring_id;
};

static const struct flow_spec flow_specs[] = {
	{ "udp_out", 17, true,  5, 5, 0x0a000002U, 0xc0000201U, 0xcb007103U, 0xc0000201U, 12345, 443, 51234, 443,
	  { 0x02, 0x00, 0x00, 0x00, 0x00, 0x03 }, { 0x02, 0x00, 0x00, 0x00, 0x00, 0x04 } },
	{ "udp_in",  17, false, 4, 2, 0xc0000201U, 0xcb007103U, 0xc0000201U, 0x0a000002U, 443, 51234, 443, 12345,
	  { 0x02, 0x00, 0x00, 0x00, 0x00, 0x01 }, { 0x02, 0x00, 0x00, 0x00, 0x00, 0x02 } },
	{ "tcp_out", 6,  true,  5, 5, 0x0a000002U, 0xc0000201U, 0xcb007103U, 0xc0000201U, 12345, 443, 51234, 443,
	  { 0x02, 0x00, 0x00, 0x00, 0x00, 0x03 }, { 0x02, 0x00, 0x00, 0x00, 0x00, 0x04 } },
	{ "tcp_in",  6,  false, 4, 2, 0xc0000201U, 0xcb007103U, 0xc0000201U, 0x0a000002U, 443, 51234, 443, 12345,
	  { 0x02, 0x00, 0x00, 0x00, 0x00, 0x01 }, { 0x02, 0x00, 0x00, 0x00, 0x00, 0x02 } },
};

/* MSB-first CRC-32 (polynomial 0x04c11db7, seed 0, final XOR 0xffffffff) matching keys.py */
static u32 natc_crc32(const u8 *data, unsigned int len)
{
	u32 v = 0;
	unsigned int i, b;

	for (i = 0; i < len; i++) {
		v ^= (u32)data[i] << 24;
		for (b = 0; b < 8; b++)
			v = (v << 1) ^ (v & 0x80000000U ? 0x04c11db7U : 0);
	}
	return ~v;
}

static u16 natc_bucket(const u8 key[16])
{
	u32 c = natc_crc32(key, 16);

	return (u16)(c ^ (c >> 16));
}

static void put_be16(u8 *p, u16 v)
{
	p[0] = v >> 8;
	p[1] = v & 0xff;
}

static void put_be32(u8 *p, u32 v)
{
	p[0] = v >> 24;
	p[1] = (v >> 16) & 0xff;
	p[2] = (v >> 8) & 0xff;
	p[3] = v & 0xff;
}

/* One's-complement checksum delta over 16-bit big-endian words (matching wired.py) */
static u16 delta_fold(const u8 *old_b, const u8 *new_b, unsigned int len)
{
	int total = 0;
	unsigned int i;

	for (i = 0; i < len; i += 2) {
		u16 o = ((u16)old_b[i] << 8) | old_b[i + 1];
		u16 n = ((u16)new_b[i] << 8) | new_b[i + 1];

		total += (int)o - (int)n;
	}
	while (total < 0)
		total += 65535;
	total %= 65535;
	return total ? (u16)total : 0xffffU;
}

/* Encodes the 16-byte NATC key, 64-byte context, and 40-byte continuation as big-endian words */
static u16 flow_build(const struct flow_spec *s, u32 handle, u32 key_w[4], u32 ctx_w[16], u32 cont_w[10])
{
	u8 key_b[16] = {}, ctx_b[64] = {}, old_t[12], new_t[12];
	u16 ip_delta, l4_delta, slot;
	unsigned int i, c = 16, l3_off = s->to_wifi ? 14U : 0U;

	key_b[0] = 0x80;
	key_b[3] = s->proto;
	put_be16(key_b + 4, s->old_sport);
	put_be16(key_b + 6, s->old_dport);
	put_be32(key_b + 8, s->old_src);
	put_be32(key_b + 12, s->old_dst);
	slot = natc_bucket(key_b);

	put_be32(old_t + 0, s->old_src);
	put_be32(old_t + 4, s->old_dst);
	put_be16(old_t + 8, s->old_sport);
	put_be16(old_t + 10, s->old_dport);
	put_be32(new_t + 0, s->new_src);
	put_be32(new_t + 4, s->new_dst);
	put_be16(new_t + 8, s->new_sport);
	put_be16(new_t + 10, s->new_dport);

	ip_delta = (0x100U + delta_fold(old_t, new_t, 8)) % 65535U;
	l4_delta = delta_fold(old_t, new_t, 12);

	/* word 0..1 = 0 (pkts/bytes), word 2 = routed | MTU 1500, word 3 = wired vport or DHD Wi-Fi */
	put_be32(ctx_b + 8, (1U << 29) | (1500U << 16));
	if (s->to_wifi)
		put_be32(ctx_b + 12,
			 (3U << 21) |
			 ((u32)(s->wifi_prio & 0xfU) << 26) |
			 ((u32)(s->wifi_radio & 3U) << 14) |
			 ((u32)(s->wifi_ifidx & 0xfU) << 10) |
			 (s->wifi_flow_ring_id & 0x3ffU));
	else
		put_be32(ctx_b + 12, (4U << 18) | ((u32)s->vport << 8));
	memset(ctx_b + 16, 0xff, 48);

	if (s->to_wifi) {
		/*
		 * DHD_TX_POST_FAST_A (fw_A 0x0c37..0x0c42) reads tx_msghdr.txhdr[0..13]
		 * from private SRAM [R9 + 0..13] (R9 == R10, the 18-byte headroom before
		 * [R10 + 0x12]) and DMAs payload from DDR + 14. Push 18 B with toDdr=0
		 * (0x1247) to write the new 14 B Ethernet header into [R10 + 0..13], then
		 * pull 18 B back to [R10 + 0x12] (0x2240). Because R17 remains at L2 start
		 * (not advanced by a toDdr=1 L2 command), L3/L4 offsets below add +14.
		 */
		put_be16(ctx_b + c, 0x1247U);
		c += 2;
		memcpy(ctx_b + c, s->dst_mac, 6);
		c += 6;
		memcpy(ctx_b + c, s->src_mac, 6);
		c += 6;
		put_be16(ctx_b + c, 0x0800U);
		c += 2;
		put_be16(ctx_b + c, 0x2240U);
		c += 2;
	} else {
		put_be16(ctx_b + c, (s->to_wan && !s->no_in_brcm_tag) ? 0x2809U : 0x1889U);
		c += 2;
		memcpy(ctx_b + c, s->dst_mac, 6);
		c += 6;
		memcpy(ctx_b + c, s->src_mac, 6);
		c += 6;
		put_be16(ctx_b + c, 0x2000U);
		c += 2;
		put_be16(ctx_b + c, (u16)(1U << s->dst_sw_port));
		c += 2;
		put_be16(ctx_b + c, 0x0800U);
		c += 2;
	}
	put_be16(ctx_b + c, (u16)(0xb000U | ((8U + l3_off) << 5)));
	c += 2;
	if (s->to_wan) {
		put_be16(ctx_b + c, (u16)(0x5000U | ((12U + l3_off) << 5) | 3U));
		c += 2;
		if (c & 3U) {
			put_be16(ctx_b + c, 0x0000U);
			c += 2;
		}
		memcpy(ctx_b + c, new_t, 12);
		c += 12;
	} else {
		put_be16(ctx_b + c, (u16)(0x5000U | ((16U + l3_off) << 5) | 2U));
		c += 2;
		if (c & 3U) {
			put_be16(ctx_b + c, 0x0000U);
			c += 2;
		}
		memcpy(ctx_b + c, new_t + 4, 8);
		c += 8;
	}
	put_be16(ctx_b + c, (u16)(0xc000U | ((10U + l3_off) << 5)));
	c += 2;
	put_be16(ctx_b + c, ip_delta);
	c += 2;
	put_be16(ctx_b + c, s->proto == 6 ? (u16)(0xc000U | ((36U + l3_off) << 5))
					  : (u16)(0xd000U | ((26U + l3_off) << 5)));
	c += 2;
	put_be16(ctx_b + c, l4_delta);
	c += 2;
	put_be16(ctx_b + c, 0x0000U);

	for (i = 0; i < 4; i++)
		key_w[i] = ((u32)key_b[i * 4] << 24) | ((u32)key_b[i * 4 + 1] << 16) |
			   ((u32)key_b[i * 4 + 2] << 8) | key_b[i * 4 + 3];
	for (i = 0; i < 16; i++)
		ctx_w[i] = ((u32)ctx_b[i * 4] << 24) | ((u32)ctx_b[i * 4 + 1] << 16) |
			   ((u32)ctx_b[i * 4 + 2] << 8) | ctx_b[i * 4 + 3];
	memset(cont_w, 0, 40);
	cont_w[0] = 0x80000000U | slot;
	cont_w[1] = handle;
	return slot;
}

/* Test frames for flow=1, all with valid IPv4 + UDP/TCP checksums and directed Broadcom tags */
#define FLOW_FRAME_MAX_WORDS	19
static const struct {
	u8 emac;
	u32 order;
	u8 words;
	u32 frame[FLOW_FRAME_MAX_WORDS];
} flow_frames[] = {
	/* 0: UDP LAN->WAN (10.0.0.2:12345 -> 192.0.2.1:443), 64B + 4B FCS, tag -> port 4 */
	{ 1, 0xb0400044U, 16, {
		0x02000000, 0x00020200, 0x00000001, 0x20000010, 0x08004500, 0x002e002a, 0x40004011, 0x6e920a00,
		0x0002c000, 0x02013039, 0x01bb001a, 0xb9710001, 0x02030405, 0x06070809, 0x0a0b0c0d, 0x0e0f1011,
	} },
	/* 1: UDP WAN->LAN (192.0.2.1:443 -> 203.0.113.3:51234), 64B + 4B FCS, tag -> port 5 */
	{ 2, 0xb1400044U, 16, {
		0x02000000, 0x00040200, 0x00000003, 0x20000020, 0x08004500, 0x002e002a, 0x40004011, 0x3c90c000,
		0x0201cb00, 0x710301bb, 0xc822001a, 0xef850001, 0x02030405, 0x06070809, 0x0a0b0c0d, 0x0e0f1011,
	} },
	/* 2: TCP ACK+PSH LAN->WAN (10.0.0.2:12345 -> 192.0.2.1:443), 74B + 4B FCS, tag -> port 4 */
	{ 1, 0xb040004eU, 19, {
		0x02000000, 0x00020200, 0x00000001, 0x20000010, 0x08004500, 0x0038002a, 0x40004006, 0x6e930a00,
		0x0002c000, 0x02013039, 0x01bb0000, 0x00650000, 0x00ca5018, 0x10006856, 0x00000001, 0x02030405,
		0x06070809, 0x0a0b0c0d, 0x0e0f0000,
	} },
	/* 3: TCP ACK+PSH WAN->LAN (192.0.2.1:443 -> 203.0.113.3:51234), 74B + 4B FCS, tag -> port 5 */
	{ 2, 0xb140004eU, 19, {
		0x02000000, 0x00040200, 0x00000003, 0x20000020, 0x08004500, 0x0038002a, 0x40004006, 0x3c91c000,
		0x0201cb00, 0x710301bb, 0xc8220000, 0x00650000, 0x00ca5018, 0x10009e6a, 0x00000001, 0x02030405,
		0x06070809, 0x0a0b0c0d, 0x0e0f0000,
	} },
	/* 4: TCP FIN+ACK LAN->WAN (10.0.0.2:12345 -> 192.0.2.1:443), 74B + 4B FCS, tag -> port 4 */
	{ 1, 0xb040004eU, 19, {
		0x02000000, 0x00020200, 0x00000001, 0x20000010, 0x08004500, 0x0038002a, 0x40004006, 0x6e930a00,
		0x0002c000, 0x02013039, 0x01bb0000, 0x00650000, 0x00ca5011, 0x1000685d, 0x00000001, 0x02030405,
		0x06070809, 0x0a0b0c0d, 0x0e0f0000,
	} },
};
