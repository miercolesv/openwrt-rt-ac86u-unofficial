#!/usr/bin/env bash
# tools/backup.sh against a stand-in for a router with ASUS firmware.
#
#   tests/backup/run.sh          prints a line per case, ends with an error if one is wrong
#   tests/backup/run.sh -v       shows the whole output
#
# BASH_TO_TEST=/path/to/bash runs the script with another bash, for example the 3.2 of macOS.
set -uo pipefail
SCRIPT="${SCRIPT:-$(cd "$(dirname "$0")/../.." && pwd)/tools/backup.sh}"
BASH_TO_TEST="${BASH_TO_TEST:-$(command -v bash)}"
V="${1:-}"; failed=0
ALL="$(mktemp -d)"; trap 'rm -rf "$ALL"' EXIT

fresh() { # name of the case
	name="$1"; wrong=""; T="$ALL/case"; export T; rm -rf "$T"
	mkdir -p "$T"/{bin,dev,tmp,Downloads}
	unset DENY SHORT BUSY NOSUM LOST FULL FREE
	# Names as the ASUS firmware has them, sizes made small
	cat >"$T/mtd" <<-'F'
	dev:    size   erasesize  name
	mtd0: 00040000 00020000 "rootfs"
	mtd1: 00020000 00020000 "nvram"
	mtd2: 00060000 00020000 "data"
	mtd3: 00020000 00020000 "misc 1"
	F
	local i
	for i in 0:262144 1:131072 2:393216 3:131072; do head -c ${i#*:} /dev/urandom >"$T/dev/mtd${i%%:*}"; done
	# The script alone in the Downloads folder, and only these programs on the computer
	cp "$SCRIPT" "$T/Downloads/backup.sh"
	for i in awk cat chmod cut date dd grep head ls md5sum mkdir mktemp rm sed sh touch tr wc; do
		printf '#!/bin/sh\nPATH="%s" exec %s "$@"\n' "$PATH" $i >"$T/bin/$i"
	done
	printf '#!/bin/sh\nPATH="%s"\n' "$PATH" >"$T/bin/ssh"	# the router has all programs
	cat >>"$T/bin/ssh" <<'F'
echo "$*" >>"$T/calls"
all="$*"; c="${all#*admin@router }"
case "$*" in
*"-O exit"*) rm -f "$T/master"; exit 0 ;;
*ControlMaster=yes*) [ -z "$DENY" ] || { echo "Permission denied (publickey,password)." >&2; exit 255; }; touch "$T/master"; exit 0 ;;
esac
[ -e "$T/master" ] || { echo "Connection closed" >&2; exit 255; }
case "$*" in *BatchMode=yes*) ;; *) echo "asks for the password again" >>"$T/asked" ;; esac
# The router goes away while it sends the second partition
case "$LOST$c" in 1*mtd1*) rm "$T/master"; head -c 1000 "$T/dev/mtd1"; exit 255 ;; esac
[ -z "$NOSUM" ] || case "$c" in *md5sum*) echo "sh: md5sum: not found" >&2; exit 127 ;; esac
[ -z "$FULL" ] || case "$c" in *mtd2*) head -c 1000 "$T/dev/mtd2"; exit 1 ;; esac
sh -c "$(echo "$c" | sed "s#/proc/mtd#$T/mtd#; s#/dev/mtd#$T/dev/mtd#")"; e=$?
# "always": changes with every read. "once": only after the first
case "$BUSY" in always) date +%N >>"$T/dev/new"; head -c 262144 /dev/urandom >"$T/dev/mtd0" ;;
once) case "$c" in *mtd2*) [ -e "$T/changed" ] || { touch "$T/changed"; head -c 393216 /dev/urandom >"$T/dev/mtd2"; } ;; esac ;; esac
exit $e
F
	# The name of the disk has a space, as network drives can have
	cat >"$T/bin/df" <<'F'
#!/bin/sh
f="${FREE:-9999999}"; [ -z "$FULL" ] || [ ! -e "$(ls -d "$T"/Downloads/backup/*/mtd2-data.bin 2>/dev/null)" ] || f=0
echo "Filesystem 1024-blocks Used Available Capacity Mounted on"; echo "//nas/My Disk 99999999 5 $f 12% /Volumes/My Disk"
F
	chmod +x "$T"/bin/*
}
run() { # arguments
	out="$(cd "$T/Downloads" && PATH="$T/bin" TMPDIR="$T/tmp" "$BASH_TO_TEST" backup.sh "$@" 2>&1)"; code=$?
	copy="$(echo "$T"/Downloads/backup/*)"
}
is() { [ "$2" = "$3" ] || wrong="$wrong; $1: \"$2\" instead of \"$3\""; }
says() { grep -qF -- "$1" <<<"$out" || wrong="$wrong; does not say \"$1\""; }
silent() { ! grep -qF -- "$1" <<<"$out" || wrong="$wrong; says \"$1\""; }
same() { # partition numbers whose copy must be equal
	local i
	for i; do cmp -s "$T/dev/mtd$i" "$copy"/mtd"$i"-*.bin || wrong="$wrong; the copy of mtd$i is wrong"; done
}
SAFE="nvram and data are verified"
end() {
	is "files left behind" "$(ls -A "$T/tmp")" ""
	is "connection left open" "$(ls "$T/master" 2>/dev/null)" ""
	is "password asked for again" "$(cat "$T/asked" 2>/dev/null)" ""
	[ $code = 0 ] || silent "$SAFE"
	if [ -z "$wrong" ]; then echo "ok    $name"; else echo "WRONG $name${wrong#;}"; echo "$out"; failed=1; fi
	[ "$V" != -v ] || echo "$out"
}

fresh "all well"; run admin@router; is "exit code" $code 0; says "$SAFE"; silent "Not verified"; same 0 1 2 3; is "partitions read once" "$(grep -c "bytes, verified" <<<"$out")" 4
is "only for the owner" "$(stat -c %a "$copy" "$copy/mtd2-data.bin" "$copy/../../backup" | tr '\n' ' ')" "700 600 700 "
[ -f "$copy/mtd3-misc_1.bin" ] || wrong="$wrong; name with a space"; cmp -s "$T/mtd" "$copy/proc-mtd.txt" || wrong="$wrong; no list of partitions"; end

fresh "macOS: md5 instead of md5sum"; rm "$T/bin/md5sum"; printf '#!/bin/sh\nPATH="%s"; [ "$1" = -q ] && md5sum <"$2" | cut -c1-32\n' "$PATH" >"$T/bin/md5"; chmod +x "$T/bin/md5"
run admin@router; is "exit code" $code 0; says "$SAFE"; same 0 1 2 3; end

fresh "no program for checksums on the computer"; rm "$T/bin/md5sum"; run admin@router; is "exit code" $code 1; says "neither md5sum nor md5"; end
fresh "no program for checksums on the router"; export NOSUM=1; run admin@router; is "exit code" $code 1; says "COULD NOT BE COMPARED"; says "NOT SAFE"; end
fresh "data cannot be read to the end"; truncate -s 262144 "$T/dev/mtd2"; run admin@router; is "exit code" $code 1; says "INCOMPLETE: 262144 of 393216"; says 'the copy of "data" is not good'; same 0 1 3; end
fresh "nvram cannot be read to the end"; truncate -s 1000 "$T/dev/mtd1"; run admin@router; is "exit code" $code 1; says 'the copy of "nvram" is not good'; end
fresh "two partitions called data, one unreadable"; echo 'mtd4: 00020000 00020000 "data"' >>"$T/mtd"; run admin@router; is "exit code" $code 1; says 'the copy of "data" is not good'; end
fresh "the system changes while it is read"; export BUSY=always; run admin@router; is "exit code" $code 0; says "CHANGED WHILE READING"; says "Not verified: rootfs "; says "$SAFE"; same 1 2 3; end
fresh "data changes once"; export BUSY=once; run admin@router; is "exit code" $code 0; says "CHANGED WHILE READING"; says "$SAFE"; silent "Not verified"; same 0 1 2 3; end
fresh "no partition called data"; sed -i '/"data"/d' "$T/mtd"; run admin@router; is "exit code" $code 1; says 'WARNING: there is no partition called "data"'; says 'no partition called "data", so'; same 0 1 3; end
fresh "no partition called nvram"; sed -i 's/"nvram"/"cferom"/' "$T/mtd"; run admin@router; is "exit code" $code 1; says 'no partition called "nvram", so'; end
fresh "no partitions at all"; : >"$T/mtd"; run admin@router; is "exit code" $code 1; says "list of partitions is empty"; end
fresh "login fails"; export DENY=1; run admin@router; is "exit code" $code 1; says "Permission denied"; says "Cannot log in to admin@router"; is "folder made" "$(ls "$T/Downloads")" "backup.sh"; end
fresh "too little room"; export FREE=5000; run admin@router; is "exit code" $code 1; says "Not enough room: only 4 MB"; silent verified; end
fresh "disk fills up on the way"; export FULL=1; run admin@router; is "exit code" $code 1; says "disk of this computer is full"; end
fresh "connection lost on the way"; export LOST=1; run admin@router; is "exit code" $code 1; says "connection to the router was lost"; silent "misc_1"; end
fresh "a second backup keeps the first"; mkdir -p "$T/Downloads/backup/old"; echo x >"$T/Downloads/backup/old/a"; run admin@router; is "exit code" $code 0; is "old one" "$(cat "$T/Downloads/backup/old/a")" x; end
fresh "no address: explains itself"; run; is "exit code" $code 1; says "bash backup.sh admin@192.168.50.1"; is "calls" "$(cat "$T/calls" 2>/dev/null)" ""; end
fresh "an option instead of an address"; run --help; is "exit code" $code 1; says "bash backup.sh admin@192.168.50.1"; is "calls" "$(cat "$T/calls" 2>/dev/null)" ""; end

[ $failed = 0 ] && echo "ALL CORRECT" || echo "SOMETHING IS WRONG"
exit $failed
