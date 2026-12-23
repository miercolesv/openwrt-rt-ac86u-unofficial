#!/usr/bin/env bash
# Install a new image on a router that already runs this port, wait for the restart and check the router.
# Settings are kept. Run it on a computer that is connected by cable:
#
#   bash update.sh IMAGE                  update
#   bash update.sh IMAGE --full-storage   install IMAGE and join the flash to one disk, needed only once
#
# The router's address is root@192.168.1.1. For another one: HOST=root@10.0.0.1 bash update.sh IMAGE
# It logs in with an SSH key. Without one it says how to put one on the router.
#
# Ends with 0 only if the router is back and its "health" command finds nothing wrong.
set -uo pipefail

usage() {
	echo "Install a new image on a router that already runs this port. Settings are kept:"
	echo
	echo "  bash update.sh IMAGE                  update"
	echo "  bash update.sh IMAGE --full-storage   install IMAGE and join the flash to one disk, needed only once"
	echo
	echo "For another address than root@192.168.1.1: HOST=root@10.0.0.1 bash update.sh IMAGE"
	exit 1
}
die() { printf '%s\n' "$@" >&2; exit 1; }

HOST="${HOST:-root@192.168.1.1}"
IMG="${1:-}"
MODE="${2:-}"
NEW=/tmp/update.bin
case $# in 1 | 2) ;; *) usage ;; esac
case "$IMG" in -*) usage ;; esac
case "$MODE" in "" | --full-storage) ;; *) usage ;; esac
[ -f "$IMG" ] || die "Image not found: $IMG"

SSH=(ssh -o BatchMode=yes -o ConnectTimeout=5 -o ServerAliveInterval=5 -o ServerAliveCountMax=3)
r() { "${SSH[@]}" "$HOST" "$@" </dev/null; }
sha() { # of a file on this computer
	if command -v sha256sum >/dev/null; then sha256sum <"$1"; else shasum -a 256 <"$1"; fi | cut -c1-64
}

log="$(mktemp)" || exit 1
trap 'rm -f "$log"' EXIT

login() {
	local why
	why="$(r true 2>&1)" && return
	echo "Cannot log in to $HOST. Nothing was changed."
	case "$why" in
	*"IDENTIFICATION HAS CHANGED"*)
		echo "Your computer remembers another system at this address. That is normal after a first install. Forget it with:"
		echo
		echo "  ssh-keygen -R ${HOST##*@}"
		echo
		echo "Then log in once with \"ssh $HOST\" and run this again." ;;
	*"Host key verification failed"*)
		echo "Your computer does not know this router yet. Log in once, answer \"yes\", then run this again:"
		echo
		echo "  ssh $HOST" ;;
	*"Permission denied"*)
		echo "The router needs an SSH key. These two commands put one there, the second asks for the router's password:"
		echo
		echo "  [ -f ~/.ssh/id_ed25519 ] || ssh-keygen -t ed25519 -N '' -f ~/.ssh/id_ed25519"
		echo
		echo "  ssh $HOST 'cat >> /etc/dropbear/authorized_keys && chmod 600 /etc/dropbear/authorized_keys' < ~/.ssh/id_ed25519.pub"
		echo
		echo "If your key has a passphrase, run \"ssh-add\" first." ;;
	*) echo "Is the computer connected by cable, and is the address right? The message was:"; echo "$why" ;;
	esac
	exit 1
}

# A damaged download, if the list of checksums is there too
check_download() {
	local list want
	sum="$(sha "$IMG")"
	[ ${#sum} = 64 ] || die "Cannot calculate the checksum of $IMG. Nothing was changed."
	list="$(dirname "$IMG")/SHA256SUMS"
	[ -f "$list" ] || return 0
	want="$(awk -v n="$(basename "$IMG")" '$2 == n || $2 == "*" n { print $1; exit }' "$list")"
	# Browsers rename a second download, so an unlisted name counts as good only if its checksum is listed
	[ -n "$want" ] || want="$(awk -v s="$sum" '$1 == s { print $1; exit }' "$list")"
	[ "$want" = "$sum" ] || die "$IMG does not match $list. Nothing was changed." \
		"Delete both, also older ones, and download them again. For an image from elsewhere, move SHA256SUMS away."
}

# Is the flash still in the plain layout, and is the router well enough to change it?
check_plain() {
	local out rc
	out="$(r one-disk 2>&1)"; rc=$?
	[ $rc != 127 ] || die "This router has no \"one-disk\" command, so its system is too old or not this port. Nothing was changed."
	case "$out" in
	"Not set up"*) ;;
	*) die "$out" "" "The router does not say that the flash is still in the plain layout. Nothing was changed." \
		"If it is one disk already, update without --full-storage." ;;
	esac
	out="$(r health 2>&1)"; rc=$?
	case $rc in
	0) ;;
	127) echo "This system has no \"health\" command, going on without a check." ;;
	2) die "$out" "" "The router has just started. Run this again in a minute. Nothing was changed." ;;
	*) die "$out" "" "See the problems above first. Nothing was changed." ;;
	esac
}

send() {
	echo "Copying the image ..."
	"${SSH[@]}" "$HOST" "cat > $NEW" <"$IMG" || { r "rm -f $NEW" 2>/dev/null; die "Copying failed. Nothing was installed."; }
	[ "$(r "sha256sum $NEW" | cut -c1-64)" = "$sum" ] ||
		{ r "rm -f $NEW" 2>/dev/null; die "The copy on the router is damaged. Nothing was installed. Run this again."; }
}

# Run the command that installs and restarts, and wait until the router is back
install() { # command
	local old new p i rc="" same=0 start
	old="$(r cat /proc/sys/kernel/random/boot_id)"
	[ -n "$old" ] || die "The router does not answer any more. Nothing was installed."

	# The connection is not closed when the update starts, it just goes silent. So do not wait for its end
	"${SSH[@]}" -n "$HOST" "$1" >"$log" 2>&1 &
	p=$!
	trap 'echo; echo "Stopped waiting. The router may still be installing: DO NOT CUT THE POWER for 10 minutes."; exit 130' INT TERM HUP
	for ((i = 0; i < 120; i++)); do
		if grep -q "Commencing upgrade" "$log"; then sleep 8; break; fi
		kill -0 $p 2>/dev/null || { wait $p; rc=$?; break; }
		sleep 1
	done
	kill $p 2>/dev/null
	wait $p 2>/dev/null
	if ! grep -q "Commencing upgrade" "$log"; then
		cat "$log"
		# The command ended by itself, with an error, before anything was written. In all other cases
		# (255 is a broken connection) nobody knows whether the update began, so look for the restart
		case "$rc" in "" | 0 | 255) echo "No clear answer. Looking whether the router restarts." ;;
		*) r "rm -f $NEW" 2>/dev/null; die "The router refused the image. Nothing was installed." ;; esac
	fi

	start=$SECONDS
	printf 'Installing. DO NOT CUT THE POWER '
	for ((i = 0; i < 100 && SECONDS - start < 360; i++)); do
		sleep 3; printf .
		new="$(r cat /proc/sys/kernel/random/boot_id 2>/dev/null)"
		if [ -z "$new" ]; then same=0
		elif [ "$new" != "$old" ]; then echo; trap - INT TERM HUP; return
		else
			same=$((same + 1))
			[ $same -lt 30 ] || { echo; cat "$log"; die "The router still answers and has not restarted, so the update probably did not begin." \
				"Restart the router, then run this again."; }
		fi
	done
	echo
	die "The router is not back after 6 minutes. Leave it on for 5 more, then switch it off and on." \
		"If its web page opens, it works and only the login with the key failed." \
		"If it stays away, use the rescue mode: docs/recovery.md in the repository."
}

# The router's own check, until all is well. 5 GHz may listen for radar for a minute first
check() {
	local out rc=255 i start=$SECONDS
	printf 'The router has restarted. Waiting until everything is on '
	for ((i = 0; i < 36 && SECONDS - start < 180; i++)); do
		out="$(r health 2>&1)"; rc=$?
		case $rc in 0 | 127) break ;; esac
		sleep 5; printf .
	done
	echo; echo
	[ $rc = 127 ] || printf '%s\n\n' "$out"
	case $rc in
	0) return 0 ;;
	127) echo "This system has no \"health\" command, so it is older or not this port. Check yourself whether everything works." ;;
	2) echo "Still not ready after 3 minutes. Ask again later: ssh $HOST health" ;;
	255) echo "The router restarted, but the connection does not hold. Ask again later: ssh $HOST health" ;;
	*) echo "The router restarted, but see the problems above." ;;
	esac
	return 1
}

login
check_download
[ -z "$MODE" ] || check_plain
before="$(r cat /etc/port-version 2>/dev/null)"
send
if [ -z "$MODE" ]; then install "sysupgrade -k $NEW"; else install "one-disk setup $NEW"; fi
check; result=$?
now="$(r cat /etc/port-version 2>/dev/null)"
if [ -n "$now" ] && [ "$now" = "$before" ]; then
	case "$(basename "$IMG")" in
	*"$now.bin" | *"$now ("*) echo "This image has the same version as the system before, $now." ;;
	openwrt-unofficial-rt-ac86u-*) echo "The version is still $now, so the new image was NOT installed. Run this again."; result=1 ;;
	*) echo "WARNING: the version is the same as before, $now. If the image has another one, it was NOT installed." ;;
	esac
fi
if [ -n "$MODE" ]; then
	disk="$(r one-disk 2>&1)"
	echo "$disk"
	case "$disk" in "One disk:"*) ;; *) echo "The flash was NOT joined to one disk."; result=1 ;; esac
fi
exit $result
