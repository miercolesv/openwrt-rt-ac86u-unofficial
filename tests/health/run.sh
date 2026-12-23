#!/usr/bin/env bash
# The router's "health" command on a simulated router in different states.
#
#   tests/health/run.sh          prints a line per case, ends with an error if one is wrong
#   tests/health/run.sh -v       shows the whole output
set -uo pipefail
HEALTH="$(cd "$(dirname "$0")/../.." && pwd)/openwrt/rootfs/usr/sbin/health"
T="$(mktemp -d)"; trap 'rm -rf "$T"' EXIT; export T; R="$T/root"; B="$T/bin"; failed=0
mkdir -p "$B" "$R"/{proc,dev,root/crash,etc,overlay,sys/module/bcm4908_cpuclock/parameters,sys/class/thermal/thermal_zone0}

good() { # everything as it should be
	rm -f "$R"/root/crash/* "$R/etc/cpuclock.lowered"
	echo "180000.12 1" >"$R/proc/uptime"; echo v1.2.3 >"$R/etc/port-version"
	echo 1999 >"$R/sys/module/bcm4908_cpuclock/parameters/mhz"; echo 71500 >"$R/sys/class/thermal/thermal_zone0/temp"
	printf 'MemTotal:  502572 kB\nMemAvailable:   407788 kB\n' >"$R/proc/meminfo"
	printf 'mtd0: 1 2 "cferom"\nmtd1: 05f00000 00020000 "backup"\nmtd2: 05700000 00020000 "storage"\n' >"$R/proc/mtd"
	echo '/dev/ubi1_0 /overlay ubifs rw,noatime 0 0' >"$R/proc/mounts"; ln -sfn 2 "$R/overlay/.fs_state"
	printf 'xx\0\0\1\2cferam.012\0\0vmlinux.lz' >"$R/dev/mtd1"
	echo ENABLED >"$T/state0"; echo ENABLED >"$T/state1"
	# This line of every start contains the word "Oops"
	echo '[    0.893201] pstore_zone: registered pstore_blk as backend for kmsg(Oops,panic_write)' >"$T/dmesg"
	cat >"$T/uci" <<-U
	system.cpuclock.mhz=2000
	wireless.radio0=wifi-device
	wireless.radio0.band=2g
	wireless.default_radio0=wifi-iface
	wireless.default_radio0.device=radio0
	wireless.radio1=wifi-device
	wireless.radio1.band=5g
	wireless.@wifi-iface[1]=wifi-iface
	wireless.@wifi-iface[1].device=radio1
	U
}
cat >"$B/uci" <<'F'
#!/bin/sh
[ "$1" = -q ] && shift
case "$1" in
get) awk -v k="$2=" 'index($0, k) == 1 { print substr($0, length(k) + 1); f = 1 } END { exit !f }' "$T/uci" ;;
show) grep "^$2\." "$T/uci" ;;
esac
F
cat >"$B/ubus" <<'F'
#!/bin/sh
case "$2" in hostapd.phy0-ap0) s=0 ;; hostapd.phy1-ap0) s=1 ;; *) exit 4 ;; esac
printf '{\n\t"status": "%s",\n\t"bssid": "xx"\n}\n' "$(cat "$T/state$s")"
F
cat >"$B/iw" <<'F'
#!/bin/sh
case "$*" in *info) printf '\tchannel 100 (5500 MHz), width: 80 MHz, center1: 5530 MHz\n' ;; *) printf 'Station a\n\tx\nStation b\n' ;; esac
F
printf '#!/bin/sh\ncat "$T/dmesg"\n' >"$B/dmesg"
printf '#!/bin/sh\necho Filesystem; echo "/dev/ubi1_0 166868 60 161972 0%% /overlay"\n' >"$B/df"
# The router's versions of the other programs
for c in sed grep tr dd cut sort tail head wc ls cat readlink; do printf '#!/bin/sh\nexec busybox %s "$@"\n' $c >"$B/$c"; done
chmod +x "$B"/*

expect() { # exit code, text that must be there, name
	local out code
	out="$(PATH="$B:$PATH" SYS="$R" dash "$HEALTH" 2>&1)"; code=$?
	if [ $code = "$1" ] && grep -qF -- "$2" <<<"$out"; then echo "ok    $3"
	else echo "WRONG $3 (ended with $code)"; echo "$out"; failed=1; fi
	[ "${V:-}" != 1 ] || echo "$out"
}
[ "${1:-}" != -v ] || V=1

good; expect 0 "All good." "all well"
good; expect 0 "5 GHz on, channel 100, 80 MHz, 2 device(s)" "names the channel"
good; expect 0 "CPU at 1999 MHz" "1 MHz off is no error"
good; sed -i 's/^system.cpuclock.mhz=.*/system.cpuclock.mhz=1800/' "$T/uci"; rm -r "$R/sys/module/bcm4908_cpuclock"; expect 0 "CPU at 1800 MHz" "normal clock, driver not loaded"
mkdir -p "$R/sys/module/bcm4908_cpuclock/parameters"
good; echo 'wireless.default_radio0.disabled=1' >>"$T/uci"; echo "" >"$T/state0"; expect 0 "2.4 GHz is switched off in the settings" "one band switched off on purpose"
good; echo 'wireless.radio1.disabled=1' >>"$T/uci"; echo "" >"$T/state1"; expect 0 "5 GHz is switched off in the settings" "radio switched off on purpose"
good; echo "" >"$T/state1"; expect 1 "5 GHz is not on (no answer)" "5 GHz missing"
good; echo "70.1 1" >"$R/proc/uptime"; echo HT_SCAN >"$T/state1"; expect 2 "listens for radar" "still listening for radar"
good; echo "70.1 1" >"$R/proc/uptime"; echo 1800 >"$R/sys/module/bcm4908_cpuclock/parameters/mhz"; ln -sfn 1 "$R/overlay/.fs_state"; expect 2 "Not ready yet" "a minute after the start"
good; echo '[ 99.1] brcmfmac: brcmf_fw_crashed: Firmware has halted or crashed' >>"$T/dmesg"; expect 1 "halted or crashed" "a radio's firmware stopped"
good; echo '[ 99.1] Internal error: Oops: 0000000096000004 [#1] SMP' >>"$T/dmesg"; expect 1 "Internal error" "kernel error"
good; echo x >"$R/root/crash/20261223-dmesg"; expect 0 "1 crash record(s) in /root/crash, the newest: 20261223-dmesg" "old crash record"
good; echo 1800 >"$R/sys/module/bcm4908_cpuclock/parameters/mhz"; expect 1 "CPU at 1800 MHz, not 2000 as set" "clock not reached"
good; echo "2000 2050 MHz gave a wrong result, 2026-12-24" >"$R/etc/cpuclock.lowered"; expect 1 "because 2050 MHz gave a wrong result, 2026-12-24" "clock lowered by the guard"
good; echo "1950 2000 MHz gave a wrong result, 2026-12-24" >"$R/etc/cpuclock.lowered"; expect 0 "All good." "another speed was set since"
good; echo 99000 >"$R/sys/class/thermal/thermal_zone0/temp"; expect 1 "99 C is hot" "too hot"
good; : >"$R/proc/mounts"; expect 1 "in memory only" "disk not mounted"
good; ln -sfn 1 "$R/overlay/.fs_state"; expect 1 "did not finish" "start never finished"
good; echo empty >"$R/dev/mtd1"; expect 1 "no spare copy" "no spare rescue mode"
good; echo DFS >"$T/state1"; expect 2 "listens for radar" "channel changed long after the start"
good; echo DISABLED >"$T/state1"; expect 1 "5 GHz is not on (DISABLED)" "5 GHz failed"
good; echo 'wireless.@wifi-iface[1].mode=sta' >>"$T/uci"; echo "" >"$T/state1"; expect 0 "5 GHz is not an access point" "radio used as a client"
good; echo 'wireless.@wifi-iface[1].ifname=wlan5' >>"$T/uci"; sed -i 's/hostapd.phy1-ap0/hostapd.wlan5/' "$B/ubus"; expect 0 "5 GHz on" "network with a name of its own"; sed -i 's/hostapd.wlan5/hostapd.phy1-ap0/' "$B/ubus"
good; printf 'wireless.guest=wifi-iface\nwireless.guest.device=radio0\nwireless.guest.mode=ap\n' >>"$T/uci"; expect 0 "in the first of 2 networks" "two networks on a band"
good; echo '[ 9.1] usb 1-1: Device not responding to setup address.' >>"$T/dmesg"; echo '[ 9.2] app DEBUG: hello' >>"$T/dmesg"; expect 0 "All good." "messages that have nothing to do with it"
good; echo '[ 9.1] WARNING: from 02:00:00:aa:bb:cc at 192.168.1.23' >>"$T/dmesg"; expect 1 "from (address) at (address)" "no addresses in the output"
good; sed -i 's/^system.cpuclock.mhz=.*/system.cpuclock.mhz=1800/' "$T/uci"; expect 1 "faster than the 1800 set" "clock faster than set"
good; rm "$R/sys/class/thermal/thermal_zone0/temp"; expect 0 "temperature unknown" "no sensor"
[ $failed = 0 ] && echo "ALL CORRECT" || echo "SOMETHING IS WRONG"
exit $failed
