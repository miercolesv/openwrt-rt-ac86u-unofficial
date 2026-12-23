#!/usr/bin/env bash
# Copy the whole flash of a router that still runs ASUS firmware or Asuswrt-Merlin to this computer.
# Run it before the first install:
#
#   bash backup.sh admin@192.168.50.1
#
# It only reads from the router. The copy goes to the folder "backup" in the folder you are in.
# The partition "data" holds the radio calibration of this one router. Nothing can recreate it.
# Keep the copy private: it contains passwords and MAC addresses.
#
# Ends with 0 only if "nvram" and "data" were copied and compared.
set -euo pipefail

usage() {
	echo "Copy the whole flash of a router that still runs ASUS firmware to this computer:"
	echo
	echo "  bash backup.sh admin@192.168.50.1"
	echo
	echo "Use the router's user name and address. SSH must be on: Administration > System > Enable SSH, LAN only."
	exit 1
}
die() { echo "$*" >&2; exit 1; }
unsafe() { echo "NOT SAFE TO INSTALL YET: $*" >&2; exit 1; }

[ $# -eq 1 ] || usage
case "$1" in -* | "") usage ;; esac
HOST="$1"

if command -v md5sum >/dev/null; then md5() { md5sum <"$1" | cut -d' ' -f1; }
elif command -v md5 >/dev/null; then md5() { command md5 -q "$1"; }
else die "This computer has neither md5sum nor md5, so the copies could not be checked. Nothing was copied."; fi

free_kb() { # of the disk the copy goes to
	df -Pk "$1" 2>/dev/null | awk 'NR > 1 { for (i = 2; i <= NF; i++) if ($i ~ /^[0-9]+%$/) { print $(i - 1); exit } }'
}

# One login for everything, so the password is asked for once
tmp="$(mktemp -d)"
trap 'ssh -o ControlPath="$tmp/s" -O exit "$HOST" 2>/dev/null || true; rm -rf "$tmp"' EXIT
trap 'printf "\nStopped. The copy is not complete.\n" >&2; exit 130' INT TERM HUP
ssh -o ControlMaster=yes -o ControlPath="$tmp/s" -o ControlPersist=600 -o ConnectTimeout=10 \
	-o ServerAliveInterval=10 -o ServerAliveCountMax=3 -fN "$HOST" ||
	die "Cannot log in to $HOST. Is SSH switched on, and are the user name and the address right? Nothing was copied."
r() { ssh -o ControlPath="$tmp/s" -o BatchMode=yes -o ConnectTimeout=10 "$HOST" "$@" </dev/null; }

r cat /proc/mtd >"$tmp/mtd" || die "The router does not show its partitions. Nothing was copied."
grep -q '^mtd[0-9]*: [0-9a-f]* ' "$tmp/mtd" || die "The router's list of partitions is empty. Nothing was copied."

umask 077
DIR="backup/$(date +%Y%m%d-%H%M%S)"
mkdir -p "$DIR" || die "Cannot write to this folder: $PWD. Nothing was copied."
chmod 700 backup "$DIR"
cat "$tmp/mtd" >"$DIR/proc-mtd.txt" || die "Cannot write to $DIR. Is the disk full?"
cat "$tmp/mtd"

total=0
while read -r dev size _; do
	case "$dev" in mtd[0-9]*:) total=$((total + 0x$size)) ;; esac
done <"$tmp/mtd"
have="$(free_kb "$DIR")"
echo
echo "$((total / 1048576)) MB to copy to $PWD/$DIR"
[ -z "$have" ] || [ "$have" -gt $((total / 1024 + 10240)) ] ||
	die "Not enough room: only $((have / 1024)) MB are free on this disk. Nothing was copied."
for need in nvram data; do
	grep -q "\"$need\"" "$tmp/mtd" ||
		echo "WARNING: there is no partition called \"$need\". Is this an RT-AC86U with ASUS firmware? Copying the rest."
done
echo

good=" "; failed=" "
while IFS=: read -r dev rest; do
	case "$dev" in mtd[0-9]*) ;; *) continue ;; esac
	name="$(echo "$rest" | sed 's/.*"\(.*\)".*/\1/' | tr -c 'A-Za-z0-9_\n' _)"
	want=$((0x$(echo "$rest" | awk '{ print $1 }')))
	f="$DIR/$dev-$name.bin"
	ok=""
	# Partitions in use can change between the two reads, so try three times
	for _ in 1 2 3; do
		printf '%-28s ' "$dev $name"
		r "dd if=/dev/$dev bs=128k 2>/dev/null" >"$f" || true
		size="$(wc -c <"$f" | tr -d ' ' || true)"
		# A read that stops at a bad block is short both times, so the checksums would match:
		# only the size shows it
		if [ "$size" != "$want" ]; then
			echo "INCOMPLETE: $size of $want bytes"
			have="$(free_kb "$DIR")"
			[ -z "$have" ] || [ "$have" -gt $((want / 1024)) ] || unsafe "the disk of this computer is full."
			r true 2>/dev/null || unsafe "the connection to the router was lost. Run this again."
			continue
		fi
		sum="$(r "dd if=/dev/$dev bs=128k 2>/dev/null | md5sum" | cut -d' ' -f1 || true)"
		mine="$(md5 "$f" || true)"
		if [ ${#sum} != 32 ] || [ ${#mine} != 32 ]; then echo "$size bytes, COULD NOT BE COMPARED"
		elif [ "$sum" = "$mine" ]; then echo "$size bytes, verified"; ok=1; break
		else echo "$size bytes, CHANGED WHILE READING"; fi
	done
	if [ -n "$ok" ]; then good="$good$name "; else failed="$failed$name "; fi
done <"$tmp/mtd"

echo
echo "Saved to $PWD/$DIR"
for need in nvram data; do
	case "$failed" in *" $need "*) unsafe "the copy of \"$need\" is not good. Run this again." ;; esac
	case "$good" in *" $need "*) ;; *) unsafe "the router has no partition called \"$need\", so there is no copy of it." ;; esac
done
[ "$failed" = " " ] || echo "Not verified:$failed(partitions in use can change while they are read)."
echo "nvram and data are verified. Keep a second copy on another disk."
