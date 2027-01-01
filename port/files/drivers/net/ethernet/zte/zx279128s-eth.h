/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * ZTE zx279128s Ethernet switch and DMA driver: registers and shared state
 *
 * Copyright (C) 2026 Navid Ghahremani <ghahramani.navid@gmail.com>
 */

#ifndef ZX279128S_ETH_H
#define ZX279128S_ETH_H

#include <linux/bitmap.h>
#include <linux/hrtimer.h>
#include <linux/if_ether.h>
#include <linux/in6.h>
#include <linux/mutex.h>
#include <linux/netdevice.h>
#include <linux/notifier.h>
#include <linux/phylink.h>
#include <linux/rhashtable.h>
#include <linux/spinlock.h>
#include <linux/types.h>
#include <linux/workqueue.h>
#include <net/page_pool/types.h>

#define DRV_NAME		"zx279128s-eth"

/*
 * Register offsets from the start of the block (0x92000000). The names follow
 * the vendor modules where they are known. Registers that only appear in the
 * vendor's init sequences, with no known meaning, keep their offsets.
 */

/* Global control */
#define ZX_GLB_RESET		0x000008	/* write 0, then all ones */
#define ZX_GLB_CLK_CTRL		0x040018
#define  ZX_GLB_CLK_CTRL_BITS	GENMASK(1, 0)	/* cleared by the vendor code */
#define ZX_GLB_PORT_CLK_EN	0x04001c	/* bit n: clock of MAC port n */

/* Switch core */
#define ZX_SW_PORT_FILTER(p)	(0x1c0060 + 4 * (p))
#define  ZX_SW_PORT_FILTER_BITS	GENMASK(25, 23)	/* cleared for every port */
#define ZX_SW_FWD_CTRL		0x1cc000
#define  ZX_SW_FWD_CTRL_ON	17

/* IDM (Integrated DMA for Wi-Fi virtual switch ports bp=6,7) */
#define ZX_IDM_BASE		0x1c8000
#define ZX_IDM_CTRL		(ZX_IDM_BASE + 0x00)
#define ZX_IDM_TX_RING_BASE	(ZX_IDM_BASE + 0x04)
#define ZX_IDM_RX_RING_BASE	(ZX_IDM_BASE + 0x08)
#define ZX_IDM_RING_SIZE	(ZX_IDM_BASE + 0x0c)
#define ZX_IDM_TX_INT_THRESH	(ZX_IDM_BASE + 0x10)
#define ZX_IDM_RX_INT_THRESH	(ZX_IDM_BASE + 0x18)
#define ZX_IDM_INT_TIMER	(ZX_IDM_BASE + 0x1c)
#define ZX_IDM_INT_STATUS	(ZX_IDM_BASE + 0x20)
#define  ZX_IDM_INT_RX		BIT(2)
#define  ZX_IDM_INT_TX_DONE	BIT(4)
#define ZX_IDM_INT_MASK		(ZX_IDM_BASE + 0x24)	/* 1: masked */
#define  ZX_IDM_INT_ALL		0x1f
#define ZX_IDM_TX_DOORBELL	(ZX_IDM_BASE + 0x40)
#define ZX_IDM_TX_DONE_CNT	(ZX_IDM_BASE + 0x44)
#define ZX_IDM_RX_DOORBELL	(ZX_IDM_BASE + 0x48)
#define ZX_IDM_RX_AVAIL_CNT	(ZX_IDM_BASE + 0x4c)
#define ZX_IDM_DMA_CTRL2	(ZX_IDM_BASE + 0xc0)

#define ZX_IDM_RING_LEN		4096
#define ZX_IDM_RING_MASK	(ZX_IDM_RING_LEN - 1)
#define ZX_IDM_DESC_SIZE	8
#define ZX_IDM_RING_ALLOC_SIZE	0x10020
#define ZX_IDM_RX_FRAG_SIZE	2048
#define ZX_IDM_RX_HEADROOM	128
#define ZX_IDM_MAX_WIFI_DEVS	16
#define ZX_IDM_MAC_BUCKETS	256
#define ZX_IDM_BRPORT(idm_port)	(6 + (idm_port))

/* Switch port attributes (stock tm.ko "spa") */
#define ZX_SPA_UP_REG_PKT_EN	0x1d4000
#define ZX_SPA_DN_REG_PKT_EN	0x1d4040
#define  ZX_SPA_DN_PPPOE_CTRL	BIT(20)		/* word 0: PPPoE disc/LCP/IPCP */
#define  ZX_SPA_DN_PPPOE_DATA	BIT(27)		/* word 0: PPPoE IPv4/IPv6 data */
#define ZX_SPA_TRAP_DMAC	0x1d41a0	/* 8 bytes per entry */
#define  ZX_SPA_TRAP_DMAC_NUM	3		/* lan, wan, and optional pon0 */
#define ZX_SPA_TRAP_PROTO	0x1d41c0
#define ZX_SPA_TRAP_ETH_TYPE	0x1d41c4	/* 4 x 16 bits, big end first */
#define ZX_SPA_PORT_EN(i)	(0x1d428c + 4 * (i))
#define ZX_SPA_ONU_MAC		0x1d4120	/* 16 x 8 bytes: our MACs, routed */
#define  ZX_SPA_ONU_MAC_NUM	16
#define ZX_SPA_REG_PKT_TCP_ACK	BIT(4)		/* word 2: TCP without payload */

/* MAC ports 0-4 */
#define ZX_MAC_BASE		0x200000
#define ZX_PORT_STRIDE		0x040000
#define ZX_MAC_PORT(p)		(ZX_MAC_BASE + (p) * ZX_PORT_STRIDE)
#define ZX_MAC_CTRL		0x000
#define  ZX_MAC_CTRL_EN		GENMASK(1, 0)	/* receive and transmit */
#define  ZX_MAC_CTRL_FD		BIT(13)		/* full duplex */
#define  ZX_MAC_CTRL_100	BIT(14)		/* 100 Mbit/s, with _MII */
#define  ZX_MAC_CTRL_MII	BIT(15)		/* 10 or 100 Mbit/s */

/* MAC port counters: 32 bits, not cleared by reading */
#define ZX_MAC_TX_HIST(i)	(0x724 + 4 * (i))	/* frame size bins */
#define ZX_MAC_TX_MCAST		0x740
#define ZX_MAC_TX_BCAST		0x744
#define ZX_MAC_TX_OCTETS	0x764
#define ZX_MAC_TX_FRAMES	0x768
#define ZX_MAC_RX_OCTETS	0x784
#define ZX_MAC_RX_BCAST		0x78c
#define ZX_MAC_RX_MCAST		0x790
#define ZX_MAC_RX_HIST(i)	(0x7ac + 4 * (i))
#define ZX_MAC_RX_UCAST		0x7c4
#define ZX_MAC_HIST_BINS	6	/* 64, 65-127, ... 1024 bytes and up */

/* Traffic manager */
#define ZX_TM_BASE		0x340000
#define ZX_TM_CTRL		(ZX_TM_BASE + 0x00)
#define  ZX_TM_CTRL_BIT6	BIT(6)		/* set by the vendor code */
#define ZX_TM_CONFIG_START	(ZX_TM_BASE + 0x04)
#define ZX_TM_TAB0_ADDR		(ZX_TM_BASE + 0xe8)
#define ZX_TM_TAB1_ADDR		(ZX_TM_BASE + 0xec)
#define ZX_TM_BUF_F0		(ZX_TM_BASE + 0xf0)
#define ZX_TM_BUF_START		(ZX_TM_BASE + 0xf4)
#define ZX_TM_BUF_END		(ZX_TM_BASE + 0xf8)
#define ZX_TM_TAB_LIMIT		(ZX_TM_BASE + 0xfc)
#define ZX_TM_INT_STATUS	(ZX_TM_BASE + 0x100)
#define ZX_TM_INT_MASK		(ZX_TM_BASE + 0x104)	/* 1: masked */
#define  ZX_TM_INT_RX		GENMASK_U32(1, 0)		/* frames for the CPU */

/* Traffic manager tables, reached through an indirect access window */
#define ZX_TM_IND_CMD		(ZX_TM_BASE + 0x4014)
#define  ZX_TM_IND_INDEX	GENMASK(21, 0)
#define  ZX_TM_IND_TABLE	GENMASK(26, 22)
#define  ZX_TM_IND_READ		BIT(27)
#define ZX_TM_IND_STATUS	(ZX_TM_BASE + 0x4018)
#define  ZX_TM_IND_READY	BIT(0)
#define ZX_TM_IND_DATA(i)	(ZX_TM_BASE + 0x401c + 4 * (i))
#define ZX_TM_TABLE_QUEUE	0
#define ZX_TM_TABLE_QUEUE_USE	1
#define ZX_TM_TABLE_RED		2
#define ZX_TM_TABLE_SCHED	4

/* Release of consumed RX slots */
#define ZX_RX_REL_CTRL		(ZX_TM_BASE + 0x4064)
#define  ZX_RX_REL_BUSY		BIT(0)
#define ZX_RX_REL_DATA		(ZX_TM_BASE + 0x4068)
#define  ZX_RX_REL_QUEUE	GENMASK(2, 0)
#define  ZX_RX_REL_CLASS	BIT(3)
#define  ZX_RX_REL_COUNT	GENMASK(13, 4)
#define  ZX_RX_REL_BANK		BIT(14)

/* Buffer management unit */
#define ZX_BMU_BASE		(ZX_TM_BASE + 0x8000)
#define ZX_BMU_CTRL		(ZX_BMU_BASE + 0x00)
#define  ZX_BMU_CTRL_EN		BIT(0)
#define ZX_BMU_CFG1		(ZX_BMU_BASE + 0x04)
#define ZX_BMU_CFG2		(ZX_BMU_BASE + 0x08)
#define ZX_BMU_BUF_ID		(ZX_BMU_BASE + 0x0c)
#define  ZX_BMU_BUF_ID_VALID	BIT(31)
#define  ZX_BMU_BUF_ID_BP	GENMASK(15, 0)
#define ZX_BMU_BUF_FREE		(ZX_BMU_BASE + 0x10)
#define ZX_BMU_BUF_ALLOC	(ZX_BMU_BASE + 0x14)
#define  ZX_BMU_BUF_ALLOC_REQ	BIT(0)
#define  ZX_BMU_BUF_ALLOC_BUSY	GENMASK(1, 0)
#define ZX_BMU_FREE_STATUS	(ZX_BMU_BASE + 0xdc)
#define ZX_BMU_FREE_CNT		(ZX_BMU_BASE + 0x80)
#define  ZX_BMU_FREE_SLOTS	GENMASK(8, 3)
#define ZX_BMU_THRES1		(ZX_BMU_BASE + 0x48)
#define ZX_BMU_THRES2		(ZX_BMU_BASE + 0x4c)
#define ZX_BMU_LIMIT1		(ZX_BMU_BASE + 0x58)
#define ZX_BMU_LIMIT2		(ZX_BMU_BASE + 0x5c)

/* DMA engine between the switch and the CPU */
#define ZX_DMA_BASE		(ZX_TM_BASE + 0x10000)
#define ZX_DMA_CTRL		(ZX_DMA_BASE + 0x00)
#define  ZX_DMA_CTRL_EN		GENMASK(19, 16)
#define  ZX_DMA_CTRL_BIT21	BIT(21)		/* always set, as in the vendor code */
#define ZX_DMA_RX_IRQ_TIMER	(ZX_DMA_BASE + 0x30)	/* in 20 ns ticks */
#define ZX_DMA_RX_IRQ_FRAMES	(ZX_DMA_BASE + 0x34)
#define ZX_DMA_RING_CFG		(ZX_DMA_BASE + 0x3c)
#define ZX_DMA_AREA50		(ZX_DMA_BASE + 0x50)	/* Ring 0: upstream PON/OMCI TX ring */
#define ZX_DMA_PON_TX_START	(ZX_DMA_BASE + 0x54)
#define ZX_DMA_PON_TX_DONE	(ZX_DMA_BASE + 0x58)
#define ZX_DMA_TX_RING		(ZX_DMA_BASE + 0x60)	/* Ring 1: downstream UNI/ETH TX ring */
#define ZX_DMA_TX_START		(ZX_DMA_BASE + 0x64)
#define ZX_DMA_RX_QUEUE_CNT(q)	(ZX_DMA_BASE + 0x100 + ((q) * 4))

/* Packet processor */
#define ZX_PP_RESET		0x380000

/* Bridge block (sbrg), ports numbered with ZX_BRPORT() */
#define ZX_SBRG_PORT_CTRL	0x388004
#define ZX_SBRG_FLUSH_PORTS	GENMASK(15, 8)	/* drop the entries of these */
#define ZX_SBRG_FLUSH		BIT(16)
#define ZX_SBRG_IND_CMD		0x388014	/* 27: read, 26-22: memory, 11-0: entry */
#define ZX_SBRG_IND_READ	BIT(27)
#define ZX_SBRG_IND_DONE	0x388018
#define ZX_SBRG_IND_DATA(i)	(0x38801c + 4 * (i))
#define ZX_SBRG_TABLE_SEL	0x388184	/* source table: 4 RAMs of 1024/256/512 */
#define ZX_SBRG_LEARN		0x3881c0	/* ports that learn source MACs */
#define ZX_SBRG_EGRESS(bp)	(0x3883c0 + 4 * (bp))	/* ports bp may send to */
#define ZX_SBRG_MEM_VLAN	4		/* 1 word per VID */
#define ZX_SBRG_VLAN_VALID	BIT(0)
#define ZX_SBRG_VLAN_UNTAG(bp)	(1 << (2 * (bp) + 1))

/* Packet processor tables, reached through an indirect access window:
 * command (index | table << 22 | read << 27), status bit 0 = idle, data.
 * The classifier (CLA) has 17 data words, the packet modifier (PM) 8.
 */
#define ZX_CLA_BASE		0x38c000
#define ZX_PM_BASE		0x39c000
#define ZX_PP_IND_CMD		0x14
#define ZX_PP_IND_STATUS	0x18
#define ZX_PP_IND_DATA		0x1c
#define ZX_PM_IND_DATA_HI	0x100	/* PM data words 4-7 */
#define ZX_PP_IND_READ		BIT(27)

#define ZX_CLA_EXTRA_INDEX	0	/* header fields each packet type extracts */
#define ZX_CLA_EXTRA_RULE	1
#define ZX_CLA_HASH0		2	/* 256 flow entries, CRC-32 slot */
#define ZX_CLA_HASH1		3	/* 128 flow entries, CRC-32C slot */
#define ZX_CLA_AGING		8	/* hit flags, bank 0 then bank 1 */
#define ZX_CLA_DSCP_QID		9	/* 64-entry DSCP/TC -> QID map (ram_index 0..15) */
#define ZX_CLA_W2_QID_DSCP_EN	BIT(25)	/* enable DSCP/TC -> QID lookup in Table 9 */
#define ZX_PM_FLOW		0	/* rewrite of a flow */
#define ZX_PM_NEXT_HOP		1	/* new destination IP and MAC */
#define ZX_PM_VLAN		2	/* VLAN tag values (C-VID/S-VID) */
#define ZX_PM_CMD		3
#define ZX_PM_SUB		6
#define ZX_PM_PPPOE		9	/* PPPoE session ID per subnet (0-15) */
#define ZX_PM_SRC_MAC		12	/* source MAC of each subnet */
#define ZX_PP_TPID0		0x3a0118	/* TPID 0 (0x8100) */
#define ZX_PP_SNAT_IP(s)	(0x3a0400 + (s) * 4)	/* source IP of each subnet */

#define ZX_PPE_HASH0_SIZE	256
#define ZX_PPE_HASH_SIZE	(256 + 128)
/*
 * The rewrite index in a classifier entry has 7 bits (ZX_CLA_W0_FLOW), and
 * the stock firmware never used more than 125, so only 127 flows (1-127) can
 * be offloaded at a time. More would reuse the rewrite of another flow.
 */
#define ZX_PPE_FLOWS		128
#define ZX_PPE_NEXT_HOPS	512
#define ZX_PPE_SUBNETS		16
/* IPv4 TCP/UDP: extract index 9 and its rule; hashed with this rule id */
#define ZX_PPE_V4_INDEX		9
#define ZX_PPE_V4_RULE		0x98
/* IPv6 TCP/UDP: extract index 10 and its rule; hashed with rule id 0 */
#define ZX_PPE_V6_INDEX		10
#define ZX_PPE_V6_RULE		0x00

/* Word 0 and word 1 of a classifier hash entry */
#define ZX_CLA_W0_FLOW		GENMASK(31, 25)	/* packet modifier rewrite index */
#define ZX_CLA_W0_FWD		BIT(24)		/* forward to the egress port */
#define ZX_CLA_W0_EGRESS	GENMASK(23, 12)	/* bridge port or 12-bit GEM port */
#define ZX_CLA_W0_TCONT		GENMASK(11, 7)	/* upstream GPON T-CONT low 5 bits */
#define ZX_CLA_W0_BITS		0x44		/* as in every stock entry */
#define ZX_CLA_W1_PKT_LEN	GENMASK(13, 9)	/* 5-bit sign-mag len delta (4B units) */

/* Bridge ports: 0 is the PON side, 1-5 are the switch ports 0-4 */
#define ZX_BRPORT(p)		((p) + 1)

/* DMA buffer pool: 4096 buffers x 2048 bytes = 8 MiB */
#define ZX_NUM_BUFFERS		4096
#define ZX_BUF_SIZE		2048
#define ZX_BUF_POOL_SIZE	(ZX_NUM_BUFFERS * ZX_BUF_SIZE)

/* Free-index tables (written big-endian u16 per U-Boot convention) */
#define ZX_TAB0_ENTRIES		ZX_NUM_BUFFERS
#define ZX_TAB1_ENTRIES		512

/* DMA descriptor rings */
#define ZX_NUM_TX_DESC		1024
#define ZX_TX_QUEUE_LIMIT	256
#define ZX_TX_RECLAIM_THRESH	32	/* batch read-to-clear ZX_DMA_TX_DONE */
#define ZX_TX_STALL_MS		150	/* trigger DMA recovery on stalled full ring */
#define ZX_TX_POLL_US		250	/* see zx_tx_kick() */

/*
 * The RX interrupt comes after this many frames, or this long after the
 * first one.  Larger batches cost less per frame: 500 us receive faster
 * than polling every 1 ms did and still answer sooner.
 */
#define ZX_RX_IRQ_FRAMES	64
#define ZX_RX_IRQ_USECS		500
#define ZX_NUM_RX_DESC		1024
#define ZX_DESC_SIZE		16	/* bytes per descriptor */

/* Layout of the 16 MiB DMA arena */
#define ZX_DMA_ARENA_SIZE	0x1000000
#define ZX_TAB0_OFFSET		0x800000
#define ZX_RING_ARENA_SIZE	(ZX_DMA_ARENA_SIZE - ZX_TAB0_OFFSET)
#define ZX_TAB1_OFFSET		0x808000
#define ZX_RX_OFFSET		0xa00000
#define ZX_AREA50_OFFSET	0xb00000
#define ZX_TX_OFFSET		0xc00000
/* RX ring of queue q at ZX_RX_OFFSET + bank * 0x20000 + q * 16 KiB (1024 descriptors) */
#define ZX_RX_QUEUE_STRIDE	0x4000
#define ZX_RX_QUEUES		8
#define ZX_RX_BANKS		2
#define ZX_RX_BANK_STRIDE	(ZX_RX_QUEUES * ZX_RX_QUEUE_STRIDE)
#define ZX_DMA_TX_DONE		(ZX_DMA_BASE + 0x68)

struct zx_eth_adapter;

/* One net_device per switch port: ports 0-3 LAN, port 4 WAN */
#define ZX_NUM_PORTS		5
/* TM egress queue of switch port p (as in the vendor driver) */
#define ZX_PORT_TX_QUEUE(p)	(40 + (p))
/* MACs the Linux bridge moved away from a switch port, queued for removal */
#define ZX_SW_FDB_QUEUE		16

/* The MAC counters the driver keeps, see zx_mib_regs[] */
enum zx_mib {
	ZX_MIB_TX_OCTETS,
	ZX_MIB_TX_FRAMES,
	ZX_MIB_TX_MCAST,
	ZX_MIB_TX_BCAST,
	ZX_MIB_TX_HIST,
	ZX_MIB_RX_OCTETS = ZX_MIB_TX_HIST + ZX_MAC_HIST_BINS,
	ZX_MIB_RX_UCAST,
	ZX_MIB_RX_MCAST,
	ZX_MIB_RX_BCAST,
	ZX_MIB_RX_HIST,
	ZX_MIB_NUM = ZX_MIB_RX_HIST + ZX_MAC_HIST_BINS,
};

struct zx_eth_priv {
	struct net_device	*netdev;
	struct zx_eth_adapter	*adapter;
	int			port;
	int			speed;
	int			duplex;
	bool			link_up;
	struct phylink		*phylink;
	struct phylink_config	phylink_config;

	/* MAC counters, summed up into 64 bits (under adapter->mib_lock) */
	u64			mib[ZX_MIB_NUM];
	u32			mib_last[ZX_MIB_NUM];	/* last register values */
};

struct zx_eth_adapter {
	struct device		*dev;
	void __iomem		*base;
	struct napi_struct	napi;
	struct hrtimer		tx_timer;

	struct net_device	*ports[ZX_NUM_PORTS];
	int			open_count;
	int			irq;

	/* DMA arena remains allocated across down/up */
	void			*buffer_pool;
	dma_addr_t		buf_pool_dma;
	void			*ring_arena;
	dma_addr_t		ring_arena_dma;
	void			*pon_tx_ring;
	dma_addr_t		pon_tx_ring_dma;
	void			*tx_ring;
	dma_addr_t		tx_ring_dma;
	void			*rx_ring;
	dma_addr_t		rx_ring_dma;
	void			*tab0;
	dma_addr_t		tab0_dma;
	void			*tab1;
	dma_addr_t		tab1_dma;

	u32			pon_tx_cur_idx;
	u32			pon_tx_pending;
	u32			tx_cur_idx;
	u32			tx_pending;
	u32			tx_complete_cnt;
	u32			tx_done_excess;
	u32			tx_reclaim_resets;
	u32			tx_stall_resets;
	u32			hw_resets;
	unsigned long		tx_stall_start;
	u32			last_tx_complete;
	bool			stall_armed;
	struct work_struct	reset_work;
	struct delayed_work	stall_work;
	u32			bmu_free_slots;
	u32			bmu_alloc_fail;
	u32			bmu_alloc_late;		/* buffers of timed-out requests */
	bool			bmu_alloc_pending;
	u32			bmu_free_fail;
	u32			bmu_free_deferred;
	u32			bmu_free_rh, bmu_free_rt, bmu_free_rc;
	u16			bmu_free_retry[512];
	u32			rx_cur_idx[ZX_RX_BANKS][ZX_RX_QUEUES];
	bool			rx_synced[ZX_RX_BANKS][ZX_RX_QUEUES];
	u32			rx_resync_cnt;
	u32			rx_alias_cnt;
	u32			rx_nobuf_cnt;
	u32			rx_pool1_drop;
	u32			rx_rel_fail;
	u32			rx_rel_pend[ZX_RX_BANKS][ZX_RX_QUEUES][2];
	u32			rx_bad_cnt;

	/* TX ring, BMU buffer allocation and the TX counters */
	spinlock_t		tx_lock;
	/* BMU free register and bmu_free_slots */
	spinlock_t		bmu_free_lock;

	/* MAC counters of all ports, read before their 32 bits wrap */
	struct mutex		mib_lock;
	struct delayed_work	mib_work;

	/* Hardware flow offload (packet processor NAT) */
	struct mutex		ppe_lock;
	bool			ppe_active;
	int			ppe_users;	/* bound flowtables */
	struct rhashtable	ppe_flows;
	DECLARE_BITMAP(ppe_hash_used, ZX_PPE_HASH_SIZE);
	DECLARE_BITMAP(ppe_flow_used, ZX_PPE_FLOWS);
	DECLARE_BITMAP(ppe_nh_used, ZX_PPE_NEXT_HOPS);
	struct {
		u8	mac[ETH_ALEN];
		__be32	ip;
		u16	pppoe_sid;
		int	refs;
	} ppe_subnet[ZX_PPE_SUBNETS];
	u32			ppe_saved[4];
	u32			ppe_count;
	u32			ppe_add_skip;	/* flows the hardware cannot take */
	u32			ppe_add_fail;	/* no free entry, access timeout */
	u32			ppe_skip_in;
	u32			ppe_skip_v4;
	u32			ppe_skip_act;
	u32			ppe_skip_out;
	u32			ppe_skip_mac;
	u32			ppe_pon_up_hits;
	u32			ppe_pon_dn_hits;

	/* Hardware LAN switching between the ports of one Linux bridge */
	spinlock_t		trap_lock;	/* zx_update_traps() */
	struct mutex		sw_lock;
	bool			sw_ready;	/* bridge notifications registered */
	u8			sw_members;	/* bridge ports that switch */
	struct work_struct	sw_work;
	spinlock_t		sw_fdb_lock;	/* the fields below */
	struct net_device	*sw_bridge[ZX_NUM_PORTS];
	bool			sw_recompute;
	u8			sw_flush;	/* bridge ports to flush */
	bool			sw_fdb_overflow;
	unsigned int		sw_fdb_count;
	u8			sw_fdb_mac[ZX_SW_FDB_QUEUE][ETH_ALEN];
	u32			sw_fdb_deleted;
	struct notifier_block	sw_netdev_nb;
	struct notifier_block	sw_switchdev_nb;
	struct notifier_block	sw_switchdev_blocking_nb;

	/* IDM Wi-Fi <-> Switch/PPE hardware offload */
	struct rhashtable	ppe_wifi_ul_flows;
	int			idm_irq;
	bool			idm_ready;
	struct napi_struct	idm_napi;
	struct page_pool	*idm_rx_pool;
	void			*idm_ring_mem;
	dma_addr_t		idm_ring_dma;
	__le32			*idm_rx_ring;
	dma_addr_t		idm_rx_ring_dma;
	__le32			*idm_tx_ring;
	dma_addr_t		idm_tx_ring_dma;

	struct page		**idm_rx_pages;
	u32			*idm_rx_offsets;
	u32			idm_rx_cons;

	spinlock_t		idm_tx_lock;
	struct sk_buff		**idm_tx_skbs;
	dma_addr_t		*idm_tx_dmas;
	u16			*idm_tx_lens;
	u32			idm_tx_prod;
	u32			idm_tx_cons;
	u32			idm_tx_pending;
	u32			idm_tx_unflushed;

	spinlock_t		idm_dev_lock;
	struct net_device	*idm_wifi_devs[ZX_IDM_MAX_WIFI_DEVS];
	u8			idm_wifi_port[ZX_IDM_MAX_WIFI_DEVS];
	u8			idm_wifi_ssid[ZX_IDM_MAX_WIFI_DEVS];
	u8			idm_br_mac[ETH_ALEN];
	bool			idm_br_mac_valid;

	/* Fast direct-mapped MAC tables (256 buckets, lockless RCU-style read) */
	struct {
		u8			mac[ETH_ALEN];
		u8			valid;
		u8			idm_port;
		u8			ssid;
		struct net_device	*dev;
	} idm_sta_tab[ZX_IDM_MAC_BUCKETS];
	struct {
		u8			mac[ETH_ALEN];
		u8			valid;
	} idm_lan_tab[ZX_IDM_MAC_BUCKETS];

	/* IDM debugfs counters */
	u32			idm_irq_cnt;
	u32			idm_rx_pkts;
	u32			idm_rx_drop;
	u32			idm_rx_bcmc_drop;
	u32			idm_rx_nomap;
	u32			idm_tx_l2;
	u32			idm_tx_l3;
	u32			idm_tx_8023;
	u32			idm_tx_done;
	u32			idm_tx_full;
	u32			idm_cpu_fallback;
	u32			idm_wed_tx_pkts;
	u32			idm_wed_tx_fb;
	atomic_t		idm_wed_tx_recycle;
	u32			idm_wed_rx_pkts;
	atomic_t		idm_wed_rx_recycle;

	/* Optional modular GPON (omci + pon0) data path hooks */
	struct net_device	*pon_omci_dev;
	struct net_device	*pon_dev;
	u16			pon_gem_port;
	u8			pon_tcont;
	bool			pon_pppoe_active;
	void			(*pon_rx_omci)(struct net_device *dev,
					       const u8 *data, unsigned int len,
					       u16 gem_port);
};

struct zx_ppe_tuple {
	u8	is_v6;
	u8	proto;
	u16	pad;
	__be16	sport, dport;
	union {
		struct {
			__be32 saddr, daddr;
		} v4;
		struct {
			struct in6_addr saddr, daddr;
		} v6;
	};
};

/* zx279128s-main.c */
bool zx_eth_is_port(const struct net_device *dev);
void zx_set_trap_dmac(struct zx_eth_adapter *adapter, int idx, const u8 *mac);

struct zx_pon_ops {
	struct net_device *omci_dev;
	struct net_device *pon_dev;
	void (*rx_omci)(struct net_device *dev, const u8 *data,
			unsigned int len, u16 gem_port);
};

int zx_eth_register_pon(const struct zx_pon_ops *ops);
void zx_eth_unregister_pon(void);
void zx_eth_set_pon_egress(u16 gem_port, u8 tcont);
void zx_eth_pon_update_mac(void);
int zx_eth_pon_setup_tc(struct net_device *dev, enum tc_setup_type type,
			void *type_data);
netdev_tx_t zx_eth_pon_xmit(struct sk_buff *skb, struct net_device *netdev,
			    u32 desc0, u32 desc1, bool pad_eth);

/* zx279128s-ppe.c */
extern const struct rhashtable_params zx_ppe_ht_params;
extern const struct rhashtable_params zx_ppe_ul_ht_params;
void zx_update_traps(struct zx_eth_adapter *adapter);
void zx_update_mac_tables(struct zx_eth_adapter *adapter);
int zx_eth_setup_tc_adapter(struct zx_eth_adapter *adapter,
			    enum tc_setup_type type, void *type_data);
int zx_eth_setup_tc(struct net_device *dev, enum tc_setup_type type,
		    void *type_data);

/* zx279128s-switch.c */
void zx_sw_init(struct zx_eth_adapter *adapter);
void zx_sw_work(struct work_struct *work);
void zx_sw_port_down(struct zx_eth_adapter *adapter, int port);

/* zx279128s-idm.c */
void zx_idm_init(struct zx_eth_adapter *adapter);
void zx_idm_quiesce(struct zx_eth_adapter *adapter);
void zx_idm_resume(struct zx_eth_adapter *adapter);
void zx_idm_netdev_event(struct zx_eth_adapter *adapter, unsigned long event,
			 struct net_device *dev);
bool zx_idm_is_wifi_dev(struct zx_eth_adapter *adapter,
			const struct net_device *dev);
bool zx_idm_dev_to_brport(struct zx_eth_adapter *adapter,
			  const struct net_device *dev, int *brport);
bool zx_idm_mac_to_brport(struct zx_eth_adapter *adapter,
			  const u8 *mac, int *brport);
bool zx_idm_ifindex_is_wifi(struct zx_eth_adapter *adapter, int ifindex);
bool zx_idm_ifindex_is_bridge(struct zx_eth_adapter *adapter, int ifindex);
struct net_device *zx_idm_get_bridge_dev(struct zx_eth_adapter *adapter,
					 int idm_port);
void zx_idm_learn_lan_mac(struct zx_eth_adapter *adapter, const u8 *mac);
void zx_idm_forget_sta_mac(struct zx_eth_adapter *adapter, const u8 *mac);
struct net_device *zx_idm_resolve_cpu_dev(struct zx_eth_adapter *adapter,
					  int idm_port, const u8 *frame);
void zx_idm_debugfs_show(struct zx_eth_adapter *adapter, struct seq_file *s);
bool zx_idm_wifi_rx(struct sk_buff *skb);
void zx_idm_wifi_rx_flush(void);
bool zx_idm_wifi_rx_8023(struct sk_buff *skb, struct sk_buff_head *batch);
void zx_idm_wifi_rx_submit_batch(struct sk_buff_head *batch);

struct zx_idm_wed_ops {
	bool (*tx_8023)(void *ctx, u8 idm_port, struct page *page,
			dma_addr_t dma, const u8 *data, u32 len);
	void (*tx_flush)(void *ctx);
};

struct zx_idm_ul_item {
	struct page *page;
	dma_addr_t dma;
	u16 len;
	u8 idm_port;
	u8 ssid;
};

#define ZX_IDM_UL_BATCH_MAX	32

struct zx_idm_ul_batch {
	struct zx_idm_ul_item items[ZX_IDM_UL_BATCH_MAX];
	u32 count;
};

void zx_idm_wed_register(const struct zx_idm_wed_ops *ops, void *ctx);
void zx_idm_wed_unregister(void *ctx);
void zx_idm_rx_page_recycle(struct page *page);
bool zx_idm_wifi_rx_page(struct page *page, dma_addr_t dma,
			 const u8 *data, u32 len,
			 struct zx_idm_ul_batch *batch);
void zx_idm_wifi_rx_page_flush(struct zx_idm_ul_batch *batch);

#endif
