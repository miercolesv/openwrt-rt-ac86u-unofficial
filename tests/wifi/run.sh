#!/usr/bin/env bash
# What sets up 160 MHz on a new router, and what tells the firewall about a radio that starts late.
#
#   tests/wifi/run.sh            prints a line per case, ends with an error if one is wrong
set -uo pipefail
R="$(cd "$(dirname "$0")/../.." && pwd)/openwrt/rootfs"
PREINIT="$R/lib/preinit/82_wifi160"; WIFI160="$R/etc/hotplug.d/ieee80211/20-wifi160"; OFFLOAD="$R/etc/hotplug.d/net/60-wifi-offload"
T="$(mktemp -d)"; trap 'rm -rf "$T"' EXIT; export T SYS="$T/root"; failed=0
FW="$SYS/lib/firmware/brcm/brcmfmac4366c-pcie.asus,rt-ac86u-pci1.bin"; MODULES="$SYS/etc/modules.conf"
mkdir -p "$T/bin" "$SYS/etc" "$(dirname "$FW")"
check() { if eval "$2"; then echo "ok      $1"; else echo "WRONG   $1"; failed=1; fi; }
tool() { printf '#!/bin/sh\n%s\n' "$2" >"$T/bin/$1"; chmod +x "$T/bin/$1"; }
export PATH="$T/bin:$PATH"

# At the start: the regulatory table for the driver
start() { (boot_hook_add() { "$2"; }; . "$PREINIT"); }
line='options brcmfmac regtable=-,E0/946'
printf '# no newline at the end' >"$MODULES"
start; check "no firmware for 160 MHz: no table" "! grep -q regtable $MODULES"
echo x >"$FW"
start; start; check "the table is named once, on a line of its own" "[ \$(grep -cx '$line' $MODULES) = 1 ]"
echo 'options brcmfmac regtable=-,E0/1' >"$MODULES"
start; check "a table chosen by hand stays" "! grep -q 946 $MODULES"

# A new or reset router: the settings of 5 GHz
cat >"$T/bin/uci" <<'F'
#!/bin/sh
[ "$1" = -q ] && shift
case "$1" in
get) awk -v k="$2=" 'index($0, k) == 1 { print substr($0, length(k) + 1); f = 1 } END { exit !f }' "$T/uci" ;;
batch) while read -r what line; do
	[ "$what" = set ] || continue
	grep -v "^${line%%=*}=" "$T/uci" >"$T/uci.new"; echo "$line" >>"$T/uci.new"; mv "$T/uci.new" "$T/uci"
done ;;
esac
F
chmod +x "$T/bin/uci"
fresh() { printf '%s\n' wireless.radio1.band=5g wireless.radio1.channel=36 wireless.radio1.htmode=VHT80 wireless.default_radio1.disabled=1 "$@" >"$T/uci"; cp "$T/uci" "$T/before"; }
detect() { ACTION=add sh "$WIFI160"; }
fresh; detect; check "new router: 160 MHz at 12 dBm, still off" \
	"grep -q VHT160 $T/uci && grep -q txpower=12 $T/uci && grep -q channel=36 $T/uci && grep -q disabled=1 $T/uci"
for own in wireless.radio1.country=DE wireless.radio1.txpower=20; do
	fresh $own; detect; check "own setting $own: nothing changes" "cmp -s $T/uci $T/before"
done
fresh; sed -i 's/disabled=1/disabled=0/' "$T/uci"; cp "$T/uci" "$T/before"
detect; check "5 GHz is on already: nothing changes" "cmp -s $T/uci $T/before"
rm "$FW"; fresh; detect; check "no firmware for 160 MHz: nothing changes" "cmp -s $T/uci $T/before"

# A radio that joins the bridge late, after the radar check
tool uci 'echo 1'; tool logger :; tool fw4 'echo "$*" >>"$T/reloads"'; tool nft 'echo "devices = { \"lan1\", \"$LIST\" }"'
tool sleep 'n=$(cat "$T/n"); echo $((n + 1)) >"$T/n"; [ "$n" != 30 ] || mkdir "$SYS/sys/class/net/phy1-ap0/brport"'
printf '. "$1"; wait\n' >"$T/hot"
hot() { # interface, what the firewall lists
	rm -rf "$SYS/sys/class/net/phy1-ap0"; mkdir -p "$SYS/sys/class/net/phy1-ap0"; echo 0 >"$T/n"; : >"$T/reloads"
	ACTION=add INTERFACE="$1" LIST="$2" timeout 30 sh "$T/hot" "$OFFLOAD"
}
hot phy1-ap0 phy0-ap0; check "not listed: one reload, only once it is in the bridge" "[ \"\$(cat $T/reloads)\" = '-q reload' ] && [ \$(cat $T/n) = 31 ]"
hot phy1-ap0 phy1-ap0; check "listed already: no reload" "[ ! -s $T/reloads ] && [ \$(cat $T/n) = 31 ]"
hot lan1 phy0-ap0; check "other ports are left alone" "[ ! -s $T/reloads ] && [ \$(cat $T/n) = 0 ]"
exit $failed
