// SPDX-License-Identifier: GPL-2.0-only
/*
 * ZTE / Sanechips ZX279128S GPON MAC + SERDES driver (opt-in, modular)
 *
 * Register offsets verified from stock F6600P plat-zxylzb_9128S.ko and zte_gpon.ko:
 *   PON MAC window: 0x920c0000 .. 0x920dffff (relative to 0x92000000 + 0xc0000)
 *     +0x00000  PON_INT_STAT      [8:0]
 *     +0x00004  PON_INT_MASK      [8:0]
 *     +0x04024  RX_PLOAM_CFG      [0]
 *     +0x0403c  DN_PHY_SYNC_CNT   [31:0]
 *     +0x04048  DN_SF_SYNC_CNT    [31:0]
 *     +0x04084  RX_PLOAM_DATA0    [31:0]
 *     +0x04088  RX_PLOAM_DATA1    [31:0]
 *     +0x0408c  RX_PLOAM_DATA2    [31:0]
 *     +0x04094  RX_PLOAM_USED     [1:0] (bit 0: 0=data ready, write 1 to pop/clear)
 *     +0x0409c  RX_PLOAM_CNT      [15:0]
 *     +0x0c000  GEM_AES_TBL[4096] [1:0] (4B stride: bit0=valid, bit1=aes)
 *     +0x10000  DGEM_OMCI_CTRL    [31:20]=OMCI_PORT_ID, [1]=OMCI_DROP
 *     +0x14000  ONU_STATE_ID      [2:0]=ONU_STATE (1..7), [23:16]=ONU_ID
 *     +0x14010  RESPONSE_TIME     [13:0]
 *     +0x14014  RX_EQD            [23:0]
 *     +0x14080  RX_BWMAP_ALLOC[20] 2x (12-bit AllocID + valid bit) per word
 *     +0x18000  UGTC_CTRL         [1]=ONU_LASER_TX_FORCE_CLOSE
 *     +0x18040  TX_SN_MSG0        [31:0] (HW auto-reply SN[0..3])
 *     +0x18044  TX_SN_MSG1        [31:0] (HW auto-reply SN[4..7])
 *     +0x18048  TX_PLOAM_FREE     [31:0] (0=free)
 *     +0x1804c  TX_PLOAM_DATA0    [31:0]
 *     +0x18050  TX_PLOAM_DATA1    [31:0]
 *     +0x18054  TX_PLOAM_DATA2    [31:0]
 *     +0x18058  TX_PLOAM_TIMES    [17:16]=send_times, [5:0]=3
 *     +0x18158  UL_PLOAM_CNT      [7:0]
 *
 *   PON SERDES window: 0x9fe00000 .. 0x9fe00fff
 *     +0x00..+0x2c  SERDES config (reg_def_set + serdes_mode_set(GPON=1))
 *     +0x68         [4]=PLL_LOCK / RX_READY
 *     +0x70         [24]=SERDES_READY
 *
 *   TOP CRM (syscon @ 0x94000000):
 *     +0x08         [5]=SERDES_RST1, [4]=SERDES_RST0
 */

#include <linux/delay.h>
#include <linux/etherdevice.h>
#include <linux/if_arp.h>
#include <linux/interrupt.h>
#include <linux/io.h>
#include <linux/mfd/syscon.h>
#include <linux/module.h>
#include <linux/netdevice.h>
#include <linux/of.h>
#include <linux/platform_device.h>
#include <linux/regmap.h>
#include <linux/spinlock.h>
#include <linux/workqueue.h>
#include "zx279128s-eth.h"

/* Offsets relative to 0x920c0000 */
#define GPON_INT_STAT		0x00000
#define GPON_INT_MASK		0x00004
#define GPON_REG_RC_CTRL	0x00008
#define GPON_DGTC_CTRL		0x04000
#define GPON_ALARM_STAT		0x04014
#define GPON_RX_FEC_CFG		0x0401c
#define GPON_RX_PLOAM_CFG	0x04024
#define GPON_DN_PHY_SYNC_CNT	0x0403c
#define GPON_DN_SF_SYNC_CNT	0x04048
#define GPON_RX_PLOAM_DATA0	0x04084
#define GPON_RX_PLOAM_DATA1	0x04088
#define GPON_RX_PLOAM_DATA2	0x0408c
#define GPON_RX_PLOAM_USED	0x04094
#define GPON_RX_PLOAM_CNT	0x0409c
#define GPON_RX_PLOAM_CRC_ERR	0x040d4
#define GPON_DN_BWMAP_CNT	0x0411c
#define GPON_GEM_AES_TBL	0x0c000
#define GPON_DGEM_OMCI_CTRL	0x10000
#define GPON_ONU_STATE_ID	0x14000
#define GPON_TX_RADOM_DELAY	0x14004
#define GPON_TX_RADOM_EN	0x14008
#define GPON_RESPONSE_TIME	0x14010
#define GPON_RX_EQD		0x14014
#define GPON_STARTTIME_CHK	0x14018
#define GPON_RX_BWMAP_DEFAULT	0x1407c
#define GPON_RX_BWMAP_ALLOC	0x14080
#define GPON_RX_BWMAP_SN_SLOT	0x140cc
#define GPON_RX_BWMAP_TCONT_MAP	0x14180
#define GPON_UGTC_CTRL		0x18000
#define GPON_UGTC_TX_EN1	0x18004
#define GPON_UGTC_TX_EN2	0x1800c
#define GPON_TX_SN_MSG0		0x18040
#define GPON_TX_SN_MSG1		0x18044
#define GPON_TX_PLOAM_FREE	0x18048
#define GPON_TX_PLOAM_DATA0	0x1804c
#define GPON_TX_PLOAM_DATA1	0x18050
#define GPON_TX_PLOAM_DATA2	0x18054
#define GPON_TX_PLOAM_TIMES	0x18058
#define GPON_TX_PWR_LEVEL	0x18064
#define GPON_TX_PREAMBLE_LEN	0x180d4
#define GPON_TX_PREAMBLE_PAT	0x180d8
#define GPON_TX_DELIM_LEN	0x180dc
#define GPON_TX_DELIM_VAL	0x180e0
#define GPON_TX_PLO_RD_REQ	0x180e4
#define GPON_UGTC_BURST_E8	0x180e8
#define GPON_UGTC_BURST_F4	0x180f4
#define GPON_UGTC_BURST_F8	0x180f8
#define GPON_UGTC_BURST_FC	0x180fc
#define GPON_UL_SN_CNT		0x18140
#define GPON_UL_PLOAM_CNT	0x18158
#define GPON_UGTC_BWMAP_PLOAMU	0x181d8
#define GPON_TCNT_BWMAP_CNT	0x1825c
#define GPON_ADD_IDLE_LINE	0x1c40c
#define GPON_IDLE_RECOVER_LEN	0x1c414

/* PON Global Control @ 0x92040000 */
#define PON_GLB_PHYS		0x92040000
#define PON_GLB_MODE_SEL	0x18
#define PON_GLB_RAM_INIT	0x1c
#define PON_GLB_MAX_PLI_SLICE	0x20
#define PON_GLB_TX_CFG24	0x24
#define PON_GLB_INT_STAT	0x40
#define PON_GLB_INT_MASK	0x44
#define PON_GLB_OPT_CTRL	0x68

#define GPON_MAX_ALLOC_SLOTS	40

/* SERDES offsets relative to 0x9fe00000 */
#define SERDES_REG_00		0x00
#define SERDES_REG_04		0x04
#define SERDES_REG_08		0x08
#define SERDES_REG_0C		0x0c
#define SERDES_REG_10		0x10
#define SERDES_REG_14		0x14
#define SERDES_REG_18		0x18
#define SERDES_REG_1C		0x1c
#define SERDES_REG_20		0x20
#define SERDES_REG_24		0x24
#define SERDES_REG_28		0x28
#define SERDES_REG_2C		0x2c
#define SERDES_STAT_68		0x68
#define SERDES_STAT_70		0x70

#define TOP_CRM_PON_RST		0x08
#define TOP_CRM_PON_CLK		0x0c
#define TOP_CRM_PON_PLL0	0x50
#define TOP_CRM_PON_PLL1	0x54

/* ITU-T G.984.3 Downstream PLOAM message IDs */
#define PLOAMD_UPSTREAM_OVERHEAD	0x01
#define PLOAMD_ASSIGN_ONU_ID		0x03
#define PLOAMD_RANGING_TIME		0x04
#define PLOAMD_DEACTIVATE_ONU_ID	0x05
#define PLOAMD_DISABLE_SERIAL_NUM	0x06
#define PLOAMD_ENCRYPTED_PORT_ID	0x08
#define PLOAMD_REQUEST_PASSWORD		0x09
#define PLOAMD_ASSIGN_ALLOC_ID		0x0a
#define PLOAMD_REQUEST_KEY		0x0c
#define PLOAMD_CONFIGURE_PORT_ID	0x0e
#define PLOAMD_PST			0x10
#define PLOAMD_POPUP			0x11
#define PLOAMD_BER_INTERVAL		0x12
#define PLOAMD_KEY_SWITCHING_TIME	0x13
#define PLOAMD_EXTENDED_BURST_LEN	0x14

/* ITU-T G.984.3 Upstream PLOAM message IDs */
#define PLOAMU_PASSWORD			0x02
#define PLOAMU_ACKNOWLEDGE		0x09

struct zx_gpon {
	struct device *dev;
	void __iomem *mac;
	void __iomem *glb;
	void __iomem *serdes;
	struct regmap *top_crm;
	int irq;
	spinlock_t lock;

	u8 onu_state;		/* 1..7 = O1..O7 */
	u8 onu_id;		/* 0..254, 0xff = unassigned */
	u16 omcc_port;
	u32 eqd;
	bool laser_force_off;
	bool tx_enabled;
	bool irq_enabled;
	u8 serial[8];		/* 4-byte ASCII vendor + 4-byte binary SN */
	u8 ploam_pwd[10];
	u16 alloc_ids[GPON_MAX_ALLOC_SLOTS];
	u8 t1_pre, t2_pre, t3_pat;
	u8 ext_t3_pre, ext_t3_rang;
	u32 last_pre_len, last_delim;
	bool ext_burst_valid;

	u64 irq_cnt;
	u64 rx_ploam_sw;
	u64 tx_ploam_sw;
	u8 last_ploam[12];

	/* Data path netdevs (registered with zx279128s-eth TM DMA ring) */
	struct net_device *omci_dev;
	struct net_device *pon_dev;
	u16 data_gem_port;
	u8 data_tcont;
	u64 omci_rx_cnt;
	u64 omci_tx_cnt;

	/* Optical LOS/LOF & O5 grant-loss auto-recovery */
	struct delayed_work link_work;
	u32 last_tcnt_bw;
	u8 no_grant_secs;
	u8 ranging_secs;
};

struct zx_gpon_net_priv {
	struct zx_gpon *gp;
};

static void zx_gpon_rmw(void __iomem *reg, u32 mask, u32 val)
{
	u32 v = readl(reg);

	v = (v & ~mask) | (val & mask);
	writel(v, reg);
}

static void zx_gpon_program_sn_locked(struct zx_gpon *gp)
{
	u32 w0 = ((u32)gp->serial[0] << 24) | ((u32)gp->serial[1] << 16) |
		 ((u32)gp->serial[2] << 8)  | gp->serial[3];
	u32 w1 = ((u32)gp->serial[4] << 24) | ((u32)gp->serial[5] << 16) |
		 ((u32)gp->serial[6] << 8)  | gp->serial[7];

	writel(w0, gp->mac + GPON_TX_SN_MSG0);
	writel(w1, gp->mac + GPON_TX_SN_MSG1);
}

static int zx_gpon_send_ploamu_locked(struct zx_gpon *gp, u8 onu_id, u8 msg_id,
				      const u8 payload[10], u8 times)
{
	u32 w0, w1, w2;
	int tries = 50;

	while (readl(gp->mac + GPON_TX_PLOAM_FREE) != 0 && tries-- > 0)
		udelay(5);
	if (tries < 0)
		return -EBUSY;

	w0 = ((u32)onu_id << 24) | ((u32)msg_id << 16) |
	     ((u32)payload[0] << 8) | payload[1];
	w1 = ((u32)payload[2] << 24) | ((u32)payload[3] << 16) |
	     ((u32)payload[4] << 8)  | payload[5];
	w2 = ((u32)payload[6] << 24) | ((u32)payload[7] << 16) |
	     ((u32)payload[8] << 8)  | payload[9];

	writel(((u32)(times & 0x3) << 16) | 3u, gp->mac + GPON_TX_PLOAM_TIMES);
	writel(w0, gp->mac + GPON_TX_PLOAM_DATA0);
	writel(w1, gp->mac + GPON_TX_PLOAM_DATA1);
	writel(w2, gp->mac + GPON_TX_PLOAM_DATA2);
	writel(1u, gp->mac + GPON_TX_PLOAM_FREE); /* doorbell: trigger HW PLOAMu TX */
	gp->tx_ploam_sw++;
	return 0;
}

static void zx_gpon_send_ack_locked(struct zx_gpon *gp, const u8 rx_msg[12])
{
	u8 pay[10];

	pay[0] = rx_msg[1]; /* acknowledged downstream msg_id */
	memcpy(pay + 1, rx_msg, 9);
	zx_gpon_send_ploamu_locked(gp, gp->onu_id, PLOAMU_ACKNOWLEDGE, pay, 1);
}

static void zx_gpon_set_alloc_id_locked(struct zx_gpon *gp, u16 alloc_id, bool add)
{
	int i, free_slot = -1;
	u32 reg_off, v;

	for (i = 0; i < GPON_MAX_ALLOC_SLOTS; i++) {
		if (gp->alloc_ids[i] == alloc_id) {
			if (!add) {
				gp->alloc_ids[i] = 0xffff;
				reg_off = GPON_RX_BWMAP_ALLOC + (i / 2) * 4;
				v = readl(gp->mac + reg_off);
				if ((i & 1) == 0)
					v &= ~0x1fffu;
				else
					v &= ~(0x1fffu << 16);
				writel(v, gp->mac + reg_off);
			}
			return;
		}
		if (free_slot < 0 && gp->alloc_ids[i] == 0xffff)
			free_slot = i;
	}

	if (add && free_slot >= 0) {
		gp->alloc_ids[free_slot] = alloc_id & 0xfff;
		reg_off = GPON_RX_BWMAP_ALLOC + (free_slot / 2) * 4;
		v = readl(gp->mac + reg_off);
		if ((free_slot & 1) == 0)
			v = (v & ~0x1fffu) | (alloc_id & 0xfffu) | BIT(12);
		else
			v = (v & ~(0x1fffu << 16)) | ((u32)(alloc_id & 0xfffu) << 16) | BIT(28);
		writel(v, gp->mac + reg_off);
	}
}

static void zx_gpon_set_sn_grant_locked(struct zx_gpon *gp, bool enable)
{
	u32 v = readl(gp->mac + GPON_RX_BWMAP_SN_SLOT);

	v &= ~(0x1fffu << 16);
	if (enable)
		v |= BIT(28) | (254u << 16); /* Slot 40: Alloc-ID 254 (SN discovery grant) */
	writel(v, gp->mac + GPON_RX_BWMAP_SN_SLOT);
}

static void zx_gpon_clear_alloc_ids_locked(struct zx_gpon *gp)
{
	int i;

	for (i = 0; i < GPON_MAX_ALLOC_SLOTS; i++)
		gp->alloc_ids[i] = 0xffff;
	writel(0, gp->mac + GPON_RX_BWMAP_DEFAULT);
	for (i = 0; i < GPON_MAX_ALLOC_SLOTS / 2; i++)
		writel(0, gp->mac + GPON_RX_BWMAP_ALLOC + i * 4);
	/* Keep SN_SLOT disabled until O3 + tx_enable=1 so UTXC never ingests grants while TX is off */
	zx_gpon_set_sn_grant_locked(gp, false);
}

static void zx_gpon_set_state_locked(struct zx_gpon *gp, u8 state)
{
	u32 v;

	if (state < 1 || state > 7)
		return;
	gp->onu_state = state;
	v = readl(gp->mac + GPON_ONU_STATE_ID);
	v = (v & ~0x7u) | (state & 0x7u);
	writel(v, gp->mac + GPON_ONU_STATE_ID);
	if (gp->pon_dev) {
		if (state == 5)
			netif_carrier_on(gp->pon_dev);
		else
			netif_carrier_off(gp->pon_dev);
	}
	if (gp->omci_dev) {
		if (state == 5)
			netif_carrier_on(gp->omci_dev);
		else
			netif_carrier_off(gp->omci_dev);
	}
}

static void zx_gpon_set_onu_id_locked(struct zx_gpon *gp, u8 onu_id)
{
	u32 v;

	gp->onu_id = onu_id;
	v = readl(gp->mac + GPON_ONU_STATE_ID);
	v = (v & ~(0xffu << 16)) | ((u32)onu_id << 16);
	writel(v, gp->mac + GPON_ONU_STATE_ID);
}

static void zx_gpon_set_laser_force_off_locked(struct zx_gpon *gp, bool off)
{
	u32 v;

	gp->laser_force_off = off;
	v = readl(gp->mac + GPON_UGTC_CTRL);
	if (off)
		v |= BIT(1);
	else
		v &= ~BIT(1);
	writel(v, gp->mac + GPON_UGTC_CTRL);
}

/* Matches zte_gpon.ko zteGponOnuMacTxConfigSet (product_vid=0x95 F6600P) using exact RMW masks */
static void zx_gpon_set_tx_enable_locked(struct zx_gpon *gp, bool en)
{
	u32 v;

	gp->tx_enabled = en;
	if (en) {
		zx_gpon_rmw(gp->mac + GPON_UGTC_BURST_E8, 0x0000ffffu, (0x11u << 8) | 0x01u);
		zx_gpon_rmw(gp->mac + GPON_UGTC_BURST_FC, 0x0000007fu, 0x01u);
		/* Board ID 0x95 (F6600P V9.1.41) burst polarity/enable */
		zx_gpon_rmw(gp->mac + GPON_UGTC_BURST_F8, 0x000000ffu, 0x0fu);
		if (gp->glb) {
			v = readl(gp->glb + PON_GLB_OPT_CTRL);
			v |= BIT(2);  /* id=655 TX enable */
			v &= ~BIT(3); /* id=656 OptPower ON (active-low) */
			writel(v, gp->glb + PON_GLB_OPT_CTRL);
		}
		zx_gpon_set_laser_force_off_locked(gp, false);
		zx_gpon_rmw(gp->mac + GPON_UGTC_TX_EN1, 0x1u, 1u);
		zx_gpon_rmw(gp->mac + GPON_UGTC_TX_EN2, 0x1u, 1u);
		zx_gpon_rmw(gp->mac + GPON_UGTC_BURST_F4, 0x1u, 1u);
		if (gp->onu_state == 3)
			zx_gpon_set_sn_grant_locked(gp, true);
	} else {
		zx_gpon_set_sn_grant_locked(gp, false);
		zx_gpon_rmw(gp->mac + GPON_UGTC_BURST_E8, 0x0000ffffu, 0u);
		zx_gpon_rmw(gp->mac + GPON_UGTC_BURST_FC, 0x0000007fu, 0u);
		if (gp->glb) {
			v = readl(gp->glb + PON_GLB_OPT_CTRL);
			v &= ~BIT(2);
			/* Keep OptPower (bit 3 = 0) ON so RX path stays active; TX is killed by UGTC_CTRL bit 1 */
			v &= ~BIT(3);
			writel(v, gp->glb + PON_GLB_OPT_CTRL);
		}
		zx_gpon_rmw(gp->mac + GPON_UGTC_TX_EN1, 0x1u, 0u);
		zx_gpon_rmw(gp->mac + GPON_UGTC_TX_EN2, 0x1u, 0u);
		zx_gpon_rmw(gp->mac + GPON_UGTC_BURST_F4, 0x1u, 0u);
		zx_gpon_set_laser_force_off_locked(gp, true);
	}
}

static void zx_gpon_set_omcc_port_locked(struct zx_gpon *gp, u16 port_id, bool enable)
{
	u32 v;

	gp->omcc_port = enable ? (port_id & 0xfff) : 0;
	v = readl(gp->mac + GPON_DGEM_OMCI_CTRL);
	v = (v & ~(0xfffu << 20)) | ((u32)(port_id & 0xfff) << 20);
	if (enable)
		v &= ~BIT(1);
	else
		v |= BIT(1);
	writel(v, gp->mac + GPON_DGEM_OMCI_CTRL);
}

/* Matches plat-zxylzb_9128S.ko ref_clk_set(0=GPON) + zx_pon_clk_reset_init(0=GPON) + zx_pon_clk_reset() */
static void zx_gpon_serdes_init(struct zx_gpon *gp)
{
	int i;

	if (gp->top_crm) {
		/* Enable GPON MAC clock gates (zx_pon_clk_reset: top_crm+0x0c |= 0x1e0) */
		regmap_update_bits(gp->top_crm, TOP_CRM_PON_CLK, 0x1e0u, 0x1e0u);

		/*
		 * Configure PON PLL in fractional mode for exact GPON 155.52 MHz refclk:
		 *   25 MHz * (93 + 0x4fdf3b / 2^24) / (1 * 5 * 3) = 155.520000 MHz
		 *   155.52 MHz * 16 = 2.48832 Gbps downstream GPON line rate
		 */
		regmap_update_bits(gp->top_crm, TOP_CRM_PON_PLL0, BIT(31), BIT(31));
		regmap_update_bits(gp->top_crm, TOP_CRM_PON_PLL0, BIT(27) | BIT(24), 0);
		regmap_update_bits(gp->top_crm, TOP_CRM_PON_PLL0,
				   0x00ffffffu,
				   (1u << 18) | (93u << 6) | (5u << 3) | 3u);
		regmap_update_bits(gp->top_crm, TOP_CRM_PON_PLL1,
				   0x0fffffffu, BIT(26) | 0x004fdf3bu);
		msleep(100);
		regmap_update_bits(gp->top_crm, TOP_CRM_PON_PLL0, BIT(31), 0);
		msleep(50);

		/* Reset SERDES */
		regmap_update_bits(gp->top_crm, TOP_CRM_PON_RST, BIT(5) | BIT(4), 0);
		msleep(10);
		regmap_update_bits(gp->top_crm, TOP_CRM_PON_RST, BIT(5), BIT(5));
		msleep(10);
	}

	/* reg_def_set — native GPON 2.488G/1.244G SERDES configuration (mode=0) */
	writel(0x800180a7, gp->serdes + SERDES_REG_00);
	writel(0x0000008f, gp->serdes + SERDES_REG_04);
	writel(0x00000540, gp->serdes + SERDES_REG_08);
	writel(0x00000004, gp->serdes + SERDES_REG_0C);
	writel(0x00000000, gp->serdes + SERDES_REG_10);
	writel(0x018a6400, gp->serdes + SERDES_REG_14);
	writel(0x00b50140, gp->serdes + SERDES_REG_18);
	writel(0x01216000, gp->serdes + SERDES_REG_1C);
	writel(0x40000000, gp->serdes + SERDES_REG_20);
	writel(0x0b510007, gp->serdes + SERDES_REG_24);
	writel(0x00000000, gp->serdes + SERDES_REG_28);
	writel(0x00000000, gp->serdes + SERDES_REG_2C);
	writel(0xa02e2400, gp->serdes + 0x30);
	writel(0xc0593d44, gp->serdes + 0x34);
	writel(0x00000f0f, gp->serdes + 0x38);
	writel(0x00000000, gp->serdes + 0x3c);
	writel(0x003c0000, gp->serdes + 0x40);
	writel(0xea00a013, gp->serdes + 0x44);
	writel(0x101038ca, gp->serdes + 0x48);
	writel(0x0005a008, gp->serdes + 0x4c);
	writel(0x33333333, gp->serdes + 0x50);
	writel(0x33333333, gp->serdes + 0x54);
	writel(0x03e23333, gp->serdes + 0x58);
	writel(0x00040244, gp->serdes + 0x5c);

	if (gp->top_crm)
		regmap_update_bits(gp->top_crm, TOP_CRM_PON_RST, BIT(4), BIT(4));

	for (i = 0; i < 20; i++) {
		if ((readl(gp->serdes + SERDES_STAT_68) & BIT(4)) &&
		    (readl(gp->serdes + SERDES_STAT_70) & BIT(24)))
			break;
		msleep(1);
	}
}

static void zx_gpon_apply_preamble_locked(struct zx_gpon *gp)
{
	u32 t1_bits = (u32)gp->t1_pre << 3;
	u32 t2_bits = (u32)gp->t2_pre << 3;
	u32 t3_bytes = 1;
	u32 t3_bits, pre_val;

	if (gp->ext_burst_valid)
		t3_bytes = (gp->onu_state >= 5) ? gp->ext_t3_rang : gp->ext_t3_pre;
	t3_bits = t3_bytes << 3;
	if (t3_bits > 0x3ffu)
		t3_bits = 0x3ffu;

	pre_val = ((t1_bits & 0xffu) << 18) | ((t2_bits & 0xffu) << 10) | (t3_bits & 0x3ffu);
	if (pre_val == gp->last_pre_len && readl(gp->mac + GPON_TX_PREAMBLE_PAT) == gp->t3_pat)
		return;
	gp->last_pre_len = pre_val;

	zx_gpon_rmw(gp->mac + GPON_TX_PREAMBLE_LEN, 0x03ffffffu, pre_val);
	zx_gpon_rmw(gp->mac + GPON_TX_PREAMBLE_PAT, 0x000000ffu, gp->t3_pat);
	zx_gpon_rmw(gp->mac + GPON_TX_PLO_RD_REQ, 0x1u, 1u);
}

static void zx_gpon_handle_ploamd_locked(struct zx_gpon *gp, const u8 msg[12])
{
	u8 onu_id = msg[0];
	u8 msg_id = msg[1];

	memcpy(gp->last_ploam, msg, 12);
	gp->rx_ploam_sw++;
	if (gp->rx_ploam_sw <= 40 || (msg_id != PLOAMD_UPSTREAM_OVERHEAD && msg_id != PLOAMD_EXTENDED_BURST_LEN))
		dev_dbg(gp->dev, "PLOAMd #%llu: %12phN (state=O%u)\n",
			gp->rx_ploam_sw, msg, gp->onu_state);

	/* Ignore unicast PLOAMs for other ONUs */
	if (onu_id != 0xff && onu_id != gp->onu_id)
		return;

	switch (msg_id) {
	case PLOAMD_UPSTREAM_OVERHEAD: {
		/*
		 * G.984.3 Upstream_Overhead:
		 *   msg[2] = guard_bits, msg[3] = type1_preamble_bytes,
		 *   msg[4] = type2_preamble_bytes, msg[5] = type3_preamble_pattern,
		 *   msg[6..8] = delimiter bytes 0..2, msg[9] = flags
		 */
		u32 delim = ((u32)msg[6] << 16) | ((u32)msg[7] << 8) | msg[8];
		u8 pwr_lvl = msg[9] & 0x03u;

		gp->t1_pre = msg[3];
		gp->t2_pre = msg[4];
		gp->t3_pat = msg[5];
		if (pwr_lvl != 3)
			zx_gpon_rmw(gp->mac + GPON_TX_PWR_LEVEL, 0x3u, pwr_lvl);
		if (delim != gp->last_delim) {
			gp->last_delim = delim;
			gp->last_pre_len = 0; /* force latch once ext_burst arrives */
			zx_gpon_rmw(gp->mac + GPON_TX_DELIM_LEN, 0x3u, 3u);
			zx_gpon_rmw(gp->mac + GPON_TX_DELIM_VAL, 0x00ffffffu, delim);
		}
		if (gp->ext_burst_valid) {
			zx_gpon_apply_preamble_locked(gp);
			if (gp->onu_state == 1 || gp->onu_state == 2) {
				zx_gpon_rmw(gp->mac + GPON_TX_RADOM_DELAY, 0xffu, 16u);
				zx_gpon_rmw(gp->mac + GPON_TX_RADOM_EN, 0x1u, 1u);
				zx_gpon_set_state_locked(gp, 3); /* O2/O3 Serial Number */
				if (gp->tx_enabled)
					zx_gpon_set_sn_grant_locked(gp, true);
			}
		}
		break;
	}
	case PLOAMD_EXTENDED_BURST_LEN:
		gp->ext_t3_pre = msg[2];
		gp->ext_t3_rang = msg[3];
		gp->ext_burst_valid = true;
		if (gp->last_delim) {
			zx_gpon_apply_preamble_locked(gp);
			if (gp->onu_state == 1 || gp->onu_state == 2) {
				zx_gpon_rmw(gp->mac + GPON_TX_RADOM_DELAY, 0xffu, 16u);
				zx_gpon_rmw(gp->mac + GPON_TX_RADOM_EN, 0x1u, 1u);
				zx_gpon_set_state_locked(gp, 3); /* O2/O3 Serial Number */
				if (gp->tx_enabled)
					zx_gpon_set_sn_grant_locked(gp, true);
			}
		}
		break;
	case PLOAMD_ASSIGN_ONU_ID:
		if (memcmp(msg + 3, gp->serial, 8) == 0 &&
		    (gp->onu_state != 4 || gp->onu_id != msg[2])) {
			zx_gpon_set_sn_grant_locked(gp, false);
			zx_gpon_rmw(gp->mac + GPON_TX_RADOM_EN, 0x1u, 0u);
			zx_gpon_set_onu_id_locked(gp, msg[2]);
			zx_gpon_set_state_locked(gp, 4); /* O4 Ranging */
			/* Slot 0 (0x1407c): Default T-CONT Alloc-ID = ONU-ID, map to T-CONT 0 */
			writel(BIT(12) | (msg[2] & 0xfffu), gp->mac + GPON_RX_BWMAP_DEFAULT);
			zx_gpon_rmw(gp->mac + GPON_RX_BWMAP_TCONT_MAP, 0x3fu, 0u);
			dev_info(gp->dev, "Assigned ONU-ID=%u -> O4 Ranging\n", msg[2]);
		}
		break;
	case PLOAMD_RANGING_TIME:
		if (onu_id == gp->onu_id && (msg[2] & 0x01) == 0) {
			u32 eqd = ((u32)msg[3] << 24) | ((u32)msg[4] << 16) |
				  ((u32)msg[5] << 8) | msg[6];
			if (eqd != gp->eqd || gp->onu_state != 5) {
				u32 byte_eqd = (eqd >> 3) & 0xfffffu;
				u32 bit_eqd = eqd & 0x7u;
				u32 frames = byte_eqd / 19440u;
				u32 rem_bytes = byte_eqd % 19440u;
				u32 eqd_reg = ((bit_eqd & 0x7u) << 21) |
					      ((frames & 0x1fu) << 16) |
					      (rem_bytes & 0xffffu);

				gp->eqd = eqd;
				writel(eqd_reg, gp->mac + GPON_RX_EQD);
				zx_gpon_set_state_locked(gp, 5); /* O5 Operation */
				zx_gpon_apply_preamble_locked(gp);
				dev_info(gp->dev, "Ranged EqD=%u (reg=0x%06x) -> O5 Operation!\n",
					 eqd, eqd_reg);
			}
		}
		break;
	case PLOAMD_REQUEST_PASSWORD:
		if (onu_id == gp->onu_id)
			zx_gpon_send_ploamu_locked(gp, gp->onu_id, PLOAMU_PASSWORD,
						   gp->ploam_pwd, 3);
		break;
	case PLOAMD_ASSIGN_ALLOC_ID:
		if (onu_id == gp->onu_id) {
			u16 aid = ((u16)msg[2] << 4) | (msg[3] >> 4);
			bool add = (msg[4] != 0xff);
			zx_gpon_set_alloc_id_locked(gp, aid, add);
			zx_gpon_send_ack_locked(gp, msg);
		}
		break;
	case PLOAMD_CONFIGURE_PORT_ID:
		if (onu_id == gp->onu_id) {
			bool en = !!(msg[2] & 0x01);
			u16 port = ((u16)msg[3] << 4) | (msg[4] >> 4);
			zx_gpon_set_omcc_port_locked(gp, port, en);
			writel(en ? 1u : 0u, gp->mac + GPON_GEM_AES_TBL + (port & 0xfffu) * 4);
			zx_gpon_send_ack_locked(gp, msg);
		}
		break;
	case PLOAMD_ENCRYPTED_PORT_ID:
		if (onu_id == gp->onu_id) {
			bool enc = !!(msg[2] & 0x01);
			u16 port = ((u16)msg[3] << 4) | (msg[4] >> 4);
			u32 v = readl(gp->mac + GPON_GEM_AES_TBL + (port & 0xfffu) * 4);
			if (enc)
				v |= BIT(1);
			else
				v &= ~BIT(1);
			writel(v, gp->mac + GPON_GEM_AES_TBL + (port & 0xfffu) * 4);
			zx_gpon_send_ack_locked(gp, msg);
		}
		break;
	case PLOAMD_BER_INTERVAL:
	case PLOAMD_KEY_SWITCHING_TIME:
	case PLOAMD_PST:
		if (onu_id == gp->onu_id)
			zx_gpon_send_ack_locked(gp, msg);
		break;
	case PLOAMD_DEACTIVATE_ONU_ID:
		zx_gpon_clear_alloc_ids_locked(gp);
		zx_gpon_set_onu_id_locked(gp, 0xff);
		zx_gpon_set_omcc_port_locked(gp, 0, false);
		gp->eqd = 0;
		writel(0, gp->mac + GPON_RX_EQD);
		zx_gpon_set_state_locked(gp, 2); /* Back to O2 Standby */
		break;
	case PLOAMD_DISABLE_SERIAL_NUM:
		if (msg[2] == 0xff && memcmp(msg + 3, gp->serial, 8) == 0) {
			zx_gpon_set_laser_force_off_locked(gp, true);
			zx_gpon_set_state_locked(gp, 7); /* O7 Emergency Stop */
		} else if (msg[2] == 0x00 &&
			   (memcmp(msg + 3, gp->serial, 8) == 0 || msg[3] == 0xff)) {
			zx_gpon_set_state_locked(gp, 2);
		}
		break;
	case PLOAMD_POPUP:
		if (gp->onu_state == 6)
			zx_gpon_set_state_locked(gp, 4);
		break;
	default:
		break;
	}
}

static irqreturn_t zx_gpon_irq(int irq, void *dev_id)
{
	struct zx_gpon *gp = dev_id;
	unsigned long flags;
	u32 stat, mask;
	int budget = 16;

	spin_lock_irqsave(&gp->lock, flags);
	mask = readl(gp->mac + GPON_INT_MASK) & 0x1ffu;
	stat = readl(gp->mac + GPON_INT_STAT) & ~mask & 0x1ffu;
	if (!stat) {
		spin_unlock_irqrestore(&gp->lock, flags);
		return IRQ_NONE;
	}

	gp->irq_cnt++;

	/* Drain any pending RX PLOAM messages (bit 0 = 1 means data ready!) */
	while (budget-- > 0 && (readl(gp->mac + GPON_RX_PLOAM_USED) & BIT(0))) {
		u32 w0 = readl(gp->mac + GPON_RX_PLOAM_DATA0);
		u32 w1 = readl(gp->mac + GPON_RX_PLOAM_DATA1);
		u32 w2 = readl(gp->mac + GPON_RX_PLOAM_DATA2);
		u8 msg[12] = {
			w0 >> 24, w0 >> 16, w0 >> 8, w0,
			w1 >> 24, w1 >> 16, w1 >> 8, w1,
			w2 >> 24, w2 >> 16, w2 >> 8, w2,
		};
		writel(0, gp->mac + GPON_RX_PLOAM_USED);
		zx_gpon_handle_ploamd_locked(gp, msg);
	}

	/* Clear status (W1C fallback) */
	writel(stat, gp->mac + GPON_INT_STAT);

	/* Storm guard: if RX PLOAM IRQ is still asserted after 100k IRQs, auto-mask */
	if (gp->irq_cnt > 100000) {
		writel(0x1ffu, gp->mac + GPON_INT_MASK);
		gp->irq_enabled = false;
	}

	spin_unlock_irqrestore(&gp->lock, flags);
	return IRQ_HANDLED;
}

/* ---- sysfs attributes ---- */

static ssize_t state_show(struct device *dev, struct device_attribute *attr, char *buf)
{
	struct zx_gpon *gp = dev_get_drvdata(dev);
	u32 hw_st = readl(gp->mac + GPON_ONU_STATE_ID) & 0x7u;

	return sysfs_emit(buf, "O%u\n", hw_st ? hw_st : gp->onu_state);
}

static ssize_t state_store(struct device *dev, struct device_attribute *attr,
			   const char *buf, size_t count)
{
	struct zx_gpon *gp = dev_get_drvdata(dev);
	unsigned long val, flags;

	if (kstrtoul(buf, 0, &val) || val < 1 || val > 7)
		return -EINVAL;

	spin_lock_irqsave(&gp->lock, flags);
	zx_gpon_set_state_locked(gp, (u8)val);
	spin_unlock_irqrestore(&gp->lock, flags);
	return count;
}
static DEVICE_ATTR_RW(state);

static ssize_t onu_id_show(struct device *dev, struct device_attribute *attr, char *buf)
{
	struct zx_gpon *gp = dev_get_drvdata(dev);
	u32 id = (readl(gp->mac + GPON_ONU_STATE_ID) >> 16) & 0xffu;

	if (id == 0xff)
		return sysfs_emit(buf, "unassigned\n");
	return sysfs_emit(buf, "%u\n", id);
}
static DEVICE_ATTR_RO(onu_id);

static ssize_t omcc_port_show(struct device *dev, struct device_attribute *attr, char *buf)
{
	struct zx_gpon *gp = dev_get_drvdata(dev);

	return sysfs_emit(buf, "%u\n", gp->omcc_port);
}
static DEVICE_ATTR_RO(omcc_port);

static ssize_t serial_show(struct device *dev, struct device_attribute *attr, char *buf)
{
	struct zx_gpon *gp = dev_get_drvdata(dev);

	return sysfs_emit(buf, "%c%c%c%c%02X%02X%02X%02X\n",
			  gp->serial[0], gp->serial[1], gp->serial[2], gp->serial[3],
			  gp->serial[4], gp->serial[5], gp->serial[6], gp->serial[7]);
}

static ssize_t serial_store(struct device *dev, struct device_attribute *attr,
			    const char *buf, size_t count)
{
	struct zx_gpon *gp = dev_get_drvdata(dev);
	unsigned int b4, b5, b6, b7;
	unsigned long flags;

	if (count < 12)
		return -EINVAL;
	if (sscanf(buf + 4, "%02x%02x%02x%02x", &b4, &b5, &b6, &b7) != 4)
		return -EINVAL;

	spin_lock_irqsave(&gp->lock, flags);
	memcpy(gp->serial, buf, 4);
	gp->serial[4] = b4;
	gp->serial[5] = b5;
	gp->serial[6] = b6;
	gp->serial[7] = b7;
	zx_gpon_program_sn_locked(gp);
	spin_unlock_irqrestore(&gp->lock, flags);
	return count;
}
static DEVICE_ATTR_RW(serial);

static ssize_t ploam_pwd_show(struct device *dev, struct device_attribute *attr, char *buf)
{
	struct zx_gpon *gp = dev_get_drvdata(dev);

	return sysfs_emit(buf, "%10phN\n", gp->ploam_pwd);
}

static ssize_t ploam_pwd_store(struct device *dev, struct device_attribute *attr,
			       const char *buf, size_t count)
{
	struct zx_gpon *gp = dev_get_drvdata(dev);
	u8 tmp[10] = { 0 };
	const char *p = buf;
	size_t len = count;
	unsigned long flags;

	while (len > 0 && (p[len - 1] == '\n' || p[len - 1] == '\r'))
		len--;

	if (len >= 2 && p[0] == '0' && (p[1] == 'x' || p[1] == 'X')) {
		p += 2;
		len -= 2;
		if (len > 20 || (len & 1) || hex2bin(tmp, p, len / 2))
			return -EINVAL;
	} else if (len == 20 && hex2bin(tmp, p, 10) == 0) {
		/* 20-char raw hex password */
	} else {
		if (len > 10)
			len = 10;
		memcpy(tmp, p, len);
	}

	spin_lock_irqsave(&gp->lock, flags);
	memcpy(gp->ploam_pwd, tmp, 10);
	spin_unlock_irqrestore(&gp->lock, flags);
	return count;
}
static DEVICE_ATTR_RW(ploam_pwd);

static ssize_t serdes_ready_show(struct device *dev, struct device_attribute *attr, char *buf)
{
	struct zx_gpon *gp = dev_get_drvdata(dev);
	u32 r68 = readl(gp->serdes + SERDES_STAT_68);

	return sysfs_emit(buf, "%u\n", !!(r68 & BIT(4)));
}
static DEVICE_ATTR_RO(serdes_ready);

static ssize_t rx_ploam_cnt_show(struct device *dev, struct device_attribute *attr, char *buf)
{
	struct zx_gpon *gp = dev_get_drvdata(dev);
	u32 hw = readl(gp->mac + GPON_RX_PLOAM_CNT) & 0xffffu;

	return sysfs_emit(buf, "%u\n", hw);
}
static DEVICE_ATTR_RO(rx_ploam_cnt);

static ssize_t tx_ploam_cnt_show(struct device *dev, struct device_attribute *attr, char *buf)
{
	struct zx_gpon *gp = dev_get_drvdata(dev);
	u32 hw = readl(gp->mac + GPON_UL_PLOAM_CNT) & 0xffu;

	return sysfs_emit(buf, "%u\n", hw);
}
static DEVICE_ATTR_RO(tx_ploam_cnt);

static ssize_t laser_force_off_show(struct device *dev, struct device_attribute *attr, char *buf)
{
	struct zx_gpon *gp = dev_get_drvdata(dev);
	u32 v = readl(gp->mac + GPON_UGTC_CTRL);

	return sysfs_emit(buf, "%u\n", !!(v & BIT(1)));
}

static ssize_t laser_force_off_store(struct device *dev, struct device_attribute *attr,
				     const char *buf, size_t count)
{
	struct zx_gpon *gp = dev_get_drvdata(dev);
	unsigned long val, flags;

	if (kstrtoul(buf, 0, &val))
		return -EINVAL;

	spin_lock_irqsave(&gp->lock, flags);
	zx_gpon_set_laser_force_off_locked(gp, !!val);
	spin_unlock_irqrestore(&gp->lock, flags);
	return count;
}
static DEVICE_ATTR_RW(laser_force_off);

static ssize_t tx_enable_show(struct device *dev, struct device_attribute *attr, char *buf)
{
	struct zx_gpon *gp = dev_get_drvdata(dev);

	return sysfs_emit(buf, "%u\n", gp->tx_enabled ? 1 : 0);
}

static ssize_t tx_enable_store(struct device *dev, struct device_attribute *attr,
			       const char *buf, size_t count)
{
	struct zx_gpon *gp = dev_get_drvdata(dev);
	unsigned long val, flags;

	if (kstrtoul(buf, 0, &val))
		return -EINVAL;

	spin_lock_irqsave(&gp->lock, flags);
	zx_gpon_set_tx_enable_locked(gp, !!val);
	spin_unlock_irqrestore(&gp->lock, flags);
	return count;
}
static DEVICE_ATTR_RW(tx_enable);

static ssize_t irq_enable_show(struct device *dev, struct device_attribute *attr, char *buf)
{
	struct zx_gpon *gp = dev_get_drvdata(dev);

	return sysfs_emit(buf, "%u\n", gp->irq_enabled ? 1 : 0);
}

static void zx_gpon_reset_to_state_locked(struct zx_gpon *gp, u8 new_state)
{
	zx_gpon_clear_alloc_ids_locked(gp);
	zx_gpon_set_onu_id_locked(gp, 0xff);
	zx_gpon_set_omcc_port_locked(gp, 0, false);
	gp->eqd = 0;
	writel(0, gp->mac + GPON_RX_EQD);
	gp->data_gem_port = 0;
	gp->data_tcont = 0;
	zx_gpon_set_state_locked(gp, new_state);
}

static void zx_gpon_link_work_fn(struct work_struct *work)
{
	struct zx_gpon *gp = container_of(work, struct zx_gpon, link_work.work);
	unsigned long flags;
	u32 alarm, tcnt_bw;
	bool reschedule;

	spin_lock_irqsave(&gp->lock, flags);
	reschedule = gp->irq_enabled;
	if (!reschedule) {
		spin_unlock_irqrestore(&gp->lock, flags);
		return;
	}

	alarm = readl(gp->mac + GPON_ALARM_STAT) & 0x3fu;
	tcnt_bw = readl(gp->mac + GPON_TCNT_BWMAP_CNT) & 0xffu;

	if (alarm & 0x30u) {
		/* Optical LOS or LOF: drop to O1 Initial so replug re-ranges cleanly */
		if (gp->onu_state != 1) {
			zx_gpon_reset_to_state_locked(gp, 1);
			dev_info(gp->dev, "Optical LOS/LOF (alarm=0x%02x) -> O1 Initial\n",
				 alarm);
		}
		gp->no_grant_secs = 0;
		gp->ranging_secs = 0;
	} else if (gp->onu_state == 1) {
		zx_gpon_set_state_locked(gp, 2);
		gp->no_grant_secs = 0;
		gp->ranging_secs = 0;
		dev_info(gp->dev, "Downstream optical lock -> O2 Standby\n");
	} else if (gp->onu_state == 5) {
		gp->ranging_secs = 0;
		if (tcnt_bw == gp->last_tcnt_bw) {
			if (++gp->no_grant_secs >= 4) {
				zx_gpon_reset_to_state_locked(gp, 2);
				gp->no_grant_secs = 0;
				dev_info(gp->dev, "Lost OLT grants in O5 -> O2 Standby (re-ranging)\n");
			}
		} else {
			gp->last_tcnt_bw = tcnt_bw;
			gp->no_grant_secs = 0;
		}
	} else if (gp->onu_state == 3 || gp->onu_state == 4) {
		gp->no_grant_secs = 0;
		if (++gp->ranging_secs >= 10) {
			zx_gpon_reset_to_state_locked(gp, 2);
			gp->ranging_secs = 0;
		}
	} else {
		gp->no_grant_secs = 0;
		gp->ranging_secs = 0;
	}
	spin_unlock_irqrestore(&gp->lock, flags);

	if (reschedule)
		schedule_delayed_work(&gp->link_work, HZ);
}

static ssize_t irq_enable_store(struct device *dev, struct device_attribute *attr,
				const char *buf, size_t count)
{
	struct zx_gpon *gp = dev_get_drvdata(dev);
	unsigned long val, flags;

	if (kstrtoul(buf, 0, &val))
		return -EINVAL;

	spin_lock_irqsave(&gp->lock, flags);
	gp->irq_enabled = !!val;
	if (gp->irq_enabled) {
		/* Flush any stale RX PLOAM slot and pending status before unmasking */
		writel(0, gp->mac + GPON_RX_PLOAM_USED);
		writel(0x1ffu, gp->mac + GPON_INT_STAT);
		gp->last_tcnt_bw = readl(gp->mac + GPON_TCNT_BWMAP_CNT) & 0xffu;
		gp->no_grant_secs = 0;
		gp->ranging_secs = 0;
	}
	/* Active-low mask: 0 = unmasked, 1 = masked. Unmask ONLY bit 7 (RX PLOAM). */
	writel(gp->irq_enabled ? 0x17fu : 0x1ffu, gp->mac + GPON_INT_MASK);
	spin_unlock_irqrestore(&gp->lock, flags);

	if (gp->irq_enabled)
		schedule_delayed_work(&gp->link_work, HZ);
	else
		cancel_delayed_work_sync(&gp->link_work);
	return count;
}
static DEVICE_ATTR_RW(irq_enable);

static ssize_t regs_show(struct device *dev, struct device_attribute *attr, char *buf)
{
	struct zx_gpon *gp = dev_get_drvdata(dev);

	u32 crm08 = 0, crm0c = 0;

	if (gp->top_crm) {
		regmap_read(gp->top_crm, TOP_CRM_PON_RST, &crm08);
		regmap_read(gp->top_crm, TOP_CRM_PON_CLK, &crm0c);
	}

	return sysfs_emit(buf,
			  "crm=08:%08x/0c:%08x int_stat=0x%08x int_mask=0x%08x glb_int=0x%08x/0x%08x alarm=0x%02x fec=0x%08x\n"
			  "dgtc_ctrl=0x%08x onu_st_id=0x%08x eqd=0x%06x resp_t=0x%04x st_chk=0x%02x\n"
			  "ugtc_ctrl=0x%08x tx_en=%u/%u burst=e8:%04x/f4:%x/f8:%02x/fc:%x glb_opt=0x%08x\n"
			  "pre_len=0x%08x delim=0x%06x plo_req=%x sn_slot=0x%08x radom=%u/%u\n"
			  "phy_sync=%u bwmap=%u ugtc_bw=%u tcnt_bw=%u crc_err=%u\n"
			  "ul_sn=%u ul_144=%u ul_148=%u ul_14c=%u ul_150=%u ul_154=%u ul_158=%u glb_1c=0x%x\n"
			  "tx_sn=0x%08x%08x serdes_68=0x%08x serdes_70=0x%08x dgem_omci=0x%08x gem_rx=%u\n"
			  "irq_cnt=%llu rx_ploam_sw=%llu tx_ploam_sw=%llu last_ploam=%12phN\n",
			  crm08, crm0c,
			  readl(gp->mac + GPON_INT_STAT),
			  readl(gp->mac + GPON_INT_MASK),
			  gp->glb ? readl(gp->glb + PON_GLB_INT_STAT) : 0,
			  gp->glb ? readl(gp->glb + PON_GLB_INT_MASK) : 0,
			  readl(gp->mac + GPON_ALARM_STAT) & 0x3fu,
			  readl(gp->mac + GPON_RX_FEC_CFG),
			  readl(gp->mac + GPON_DGTC_CTRL),
			  readl(gp->mac + GPON_ONU_STATE_ID),
			  readl(gp->mac + GPON_RX_EQD) & 0xffffffu,
			  readl(gp->mac + GPON_RESPONSE_TIME) & 0x3fffu,
			  readl(gp->mac + GPON_STARTTIME_CHK) & 0xffu,
			  readl(gp->mac + GPON_UGTC_CTRL),
			  readl(gp->mac + GPON_UGTC_TX_EN1) & 1u,
			  readl(gp->mac + GPON_UGTC_TX_EN2) & 1u,
			  readl(gp->mac + GPON_UGTC_BURST_E8) & 0xffffu,
			  readl(gp->mac + GPON_UGTC_BURST_F4) & 1u,
			  readl(gp->mac + GPON_UGTC_BURST_F8) & 0xffu,
			  readl(gp->mac + GPON_UGTC_BURST_FC) & 0x7fu,
			  gp->glb ? readl(gp->glb + PON_GLB_OPT_CTRL) : 0,
			  readl(gp->mac + GPON_TX_PREAMBLE_LEN),
			  readl(gp->mac + GPON_TX_DELIM_VAL) & 0xffffffu,
			  readl(gp->mac + GPON_TX_PLO_RD_REQ) & 1u,
			  readl(gp->mac + GPON_RX_BWMAP_SN_SLOT),
			  readl(gp->mac + GPON_TX_RADOM_DELAY) & 0xffu,
			  readl(gp->mac + GPON_TX_RADOM_EN) & 1u,
			  readl(gp->mac + GPON_DN_PHY_SYNC_CNT),
			  readl(gp->mac + GPON_DN_BWMAP_CNT) & 0xffffu,
			  readl(gp->mac + GPON_UGTC_BWMAP_PLOAMU) & 0xffu,
			  readl(gp->mac + GPON_TCNT_BWMAP_CNT) & 0xffu,
			  readl(gp->mac + GPON_RX_PLOAM_CRC_ERR) & 0xffu,
			  readl(gp->mac + GPON_UL_SN_CNT) & 0xfu,
			  readl(gp->mac + 0x18144) & 0xffu,
			  readl(gp->mac + 0x18148) & 0xfu,
			  readl(gp->mac + 0x1814c) & 0xfu,
			  readl(gp->mac + 0x18150) & 0xffu,
			  readl(gp->mac + 0x18154) & 0xffu,
			  readl(gp->mac + GPON_UL_PLOAM_CNT) & 0xffu,
			  gp->glb ? readl(gp->glb + PON_GLB_RAM_INIT) : 0,
			  readl(gp->mac + GPON_TX_SN_MSG0),
			  readl(gp->mac + GPON_TX_SN_MSG1),
			  readl(gp->serdes + SERDES_STAT_68),
			  readl(gp->serdes + SERDES_STAT_70),
			  readl(gp->mac + GPON_DGEM_OMCI_CTRL),
			  readl(gp->mac + 0x10100),
			  gp->irq_cnt, gp->rx_ploam_sw, gp->tx_ploam_sw,
			  gp->last_ploam);
}
/* ---- OMCI & PON0 netdevs (attached to zx279128s-eth TM DMA) ---- */

static void zx_gpon_rx_omci(struct net_device *dev, const u8 *data,
			    unsigned int len, u16 gem_port)
{
	struct zx_gpon_net_priv *np = netdev_priv(dev);
	struct zx_gpon *gp = np->gp;
	struct sk_buff *skb;

	gp->omci_rx_cnt++;
	dev_dbg(gp->dev, "OMCI RX #%llu (port=%u len=%u): %*phN\n",
		gp->omci_rx_cnt, gem_port, len,
		min_t(unsigned int, len, 16), data);

	if (!(dev->flags & IFF_UP)) {
		dev_dstats_rx_dropped(dev);
		return;
	}
	skb = netdev_alloc_skb(dev, len);
	if (!skb) {
		dev_dstats_rx_dropped(dev);
		return;
	}
	skb_put_data(skb, data, len);
	skb->dev = dev;
	skb->protocol = htons(0x88b5);
	skb_reset_mac_header(skb);
	dev_dstats_rx_add(dev, len);
	netif_receive_skb(skb);
}

static int zx_gpon_net_open(struct net_device *dev)
{
	netif_start_queue(dev);
	return 0;
}

static int zx_gpon_net_stop(struct net_device *dev)
{
	netif_stop_queue(dev);
	return 0;
}

static netdev_tx_t zx_omci_xmit(struct sk_buff *skb, struct net_device *dev)
{
	struct zx_gpon_net_priv *np = netdev_priv(dev);
	struct zx_gpon *gp = np->gp;
	u16 omcc = READ_ONCE(gp->omcc_port);

	if (READ_ONCE(gp->onu_state) != 5 || !omcc) {
		dev_kfree_skb_any(skb);
		dev_dstats_tx_dropped(dev);
		return NETDEV_TX_OK;
	}
	gp->omci_tx_cnt++;
	dev_dbg(gp->dev, "OMCI TX #%llu (port=%u len=%u): %*phN\n",
		gp->omci_tx_cnt, omcc, skb->len,
		min_t(unsigned int, skb->len, 16), skb->data);
	return zx_eth_pon_xmit(skb, dev, 0xe0000080u,
			       0x00050000u | (omcc & 0xfffu), false);
}

static const struct net_device_ops zx_omci_netdev_ops = {
	.ndo_open	= zx_gpon_net_open,
	.ndo_stop	= zx_gpon_net_stop,
	.ndo_start_xmit	= zx_omci_xmit,
};

static void zx_omci_setup(struct net_device *dev)
{
	dev->type = ARPHRD_NONE;
	dev->hard_header_len = 0;
	dev->addr_len = 0;
	dev->mtu = 2000;
	dev->min_mtu = 1;
	dev->max_mtu = 2000;
	dev->flags = IFF_NOARP | IFF_POINTOPOINT;
	dev->netdev_ops = &zx_omci_netdev_ops;
	dev->pcpu_stat_type = NETDEV_PCPU_STAT_DSTATS;
}

static netdev_tx_t zx_pon_xmit(struct sk_buff *skb, struct net_device *dev)
{
	struct zx_gpon_net_priv *np = netdev_priv(dev);
	struct zx_gpon *gp = np->gp;
	u16 gem = READ_ONCE(gp->data_gem_port);
	u8 tcont = READ_ONCE(gp->data_tcont);
	u32 desc0, desc1;

	if (READ_ONCE(gp->onu_state) != 5 || !gem) {
		dev_kfree_skb_any(skb);
		dev_dstats_tx_dropped(dev);
		return NETDEV_TX_OK;
	}
	desc0 = ((u32)(tcont & 0x3fu) << 20) | 0xc9u;
	desc1 = 0x00010000u | (gem & 0xfffu);
	return zx_eth_pon_xmit(skb, dev, desc0, desc1, true);
}

static void zx_pon_program_trap_dmac(const u8 *mac)
{
	void __iomem *spa = ioremap(0x921d41b0, 8); /* ZX_SPA_TRAP_DMAC slot 2 */

	if (!spa)
		return;
	writel(((u32)mac[2] << 24) | ((u32)mac[3] << 16) |
	       ((u32)mac[4] << 8) | mac[5], spa);
	writel(((u32)mac[0] << 8) | mac[1], spa + 4);
	iounmap(spa);
}

static int zx_pon_set_mac_address(struct net_device *dev, void *p)
{
	int ret = eth_mac_addr(dev, p);

	if (!ret)
		zx_pon_program_trap_dmac(dev->dev_addr);
	return ret;
}

static const struct net_device_ops zx_pon_netdev_ops = {
	.ndo_open		= zx_gpon_net_open,
	.ndo_stop		= zx_gpon_net_stop,
	.ndo_start_xmit		= zx_pon_xmit,
	.ndo_set_mac_address	= zx_pon_set_mac_address,
};

static ssize_t gem_port_show(struct device *dev, struct device_attribute *attr, char *buf)
{
	struct zx_gpon *gp = dev_get_drvdata(dev);

	return sysfs_emit(buf, "%u\n", gp->data_gem_port);
}

static ssize_t gem_port_store(struct device *dev, struct device_attribute *attr,
			      const char *buf, size_t count)
{
	struct zx_gpon *gp = dev_get_drvdata(dev);
	u32 port, enc = 0;
	char op[8];
	unsigned long flags;
	int n;

	n = sscanf(buf, "%u %7s %u", &port, op, &enc);
	if (n < 2 || port >= 4096)
		return -EINVAL;

	spin_lock_irqsave(&gp->lock, flags);
	if (!strcmp(op, "add")) {
		writel(1u | (enc ? 2u : 0u), gp->mac + GPON_GEM_AES_TBL + port * 4);
		if (port != gp->omcc_port)
			gp->data_gem_port = port;
	} else if (!strcmp(op, "del")) {
		writel(0u, gp->mac + GPON_GEM_AES_TBL + port * 4);
		if (gp->data_gem_port == port)
			gp->data_gem_port = 0;
	} else {
		spin_unlock_irqrestore(&gp->lock, flags);
		return -EINVAL;
	}
	spin_unlock_irqrestore(&gp->lock, flags);
	return count;
}
static DEVICE_ATTR_RW(gem_port);

static ssize_t tcont_show(struct device *dev, struct device_attribute *attr, char *buf)
{
	struct zx_gpon *gp = dev_get_drvdata(dev);

	return sysfs_emit(buf, "%u\n", gp->data_tcont);
}

static ssize_t tcont_store(struct device *dev, struct device_attribute *attr,
			   const char *buf, size_t count)
{
	struct zx_gpon *gp = dev_get_drvdata(dev);
	u32 alloc_id, tcont_id;
	unsigned long flags;
	int i, slot = -1;

	if (sscanf(buf, "%u %u", &alloc_id, &tcont_id) != 2 ||
	    alloc_id >= 4096 || tcont_id >= 32)
		return -EINVAL;

	spin_lock_irqsave(&gp->lock, flags);
	zx_gpon_set_alloc_id_locked(gp, alloc_id, true);
	for (i = 0; i < GPON_MAX_ALLOC_SLOTS; i++) {
		if (gp->alloc_ids[i] == alloc_id) {
			slot = i + 1; /* slot 0 is Default T-CONT (0x1407c), slots 1..39 in 0x14080 */
			break;
		}
	}
	if (slot >= 0) {
		u32 word = slot / 5;
		u32 shift = (slot % 5) * 6;

		zx_gpon_rmw(gp->mac + GPON_RX_BWMAP_TCONT_MAP + word * 4,
			    0x3fu << shift, (tcont_id & 0x3fu) << shift);
		gp->data_tcont = tcont_id;
	}
	spin_unlock_irqrestore(&gp->lock, flags);
	return count;
}
static DEVICE_ATTR_RW(tcont);

static DEVICE_ATTR_RO(regs);

static struct attribute *zx_gpon_attrs[] = {
	&dev_attr_state.attr,
	&dev_attr_onu_id.attr,
	&dev_attr_omcc_port.attr,
	&dev_attr_serial.attr,
	&dev_attr_ploam_pwd.attr,
	&dev_attr_serdes_ready.attr,
	&dev_attr_rx_ploam_cnt.attr,
	&dev_attr_tx_ploam_cnt.attr,
	&dev_attr_laser_force_off.attr,
	&dev_attr_tx_enable.attr,
	&dev_attr_irq_enable.attr,
	&dev_attr_gem_port.attr,
	&dev_attr_tcont.attr,
	&dev_attr_regs.attr,
	NULL,
};

static const struct attribute_group zx_gpon_attr_group = {
	.attrs = zx_gpon_attrs,
};

static int zx_gpon_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct resource *res;
	struct zx_gpon *gp;
	unsigned long flags;
	int ret;

	gp = devm_kzalloc(dev, sizeof(*gp), GFP_KERNEL);
	if (!gp)
		return -ENOMEM;

	gp->dev = dev;
	spin_lock_init(&gp->lock);
	INIT_DELAYED_WORK(&gp->link_work, zx_gpon_link_work_fn);
	memcpy(gp->serial, "ZTEG0000", 8);

	/*
	 * 0x920c0000..0x920dffff sits inside the 4 MiB 0x92000000 networking
	 * complex already claimed by 92000000.ethernet; use devm_ioremap()
	 * rather than exclusive request_mem_region().
	 */
	res = platform_get_resource(pdev, IORESOURCE_MEM, 0);
	if (!res)
		return -ENODEV;
	gp->mac = devm_ioremap(dev, res->start, resource_size(res));
	if (!gp->mac)
		return -ENOMEM;

	gp->glb = devm_ioremap(dev, PON_GLB_PHYS, 0x1000);

	gp->serdes = devm_platform_ioremap_resource(pdev, 1);
	if (IS_ERR(gp->serdes))
		return PTR_ERR(gp->serdes);

	gp->top_crm = syscon_regmap_lookup_by_phandle(dev->of_node, "zte,top-crm");
	if (IS_ERR(gp->top_crm)) {
		dev_warn(dev, "zte,top-crm syscon not found, skipping SERDES reset\n");
		gp->top_crm = NULL;
	}

	gp->irq = platform_get_irq(pdev, 0);
	if (gp->irq < 0)
		return gp->irq;

	/* Select GPON mode (0) and unmask GPON MAC top IRQ (bit 0 = 0) */
	if (gp->glb) {
		writel(0, gp->glb + PON_GLB_MODE_SEL);
		writel(400, gp->glb + PON_GLB_MAX_PLI_SLICE);
		writel(200, gp->glb + PON_GLB_TX_CFG24);
		writel(0xfffffffeu, gp->glb + PON_GLB_INT_MASK);
	}

	/* Initialize SERDES + GPON MAC clocks (TOP_CRM+0x0c |= 0x1e0) */
	zx_gpon_serdes_init(gp);

	/* Initialize GPON MAC internal RAMs (AES/Report/BWmap) now that MAC clocks are ON */
	if (gp->glb) {
		int tries = 400;

		writel(0x0fu, gp->glb + PON_GLB_RAM_INIT);
		while ((readl(gp->glb + PON_GLB_RAM_INIT) & 0x0fu) && tries-- > 0)
			udelay(10);
	}

	/* Put GPON MAC into O1 with RX enabled and TX laser hard-OFF by default */
	spin_lock_irqsave(&gp->lock, flags);
	writel(1, gp->mac + GPON_REG_RC_CTRL);
	writel(0x1ffu, gp->mac + GPON_INT_MASK);
	zx_gpon_clear_alloc_ids_locked(gp);
	zx_gpon_program_sn_locked(gp);
	zx_gpon_set_tx_enable_locked(gp, false);
	zx_gpon_set_onu_id_locked(gp, 0xff);
	zx_gpon_set_omcc_port_locked(gp, 0, false);
	gp->eqd = 0;
	writel(0, gp->mac + GPON_RX_EQD);
	zx_gpon_set_state_locked(gp, 1); /* O1 Initial */
	/* Enable DGTC RX + descrambler (bit 2) + bit_order (bit 1) + M1=2, M2=5 -> 0x0527 */
	writel((5u << 8) | (2u << 4) | BIT(2) | BIT(1) | BIT(0), gp->mac + GPON_DGTC_CTRL);
	writel(0x08u, gp->mac + GPON_RX_PLOAM_CFG);
	writel(readl(gp->mac + GPON_DGEM_OMCI_CTRL) | BIT(0), gp->mac + GPON_DGEM_OMCI_CTRL);
	/* Starttime check init (matches zteGponAsicStarttimeChkResultInit) */
	writel(readl(gp->mac + GPON_STARTTIME_CHK) | 0x10u, gp->mac + GPON_STARTTIME_CHK);
	/* Frame length / idle line init (matches zteGponAsicFrameLengthInit(16)) */
	writel(400, gp->mac + GPON_IDLE_RECOVER_LEN);
	writel(50, gp->mac + GPON_ADD_IDLE_LINE);
	spin_unlock_irqrestore(&gp->lock, flags);

	/* Give DGTC a few ms to achieve downstream Psync/SF lock, then auto-advance O1 -> O2 */
	msleep(10);
	spin_lock_irqsave(&gp->lock, flags);
	if ((readl(gp->mac + GPON_ALARM_STAT) & 0x30u) == 0)
		zx_gpon_set_state_locked(gp, 2);
	spin_unlock_irqrestore(&gp->lock, flags);

	platform_set_drvdata(pdev, gp);

	ret = devm_request_irq(dev, gp->irq, zx_gpon_irq, IRQF_SHARED,
			       "zx279128s-gpon", gp);
	if (ret)
		return dev_err_probe(dev, ret, "failed to request GPON IRQ %d\n", gp->irq);

	ret = sysfs_create_group(&dev->kobj, &zx_gpon_attr_group);
	if (ret)
		return ret;

	/* Register omci and pon0 netdevs and attach to zx279128s-eth TM DMA */
	gp->omci_dev = alloc_netdev(sizeof(struct zx_gpon_net_priv), "omci",
				    NET_NAME_PREDICTABLE, zx_omci_setup);
	if (gp->omci_dev) {
		struct zx_gpon_net_priv *np = netdev_priv(gp->omci_dev);

		np->gp = gp;
		SET_NETDEV_DEV(gp->omci_dev, dev);
		netif_carrier_off(gp->omci_dev);
		if (register_netdev(gp->omci_dev)) {
			free_netdev(gp->omci_dev);
			gp->omci_dev = NULL;
		}
	}

	gp->pon_dev = alloc_etherdev(sizeof(struct zx_gpon_net_priv));
	if (gp->pon_dev) {
		struct zx_gpon_net_priv *np = netdev_priv(gp->pon_dev);

		np->gp = gp;
		strscpy(gp->pon_dev->name, "pon0", IFNAMSIZ);
		gp->pon_dev->netdev_ops = &zx_pon_netdev_ops;
		gp->pon_dev->pcpu_stat_type = NETDEV_PCPU_STAT_DSTATS;
		eth_hw_addr_random(gp->pon_dev);
		SET_NETDEV_DEV(gp->pon_dev, dev);
		netif_carrier_off(gp->pon_dev);
		if (register_netdev(gp->pon_dev)) {
			free_netdev(gp->pon_dev);
			gp->pon_dev = NULL;
		} else {
			zx_pon_program_trap_dmac(gp->pon_dev->dev_addr);
		}
	}

	if (gp->omci_dev || gp->pon_dev) {
		void __iomem *npp = ioremap(0x921c0000, 0x1c000);
		void __iomem *pp = ioremap(0x92388000, 0x11000);
		struct zx_pon_ops pops = {
			.omci_dev = gp->omci_dev,
			.pon_dev  = gp->pon_dev,
			.rx_omci  = zx_gpon_rx_omci,
		};

		/*
		 * Enable NPP/PP GPON data path (matches tm.ko tm_pon_npp_sdet_initial,
		 * tm_pon_npp_uopc_initial, tm_pon_npp_spa_initial, tm_pon_pp_dpa_initial):
		 *   SDET 0x1c4000: max=0x3000, min=12 (allow 48-byte OMCI frames!)
		 *   SDET 0x1c4220: down_max=0x3000
		 *   SPA  0x1d4008 / 0x1d4048: word-2 bits 64..82 (OMCI/GPON)
		 *   UOPC 0x1d8000: bit3=en, bits[2:0]=4 (tcont_num=4)
		 *   PP   0x388344 / 0x388304: bit0=bp0 (PON)
		 *   DPA  0x398000 |= 0x1fc0, 0x398014 |= 1
		 */
		if (npp) {
			writel((0x3000u << 16) | 12u, npp + 0x4000);
			zx_gpon_rmw(npp + 0x4220, 0x3fffu << 16, 0x3000u << 16);
			writel(0xffffffffu, npp + 0x14008);
			writel(0xffffffffu, npp + 0x14048);
			zx_gpon_rmw(npp + 0x142a8, 0x03u, 0x00u);
			zx_gpon_rmw(npp + 0x18000, 0x0fu, 0x0cu);
			iounmap(npp);
		}
		if (pp) {
			writel(readl(pp + 0x344) | 0x01u, pp + 0x344);
			writel(readl(pp + 0x304) | 0x01u, pp + 0x304);
			writel(readl(pp + 0x10000) | 0x1fc0u, pp + 0x10000);
			writel(readl(pp + 0x10014) | 0x01u, pp + 0x10014);
			iounmap(pp);
		}

		if (zx_eth_register_pon(&pops))
			dev_warn(dev, "zx279128s-eth not ready; omci/pon0 DMA inactive\n");
	}

	dev_info(dev, "zx279128s-gpon probed (state=O1, laser_force_off=1, serdes_68=0x%08x, irq=%d)\n",
		 readl(gp->serdes + SERDES_STAT_68), gp->irq);
	return 0;
}

static void zx_gpon_remove(struct platform_device *pdev)
{
	struct zx_gpon *gp = platform_get_drvdata(pdev);
	unsigned long flags;

	spin_lock_irqsave(&gp->lock, flags);
	gp->irq_enabled = false;
	writel(0x1ffu, gp->mac + GPON_INT_MASK);
	zx_gpon_clear_alloc_ids_locked(gp);
	zx_gpon_set_tx_enable_locked(gp, false);
	zx_gpon_set_state_locked(gp, 1);
	spin_unlock_irqrestore(&gp->lock, flags);

	cancel_delayed_work_sync(&gp->link_work);

	zx_eth_unregister_pon();
	if (gp->pon_dev) {
		unregister_netdev(gp->pon_dev);
		free_netdev(gp->pon_dev);
	}
	if (gp->omci_dev) {
		unregister_netdev(gp->omci_dev);
		free_netdev(gp->omci_dev);
	}
	sysfs_remove_group(&pdev->dev.kobj, &zx_gpon_attr_group);
}

static const struct of_device_id zx_gpon_of_match[] = {
	{ .compatible = "zte,zx279128s-pon" },
	{ }
};
MODULE_DEVICE_TABLE(of, zx_gpon_of_match);

static struct platform_driver zx_gpon_driver = {
	.probe = zx_gpon_probe,
	.remove = zx_gpon_remove,
	.driver = {
		.name = "zx279128s-gpon",
		.of_match_table = zx_gpon_of_match,
	},
};
module_platform_driver(zx_gpon_driver);

MODULE_DESCRIPTION("ZTE/Sanechips ZX279128S GPON MAC + SERDES driver");
MODULE_LICENSE("GPL");
