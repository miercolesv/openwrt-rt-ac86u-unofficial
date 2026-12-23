#!/usr/bin/env bash
# Try a change in openwrt/rootfs or in the update code without a full build: put both into an existing image.
# Only for run.sh, not for a router: the kernel stays the old one.
#
#   tests/vm/test-image.sh IMAGE.bin TREE OUT.bin
#
# IMAGE.bin  any image of this port. Files that openwrt/rootfs no longer has stay in it
# TREE       an OpenWrt tree with openwrt/patches applied, for example the build folder
#
# Run it as root, or the files in the image get the wrong owner. Needs bcm4908img, bcm4908asus, unsquashfs4,
# mksquashfs4 and ubinize, from $HOSTBIN or from TREE/staging_dir/host/bin.
set -euo pipefail
[ $# = 3 ] || { sed -n '2,11p' "$0" | sed 's/^# \{0,1\}//'; exit 1; }
REPO="$(cd "$(dirname "$0")/../.." && pwd)"
BIN="${HOSTBIN:-$2/staging_dir/host/bin}"
W="$(mktemp -d)"
trap 'rm -rf -- "$W"' EXIT

"$BIN/bcm4908img" extract -i "$1" -t rootfs >"$W/old.ubi"
"$BIN/bcm4908img" extract -i "$1" -t firmware >"$W/firmware"
head -c $((0x800000)) "$W/firmware" >"$W/start"
PYTHONDONTWRITEBYTECODE=1 python3 - "$W" "$REPO/scripts" <<'P'
import sys
folder, scripts = sys.argv[1:]
sys.path.insert(0, scripts)
from image import ubi_volume0
with open(folder + "/old.ubi", "rb") as f:
    system = ubi_volume0(f.read())
with open(folder + "/old.squashfs", "wb") as f:
    f.write(system)
# A real image has this in its device tree. In one from before the one-disk layout, put it behind the last file
mark = b"\0rt-ac86u-one-disk\0"
with open(folder + "/start", "rb") as f:
    start = bytearray(f.read())
if mark[1:] not in start:
    end = (len(start[:0x400000].rstrip(b"\xff")) + 4095) // 4096 * 4096
    assert end + len(mark) < 0x400000, "no room for the mark"
    start[end:end + len(mark)] = mark
    with open(folder + "/start", "wb") as f:
        f.write(start)
P

"$BIN/unsquashfs4" -no-xattrs -d "$W/root" "$W/old.squashfs" >/dev/null
cp -a "$REPO/openwrt/rootfs/." "$W/root/"
cp "$2/target/linux/bcm4908/base-files/lib/upgrade/platform.sh" "$W/root/lib/upgrade/"
echo "$(cat "$REPO/VERSION")-test" >"$W/root/etc/port-version"
"$BIN/mksquashfs4" "$W/root" "$W/new.squashfs" -noappend -root-owned -comp xz -b 256k -no-xattrs >/dev/null

cat >"$W/ubinize.cfg" <<E2
[rootfs]
mode=ubi
vol_id=0
vol_type=dynamic
vol_name=rootfs
image=$W/new.squashfs
[rootfs_data]
mode=ubi
vol_id=1
vol_type=dynamic
vol_name=rootfs_data
vol_size=1MiB
vol_flags=autoresize
E2
"$BIN/ubinize" -p 128KiB -m 2048 -o "$W/new.ubi" "$W/ubinize.cfg"
"$BIN/bcm4908img" create "$W/out.bin" -f "$W/start" -a 0x20000 -f "$W/new.ubi"
"$BIN/bcm4908asus" create -i "$W/out.bin" -p RT-AC86U -b 386 -f 3.0.0.4 -e 52334
mv "$W/out.bin" "$3"
echo "$3"
