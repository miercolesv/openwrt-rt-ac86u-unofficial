#!/usr/bin/env bash
# Install, update, reset and break an image in a virtual RT-AC86U, before a router gets it. See README.md.
#
#   tests/vm/build-kernel.sh BUILDFOLDER WORK           once
#   tests/vm/run.sh WORK NEW.bin [CASE ...]             all cases, 20 to 30 minutes on four cores
#
#   OLD=image.bin     an image from before the one-disk layout: adds updates from it and back to it
#   ASUS=firmware.w   adds a first install next to the ASUS firmware
#   JOBS=n            virtual routers at the same time, normally one for every two cores
#
# Needs qemu-system-aarch64, dtc, python3, and bcm4908img from the build folder (or $BCM4908IMG).
# WORK keeps the results: CASE.out, and the router's console in CASE.ram.log.
set -euo pipefail
[ $# -ge 2 ] || { sed -n '2,12p' "$0" | sed 's/^# \{0,1\}//'; exit 1; }
HERE="$(cd "$(dirname "$0")" && pwd)"
WORK="$(realpath "$1")"
NEW="$(realpath "$2")"
shift 2
export HERE WORK PYTHONDONTWRITEBYTECODE=1
BCM4908IMG="${BCM4908IMG:-$HOME/openwrt-rt-ac86u/staging_dir/host/bin/bcm4908img}"
# Each router keeps up to two cores busy, and one that gets too little time gives wrong failures
JOBS="${JOBS:-$((($(nproc) + 1) / 2))}"
[ -x "$BCM4908IMG" ] || { echo "Not found: $BCM4908IMG (set \$BCM4908IMG)"; exit 1; }
for f in Image router.dts; do
	[ -f "$WORK/$f" ] || { echo "$WORK/$f is missing, run build-kernel.sh first"; exit 1; }
done

cp "$NEW" "$WORK/new.bin"
"$BCM4908IMG" extract -i "$NEW" -t firmware >"$WORK/fw-new"
rm -f "$WORK/old.bin" "$WORK/fw-old" "$WORK/fw-asus"
if [ -n "${OLD:-}" ]; then
	cp "$OLD" "$WORK/old.bin"
	"$BCM4908IMG" extract -i "$OLD" -t firmware >"$WORK/fw-old"
fi
[ -z "${ASUS:-}" ] || "$BCM4908IMG" extract -i "$ASUS" -t firmware >"$WORK/fw-asus"

cd "$WORK"
qemu-system-aarch64 -machine virt,gic-version=2,dumpdtb=virt.dtb -cpu cortex-a53 -smp 2 -m 1024 \
	-nographic -net none 2>/dev/null
dtc -q -I dtb -O dts -o virt.dts virt.dtb
python3 "$HERE/device-tree.py" router.dts virt.dts .

# These begin with an empty flash, the others with the flash that "setup" leaves behind
first="setup plain${OLD:+ from-old}${ASUS:+ asus}"
then="again reset refuse broken cutoff rescue-same-slot rescue-other-slot"
if [ $# -gt 0 ]; then
	a=""
	b=""
	for c in "$@"; do
		case " $first " in *" $c "*) a="$a $c"; continue ;; esac
		case " $then " in *" $c "*) b="$b $c"; continue ;; esac
		echo "No case \"$c\" here. There are: $first $then (from-old needs OLD, asus needs ASUS)"
		exit 1
	done
	first="$a"
	then="$b"
fi
# Do not repeat "setup" for the same image
stamp="$(cat new.bin ${OLD:+fw-old} Image slot2.dtb "$HERE/case.py" "$HERE/vm.py" | sha256sum)"
if [ -n "$then" ] && [ "$stamp" != "$(cat setup.stamp 2>/dev/null)" ]; then
	case " $first " in *" setup "*) ;; *) first="setup $first" ;; esac
fi

one() {
	rm -f "$1.ram.log"
	timeout 1200 python3 "$HERE/case.py" "$1" 2>&1 | tee "$1.out" |
		grep --line-buffered -aE '^\[.*(ok  |BAD |PASSED|FAILED)'
	rm -f "$1.ram"
}
export -f one
all() {
	[ $# = 0 ] || printf '%s\n' "$@" | xargs -P "$JOBS" -I{} bash -c 'one {}' || true
}

# The lists are split into words on purpose
# shellcheck disable=SC2086
{
	case " $first " in *" setup "*) rm -f setup.done setup.stamp ;; esac
	for c in $first $then; do rm -f "$c.out"; done
	all $first
	if [ -n "$then" ]; then
		[ -f setup.done ] || { echo "FAILED: the other cases need \"setup\", see $WORK/setup.out"; exit 1; }
		! grep -q PASSED setup.out || echo "$stamp" >setup.stamp
		all $then
	fi
}
failed=""
for c in $first $then; do
	grep -qE '\] PASSED$' "$c.out" || failed="$failed $c"
done
[ -z "$failed" ] || { echo "FAILED:$failed. See CASE.out and CASE.ram.log in $WORK"; exit 1; }
echo "ALL PASSED"
