include $(TOPDIR)/rules.mk
include $(INCLUDE_DIR)/kernel.mk

PKG_NAME:=ac86u-dualboot
PKG_RELEASE:=3
PKG_LICENSE:=GPL-2.0

include $(INCLUDE_DIR)/package.mk

define KernelPackage/ac86u-selector
  SUBMENU:=Other modules
  TITLE:=RT-AC86U temporary boot selector view
  DEPENDS:=@TARGET_bcm4908
  FILES:=$(PKG_BUILD_DIR)/ac86u_sel.ko
endef

define Package/ac86u-dualboot
  SECTION:=utils
  CATEGORY:=Utilities
  TITLE:=RT-AC86U dualboot CLI and LuCI menu
  DEPENDS:=@TARGET_bcm4908 +kmod-ac86u-selector +rpcd +luci-base
endef

# Do not auto-load the module. The worker loads it for a single transaction.
define Build/Compile
	+$(KERNEL_MAKE) M="$(PKG_BUILD_DIR)" modules
	$(TARGET_CC) $(TARGET_CPPFLAGS) $(TARGET_CFLAGS) -std=c99 \
		-o $(PKG_BUILD_DIR)/state $(PKG_BUILD_DIR)/state.c $(TARGET_LDFLAGS)
endef

define Package/ac86u-dualboot/install
	$(INSTALL_DIR) $(1)/usr/sbin $(1)/usr/lib/ac86u-boot $(1)/usr/libexec/rpcd $(1)/etc/init.d
	$(INSTALL_DIR) $(1)/usr/share/rpcd/acl.d $(1)/usr/share/luci/menu.d
	$(INSTALL_DIR) $(1)/www/luci-static/resources/view/system
	$(INSTALL_BIN) $(PKG_BUILD_DIR)/dualboot $(1)/usr/sbin/dualboot
	$(INSTALL_BIN) $(PKG_BUILD_DIR)/state $(1)/usr/lib/ac86u-boot/state
	$(INSTALL_BIN) $(PKG_BUILD_DIR)/worker $(1)/usr/lib/ac86u-boot/worker
	$(INSTALL_BIN) $(PKG_BUILD_DIR)/setup $(1)/usr/lib/ac86u-boot/setup
	$(INSTALL_BIN) $(PKG_BUILD_DIR)/trial $(1)/usr/lib/ac86u-boot/trial
	$(INSTALL_BIN) $(PKG_BUILD_DIR)/init $(1)/etc/init.d/ac86u-dualboot
	echo any-numbers > $(1)/usr/lib/ac86u-boot/native
	$(INSTALL_BIN) $(PKG_BUILD_DIR)/rpc $(1)/usr/libexec/rpcd/ac86u.boot
	$(INSTALL_DATA) $(PKG_BUILD_DIR)/acl.json $(1)/usr/share/rpcd/acl.d/ac86u-dualboot.json
	$(INSTALL_DATA) $(PKG_BUILD_DIR)/menu.json $(1)/usr/share/luci/menu.d/ac86u-dualboot.json
	$(INSTALL_DATA) $(PKG_BUILD_DIR)/view.js $(1)/www/luci-static/resources/view/system/ac86u-dualboot.js
endef

$(eval $(call KernelPackage,ac86u-selector))
$(eval $(call BuildPackage,ac86u-dualboot))
