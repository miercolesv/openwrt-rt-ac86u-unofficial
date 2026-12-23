#!/usr/bin/env bash
# tools/update.sh against a stand-in for the router. Waiting takes a hundredth of the time.
#
#   tests/update/run.sh          prints a line per case, ends with an error if one is wrong
#   tests/update/run.sh -v       shows the whole output
#
# BASH_TO_TEST=/path/to/bash runs the script with another bash, for example the 3.2 of macOS.
set -uo pipefail
REPO="$(cd "$(dirname "$0")/../.." && pwd)"
SCRIPT="${SCRIPT:-$REPO/tools/update.sh}"
BASH_TO_TEST="${BASH_TO_TEST:-$(command -v bash)}"
V="${1:-}"; failed=0
ALL="$(mktemp -d)"; trap 'rm -rf "$ALL"' EXIT

fresh() { # name of the case
	name="$1"; wrong=""; T="$ALL/case"; export T; rm -rf "$T"
	mkdir -p "$T"/{bin,tmp,Downloads}
	unset LOGIN DAMAGED NOCOPY REFUSE LOST DEAD NOSTART MUTE ENDS SICK NOHEALTH OLDPORT NOTJOINED SAMEVERSION HOST
	export WANT_HOST=root@192.168.1.1 AFTER=2
	cp "$SCRIPT" "$T/Downloads/update.sh"
	head -c 300000 /dev/urandom >"$T/Downloads/new.bin"
	echo 1 >"$T/boot"; echo 0 >"$T/away"; echo plain >"$T/layout"; echo v1 >"$T/version"; : >"$T/did"
	cat >"$T/bin/ssh" <<'F'
#!/usr/bin/env bash
case " $* " in *" -o BatchMode=yes "*) ;; *) echo "not BatchMode" >>"$T/errors" ;; esac
case " $* " in *" $WANT_HOST "*) ;; *) echo "other address: $*" >>"$T/errors" ;; esac
all="$*"; c="${all#*"$WANT_HOST" }"
[ -z "${LOGIN:-}" ] || { echo "$LOGIN" >&2; exit 255; }
# Away while it installs
a="$(cat "$T/away")"
if [ "$a" -gt 0 ]; then [ -n "${DEAD:-}" ] || echo $((a - 1)) >"$T/away"; exit 255; fi

begin() {
	[ -z "${REFUSE:-}" ] || { echo "Image check failed."; exit 1; }
	[ -z "${ENDS:-}" ] || exit 0
	if [ -z "${NOSTART:-}" ]; then
		echo 3 >"$T/away"; echo $(($(cat "$T/boot") + 1)) >"$T/boot"; echo 0 >"$T/asked"
		[ -n "${SAMEVERSION:-}" ] || echo v2 >"$T/version"
	fi
	[ -z "${LOST:-}" ] || exit 255
	[ -n "${MUTE:-}" ] || echo "Commencing upgrade. Closing all shell sessions."
	# It goes silent, as the router does
	echo $$ >>"$T/silent"; exec /bin/sleep 1000
}
case "$c" in
true) ;;
"cat /proc/sys/kernel/random/boot_id") cat "$T/boot" ;;
"cat /etc/port-version") cat "$T/version" ;;
"cat > /tmp/update.bin") [ -z "${NOCOPY:-}" ] || exit 1; cat >"$T/copy"; [ -z "${DAMAGED:-}" ] || echo x >>"$T/copy" ;;
"sha256sum /tmp/update.bin") sha256sum <"$T/copy" | sed 's#-$#/tmp/update.bin#' ;;
"rm -f /tmp/update.bin") echo "removed" >>"$T/did" ;;
"sysupgrade -k /tmp/update.bin") echo sysupgrade >>"$T/did"; begin ;;
"one-disk setup /tmp/update.bin") echo setup >>"$T/did"; [ -n "${NOTJOINED:-}" ] || echo one >"$T/layout"; begin ;;
one-disk) [ -z "${OLDPORT:-}" ] || { echo "ash: one-disk: not found" >&2; exit 127; }
	if [ "$(cat "$T/layout")" = one ]; then echo "One disk:"; else echo "Not set up: the disk is the rest of the firmware slot."; fi ;;
health) n="$(cat "$T/asked" 2>/dev/null || echo 99)"; echo $((n + 1)) >"$T/asked"
	[ -z "${NOHEALTH:-}" ] || { echo "ash: health: not found" >&2; exit 127; }
	[ -z "${SICK:-}" ] || { echo "  BAD   5 GHz is not on"; echo "1 problem(s) found."; exit "$SICK"; }
	[ "$n" -ge "$AFTER" ] || { echo "Not ready yet."; exit 2; }
	echo "  ok    5 GHz on"; echo "All good." ;;
*) echo "unknown command: $c" >>"$T/errors"; exit 127 ;;
esac
F
	printf '#!/bin/sh\nexec /bin/sleep "$(awk "BEGIN { print $1 / 100 }")"\n' >"$T/bin/sleep"
	chmod +x "$T"/bin/*
}
run() { # arguments
	out="$(cd "$T/Downloads" && PATH="$T/bin:$PATH" TMPDIR="$T/tmp" timeout 100 "$BASH_TO_TEST" update.sh "$@" 2>&1)"; code=$?
}
is() { [ "$2" = "$3" ] || wrong="$wrong; $1: \"$2\" instead of \"$3\""; }
says() { grep -qF -- "$1" <<<"$out" || wrong="$wrong; does not say \"$1\""; }
silent() { ! grep -qiF -- "$1" <<<"$out" || wrong="$wrong; says \"$1\""; }
did() { is "done on the router" "$(tr '\n' ' ' <"$T/did")" "$1"; }
end() {
	local p
	is "stand-in" "$(cat "$T/errors" 2>/dev/null)" ""
	is "files left behind" "$(ls -A "$T/tmp")" ""
	for p in $(cat "$T/silent" 2>/dev/null); do
		! kill "$p" 2>/dev/null || wrong="$wrong; the silent connection was left open"
	done
	# Whatever may have started an update must not be called harmless
	case "$(cat "$T/did")" in *sysupgrade* | *setup*) silent "nothing was changed"; [ -n "${REFUSE:-}" ] || silent "nothing was installed" ;; esac
	if [ -z "$wrong" ]; then echo "ok    $name"; else echo "WRONG $name${wrong#;}"; echo "$out"; failed=1; fi
	[ "$V" != -v ] || echo "$out"
}

fresh "update"; run new.bin; is "exit code" $code 0; says "All good."; silent "Not ready yet."; silent "same as before"; cmp -s "$T/Downloads/new.bin" "$T/copy" || wrong="$wrong; other image"; did "sysupgrade "; end
fresh "full storage"; run new.bin --full-storage; is "exit code" $code 0; says "All good."; says "One disk:"; did "setup "; end
fresh "another address"; export HOST=admin@10.0.0.1 WANT_HOST=admin@10.0.0.1; run new.bin; is "exit code" $code 0; did "sysupgrade "; end

# Before anything is changed
fresh "no key on the router"; export LOGIN="root@192.168.1.1: Permission denied (publickey,password)."; run new.bin; is "exit code" $code 1; did ""
says "[ -f ~/.ssh/id_ed25519 ] || ssh-keygen -t ed25519 -N '' -f ~/.ssh/id_ed25519"
says "ssh root@192.168.1.1 'cat >> /etc/dropbear/authorized_keys && chmod 600 /etc/dropbear/authorized_keys' < ~/.ssh/id_ed25519.pub"; end
fresh "router with a new identity"; export LOGIN="@ WARNING: REMOTE HOST IDENTIFICATION HAS CHANGED! @ Host key verification failed."; run new.bin; is "exit code" $code 1; says "ssh-keygen -R 192.168.1.1"; silent authorized_keys; did ""; end
fresh "router never seen before"; export LOGIN="Host key verification failed."; run new.bin; is "exit code" $code 1; says "  ssh root@192.168.1.1"; silent "ssh-keygen"; did ""; end
fresh "no router"; export LOGIN="ssh: connect to host 192.168.1.1 port 22: No route to host"; run new.bin; is "exit code" $code 1; says "No route to host"; silent authorized_keys; did ""; end
fresh "no image"; run nothing.bin; is "exit code" $code 1; says "Image not found"; did ""; end
fresh "unknown option"; run new.bin --one-disk; is "exit code" $code 1; says "--full-storage"; did ""; end
fresh "SHA256SUMS fits"; (cd "$T/Downloads" && sha256sum new.bin >SHA256SUMS); run new.bin; is "exit code" $code 0; did "sysupgrade "; end
fresh "damaged download"; echo "$(printf 0%.0s {1..64})  new.bin" >"$T/Downloads/SHA256SUMS"; run new.bin; is "exit code" $code 1; says "does not match ./SHA256SUMS"; did ""; end
fresh "renamed download"; (cd "$T/Downloads" && sha256sum new.bin >SHA256SUMS && mv new.bin "new (1).bin"); run "new (1).bin"; is "exit code" $code 0; did "sysupgrade "; end
fresh "SHA256SUMS of an older image"; echo "$(printf 0%.0s {1..64})  old.bin" >"$T/Downloads/SHA256SUMS"; run new.bin; is "exit code" $code 1; says "does not match ./SHA256SUMS"; did ""; end
fresh "copying fails"; export NOCOPY=1; run new.bin; is "exit code" $code 1; says "Copying failed"; did "removed "; end
fresh "damaged copy"; export DAMAGED=1; run new.bin; is "exit code" $code 1; says "copy on the router is damaged"; did "removed "; end
fresh "full storage: older system"; export OLDPORT=1; run new.bin --full-storage; is "exit code" $code 1; says 'no "one-disk" command'; did ""; end
fresh "full storage: one disk already"; echo one >"$T/layout"; run new.bin --full-storage; is "exit code" $code 1; says "update without --full-storage"; did ""; end
fresh "full storage: router not well"; export SICK=1; run new.bin --full-storage; is "exit code" $code 1; says "5 GHz is not on"; did ""; end
fresh "full storage: just started"; echo 0 >"$T/asked"; run new.bin --full-storage; is "exit code" $code 1; says "again in a minute"; did ""; end

# While it installs
fresh "image refused"; export REFUSE=1; run new.bin; is "exit code" $code 1; says "Image check failed."; says "refused the image. Nothing was installed."; did "sysupgrade removed "; end
fresh "connection lost before the message"; export LOST=1; run new.bin; is "exit code" $code 0; says "No clear answer"; says "All good."; did "sysupgrade "; end
fresh "silent before the message"; export MUTE=1; run new.bin; is "exit code" $code 0; says "No clear answer"; says "All good."; end
fresh "ends without a message or a restart"; export ENDS=1; run new.bin; is "exit code" $code 1; says "has not restarted"; end
fresh "message, but no restart"; export NOSTART=1; run new.bin; is "exit code" $code 1; says "has not restarted"; end
fresh "never comes back"; export DEAD=1; run new.bin; is "exit code" $code 1; says "not back after 6 minutes"; says "docs/recovery.md"; says "DO NOT CUT THE POWER"; end

# After the restart
fresh "a problem afterwards"; export SICK=1; run new.bin; is "exit code" $code 1; says "5 GHz is not on"; says "see the problems above"; end
fresh "never ready"; export AFTER=9999; run new.bin; is "exit code" $code 1; says "Not ready yet."; says "Still not ready after 3 minutes"; end
fresh "system without the health command"; export NOHEALTH=1; run new.bin; is "exit code" $code 1; says 'no "health" command'; is "times asked" "$(cat "$T/asked")" 1; end
fresh "same version as before"; export SAMEVERSION=1; run new.bin; is "exit code" $code 0; says "WARNING: the version is the same as before, v1"; end
fresh "the old system came back"; export SAMEVERSION=1; n=openwrt-unofficial-rt-ac86u-v2.bin; mv "$T/Downloads/new.bin" "$T/Downloads/$n"; run $n; is "exit code" $code 1; says "still v1"; end
fresh "same version once more"; export SAMEVERSION=1; n=openwrt-unofficial-rt-ac86u-v1.bin; mv "$T/Downloads/new.bin" "$T/Downloads/$n"; run $n; is "exit code" $code 0; says "same version as the system before"; end
fresh "full storage: not joined"; export NOTJOINED=1; run new.bin --full-storage; is "exit code" $code 1; says "NOT joined"; end

# The answers of the router that update.sh looks for
name="one-disk still answers in these words"; wrong=""
for w in 'echo "Not set up' 'echo "One disk:"' 'setup) setup "$2"'; do grep -qF "$w" "$REPO/openwrt/rootfs/usr/sbin/one-disk" || wrong="$wrong $w"; done
if [ -z "$wrong" ]; then echo "ok    $name"; else echo "WRONG $name: $wrong"; failed=1; fi

[ $failed = 0 ] && echo "ALL CORRECT" || echo "SOMETHING IS WRONG"
exit $failed
