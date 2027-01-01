# Review Notes — `g1612c-backports` Branch

Prepared without a local OpenWrt build environment for review, build-testing, and hardware verification before merging into `main`.

## Commits Included (Groups A + B)

### Group A — Bug & Reliability Fixes (`zx279128s-eth`)
1. **`zx279128s-main`: trap unknown unicast on IDM ports 6/7 (`0x388340`)**
   - `0xff5fffff` → `0xffffffff` (backported from G1612-C ZWRT patch `925`).
   - Closes BMU pool 0 leak caused by unclassified unknown-unicast frames flooding on `bp=6/7` into undrained TM egress queues `336..399`.
2. **`zx279128s-ppe`: fix `zx_ppe_mangle_eth()` mask + clear PM `SUB`/`VLAN` on stop**
   - Byte-wise `(d[i] & m[i]) | (s[i] & ~m[i])` with `ETH_ALEN * 2` bounds (ZWRT `921`).
   - Clears `ZX_PM_SUB` and `ZX_PM_VLAN` for `1..ZX_PPE_FLOWS-1` in `zx_ppe_stop()` (adapted from ZWRT `926` to this branch's flow-indexed allocation).
3. **`zx279128s-eth`: RX resync leak fix, RX release retry/chunking, stock TM quotas**
   - Adapted to this branch's 2D `[ZX_RX_BANKS][ZX_RX_QUEUES]` arrays (ZWRT `926`).
   - Consumes invalid RX slots even before `rx_synced[bank][q]` is set.
   - Tracks `rx_rel_pend[ZX_RX_BANKS][ZX_RX_QUEUES][2]`, chunks releases to `<= 1023`, retries failed credits, resets pending counts in `zx_hw_reset()`.
   - Applies stock `tm_128s.ko` segmented egress queue quotas on queues `16..399` (`64/2047`, `64/3072`, `64/1023`).
4. **`zx279128s-eth`: BMU free retry ring + `pool1` jumbo buffer return**
   - Caps BMU free FIFO wait to `100 us` and defers overflow into a 512-slot `bmu_free_retry[]` ring drained from `zx_bmu_free_val()` and `zx_mib_work()` (ZWRT `924` + `926`).
   - Returns `pool1` jumbo descriptors (`((u8 *)desc)[9] & 1`) to `pool1` (`bp | BIT(15)`).
   - Exposes `bmu_free_b` (`BMU_BASE + 0x80`), `bmu_free_def`, and `rx_pool1` in debugfs `dma_state`.
   - Resets `bmu_free_rh`/`rt`/`rc` in `zx_hw_reset()`.
   - *Note:* Intentionally skipped ZWRT `924`'s `omci_rx_cb` RCU hunk because this branch handles OMCI inline without that callback.

### Group B — `mt76`, SPI-NAND & Hardening
5. **`port/patches-mt76/008-mt7915-rate-limit-sta-poll.patch`**
   - Rate-limits `mt7915_mac_sta_poll()` to `sta_poll_ms=20` (ZWRT `205` + `207`).
   - Existing `003-mt76-irq-writel-relaxed.patch` already covers IRQ mask/ack writes.
6. **`port/patches-mt76/009-mt7915-batch-tx-free-token-release.patch`**
   - Opt-in (`tx_free_batch=0` default) batching of up to 16 non-WED TX-free tokens under one `token_lock` (from `hehedalala/zte-g1612-openwrt` `v1.9.4-backports/005`).
7. **`port/patches-6.18/906-mtd-spinand-skyhigh-update-cache-reset.patch`**
   - Switches SkyHigh `update_cache_variants` from `reset=false` to `reset=true` (ZWRT `907` / `zte-e2631-openwrt` PR #16).
8. **`port/patches-6.18/907-spi-zx-pio-fifo-bounds.patch`**
   - Keeps `zx_qspi` PIO FIFO reads/writes within unaligned/tail buffers (`hehedalala` `spi-zx-pio-fifo-bounds.patch`, path normalized to `drivers/spi/spi-zx.c`).
9. **`zx279128s-idm`: module param permissions `0644` → `0600`**
   - Tightened `idm_wed_enable` and `idm_l2_ul_enable` (`zx279128s-gpon.c` has no `module_param`/`miscdev`/`ioctl`/`%px` leaks).

---

## Build-Box Verification Checklist (Main Dev Agent)

- [ ] **Compile check `zx279128s-main.c`, `zx279128s-ppe.c`, `zx279128s-idm.c`:**
  - Verify `zx_bmu_free_bp_pool()` / `zx_bmu_free_val()` / `zx_bmu_free_drain()` compile cleanly with zero warnings (note `writel_relaxed` was kept to match existing `zx_bmu_free_bp()` style—verify whether `writel` is preferred).
  - Verify `rx_rel_pend[ZX_RX_BANKS][ZX_RX_QUEUES][2]` and `bmu_free_retry[512]` fit cleanly in `struct zx_eth_adapter`.
- [ ] **Patch context check (not dry-run tested locally):**
  - `port/patches-mt76/008-mt7915-rate-limit-sta-poll.patch` — refresh offsets against pinned `mt76` (especially after `004`–`007`).
  - `port/patches-mt76/009-mt7915-batch-tx-free-token-release.patch` — verify `mt76_token_release_bulk()` applies cleanly on top of `008` and your `mt76` version (`004`–`007`).
  - `port/patches-6.18/906-mtd-spinand-skyhigh-update-cache-reset.patch` — verify against `drivers/mtd/nand/spi/skyhigh.c` in Linux 6.18.55.
  - `port/patches-6.18/907-spi-zx-pio-fifo-bounds.patch` — verify against your `sanechips` target's `spi-zx.c` (and check whether to also add `hehedalala`'s `local_irq_save()` + `TX_UNDERRUN/RX_OVERRUN/WDOG_OVERRUN` checks during PIO FIFO transfers).
  - Wire new patches into `port/apply_x3060z.sh` (or your build script) alongside `004`–`007` and `903`–`905`.
- [ ] **Live hardware verification:**
  - Check `dma_state` (`bmu_free_b`, `bmu_free_def`, `rx_pool1`, `rx_rel_fail`) under sustained IPv6 + IPv4 PPPoE + Wi-Fi HE160 load.
  - Confirm `0x388340 = 0xffffffff` causes no regressions on Mini-WED DL/UL, L2 `sbrg`, or GPON/VLAN/PPPoE PPE offload.
  - Confirm `zx_ppe_stop()` teardown (`SUB`/`VLAN` clear) cleanly handles flowtable restart/reload.
  - A/B test `tx_free_batch=1` vs `0` if evaluating non-WED / 802.11s mesh performance.

---

## Intentionally Excluded Items

- **Cortex-A9 ACP (`0x00a20000`, `dma-coherent`) + `mt76` coherent MMIO/kick (`0182`, `206`, `207`):** Deferred until live benchmarking on the dev box, as marking PCIe/IDM `dma-coherent` interacts directly with Mini-WED + `page_pool` DMA sync assumptions.
- **`244-pci-gate-link-retrain-speed-lift.patch`:** Hard skipped (conflicts with intentional post-FW PCIe Gen 2 lift).
- **`G1612-C` (`vid=36`) board DTS:** Reserved for a dedicated repository.
