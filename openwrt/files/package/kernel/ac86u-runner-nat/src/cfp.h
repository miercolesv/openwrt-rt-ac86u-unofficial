/* SPDX-License-Identifier: GPL-2.0 */
/*
 * Starfighter 2 CFP (TCAM) 5-tuple steering and single-EMAC 1 hairpin test definitions for cfp=1.
 * CFP offsets are relative to SF2_CORE + CFP_BASE (0x800a8000), matching drivers/net/dsa/bcm_sf2_regs.h,
 * drivers/net/dsa/bcm_sf2_cfp.c, and what ASUS's driver writes.
 */

#define SF2_PVLAN(p)		(0xc400U + (p) * 8U)

#define CFP_BASE		0x28000U
#define CFP_SIZE		0x1000U
#define CFP_ACC			0x000U
#define  CFP_OP_STR_DONE	BIT(0)
#define  CFP_OP_SEL_READ	(1U << 1)
#define  CFP_OP_SEL_WRITE	(2U << 1)
#define  CFP_TCAM_SEL		(1U << 10)
#define  CFP_ACT_POL_RAM	(2U << 10)
#define  CFP_RATE_METER_RAM	(4U << 10)
#define  CFP_GREEN_STAT_RAM	(8U << 10)
#define  CFP_XCESS_ADDR_SHIFT	16

#define CFP_DATA_PORT(x)	(0x040U + (x) * 0x10U)
#define CFP_MASK_PORT(x)	(0x0c0U + (x) * 0x10U)

#define CFP_ACT_POL_DATA0	0x140U
#define  CFP_VLAN_BYP		BIT(0)
#define  CFP_CHANGE_TC		BIT(13)
#define  CFP_DST_MAP_IB_SHIFT	14
#define  CFP_FWRD_MAP_REP_ARL	(2U << 24)
#define CFP_ACT_POL_DATA1	0x150U
#define  CFP_CHAIN_ID_SHIFT	20
#define CFP_ACT_POL_DATA2	0x160U

#define CFP_RATE_METER0		0x180U
#define  CFP_POLICER_DISABLE	(3U << 3)
#define CFP_STAT_GREEN		0x200U
#define CFP_CTL_REG		0x400U
#define CFP_UDF_SLICE1(i)	(0x480U + (i) * 4U)
#define CFP_UDF_COUNT		9U
#define CFP_POLLS		200U

/* udf_tcpip4_layout slice 1 from Linux 6.18.68 drivers/net/dsa/bcm_sf2_cfp.c */
static const u8 cfp_udf_slice1[CFP_UDF_COUNT] = {
	0x46, 0x47, 0x48, 0x49, 0x60, 0x61, 0, 0, 0,
};

/* Applied after swnat_words[]: inject untagged via EMAC 2 (port 4), steer to EMAC 1 (port 5, 2G),
 * and hairpin translated packets right back out EMAC 1 (vport 5) directed to switch port 4. */
static const struct { u32 offset, value; } cfp_words[] = {
	{ 0x1bb2c, 0xbb600034 }, /* vport 1 -> EMAC 2 (switch port 4) for untagged test injection */
	{ 0x1bb4c, 0xbb40002c }, /* vport 2 -> EMAC 1 (switch port 5, 2G) */
	{ 0x1bbac, 0xbb40002c }, /* vport 5 -> EMAC 1 (switch port 5, 2G) for single-EMAC hairpin */
	{ 0x5a864, 0x03060006 }, /* switch port 4 -> bridge port 3 (LAN), port 7 -> bridge port 6 (WAN) */
	{ 0x5a890, 0x00000700 }, /* switch port 7 = WAN (stock default), so port 4 is LAN */
};

static const struct flow_spec cfp_specs[] = {
	{ "udp_out", 17, true, 4, 5, 0x0a000002U, 0xc0000201U, 0xcb007103U, 0xc0000201U, 12345, 443, 51234, 443,
	  { 0x02, 0x00, 0x00, 0x00, 0x00, 0x03 }, { 0x02, 0x00, 0x00, 0x00, 0x00, 0x04 } },
	{ "tcp_out", 6,  true, 4, 5, 0x0a000002U, 0xc0000201U, 0xcb007103U, 0xc0000201U, 12345, 443, 51234, 443,
	  { 0x02, 0x00, 0x00, 0x00, 0x00, 0x03 }, { 0x02, 0x00, 0x00, 0x00, 0x00, 0x04 } },
};

/* Untagged Ethernet test frames for cfp=1 (no Broadcom tag), injected via EMAC 2 (port 4) */
#define CFP_FRAME_MAX_WORDS	18
static const struct {
	u8 emac;
	u32 order;
	u8 words;
	u32 frame[CFP_FRAME_MAX_WORDS];
} cfp_frames[] = {
	/* 0: untagged UDP 10.0.0.2:12345 -> 192.0.2.1:443 (60B + 4B FCS = 64B) */
	{ 2, 0xb0400040U, 15, {
		0x02000000, 0x00020200, 0x00000001, 0x08004500, 0x002e002a, 0x40004011, 0x6e920a00, 0x0002c000,
		0x02013039, 0x01bb001a, 0xb9710001, 0x02030405, 0x06070809, 0x0a0b0c0d, 0x0e0f1011,
	} },
	/* 1: untagged UDP 10.0.0.2:12346 -> 192.0.2.1:443 (non-matching sport, 60B + 4B FCS = 64B) */
	{ 2, 0xb0400040U, 15, {
		0x02000000, 0x00020200, 0x00000001, 0x08004500, 0x002e002a, 0x40004011, 0x6e920a00, 0x0002c000,
		0x0201303a, 0x01bb001a, 0xb9700001, 0x02030405, 0x06070809, 0x0a0b0c0d, 0x0e0f1011,
	} },
	/* 2: untagged TCP ACK+PSH 10.0.0.2:12345 -> 192.0.2.1:443 (70B + 4B FCS = 74B) */
	{ 2, 0xb040004aU, 18, {
		0x02000000, 0x00020200, 0x00000001, 0x08004500, 0x0038002a, 0x40004006, 0x6e930a00, 0x0002c000,
		0x02013039, 0x01bb0000, 0x00650000, 0x00ca5018, 0x10006856, 0x00000001, 0x02030405, 0x06070809,
		0x0a0b0c0d, 0x0e0f0000,
	} },
	/* 3: untagged TCP FIN+ACK 10.0.0.2:12345 -> 192.0.2.1:443 (70B + 4B FCS = 74B) */
	{ 2, 0xb040004aU, 18, {
		0x02000000, 0x00020200, 0x00000001, 0x08004500, 0x0038002a, 0x40004006, 0x6e930a00, 0x0002c000,
		0x02013039, 0x01bb0000, 0x00650000, 0x00ca5011, 0x1000685d, 0x00000001, 0x02030405, 0x06070809,
		0x0a0b0c0d, 0x0e0f0000,
	} },
};
