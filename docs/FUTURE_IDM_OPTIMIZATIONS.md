# Future IDM / PPE Performance Roadmap (`v2.1+` — `ZX279128S` / `ZX279128R`)

> Saved on 2026-11-26 after shipping `v2.0.1` across **D-Link DIR-X1860Z**, **D-Link DIR-X3060Z**, and **ZTE ZXHN F6600P**.

## Baseline Measurements (F6600P `ZX279128S` + `MT7916AN` AX3000, `iperf3 -P 4`)

| Build / Mode | 5 GHz Download (`-R`) | 5 GHz Upload | Notes |
| :--- | :---: | :---: | :--- |
| **OpenWrt `v1.0` (Pre-IDM)** | `153 Mbps` avg / `227 Mbps` peak | `~500 Mbps` | CPU GMAC + `memcpy` + Linux bridge/NAT |
| **OpenWrt `v2.0.1` (`HE80`)** | `476 Mbps` avg / `589 Mbps` peak | `440 Mbps` | Full WAN ↔ Wi-Fi HW PPE + IDM (`0` drops, `0` resets) |
| **OpenWrt `v2.0.1` (`HE160`, AX210)** | `579 Mbps` avg / `700 Mbps` peak | `414 Mbps` | `600–700 Mbps` DL on 160 MHz phone |
| **OpenWrt `v2.1` (`HE160`, AX210)** | **`780–888 Mbps`** (`+200–309 Mbps`!) | `370 Mbps` (`0` GMAC load) | `005` 128 B DL + exact-len RX PL310 sync, 128 B UL sync, CPU 1 TX reclaim, `pack_f6600p.py -m none` |
| **OpenWrt `v2.2` (`HE160`, AX210)** | **`760–888 Mbps`** | **`708 Mbps`** (`+338 Mbps`!) | Pre-`mac80211`/`rx_lock` 802.3 batched UL (`zx_idm_wifi_rx_8023`), 256 B lazy-tail UL RX sync, stock `tm_pon_tm_red_initial()` (`0x344004 |= 0x1e`, `0x344040=0x3ff`, `0x344074=0x3fff`, Table 2 `0x00400020`) → `0` RED drops |
| **OpenWrt `v2.3` Bidirectional Mini-WED (`HE160`, AX210)** | **`919–942 Mbps`** (1-port, **55% CPU**) / **`1.12–1.15 Gbps`** (2-port `WAN+LAN1`, **51–58% CPU**, open & WPA3-SAE) | **`748–757 Mbps`** avg / **`931 Mbps`** peak (**48% CPU — 52% idle!**) / **`664 Mbps`** on `HE80` | Direct zero-`sk_buff` DL (`zx_idm_poll` → `mt7915_zxic_tx_8023` → WFDMA TX) + UL (`mt76_dma_rx_process` → `mt7915_zxic_rx_page` → IDM TX) ring-to-ring bridge, 128 B DL & 256 B UL `page_pool` PL310 sync cuts (`pool_size=1536`), zero-clean UL DMA reuse, WPA3-SAE (H2E/CCMP) verified → `0` drops, `0` WA errors, `0` page leaks across 5.2M+ pkts |
| **OpenWrt `v2.4` Dual-PCIe Gen 2 + L2 UL + Zero-Drift OC (`6 GHz HE160`, WPA3-SAE)** | **`1.59 Gbps`** @ 1000 MHz / **`1.61 Gbps`** @ 1500 MHz (2-port `WAN+LAN1`, **53% CPU**, `57 °C`) | **`782 Mbps`** (30s L2 UL soak) / **`1.06 Gbps`** @ 1000 MHz / **`1.24 Gbps`** @ 1500 MHz (2-port `WAN+LAN1`, **beats stock!**) / **`1.29 Gbps`** bidir (`938` DL + `349` UL) | Bound `mt7915e_hif` (`hif2` PCIe1) before `mt7915e`, raised PCIe `MPS=256 B`/`MRRS=4096 B` + post-FW PCIe Gen 2 (`5.0 GT/s`, `DevSta=0000`, `0` AER errors), enabled L2 Wi-Fi → LAN UL Mini-WED (`idm_l2_ul_enable`), live zero-drift `TOP_PLL_A9` CPU OC (`500–1550 MHz`, `CONFIG_ARM_GT_INITIAL_PRESCALER_VAL=40`) + LuCI `zxic_hw` OC UI |
| **Stock `V9.1.10P2N7` (`HE160`, AX210)** | `940 Mbps` (1-port) / `1.76 Gbps` (2-port) | `902 Mbps` (1-port) / `1.08 Gbps` (2-port) | Proprietary `mt_wifi` + `wfwd.ko` (`sk_buff` + dual-core pipeline + batched TX) |

## Stock `wfwd.ko` / `plat-zxic_128s.ko` / `mt7916_ap.ko` Architecture Findings (`2026-12-02` RE)

Read-only disassembly of the stock `ZX279128S` + `MT7916AN` modules confirmed that **stock does NOT use a zero-`sk_buff` hardware ring bridge** (`wfwd.ko` has zero WFDMA/DMA register access). Instead, stock hits `1.76 Gbps` DL / `1.08 Gbps` UL while still passing `struct sk_buff *` via four techniques:

1. **Dual-Core Pipelining (`Core 0 ↔ Core 1`):**
   - **DL:** Core 0 runs `idm_net_poll` (`plat-zxic_128s.ko`) → `wfwd_pipe_xmit_hook_div` → `wfwd_mtk7916_xmit` (flat STA MAC lookup `wfwd_macentry_find` → stamps `wcid`/`wdev_idx`/`band_idx` into `skb->cb` → enqueues via `wifi_fwd_Tx`). At the end of the poll burst, `idm_wfwd_skb_recv_flush()` (`wifi_fwd_Tx_TRG`) fires `timer0` IRQ pinned to **Core 1**, which drains the burst in `wfwd_tx_pkt_deq_tasklet`.
   - **UL:** Core 1 runs `pci_rx_dma_done_handle` (`mt7916_ap.ko`) → pops RX `sk_buff`s from WFDMA → enqueues via `wifi_fwd_Rx` + `wifi_fwd_Rx_TRG` (`timer2` IRQ pinned to **Core 0**) → Core 0 runs `wfwd_rx_pkt_deq_tasklet` → `asic_rx_pkt_process` → `RtmpOsPktRcvHandle` intercepts before `napi_gro_receive`/`netif_rx` and calls `idm_net_tx`.
2. **Bypassing `qdisc` / Upper Wi-Fi Stack + Batched WFDMA TX Doorbells:**
   - `wfwd_tx_pkt_deq_tasklet` checks free WFDMA TX slots (`fp_check_hw_resource_byband`), feeds each `skb` directly into `mt7916_ap.ko`'s `fp_tx_pkt_deq_hook` → `arch_ops->hw_tx`, and calls `fp_pci_kickout_data_tx()` **once per burst** instead of per packet.
3. **Zero PL310 Cache Sync in IDM + Fast `skb_recycle()` Stack:**
   - `plat-zxic_128s.ko` never calls `dma_cache_maint` or `outer_cache` in `idm_net_poll` / `idm_net_tx` (uses `skb->data + 0x81000000` with a 4096-entry pre-filled ring and `idm_skb_stack_pop`/`push`).
4. **L2 `sbrg` / `SADM` Note:**
   - `sbrg` (`pp_base + 0x8000`, `0x388000`) has no storm-control/rate-limit registers; token-bucket rate limiting (`sadm_port_limit`) lives in **SADM (`pp_base + 0x4000`)**. `pon_pp_brg_init` also initializes `sbrg` registers `+0x1c0/1c4/2c0/300/304/340/344/380`, `+0x3d8/3dc |= 0xdf`, `+0x63c = 0xaaaaaaaa`.

## Where the Remaining Gap Lives

In `v2.0.1`, GMAC, BMU, `memcpy`, Linux bridge, and Linux NAT are already bypassed for WAN ↔ Wi-Fi flows. Virtually 100% of the remaining CPU bottleneck on the dual-core 1 GHz Cortex-A9 (with non-coherent PL310 L2 cache) is spent inside a **single CPU core** doing:
- **DL (`zx_idm_poll` → `mt7915e`):** `napi_build_skb()` → `dev_queue_xmit()` → `qdisc` → `mac80211` (`ieee80211_subif_start_xmit_8023`) → `mt76_dma_tx_queue_skb()` → full 1514 B `dma_map_single(DMA_TO_DEVICE)` PL310 clean + per-packet WFDMA TX doorbell.
- **UL (`mt7915e` → `zx_idm_wifi_rx`):** `mt7915` WFDMA RX → `mac80211` RX (`ieee80211_rx_list`) → `mt76_rx_complete()` → `zx_idm_wifi_rx()` → full 1514 B `dma_map_single(DMA_TO_DEVICE)` PL310 clean.

---

## Tier 1 — Incremental `sk_buff` / `mac80211` / `mt76` Optimizations (Order: `1A → 1B → 1C`)

Stays within Linux `sk_buff` + `mac80211` and directly applies the `wfwd.ko` findings step by step:

### Tier 1A — DL Cache-Sync & Doorbell Cleanup (Target: ~700–800 Mbps DL)
1. **Eliminate Redundant 1500 B PL310 L2 Cache Clean on DL:**
   - `zx_idm_poll()` only syncs the first 128 B for CPU (`DMA_FROM_DEVICE`), so bytes `128..1514` are already clean in DRAM.
   - Currently `mt76_dma_tx_queue_skb()` calls `dma_map_single(..., len, DMA_TO_DEVICE)`, walking ~48 PL310 cache lines unnecessarily on every packet.
   - Flagging `page_pool`-recycled IDM SKBs so `mt76` reuses the `page_pool` DMA address and only cleans the first 128 B removes a major per-packet PL310 stall.
2. **Bypass `qdisc` & Batch WFDMA TX Doorbells on DL:**
   - Replace `dev_queue_xmit()` in `zx_idm_poll()` with direct `ndo_start_xmit()` (or `noqueue`) and issue a single `mt7915` WFDMA TX doorbell kick per NAPI poll burst (mirroring `wfwd_kickout_tx()` on DL and `zx_idm_wifi_rx_flush()` on UL).

### Tier 1B — Dual-Core Pipelining (`Core 0 ↔ Core 1`, Target: ~850–940+ Mbps DL)
- Mirror `wfwd.ko`'s cross-CPU pipeline using native Linux 6.18 primitives (`smp_call_function_single_async` / per-CPU `napi_schedule` + lockless/spinlock SKB burst queue):
  - **Core 0** runs `zx_idm_poll()` (IDM RX + `page_pool` replenish + burst enqueue) and triggers **Core 1** once per burst.
  - **Core 1** drains the burst through `mac80211` / `mt7915` TX with a single batched WFDMA doorbell kick.
- Effectively doubles available Cortex-A9 CPU headroom while keeping 100% standard `mac80211`.

### Tier 1C — Early UL Hook Before `mac80211` RX (Target: ~650–800+ Mbps UL)
- `MT7916AN` / `MT7905DAN` already perform hardware decryption and 802.3 header decap in silicon.
- Intercepting established PPE 5-tuple frames in `mt7915_queue_rx_skb()` (after HW decap, before `ieee80211_rx_list()`, mirroring stock's pre-`netif_rx` handoff) and passing the untouched RX DMA address directly to IDM TX avoids both `mac80211` RX overhead and the 1500 B PL310 clean (and can optionally pipeline onto Core 0 via 1B).

### Optional — Root-Cause L2 `sbrg` / `SADM` 8.4 s Cutoff
- Compare `pon_pp_brg_init` (`sbrg` `+0x1c0/1c4/2c0/300/304/340/344/380`, `+0x3d8/3dc`, `+0x63c`) and `SADM` (`+0x4000`) against `zx279128s-main.c` so L2 LAN ↔ Wi-Fi `is_l2` IDM TX can be re-enabled without stalling after ~8.4 s.

---

## Tier 2 — Direct Ring-to-Ring Bridge / "Mini-WED" (Target: ~940 Mbps 1-port / 1.5+ Gbps 2-port)

Stock-equivalent data plane (analogous to MediaTek WED on Filogic and ZTE's `wfwd.ko` + `mt_wifi`):
- Keep `mac80211`/`mt76` untouched for the **control plane** (auth, assoc, beacons, WPA3, DFS, rate control).
- For established PPE flows, add a ~500-line direct ring-to-ring bridge between `zx279128s-idm.c` and `mt7915e`:
  - **DL:** `zx_idm_poll()` writes a 32 B `MT7916` `TXWI` header + the IDM RX page DMA address straight into `mt7915`'s WFDMA TX ring, recycling the page directly back to IDM RX on TX-free (zero `sk_buff`, zero `mac80211`, zero payload cache sync).
  - **UL:** `mt7915` WFDMA RX hands the raw page DMA address straight into IDM TX, recycling it back to `mt7915` RX on `IDM_TX_DONE`.
- Specific to `mt7915e`/`mt76`, whereas `v2.0.1` + Tier 1 are broadly reusable across any Wi-Fi driver (`mt76`, `ath10k`/`ath11k`, `rtw89`, etc.) on any `ZX279128S`/`R` board.

---

## Experimental Note: 6 GHz (Wi-Fi 6E) on ZTE ZXHN F6600P (`MT7916AN` + `MT7976DN`)

Verified live on `2026-12-02`:
- Patching `mt7916_eeprom.bin` byte `0x191` from `0x5b` (`MT_EE_V2_BAND_SEL_5GHZ`) to `0xdb` (`MT_EE_V2_BAND_SEL_5GHZ_6GHZ`) and loading `mt7915e` with `enable_6ghz=1` unlocks **Band 4 (6 GHz)** on `phy1` (`5955..6425 MHz` under `MY` regdomain).
- Tested live on **Channel 37 (`6.135 GHz`, PSC, `HE160`, `SAE`)**: Intel AX211 and iPad mini connected cleanly at **`2401.9 MBit/s` (`HE-MCS 11 NSS 2`, `-35 dBm` RSSI at `10 dBm` TX power)** with `IDM` bound (`bp=7`).
- Future idea: LuCI app/control panel for toggling `5 GHz ↔ 6 GHz` (`enable_6ghz` + `band` + `wireless` reload) and viewing hardware stats (`dma_state`, `thermal_zone0`, `x3060z-fwslot`).
