include $(TOPDIR)/rules.mk
include $(INCLUDE_DIR)/kernel.mk

PKG_NAME:=ac86u-runner-nat
PKG_RELEASE:=3
PKG_LICENSE:=GPL-2.0

include $(INCLUDE_DIR)/package.mk

define KernelPackage/ac86u-runner-nat
  SUBMENU:=Network Support
  TITLE:=RT-AC86U hardware NAT offload (Runner)
  DEPENDS:=@TARGET_bcm4908 +kmod-nft-offload +ac86u-runner-nat-firmware
  FILES:=$(PKG_BUILD_DIR)/ac86u_runner_nat.ko
endef

define KernelPackage/ac86u-runner-nat/description
  Hardware IPv4 TCP/UDP flowtable offload for the ASUS RT-AC86U using the
  Broadcom Runner packet engine, Starfighter 2 CFP steering (port 5, 2 Gbit/s),
  and direct PCIe DHD offload for both BCM4366c0 Wi-Fi radios. Integrates with
  OpenWrt firewall4 / nftables hardware flow offloading (flow_offloading_hw).
endef

define Package/ac86u-runner-nat-firmware
  SECTION:=firmware
  CATEGORY:=Firmware
  TITLE:=ASUS RT-AC86U Runner microcode and start state
  DEPENDS:=@TARGET_bcm4908
endef

define Package/ac86u-runner-nat-firmware/description
  Broadcom Runner microcode blobs (fw_A..fw_D.bin) and initial SRAM state (state.bin)
  loaded by ac86u_runner_nat.ko from /lib/firmware/ac86u-runner/.
endef

# The files in firmware/ belong to ASUS and Broadcom. scripts/get-firmware.py puts them there during a build.
define Build/Compile
	+$(KERNEL_MAKE) M="$(PKG_BUILD_DIR)" modules
endef

define Package/ac86u-runner-nat-firmware/install
	$(INSTALL_DIR) $(1)/lib/firmware/ac86u-runner
	$(INSTALL_DATA) ./firmware/fw_A.bin $(1)/lib/firmware/ac86u-runner/fw_A.bin
	$(INSTALL_DATA) ./firmware/fw_B.bin $(1)/lib/firmware/ac86u-runner/fw_B.bin
	$(INSTALL_DATA) ./firmware/fw_C.bin $(1)/lib/firmware/ac86u-runner/fw_C.bin
	$(INSTALL_DATA) ./firmware/fw_D.bin $(1)/lib/firmware/ac86u-runner/fw_D.bin
	$(INSTALL_DATA) ./firmware/state.bin $(1)/lib/firmware/ac86u-runner/state.bin
endef

$(eval $(call KernelPackage,ac86u-runner-nat))
$(eval $(call BuildPackage,ac86u-runner-nat-firmware))
