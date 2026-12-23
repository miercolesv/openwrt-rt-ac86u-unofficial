#!/usr/bin/env bash
# Kernel for the virtual router: the one OpenWrt builds, with the emulator's serial port added and a piece of
# memory that behaves like the router's flash (fake-nand.patch).
#
#   tests/vm/build-kernel.sh BUILDFOLDER WORK [LINUX]
#
# BUILDFOLDER  where scripts/build.sh has built, normally ~/openwrt-rt-ac86u
# WORK         folder for the tests, gets "Image" and "router.dts"
# LINUX        another kernel source, a folder or a .tar.xz; normally the one in BUILDFOLDER/dl
#
# Compiles with the cross compiler in BUILDFOLDER, or with $CROSS_COMPILE. About 5 minutes on four cores.
set -euo pipefail
[ $# -ge 2 ] || { sed -n '2,11p' "$0" | sed 's/^# \{0,1\}//'; exit 1; }
HERE="$(cd "$(dirname "$0")" && pwd)"
TREE="$(realpath "$1")"
mkdir -p "$2"
WORK="$(realpath "$2")"
TARGET="$TREE/target/linux"

SERIES="$(sed -n 's/^KERNEL_PATCHVER:=//p' "$TARGET/bcm4908/Makefile")"
VERSION="$SERIES$(sed -n "s/^LINUX_VERSION-$SERIES = //p" "$TARGET/generic/kernel-$SERIES")"
LINUX="$(realpath "${3:-$TREE/dl/linux-$VERSION.tar.xz}")"
[ -e "$LINUX" ] || { echo "No kernel source: $LINUX"; exit 1; }

if [ -z "${CROSS_COMPILE:-}" ]; then
	for gcc in "$TREE"/staging_dir/toolchain-aarch64*/bin/aarch64-openwrt-linux-musl-gcc; do
		[ ! -x "$gcc" ] || CROSS_COMPILE="${gcc%gcc}"
	done
	export STAGING_DIR="$TREE/staging_dir"
fi
CROSS_COMPILE="${CROSS_COMPILE:-aarch64-linux-gnu-}"
command -v "${CROSS_COMPILE}gcc" >/dev/null || { echo "No compiler: ${CROSS_COMPILE}gcc"; exit 1; }

echo "Linux $VERSION, compiler ${CROSS_COMPILE}gcc"
rm -rf -- "$WORK/linux"
mkdir "$WORK/linux"
cd "$WORK/linux"
if [ -d "$LINUX" ]; then cp -a "$LINUX/." .; else tar -xf "$LINUX" --strip-components=1; fi

# The same files and patches as in the build, in the same order
for d in generic bcm4908; do
	[ ! -d "$TARGET/$d/files" ] || cp -a "$TARGET/$d/files/." .
done
for d in "generic/backport-$SERIES" "generic/pending-$SERIES" "generic/hack-$SERIES" "bcm4908/patches-$SERIES"; do
	for p in "$TARGET/$d"/*.patch; do
		[ ! -e "$p" ] || patch -p1 -s -f -N <"$p" || { echo "Does not apply: $p"; exit 1; }
	done
done
patch -p1 -s -f -N <"$HERE/fake-nand.patch"

# The same options too. Later lines win, "make olddefconfig" says so for each one and fills in the rest
on="SERIAL_AMBA_PL011 SERIAL_AMBA_PL011_CONSOLE ARM_AMBA ARM_PSCI_FW PACKET MAGIC_SYSRQ
	MTD_PHYSMAP MTD_PHYSMAP_OF MTD_RAM MTD_COMPLEX_MAPPINGS MTD_SPLIT MTD_SPLIT_CFE_BOOTFS MTD_UBI MTD_UBI_BLOCK
	SQUASHFS SQUASHFS_XZ OVERLAY_FS UBIFS_FS JFFS2_FS JFFS2_FS_WRITEBUFFER JFFS2_ZLIB DEBUG_INFO_NONE"
off="DEBUG_INFO DEBUG_INFO_REDUCED WERROR MODVERSIONS"
{
	cat "$TARGET/generic/config-$SERIES" "$TARGET/bcm4908/config-$SERIES"
	for o in $on; do echo "CONFIG_$o=y"; done
	for o in $off; do echo "# CONFIG_$o is not set"; done
	echo 'CONFIG_CMDLINE=""'
} >.config
MAKE=(make ARCH=arm64 CROSS_COMPILE="$CROSS_COMPILE" KCFLAGS=-w)
"${MAKE[@]}" olddefconfig >"$WORK/kernel.log" 2>&1 || { tail -n 20 "$WORK/kernel.log"; exit 1; }
for o in $on; do
	grep -qx "CONFIG_$o=y" .config || { echo "The kernel did not take CONFIG_$o"; exit 1; }
done
"${MAKE[@]}" -j"$(nproc)" Image 2>&1 | tee -a "$WORK/kernel.log" | { grep --line-buffered -E 'error:|\*\*\*' || true; }

cp arch/arm64/boot/Image "$WORK/Image"
cp arch/arm64/boot/dts/broadcom/bcmbca/bcm4906-asus-rt-ac86u.dts "$WORK/router.dts"
echo "Done: $WORK/Image and $WORK/router.dts. $WORK/linux is no longer needed."
