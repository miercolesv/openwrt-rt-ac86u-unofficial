#!/usr/bin/env bash
# The service that sets the CPU's speed and lowers it after a mistake: does it react as it should?
# Runs /etc/init.d/cpuclock on a computer, with stand-ins for the driver, the settings and the CPU test, and
# with time running 600 times faster.
#
#   tests/cpuclock-guard/run.sh
set -uo pipefail
INIT="$(cd "$(dirname "$0")/../.." && pwd)/openwrt/rootfs/etc/init.d/cpuclock"
failed=0

fresh() { # MHZ
	T="$(mktemp -d)"; export T; P="$T/sys/module/bcm4908_cpuclock/parameters"
	mkdir -p "$T"/{bin,etc,run,sys/module,sys/fs/pstore}; echo "$1" >"$T/mhz"; echo 9999 >"$T/limit"; : >"$T/log"
	sed "1d; s#=/etc/#=$T/etc/#; s#=/sys/#=$T/sys/#; s#=/var/run/#=$T/run/#; s#=/usr/sbin/#=$T/bin/#" "$INIT" >"$T/init"
	cat >"$T/bin/uci" <<-'F'
	#!/bin/sh
	[ "$1" = -q ] && shift
	case "$1" in get) cat "$T/mhz" ;; set) echo "${2#*=}" >"$T/mhz" ;; esac
	F
	# The driver appears with the clock at 1800
	cat >"$T/bin/insmod" <<-'F'
	#!/bin/sh
	d="$T/sys/module/$1/parameters"; mkdir -p "$d"; echo 1800 >"$d/mhz"; echo "driver loaded" >>"$T/log"
	if [ -e "$T/refuse" ]; then mkdir "$d/probe"; else : >"$d/probe"; fi
	F
	# Calculates wrongly above the limit
	cat >"$T/bin/cpucheck" <<-'F'
	#!/bin/sh
	[ "$(cat "$T/sys/module/bcm4908_cpuclock/parameters/mhz")" -le "$(cat "$T/limit")" ]
	F
	printf '#!/bin/sh\nshift 4; echo "$*" >>"$T/log"\n' >"$T/bin/logger"
	printf '#!/bin/sh\nexec /bin/sleep "$(echo "$1" | awk "{ print \\$1 / 600 }")"\n' >"$T/bin/sleep"
	printf '#!/bin/sh\n' >"$T/bin/sync"; chmod +x "$T"/bin/*
}
service() { PATH="$T/bin:$PATH" dash -c '. "$T/init"; "$1"' sh "$1" 2>/dev/null; }
clock() { cat "$P/mhz" 2>/dev/null || echo "no driver"; }
note() { cat "$T/etc/cpuclock.lowered" 2>/dev/null; }
# shellcheck disable=SC2053 # "wanted" is a pattern
is() { # name, value, wanted
	if [[ "$2" == $3 ]]; then echo "ok    $1"; else echo "WRONG $1: \"$2\" instead of \"$3\""; failed=1; fi
}
end() { service stop; pkill -f "$T/" 2>/dev/null; rm -rf "$T"; }

fresh 1800; service start; is "1800: the driver is not even loaded" "$(clock)" "no driver"; end

fresh 2000; service start; is "2000 is set" "$(clock)" 2000
is "remembered as being tried" "$(cat "$T/etc/cpuclock.trying")" 2000
/bin/sleep 1.3; is "no longer after 10 minutes" "$(cat "$T/etc/cpuclock.trying" 2>/dev/null)" ""
is "setting unchanged" "$(cat "$T/mhz")" 2000; is "nothing noted" "$(note)" ""; end

fresh 2000; echo 1950 >"$T/limit"; service start; /bin/sleep 0.5
is "wrong result after a minute: 50 MHz slower at once" "$(clock)" 1950; is "and at the next start" "$(cat "$T/mhz")" 1950
is "noted for \"health\"" "$(note)" "1950 2000 MHz gave a wrong result, 20*"; end

fresh 2000; echo 1900 >"$T/limit"; service start; /bin/sleep 0.8; is "still wrong: another step down" "$(clock) $(cat "$T/mhz")" "1900 1900"; end

fresh 2000; echo 2000 >"$T/etc/cpuclock.trying"; service start
is "froze in the first 10 minutes: slower" "$(clock) $(cat "$T/mhz")" "1950 1950"; is "noted" "$(note)" "1950 2000 MHz stopped within 10 minutes, 20*"; end

fresh 2000; touch "$T/sys/fs/pstore/dmesg-ramoops-0"; service start
is "crashed: slower" "$(clock) $(cat "$T/mhz")" "1950 1950"; is "noted" "$(note)" "1950 2000 MHz ended in a crash, 20*"; end

fresh 1850; echo 1850 >"$T/etc/cpuclock.trying"; service start; is "last step ends at 1800, driver not loaded" "$(clock) $(cat "$T/mhz")" "no driver 1800"; end

fresh 2000; service start; service stop; service start; is "clean restart in the first 10 minutes: not lowered" "$(clock) $(cat "$T/mhz")" "2000 2000"; end

fresh 2000; echo "1950 2000 MHz gave a wrong result, 2026-01-01" >"$T/etc/cpuclock.lowered"; service restart; is "restart by hand clears the note" "$(note)" ""; end

fresh 1900; service start; /bin/sleep 0.7; echo 1950 >"$T/mhz"; service restart; /bin/sleep 0.6
is "next step after 7 minutes: watched for its own 10 minutes" "$(cat "$T/etc/cpuclock.trying" 2>/dev/null)" 1950
/bin/sleep 0.8; is "and not longer" "$(cat "$T/etc/cpuclock.trying" 2>/dev/null)" ""; end

fresh 2000; service start; echo 1800 >"$T/mhz"; service restart; is "back to 1800 at once" "$(clock)" 1800; end

fresh 2000; touch "$T/refuse"; service start
is "driver's experiments fail: stays at 1800" "$(clock)" 1800; is "not taken for a freeze later" "$(cat "$T/etc/cpuclock.trying" 2>/dev/null)" ""; end

# What was saved is not what runs, when somebody forgets the restart
fresh 1900; echo 1850 >"$T/limit"; service start; echo 2100 >"$T/mhz"; /bin/sleep 0.5
is "higher speed saved without a restart: a mistake never makes it faster" "$(clock) $(cat "$T/mhz")" "1850 1850"; end

fresh 2100; service start; echo 1800 >"$T/mhz"; /bin/sleep 0.3; echo 1950 >"$T/limit"; /bin/sleep 6.3
is "1800 saved without a restart: still watched" "$(clock) $(cat "$T/mhz")" "1800 1800"; end

fresh 1825; echo 1810 >"$T/limit"; service start; /bin/sleep 0.5; is "never below 1800, which the driver refuses" "$(clock) $(cat "$T/mhz")" "1800 1800"; end

fresh 2000; sed -i 's#^\techo "$1" > "$P/mhz"$#\techo 1925 > "$P/mhz"; return 1#' "$T/init"; grep -q 'echo 1925' "$T/init" || failed=1; service start
is "driver gets only part of the way: back to 1800" "$(clock)" 1800; end

[ $failed = 0 ] && echo "ALL CORRECT" || echo "SOMETHING IS WRONG"
exit $failed
