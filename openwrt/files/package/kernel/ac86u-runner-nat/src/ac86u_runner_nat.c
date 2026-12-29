// SPDX-License-Identifier: GPL-2.0
/*
 * Live IPv4 hardware flowtable offload driver for the ASUS RT-AC86U (BCM4906).
 *
 * Integrates with Linux netfilter flowtable hardware offload (TC_SETUP_FT) via
 * bcm4908_enet and DSA user ports. Uses switch port 5 (2 Gbit/s <-> Runner
 * EMAC 1) for wired LAN<->WAN flows and direct PCIe DHD rings for 2.4/5 GHz
 * brcmfmac Wi-Fi flows, leaving switch port 8 (Linux GMAC eth0) under Linux
 * control. Starfighter 2 CFP 5-tuple TCAM rules steer only offloaded flows to
 * port 5; everything else stays on Linux.
 *
 * Never touches EMAC 0/2/3, switch port 8, or CFP entry 0.
 * Restores all SF2/CFP/PBVLAN/Runner/FPM registers on stop or unload.
 */
#define OWN_RUN
#define NO_PROGRAM_OF_OWN
#include "cores.h"
#include "memory.h"
#include "copy.h"
#include "pieces.h"
#include "fpm.h"
#include "blocks.h"
#include "flow.h"
#include "cfp.h"
#include "predictions.h"

#include <linux/atomic.h>
#include <linux/bitmap.h>
#include <linux/etherdevice.h>
#include <linux/firmware.h>
#include <linux/hrtimer.h>
#include <linux/io.h>
#include <linux/ip.h>
#include <linux/jiffies.h>
#include <linux/log2.h>
#include <linux/mutex.h>
#include <linux/netdevice.h>
#include <linux/of.h>
#include <linux/of_address.h>
#include <linux/spinlock.h>
#include <linux/sysfs.h>
#include <linux/tc_act/tc_csum.h>
#include <linux/tcp.h>
#include <linux/udp.h>
#include <linux/unaligned.h>
#include <linux/workqueue.h>
#include <asm/barrier.h>
#include <asm/sysreg.h>
#include <net/dsa.h>
#include <net/flow_offload.h>
#include <net/ip.h>
#include <net/pkt_cls.h>
#if IS_ENABLED(CONFIG_BCM4908_RUNNER_DHD)
#include <linux/bcm4908_runner_dhd.h>
#include <linux/pci.h>
#endif

#define PROGRAMS	4
#define COMMANDS	20
#define HEADROOM	0
#define GET_GLOBALS	6
#define ANSWER		0x1aac0
#define ANSWER_WORDS	8
#define ROUTINE		64

#define FLOW_BYTES	(14U << 20)
#define BUFFERS_AT	(16U << 20)
#define ALL_BYTES	(48U << 20)
#define FLOWS_WERE	0x05200000U
#define BUFFERS_WERE	0x06000000U
#define PORT_LIMIT	0x10000000UL

#define PREDICTIONS	0xc000
#define BPM_BASE	(FPM_BASE + 0x30000)
#define SBPM_INIT	0xc8000
#define CACHE		0xfc000
#define KEYS		0x700000

#define FREE_LIST	0x0000U
#define FREE_ENTRIES	0x1400U
#define POINTERS	0x4000U
#define POINTER_BYTES	0x5008U
#define MULTICAST	0xa000U
#define MULTICAST_BYTES	0x1000U
#define RING		0xc000U
#define RING_ENTRIES	64U			/* with the buffers at HOST_BUFFERS */
#define RING_ENTRIES_MAX	1024U		/* fills RING up to HOST_BUFFERS, the field in Runner has 11 bits */
#define NAT_FRAMES	0x40000U
#define HOST_BUFFERS	0x10000U
#define HOST_BUFFER	2048U
#define HOST_END	(HOST_BUFFERS + RING_ENTRIES * HOST_BUFFER)
#define RING_RECORD	0x07500U		/* entries (11 bits) and bytes of one entry (5 bits) */
#define RING_PLACE	0x07504U
#define RING_DROPS	0x07508U		/* low half: frames Runner threw away because the ring was full */

#define DHD_MAX_RADIOS		2U
#define DHD_MAX_IFACES		8U
#define DHD_MAX_FLOWRINGS	512U
#define DHD_FLOW_RING_IDSTART	2U
#define DHD_POOL_OFF		0x80000U	/* 1 MiB ring pool (512 KiB/radio: 0x80000..0x180000) */
#define DHD_RADIO_SLICE		0x80000U
#define DHD_RADIO_PAGES		(DHD_RADIO_SLICE / PAGE_SIZE)
#define DHD_LONG_OFF		0x41000U	/* unused between NAT_FRAMES (one frame) and DHD_POOL_OFF */
#define DHD_LONG_BYTES		(1024U * 48U)	/* no other ring has this size */
#define DHD_LONG_RINGS		((DHD_POOL_OFF - DHD_LONG_OFF) / DHD_LONG_BYTES)
#define DHD_LONG_RADIO		1U		/* 5 GHz. At 2.4 GHz a full long ring would mean over 100 ms of delay */
#define DHD_TX_BUF_OFF		0x180000U	/* 512 KiB CPU_TX bounce pool (0x180000..0x200000) */
#define DHD_TX_SLOTS		256U
#define DHD_TX_SLOT_SIZE	2048U
#define DHD_TX_HEADROOM		32U		/* headroom before Ethernet hdr for Runner add_llcsnap */
#define DHD_TX_MAX_FRAME	2000U
#define DHD_TX_MGMT_PAGES	3U		/* 12 KiB: covers up to 514 * 16 B entries */
#define DHD_CPL_RING_ENTRIES	512U		/* 512 * 8 B = 4 KiB = 1 page */
#define DHD_CPL_RING_DESC_BASE	0x1aa40U	/* 16 B per radio */
#define DHD_CPU_TX_QUEUE_BASE	0x1ad00U	/* 16 * 8 B = 128 B (pico_0 CPU_TX_DS_PICO) */
#define DHD_CPU_TX_READ_PTR	0x4647aU	/* u8 read index 0..15 updated by pico_0 */
#define DHD_RX_POST_ITEMS	1024U
#define DHD_RX_PREFILL		1023U
#define DHD_RX_HEADROOM_OFF	0x94U		/* (128 + 21) & ~3 */
#define DHD_COMMON_A_BASE	0x031c0U	/* 16 B per radio */
#define DHD_FREE_WRITE_PTR	0x037d0U	/* BE32 RAM address: next entry of the list of dropped CPU_TX slots */
#define DHD_FREE_LOCAL		0x1afe0U	/* 8 * BE16, what pico 0 has not written there yet */
#define DHD_FREE_LOCAL_PTR	0x1b0ecU	/* second byte: length of that, in bytes */
#define DHD_FLRING_LKP_DS	0x03780U	/* 16 * 2 B */
#define DHD_TX_POST_THRESH	0x037e0U	/* LE u32 = 16 -> BE16 thresh=0x1000, count=0 */
#define DHD_DS_TX_POST_BUF	0x1acc0U
#define DHD_COMMON_B_BASE	0x46200U	/* 64 B per radio */
#define DHD_FLRING_LKP_US	0x46840U	/* 16 * 2 B */
#define DHD_FLRING_DROPS	0x1ae40U	/* 5 * 4 B */
#define DHD_RX_POST_BUF_BASE	0x5a300U	/* 32 B per radio */
#define DHD_US_TX_POST_BUF	0x5a5c0U
#define FPM_FREE_TOKEN		0x200U
#define FPM_POOL0_ALLOC_MAX	0x400U
#define FPM_POOL1_ALLOC_MAX	0x600U
#define DHD_RPORT_WIFI		13U

#define PCIE0_BASE		0x80040000U
#define PCIE1_BASE		0x80050000U
#define PCIE_MISC_OFF		0x4000U
#define PCIE_RC_BAR1_LO		0x2cU
#define PCIE_RC_BAR2_LO		0x34U
#define PCIE_RC_BAR2_HI		0x38U
#define PCIE_UBUS_BAR2_LO	0xb4U
#define PCIE_UBUS_BAR2_HI	0xb8U
#define PCIE_BAR2_UBUS_CFG	0x8000000bU	/* 0x80000000, 64 MiB */
#define PCIE_BAR2_UBUS_REMAP	0x80000001U	/* 0x80000000 | ACCESS_EN */

#define EMAC1_MAC	0xd5008U
#define EMAC1_CNTRS	0xda400U
#define MAC_ON		0x00000003U
#define MAC_PAUSE_FWD	0x00000080U
#define MAC_LOOP	0x00008000U

#define SF2_CORE		0x80080000U
#define SF2_G_PCTL(p)		((p) * 4U)
#define SF2_DIS_LEARN		0x000f0U
#define SF2_STS_OVR_GMII(p)	(0x160U + (p) * 4U)
#define SF2_OVR_2G_NOPAUSE	0xcbU
#define SF2_OVR_2G_PAUSE	0xfbU
#define SF2_LNKSTS		0x0400U
#define SF2_SPDSTS		0x0410U
#define SF2_BRCM_HDR		0x080cU
#define SF2_MEM_PSM_VDD		0x2380U
#define SF2_PSM_PORT5		(0x3u << 10)
#define SF2_FC_PORT		0x2808U
#define SF2_FC_DROP		0x2870U
#define SF2_JUMBO_MASK		0x10004U
#define SF2_MIB_PAGE(p)		((0x20U + (p)) << 10)
#define SF2_MIB_SIZE		0x400U
#define MIB_TX_DROP		(0x08U << 2)
#define MIB_TX_UCAST		(0x18U << 2)
#define MIB_TX_INDISC		(0x34U << 2)
#define MIB_TX_PAUSE		(0x38U << 2)
#define MIB_RX_PAUSE		(0x5cU << 2)
#define MIB_RX_OVERSIZE		(0x78U << 2)
#define MIB_RX_FCS		(0x84U << 2)
#define MIB_RX_DROP		(0x90U << 2)
#define MIB_RX_UCAST		(0x94U << 2)
#define MIB_RX_DISCARD		(0xc0U << 2)

#define MAX_FLOWS_LIMIT	127U
#define MAX_RULES_LIMIT	(MAX_FLOWS_LIMIT * 2U)
#define PUNT_LOG_SIZE	16U
#define RX_BUDGET	64U

#ifndef SUMS
#define SUMS		{ 0xd1c17e135251b45cULL, 0x56458fe1c57deb89ULL, 0x770082722f42df97ULL, 0x86e7ee3e1c9e3e15ULL, \
			  0x694995e70ccad703ULL }
#endif
#define STATE_WORDS	5903
static const u64 sums[PROGRAMS + 1] = SUMS;
#define INPUT_BYTES	(PROGRAMS * PROGRAM_WORDS * 4 + STATE_WORDS * 8)

static unsigned int rx_ring = RING_ENTRIES_MAX;
module_param(rx_ring, uint, 0600);
MODULE_PARM_DESC(rx_ring, "Frames Runner can hold for Linux, 64..1024, a power of two, read when Runner starts");

static bool dry_run;
module_param(dry_run, bool, 0600);
MODULE_PARM_DESC(dry_run, "Count eligible flowtable rules without programming CFP or NATC");

static unsigned int max_flows = MAX_FLOWS_LIMIT;
module_param(max_flows, uint, 0600);
MODULE_PARM_DESC(max_flows, "Maximum concurrent bidirectional offloaded flows (1..127)");

static unsigned int idle_sec = 30;
module_param(idle_sec, uint, 0600);
MODULE_PARM_DESC(idle_sec, "Legacy compatibility parameter (idle timeout is managed by nf_flow_table)");

static unsigned int dhd_radio_mask;
module_param(dhd_radio_mask, uint, 0600);
MODULE_PARM_DESC(dhd_radio_mask, "Bitmask of PCIe radios for Runner DHD Wi-Fi offload (bit0=pcie0/2.4G, bit1=pcie1/5G)");

static bool dhd_long_rings = true;
module_param(dhd_long_rings, bool, 0600);
MODULE_PARM_DESC(dhd_long_rings, "1024 instead of 512 entries for best effort to 5 GHz stations. Counts for stations that connect afterwards");

static const u32 rings[PROGRAMS] = { 0x1ac00, 0x1ad00, 0x5ac00, 0 };

static const u32 moved[] = {
	0x1add4, 0x1addc, 0x1adf4, 0x1adf8, 0x1adfc, 0x1ae54, 0x1ae78, 0x1b094,
	0x5a794, 0x5a7e4, 0x5a81c, 0x5a838, 0x5a83c, 0x5a868,
};

static const struct { u32 offset, place; } own_memory[] = {
	{ 0x037d0, FREE_LIST }, { 0x037d8, POINTERS },
	{ 0x03f30, FREE_LIST }, { 0x03f34, FREE_LIST + FREE_ENTRIES * 2 - 2 },
	{ 0x19f48, MULTICAST },
};

#define SETTINGS	9
static const struct {
	u8 offset;
	u32 value;
} settings_of_runner[SETTINGS] = {
	{ 0x3c, 0 }, { 0x50, 0x1ff }, { 0x54, 0 }, { 0x30, 0x192 }, { 0x60, 0xffff },
	{ 0xf8, 0x4e }, { 0xfc, 0x53 }, { 0x38, 0xb00 }, { 0x34, 0xffff },
};

#define DDR_CFG(at)	((((at) >> 21) + 8) << 21 | ((at) >> 21) << 10 | 0x212)
#define FREQUENCY	0x0003ff00U
#define ONE_GHZ		(999U << 8)

static const struct { u8 runner, thread; } first_messages[] = {
	{ 1, 4 }, { 0, 4 }, { 1, 0x1b }, { 0, 0x2f },
};

static const struct { u16 at; u32 was, is; } without_switch[] = {
	{ 0x0b7, 0xc202d8c2, NOTHING },
	{ 0x114, 0x0200505d, 0x2abf80e4 },
	{ 0x133, 0xc20298c2, NOTHING },
	{ 0x14a, 0xc20298c2, NOTHING },
};

/*
 * Targeted single-word microcode patches applied after verifying raw firmware SUMS:
 * 1) Ignore IP TOS/ECN mismatch after NATC hit (macOS sends ECT(0) tos=0x02 on TCP data
 *    and tos=0x00 on pure ACKs on the same flow; original TOS/ECN is preserved on the wire).
 * 2) In fw_D DHD_RX, fill the load-use NOP at 0x597 to insert radio_idx (R14[1:0]) into
 *    R20[4:3] alongside ifidx (R20[2:0]) before 0x5cf writes R20 to [IH+0xee], so fw_B CPU_RX
 *    delivers exact ssid = (radio << 3) | ifidx in w0[27:20] when both radios are active.
 */
static const struct { u8 core; u16 at; u32 was, is; } fw_patches[] = {
	{ 0, 0x341, 0x8405e0f0, 0x8405e170 }, /* fw_A (main_0, WAN RX): cmp R23, R15 -> cmp R23, R23 */
	{ 3, 0x241, 0x8405a0d0, 0x8405a160 }, /* fw_D (pico_1, LAN RX): cmp R22, R13 -> cmp R22, R22 */
	{ 3, 0x597, NOTHING,    0xa5438430 }, /* fw_D (pico_1, DHD_RX): R20[4:3] = R14[1:0] (radio_idx) */
};

/* Runner words after cores start: port 7 as WAN (0x5a890 = 0x700), vports 2 and 5 -> EMAC 1 */
static const struct { u32 offset, value; } after_start[] = {
	{ 0x02a94, 0 }, { 0x02a98, 0 }, { 0x46470, 0x00000001 }, { 0x46474, 0x02030700 },
	{ 0x58c00, 0x00001000 }, { 0x5a000, 0x00000020 }, { 0x5a010, 0x00000003 },
	{ 0x5a860, 0x02030405 }, { 0x5a864, 0x00000006 }, { 0x17168, 0x0400a780 },
	{ 0x07500, 0x00008040 }, { 0x07508, 0x00010000 },
	{ 0x171e8, 0x04000000 }, { 0x17368, 0x04000000 },
	{ 0x40000, 0x00000000 }, { 0x40004, 0x00000000 }, { 0x40008, 0x04000000 }, { 0x4000c, 0xc8000001 },
	{ 0x44800, 0x00000000 }, { 0x44804, 0x00000000 }, { 0x44808, 0x00000000 }, { 0x4480c, 0x00000000 },
	{ 0x44810, 0x00000001 }, { 0x44814, 0xa0000000 }, { 0x44818, 0x00000001 },
	{ 0x4481c, 0x8000c7c0 }, { 0x44820, 0xc7c0c7c0 }, { 0x44824, 0xc7c0c7c0 }, { 0x44828, 0xc7c0c7c0 },
	{ 0x4482c, 0x00000000 }, { 0x5a018, 0xc800e3c0 }, { 0x5a890, 0x00000700 },
	{ 0x1bb4c, 0xbb40002c }, /* vport 2 -> EMAC 1 (switch port 5, 2G) */
	{ 0x1bbac, 0xbb40002c }, /* vport 5 -> EMAC 1 (switch port 5, 2G) */
};

struct nat_flow_entry {
	bool active;
	bool to_wan;
	bool from_wifi;
	bool to_wifi;
	bool has_cfp;
	unsigned long cookie;
	u32 ft_gen;
	u8 proto;
	u8 in_sw_port;
	u8 out_sw_port;
	u8 wifi_radio;
	u8 wifi_ifidx;
	u16 wifi_flow_ring_id;
	u16 natc_slot;
	u32 natc_key[4];
	u32 old_src, old_dst, new_src, new_dst;
	u16 old_sport, old_dport, new_sport, new_dport;
	u32 last_pkts, last_bytes;
	u64 hw_pkts, hw_bytes;
	u32 cfp_hits;
	unsigned int cfp_rule;
	unsigned long last_active;
};

struct dhd_tx_flowring {
	bool active;
	bool disable_failed;
	u8 ifidx;
	u8 prio;
	u8 da[ETH_ALEN];
	u16 flow_ring_id;
	dma_addr_t ring_phys;
	u16 items;
};

struct dhd_radio_state {
	void *pdev;
	bool attached;
	bool bar2_programmed;
	u32 was_bar2_lo, was_bar2_hi, was_remap_lo, was_remap_hi;
	DECLARE_BITMAP(pool_bitmap, DHD_RADIO_PAGES);
	unsigned int alloc_count;
	u32 dongle_wakeup_reg;
	u32 r2d_wr_arr_phys, r2d_rd_arr_phys;
	u32 d2r_wr_arr_phys, d2r_rd_arr_phys;
	void *r2d_wr_arr_virt, *r2d_rd_arr_virt;
	u32 rx_post_phys, rx_cpl_phys, tx_cpl_phys;
	void *rx_post_virt;
	void *tx_mgmt_virt;
	dma_addr_t tx_mgmt_phys;
	void *cpl_ring_virt;
	dma_addr_t cpl_ring_phys;
	u32 cpl_rd_idx;
	struct dhd_tx_flowring *flowrings;
	unsigned int active_flowrings;
	struct net_device __rcu *ifaces[DHD_MAX_IFACES];
};

static struct dhd_radio_state dhd_radios[DHD_MAX_RADIOS];
static unsigned int dhd_attached_count;
static DECLARE_BITMAP(dhd_tx_slot_used, DHD_TX_SLOTS);
static unsigned int dhd_free_rd;
static u8 dhd_cpu_tx_wr_idx;
#if IS_ENABLED(CONFIG_BCM4908_RUNNER_DHD)
static DEFINE_SPINLOCK(dhd_pool_lock);
static unsigned long dhd_long_used;	/* one bit for each long ring, under dhd_pool_lock */
static DEFINE_SPINLOCK(dhd_tx_lock);
static u8 dhd_tx_slot_radio[DHD_TX_SLOTS];
static u16 dhd_tx_slot_frid[DHD_TX_SLOTS];
static bool dhd_ops_registered;
static LIST_HEAD(runner_block_cb_list);
#endif
static atomic_t ft_bind_count = ATOMIC_INIT(0);
static atomic_t ft_gen = ATOMIC_INIT(0);
static struct work_struct ft_flush_work;

struct sf2_port_mib {
	u32 tx_ucast, tx_drop, tx_indisc, tx_pause;
	u32 rx_ucast, rx_drop, rx_discard, rx_fcs, rx_oversize, rx_pause;
};

static bool p5_pause = true;

static struct {
	void __iomem *pctl5, *ovr5, *hdr, *dis_learn, *psm, *cfp, *jumbo;
	void __iomem *lnksts, *spdsts, *fc_port, *fc_drop;
	void __iomem *lan_mib[4], *p5_mib, *p7_mib;
	u32 was_pctl5, was_ovr5, was_hdr, was_dis_learn, was_psm;
	struct sf2_port_mib base_lan[4], base_p5, base_p7;
	u32 was_cfp_ctl, was_udf[CFP_UDF_COUNT];
	bool open, cfp_open;
} sf2_state;

static const struct {
	const char *name;
	const struct setting *s;
	unsigned int n;
} blk_lists[] = {
	{ "ingress", ingress, ARRAY_SIZE(ingress) },
	{ "sbpm", sbpm, ARRAY_SIZE(sbpm) },
	{ "bpm", bpm, ARRAY_SIZE(bpm) },
	{ "dma", dma, ARRAY_SIZE(dma) },
	{ "bbh1", bbh1, ARRAY_SIZE(bbh1) },
	{ "mac1", mac1, ARRAY_SIZE(mac1) },
	{ "enables", enables, ARRAY_SIZE(enables) },
};
#define BLK_ENABLES	(ARRAY_SIZE(blk_lists) - 1)

/* Serializes hardware bring-up, teardown, and CFP/NATC updates */
static DEFINE_MUTEX(hw_lock);
/* Protects flow_table[] and punt_log[] between softirq/sysfs and workqueues */
static DEFINE_SPINLOCK(table_lock);

static struct nat_flow_entry flow_table[MAX_RULES_LIMIT];
static unsigned int active_flows;
static unsigned int cfp_port_refs[9];

static struct hrtimer rx_timer;
static struct net_device *rx_napi_dev;
static struct napi_struct rx_napi;
static bool rx_napi_on;
/* The ring for frames to Linux: entries, where each buffer is (from flows_phys), and buffers as cached memory */
static unsigned int rx_entries = RING_ENTRIES;
static u32 rx_buf_off[RING_ENTRIES_MAX];
static u8 *rx_cached;
static u16 rx_drops_seen;

static u32 *input;
static size_t arrived;
static bool fw_from_fs;

static struct kept runner_mem;
static void __iomem *runner_regs[2];
static void __iomem *fpm;
static void __iomem *mac1_reg;
static void __iomem *mac1_cntrs;
static void __iomem *natc_regs;
static u32 bridge_old[ARRAY_SIZE(bridges)][3];
static u32 runner_old[2][SETTINGS + 1];
static u32 block_was[ARRAY_SIZE(blk_lists)][ARRAY_SIZE(ingress)];
static dma_addr_t handles[NEEDED];
static struct row ram_row;
static void *rsvd_base;
static bool ram_reserved;
static bool ram_held, ram_mapped, bridges_on, blocks_on, fpm_on, runners_on, mem_open, cores_on;
static unsigned int blocks_set;
static int fpm_opened;
static u32 flows_phys, buffers_phys;
static unsigned int rx_head;
static unsigned int last_sf2_restored, last_cfp_restored, last_mem_restore;
static bool nat_running;

static atomic64_t stat_total_added = ATOMIC64_INIT(0);
static atomic64_t stat_total_deleted = ATOMIC64_INIT(0);
static atomic64_t stat_hw_fwd_pkts = ATOMIC64_INIT(0);
static atomic64_t stat_hw_fwd_bytes = ATOMIC64_INIT(0);
static atomic64_t stat_hw_rev_pkts = ATOMIC64_INIT(0);
static atomic64_t stat_hw_rev_bytes = ATOMIC64_INIT(0);
static atomic64_t stat_rx_punts = ATOMIC64_INIT(0);
static atomic64_t stat_rx_reinjected = ATOMIC64_INIT(0);
static atomic64_t stat_rx_dropped = ATOMIC64_INIT(0);
static atomic64_t stat_rx_ring_full = ATOMIC64_INIT(0);
static atomic64_t stat_skip_unsupported = ATOMIC64_INIT(0);
static atomic64_t stat_skip_full = ATOMIC64_INIT(0);
static atomic64_t stat_dry_candidates = ATOMIC64_INIT(0);
static atomic64_t stat_punt_r41 = ATOMIC64_INIT(0);
static atomic64_t stat_punt_r43 = ATOMIC64_INIT(0);
static atomic64_t stat_punt_other = ATOMIC64_INIT(0);
static atomic64_t stat_punt_wan = ATOMIC64_INIT(0);
static atomic64_t stat_punt_lan = ATOMIC64_INIT(0);
static atomic64_t stat_punt_wifi = ATOMIC64_INIT(0);
static atomic64_t stat_wifi_added = ATOMIC64_INIT(0);
static atomic64_t stat_wifi_rev_added = ATOMIC64_INIT(0);
static atomic64_t stat_dhd_tx_xmit = ATOMIC64_INIT(0);
static atomic64_t stat_dhd_tx_cpl = ATOMIC64_INIT(0);
static atomic64_t stat_dhd_bad_cpl = ATOMIC64_INIT(0);
static atomic64_t stat_dhd_tx_reclaimed = ATOMIC64_INIT(0);
static atomic64_t stat_dhd_tx_dropped = ATOMIC64_INIT(0);
static atomic64_t stat_dhd_disable_fail = ATOMIC64_INIT(0);
static atomic64_t stat_dhd_slot_busy = ATOMIC64_INIT(0);
static atomic64_t stat_dhd_queue_busy = ATOMIC64_INIT(0);
static atomic64_t stat_punt_tcp_finrst = ATOMIC64_INIT(0);
static atomic64_t stat_punt_tcp_ack = ATOMIC64_INIT(0);
static atomic64_t stat_punt_tcp_pshack = ATOMIC64_INIT(0);
static atomic64_t stat_punt_tcp_other = ATOMIC64_INIT(0);
static u32 last_punt_reason, last_punt_rport, last_punt_len;
static u8 last_punt_proto, last_punt_tcp_flags;
static u32 last_punt_sip, last_punt_dip;
static u16 last_punt_sport, last_punt_dport;
static u32 last_wifi_w0, last_wifi_w1;
static u16 last_wifi_eth;
static u64 emac1_rx_base, emac1_tx_base, emac1_rx_good_base, emac1_tx_good_base;

struct punt_sample {
	u32 seq;
	u8 reason, rport, sw_port, tag_len;
	u8 proto, ttl, tos, doff, tcp_flags, in_tbl;
	u16 len, ip_len, sport, dport;
	u32 tag_word, sip, dip;
};
static struct punt_sample punt_log[PUNT_LOG_SIZE];
static unsigned int punt_log_idx;
static u32 punt_log_seq;

/* Silence unused-const-variable warnings for test arrays in shared headers under W=1 */
static inline void use_shared_tables(void)
{
	(void)flow_specs;
	(void)flow_frames;
	(void)cfp_words;
	(void)cfp_specs;
	(void)cfp_frames;
	(void)bbh;
	(void)mac;
	(void)wan_bbh;
	(void)wan_mac;
	(void)bbh2;
	(void)mac2;
	(void)pattern(0);
}

static u64 sum_words(const u32 *w, unsigned int n)
{
	u64 h = 0xcbf29ce484222325ULL;
	unsigned int i;

	for (i = 0; i < n; i++)
		h = (h ^ w[i]) * 0x100000001b3ULL;
	return h;
}

static bool is_expected(unsigned int n)
{
	return n < PROGRAMS ? sum_words(input + n * PROGRAM_WORDS, PROGRAM_WORDS) == sums[n] :
	       sum_words(input + PROGRAMS * PROGRAM_WORDS, STATE_WORDS * 2) == sums[n];
}

static bool in_context(u32 offset)
{
	return (offset & 0x3ffff) >= 0x28000;
}

static u32 new_place(u32 offset, u32 value)
{
	unsigned int i;

	for (i = 0; i < ARRAY_SIZE(moved); i++)
		if (moved[i] == offset)
			return value >= BUFFERS_WERE ? value - BUFFERS_WERE + buffers_phys : value - FLOWS_WERE + flows_phys;
	for (i = 0; i < ARRAY_SIZE(own_memory); i++)
		if (own_memory[i].offset == offset)
			return flows_phys + FLOW_BYTES + own_memory[i].place;
	return value;
}

static const struct {
	const char *name;
	size_t off, len;
} fw_files[] = {
	{ "ac86u-runner/fw_A.bin",  0 * PROGRAM_WORDS * 4, PROGRAM_WORDS * 4 },
	{ "ac86u-runner/fw_C.bin",  1 * PROGRAM_WORDS * 4, PROGRAM_WORDS * 4 },
	{ "ac86u-runner/fw_B.bin",  2 * PROGRAM_WORDS * 4, PROGRAM_WORDS * 4 },
	{ "ac86u-runner/fw_D.bin",  3 * PROGRAM_WORDS * 4, PROGRAM_WORDS * 4 },
	{ "ac86u-runner/state.bin", 4 * PROGRAM_WORDS * 4, STATE_WORDS * 8 },
};

static int load_firmware_input(void)
{
	unsigned int i;

	for (i = 0; i < ARRAY_SIZE(fw_files); i++) {
		const struct firmware *fw;
		int rc = request_firmware(&fw, fw_files[i].name, &pdev->dev);

		if (rc) {
			pr_err("ac86u_runner_nat: firmware %s not available (%d)\n",
			       fw_files[i].name, rc);
			arrived = 0;
			return rc;
		}
		if (fw->size != fw_files[i].len) {
			pr_err("ac86u_runner_nat: firmware %s size %zu != %zu\n",
			       fw_files[i].name, fw->size, fw_files[i].len);
			release_firmware(fw);
			arrived = 0;
			return -EINVAL;
		}
		memcpy((char *)input + fw_files[i].off, fw->data, fw->size);
		release_firmware(fw);
	}
	arrived = INPUT_BYTES;
	fw_from_fs = true;
	return 0;
}

static bool ram_find_reserved(unsigned long *out_base)
{
	struct device_node *np;
	struct resource res;
	int rc;

	np = of_find_compatible_node(NULL, NULL, "asus,rt-ac86u-runner-nat");
	if (!np)
		return false;
	rc = of_address_to_resource(np, 0, &res);
	of_node_put(np);
	if (rc) {
		pr_err("ac86u_runner_nat: invalid reserved-memory resource (%d)\n", rc);
		return false;
	}
	if (resource_size(&res) < ALL_BYTES) {
		pr_err("ac86u_runner_nat: reserved-memory %pa too small (%llu < %u)\n",
		       &res.start, (unsigned long long)resource_size(&res), ALL_BYTES);
		return false;
	}
	if (res.start & ((2UL << 20) - 1)) {
		pr_err("ac86u_runner_nat: reserved-memory %pa is not 2 MiB aligned\n", &res.start);
		return false;
	}
	*out_base = (unsigned long)res.start;
	return true;
}

static u32 *ram_ptr(u32 off)
{
	if (ram_reserved)
		return (u32 *)((char *)rsvd_base + off);
	return (u32 *)((char *)page_address(pieces[ram_row.first + off / PIECE]) + (off % PIECE));
}

static void sync_ram_to_dev(u32 off, size_t len)
{
	if (ram_reserved) {
		dma_wmb();
		return;
	}
	dma_sync_single_for_device(&pdev->dev, handles[off / PIECE] + (off % PIECE), len, DMA_BIDIRECTIONAL);
}

static void sync_ram_from_dev(u32 off, size_t len)
{
	if (ram_reserved) {
		dma_rmb();
		return;
	}
	dma_sync_single_for_cpu(&pdev->dev, handles[off / PIECE] + (off % PIECE), len, DMA_BIDIRECTIONAL);
}

static u32 host_init_word(u32 at, u32 base)
{
	if (at < FREE_LIST + FREE_ENTRIES * 2)
		return at / 2 << 16 | (at / 2 + 1);
	if (at >= POINTERS && at < POINTERS + POINTER_BYTES)
		return base + NAT_FRAMES;
	if (at >= MULTICAST && at < MULTICAST + MULTICAST_BYTES)
		return 0;
	if (at >= RING && at < RING + RING_ENTRIES * 16)
		return at % 16 == 8 ? base + HOST_BUFFERS + (at - RING) / 16 * HOST_BUFFER : 0;
	return 0;
}

static int ram_open(void)
{
	unsigned int n, i;
	u32 *at;

	if (ram_reserved) {
		for (n = 0; n < NEEDED; n++) {
			at = (u32 *)((char *)rsvd_base + n * PIECE);
			for (i = 0; i < PIECE / 4; i++) {
				u32 off = n * PIECE + i * 4;

				at[i] = off < FLOW_BYTES ? 0 :
					off < BUFFERS_AT ? swab32(host_init_word(off - FLOW_BYTES, flows_phys + FLOW_BYTES)) :
					0;
			}
			cond_resched();
		}
		dma_wmb();
		return 0;
	}

	for (n = 0; n < NEEDED; n++) {
		at = page_address(pieces[ram_row.first + n]);
		for (i = 0; i < PIECE / 4; i++) {
			u32 off = n * PIECE + i * 4;

			at[i] = off < FLOW_BYTES ? 0 :
				off < BUFFERS_AT ? swab32(host_init_word(off - FLOW_BYTES, flows_phys + FLOW_BYTES)) :
				0;
		}
		cond_resched();
		handles[n] = dma_map_page(&pdev->dev, pieces[ram_row.first + n], 0, PIECE, DMA_BIDIRECTIONAL);
		if (dma_mapping_error(&pdev->dev, handles[n]) || handles[n] != handles[0] + n * PIECE) {
			if (!dma_mapping_error(&pdev->dev, handles[n]))
				n++;
			while (n--)
				dma_unmap_page(&pdev->dev, handles[n], PIECE, DMA_BIDIRECTIONAL);
			return -EIO;
		}
	}
	ram_mapped = true;
	return 0;
}

static bool ram_changed(void)
{
	unsigned int n, i;

	for (n = 0; n < NEEDED; n++) {
		const u32 *ram = page_address(pieces[ram_row.first + n]);

		for (i = 0; i < PIECE / 4; i++) {
			u32 off = n * PIECE + i * 4;
			u32 want = off < FLOW_BYTES ? 0 :
				   off < BUFFERS_AT ? swab32(host_init_word(off - FLOW_BYTES, flows_phys + FLOW_BYTES)) :
				   0;

			if (ram[i] != want)
				return true;
		}
		cond_resched();
	}
	return false;
}

static void __iomem *block_at(u32 offset)
{
	return ioremap(offset < 0x100000 ? RUNNER_BASE + offset : BPM_BASE + offset - 0x100000, 4);
}

static u32 to_set(const struct setting *s, u32 was)
{
	u32 set = s->set;

	if (s->move == 1)
		set += flows_phys - FLOWS_WERE;
	else if (s->move == 2)
		set += buffers_phys - BUFFERS_WERE;
	else if (s->move == 3)
		set += (buffers_phys - BUFFERS_WERE) << 4;
	return (was & s->keep) | set;
}

static int set_blocks(unsigned int l)
{
	const struct setting *s = blk_lists[l].s;
	unsigned int i;

	for (i = 0; i < blk_lists[l].n; i++) {
		void __iomem *p = block_at(s[i].offset);

		if (!p)
			return -ENOMEM;
		block_was[l][i] = swab32(readl(p));
		writel(swab32(to_set(&s[i], block_was[l][i])), p);
		iounmap(p);
		udelay(1);
	}
	return 0;
}

static void unset_blocks(void)
{
	unsigned int l, i;

	for (l = blocks_set; l--; )
		for (i = blk_lists[l].n; i--; ) {
			void __iomem *p = blk_lists[l].s[i].offset == SBPM_INIT ? NULL : block_at(blk_lists[l].s[i].offset);

			if (!p)
				continue;
			writel(swab32(block_was[l][i]), p);
			iounmap(p);
		}
	blocks_set = 0;
}

static int set_cache(void)
{
	void __iomem *p = ioremap(RUNNER_BASE + CACHE, 0x1000);
	unsigned int i, n;

	if (!p)
		return -ENOMEM;
	for (n = 0; n < 1024; n++) {
		for (i = 0x410; i < 0x460; i += 4)
			writel(0, p + i);
		writel(swab32(0x400 | n), p + 0x400);
	}
	writel(swab32(0x225007c0), p + 4);
	writel(swab32(0x80028f02), p);
	writel(swab32(flows_phys + KEYS), p + 0x290);
	writel(swab32(flows_phys), p + 0x298);
	(void)readl(p);
	iounmap(p);
	return 0;
}

static int load_predictions(unsigned int core)
{
	void __iomem *p = ioremap(RUNNER_BASE + cores[core].program + PREDICTIONS, PROGRAM_WORDS / 16 * 4);
	unsigned int i, n;
	int err = 0;

	if (!p)
		return -ENOMEM;
	for (i = 0, n = 0; i < PROGRAM_WORDS / 16; i++) {
		u32 bits = 0;

		for (; n < 32 && predictions[core][n] && predictions[core][n] / 16 == i; n++)
			bits |= 1U << (predictions[core][n] % 16 ^ 8);
		writel(bits << 16, p + i * 4);
		if (readl(p + i * 4) >> 16 != bits)
			err = -EIO;
	}
	iounmap(p);
	return err;
}

static int load_program(unsigned int core)
{
	const u32 *from = input + core * PROGRAM_WORDS;
	void __iomem *p = ioremap(RUNNER_BASE + cores[core].program, PROGRAM_WORDS * 4 + 0x1000);
	unsigned int i, n;
	int err = 0;
	u32 w;

	if (!p)
		return -ENOMEM;
	for (i = 0; i < PROGRAM_WORDS; i++) {
		w = from[i];
		if (i < ROUTINE && (w == 0xce920080 || w == 0xd0020092))
			w = NOTHING;
		for (n = 0; core == 1 && n < ARRAY_SIZE(without_switch); n++) {
			if (i != without_switch[n].at)
				continue;
			if (w != without_switch[n].was)
				err = -EINVAL;
			w = without_switch[n].is;
		}
		for (n = 0; n < ARRAY_SIZE(fw_patches); n++) {
			if (core != fw_patches[n].core || i != fw_patches[n].at)
				continue;
			if (w != fw_patches[n].was)
				err = -EINVAL;
			w = fw_patches[n].is;
		}
		writel(swab32(w), p + i * 4);
		if (readl(p + i * 4) != swab32(w))
			err = -EIO;
	}
	for (i = 0; i < threads(core) * 32; i++)
		if (i % 4 != 3)
			writel(0, p + CONTEXTS + i * 4);
	iounmap(p);
	return err;
}

static int load_state(struct kept *k)
{
	const u32 *from = input + PROGRAMS * PROGRAM_WORDS;
	unsigned int m, i;
	u32 at;

	for (m = 0; m < ARRAY_SIZE(memories); m++)
		for (at = 0; at < memories[m].size; at += 4)
			writel(0, k->mem[m] + at);
	for (i = 0; i < STATE_WORDS; i++) {
		u32 offset = from[i * 2], value = swab32(new_place(offset, from[i * 2 + 1]));

		if (in_context(offset)) {
			void __iomem *p = offset % 16 == 12 ? NULL : ioremap(RUNNER_BASE + offset, 4);

			if (!p)
				return -EINVAL;
			writel(value, p);
			iounmap(p);
		} else {
			void __iomem *p = memory_at(k, offset);

			if (!p)
				return -EINVAL;
			writel(value, p);
			if (readl(p) != value)
				return -EIO;
		}
	}
	memory_see(k, k->is);
	return 0;
}

static void set_runners(bool on)
{
	unsigned int r, i;

	for (r = 0; r < 2; r++) {
		for (i = 0; i < SETTINGS; i++) {
			void __iomem *p = runner_regs[r] + settings_of_runner[i].offset;

			if (on)
				runner_old[r][i] = readl(p);
			writel(!on ? runner_old[r][i] : swab32(i ? settings_of_runner[i].value : DDR_CFG(buffers_phys)), p);
		}
		if (on)
			runner_old[r][i] = readl(runner_regs[r]);
		writel(!on ? runner_old[r][i] : swab32((swab32(runner_old[r][i]) & ~FREQUENCY) | ONE_GHZ), runner_regs[r]);
	}
}

static unsigned int ask(void __iomem *regs, unsigned int core, unsigned int *next)
{
	unsigned int n, wait, commands = COMMANDS + is_pico(core);

	for (n = 0; n < commands; n++) {
		void __iomem *at = memory_at(&runner_mem, rings[core] + *next % 16 * 8);

		writel(swab32(n < COMMANDS ? HEADROOM : GET_GLOBALS), at + 4);
		writel(swab32(0xf0000000U), at);
		(void)readl(at);
		writel(swab32(is_pico(core) ? WAKE_PICO : 0), regs + WAKEUP);
		for (wait = 0; wait < PATIENCE && swab32(readl(at)) & VALID; wait++)
			udelay(1);
		if (wait == PATIENCE)
			break;
		++*next;
	}
	return n;
}

static int cfp_op(void __iomem *base, unsigned int addr, u32 op)
{
	unsigned int i;
	u32 reg = readl(base + CFP_ACC);

	reg &= ~((7U << 1) | (0x1fU << 10) | (0xffU << CFP_XCESS_ADDR_SHIFT));
	reg |= CFP_OP_STR_DONE | (addr << CFP_XCESS_ADDR_SHIFT) | op;
	writel(reg, base + CFP_ACC);
	for (i = 0; i < CFP_POLLS; i++) {
		if (!(readl(base + CFP_ACC) & CFP_OP_STR_DONE))
			return 0;
		udelay(1);
	}
	return -ETIMEDOUT;
}

static int cfp_rule_del(void __iomem *base, unsigned int rule_idx)
{
	writel(0, base + CFP_DATA_PORT(0));
	return cfp_op(base, rule_idx, CFP_OP_SEL_WRITE | CFP_TCAM_SEL);
}

/* BCM4906 SF2 CFP packs ports 0..5, 7, 8 into 8 bits (skipping absent port 6) */
static u32 cfp_port_bit(u8 port)
{
	if (port == 7)
		return BIT(6);
	if (port == 8)
		return BIT(7);
	return BIT(port);
}

static __maybe_unused int cfp_rule_add(void __iomem *base, unsigned int rule_idx, u8 src_port, u8 dst_port,
			u8 proto, u32 sip, u32 dip, u16 sport, u16 dport)
{
	int rc;

	writel(cfp_port_bit(src_port), base + CFP_DATA_PORT(7));
	writel(0xffU, base + CFP_MASK_PORT(7));
	writel((u32)proto << 8, base + CFP_DATA_PORT(6));
	writel(0x0300ff80U, base + CFP_MASK_PORT(6));
	writel(0x3fU << 24, base + CFP_DATA_PORT(5));
	writel(0x3fU << 24, base + CFP_MASK_PORT(5));
	writel(0, base + CFP_DATA_PORT(4));
	writel(0, base + CFP_MASK_PORT(4));
	writel(dport >> 8, base + CFP_DATA_PORT(3));
	writel(0x000000ffU, base + CFP_MASK_PORT(3));
	writel(((u32)(dport & 0xff) << 24) | ((u32)sport << 8) | ((dip >> 8) & 0xff), base + CFP_DATA_PORT(2));
	writel(0xffffffffU, base + CFP_MASK_PORT(2));
	writel(((dip & 0xff) << 24) | ((dip >> 16) << 8) | ((sip >> 8) & 0xff), base + CFP_DATA_PORT(1));
	writel(0xffffffffU, base + CFP_MASK_PORT(1));
	writel(((sip & 0xff) << 24) | ((sip >> 16) << 8) | (1U << 2) | 3U, base + CFP_DATA_PORT(0));
	writel(0xffffff0fU, base + CFP_MASK_PORT(0));
	rc = cfp_op(base, rule_idx, CFP_OP_SEL_WRITE | CFP_TCAM_SEL);
	if (rc)
		return rc;

	writel(CFP_FWRD_MAP_REP_ARL | (cfp_port_bit(dst_port) << CFP_DST_MAP_IB_SHIFT) | CFP_VLAN_BYP | CFP_CHANGE_TC,
	       base + CFP_ACT_POL_DATA0);
	writel((u32)rule_idx << CFP_CHAIN_ID_SHIFT, base + CFP_ACT_POL_DATA1);
	writel(0, base + CFP_ACT_POL_DATA2);
	rc = cfp_op(base, rule_idx, CFP_OP_SEL_WRITE | CFP_ACT_POL_RAM);
	if (rc)
		return rc;

	writel(CFP_POLICER_DISABLE, base + CFP_RATE_METER0);
	rc = cfp_op(base, rule_idx, CFP_OP_SEL_WRITE | CFP_RATE_METER_RAM);
	if (rc)
		return rc;

	writel(0, base + CFP_STAT_GREEN);
	return cfp_op(base, rule_idx, CFP_OP_SEL_WRITE | CFP_GREEN_STAT_RAM);
}

static __maybe_unused int cfp_rule_green(void __iomem *base, unsigned int rule_idx, u32 *val)
{
	int rc = cfp_op(base, rule_idx, CFP_GREEN_STAT_RAM | CFP_OP_SEL_READ);

	if (!rc)
		*val = readl(base + CFP_STAT_GREEN);
	return rc;
}

static void cfp_update_ctl(void)
{
	u32 mask = 0;
	unsigned int p;

	if (!sf2_state.cfp_open)
		return;
	for (p = 0; p < ARRAY_SIZE(cfp_port_refs); p++)
		if (cfp_port_refs[p])
			mask |= BIT(p);
	writel(sf2_state.was_cfp_ctl | mask, sf2_state.cfp + CFP_CTL_REG);
	(void)readl(sf2_state.cfp + CFP_CTL_REG);
}

struct sw_psm_req {
	void __iomem *reg;
	u32 mask, val, before;
};

static int sw_psm_update(void *arg)
{
	struct sw_psm_req *r = arg;
	u32 cur = readl(r->reg);

	r->before = cur;
	writel((cur & ~r->mask) | (r->val & r->mask), r->reg);
	(void)readl(r->reg);
	return 0;
}

static void sf2_mib_snap(void __iomem *base, struct sf2_port_mib *m)
{
	m->tx_ucast = readl(base + MIB_TX_UCAST);
	m->tx_drop = readl(base + MIB_TX_DROP);
	m->tx_indisc = readl(base + MIB_TX_INDISC);
	m->tx_pause = readl(base + MIB_TX_PAUSE);
	m->rx_ucast = readl(base + MIB_RX_UCAST);
	m->rx_drop = readl(base + MIB_RX_DROP);
	m->rx_discard = readl(base + MIB_RX_DISCARD);
	m->rx_fcs = readl(base + MIB_RX_FCS);
	m->rx_oversize = readl(base + MIB_RX_OVERSIZE);
	m->rx_pause = readl(base + MIB_RX_PAUSE);
}

static void sf2_mib_delta(void __iomem *base, const struct sf2_port_mib *b, struct sf2_port_mib *d)
{
	struct sf2_port_mib cur;

	sf2_mib_snap(base, &cur);
	d->tx_ucast = cur.tx_ucast - b->tx_ucast;
	d->tx_drop = cur.tx_drop - b->tx_drop;
	d->tx_indisc = cur.tx_indisc - b->tx_indisc;
	d->tx_pause = cur.tx_pause - b->tx_pause;
	d->rx_ucast = cur.rx_ucast - b->rx_ucast;
	d->rx_drop = cur.rx_drop - b->rx_drop;
	d->rx_discard = cur.rx_discard - b->rx_discard;
	d->rx_fcs = cur.rx_fcs - b->rx_fcs;
	d->rx_oversize = cur.rx_oversize - b->rx_oversize;
	d->rx_pause = cur.rx_pause - b->rx_pause;
}

static int sf2_open_port5(void)
{
	struct sw_psm_req req;
	unsigned int n;

	BUILD_BUG_ON((SF2_G_PCTL(5) & 3) || (SF2_STS_OVR_GMII(5) & 3) ||
		     (SF2_DIS_LEARN & 3) || (SF2_BRCM_HDR & 3) || (SF2_MEM_PSM_VDD & 3) ||
		     (SF2_FC_PORT & 3) || (SF2_FC_DROP & 3));

	mac1_reg = ioremap(RUNNER_BASE + EMAC1_MAC, 4);
	mac1_cntrs = ioremap(RUNNER_BASE + EMAC1_CNTRS, 0x400);
	if (!mac1_reg || !mac1_cntrs)
		return -ENOMEM;

	sf2_state.pctl5 = ioremap(SF2_CORE + SF2_G_PCTL(5), 4);
	sf2_state.ovr5 = ioremap(SF2_CORE + SF2_STS_OVR_GMII(5), 4);
	sf2_state.hdr = ioremap(SF2_CORE + SF2_BRCM_HDR, 4);
	sf2_state.dis_learn = ioremap(SF2_CORE + SF2_DIS_LEARN, 4);
	sf2_state.psm = ioremap(SF2_CORE + SF2_MEM_PSM_VDD, 4);
	sf2_state.cfp = ioremap(SF2_CORE + CFP_BASE, CFP_SIZE);
	sf2_state.jumbo = ioremap(SF2_CORE + SF2_JUMBO_MASK, 4);
	sf2_state.lnksts = ioremap(SF2_CORE + SF2_LNKSTS, 4);
	sf2_state.spdsts = ioremap(SF2_CORE + SF2_SPDSTS, 4);
	sf2_state.fc_port = ioremap(SF2_CORE + SF2_FC_PORT, 4);
	sf2_state.fc_drop = ioremap(SF2_CORE + SF2_FC_DROP, 4);
	for (n = 0; n < ARRAY_SIZE(sf2_state.lan_mib); n++) {
		sf2_state.lan_mib[n] = ioremap(SF2_CORE + SF2_MIB_PAGE(n), SF2_MIB_SIZE);
		if (!sf2_state.lan_mib[n])
			return -ENOMEM;
	}
	sf2_state.p5_mib = ioremap(SF2_CORE + SF2_MIB_PAGE(5), SF2_MIB_SIZE);
	sf2_state.p7_mib = ioremap(SF2_CORE + SF2_MIB_PAGE(7), SF2_MIB_SIZE);
	if (!sf2_state.pctl5 || !sf2_state.ovr5 || !sf2_state.hdr ||
	    !sf2_state.dis_learn || !sf2_state.psm || !sf2_state.cfp || !sf2_state.jumbo ||
	    !sf2_state.lnksts || !sf2_state.spdsts || !sf2_state.fc_port || !sf2_state.fc_drop ||
	    !sf2_state.p5_mib || !sf2_state.p7_mib)
		return -ENOMEM;

	/* Clear PAUSE_FWD so UNIMAC 1 terminates 802.3x PAUSE in hardware instead of punting to CPU */
	writel((readl(mac1_reg) & ~swab32(MAC_LOOP | MAC_PAUSE_FWD)) | swab32(MAC_ON), mac1_reg);
	emac1_rx_base = swab32(readl(mac1_cntrs + 0x64));
	emac1_rx_good_base = swab32(readl(mac1_cntrs + 0x68));
	emac1_tx_base = swab32(readl(mac1_cntrs + 0xa8));
	emac1_tx_good_base = swab32(readl(mac1_cntrs + 0xec));
	for (n = 0; n < ARRAY_SIZE(sf2_state.lan_mib); n++)
		sf2_mib_snap(sf2_state.lan_mib[n], &sf2_state.base_lan[n]);
	sf2_mib_snap(sf2_state.p5_mib, &sf2_state.base_p5);
	sf2_mib_snap(sf2_state.p7_mib, &sf2_state.base_p7);

	sf2_state.was_pctl5 = readl(sf2_state.pctl5);
	sf2_state.was_ovr5 = readl(sf2_state.ovr5);
	sf2_state.was_hdr = readl(sf2_state.hdr);
	sf2_state.was_dis_learn = readl(sf2_state.dis_learn);

	req.reg = sf2_state.psm;
	req.mask = SF2_PSM_PORT5;
	req.val = 0;
	stop_machine(sw_psm_update, &req, NULL);
	sf2_state.was_psm = req.before;

	writel(sf2_state.was_hdr | BIT(1), sf2_state.hdr);
	writel(sf2_state.was_dis_learn | BIT(5), sf2_state.dis_learn);
	writel(READ_ONCE(p5_pause) ? SF2_OVR_2G_PAUSE : SF2_OVR_2G_NOPAUSE, sf2_state.ovr5);
	writel(0x00, sf2_state.pctl5);
	(void)readl(sf2_state.pctl5);

	sf2_state.was_cfp_ctl = readl(sf2_state.cfp + CFP_CTL_REG);
	for (n = 0; n < CFP_UDF_COUNT; n++) {
		sf2_state.was_udf[n] = readl(sf2_state.cfp + CFP_UDF_SLICE1(n));
		writel(cfp_udf_slice1[n], sf2_state.cfp + CFP_UDF_SLICE1(n));
	}
	sf2_state.cfp_open = true;
	sf2_state.open = true;
	udelay(100);
	return 0;
}

static void sf2_close_port5(void)
{
	unsigned int bad = 0, cfp_bad = 0, n;

	if (mac1_reg) {
		writel(readl(mac1_reg) & ~swab32(MAC_ON | MAC_LOOP), mac1_reg);
		iounmap(mac1_reg);
		mac1_reg = NULL;
	}
	if (mac1_cntrs) {
		iounmap(mac1_cntrs);
		mac1_cntrs = NULL;
	}
	if (sf2_state.cfp_open) {
		for (n = 0; n < MAX_RULES_LIMIT; n++)
			cfp_bad += cfp_rule_del(sf2_state.cfp, n + 1) != 0;
		writel(sf2_state.was_cfp_ctl, sf2_state.cfp + CFP_CTL_REG);
		for (n = 0; n < CFP_UDF_COUNT; n++)
			writel(sf2_state.was_udf[n], sf2_state.cfp + CFP_UDF_SLICE1(n));
		(void)readl(sf2_state.cfp + CFP_CTL_REG);
		cfp_bad += readl(sf2_state.cfp + CFP_CTL_REG) != sf2_state.was_cfp_ctl;
		for (n = 0; n < CFP_UDF_COUNT; n++)
			cfp_bad += readl(sf2_state.cfp + CFP_UDF_SLICE1(n)) != sf2_state.was_udf[n];
		last_cfp_restored = cfp_bad;
		sf2_state.cfp_open = false;
	}
	if (sf2_state.open) {
		struct sw_psm_req req = {
			.reg = sf2_state.psm,
			.mask = SF2_PSM_PORT5,
			.val = sf2_state.was_psm,
		};

		writel(sf2_state.was_pctl5, sf2_state.pctl5);
		writel(sf2_state.was_ovr5, sf2_state.ovr5);
		writel(sf2_state.was_dis_learn, sf2_state.dis_learn);
		writel(sf2_state.was_hdr, sf2_state.hdr);
		stop_machine(sw_psm_update, &req, NULL);
		udelay(50);

		bad += readl(sf2_state.pctl5) != sf2_state.was_pctl5;
		bad += readl(sf2_state.ovr5) != sf2_state.was_ovr5;
		bad += readl(sf2_state.dis_learn) != sf2_state.was_dis_learn;
		bad += readl(sf2_state.hdr) != sf2_state.was_hdr;
		bad += (readl(sf2_state.psm) & SF2_PSM_PORT5) != (sf2_state.was_psm & SF2_PSM_PORT5);
		last_sf2_restored = bad;
		sf2_state.open = false;
	}
	if (sf2_state.p7_mib)
		iounmap(sf2_state.p7_mib);
	if (sf2_state.p5_mib)
		iounmap(sf2_state.p5_mib);
	for (n = 0; n < ARRAY_SIZE(sf2_state.lan_mib); n++)
		if (sf2_state.lan_mib[n])
			iounmap(sf2_state.lan_mib[n]);
	if (sf2_state.fc_drop)
		iounmap(sf2_state.fc_drop);
	if (sf2_state.fc_port)
		iounmap(sf2_state.fc_port);
	if (sf2_state.spdsts)
		iounmap(sf2_state.spdsts);
	if (sf2_state.lnksts)
		iounmap(sf2_state.lnksts);
	if (sf2_state.jumbo)
		iounmap(sf2_state.jumbo);
	if (sf2_state.cfp)
		iounmap(sf2_state.cfp);
	if (sf2_state.psm)
		iounmap(sf2_state.psm);
	if (sf2_state.dis_learn)
		iounmap(sf2_state.dis_learn);
	if (sf2_state.hdr)
		iounmap(sf2_state.hdr);
	if (sf2_state.ovr5)
		iounmap(sf2_state.ovr5);
	if (sf2_state.pctl5)
		iounmap(sf2_state.pctl5);
	memset(&sf2_state, 0, sizeof(sf2_state));
}

static int natc_submit(u32 op, const u32 key_w[4], u32 *pkts, u32 *bytes)
{
	u32 key_off = (op == 1 ? NATC_OP1_KEY : NATC_OP3_KEY) - CACHE;
	u32 cmd_off = (op == 1 ? NATC_OP1_CMD : NATC_OP3_CMD) - CACHE;
	u32 busy = op == 1 ? NATC_OP1_BUSY : NATC_OP3_BUSY;
	unsigned int i;

	if (!natc_regs)
		return -ENODEV;
	for (i = 0; i < 4; i++)
		writel(swab32(key_w[3 - i]), natc_regs + key_off + i * 4);
	writel(swab32(0x10U | op), natc_regs + cmd_off);
	for (i = 0; i < NATC_POLLS; i++) {
		if (!(swab32(readl(natc_regs + cmd_off)) & busy))
			break;
		udelay(1);
	}
	if (i == NATC_POLLS)
		return -ETIMEDOUT;
	if (op == 1) {
		if (pkts)
			*pkts = swab32(readl(natc_regs + NATC_OP1_PKTS - CACHE));
		if (bytes)
			*bytes = swab32(readl(natc_regs + NATC_OP1_BYTES - CACHE));
	}
	return 0;
}

static void natc_read_stats(u16 slot, const u32 key_w[4], u32 *pkts, u32 *bytes)
{
	const u32 *ctx_p;

	if (!natc_submit(1, key_w, pkts, bytes))
		return;
	sync_ram_from_dev(NATC_CTX_TABLE + (u32)slot * 64, 8);
	ctx_p = ram_ptr(NATC_CTX_TABLE + (u32)slot * 64);
	*pkts = swab32(ctx_p[0]) & 0xffffffU;
	*bytes = swab32(ctx_p[1]);
}

static __maybe_unused int natc_flow_add(const struct flow_spec *s, u32 handle, u16 *out_slot, u32 key_w[4])
{
	u32 ctx_w[16], cont_w[10], i;
	u16 base = flow_build(s, handle, key_w, ctx_w, cont_w), slot = base, step;
	u32 *key_p, *ctx_p, *cont_p;

	for (step = 0; step < 8; step++) {
		slot = (u16)(base + step);
		key_p = ram_ptr(NATC_KEY_TABLE + (u32)slot * 16);
		if (!(swab32(key_p[0]) & BIT(31)))
			break;
	}
	if (step == 8)
		return -ENOSPC;
	cont_w[0] = 0x80000000U | slot;

	ctx_p = ram_ptr(NATC_CTX_TABLE + (u32)slot * 64);
	cont_p = ram_ptr(NATC_CONT_TABLE + (u32)slot * 40);
	for (i = 0; i < 16; i++)
		ctx_p[i] = swab32(ctx_w[i]);
	for (i = 0; i < 10; i++)
		cont_p[i] = swab32(cont_w[i]);
	sync_ram_to_dev(NATC_CTX_TABLE + (u32)slot * 64, 64);
	sync_ram_to_dev(NATC_CONT_TABLE + (u32)slot * 40, 40);
	dma_wmb();

	key_p = ram_ptr(NATC_KEY_TABLE + (u32)slot * 16);
	for (i = 0; i < 4; i++)
		key_p[i] = swab32(key_w[i]);
	sync_ram_to_dev(NATC_KEY_TABLE + (u32)slot * 16, 16);
	if (slot < 7) {
		u32 *ext_p = ram_ptr(NATC_EXT_TABLE + (u32)slot * 16);

		for (i = 0; i < 4; i++)
			ext_p[i] = swab32(key_w[i]);
		sync_ram_to_dev(NATC_EXT_TABLE + (u32)slot * 16, 16);
	}
	dma_wmb();
	*out_slot = slot;
	return 0;
}

static void natc_flow_del(u16 slot, const u32 key_w[4])
{
	u32 *key_p = ram_ptr(NATC_KEY_TABLE + (u32)slot * 16);
	u32 *cont_p = ram_ptr(NATC_CONT_TABLE + (u32)slot * 40);
	int rc;

	memset(key_p, 0, 16);
	sync_ram_to_dev(NATC_KEY_TABLE + (u32)slot * 16, 16);
	if (slot < 7) {
		u32 *ext_p = ram_ptr(NATC_EXT_TABLE + (u32)slot * 16);

		memset(ext_p, 0, 16);
		sync_ram_to_dev(NATC_EXT_TABLE + (u32)slot * 16, 16);
	}
	dma_wmb();
	rc = natc_submit(1, key_w, NULL, NULL);
	if (!rc)
		(void)natc_submit(3, key_w, NULL, NULL);
	cont_p[0] = 0;
	sync_ram_to_dev(NATC_CONT_TABLE + (u32)slot * 40, 4);
	dma_wmb();
}

#if IS_ENABLED(CONFIG_BCM4908_RUNNER_DHD)
static bool dhd_match_netdev(const struct net_device *dev, u8 *radio_out, u8 *ifidx_out)
{
	unsigned int r, f;

	for (r = 0; r < DHD_MAX_RADIOS; r++) {
		if (!READ_ONCE(dhd_radios[r].attached))
			continue;
		for (f = 0; f < DHD_MAX_IFACES; f++) {
			if (rcu_dereference(dhd_radios[r].ifaces[f]) == dev) {
				*radio_out = (u8)r;
				*ifidx_out = (u8)f;
				return true;
			}
		}
	}
	return false;
}
#endif

static void nat_teardown_slot(unsigned int idx)
{
	struct nat_flow_entry *e = &flow_table[idx];
	u32 key[4], pkts = 0, bytes = 0, dpkts, dbytes;
	unsigned int cfp_rule;
	u16 slot;
	u8 in_p;
	bool has_cfp, to_wan;

	if (!e->active)
		return;
	in_p = e->in_sw_port;
	slot = e->natc_slot;
	has_cfp = e->has_cfp;
	to_wan = e->to_wan;
	cfp_rule = e->cfp_rule;
	memcpy(key, e->natc_key, sizeof(key));

	/* Delete CFP rule first so no new frames enter EMAC 1 for this flow */
	if (has_cfp && sf2_state.cfp_open) {
		(void)cfp_rule_del(sf2_state.cfp, cfp_rule);
		if (in_p < ARRAY_SIZE(cfp_port_refs) && cfp_port_refs[in_p])
			cfp_port_refs[in_p]--;
		cfp_update_ctl();
	}
	usleep_range(100, 200);

	/* Capture final NATC counters before evicting the hardware entry */
	if (READ_ONCE(nat_running) && natc_regs) {
		natc_read_stats(slot, key, &pkts, &bytes);
		dpkts = (pkts - e->last_pkts) & 0xffffffU;
		dbytes = bytes - e->last_bytes;
		if (dpkts) {
			if (to_wan) {
				atomic64_add(dpkts, &stat_hw_fwd_pkts);
				atomic64_add(dbytes, &stat_hw_fwd_bytes);
			} else {
				atomic64_add(dpkts, &stat_hw_rev_pkts);
				atomic64_add(dbytes, &stat_hw_rev_bytes);
			}
		}
	}

	natc_flow_del(slot, key);

	spin_lock_bh(&table_lock);
	memset(e, 0, sizeof(*e));
	if (active_flows)
		active_flows--;
	spin_unlock_bh(&table_lock);

	atomic64_inc(&stat_total_deleted);
}

static void ft_flush_work_fn(struct work_struct *work)
{
	u32 cur_gen = (u32)atomic_read(&ft_gen);
	unsigned int i;

	(void)work;
	mutex_lock(&hw_lock);
	if (READ_ONCE(nat_running)) {
		for (i = 0; i < MAX_RULES_LIMIT; i++)
			if (flow_table[i].active && flow_table[i].ft_gen != cur_gen)
				nat_teardown_slot(i);
	}
	mutex_unlock(&hw_lock);
}

#if IS_ENABLED(CONFIG_BCM4908_RUNNER_DHD)
static void *dhd_pool_alloc_pages_locked(u32 radio, u32 npages, dma_addr_t *phys_out)
{
	struct dhd_radio_state *r = &dhd_radios[radio];
	unsigned long page_idx;
	u32 off;
	void *ptr;

	if (!npages || npages > DHD_RADIO_PAGES || !ram_reserved || !rsvd_base)
		return NULL;
	page_idx = bitmap_find_next_zero_area(r->pool_bitmap, DHD_RADIO_PAGES, 0, npages, 0);
	if (page_idx >= DHD_RADIO_PAGES)
		return NULL;
	bitmap_set(r->pool_bitmap, page_idx, npages);
	off = FLOW_BYTES + DHD_POOL_OFF + radio * DHD_RADIO_SLICE + (u32)page_idx * PAGE_SIZE;
	ptr = (char *)rsvd_base + off;
	memset(ptr, 0, (size_t)npages * PAGE_SIZE);
	dma_wmb();
	*phys_out = flows_phys + off;
	return ptr;
}

static void dhd_pool_free_pages_locked(u32 radio, dma_addr_t phys, u32 npages)
{
	struct dhd_radio_state *r = &dhd_radios[radio];
	u32 base_phys = flows_phys + FLOW_BYTES + DHD_POOL_OFF + radio * DHD_RADIO_SLICE;
	u32 page_idx;

	if (!npages || phys < base_phys)
		return;
	page_idx = (u32)(phys - base_phys) / PAGE_SIZE;
	if (page_idx + npages > DHD_RADIO_PAGES)
		return;
	bitmap_clear(r->pool_bitmap, page_idx, npages);
}

/* The few long flowrings have their own place, so they take nothing from the
 * pool of a radio. NULL when all are taken, brcmfmac then asks for a short one.
 */
static void *dhd_long_alloc_locked(u32 radio, dma_addr_t *phys_out)
{
	unsigned int n = find_first_zero_bit(&dhd_long_used, DHD_LONG_RINGS);
	u32 off = FLOW_BYTES + DHD_LONG_OFF + n * DHD_LONG_BYTES;
	void *ptr;

	if (radio != DHD_LONG_RADIO || !READ_ONCE(dhd_long_rings) || n >= DHD_LONG_RINGS)
		return NULL;
	__set_bit(n, &dhd_long_used);
	ptr = (char *)rsvd_base + off;
	memset(ptr, 0, DHD_LONG_BYTES);
	dma_wmb();
	*phys_out = flows_phys + off;
	return ptr;
}

static void *dhd_alloc_ring(struct pci_dev *pdev, size_t size,
			    dma_addr_t *dma_handle, u32 *radio_idx_out)
{
	unsigned long flags;
	u32 radio, npages;
	void *ptr = NULL;

	if (!pdev || !pdev->bus || !size || !dma_handle || !radio_idx_out)
		return NULL;
	radio = (u32)pci_domain_nr(pdev->bus);
	if (radio >= DHD_MAX_RADIOS || !(READ_ONCE(dhd_radio_mask) & BIT(radio)))
		return NULL;

	npages = (u32)(ALIGN(size, PAGE_SIZE) / PAGE_SIZE);
	spin_lock_irqsave(&dhd_pool_lock, flags);
	if (!READ_ONCE(nat_running) || !ram_reserved || !rsvd_base)
		goto out;
	if (dhd_radios[radio].pdev && dhd_radios[radio].pdev != pdev)
		goto out;
	if (size == DHD_LONG_BYTES)
		ptr = dhd_long_alloc_locked(radio, dma_handle);
	else
		ptr = dhd_pool_alloc_pages_locked(radio, npages, dma_handle);
	if (!ptr)
		goto out;
	dhd_radios[radio].alloc_count++;
	dhd_radios[radio].pdev = pdev;
	*radio_idx_out = radio;
out:
	spin_unlock_irqrestore(&dhd_pool_lock, flags);
	return ptr;
}

static unsigned int dhd_poll_complete_rings_locked(void)
{
	unsigned int r, total = 0;
	u32 *ptrs;

	if (!ram_reserved || !rsvd_base)
		return 0;
	ptrs = ram_ptr(FLOW_BYTES + POINTERS);
	for (r = 0; r < DHD_MAX_RADIOS; r++) {
		struct dhd_radio_state *rs = &dhd_radios[r];
		unsigned int done = 0;

		if (!rs->attached || !rs->cpl_ring_virt)
			continue;
		while (done < DHD_CPL_RING_ENTRIES) {
			u32 *slot = (u32 *)((u8 *)rs->cpl_ring_virt + rs->cpl_rd_idx * 8U);
			u32 raw = READ_ONCE(slot[0]);
			u32 w0, type, pkt_idx;

			if ((raw & 3U) == 2U)
				break;
			dma_rmb();
			w0 = swab32(raw);
			type = (w0 >> 24) & 3U;
			if (type == 1U) {
				pkt_idx = w0 & 0x3fffU;
				atomic64_inc(&stat_dhd_tx_cpl);
				if (pkt_idx < DHD_TX_SLOTS &&
				    test_bit(pkt_idx, dhd_tx_slot_used) &&
				    dhd_tx_slot_radio[pkt_idx] == r) {
					ptrs[pkt_idx] = 0;
					clear_bit(pkt_idx, dhd_tx_slot_used);
				} else {
					atomic64_inc(&stat_dhd_bad_cpl);
				}
			}
			slot[1] = 0;
			slot[0] = 0x00000002U;
			rs->cpl_rd_idx = (rs->cpl_rd_idx + 1U) % DHD_CPL_RING_ENTRIES;
			done++;
		}
		if (done)
			dma_wmb();
		total += done;
	}
	return total;
}

static bool dhd_has_inflight_frid_locked(u32 radio, u16 frid)
{
	unsigned long idx;

	for_each_set_bit(idx, dhd_tx_slot_used, DHD_TX_SLOTS) {
		if (dhd_tx_slot_radio[idx] == radio && dhd_tx_slot_frid[idx] == frid)
			return true;
	}
	return false;
}

/* A CPU_TX packet that Runner drops because the flowring is full never
 * completes. pico 0 puts 0x8000 | slot into a list in RAM instead, eight at a
 * time, and moves the pointer after they arrived there (fw_C 527, 59c).
 * Without this every drop costs one of the slots that all stations share, and
 * with none left Linux cannot send to Wi-Fi at all.
 */
static void dhd_reclaim_dropped_locked(void)
{
	const u8 *list;
	unsigned int freed = 0;
	u32 wr;

	if (!mem_open || !ram_reserved || !rsvd_base)
		return;
	list = (const u8 *)ram_ptr(FLOW_BYTES + FREE_LIST);
	wr = swab32(readl(memory_at(&runner_mem, DHD_FREE_WRITE_PTR)));
	wr = (wr - (u32)(flows_phys + FLOW_BYTES + FREE_LIST)) / 2U;
	if (wr >= FREE_ENTRIES)
		return;
	dma_rmb();
	while (dhd_free_rd != wr) {
		unsigned int slot = ((list[dhd_free_rd * 2U] & 0x7fU) << 8) | list[dhd_free_rd * 2U + 1U];

		if (slot < DHD_TX_SLOTS && test_bit(slot, dhd_tx_slot_used)) {
			ram_ptr(FLOW_BYTES + POINTERS)[slot] = 0;
			clear_bit(slot, dhd_tx_slot_used);
			freed++;
		}
		dhd_free_rd = (dhd_free_rd + 1U) % FREE_ENTRIES;
	}
	if (freed) {
		dma_wmb();
		atomic64_add(freed, &stat_dhd_tx_dropped);
	}
}

/* Up to seven dropped slots wait in Runner's memory. They come by the list
 * later, so nobody else may give them back before that.
 */
static bool dhd_slot_in_local_list(unsigned int slot)
{
	unsigned int i, n;

	if (!mem_open)
		return false;
	n = (swab32(readl(memory_at(&runner_mem, DHD_FREE_LOCAL_PTR))) >> 16) & 0xffU;
	for (i = 0; i < min(n / 2U, 8U); i++) {
		u32 w = swab32(readl(memory_at(&runner_mem, DHD_FREE_LOCAL + i / 2U * 4U)));

		if (((i & 1U ? w : w >> 16) & 0x7fffU) == slot)
			return true;
	}
	return false;
}

static unsigned int dhd_reclaim_slots_locked(u32 radio, u16 frid, bool all_frids)
{
	u32 *ptrs = (ram_reserved && rsvd_base) ? ram_ptr(FLOW_BYTES + POINTERS) : NULL;
	unsigned int reclaimed = 0;
	unsigned long idx;

	dhd_reclaim_dropped_locked();
	for_each_set_bit(idx, dhd_tx_slot_used, DHD_TX_SLOTS) {
		if (dhd_tx_slot_radio[idx] != radio)
			continue;
		if (!all_frids && dhd_tx_slot_frid[idx] != frid)
			continue;
		if (dhd_slot_in_local_list(idx))
			continue;
		if (ptrs)
			ptrs[idx] = 0;
		clear_bit(idx, dhd_tx_slot_used);
		reclaimed++;
	}
	if (reclaimed) {
		if (ptrs)
			dma_wmb();
		atomic64_add(reclaimed, &stat_dhd_tx_reclaimed);
	}
	return reclaimed;
}

static void dhd_free_ring(struct pci_dev *pdev, size_t size,
			  void *cpu_addr, dma_addr_t dma_handle)
{
	struct dhd_radio_state *r;
	unsigned long flags;
	u32 radio, npages, i;

	(void)cpu_addr;
	if (!pdev || !pdev->bus || !size)
		return;
	radio = (u32)pci_domain_nr(pdev->bus);
	if (radio >= DHD_MAX_RADIOS)
		return;

	/* Reclaim any host TX slots the dongle discarded without D2H_TXCPL
	 * once FLOW_RING_DELETE_RESP has released this flowring buffer.
	 */
	spin_lock_irqsave(&dhd_tx_lock, flags);
	r = &dhd_radios[radio];
	if (r->flowrings) {
		for (i = 0; i < DHD_MAX_FLOWRINGS; i++) {
			struct dhd_tx_flowring *f = &r->flowrings[i];

			if (!f->active && f->ring_phys == dma_handle) {
				(void)dhd_poll_complete_rings_locked();
				(void)dhd_reclaim_slots_locked(radio, f->flow_ring_id, false);
				f->ring_phys = 0;
				break;
			}
		}
	}
	spin_unlock_irqrestore(&dhd_tx_lock, flags);

	npages = (u32)(ALIGN(size, PAGE_SIZE) / PAGE_SIZE);
	spin_lock_irqsave(&dhd_pool_lock, flags);
	if (size == DHD_LONG_BYTES)
		__clear_bit((dma_handle - flows_phys - FLOW_BYTES - DHD_LONG_OFF) / DHD_LONG_BYTES, &dhd_long_used);
	else
		dhd_pool_free_pages_locked(radio, dma_handle, npages);
	if (dhd_radios[radio].alloc_count)
		dhd_radios[radio].alloc_count--;
	if (!dhd_radios[radio].alloc_count && !dhd_radios[radio].attached)
		dhd_radios[radio].pdev = NULL;
	spin_unlock_irqrestore(&dhd_pool_lock, flags);
}

static unsigned int dhd_poll_complete_rings(void)
{
	unsigned long flags;
	unsigned int done;

	if (!READ_ONCE(dhd_attached_count))
		return 0;
	spin_lock_irqsave(&dhd_tx_lock, flags);
	done = dhd_poll_complete_rings_locked();
	spin_unlock_irqrestore(&dhd_tx_lock, flags);
	return done;
}

static int dhd_cpu_tx_wait_space_locked(void)
{
	void __iomem *at = memory_at(&runner_mem, DHD_CPU_TX_QUEUE_BASE + (u32)dhd_cpu_tx_wr_idx * 8U);
	u8 next_wr = (dhd_cpu_tx_wr_idx + 1U) & 0xfU;
	unsigned int tries;

	if (!at || !mem_open || !runner_regs[0])
		return -ENODEV;
	for (tries = 0; tries < 200U; tries++) {
		u8 rd = (u8)((swab32(readl(memory_at(&runner_mem, 0x46478U))) >> 8) & 0xfU);

		if (rd != next_wr && !(swab32(readl(at)) & BIT(31)))
			return 0;
		udelay(1);
	}
	return -EBUSY;
}

/* Sub-op 1 invalidates the CAM key. Sub-op 0 walks pending descriptors,
 * adjusts the shared FPM count and rewinds both dongle indices. Never issue
 * it while the dongle can still fetch entries from the old ring.
 */
static int dhd_invalidate_locked(u32 radio, u16 flow_ring_id)
{
	void __iomem *at;
	u32 w0, w1;
	unsigned int wait;
	int err;

	err = dhd_cpu_tx_wait_space_locked();
	if (err)
		return err;
	at = memory_at(&runner_mem, DHD_CPU_TX_QUEUE_BASE + (u32)dhd_cpu_tx_wr_idx * 8U);
	w0 = 0xf0000000U;
	w1 = 0x0eU |
	     (((u32)flow_ring_id & 0x3ffU) << 18) |
	     ((radio & 3U) << 28) |
	     BIT(30);
	writel(swab32(w1), at + 4);
	writel(swab32(w0), at);
	(void)readl(at);
	writel(swab32(WAKE_PICO), runner_regs[0] + WAKEUP);
	dhd_cpu_tx_wr_idx = (dhd_cpu_tx_wr_idx + 1U) & 0xfU;

	for (wait = 0; wait < 500U; wait++) {
		if (!(swab32(readl(at)) & BIT(31)))
			return 0;
		udelay(1);
	}
	return -ETIMEDOUT;
}

static bool dhd_key_cached(u32 base, u16 key)
{
	unsigned int i;

	for (i = 0; i < 32; i += 4) {
		u32 keys = swab32(readl(memory_at(&runner_mem, base + i)));

		if ((keys >> 16) == key || (keys & 0xffff) == key)
			return true;
	}
	return false;
}

/* Producers have stopped. The PCIe device still owns RD and can still
 * observe WR until FLOW_RING_DELETE completes. brcmf_commonring_config()
 * initializes both for the next generation before FLOW_RING_CREATE.
 */
static void dhd_disable_flowring_locked(u32 radio, struct dhd_tx_flowring *f)
{
	struct dhd_radio_state *r = &dhd_radios[radio];
	u16 id = f->flow_ring_id, key = (radio << 10) | id;
	u32 *entry = (u32 *)r->tx_mgmt_virt + id * 4U;
	int err;

	if (!READ_ONCE(nat_running) || !mem_open || !runner_regs[0])
		return;

	/* Disable cache refills as well as invalidating the current entry.
	 * The firmware checks bit 1 in word 2 on both hits and misses.
	 */
	WRITE_ONCE(entry[2], swab32(((u32)f->items << 16) | BIT(1)));
	dma_wmb();
	err = dhd_invalidate_locked(radio, id);
	if (!err && (dhd_key_cached(DHD_FLRING_LKP_DS, key) ||
		     dhd_key_cached(DHD_FLRING_LKP_US, key)))
		err = -EIO;
	f->disable_failed = !!err;
	if (err) {
		atomic64_inc(&stat_dhd_disable_fail);
		pr_err_ratelimited("ac86u_runner_nat: DHD disable radio=%u frid=%u failed: %d\n",
				   radio, id, err);
	}
}

static int dhd_tx_flowring_create(struct pci_dev *pdev, u16 flowid,
				  u8 ifidx, const u8 da[6], u8 prio,
				  dma_addr_t ring_phys, u16 items)
{
	struct dhd_radio_state *r;
	unsigned long flags;
	u32 radio;
	u16 flow_ring_id;
	u32 *entry;

	if (!pdev || !pdev->bus || !da || flowid >= DHD_MAX_FLOWRINGS)
		return -EINVAL;
	radio = (u32)pci_domain_nr(pdev->bus);
	if (radio >= DHD_MAX_RADIOS)
		return -EINVAL;
	flow_ring_id = flowid + DHD_FLOW_RING_IDSTART;

	spin_lock_irqsave(&dhd_tx_lock, flags);
	r = &dhd_radios[radio];
	if (!r->attached || !r->tx_mgmt_virt || !r->flowrings) {
		spin_unlock_irqrestore(&dhd_tx_lock, flags);
		return -ENODEV;
	}
	/* Never post to an old DMA base if a previous invalidation failed. */
	if (r->flowrings[flowid].disable_failed) {
		dhd_disable_flowring_locked(radio, &r->flowrings[flowid]);
		if (r->flowrings[flowid].disable_failed) {
			spin_unlock_irqrestore(&dhd_tx_lock, flags);
			return -EIO;
		}
	}

	entry = (u32 *)((u8 *)r->tx_mgmt_virt + (u32)flow_ring_id * 16U);
	entry[0] = swab32((u32)ring_phys);
	entry[1] = 0;
	entry[2] = swab32(((u32)items) << 16);
	entry[3] = 0;
	dma_wmb();

	if (!r->flowrings[flowid].active)
		r->active_flowrings++;
	r->flowrings[flowid].active = true;
	r->flowrings[flowid].ifidx = ifidx;
	r->flowrings[flowid].prio = prio;
	memcpy(r->flowrings[flowid].da, da, ETH_ALEN);
	r->flowrings[flowid].flow_ring_id = flow_ring_id;
	r->flowrings[flowid].ring_phys = ring_phys;
	r->flowrings[flowid].items = items;
	spin_unlock_irqrestore(&dhd_tx_lock, flags);

	pr_debug("ac86u_runner_nat: DHD TX flowring created radio=%u flowid=%u frid=%u ifidx=%u prio=%u da=%pM phys=%08x items=%u\n",
		radio, flowid, flow_ring_id, ifidx, prio, da, (u32)ring_phys, items);
	return 0;
}

/* Called in process context after RING_CLOSING, before submitting the
 * dongle's delete request. Serialize with installation of reverse rules.
 */
static void dhd_tx_flowring_delete(struct pci_dev *pdev, u16 flowid)
{
	struct dhd_radio_state *r;
	struct dhd_tx_flowring *f;
	unsigned long flags;
	u32 radio, i, wait;
	u16 frid;

	if (!pdev || !pdev->bus || flowid >= DHD_MAX_FLOWRINGS)
		return;
	radio = (u32)pci_domain_nr(pdev->bus);
	if (radio >= DHD_MAX_RADIOS)
		return;

	mutex_lock(&hw_lock);
	r = &dhd_radios[radio];
	spin_lock_irqsave(&dhd_tx_lock, flags);
	if (!r->flowrings || !r->flowrings[flowid].active) {
		spin_unlock_irqrestore(&dhd_tx_lock, flags);
		goto out;
	}
	f = &r->flowrings[flowid];
	frid = f->flow_ring_id;
	f->active = false;
	r->active_flowrings--;
	spin_unlock_irqrestore(&dhd_tx_lock, flags);

	/* Drop ingress steering before retiring the target. Deferred GC can
	 * otherwise leave NATC pointing at a freed or reassigned ring.
	 */
	for (i = 0; i < MAX_RULES_LIMIT; i++) {
		struct nat_flow_entry *e = &flow_table[i];

		if (e->active && e->to_wifi &&
		    e->wifi_radio == radio && e->wifi_flow_ring_id == frid)
			nat_teardown_slot(i);
	}

	spin_lock_irqsave(&dhd_tx_lock, flags);
	dhd_disable_flowring_locked(radio, f);
	spin_unlock_irqrestore(&dhd_tx_lock, flags);

	/* Give already-queued host TX frames a short window to complete normally
	 * via D2H_TXCPL before the dongle receives FLOW_RING_DELETE.
	 */
	for (wait = 0; wait < 100U; wait++) {
		bool pending;

		spin_lock_irqsave(&dhd_tx_lock, flags);
		(void)dhd_poll_complete_rings_locked();
		pending = dhd_has_inflight_frid_locked(radio, frid);
		spin_unlock_irqrestore(&dhd_tx_lock, flags);
		if (!pending)
			break;
		usleep_range(200, 400);
	}
	if (READ_ONCE(nat_running) && mem_open && r->attached &&
	    r->r2d_wr_arr_virt && r->r2d_rd_arr_virt)
		pr_debug("ac86u_runner_nat: DHD retiring radio=%u frid=%u wr=%u rd=%u in_use=%u\n",
			radio, frid,
			le16_to_cpu(READ_ONCE(((__le16 *)r->r2d_wr_arr_virt)[frid])),
			le16_to_cpu(READ_ONCE(((__le16 *)r->r2d_rd_arr_virt)[frid])),
			swab32(readl(memory_at(&runner_mem, DHD_TX_POST_THRESH))) & 0xffff);
out:
	mutex_unlock(&hw_lock);
}

static int dhd_tx_xmit(struct pci_dev *pdev, u16 flowid, u8 ifidx,
		       u8 prio, struct sk_buff *skb)
{
	struct dhd_radio_state *r;
	unsigned long flags, pkt_idx;
	u32 radio, slot_off, slot_phys, w0, w1;
	u8 *slot_virt;
	void __iomem *at;
	int err;

	if (!pdev || !pdev->bus || !skb || flowid >= DHD_MAX_FLOWRINGS)
		return -EINVAL;
	if (skb->len < ETH_HLEN || skb->len > DHD_TX_MAX_FRAME)
		return -EINVAL;
	radio = (u32)pci_domain_nr(pdev->bus);
	if (radio >= DHD_MAX_RADIOS)
		return -EINVAL;

	spin_lock_irqsave(&dhd_tx_lock, flags);
	r = &dhd_radios[radio];
	if (!READ_ONCE(nat_running) || !r->attached || !r->flowrings ||
	    !r->flowrings[flowid].active || !ram_reserved || !rsvd_base) {
		spin_unlock_irqrestore(&dhd_tx_lock, flags);
		return -ENODEV;
	}

	(void)dhd_poll_complete_rings_locked();
	pkt_idx = find_first_zero_bit(dhd_tx_slot_used, DHD_TX_SLOTS);
	if (pkt_idx >= DHD_TX_SLOTS) {
		dhd_reclaim_dropped_locked();
		pkt_idx = find_first_zero_bit(dhd_tx_slot_used, DHD_TX_SLOTS);
	}
	/* brcmfmac retries after dropping its commonring lock. Let the
	 * completion timer and the other radio run instead of polling
	 * with interrupts disabled while all host slots are occupied.
	 */
	if (pkt_idx >= DHD_TX_SLOTS) {
		atomic64_inc(&stat_dhd_slot_busy);
		spin_unlock_irqrestore(&dhd_tx_lock, flags);
		return -EBUSY;
	}

	err = dhd_cpu_tx_wait_space_locked();
	if (err) {
		if (err == -EBUSY)
			atomic64_inc(&stat_dhd_queue_busy);
		spin_unlock_irqrestore(&dhd_tx_lock, flags);
		return err;
	}

	slot_off = FLOW_BYTES + DHD_TX_BUF_OFF + (u32)pkt_idx * DHD_TX_SLOT_SIZE;
	slot_virt = (u8 *)rsvd_base + slot_off;
	slot_phys = flows_phys + slot_off;
	if (skb_copy_bits(skb, 0, slot_virt + DHD_TX_HEADROOM, skb->len)) {
		spin_unlock_irqrestore(&dhd_tx_lock, flags);
		return -EFAULT;
	}

	dhd_tx_slot_radio[pkt_idx] = radio;
	dhd_tx_slot_frid[pkt_idx] = (u16)(flowid + DHD_FLOW_RING_IDSTART);
	set_bit(pkt_idx, dhd_tx_slot_used);
	ram_ptr(FLOW_BYTES + POINTERS)[pkt_idx] = swab32(slot_phys + DHD_TX_HEADROOM);
	dma_wmb();

	at = memory_at(&runner_mem, DHD_CPU_TX_QUEUE_BASE + (u32)dhd_cpu_tx_wr_idx * 8U);
	w1 = ((u32)pkt_idx & 0x3fffU) |
	     ((((u32)flowid + DHD_FLOW_RING_IDSTART) & 0x3ffU) << 14) |
	     ((radio & 3U) << 24) |
	     (((u32)ifidx & 0xfU) << 26);
	w0 = 0xb3400000U | (((u32)prio & 7U) << 19) | (skb->len & 0xfffU);
	writel(swab32(w1), at + 4);
	writel(swab32(w0), at);
	(void)readl(at);
	writel(swab32(WAKE_PICO), runner_regs[0] + WAKEUP);
	dhd_cpu_tx_wr_idx = (dhd_cpu_tx_wr_idx + 1U) & 0xfU;
	atomic64_inc(&stat_dhd_tx_xmit);
	spin_unlock_irqrestore(&dhd_tx_lock, flags);
	return 0;
}

static bool dhd_lookup_flowring(u8 radio, u8 ifidx, const u8 da[ETH_ALEN],
				u16 *flow_ring_id_out, u8 *prio_out)
{
	struct dhd_radio_state *r;
	unsigned long flags;
	unsigned int i;
	bool found = false;
	u16 best_frid = 0;
	u8 best_prio = 0xff;

	if (radio >= DHD_MAX_RADIOS)
		return false;
	spin_lock_irqsave(&dhd_tx_lock, flags);
	r = &dhd_radios[radio];
	if (r->attached && r->flowrings) {
		for (i = 0; i < DHD_MAX_FLOWRINGS; i++) {
			const struct dhd_tx_flowring *f = &r->flowrings[i];

			if (!f->active || f->ifidx != ifidx || !ether_addr_equal(f->da, da))
				continue;
			if (!found || f->prio < best_prio) {
				best_frid = f->flow_ring_id;
				best_prio = f->prio;
				found = true;
				if (best_prio == 0)
					break;
			}
		}
	}
	spin_unlock_irqrestore(&dhd_tx_lock, flags);
	if (found) {
		*flow_ring_id_out = best_frid;
		*prio_out = best_prio;
	}
	return found;
}

static int dhd_pcie_bar2_open(u32 radio)
{
	struct dhd_radio_state *r = &dhd_radios[radio];
	u32 base = (radio ? PCIE1_BASE : PCIE0_BASE) + PCIE_MISC_OFF;
	void __iomem *misc;
	u32 bar1, b2_lo, b2_hi, rm_lo, rm_hi;

	if (r->bar2_programmed)
		return 0;
	misc = ioremap(base, 0x100);
	if (!misc)
		return -ENOMEM;

	bar1 = readl(misc + PCIE_RC_BAR1_LO);
	b2_lo = readl(misc + PCIE_RC_BAR2_LO);
	b2_hi = readl(misc + PCIE_RC_BAR2_HI);
	rm_lo = readl(misc + PCIE_UBUS_BAR2_LO);
	rm_hi = readl(misc + PCIE_UBUS_BAR2_HI);

	if (b2_lo == PCIE_BAR2_UBUS_CFG && b2_hi == 0 &&
	    rm_lo == PCIE_BAR2_UBUS_REMAP && rm_hi == 0) {
		pr_info("ac86u_runner_nat: PCIe%u BAR2 already mapped (bar1=%08x bar2=%08x remap=%08x)\n",
			radio, bar1, b2_lo, rm_lo);
		iounmap(misc);
		return 0;
	}
	if ((b2_lo & 0x1fU) != 0) {
		pr_err("ac86u_runner_nat: PCIe%u BAR2 in use (bar1=%08x bar2=%08x remap=%08x)\n",
		       radio, bar1, b2_lo, rm_lo);
		iounmap(misc);
		return -EBUSY;
	}

	r->was_bar2_lo = b2_lo;
	r->was_bar2_hi = b2_hi;
	r->was_remap_lo = rm_lo;
	r->was_remap_hi = rm_hi;

	writel(PCIE_BAR2_UBUS_CFG, misc + PCIE_RC_BAR2_LO);
	writel(0, misc + PCIE_RC_BAR2_HI);
	writel(PCIE_BAR2_UBUS_REMAP, misc + PCIE_UBUS_BAR2_LO);
	writel(0, misc + PCIE_UBUS_BAR2_HI);
	b2_lo = readl(misc + PCIE_RC_BAR2_LO);
	rm_lo = readl(misc + PCIE_UBUS_BAR2_LO);
	iounmap(misc);

	r->bar2_programmed = true;
	pr_info("ac86u_runner_nat: PCIe%u BAR2 mapped at runtime (bar1=%08x bar2=%08x remap=%08x)\n",
		radio, bar1, b2_lo, rm_lo);
	return 0;
}

static void dhd_pcie_bar2_close(u32 radio)
{
	struct dhd_radio_state *r = &dhd_radios[radio];
	u32 base = (radio ? PCIE1_BASE : PCIE0_BASE) + PCIE_MISC_OFF;
	void __iomem *misc;

	if (!r->bar2_programmed)
		return;
	misc = ioremap(base, 0x100);
	if (misc) {
		writel(r->was_remap_hi, misc + PCIE_UBUS_BAR2_HI);
		writel(r->was_remap_lo, misc + PCIE_UBUS_BAR2_LO);
		writel(r->was_bar2_hi, misc + PCIE_RC_BAR2_HI);
		writel(r->was_bar2_lo, misc + PCIE_RC_BAR2_LO);
		(void)readl(misc + PCIE_RC_BAR2_LO);
		iounmap(misc);
	}
	r->bar2_programmed = false;
}

static int dhd_rx_attach(struct pci_dev *pdev,
			 const struct bcm4908_runner_dhd_rx_cfg *cfg,
			 struct bcm4908_runner_dhd_wakeup *wakeup_out)
{
	struct dhd_radio_state *r;
	struct dhd_tx_flowring *flowrings = NULL;
	void *tx_mgmt_virt = NULL, *cpl_ring_virt = NULL;
	dma_addr_t tx_mgmt_phys = 0, cpl_ring_phys = 0;
	unsigned long flags;
	u32 radio, cb, ca, rp, cpl, i;
	u32 *alloc_toks = NULL;
	int err = 0;

	if (!pdev || !cfg || !wakeup_out || cfg->radio_idx >= DHD_MAX_RADIOS)
		return -EINVAL;
	if (cfg->rx_post_items != DHD_RX_POST_ITEMS ||
	    cfg->rx_cpl_items != DHD_RX_POST_ITEMS ||
	    cfg->tx_cpl_items != DHD_RX_POST_ITEMS ||
	    !cfg->rx_post_virt || !cfg->r2d_wr_arr_virt || !cfg->r2d_rd_arr_virt)
		return -EINVAL;

	radio = cfg->radio_idx;
	alloc_toks = kmalloc_array(DHD_RX_PREFILL, sizeof(u32), GFP_KERNEL);
	flowrings = kcalloc(DHD_MAX_FLOWRINGS, sizeof(*flowrings), GFP_KERNEL);
	if (!alloc_toks || !flowrings) {
		kfree(alloc_toks);
		kfree(flowrings);
		return -ENOMEM;
	}

	mutex_lock(&hw_lock);
	if (!READ_ONCE(nat_running) || !fpm || !mem_open) {
		err = -ENODEV;
		goto out_unlock;
	}
	r = &dhd_radios[radio];
	if (r->attached) {
		err = -EBUSY;
		goto out_unlock;
	}

	spin_lock_irqsave(&dhd_pool_lock, flags);
	tx_mgmt_virt = dhd_pool_alloc_pages_locked(radio, DHD_TX_MGMT_PAGES, &tx_mgmt_phys);
	if (tx_mgmt_virt)
		cpl_ring_virt = dhd_pool_alloc_pages_locked(radio, 1, &cpl_ring_phys);
	if (!cpl_ring_virt && tx_mgmt_virt) {
		dhd_pool_free_pages_locked(radio, tx_mgmt_phys, DHD_TX_MGMT_PAGES);
		tx_mgmt_virt = NULL;
	}
	spin_unlock_irqrestore(&dhd_pool_lock, flags);
	if (!tx_mgmt_virt || !cpl_ring_virt) {
		err = -ENOMEM;
		goto out_unlock;
	}

	err = dhd_pcie_bar2_open(radio);
	if (err)
		goto out_free_pool;

	/* Initialize DHD_COMPLETE_RING slots with empty marker (byte 0 = 0x02) */
	for (i = 0; i < DHD_CPL_RING_ENTRIES; i++) {
		u32 *slot = (u32 *)((u8 *)cpl_ring_virt + i * 8U);

		slot[0] = 0x00000002U;
		slot[1] = 0;
	}
	dma_wmb();

	/* Pre-allocate 1023 FPM Pool 1 buffers (2048 B each) for H2D_RXPOST */
	for (i = 0; i < DHD_RX_PREFILL; i++) {
		u32 fpm_tok = readl(fpm + FPM_POOL1_ALLOC_MAX);
		u32 pool, idx, rdp_tok, buf_phys;
		u32 *desc = (u32 *)((u8 *)cfg->rx_post_virt + i * 32U);

		if (!(fpm_tok & BIT(31))) {
			while (i--)
				writel(alloc_toks[i], fpm + FPM_FREE_TOKEN);
			dhd_pcie_bar2_close(radio);
			err = -ENOMEM;
			goto out_free_pool;
		}
		alloc_toks[i] = fpm_tok;
		pool = (fpm_tok >> 29) & 1U;
		idx = (fpm_tok >> 12) & 0x1ffffU;
		rdp_tok = idx | (pool << 17);
		buf_phys = buffers_phys + (pool ? (16U << 20) : 0U) + idx * 256U;

		desc[0] = 0x00000011U | (radio << 8);
		desc[1] = swab32(rdp_tok | 0x340000U);
		desc[2] = 0x08000000U;
		desc[3] = 0;
		desc[4] = 0;
		desc[5] = 0;
		desc[6] = buf_phys + DHD_RX_HEADROOM_OFF;
		desc[7] = 0;
	}
	dma_wmb();

	/* Initialize shared Runner DHD TX SRAM state once on first radio attach */
	if (dhd_attached_count == 0) {
		for (i = 0; i < 32U; i += 4U) {
			void __iomem *ds = memory_at(&runner_mem, DHD_FLRING_LKP_DS + i);
			void __iomem *us = memory_at(&runner_mem, DHD_FLRING_LKP_US + i);

			if (ds)
				writel(readl(ds) | 0x00800080U, ds);
			if (us)
				writel(readl(us) | 0x00800080U, us);
		}
		for (i = 0; i < 48U; i += 4U) {
			writel(0, memory_at(&runner_mem, DHD_DS_TX_POST_BUF + i));
			writel(0, memory_at(&runner_mem, DHD_US_TX_POST_BUF + i));
		}
		/* TX_POST descriptor template: byte 0 = 0x0f (MSGBUF_TYPE_TX_POST), byte 0x17 = 1 (seg_cnt) */
		writel(0x0000000fU, memory_at(&runner_mem, DHD_DS_TX_POST_BUF + 0x00));
		writel(0x01000000U, memory_at(&runner_mem, DHD_DS_TX_POST_BUF + 0x14));
		writel(0x0000000fU, memory_at(&runner_mem, DHD_US_TX_POST_BUF + 0x00));
		writel(0x01000000U, memory_at(&runner_mem, DHD_US_TX_POST_BUF + 0x14));
		/* Threshold BE16 = 0x1000 (4096), in-flight counter BE16 = 0 */
		writel(0x00000010U, memory_at(&runner_mem, DHD_TX_POST_THRESH));
	}

	/* Program DHD_COMPLETE_RING descriptor in Runner SRAM (0x1aa40 + radio*16) */
	cpl = DHD_CPL_RING_DESC_BASE + radio * 16U;
	writel(swab32((u32)cpl_ring_phys), memory_at(&runner_mem, cpl + 0x00));
	writel(swab32(DHD_CPL_RING_ENTRIES), memory_at(&runner_mem, cpl + 0x04));
	writel(swab32((u32)cpl_ring_phys), memory_at(&runner_mem, cpl + 0x08));
	writel(swab32((u32)cpl_ring_phys + (DHD_CPL_RING_ENTRIES - 1U) * 8U),
	       memory_at(&runner_mem, cpl + 0x0c));

	/* Program DHD_RADIO_INSTANCE_COMMON_B_DATA[radio] (0x46200 + radio*64) */
	cb = DHD_COMMON_B_BASE + radio * 64U;
	writel(swab32(cfg->dongle_wakeup_reg), memory_at(&runner_mem, cb + 0x00));
	writel(swab32(cfg->r2d_wr_arr_phys), memory_at(&runner_mem, cb + 0x04));
	writel(swab32(cfg->d2r_rd_arr_phys + 2U), memory_at(&runner_mem, cb + 0x08));
	writel(swab32(cfg->r2d_rd_arr_phys), memory_at(&runner_mem, cb + 0x0c));
	writel(swab32(cfg->d2r_wr_arr_phys + 2U), memory_at(&runner_mem, cb + 0x10));
	writel(swab32(cfg->rx_post_phys), memory_at(&runner_mem, cb + 0x14));
	writel(swab32(cfg->tx_cpl_phys), memory_at(&runner_mem, cb + 0x18));
	writel(swab32(cfg->rx_cpl_phys), memory_at(&runner_mem, cb + 0x1c));
	writel(swab32((u32)tx_mgmt_phys), memory_at(&runner_mem, cb + 0x20));
	writel(DHD_RX_PREFILL, memory_at(&runner_mem, cb + 0x24));
	writel(0, memory_at(&runner_mem, cb + 0x28));
	writel(cfg->add_llcsnap ? (1U << 24) : 0U, memory_at(&runner_mem, cb + 0x2c));

	/* Program DHD_RADIO_INSTANCE_COMMON_A_DATA[radio] (0x031c0 + radio*16) */
	ca = DHD_COMMON_A_BASE + radio * 16U;
	writel(swab32(cfg->dongle_wakeup_reg), memory_at(&runner_mem, ca + 0x00));
	writel(0, memory_at(&runner_mem, ca + 0x04));
	writel(0, memory_at(&runner_mem, ca + 0x08));
	writel(0, memory_at(&runner_mem, ca + 0x0c));

	/* Program H2D_RXPOST refill template in Runner SRAM (0x5a300 + radio*32) */
	rp = DHD_RX_POST_BUF_BASE + radio * 32U;
	writel(0x00000011U | (radio << 8), memory_at(&runner_mem, rp + 0x00));
	writel(0, memory_at(&runner_mem, rp + 0x04));
	writel(0x08000000U, memory_at(&runner_mem, rp + 0x08));
	for (i = 0x0c; i < 0x20; i += 4U)
		writel(0, memory_at(&runner_mem, rp + i));

	/* Publish H2D_RXPOST write index = 1023 (0x03ff) in host idxbuf */
	((__le16 *)cfg->r2d_wr_arr_virt)[1] = cpu_to_le16(DHD_RX_PREFILL);
	dma_wmb();

	spin_lock_irqsave(&dhd_tx_lock, flags);
	r->pdev = pdev;
	r->dongle_wakeup_reg = cfg->dongle_wakeup_reg;
	r->r2d_wr_arr_phys = cfg->r2d_wr_arr_phys;
	r->r2d_rd_arr_phys = cfg->r2d_rd_arr_phys;
	r->d2r_wr_arr_phys = cfg->d2r_wr_arr_phys;
	r->d2r_rd_arr_phys = cfg->d2r_rd_arr_phys;
	r->r2d_wr_arr_virt = cfg->r2d_wr_arr_virt;
	r->r2d_rd_arr_virt = cfg->r2d_rd_arr_virt;
	r->rx_post_phys = cfg->rx_post_phys;
	r->rx_cpl_phys = cfg->rx_cpl_phys;
	r->tx_cpl_phys = cfg->tx_cpl_phys;
	r->rx_post_virt = cfg->rx_post_virt;
	r->tx_mgmt_virt = tx_mgmt_virt;
	r->tx_mgmt_phys = tx_mgmt_phys;
	r->cpl_ring_virt = cpl_ring_virt;
	r->cpl_ring_phys = cpl_ring_phys;
	r->cpl_rd_idx = 0;
	r->flowrings = flowrings;
	r->active_flowrings = 0;
	WRITE_ONCE(r->attached, true);
	spin_unlock_irqrestore(&dhd_tx_lock, flags);
	flowrings = NULL;
	WRITE_ONCE(dhd_attached_count, dhd_attached_count + 1U);

	wakeup_out->rx_cpl_reg = RUNNER_BASE + 0x9a004U;
	wakeup_out->rx_cpl_val = swab32(40U + radio);
	wakeup_out->tx_cpl_reg = RUNNER_BASE + 0x99004U;
	wakeup_out->tx_cpl_val = swab32(16U + radio);

	pr_info("ac86u_runner_nat: DHD RX+TX attached radio=%u wakeup=%08x rxpost=%08x rxcpl=%08x txcpl=%08x mgmt=%08x cpl=%08x llcsnap=%u\n",
		radio, cfg->dongle_wakeup_reg, cfg->rx_post_phys, cfg->rx_cpl_phys,
		cfg->tx_cpl_phys, (u32)tx_mgmt_phys, (u32)cpl_ring_phys,
		cfg->add_llcsnap ? 1U : 0U);
	goto out_unlock;

out_free_pool:
	spin_lock_irqsave(&dhd_pool_lock, flags);
	if (cpl_ring_virt)
		dhd_pool_free_pages_locked(radio, cpl_ring_phys, 1);
	if (tx_mgmt_virt)
		dhd_pool_free_pages_locked(radio, tx_mgmt_phys, DHD_TX_MGMT_PAGES);
	spin_unlock_irqrestore(&dhd_pool_lock, flags);
out_unlock:
	mutex_unlock(&hw_lock);
	kfree(alloc_toks);
	kfree(flowrings);
	return err;
}

static void dhd_rx_detach(struct pci_dev *pdev)
{
	struct dhd_radio_state *r;
	struct dhd_tx_flowring *flowrings = NULL;
	dma_addr_t tx_mgmt_phys = 0, cpl_ring_phys = 0;
	unsigned long flags;
	u32 radio, i;

	if (!pdev || !pdev->bus)
		return;
	radio = (u32)pci_domain_nr(pdev->bus);
	if (radio >= DHD_MAX_RADIOS)
		return;

	mutex_lock(&hw_lock);
	r = &dhd_radios[radio];
	if (!r->attached) {
		dhd_pcie_bar2_close(radio);
		mutex_unlock(&hw_lock);
		return;
	}
	/* brcmfmac has reset the radio. Shut its window first, so no late
	 * doorbell can wake Runner while its rings go away.
	 */
	dhd_pcie_bar2_close(radio);
	for (i = 0; i < MAX_RULES_LIMIT; i++)
		if (flow_table[i].active &&
		    (flow_table[i].from_wifi || flow_table[i].to_wifi) &&
		    flow_table[i].wifi_radio == radio)
			nat_teardown_slot(i);

	spin_lock_irqsave(&dhd_tx_lock, flags);
	if (r->flowrings) {
		for (i = 0; i < DHD_MAX_FLOWRINGS; i++) {
			if (r->flowrings[i].active) {
				dhd_disable_flowring_locked(radio, &r->flowrings[i]);
				r->flowrings[i].active = false;
			}
		}
		flowrings = r->flowrings;
		r->flowrings = NULL;
	}
	(void)dhd_poll_complete_rings_locked();
	(void)dhd_reclaim_slots_locked(radio, 0, true);
	WRITE_ONCE(r->attached, false);
	r->active_flowrings = 0;
	tx_mgmt_phys = r->tx_mgmt_phys;
	cpl_ring_phys = r->cpl_ring_phys;
	r->tx_mgmt_virt = NULL;
	r->tx_mgmt_phys = 0;
	r->cpl_ring_virt = NULL;
	r->cpl_ring_phys = 0;
	r->r2d_wr_arr_virt = NULL;
	r->r2d_rd_arr_virt = NULL;
	spin_unlock_irqrestore(&dhd_tx_lock, flags);

	if (dhd_attached_count)
		WRITE_ONCE(dhd_attached_count, dhd_attached_count - 1U);
	for (i = 0; i < DHD_MAX_IFACES; i++)
		RCU_INIT_POINTER(r->ifaces[i], NULL);
	/* Leave the radio's addresses in Runner's memory, rx_attach writes new
	 * ones. A wakeup that is still pending then finds old rings in the
	 * reserved RAM. With zeros there Runner would read its indices at
	 * physical address 0 and write to it.
	 */
	spin_lock_irqsave(&dhd_pool_lock, flags);
	if (cpl_ring_phys)
		dhd_pool_free_pages_locked(radio, cpl_ring_phys, 1);
	if (tx_mgmt_phys)
		dhd_pool_free_pages_locked(radio, tx_mgmt_phys, DHD_TX_MGMT_PAGES);
	if (!r->alloc_count)
		r->pdev = NULL;
	spin_unlock_irqrestore(&dhd_pool_lock, flags);

	mutex_unlock(&hw_lock);
	synchronize_rcu();
	kfree(flowrings);
	pr_info("ac86u_runner_nat: DHD RX+TX detached radio=%u\n", radio);
}

static void dhd_if_update(struct pci_dev *pdev, u8 ifidx,
			  struct net_device *ndev)
{
	u32 radio;

	if (!pdev || !pdev->bus || ifidx >= DHD_MAX_IFACES)
		return;
	radio = (u32)pci_domain_nr(pdev->bus);
	if (radio >= DHD_MAX_RADIOS)
		return;

	rcu_assign_pointer(dhd_radios[radio].ifaces[ifidx], ndev);
	pr_info("ac86u_runner_nat: DHD radio=%u ifidx=%u -> %s\n",
		radio, ifidx, ndev ? ndev->name : "(none)");
}

enum runner_dev_class {
	RUNNER_DEV_OTHER = 0,
	RUNNER_DEV_LAN,
	RUNNER_DEV_WAN,
	RUNNER_DEV_WIFI,
};

static enum runner_dev_class
runner_classify_dev(struct net_device *conduit, struct net_device *dev,
		    u8 *sw_port, u8 *wifi_radio, u8 *wifi_ifidx)
{
#if IS_ENABLED(CONFIG_NET_DSA)
	struct dsa_port *dp;
#endif

	if (!dev)
		return RUNNER_DEV_OTHER;

	rcu_read_lock();
	if (dhd_match_netdev(dev, wifi_radio, wifi_ifidx)) {
		rcu_read_unlock();
		return RUNNER_DEV_WIFI;
	}
	rcu_read_unlock();

#if IS_ENABLED(CONFIG_NET_DSA)
	dp = dsa_port_from_netdev(dev);
	if (!IS_ERR(dp) && dsa_port_to_conduit(dp) == conduit) {
		if (dp->index <= 3) {
			*sw_port = (u8)dp->index;
			return RUNNER_DEV_LAN;
		}
		if (dp->index == 7) {
			*sw_port = 7;
			return RUNNER_DEV_WAN;
		}
	}
#else
	(void)conduit;
	(void)sw_port;
#endif
	return RUNNER_DEV_OTHER;
}

static int runner_mangle_eth(const struct flow_action_entry *act, u8 eth[12])
{
	u8 *dest = eth + act->mangle.offset;
	const u8 *src = (const u8 *)&act->mangle.val;

	if (act->mangle.offset > 8 || (act->mangle.offset & 3U))
		return -EOPNOTSUPP;
	if (act->mangle.mask == 0x0000ffffU) {
		memcpy(dest + 2, src + 2, 2);
		return 0;
	}
	if (act->mangle.mask == 0xffff0000U) {
		memcpy(dest, src, 2);
		return 0;
	}
	if (act->mangle.mask == 0U) {
		memcpy(dest, src, 4);
		return 0;
	}
	return -EOPNOTSUPP;
}

static int runner_mangle_ipv4(const struct flow_action_entry *act,
			      u32 *new_src, u32 *new_dst)
{
	if (act->mangle.mask != 0U)
		return -EOPNOTSUPP;

	switch (act->mangle.offset) {
	case offsetof(struct iphdr, saddr):
		*new_src = ntohl((__force __be32)act->mangle.val);
		return 0;
	case offsetof(struct iphdr, daddr):
		*new_dst = ntohl((__force __be32)act->mangle.val);
		return 0;
	default:
		return -EOPNOTSUPP;
	}
}

static int runner_mangle_ports(const struct flow_action_entry *act,
			       u16 *new_sport, u16 *new_dport)
{
	u32 val = ntohl((__force __be32)act->mangle.val);

	switch (act->mangle.offset) {
	case 0:
		if (act->mangle.mask == (__force u32)~htonl(0xffff)) {
			*new_dport = (u16)val;
			return 0;
		}
		if (act->mangle.mask == (__force u32)~htonl(0xffff0000)) {
			*new_sport = (u16)(val >> 16);
			return 0;
		}
		return -EOPNOTSUPP;
	case 2:
		*new_dport = (u16)val;
		return 0;
	default:
		return -EOPNOTSUPP;
	}
}

#define RUNNER_FT_SUPPORTED_KEYS ( \
	BIT_ULL(FLOW_DISSECTOR_KEY_META) | \
	BIT_ULL(FLOW_DISSECTOR_KEY_CONTROL) | \
	BIT_ULL(FLOW_DISSECTOR_KEY_BASIC) | \
	BIT_ULL(FLOW_DISSECTOR_KEY_IPV4_ADDRS) | \
	BIT_ULL(FLOW_DISSECTOR_KEY_PORTS) | \
	BIT_ULL(FLOW_DISSECTOR_KEY_TCP))

static int runner_ft_replace_locked(struct net_device *conduit,
				    struct flow_cls_offload *f)
{
	struct flow_rule *rule = flow_cls_offload_flow_rule(f);
	struct flow_match_meta meta;
	struct flow_match_control ctrl;
	struct flow_match_basic basic;
	struct flow_match_ipv4_addrs ipv4;
	struct flow_match_ports ports;
	struct flow_action_entry *act;
	struct net_device *idev = NULL, *odev = NULL;
	enum runner_dev_class in_cls, out_cls;
	struct flow_spec spec = {};
	struct nat_flow_entry *e;
	u8 eth[12] = {};
	u8 proto, in_sw_port = 0, out_sw_port = 0;
	u8 in_radio = 0, in_ifidx = 0, out_radio = 0, out_ifidx = 0;
	u8 wifi_radio = 0, wifi_ifidx = 0, wifi_prio = 0;
	u16 wifi_frid = 0, natc_slot = 0;
	u32 old_src, old_dst, new_src, new_dst;
	u16 old_sport, old_dport, new_sport, new_dport;
	u32 natc_key[4] = {};
	bool to_wan, from_wifi = false, to_wifi = false, has_cfp;
	unsigned int i, idx, cap;
	int rc;

	if (!READ_ONCE(nat_running) || !sf2_state.cfp_open)
		return -ENODEV;

	if (rule->match.dissector->used_keys & ~RUNNER_FT_SUPPORTED_KEYS) {
		atomic64_inc(&stat_skip_unsupported);
		return -EOPNOTSUPP;
	}
	if (!flow_rule_match_key(rule, FLOW_DISSECTOR_KEY_META) ||
	    !flow_rule_match_key(rule, FLOW_DISSECTOR_KEY_CONTROL) ||
	    !flow_rule_match_key(rule, FLOW_DISSECTOR_KEY_BASIC) ||
	    !flow_rule_match_key(rule, FLOW_DISSECTOR_KEY_IPV4_ADDRS) ||
	    !flow_rule_match_key(rule, FLOW_DISSECTOR_KEY_PORTS)) {
		atomic64_inc(&stat_skip_unsupported);
		return -EOPNOTSUPP;
	}

	flow_rule_match_control(rule, &ctrl);
	if (ctrl.key->addr_type != FLOW_DISSECTOR_KEY_IPV4_ADDRS ||
	    flow_rule_has_control_flags(ctrl.mask->flags, f->common.extack)) {
		atomic64_inc(&stat_skip_unsupported);
		return -EOPNOTSUPP;
	}

	flow_rule_match_basic(rule, &basic);
	proto = basic.key->ip_proto;
	if (basic.key->n_proto != htons(ETH_P_IP) ||
	    (proto != IPPROTO_TCP && proto != IPPROTO_UDP)) {
		atomic64_inc(&stat_skip_unsupported);
		return -EOPNOTSUPP;
	}

	if (flow_rule_match_key(rule, FLOW_DISSECTOR_KEY_TCP)) {
		struct flow_match_tcp tcp;

		flow_rule_match_tcp(rule, &tcp);
		if (proto != IPPROTO_TCP || tcp.key->flags != 0) {
			atomic64_inc(&stat_skip_unsupported);
			return -EOPNOTSUPP;
		}
	}

	flow_rule_match_ipv4_addrs(rule, &ipv4);
	if (ipv4.mask->src != cpu_to_be32(0xffffffffU) ||
	    ipv4.mask->dst != cpu_to_be32(0xffffffffU)) {
		atomic64_inc(&stat_skip_unsupported);
		return -EOPNOTSUPP;
	}
	old_src = ntohl(ipv4.key->src);
	old_dst = ntohl(ipv4.key->dst);

	flow_rule_match_ports(rule, &ports);
	if (ports.mask->src != cpu_to_be16(0xffffU) ||
	    ports.mask->dst != cpu_to_be16(0xffffU)) {
		atomic64_inc(&stat_skip_unsupported);
		return -EOPNOTSUPP;
	}
	old_sport = ntohs(ports.key->src);
	old_dport = ntohs(ports.key->dst);

	new_src = old_src;
	new_dst = old_dst;
	new_sport = old_sport;
	new_dport = old_dport;

	flow_action_for_each(i, act, &rule->action) {
		switch (act->id) {
		case FLOW_ACTION_MANGLE:
			switch (act->mangle.htype) {
			case FLOW_ACT_MANGLE_HDR_TYPE_ETH:
				rc = runner_mangle_eth(act, eth);
				break;
			case FLOW_ACT_MANGLE_HDR_TYPE_IP4:
				rc = runner_mangle_ipv4(act, &new_src, &new_dst);
				break;
			case FLOW_ACT_MANGLE_HDR_TYPE_TCP:
				rc = proto == IPPROTO_TCP ?
				     runner_mangle_ports(act, &new_sport, &new_dport) :
				     -EOPNOTSUPP;
				break;
			case FLOW_ACT_MANGLE_HDR_TYPE_UDP:
				rc = proto == IPPROTO_UDP ?
				     runner_mangle_ports(act, &new_sport, &new_dport) :
				     -EOPNOTSUPP;
				break;
			default:
				rc = -EOPNOTSUPP;
				break;
			}
			if (rc) {
				atomic64_inc(&stat_skip_unsupported);
				return rc;
			}
			break;
		case FLOW_ACTION_CSUM:
			if (act->csum_flags & ~(TCA_CSUM_UPDATE_FLAG_IPV4HDR |
						TCA_CSUM_UPDATE_FLAG_TCP |
						TCA_CSUM_UPDATE_FLAG_UDP)) {
				atomic64_inc(&stat_skip_unsupported);
				return -EOPNOTSUPP;
			}
			break;
		case FLOW_ACTION_REDIRECT:
			if (odev) {
				atomic64_inc(&stat_skip_unsupported);
				return -EOPNOTSUPP;
			}
			odev = act->dev;
			break;
		default:
			atomic64_inc(&stat_skip_unsupported);
			return -EOPNOTSUPP;
		}
	}

	if (!odev || !is_valid_ether_addr(eth) || !is_valid_ether_addr(eth + ETH_ALEN)) {
		atomic64_inc(&stat_skip_unsupported);
		return -EINVAL;
	}

	flow_rule_match_meta(rule, &meta);
	idev = dev_get_by_index(dev_net(conduit), meta.key->ingress_ifindex);
	if (!idev)
		return -ENODEV;

	in_cls = runner_classify_dev(conduit, idev, &in_sw_port, &in_radio, &in_ifidx);
	out_cls = runner_classify_dev(conduit, odev, &out_sw_port, &out_radio, &out_ifidx);
	dev_put(idev);

	if ((in_cls == RUNNER_DEV_LAN || in_cls == RUNNER_DEV_WIFI) &&
	    out_cls == RUNNER_DEV_WAN) {
		to_wan = true;
		from_wifi = in_cls == RUNNER_DEV_WIFI;
		has_cfp = !from_wifi;
		wifi_radio = in_radio;
		wifi_ifidx = in_ifidx;
	} else if (in_cls == RUNNER_DEV_WAN &&
		   (out_cls == RUNNER_DEV_LAN || out_cls == RUNNER_DEV_WIFI)) {
		if (old_src != new_src) {
			atomic64_inc(&stat_skip_unsupported);
			return -EOPNOTSUPP;
		}
		to_wan = false;
		to_wifi = out_cls == RUNNER_DEV_WIFI;
		has_cfp = true;
		wifi_radio = out_radio;
		wifi_ifidx = out_ifidx;
		if (to_wifi && !dhd_lookup_flowring(wifi_radio, wifi_ifidx,
						    eth, &wifi_frid, &wifi_prio)) {
			atomic64_inc(&stat_skip_unsupported);
			return -EOPNOTSUPP;
		}
	} else {
		atomic64_inc(&stat_skip_unsupported);
		return -EOPNOTSUPP;
	}

	if (READ_ONCE(dry_run)) {
		atomic64_inc(&stat_dry_candidates);
		return -EOPNOTSUPP;
	}

	cap = clamp(READ_ONCE(max_flows), 1U, MAX_FLOWS_LIMIT) * 2U;
	idx = cap;
	for (i = 0; i < MAX_RULES_LIMIT; i++) {
		if (!flow_table[i].active) {
			if (idx == cap && i < cap)
				idx = i;
			continue;
		}
		if (flow_table[i].cookie == f->cookie ||
		    (flow_table[i].proto == proto &&
		     flow_table[i].old_src == old_src &&
		     flow_table[i].old_dst == old_dst &&
		     flow_table[i].old_sport == old_sport &&
		     flow_table[i].old_dport == old_dport))
			return -EEXIST;
	}
	if (idx >= cap) {
		atomic64_inc(&stat_skip_full);
		return -ENOSPC;
	}

	spec.name = to_wan ? (from_wifi ? "wifi_out" : "fwd") :
			     (to_wifi ? "wifi_in" : "rev");
	spec.proto = proto;
	spec.to_wan = to_wan;
	spec.no_in_brcm_tag = from_wifi;
	spec.to_wifi = to_wifi;
	spec.dst_sw_port = to_wan ? 7 : out_sw_port;
	spec.vport = to_wan ? 5 : 2;
	spec.wifi_radio = wifi_radio;
	spec.wifi_ifidx = wifi_ifidx;
	spec.wifi_prio = wifi_prio;
	spec.wifi_flow_ring_id = wifi_frid;
	spec.old_src = old_src;
	spec.old_dst = old_dst;
	spec.new_src = new_src;
	spec.new_dst = new_dst;
	spec.old_sport = old_sport;
	spec.old_dport = old_dport;
	spec.new_sport = new_sport;
	spec.new_dport = new_dport;
	memcpy(spec.dst_mac, eth, ETH_ALEN);
	memcpy(spec.src_mac, eth + ETH_ALEN, ETH_ALEN);

	/* Insert NATC entry before CFP rule so the first steered packet hits */
	rc = natc_flow_add(&spec, idx, &natc_slot, natc_key);
	if (rc)
		return rc;
	dma_wmb();

	if (has_cfp) {
		rc = cfp_rule_add(sf2_state.cfp, idx + 1, in_sw_port, 5, proto,
				  old_src, old_dst, old_sport, old_dport);
		if (rc) {
			natc_flow_del(natc_slot, natc_key);
			return rc;
		}
		cfp_port_refs[in_sw_port]++;
		cfp_update_ctl();
	}

	e = &flow_table[idx];
	spin_lock_bh(&table_lock);
	memset(e, 0, sizeof(*e));
	e->active = true;
	e->to_wan = to_wan;
	e->from_wifi = from_wifi;
	e->to_wifi = to_wifi;
	e->has_cfp = has_cfp;
	e->cookie = f->cookie;
	e->ft_gen = (u32)atomic_read(&ft_gen);
	e->proto = proto;
	e->in_sw_port = in_sw_port;
	e->out_sw_port = to_wan ? 7 : out_sw_port;
	e->wifi_radio = wifi_radio;
	e->wifi_ifidx = wifi_ifidx;
	e->wifi_flow_ring_id = wifi_frid;
	e->natc_slot = natc_slot;
	memcpy(e->natc_key, natc_key, sizeof(natc_key));
	e->old_src = old_src;
	e->old_dst = old_dst;
	e->new_src = new_src;
	e->new_dst = new_dst;
	e->old_sport = old_sport;
	e->old_dport = old_dport;
	e->new_sport = new_sport;
	e->new_dport = new_dport;
	e->cfp_rule = idx + 1;
	e->last_active = jiffies;
	active_flows++;
	spin_unlock_bh(&table_lock);

	atomic64_inc(&stat_total_added);
	if (from_wifi)
		atomic64_inc(&stat_wifi_added);
	else if (to_wifi)
		atomic64_inc(&stat_wifi_rev_added);
	return 0;
}

static int runner_ft_destroy_locked(struct flow_cls_offload *f)
{
	unsigned int i;

	for (i = 0; i < MAX_RULES_LIMIT; i++) {
		if (flow_table[i].active && flow_table[i].cookie == f->cookie) {
			nat_teardown_slot(i);
			return 0;
		}
	}
	return -ENOENT;
}

static int runner_ft_stats_locked(struct flow_cls_offload *f)
{
	struct nat_flow_entry *e = NULL;
	u32 pkts = 0, bytes = 0, dpkts, dbytes, g = 0;
	unsigned int i;

	for (i = 0; i < MAX_RULES_LIMIT; i++) {
		if (flow_table[i].active && flow_table[i].cookie == f->cookie) {
			e = &flow_table[i];
			break;
		}
	}
	if (!e)
		return -ENOENT;

	if (READ_ONCE(nat_running) && natc_regs) {
		natc_read_stats(e->natc_slot, e->natc_key, &pkts, &bytes);
		dpkts = (pkts - e->last_pkts) & 0xffffffU;
		dbytes = bytes - e->last_bytes;
		e->last_pkts = pkts;
		e->last_bytes = bytes;
		if (dpkts) {
			e->hw_pkts += dpkts;
			e->hw_bytes += dbytes;
			e->last_active = jiffies;
			if (e->to_wan) {
				atomic64_add(dpkts, &stat_hw_fwd_pkts);
				atomic64_add(dbytes, &stat_hw_fwd_bytes);
			} else {
				atomic64_add(dpkts, &stat_hw_rev_pkts);
				atomic64_add(dbytes, &stat_hw_rev_bytes);
			}
		}
		if (e->has_cfp && sf2_state.cfp_open && sf2_state.cfp &&
		    !cfp_rule_green(sf2_state.cfp, e->cfp_rule, &g))
			WRITE_ONCE(e->cfp_hits, g);
		flow_stats_update(&f->stats, dbytes, dpkts, 0, e->last_active,
				  FLOW_ACTION_HW_STATS_IMMEDIATE);
	}
	return 0;
}

static int runner_ft_block_cb(enum tc_setup_type type, void *type_data,
			      void *cb_priv)
{
	struct flow_cls_offload *cls = type_data;
	struct net_device *conduit = cb_priv;
	int err;

	if (type != TC_SETUP_CLSFLOWER)
		return -EOPNOTSUPP;

	mutex_lock(&hw_lock);
	switch (cls->command) {
	case FLOW_CLS_REPLACE:
		err = runner_ft_replace_locked(conduit, cls);
		break;
	case FLOW_CLS_DESTROY:
		err = runner_ft_destroy_locked(cls);
		break;
	case FLOW_CLS_STATS:
		err = runner_ft_stats_locked(cls);
		break;
	default:
		err = -EOPNOTSUPP;
		break;
	}
	mutex_unlock(&hw_lock);
	return err;
}

/* Called under flowtable->flow_block_lock (write); never acquire hw_lock here. */
static int runner_setup_tc(struct net_device *dev, enum tc_setup_type type,
			   void *type_data)
{
	struct flow_block_offload *f = type_data;
	struct flow_block_cb *block_cb;

	if (type != TC_SETUP_FT)
		return -EOPNOTSUPP;
	if (f->binder_type != FLOW_BLOCK_BINDER_TYPE_CLSACT_INGRESS)
		return -EOPNOTSUPP;

	f->driver_block_list = &runner_block_cb_list;

	switch (f->command) {
	case FLOW_BLOCK_BIND:
		if (!READ_ONCE(nat_running))
			return -EOPNOTSUPP;
		block_cb = flow_block_cb_lookup(f->block, runner_ft_block_cb, dev);
		if (block_cb) {
			flow_block_cb_incref(block_cb);
			atomic_inc(&ft_bind_count);
			return 0;
		}
		block_cb = flow_block_cb_alloc(runner_ft_block_cb, dev, dev, NULL);
		if (IS_ERR(block_cb))
			return PTR_ERR(block_cb);
		__module_get(THIS_MODULE);
		flow_block_cb_incref(block_cb);
		flow_block_cb_add(block_cb, f);
		list_add_tail(&block_cb->driver_list, &runner_block_cb_list);
		atomic_inc(&ft_bind_count);
		return 0;
	case FLOW_BLOCK_UNBIND:
		block_cb = flow_block_cb_lookup(f->block, runner_ft_block_cb, dev);
		if (!block_cb)
			return -ENOENT;
		atomic_dec(&ft_bind_count);
		if (!flow_block_cb_decref(block_cb)) {
			flow_block_cb_remove(block_cb, f);
			list_del(&block_cb->driver_list);
			atomic_inc(&ft_gen);
			schedule_work(&ft_flush_work);
			module_put(THIS_MODULE);
		}
		return 0;
	default:
		return -EOPNOTSUPP;
	}
}

static const struct bcm4908_runner_dhd_ops runner_dhd_ops = {
	.owner			= THIS_MODULE,
	.alloc_ring		= dhd_alloc_ring,
	.free_ring		= dhd_free_ring,
	.rx_attach		= dhd_rx_attach,
	.rx_detach		= dhd_rx_detach,
	.if_update		= dhd_if_update,
	.tx_flowring_create	= dhd_tx_flowring_create,
	.tx_flowring_delete	= dhd_tx_flowring_delete,
	.tx_xmit		= dhd_tx_xmit,
	.setup_tc		= runner_setup_tc,
};
#else
static inline unsigned int dhd_poll_complete_rings(void)
{
	return 0;
}
#endif /* CONFIG_BCM4908_RUNNER_DHD */

static const char *sw_port_name(int p)
{
	switch (p) {
	case 0: return "lan4";
	case 1: return "lan3";
	case 2: return "lan2";
	case 3: return "lan1";
	case 7: return "wan";
	default: return NULL;
	}
}

static void record_punt_sample(const struct punt_sample *s)
{
	struct punt_sample entry = *s;
	unsigned int i, left;

	spin_lock_bh(&table_lock);
	left = active_flows;
	for (i = 0; i < MAX_RULES_LIMIT && left; i++) {
		const struct nat_flow_entry *e = &flow_table[i];

		if (!e->active)
			continue;
		left--;
		if (e->proto != entry.proto)
			continue;
		if (e->old_src == entry.sip && e->old_dst == entry.dip &&
		    e->old_sport == entry.sport && e->old_dport == entry.dport) {
			entry.in_tbl = e->to_wan ? 1 : 2;
			break;
		}
	}
	entry.seq = ++punt_log_seq;
	punt_log[punt_log_idx] = entry;
	punt_log_idx = (punt_log_idx + 1) % PUNT_LOG_SIZE;
	spin_unlock_bh(&table_lock);
}

/* With fw_D 0x597 patch, fw_B (0x36e) places (radio << 3) | ifidx in (w0 >> 20) & 0xff. */
static struct net_device *dhd_resolve_punt_dev(u32 ssid)
{
	u32 radio = (ssid >> 3) & 3U;
	u32 ifidx = ssid & 7U;

	if (radio < DHD_MAX_RADIOS && READ_ONCE(dhd_radios[radio].attached))
		return rcu_dereference(dhd_radios[radio].ifaces[ifidx]);
	return NULL;
}

/* Counts what Runner threw away because the ring was full. Its counter has 16 bits. */
static void rx_count_ring_full(void)
{
	u16 now = (u16)swab32(readl(memory_at(&runner_mem, RING_DROPS)));

	if (now != rx_drops_seen) {
		atomic64_add((u16)(now - rx_drops_seen), &stat_rx_ring_full);
		rx_drops_seen = now;
	}
}

static u32 *rx_desc(unsigned int n)
{
	u32 off = FLOW_BYTES + RING + n * 16;

	sync_ram_from_dev(off, 16);
	return ram_ptr(off);
}

static bool rx_is_ours(const u32 *desc)
{
	return swab32(READ_ONCE(desc[2])) & BIT(31);
}

/* Runner writes past the CPU's caches. Drop the lines of a frame before it is
 * read, whether left from the last frame or fetched ahead since. The kernel's
 * own ways do not work here: arch_invalidate_pmem() is empty without
 * CONFIG_ARM64_PMEM, dcache_inval_poc() is not exported, and the DMA API needs
 * the linear map, which leaves this RAM out (no-map). Linux only ever reads the
 * cached view, so its lines are clean and nothing is lost by dropping them.
 */
static void rx_drop_lines(const u8 *at, u32 len)
{
	unsigned long line = 4UL << ((read_sysreg(ctr_el0) >> 16) & 15);	/* DminLine */
	unsigned long p = (unsigned long)at & ~(line - 1), end = (unsigned long)at + len;

	dmb(osh);	/* only after the descriptor has said that the frame is there */
	for (; p < end; p += line)
		asm volatile("dc ivac, %0" : : "r" (p) : "memory");
	dsb(sy);
}

static const u8 *rx_frame(u32 off, u32 len)
{
	if (rx_cached && off >= BUFFERS_AT) {
		const u8 *at = rx_cached + (off - BUFFERS_AT);

		rx_drop_lines(at, len);
		return at;
	}
	sync_ram_from_dev(off, len);
	return (const u8 *)ram_ptr(off);
}

/* One frame from the ring to the network stack. False when there is none. */
static bool rx_one(struct napi_struct *napi)
{
	u32 *desc = rx_desc(rx_head);
	u32 w0, w1, len, rport, reason, tag_len = 0;
	const u8 *pkt;
	const char *ifname = NULL;
	struct net_device *in_dev;
	struct sk_buff *skb = NULL;
	int sw_port;
	bool is_wifi_punt = false;
	u32 wifi_ssid = 0;

	if (!rx_is_ours(desc))
		return false;
	dma_rmb();

	rcu_read_lock();
	atomic64_inc(&stat_rx_punts);
	w0 = swab32(desc[0]);
	w1 = swab32(desc[1]);
	len = w0 & 0x3fffU;
	rport = (w0 >> 14) & 31U;
	reason = (w1 >> 25) & 63U;
	if (reason == 41)
		atomic64_inc(&stat_punt_r41);
	else if (reason == 43)
		atomic64_inc(&stat_punt_r43);
	else
		atomic64_inc(&stat_punt_other);
	WRITE_ONCE(last_punt_reason, reason);
	WRITE_ONCE(last_punt_rport, rport);
	WRITE_ONCE(last_punt_len, len);

	pkt = rx_frame(rx_buf_off[rx_head], min_t(u32, len, HOST_BUFFER));

	if (rport == 1) {
		atomic64_inc(&stat_punt_wan);
		sw_port = 7;
		if (len >= 18 && get_unaligned_be16(pkt + 12) != ETH_P_IP &&
		    get_unaligned_be16(pkt + 12) != ETH_P_IPV6 &&
		    get_unaligned_be16(pkt + 12) != ETH_P_ARP &&
		    get_unaligned_be16(pkt + 12) != ETH_P_8021Q)
			tag_len = 4;
	} else if (rport >= 2 && rport <= 5) {
		atomic64_inc(&stat_punt_lan);
		sw_port = (int)rport - 2;
		/* Runner keeps the 4-byte Broadcom tag on LAN frames and strips it on WAN frames */
		if (len >= 18 && get_unaligned_be16(pkt + 12) != ETH_P_IP &&
		    get_unaligned_be16(pkt + 12) != ETH_P_IPV6 &&
		    get_unaligned_be16(pkt + 12) != ETH_P_ARP &&
		    get_unaligned_be16(pkt + 12) != ETH_P_8021Q) {
			tag_len = 4;
			if ((pkt[14] & 0xe0) == 0x20 && (pkt[15] & 0x1f) <= 3)
				sw_port = pkt[15] & 0x1f;
		}
	} else if (rport == DHD_RPORT_WIFI) {
		wifi_ssid = (w0 >> 20) & 0xffU;

		atomic64_inc(&stat_punt_wifi);
		WRITE_ONCE(last_wifi_w0, w0);
		WRITE_ONCE(last_wifi_w1, w1);
		WRITE_ONCE(last_wifi_eth, len >= ETH_HLEN ? get_unaligned_be16(pkt + 12) : 0);
		is_wifi_punt = true;
		sw_port = 0x80 | (int)(wifi_ssid & 0x7fU);
	} else {
		sw_port = -1;
	}

	if (is_wifi_punt) {
		if (len < ETH_HLEN || len > HOST_BUFFER) {
			atomic64_inc(&stat_rx_dropped);
			goto refill;
		}
	} else {
		ifname = sw_port_name(sw_port);
		if (!ifname || len < 14 + tag_len + 20 || len > HOST_BUFFER) {
			atomic64_inc(&stat_rx_dropped);
			goto refill;
		}
	}

	if (len >= 14 + tag_len + 20 && get_unaligned_be16(pkt + 12 + tag_len) == ETH_P_IP) {
		const struct iphdr *iph = (const struct iphdr *)(pkt + 14 + tag_len);
		struct punt_sample ps = {
			.reason = (u8)reason,
			.rport = (u8)rport,
			.sw_port = (u8)sw_port,
			.tag_len = (u8)tag_len,
			.proto = iph->protocol,
			.ttl = iph->ttl,
			.tos = iph->tos,
			.len = (u16)len,
			.ip_len = ntohs(iph->tot_len),
			.tag_word = get_unaligned_be32(pkt + 12),
			.sip = ntohl(iph->saddr),
			.dip = ntohl(iph->daddr),
		};
		bool is_finrst = false;

		WRITE_ONCE(last_punt_proto, iph->protocol);
		WRITE_ONCE(last_punt_tcp_flags, 0);
		WRITE_ONCE(last_punt_sip, ps.sip);
		WRITE_ONCE(last_punt_dip, ps.dip);
		WRITE_ONCE(last_punt_sport, 0);
		WRITE_ONCE(last_punt_dport, 0);

		if (iph->protocol == IPPROTO_TCP && iph->ihl >= 5 &&
		    len >= 14 + tag_len + iph->ihl * 4 + sizeof(struct tcphdr)) {
			const struct tcphdr *th = (const struct tcphdr *)(pkt + 14 + tag_len + iph->ihl * 4);
			u8 flags = ((const u8 *)th)[13];

			ps.sport = ntohs(th->source);
			ps.dport = ntohs(th->dest);
			ps.doff = th->doff;
			ps.tcp_flags = flags;
			WRITE_ONCE(last_punt_sport, ps.sport);
			WRITE_ONCE(last_punt_dport, ps.dport);
			WRITE_ONCE(last_punt_tcp_flags, flags);
			if (th->fin || th->rst) {
				is_finrst = true;
				atomic64_inc(&stat_punt_tcp_finrst);
			} else {
				if (flags == 0x10)
					atomic64_inc(&stat_punt_tcp_ack);
				else if (flags == 0x18)
					atomic64_inc(&stat_punt_tcp_pshack);
				atomic64_inc(&stat_punt_tcp_other);
			}
		} else if (iph->protocol == IPPROTO_UDP && iph->ihl >= 5 &&
			   len >= 14 + tag_len + iph->ihl * 4 + sizeof(struct udphdr)) {
			const struct udphdr *uh = (const struct udphdr *)(pkt + 14 + tag_len + iph->ihl * 4);

			ps.sport = ntohs(uh->source);
			ps.dport = ntohs(uh->dest);
			WRITE_ONCE(last_punt_sport, ps.sport);
			WRITE_ONCE(last_punt_dport, ps.dport);
		}
		if (!is_finrst)
			record_punt_sample(&ps);
	}

	in_dev = is_wifi_punt ? dhd_resolve_punt_dev(wifi_ssid) :
				dev_get_by_name_rcu(&init_net, ifname);
	if (in_dev && netif_running(in_dev)) {
		unsigned int out_len = len - tag_len;

		skb = napi_alloc_skb(napi, out_len);
		if (skb) {
			skb_put_data(skb, pkt, 12);
			skb_put_data(skb, pkt + 12 + tag_len, out_len - 12);
			skb->protocol = eth_type_trans(skb, in_dev);
			skb->ip_summed = CHECKSUM_NONE;
		}
	}
	atomic64_inc(skb ? &stat_rx_reinjected : &stat_rx_dropped);

refill:
	if (rx_buf_off[rx_head] < BUFFERS_AT)
		sync_ram_to_dev(rx_buf_off[rx_head], HOST_BUFFER);
	desc[0] = 0;
	desc[1] = 0;
	desc[3] = 0;
	dma_wmb();
	desc[2] = swab32(flows_phys + rx_buf_off[rx_head]);
	sync_ram_to_dev(FLOW_BYTES + RING + rx_head * 16, 16);
	rx_head = (rx_head + 1) % rx_entries;

	/* The buffer is back with Runner before Linux works on the frame. No
	 * GRO: most of these frames go on to a wired port, where joining them
	 * costs more than it saves.
	 */
	if (skb)
		netif_receive_skb(skb);
	rcu_read_unlock();
	return true;
}

/* Runner has no interrupt here. The timer looks for work, and as long as there
 * is some NAPI goes on without a pause and without the timer.
 */
static int rx_napi_poll(struct napi_struct *napi, int budget)
{
	unsigned int sent = 0;
	int done = 0;

	while (done < budget && READ_ONCE(nat_running) && rx_one(napi))
		done++;
	if (READ_ONCE(nat_running)) {
		rx_count_ring_full();
		if (READ_ONCE(dhd_attached_count))
			sent = dhd_poll_complete_rings();
	}
	if (done >= budget)
		return budget;
	if (napi_complete_done(napi, done) && READ_ONCE(nat_running))
		hrtimer_start(&rx_timer, ns_to_ktime(done || sent ? 100000 : 250000), HRTIMER_MODE_REL_SOFT);
	return done;
}

static enum hrtimer_restart rx_timer_fn(struct hrtimer *timer)
{
	unsigned int sent = 0;

	if (!READ_ONCE(nat_running))
		return HRTIMER_NORESTART;
	if (rx_is_ours(rx_desc(rx_head))) {
		napi_schedule(&rx_napi);
		return HRTIMER_NORESTART;	/* the end of rx_napi_poll() starts it again */
	}
	if (READ_ONCE(dhd_attached_count))
		sent = dhd_poll_complete_rings();
	hrtimer_forward_now(timer, sent ? ns_to_ktime(100000) :
			    READ_ONCE(dhd_attached_count) ? ns_to_ktime(250000) :
			    ms_to_ktime(1));
	return HRTIMER_RESTART;
}

/* The radio hands over whole aggregates, more than 64 frames at once, and
 * Runner throws away what does not fit into the ring. A longer ring takes its
 * buffers from Runner's own pool 0 (2 of 16 MiB) and keeps them until Runner
 * stops. Without the reserved RAM the ring stays at 64.
 */
static void rx_ring_setup(void)
{
	unsigned int n, want = rounddown_pow_of_two(clamp(READ_ONCE(rx_ring), RING_ENTRIES, RING_ENTRIES_MAX));
	u32 *toks = NULL, *desc;

	rx_head = 0;
	rx_drops_seen = 0;
	rx_entries = RING_ENTRIES;
	for (n = 0; n < RING_ENTRIES; n++)
		rx_buf_off[n] = FLOW_BYTES + HOST_BUFFERS + n * HOST_BUFFER;

	if (want > RING_ENTRIES && ram_reserved)
		toks = kmalloc_array(want, sizeof(*toks), GFP_KERNEL);
	for (n = 0; toks && n < want; n++) {
		u32 off;

		toks[n] = readl(fpm + FPM_POOL0_ALLOC_MAX);
		off = ((toks[n] >> 12) & 0x1ffffU) * 256U;
		if (!(toks[n] & BIT(31)) || toks[n] & BIT(29) || off % HOST_BUFFER || off >= 16U << 20) {
			pr_warn("ac86u_runner_nat: no buffers for a longer receive ring (%08x at %u), it stays at %u\n",
				toks[n], n, RING_ENTRIES);
			if (toks[n] & BIT(31))
				n++;
			while (n--)
				writel(toks[n], fpm + FPM_FREE_TOKEN);
			break;
		}
		if (n == want - 1)
			rx_entries = want;
	}
	if (rx_entries > RING_ENTRIES) {
		for (n = 0; n < rx_entries; n++)
			rx_buf_off[n] = BUFFERS_AT + ((toks[n] >> 12) & 0x1ffffU) * 256U;
		rx_cached = memremap(buffers_phys, 16U << 20, MEMREMAP_WB);
	}
	kfree(toks);

	for (n = 0; n < rx_entries; n++) {
		desc = ram_ptr(FLOW_BYTES + RING + n * 16);
		desc[0] = 0;
		desc[1] = 0;
		desc[2] = swab32(flows_phys + rx_buf_off[n]);
		desc[3] = 0;
	}
	sync_ram_to_dev(FLOW_BYTES + RING, rx_entries * 16);
	writel(swab32(16U << 11 | rx_entries), memory_at(&runner_mem, RING_RECORD));
	writel(swab32(flows_phys + FLOW_BYTES + RING), memory_at(&runner_mem, RING_PLACE));
}

static char scratch_page[PAGE_SIZE] __aligned(PAGE_SIZE);

static void nat_stop_locked(void)
{
	unsigned int i;

	/* Unregister hooks and stop RX timer before releasing hardware resources */
#if IS_ENABLED(CONFIG_BCM4908_RUNNER_DHD)
	if (dhd_ops_registered) {
		bcm4908_runner_dhd_unregister(&runner_dhd_ops);
		dhd_ops_registered = false;
	}
	for (i = 0; i < DHD_MAX_RADIOS; i++)
		dhd_pcie_bar2_close(i);
#endif
	WRITE_ONCE(nat_running, false);
	smp_wmb();

	hrtimer_cancel(&rx_timer);
	if (rx_napi_on) {
		napi_disable(&rx_napi);
		hrtimer_cancel(&rx_timer);	/* its last run may have started it */
		rx_napi_on = false;
	}
	mutex_unlock(&hw_lock);
	cancel_work_sync(&ft_flush_work);
	mutex_lock(&hw_lock);

	for (i = 0; i < MAX_RULES_LIMIT; i++)
		if (flow_table[i].active)
			nat_teardown_slot(i);

	if (sf2_state.open || sf2_state.cfp_open || mac1_reg || mac1_cntrs)
		sf2_close_port5();

	if (cores_on) {
		for (i = 0; i < 2; i++) {
			writel(readl(runner_regs[i]) & ~(MAIN_ENABLE | PICO_ENABLE), runner_regs[i]);
			(void)readl(runner_regs[i]);
		}
		msleep(1);
		cores_on = false;
	}
	if (natc_regs) {
		iounmap(natc_regs);
		natc_regs = NULL;
	}
	if (blocks_on) {
		unset_blocks();
		if (fpm)
			writel(readl(fpm + CTL) | CTL_BUS_RESET, fpm + CTL);
		blocks_on = false;
	}
	if (runners_on) {
		set_runners(false);
		runners_on = false;
	}
	if (bridges_on) {
		(void)bridges_switch(scratch_page, 0, false, bridge_old);
		bridges_on = false;
	}
	if (fpm_on) {
		if (fpm) {
			writel(readl(fpm + CTL) & ~CTL_POOLS, fpm + CTL);
			(void)readl(fpm + CTL);
			iounmap(fpm);
			fpm = NULL;
		}
		if (pmb && fpm_opened != -EALREADY)
			(void)stop_machine(switch_zone, NULL, NULL);
		if (pmb) {
			iounmap(pmb);
			pmb = NULL;
		}
		fpm_on = false;
	}
	if (mem_open) {
		last_mem_restore = memory_restore(&runner_mem);
		memory_close(&runner_mem);
		mem_open = false;
	}
	if (rx_cached) {
		memunmap(rx_cached);
		rx_cached = NULL;
	}
	if (ram_reserved) {
		if (rsvd_base) {
			memunmap(rsvd_base);
			rsvd_base = NULL;
		}
		ram_reserved = false;
	}
	if (ram_mapped) {
		for (i = 0; i < NEEDED; i++)
			dma_unmap_page(&pdev->dev, handles[i], PIECE, DMA_BIDIRECTIONAL);
		ram_mapped = false;
	}
	if (ram_held) {
		if (!ram_changed())
			give_back(ram_row.first, ram_row.first + NEEDED);
		ram_held = false;
	}
	for (i = 0; i < 2; i++) {
		if (runner_regs[i]) {
			iounmap(runner_regs[i]);
			runner_regs[i] = NULL;
		}
	}
}

static int nat_start_locked(void)
{
	int slen = 0, err;
	unsigned int n, i, next[PROGRAMS] = {};
	unsigned long at;

	use_shared_tables();
	if (!arrived) {
		err = load_firmware_input();
		if (err)
			return err;
	}
	for (n = 0; n <= PROGRAMS; n++)
		if (arrived != INPUT_BYTES || !is_expected(n))
			return -EINVAL;

	runner_regs[0] = ioremap(RUNNER_BASE + CONTROL(0), 0x200);
	runner_regs[1] = ioremap(RUNNER_BASE + CONTROL(1), 0x200);
	if (!runner_regs[0] || !runner_regs[1]) {
		err = -ENOMEM;
		goto fail;
	}
	err = fresh(scratch_page, &slen);
	if (err) {
		err = -EBUSY;
		goto fail;
	}
	if (ram_find_reserved(&at)) {
		ram_reserved = true;
	} else {
		ram_row = take_pieces();
		if (ram_row.longest >= NEEDED) {
			give_back(0, ram_row.first);
			give_back(ram_row.first + NEEDED, ram_row.taken);
			ram_held = true;
		} else {
			give_back(0, ram_row.taken);
			err = -ENOMEM;
			goto fail;
		}
		at = page_to_pfn(pieces[ram_row.first]) << PAGE_SHIFT;
	}
	flows_phys = at;
	buffers_phys = at + BUFFERS_AT;
	if (at + ALL_BYTES > 0x20000000UL || at + ALL_BYTES > PORT_LIMIT) {
		err = -ERANGE;
		goto fail;
	}
	if (ram_reserved) {
		rsvd_base = memremap(at, ALL_BYTES, MEMREMAP_WC);
		if (!rsvd_base) {
			err = -ENOMEM;
			goto fail;
		}
	}
	err = ram_open();
	if (err)
		goto fail;
	err = memory_open(&runner_mem);
	if (err)
		goto fail;
	mem_open = true;

	for (n = 0; n < PROGRAMS && !err; n++)
		err = load_program(n) ?: load_predictions(n);
	err = err ?: load_state(&runner_mem);
	if (err)
		goto fail;

	pmb = ioremap(PMB_BASE, PMB_BUSES * PMB_BUS_SIZE);
	if (!pmb) {
		err = -ENOMEM;
		goto fail;
	}
	fpm_on = true;
	fpm_opened = stop_machine(switch_zone, (void *)1, NULL);
	if (fpm_opened) {
		err = fpm_opened;
		goto fail;
	}
	fpm = ioremap(FPM_BASE, 0x1000);
	if (!fpm) {
		err = -ENOMEM;
		goto fail;
	}
	if (fpm_lists(fpm) == 100) {
		err = -ETIME;
		goto fail;
	}
	fpm_pools(fpm);
	writel(buffers_phys, fpm + 0x44);
	writel(buffers_phys + (16U << 20), fpm + 0x48);

	slen = bridges_switch(scratch_page, 0, true, bridge_old);
	if (slen < 0) {
		err = slen;
		goto fail;
	}
	bridges_on = true;

	set_runners(true);
	runners_on = true;

	err = set_cache();
	if (err)
		goto fail;
	natc_regs = ioremap(RUNNER_BASE + CACHE, 0x1000);
	if (!natc_regs) {
		err = -ENOMEM;
		goto fail;
	}
	blocks_set = 0;
	blocks_on = true;
	for (i = 0; i < BLK_ENABLES; i++) {
		if (blk_lists[i].s == bpm)
			writel(readl(fpm + CTL) & ~CTL_BUS_RESET, fpm + CTL);
		err = set_blocks(i);
		if (err)
			goto fail;
		blocks_set = i + 1;
	}

	err = sf2_open_port5();
	if (err)
		goto fail;

	for (n = 0; n < 2; n++)
		writel(readl(runner_regs[n]) | MAIN_ENABLE | PICO_ENABLE, runner_regs[n]);
	cores_on = true;
	udelay(20);
	err = set_blocks(BLK_ENABLES);
	if (err)
		goto fail;
	blocks_set = ARRAY_SIZE(blk_lists);

	for (n = 0; n < PROGRAMS; n++)
		if (rings[n])
			(void)ask(runner_regs[n / 2], n, &next[n]);
	for (i = 0; i < ARRAY_SIZE(first_messages); i++) {
		writel(swab32(first_messages[i].thread), runner_regs[first_messages[i].runner] + WAKEUP);
		(void)readl(runner_regs[first_messages[i].runner]);
		udelay(5);
	}
	msleep(50);

	for (i = 0; i < ARRAY_SIZE(after_start); i++)
		writel(swab32(after_start[i].value), memory_at(&runner_mem, after_start[i].offset));
	rx_ring_setup();

	dhd_cpu_tx_wr_idx = (u8)(next[1] & 0xfU);
	bitmap_zero(dhd_tx_slot_used, DHD_TX_SLOTS);
	dhd_free_rd = 0;
	memset(flow_table, 0, sizeof(flow_table));
	memset(cfp_port_refs, 0, sizeof(cfp_port_refs));
	active_flows = 0;

	napi_enable(&rx_napi);
	rx_napi_on = true;
	WRITE_ONCE(nat_running, true);
	smp_wmb();

#if IS_ENABLED(CONFIG_BCM4908_RUNNER_DHD)
	err = bcm4908_runner_dhd_register(&runner_dhd_ops);
	if (err) {
		pr_err("ac86u_runner_nat: failed to register offload hooks (%d)\n", err);
		goto fail;
	}
	dhd_ops_registered = true;
	if (READ_ONCE(dhd_radio_mask) && !ram_reserved)
		pr_warn("ac86u_runner_nat: reserved RAM missing; Wi-Fi DHD offload disabled, keeping wired offload\n");
#endif

	hrtimer_start(&rx_timer, ms_to_ktime(1), HRTIMER_MODE_REL_SOFT);
	pr_info("ac86u_runner_nat: started (ram=%s flows=%08x buffers=%08x fw=%s max_flows=%u p5_pause=%u dhd_mask=0x%x rx_ring=%u%s)\n",
		ram_reserved ? "reserved" : "dynamic", flows_phys, buffers_phys,
		fw_from_fs ? "firmware" : "sysfs",
		clamp(READ_ONCE(max_flows), 1U, MAX_FLOWS_LIMIT),
		READ_ONCE(p5_pause) ? 1 : 0,
		READ_ONCE(dhd_radio_mask), rx_entries, rx_cached ? " cached" : "");
	return 0;

fail:
	nat_stop_locked();
	return err;
}

static int enable_get(char *buf, const struct kernel_param *kp)
{
	(void)kp;
	return sysfs_emit(buf, "%u\n", READ_ONCE(nat_running) ? 1 : 0);
}

static int enable_set(const char *val, const struct kernel_param *kp)
{
	bool want;
	int err;

	(void)kp;
	err = kstrtobool(val, &want);
	if (err)
		return err;
	mutex_lock(&hw_lock);
	if (want && !READ_ONCE(nat_running))
		err = nat_start_locked();
	else if (!want && (READ_ONCE(nat_running) || mem_open || ram_held || ram_reserved || sf2_state.open)) {
		if (dhd_attached_count || atomic_read(&ft_bind_count))
			err = -EBUSY;
		else
			nat_stop_locked();
	}
	mutex_unlock(&hw_lock);
	return err;
}

static const struct kernel_param_ops enable_ops = {
	.get = enable_get,
	.set = enable_set,
};
module_param_cb(enable, &enable_ops, NULL, 0600);

static int p5_pause_get(char *buf, const struct kernel_param *kp)
{
	(void)kp;
	return sysfs_emit(buf, "%u\n", READ_ONCE(p5_pause) ? 1 : 0);
}

static int p5_pause_set(const char *val, const struct kernel_param *kp)
{
	bool want;
	int err;

	(void)kp;
	err = kstrtobool(val, &want);
	if (err)
		return err;
	mutex_lock(&hw_lock);
	WRITE_ONCE(p5_pause, want);
	if (sf2_state.open && sf2_state.ovr5) {
		writel(want ? SF2_OVR_2G_PAUSE : SF2_OVR_2G_NOPAUSE, sf2_state.ovr5);
		(void)readl(sf2_state.ovr5);
	}
	mutex_unlock(&hw_lock);
	return 0;
}

static const struct kernel_param_ops p5_pause_ops = {
	.get = p5_pause_get,
	.set = p5_pause_set,
};
module_param_cb(p5_pause, &p5_pause_ops, NULL, 0600);
MODULE_PARM_DESC(p5_pause, "Enable IEEE 802.3x RX/TX pause on SF2 port 5 (0=0xcb, 1=0xfb)");

static int stats_get(char *buf, const struct kernel_param *kp)
{
	s64 slot_busy = atomic64_read(&stat_dhd_slot_busy);
	s64 queue_busy = atomic64_read(&stat_dhd_queue_busy);
	u64 rx_cnt = 0, tx_cnt = 0, rx_good = 0, tx_good = 0;
	struct sf2_port_mib lan = {}, p5 = {}, p7 = {};
	u32 f0 = 0, f1 = 0, fphys, bphys, cfp_ctl = 0, jumbo = 0;
	u32 tx_level = 0, ring_drops = 0, long_rings = 0;
	u32 ovr5 = 0, mac_cmd = 0, lnk = 0, spd = 0, fc_p = 0, fc_d = 0;
	u32 lp_reason, lp_rport, lp_len;
	u8 lp_proto, lp_flags;
	__be32 lp_sip, lp_dip;
	u16 lp_sport, lp_dport;
	unsigned int af, sf2_r, cfp_r, mem_r, n;
	unsigned long __maybe_unused irq;
	bool running, sf2_is_open;
	const char *ram_mode, *fw_src;

	(void)kp;
	mutex_lock(&hw_lock);
	running = READ_ONCE(nat_running);
	fphys = flows_phys;
	bphys = buffers_phys;
	ram_mode = ram_reserved ? "reserved" : ram_held ? "dynamic" : "none";
	fw_src = arrived == INPUT_BYTES ? (fw_from_fs ? "firmware" : "sysfs") : "none";
	sf2_is_open = sf2_state.open;
	sf2_r = last_sf2_restored;
	cfp_r = last_cfp_restored;
	mem_r = last_mem_restore;
	if (sf2_state.cfp_open && sf2_state.cfp)
		cfp_ctl = readl(sf2_state.cfp + CFP_CTL_REG);
	if (sf2_state.open) {
		if (sf2_state.jumbo)
			jumbo = readl(sf2_state.jumbo);
		if (sf2_state.ovr5)
			ovr5 = readl(sf2_state.ovr5);
		if (sf2_state.lnksts)
			lnk = readl(sf2_state.lnksts);
		if (sf2_state.spdsts)
			spd = readl(sf2_state.spdsts);
		if (sf2_state.fc_port)
			fc_p = readl(sf2_state.fc_port);
		if (sf2_state.fc_drop)
			fc_d = readl(sf2_state.fc_drop);
		for (n = 0; n < ARRAY_SIZE(sf2_state.lan_mib); n++) {
			struct sf2_port_mib d;

			if (!sf2_state.lan_mib[n])
				continue;
			sf2_mib_delta(sf2_state.lan_mib[n], &sf2_state.base_lan[n], &d);
			lan.tx_ucast += d.tx_ucast;
			lan.tx_drop += d.tx_drop;
			lan.tx_indisc += d.tx_indisc;
			lan.tx_pause += d.tx_pause;
			lan.rx_ucast += d.rx_ucast;
			lan.rx_drop += d.rx_drop;
			lan.rx_discard += d.rx_discard;
			lan.rx_pause += d.rx_pause;
		}
		if (sf2_state.p5_mib)
			sf2_mib_delta(sf2_state.p5_mib, &sf2_state.base_p5, &p5);
		if (sf2_state.p7_mib)
			sf2_mib_delta(sf2_state.p7_mib, &sf2_state.base_p7, &p7);
	}
	if (mac1_reg)
		mac_cmd = swab32(readl(mac1_reg));
	if (mac1_cntrs) {
		rx_cnt = swab32(readl(mac1_cntrs + 0x64)) - emac1_rx_base;
		rx_good = swab32(readl(mac1_cntrs + 0x68)) - emac1_rx_good_base;
		tx_cnt = swab32(readl(mac1_cntrs + 0xa8)) - emac1_tx_base;
		tx_good = swab32(readl(mac1_cntrs + 0xec)) - emac1_tx_good_base;
	}
	if (running && mem_open && dhd_attached_count) {
		tx_level = swab32(readl(memory_at(&runner_mem, DHD_TX_POST_THRESH)));
		for (n = 0; n < 5; n++)
			ring_drops += swab32(readl(memory_at(&runner_mem, DHD_FLRING_DROPS + 4 * n)));
	}
#if IS_ENABLED(CONFIG_BCM4908_RUNNER_DHD)
	long_rings = hweight_long(READ_ONCE(dhd_long_used));
	if (running && READ_ONCE(dhd_attached_count)) {
		spin_lock_irqsave(&dhd_tx_lock, irq);
		(void)dhd_poll_complete_rings_locked();
		dhd_reclaim_dropped_locked();
		spin_unlock_irqrestore(&dhd_tx_lock, irq);
	}
#endif
	if (fpm) {
		f0 = readl(fpm + 0x54) & 0x3ffffU;
		f1 = readl(fpm + 0x74) & 0x3ffffU;
	}
	spin_lock_bh(&table_lock);
	af = active_flows;
	spin_unlock_bh(&table_lock);
	mutex_unlock(&hw_lock);

	lp_reason = READ_ONCE(last_punt_reason);
	lp_rport = READ_ONCE(last_punt_rport);
	lp_len = READ_ONCE(last_punt_len);
	lp_proto = READ_ONCE(last_punt_proto);
	lp_flags = READ_ONCE(last_punt_tcp_flags);
	lp_sip = htonl(READ_ONCE(last_punt_sip));
	lp_dip = htonl(READ_ONCE(last_punt_dip));
	lp_sport = READ_ONCE(last_punt_sport);
	lp_dport = READ_ONCE(last_punt_dport);

	return sysfs_emit(buf,
		"running %u\n"
		"ft_bound %u\n"
		"ft_refs %d\n"
		"dry_run %u\n"
		"p5_pause %u\n"
		"flows_phys %08x\n"
		"buffers_phys %08x\n"
		"ram_mode %s\n"
		"fw_source %s\n"
		"sf2_open %u\n"
		"cfp_ctl %04x\n"
		"sf2_ovr5 %02x emac1_cmd %08x\n"
		"sf2_lnk %04x spd %08x fc %04x/%04x jumbo %08x\n"
		"sf2_restored %u\n"
		"cfp_restored %u\n"
		"restore %u\n"
		"active_flows %u\n"
		"total_added %lld\n"
		"total_deleted %lld\n"
		"hw_fwd_pkts %lld\n"
		"hw_fwd_bytes %lld\n"
		"hw_rev_pkts %lld\n"
		"hw_rev_bytes %lld\n"
		"emac1_rx_pkts %llu\n"
		"emac1_rx_good %llu\n"
		"emac1_tx_pkts %llu\n"
		"emac1_tx_good %llu\n"
		"sf2_lan tx=%u drop=%u ind=%u tp=%u rx=%u rdrop=%u rdisc=%u rp=%u\n"
		"sf2_p5 tx=%u drop=%u tp=%u rx=%u rdrop=%u rdisc=%u fcs=%u ovs=%u rp=%u\n"
		"sf2_p7 tx=%u drop=%u ind=%u tp=%u rx=%u rdrop=%u rdisc=%u rp=%u\n"
		"rx_punts %lld\n"
		"rx_reinjected %lld\n"
		"rx_dropped %lld\n"
		"rx_ring %u\n"
		"rx_ring_full %lld\n"
		"punt_r41 %lld\n"
		"punt_r43 %lld\n"
		"punt_other %lld\n"
		"punt_wan %lld\n"
		"punt_lan %lld\n"
		"punt_wifi %lld\n"
		"punt_tcp_finrst %lld\n"
		"punt_tcp_ack %lld\n"
		"punt_tcp_pshack %lld\n"
		"punt_tcp_other %lld\n"
		"last_punt reason=%u rport=%u len=%u proto=%u flags=%02x %pI4:%u -> %pI4:%u\n"
		"skip_unsupported %lld\n"
		"skip_full %lld\n"
		"dry_candidates %lld\n"
		"dhd_radio_mask 0x%x\n"
		"dhd_attached %u\n"
		"dhd_tx_flowrings %u\n"
		"dhd_tx_long_rings %u\n"
		"dhd_tx_xmit %lld\n"
		"dhd_tx_cpl %lld\n"
		"dhd_tx_bad_cpl %lld\n"
		"dhd_tx_reclaimed %lld\n"
		"dhd_tx_dropped %lld\n"
		"dhd_tx_slots_used %u\n"
		"dhd_tx_disable_fail %lld\n"
		"dhd_tx_in_use %u\n"
		"dhd_tx_threshold %u\n"
		"dhd_tx_ring_drops %u\n"
		"dhd_tx_busy %lld\n"
		"dhd_tx_slot_busy %lld\n"
		"dhd_tx_queue_busy %lld\n"
		"wifi_flows_added %lld\n"
		"wifi_rev_added %lld\n"
		"last_wifi w0=%08x w1=%08x eth=%04x\n"
		"free_fpm_0 %u\n"
		"free_fpm_1 %u\n",
		running ? 1 : 0,
		atomic_read(&ft_bind_count) ? 1 : 0,
		atomic_read(&ft_bind_count),
		READ_ONCE(dry_run) ? 1 : 0,
		READ_ONCE(p5_pause) ? 1 : 0,
		fphys, bphys,
		ram_mode, fw_src,
		sf2_is_open ? 1 : 0,
		cfp_ctl,
		ovr5, mac_cmd,
		lnk, spd, fc_p, fc_d, jumbo,
		sf2_r, cfp_r, mem_r,
		af,
		(long long)atomic64_read(&stat_total_added),
		(long long)atomic64_read(&stat_total_deleted),
		(long long)atomic64_read(&stat_hw_fwd_pkts),
		(long long)atomic64_read(&stat_hw_fwd_bytes),
		(long long)atomic64_read(&stat_hw_rev_pkts),
		(long long)atomic64_read(&stat_hw_rev_bytes),
		rx_cnt, rx_good, tx_cnt, tx_good,
		lan.tx_ucast, lan.tx_drop, lan.tx_indisc, lan.tx_pause,
		lan.rx_ucast, lan.rx_drop, lan.rx_discard, lan.rx_pause,
		p5.tx_ucast, p5.tx_drop, p5.tx_pause,
		p5.rx_ucast, p5.rx_drop, p5.rx_discard, p5.rx_fcs, p5.rx_oversize, p5.rx_pause,
		p7.tx_ucast, p7.tx_drop, p7.tx_indisc, p7.tx_pause,
		p7.rx_ucast, p7.rx_drop, p7.rx_discard, p7.rx_pause,
		(long long)atomic64_read(&stat_rx_punts),
		(long long)atomic64_read(&stat_rx_reinjected),
		(long long)atomic64_read(&stat_rx_dropped),
		rx_entries,
		(long long)atomic64_read(&stat_rx_ring_full),
		(long long)atomic64_read(&stat_punt_r41),
		(long long)atomic64_read(&stat_punt_r43),
		(long long)atomic64_read(&stat_punt_other),
		(long long)atomic64_read(&stat_punt_wan),
		(long long)atomic64_read(&stat_punt_lan),
		(long long)atomic64_read(&stat_punt_wifi),
		(long long)atomic64_read(&stat_punt_tcp_finrst),
		(long long)atomic64_read(&stat_punt_tcp_ack),
		(long long)atomic64_read(&stat_punt_tcp_pshack),
		(long long)atomic64_read(&stat_punt_tcp_other),
		lp_reason, lp_rport, lp_len, lp_proto, lp_flags,
		&lp_sip, lp_sport, &lp_dip, lp_dport,
		(long long)atomic64_read(&stat_skip_unsupported),
		(long long)atomic64_read(&stat_skip_full),
		(long long)atomic64_read(&stat_dry_candidates),
		READ_ONCE(dhd_radio_mask),
		READ_ONCE(dhd_attached_count),
		READ_ONCE(dhd_radios[0].active_flowrings) + READ_ONCE(dhd_radios[1].active_flowrings),
		long_rings,
		(long long)atomic64_read(&stat_dhd_tx_xmit),
		(long long)atomic64_read(&stat_dhd_tx_cpl),
		(long long)atomic64_read(&stat_dhd_bad_cpl),
		(long long)atomic64_read(&stat_dhd_tx_reclaimed),
		(long long)atomic64_read(&stat_dhd_tx_dropped),
		bitmap_weight(dhd_tx_slot_used, DHD_TX_SLOTS),
		(long long)atomic64_read(&stat_dhd_disable_fail),
		tx_level & 0xffff, tx_level >> 16, ring_drops,
		slot_busy + queue_busy, slot_busy, queue_busy,
		(long long)atomic64_read(&stat_wifi_added),
		(long long)atomic64_read(&stat_wifi_rev_added),
		READ_ONCE(last_wifi_w0),
		READ_ONCE(last_wifi_w1),
		READ_ONCE(last_wifi_eth),
		f0, f1);
}

static const struct kernel_param_ops stats_ops = { .get = stats_get };
module_param_cb(stats, &stats_ops, NULL, 0400);

static int punts_get(char *buf, const struct kernel_param *kp)
{
	unsigned int i, start;
	int len = 0;

	(void)kp;
	spin_lock_bh(&table_lock);
	start = punt_log_idx;
	for (i = 0; i < PUNT_LOG_SIZE && len < PAGE_SIZE - 160; i++) {
		const struct punt_sample *s = &punt_log[(start + i) % PUNT_LOG_SIZE];
		__be32 sip = htonl(s->sip), dip = htonl(s->dip);

		if (!s->seq)
			continue;
		len += sysfs_emit_at(buf, len,
			"#%u r=%u rp=%u sw=%u tl=%u tag=%08x len=%u ipl=%u ttl=%u tos=%02x p=%u doff=%u fl=%02x tbl=%u %pI4:%u -> %pI4:%u\n",
			s->seq, s->reason, s->rport, s->sw_port, s->tag_len, s->tag_word,
			s->len, s->ip_len, s->ttl, s->tos, s->proto, s->doff, s->tcp_flags, s->in_tbl,
			&sip, s->sport, &dip, s->dport);
	}
	spin_unlock_bh(&table_lock);
	return len;
}

static const struct kernel_param_ops punts_ops = { .get = punts_get };
module_param_cb(punts, &punts_ops, NULL, 0400);

static int flows_get(char *buf, const struct kernel_param *kp)
{
	unsigned int i;
	int len = 0;

	(void)kp;
	spin_lock_bh(&table_lock);
	for (i = 0; i < MAX_RULES_LIMIT && len < PAGE_SIZE - 180; i++) {
		const struct nat_flow_entry *e = &flow_table[i];
		__be32 osip = htonl(e->old_src), odip = htonl(e->old_dst);
		__be32 nsip = htonl(e->new_src), ndip = htonl(e->new_dst);

		if (!e->active)
			continue;
		if (e->from_wifi) {
			len += sysfs_emit_at(buf, len,
				"%u %s w%u.%u->7 %pI4:%u->%pI4:%u nat %pI4:%u->%pI4:%u natc=%04x cfp=- pkts=%llu/%llu age=%lus\n",
				i, e->proto == IPPROTO_TCP ? "tcp" : "udp",
				e->wifi_radio, e->wifi_ifidx,
				&osip, e->old_sport, &odip, e->old_dport,
				&nsip, e->new_sport, &ndip, e->new_dport,
				e->natc_slot, e->hw_pkts, e->hw_bytes,
				(jiffies - e->last_active) / HZ);
		} else if (e->to_wifi) {
			len += sysfs_emit_at(buf, len,
				"%u %s 7->w%u.%u(fr=%u) %pI4:%u->%pI4:%u nat %pI4:%u->%pI4:%u natc=%04x cfp=%u(%u) pkts=%llu/%llu age=%lus\n",
				i, e->proto == IPPROTO_TCP ? "tcp" : "udp",
				e->wifi_radio, e->wifi_ifidx, e->wifi_flow_ring_id,
				&osip, e->old_sport, &odip, e->old_dport,
				&nsip, e->new_sport, &ndip, e->new_dport,
				e->natc_slot, e->cfp_rule, READ_ONCE(e->cfp_hits),
				e->hw_pkts, e->hw_bytes,
				(jiffies - e->last_active) / HZ);
		} else {
			len += sysfs_emit_at(buf, len,
				"%u %s p%u->p%u %pI4:%u->%pI4:%u nat %pI4:%u->%pI4:%u natc=%04x cfp=%u(%u) pkts=%llu/%llu age=%lus\n",
				i, e->proto == IPPROTO_TCP ? "tcp" : "udp",
				e->in_sw_port, e->out_sw_port,
				&osip, e->old_sport, &odip, e->old_dport,
				&nsip, e->new_sport, &ndip, e->new_dport,
				e->natc_slot, e->cfp_rule, READ_ONCE(e->cfp_hits),
				e->hw_pkts, e->hw_bytes,
				(jiffies - e->last_active) / HZ);
		}
	}
	spin_unlock_bh(&table_lock);
	return len;
}

static const struct kernel_param_ops flows_ops = { .get = flows_get };
module_param_cb(flows, &flows_ops, NULL, 0400);

static ssize_t programs_write(struct file *file, struct kobject *kobj, const struct bin_attribute *attr,
			      char *buf, loff_t off, size_t size)
{
	(void)file;
	(void)kobj;
	(void)attr;
	if (off != arrived || off + size > INPUT_BYTES)
		return -EINVAL;
	memcpy((char *)input + off, buf, size);
	arrived += size;
	fw_from_fs = false;
	return size;
}

static const struct bin_attribute programs = {
	.attr = { .name = "programs", .mode = 0200 },
	.size = INPUT_BYTES,
	.write = programs_write,
};

static int __init runner_nat_init(void)
{
	int err = device_open("ac86u_runner_nat");

	if (err)
		return err;
	INIT_WORK(&ft_flush_work, ft_flush_work_fn);
	hrtimer_setup(&rx_timer, rx_timer_fn, CLOCK_MONOTONIC, HRTIMER_MODE_REL_SOFT);

	rx_napi_dev = alloc_netdev_dummy(0);
	if (rx_napi_dev)
		netif_napi_add(rx_napi_dev, &rx_napi, rx_napi_poll);
	input = vzalloc(INPUT_BYTES);
	err = input && rx_napi_dev ? sysfs_create_bin_file(&THIS_MODULE->mkobj.kobj, &programs) : -ENOMEM;
	if (err) {
		vfree(input);
		if (rx_napi_dev) {
			netif_napi_del(&rx_napi);
			free_netdev(rx_napi_dev);
		}
		platform_device_unregister(pdev);
	}
	return err;
}

static void __exit runner_nat_exit(void)
{
	mutex_lock(&hw_lock);
	nat_stop_locked();
	mutex_unlock(&hw_lock);
	sysfs_remove_bin_file(&THIS_MODULE->mkobj.kobj, &programs);
	netif_napi_del(&rx_napi);
	free_netdev(rx_napi_dev);
	vfree(input);
	platform_device_unregister(pdev);
}

module_init(runner_nat_init);
module_exit(runner_nat_exit);
MODULE_FIRMWARE("ac86u-runner/fw_A.bin");
MODULE_FIRMWARE("ac86u-runner/fw_B.bin");
MODULE_FIRMWARE("ac86u-runner/fw_C.bin");
MODULE_FIRMWARE("ac86u-runner/fw_D.bin");
MODULE_FIRMWARE("ac86u-runner/state.bin");
MODULE_DESCRIPTION("Live IPv4 hardware NAT offload over Starfighter 2 port 5 / Runner EMAC 1");
MODULE_LICENSE("GPL");
