#!/usr/bin/env bash
# Build OpenWrt for the ASUS RT-AC86U. For Ubuntu or Debian: native, in WSL2 or in a virtual machine.
#
#   scripts/build.sh               build in ~/openwrt-rt-ac86u, the image ends up in out/
#   scripts/build.sh -d ~/ow -j 8  other build folder, number of parallel jobs
#   scripts/build.sh -k            recompile only kernel and Wi-Fi driver, then make the image
#   scripts/build.sh -f FILE       use this copy of ASUS' firmware 3.0.0.4.386_52334 (.zip or .w)
#                                  instead of downloading it
#   scripts/build.sh -i IMAGE      take the closed files for 160 MHz and hardware NAT from this image of
#                                  the port instead of downloading one
#
# The first run installs what the build needs, gets OpenWrt and builds everything: 30 GB and one to three
# hours. Later runs copy over only what changed here, so OpenWrt rebuilds only what depends on it.
# Progress is shown; the full output is in build.log in the build folder. docs/build.md has more.

set -euo pipefail

OPENWRT_URL="https://github.com/openwrt/openwrt.git"
OPENWRT_BRANCH="main"
# The commit this port is made for (kernel 6.18.68)
OPENWRT_COMMIT="a2147fdafc02fbc5b5e40f8a7dc8c966d015144f"

REPO="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
PORT="$REPO/openwrt"
VERSION="$(cat "$REPO/VERSION")"
CFERAM="package/kernel/bcm63xx-cfe/files/asus,rt-ac86u/cferam.000"
RUNNER="package/kernel/ac86u-runner-nat/firmware"
BUILD_DIR="$HOME/openwrt-rt-ac86u"
JOBS="$(($(nproc) + 1))"
QUICK=0
ASUS=""
IMAGE=""

usage() { sed -n '2,15p' "$0" | sed 's/^# \{0,1\}//'; exit "${1:-0}"; }

while getopts "d:j:f:i:kh" opt; do
	case "$opt" in
	d) BUILD_DIR="$OPTARG" ;;
	j) JOBS="$OPTARG" ;;
	f) ASUS="$(realpath "$OPTARG")" ;;
	i) IMAGE="$(realpath "$OPTARG")" ;;
	k) QUICK=1 ;;
	h) usage 0 ;;
	*) usage 1 ;;
	esac
done

log() { printf '\n\033[1;34m==> [%s] %s\033[0m\n' "$(date +%H:%M:%S)" "$*"; }
die() { printf '\n\033[1;31mERROR: %s\033[0m\n' "$*" >&2; exit 1; }

# --- can this work here? ------------------------------------------------------------------

[ "$(uname -s)" = Linux ] || die "this needs Linux; on a Mac use a virtual machine"
[ "$(id -u)" -ne 0 ] || die "do not run this as root, OpenWrt refuses to build then"
case "$BUILD_DIR" in
/mnt/*|/Users/*) die "$BUILD_DIR is a shared folder; use the Linux machine's own disk" ;;
esac
if grep -qi microsoft /proc/version 2>/dev/null; then
	# Windows folders in PATH (with spaces) break the build
	PATH="$(printf '%s' "$PATH" | tr ':' '\n' | grep -v '^/mnt/' | paste -sd:)"
	export PATH
fi

# --- first run: programs and source -------------------------------------------------------

if [ ! -d "$BUILD_DIR/.git" ]; then
	[ ! -e "$BUILD_DIR" ] || rmdir "$BUILD_DIR" 2>/dev/null ||
		die "$BUILD_DIR exists and is not an OpenWrt checkout"
	mkdir -p "$BUILD_DIR"
	# Folders shared from macOS or Windows often ignore upper and lower case
	probe="$BUILD_DIR/.case-probe-$$"
	touch "$probe"
	if [ -e "$BUILD_DIR/.CASE-PROBE-$$" ]; then
		rm -f -- "$probe"
		die "$BUILD_DIR ignores upper and lower case; use the Linux machine's own disk"
	fi
	rm -f -- "$probe"
	rmdir "$BUILD_DIR"

	avail_gb=$(df -Pk "$(dirname "$BUILD_DIR")" | awk 'NR==2 {print int($4/1024/1024)}')
	[ "$avail_gb" -ge 30 ] || log "Only ${avail_gb} GB free: the build may run out of space"

	log "Installing what the build needs (sudo may ask for your password)"
	command -v apt-get >/dev/null ||
		die "no apt-get found; install OpenWrt's build prerequisites by hand and start again"
	# These two only exist on x86_64
	multilib=""
	[ "$(uname -m)" = "x86_64" ] && multilib="gcc-multilib g++-multilib"
	sudo apt-get update
	# shellcheck disable=SC2086
	sudo DEBIAN_FRONTEND=noninteractive apt-get install -y $multilib \
		build-essential clang flex bison g++ gawk gettext git libncurses-dev \
		libelf-dev libssl-dev python3-dev python3-setuptools python3-pyelftools \
		rsync swig unzip zlib1g-dev file wget zstd bc device-tree-compiler squashfs-tools

	log "Getting OpenWrt into $BUILD_DIR"
	# The history without old file contents: a small download, and OpenWrt still gets its revision number
	git clone --progress --filter=blob:none --no-checkout --branch "$OPENWRT_BRANCH" \
		--single-branch "$OPENWRT_URL" "$BUILD_DIR"
	git -C "$BUILD_DIR" -c advice.detachedHead=false checkout --progress "$OPENWRT_COMMIT"
fi
cd "$BUILD_DIR"
[ "$(git rev-parse HEAD)" = "$OPENWRT_COMMIT" ] ||
	die "$BUILD_DIR is not at $OPENWRT_COMMIT; use another folder (-d)"

# --- bring this port into the source ------------------------------------------------------
# Make the wanted state in a clean checkout, then copy over only files whose content differs: unchanged
# files keep their time, and OpenWrt decides by time what to build again.

if [ ! -f .cferam.000 ] || [ -n "$ASUS" ]; then
	log "ASUS' part of the bootloader"
	"$REPO/scripts/get-cferam.py" .cferam.000 ${ASUS:+"$ASUS"}
fi
log "Closed files for 160 MHz and hardware NAT"
# A build folder from before these were needed
command -v unsquashfs >/dev/null || sudo DEBIAN_FRONTEND=noninteractive apt-get install -y squashfs-tools
"$REPO/scripts/get-firmware.py" .closed ${IMAGE:+"$IMAGE"}

patches=("$PORT"/patches/*.patch)
log "Applying ${#patches[@]} patches"
tmp="$(mktemp -d)"
cleanup() {
	git -C "$BUILD_DIR" worktree remove --force "$tmp/wt" 2>/dev/null || true
	rm -rf -- "$tmp"
}
trap cleanup EXIT

git worktree add --quiet --detach "$tmp/wt" "$OPENWRT_COMMIT"
for p in "${patches[@]}"; do
	git -C "$tmp/wt" apply "$p" || die "$(basename "$p") does not apply"
done
cp -a "$PORT/files/." "$tmp/wt/"
mkdir -p "$tmp/wt/$(dirname "$CFERAM")"
cp .cferam.000 "$tmp/wt/$CFERAM"
mkdir -p "$tmp/wt/$RUNNER"
cp .closed/ac86u-runner/* "$tmp/wt/$RUNNER/"
{
	echo "$CFERAM"
	(cd .closed/ac86u-runner && printf "$RUNNER/%s\n" *)
	(cd "$PORT/files" && find . -type f | sed 's#^\./##')
	grep -h '^diff --git a/' "${patches[@]}" | sed 's#^diff --git a/\(.*\) b/.*#\1#'
} | sort -u >"$tmp/files"
# Files a patch added in an earlier run and none adds now
if [ -f .port-files ]; then
	comm -23 .port-files "$tmp/files" | while read -r f; do
		if git cat-file -e "$OPENWRT_COMMIT:$f" 2>/dev/null; then
			git checkout --quiet "$OPENWRT_COMMIT" -- "$f"
		else
			rm -f -- "$f"
		fi
		echo "removed or restored: $f"
	done
fi
rsync -ci --files-from="$tmp/files" "$tmp/wt/" "$BUILD_DIR/" >"$tmp/copied" || die "copying the source files failed"
grep '^>' "$tmp/copied" || echo "source files unchanged"
cp "$tmp/files" .port-files
# Files that go into the router's system as they are
cp -a "$PORT/rootfs" "$tmp/rootfs"
echo "$VERSION" >"$tmp/rootfs/etc/port-version"
# 5 GHz has radio firmware of its own. It needs patch 0058, verify-image.py checks for it
mkdir -p "$tmp/rootfs/lib/firmware/brcm"
cp .closed/brcm/* "$tmp/rootfs/lib/firmware/brcm/"
rsync -rlpci --delete "$tmp/rootfs/" "$BUILD_DIR/files/" >"$tmp/copied" || die "copying the router's files failed"
grep '^>' "$tmp/copied" || true

if [ ! -d feeds/luci ] || ! cmp -s "$PORT/config/feeds.conf" feeds.conf; then
	log "Getting the package feeds (fixed versions, openwrt/config/feeds.conf)"
	cp "$PORT/config/feeds.conf" feeds.conf
	./scripts/feeds update -a
	./scripts/feeds install -a >feeds.log 2>&1 || die "feeds failed, see $BUILD_DIR/feeds.log"
fi

# --- configure ----------------------------------------------------------------------------

log "Configuring"
# OpenWrt remembers package lists in tmp/ and would miss packages added since the last run
rm -rf -- "${BUILD_DIR:?}/tmp"
cp "$PORT/config/rt-ac86u.config" .config
make defconfig >defconfig.log 2>&1 || die "configuring failed, see $BUILD_DIR/defconfig.log"
lost=$(grep -v '^#' "$PORT/config/rt-ac86u.config" | grep -vxFf .config || true)
[ -z "$lost" ] || die "OpenWrt dropped these options: $lost"

# --- build --------------------------------------------------------------------------------

log "Downloading sources"
make -j"$JOBS" download 2>&1 | tee download.log |
	{ grep --line-buffered -oE '[^/ ]+\.(tar\.[a-z0-9]+|bin)$' || true; } ||
	die "a download failed, see $BUILD_DIR/download.log"

start=$(date +%s)
if [ "$QUICK" = 1 ]; then
	log "Recompiling kernel and Wi-Fi driver"
	make target/linux/compile -j"$JOBS" 2>&1 | tee build-quick.log
	make package/kernel/mac80211/clean
	make package/kernel/mac80211/compile -j"$JOBS" 2>&1 | tee -a build-quick.log
fi
log "Building with $JOBS jobs"
if ! make -j"$JOBS" 2>&1 | tee build.log; then
	log "That failed; repeating step by step to show the error"
	make -j1 V=s 2>&1 | tee build-verbose.log ||
		die "the error is above and in $BUILD_DIR/build-verbose.log"
fi
mins=$((($(date +%s) - start) / 60))

built="$BUILD_DIR/bin/targets/bcm4908/generic/openwrt-bcm4908-generic-asus_rt-ac86u-squashfs.bin"
[ -f "$built" ] || die "no image in $(dirname "$built")"
log "Checking the image"
"$REPO/scripts/verify-image.py" "$built" "$BUILD_DIR"

image="openwrt-unofficial-rt-ac86u-$VERSION.bin"
mkdir -p "$REPO/out"
cp "$built" "$REPO/out/$image"
(cd "$REPO/out" && sha256sum "$image" >SHA256SUMS)
log "Done, built in $mins min"
echo "$REPO/out/$image"
cat "$REPO/out/SHA256SUMS"
