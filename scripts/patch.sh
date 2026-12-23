#!/usr/bin/env bash
# Work on openwrt/patches in a checkout of its own, away from the build folder:
#
#   scripts/patch.sh start OPENWRT DIR [LAST]        make DIR with the patches applied, up to number LAST
#   scripts/patch.sh save DIR FILE.patch "SUBJECT"   write what was changed in DIR since then to
#                                                    openwrt/patches/FILE.patch. Reads the description
#                                                    from standard input
#
# OPENWRT is any clone of OpenWrt that has the right commit, for example ~/openwrt-rt-ac86u.
#
# To change patch 0044: start with LAST = 0043, "git -C DIR apply" it, edit, save it under the same name.
# Then start once more without LAST, to see that the later ones still apply. Patches that this port adds
# inside packages (mac80211, hostapd) are only tested by a build.
set -euo pipefail
R="$(cd "$(dirname "$0")/.." && pwd)"
usage() { sed -n '2,13p' "$0" | sed 's/^# \{0,1\}//'; exit 1; }
g() { git -C "$D" -c user.name=builder -c user.email=builder@localhost "$@"; }
case "${1:-}" in
start)
	[ $# -ge 3 ] || usage
	D="$3"; last="${4:-9999}"
	commit="$(sed -n 's/^OPENWRT_COMMIT="\([0-9a-f]*\)".*/\1/p' "$R/scripts/build.sh")"
	git -C "$2" worktree add -q --detach "$(realpath -m "$D")" "$commit"
	n=0; num=none
	for p in "$R"/openwrt/patches/*.patch; do
		this="$(basename "$p" | cut -c1-4)"
		[ $((10#$this)) -le $((10#$last)) ] || break
		g apply "$p" || { echo "$(basename "$p") does not apply" >&2; exit 1; }
		n=$((n + 1)); num="$this"
	done
	g add -A; g commit -q --no-verify -m "patches up to $num"
	echo "$n patches applied in $D"
	;;
save)
	[ $# -eq 4 ] || usage
	D="$2"; out="$R/openwrt/patches/$(basename "$3")"
	g add -A
	! g diff --cached --quiet || { echo "Nothing was changed in $D" >&2; exit 1; }
	{ printf 'From: rt-ac86u-openwrt <builder@localhost>\nSubject: [PATCH] %s\n\n' "$4"; cat; printf '\n---\n'; g diff --cached; } >"$out.new"
	mv "$out.new" "$out"
	g diff --cached --stat; echo "Written: openwrt/patches/$(basename "$out")"
	;;
*) usage ;;
esac
