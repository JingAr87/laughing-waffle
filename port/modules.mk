# SPDX-License-Identifier: GPL-2.0-only

define KernelPackage/i2c-zx279127
  SUBMENU:=$(I2C_MENU)
  TITLE:=ZTE/Sanechips ZX279127/ZX279128S I2C master & chardev (opt-in)
  DEPENDS:=@TARGET_sanechips +kmod-i2c-core
  KCONFIG:= \
	CONFIG_I2C_ZX279127 \
	CONFIG_I2C_CHARDEV
  FILES:= \
	$(LINUX_DIR)/drivers/i2c/busses/i2c-zx279127.ko \
	$(LINUX_DIR)/drivers/i2c/i2c-dev.ko
endef

define KernelPackage/i2c-zx279127/description
  Modular I2C master driver for the ZTE/Sanechips ZX279127/ZX279128S
  controller (used by the F6600P Semtech GN25L95 BOSA-on-Board transceiver)
  together with i2c-dev. Intentionally not autoloaded at boot; loaded on
  demand when GPON optics support is enabled.
endef

$(eval $(call KernelPackage,i2c-zx279127))

define KernelPackage/zx279128s-gpon
  SUBMENU:=$(NETWORK_DEVICES_MENU)
  TITLE:=ZTE/Sanechips ZX279128S GPON MAC & SERDES driver (opt-in)
  DEPENDS:=@TARGET_sanechips
  KCONFIG:=CONFIG_ZX279128S_GPON
  FILES:=$(LINUX_DIR)/drivers/net/ethernet/zte/zx279128s-gpon.ko
endef

define KernelPackage/zx279128s-gpon/description
  Modular GPON MAC and SERDES driver for ZTE ZX279128S ONTs (F6600P).
  Intentionally not autoloaded at boot; loaded on demand when GPON is enabled.
endef

$(eval $(call KernelPackage,zx279128s-gpon))
