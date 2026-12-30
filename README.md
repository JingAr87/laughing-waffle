# OpenWrt for ZTE/Sanechips ZX279128R/S (DIR-X1860Z, DIR-X3060Z & Shared F6600P Stack)

OpenWrt (`Linux 6.18.55`, `sanechips` target) board port, hardware offload engines (**PPE / IDM / Mini-WED**), LuCI hardware monitor, opt-in GPON MAC/I2C drivers, device trees, and `0x1E0` firmware container packer for the TM / Unifi Malaysia **D-Link DIR-X1860Z (HW V1.0, AX1800)** and **D-Link DIR-X3060Z (HW V1.0, AX3000)** — and the shared SoC driver/kernel base used by the **ZTE ZXHN F6600P (HW V9.1.41)** overlay in [`JingAr87/fantastic-goggles`](https://github.com/JingAr87/fantastic-goggles).

> **How the two repos fit together:** `laughing-waffle` holds the D-Link `DIR-X1860Z` / `DIR-X3060Z` board files **plus** the shared `ZX279128R/S` drivers, `mt76` Mini-WED patches, and LuCI `zxic_hw` UI. [`fantastic-goggles`](https://github.com/JingAr87/fantastic-goggles) layers the ZTE F6600P-only DTS, `0x168` packer, GPON userspace (`f6600p-bob`, `f6600p-omcid`), and hardware photos on top.

> **Status (`v2.7.3`):**
> - **ZTE ZXHN F6600P** (via [`fantastic-goggles`](https://github.com/JingAr87/fantastic-goggles)): **Live-verified on `v2.7.3`** (`1.7 Gbps` avg / `1.8 Gbps` peak Wi-Fi 6 `HE160` DL, `950–1000 Mbps` UL via Mini-WED, IPv6 HW offload, WireGuard, live `1000–1500 MHz` CPU OC, USB 3.0, config-preserving `sysupgrade`, and opt-in **GPON + VLAN + PPPoE HW PPE offload** at **`2.0 Gbps DL / 1.2 Gbps UL`** at `~0%` CPU with **ASIC DSCP → PON priority queue QoS**).
> - **D-Link DIR-X1860Z:** **Live-verified** on `v2.0.1` (Stock Web UI flash → Wi-Fi 6, Gigabit WAN/LAN, HW PPE/IDM offload at `480 Mbps` DL, factory MACs, LEDs/buttons, Stock Slot 0 rollback, and 1-click LuCI `sysupgrade`). *Releases `v2.2.0`–`v2.7.3` have not yet been re-tested on live DIR-X1860Z hardware.*
> - **D-Link DIR-X3060Z:** Images compiled and pre-flight verified (awaiting live hardware verification).

---

## Hardware Support Matrix

| Feature | D-Link DIR-X1860Z (HW V1.0) | D-Link DIR-X3060Z (HW V1.0) | ZTE ZXHN F6600P (HW V9.1.41, via [`fantastic-goggles`](https://github.com/JingAr87/fantastic-goggles)) |
|---|---|---|---|
| **SoC / RAM / Flash** | ZX279128R (2× Cortex-A9 @ 1 GHz, soft-float) / 256 MiB / 128 MiB SPI-NAND | Same | ZX279128S / 256 MiB / 128 MiB SPI-NAND (`FORESEE F35SQB001G`) |
| **Wi-Fi 6 Radio** | `MT7905DAN` + `MT7975DN` (AX1800, 2×2 HE40 + HE80) | `MT7916AN` + `MT7976DN/DM` (AX3000) | `MT7916AN` (AX3000, HE40 + HE160, dual-PCIe `hif2` Gen 2, experimental 6 GHz) |
| **Ethernet** | 1× GbE WAN + 3× GbE LAN (MDIO `0xa..0xd`, HW PPE) | Same | 4× GbE (`LAN1` = WAN, `LAN2..4` = LAN, MDIO `0xa..0xd`, HW PPE) |
| **GPON** | N/A | N/A | **Opt-in** (`enabled=0`, `tx_disable=1` by default) — native MAC/I2C/OMCI + HW VLAN/PPPoE PPE |
| **USB** | N/A | N/A | USB 2.0 + USB 3.0 (`dwc3-generic-plat`, `xhci-hcd`, `usb-net`) |
| **Bootloader** | U-Boot `CTCRV1.0.7` (`0x1E0` CRC32 container) | U-Boot `CTCRV1.0.0` (`0x1E0` CRC32 container) | `U-Boot V9.1.10P10N9` (Non-Secure, `0x168` CRC32 container) |
| **OpenWrt Flash Slot** | **Slot 1** (`0x00700000` + `0x03800000`, Stock Slot 0 preserved) | **Slot 0** (`0x00200000` + `0x00c00000`, Stock Slot 1 preserved) | **Slot 0** (`kernel1` @ `0x01a00000`, Stock Slot 1 preserved) |
| **Writable Overlay** | ~24.9 MiB JFFS2 (`rootfs_data`) | ~24.9 MiB JFFS2 (`rootfs_data`) | ~18.9 MiB JFFS2 (`rootfs_data`) |
| **LuCI `sysupgrade`** | Supported & verified (preserves settings) | Supported | Supported & verified (preserves settings, `v2.7.2`+) |
| **Thermal / Controls** | SoC (`temp@94100034`) + `hwmon` + LuCI `zxic_hw` | SoC + `hwmon` + LuCI `zxic_hw` | SoC + `hwmon` + LuCI `zxic_hw` (incl. CPU OC, 6 GHz & GPON/OMCI controls) |

---

## Flashing Guide (DIR-X1860Z)

> **Warning:** Flashing third-party firmware carries inherent risk. Make sure you verify your hardware version (`DIR-X1860Z` HW `V1.0`) and ideally back up your flash first. On the `DIR-X1860Z`, upgrading from Stock Slot 0 writes OpenWrt into **Slot 1** and leaves **U-Boot (`mtd0`)** and **Stock Slot 0** untouched.
>
> For **ZTE ZXHN F6600P** installation instructions, see [`JingAr87/fantastic-goggles`](https://github.com/JingAr87/fantastic-goggles#flashing-guide).

### 1. First-Time Install (from Stock Web UI)
1. Download `openwrt-sanechips-generic-dlink_dir-x1860z-squashfs-factory.bin` from [Releases](../../releases) and verify its SHA256 against `SHA256SUMS.txt`.
2. Log in to the stock router Web UI (`Management & Diagnosis → System Management → Software Upgrade`).
3. Upload `*-squashfs-factory.bin` and click **Upgrade**. Wait for the router to flash and reboot (~60–90 seconds; if it stalls on the first warm reboot after stock flash, power-cycle once).
4. Connect via Ethernet (`LAN1`–`LAN3`) or open Wi-Fi (`OpenWrt-ZXIC` / `OpenWrt-ZXIC-5G`, which come up ~60 s after boot via deferred radio bind) and open **`http://192.168.1.1/`** (`root`, no password initially).
5. **Immediately** set a root password (**System → Administration**) and WPA2/WPA3 Wi-Fi passwords (**Network → Wireless**).

### 2. Future OpenWrt Upgrades (1-Click LuCI `sysupgrade`)
1. Download `openwrt-sanechips-generic-dlink_dir-x1860z-squashfs-sysupgrade.bin`.
2. In LuCI, go to **System → Backup / Flash Firmware → Flash new firmware image**.
3. Upload `*-squashfs-sysupgrade.bin`, keep **Keep settings and retain the current configuration** checked, and click **Continue**.

### 3. Rolling Back to Stock Firmware (Slot 0)
Because Stock firmware remains intact in Slot 0 (`kernel0` + `rootfs0`), you can switch back at any time over SSH without reflashing:
```sh
x3060z-fwslot status         # Inspect both slots
mtd erase others && reboot   # Restore factory Slot 0 selector and boot Stock
```

---

## Key Features & Technical Notes (`v1.0` → `v2.7.3`)

- **Mini-WED Zero-skb DL & UL Wi-Fi Offload (`v2.0.1`–`v2.4`):**
  - Builds on the **`v2.0.1` IDM/NPP + PPE** fastpath (`zx279128s-idm.c`, `0x921c8000`, `GIC_SPI 38`, `480 Mbps` DL on `DIR-X1860Z` `MT7905DAN` HE80) with stock TM RED shared-buffer init (`0` drops), pre-`napi_build_skb` HW-decrypted 802.3 UL intercept (`007-mt76-zxic-mini-wed-ul.patch`), raw page recycling directly back to `mt76`'s `page_pool`, and optional L2 Wi-Fi ↔ LAN UL Mini-WED (`idm_l2_ul_enable`).
  - Dual-PCIe `hif2` with `MPS=256B` / `MRRS=4096B` and post-FW PCIe Gen 2 upgrade.
  - Verified live on F6600P (open & WPA3-SAE): **`919–942 Mbps`** 1-port DL, **`1.12–1.15 Gbps`** 2-port DL (~51% CPU), **`748–757 Mbps`** UL (`931 Mbps` peak, ~52% idle), **`664 Mbps`** HE80 UL, `0` drops / `0` leaks across 5.2M+ packets.
- **IPv6 Hardware Offload & WireGuard (`v2.5.0`):** Full IPv6 PPE + Mini-WED offload alongside WireGuard + ARM scalar crypto.
- **Live Zero-Drift CPU Overclocking:** Mutable `pll_a9` clock ops (`clk-zx279128s.c`, `500–1550 MHz` in 25 MHz steps via `lsp_500m` bypass) + `/sys/kernel/zx_cpu_mhz`, paired with `CONFIG_ARM_GT_INITIAL_PRESCALER_VAL=40` (`0%` timer drift; `1000–1500 MHz` presets + optional 15 s delayed boot apply in LuCI).
- **LuCI ZXIC Hardware Monitor (`Status → ZXIC Hardware`):** Live SoC & Wi-Fi temperatures + history chart, CPU load & IRQ distribution, IDM/PPE/Mini-WED offload counters, CPU OC controls, dual-slot firmware switcher, **experimental 5 GHz ↔ 6 GHz Wi-Fi 6E band switcher** (`MT7916AN` + `MT7976DN` only; UCI-managed 2.4G/5G/6G LEDs), and F6600P-only GPON/OMCI controls (hidden automatically on D-Link targets).
- **Opt-In Native GPON, Bidirectional PPPoE PPE Offload & Hardware QoS (`v2.6.0`–`v2.7.3`):**
  - Strictly opt-in (`gpon.global.enabled=0`, `tx_disable=1` by default; modules not autoloaded; zero overhead on D-Link targets).
  - Native `zx279128s-gpon` MAC, `i2c-zx279127` I2C, and TM DMA Ring 0 PON TX (`v2.6.0`).
  - Bidirectional `pon0` PPE offload for plain IPoE, 802.1Q VLAN, PPPoE, and **VLAN + PPPoE** (`v2.7.0`–`v2.7.2`, IPv4 NAT + IPv6 routing): **`2.0 Gbps` DL / `1.2 Gbps` UL** over 2× LAN at `0.01` CPU load (~0% CPU), and **`1.7–1.8 Gbps` DL** over Wi-Fi 6 `HE160` (99.7% Mini-WED zero-skb hit rate).
  - Configurable OMCI identity & mode in `zxic_hw` (`v2.7.1`: `sfu` `ME 11` / `hgu` `ME 329 VEIP`, `ME 256` HW version, `ME 257` Equipment ID, `ME 7` SW Image versions, optional `OMCI_REBOOT`).
  - **ASIC DSCP → PON Priority Queue QoS (`v2.7.3`):** CLA Table 9 (`ZX_CLA_DSCP_QID=9`) + `ZX_CLA_W2_QID_DSCP_EN` maps upstream GPON IPv4/IPv6 DSCP into 8 Strict-Priority queues on `T-CONT 1` (`q0` CS1 → `q1` CS0 → `q6` EF → `q7` CS6/CS7), verified at **`892 Mbps` (`EF`) vs `78 Mbps` (`CS0`)** (~11:1 hardware preemption at ~0% CPU).
- **Deferred Wi-Fi Startup (~60 s):** `mt7915e` is bound outside early boot (`S95`) so SSH/LuCI always come up first. On `MT7905DAN`, `e2631-wifi-on` automatically runs a one-shot L0 full recovery (`sys_recovery=7`) to wake WFDMA0 RX on both bands, and `11-mt76-caldata` patches EEPROM byte `0x190` (`0xd2 → 0x92`) + 5 GHz MAC from `/tagparam/paramtag` on the fly.
- **Ethernet Stability & 100 Mbps WAN Silicon Fix (`v1.1.1`):** Restores stock `SMCT` buffer watermarks (`ZX279128R`: `11/220/200`; `ZX279128S`: `11/11/128`), `UOPC` MAC empty-resume enable (`0x1d8000` bit 3), `NPP`/`TM` init registers, and per-port MAC reset + `SOPC` mode switch on link-up (gated to `zte,zx279128r` where needed), plus a 1-second DMA stall recovery watchdog (`zx_eth_reset_work`).
- **On-Die SoC Thermal Sensor (`v1.1`):** `port/files/drivers/thermal/zx279128s_thermal.c` drives `temp@94100034`, exposing live SoC temperature at `/sys/class/thermal/thermal_zone0/temp` alongside `mt7915_phy0`/`phy1` in `/sys/class/hwmon/`.
- **U-Boot `do_mcupg` Early-Boot DMA Fix & ZTE `earlycon`:** `901-arm-compressed-zx279128s-quiesce-eth.patch` (plus `.reserve` backup in `zx279128s.c`) quiesces switch/MAC/DMA/BMU/PP before `zImage` decompresses; `900-amba-pl011-zte-earlycon.patch` enables live `[ 0.000000]` UART logs.

---

## Repository Structure
- [`docs/ROADMAP.md`](docs/ROADMAP.md) — Milestone tracker and release status.
- [`docs/FUTURE_IDM_OPTIMIZATIONS.md`](docs/FUTURE_IDM_OPTIMIZATIONS.md) — Notes & ideas for further IDM / Mini-WED tuning.
- [`docs/PROJECT_FINDINGS_X1860Z.md`](docs/PROJECT_FINDINGS_X1860Z.md) — D-Link `DIR-X1860Z` hardware architecture, live OpenWrt bring-up, MT7905DAN fixes, and LED/GPIO mapping.
- [`docs/PROJECT_FINDINGS.md`](docs/PROJECT_FINDINGS.md) — D-Link `DIR-X3060Z` hardware architecture, SPI-NAND partition table, and bootloader analysis.
- [`docs/NEW_BOARD_CHECKLIST.md`](docs/NEW_BOARD_CHECKLIST.md) — Reusable feasibility & porting checklist for other `ZX279128S`/`ZX279128R` boards.
- [`port/`](port/) — OpenWrt target overlay and build tooling:
  - [`port/dts/`](port/dts/) — OpenWrt Device Trees for `DIR-X1860Z` and `DIR-X3060Z`.
  - [`port/files/`](port/files/) — SoC Ethernet/PPE/IDM/GPON/I2C/thermal/clock drivers (`zx279128s-*`, `i2c-zx279127`, `clk-zx279128s`).
  - [`port/patches-6.18/`](port/patches-6.18/) — Kernel patches (`earlycon`, `do_mcupg` quiesce, etc.).
  - [`port/patches-mt76/`](port/patches-mt76/) — `mt76` Mini-WED DL/UL fastpath hooks (`004`–`007`).
  - [`port/pack_x3060z.py`](port/pack_x3060z.py) — Standalone `0x1E0` firmware header packer & verifier (`480/480` byte-exact self-test across all 4 slots).
  - [`port/modules.mk`](port/modules.mk) — Kernel module definitions (incl. opt-in GPON & I2C kmods).
  - [`port/base-files/`](port/base-files/) — Calibration loader (`11-mt76-caldata`), deferred Wi-Fi binder (`e2631-wifi-on`), factory MAC loader (`02_network`), LED triggers (`01_leds`), LuCI `zxic_hw` monitor (`rpcd` + view), native `sysupgrade` (`lib/upgrade/platform.sh`), and slot switcher (`x3060z-fwslot`).
  - [`port/BUILD_GUIDE.md`](port/BUILD_GUIDE.md) — Linux/WSL2 build, UART TFTP RAM-boot, and flashing guide.

---

## Credits & Acknowledgments
This port builds on the work of the OpenWrt and Sanechips community:
- **Navid Ghahremani** & the **`sanechips` target (`pr-zte-zxhn-h3600`, mirrored at `Zlion-Y/openwrt-sanechips-mirror`)** — Linux 6.18 `ZX279128S` SoC bring-up (`zx279128s-eth`, `pcie-zx279128s`, `zx-qspi`, `L2C-310` IO-read lock, and JFFS2 program-once support).
- **`zte-e2631-openwrt`** — 256 MiB / 128 MiB `ZX279128S` router conventions and deferred `mt7915e` Wi-Fi bring-up scripts.
- **Stefan Dösinger** — `zx29` PL011 UART support in `amba-pl011`.
- **OpenWrt & MediaTek `mt76` contributors** — OpenWrt build system, LuCI, and `mt7915e` Wi-Fi 6 driver.

## License
Licensed under **GPL-2.0-only** — see [`LICENSE`](LICENSE) for details. Device Tree files are dual-licensed `GPL-2.0-only OR BSD-2-Clause`.
