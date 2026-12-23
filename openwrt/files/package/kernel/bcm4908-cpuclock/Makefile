include $(TOPDIR)/rules.mk
include $(INCLUDE_DIR)/kernel.mk

PKG_NAME:=bcm4908-cpuclock
PKG_RELEASE:=1
PKG_LICENSE:=GPL-2.0

include $(INCLUDE_DIR)/package.mk

define KernelPackage/bcm4908-cpuclock
  SUBMENU:=Other modules
  TITLE:=CPU clock of the BCM4906/BCM4908
  DEPENDS:=@TARGET_bcm4908
  FILES:=$(PKG_BUILD_DIR)/bcm4908_cpuclock.ko
endef

define KernelPackage/bcm4908-cpuclock/description
  Shows and changes the clock of the CPU. Does nothing by itself: it is not loaded at start-up.
endef

define Build/Compile
	+$(KERNEL_MAKE) M="$(PKG_BUILD_DIR)" modules
endef

$(eval $(call KernelPackage,bcm4908-cpuclock))
