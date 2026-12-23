#!/usr/bin/env bash
# All tests that need no router and no virtual machine, about half a minute. Needs bash, dash, busybox and gcc.
#
#   tests/run.sh
#
# One line per test, the output only of those that fail. The virtual router is separate: tests/vm.
set -uo pipefail
cd "$(dirname "$0")" || exit 1
T="$(mktemp -d)"; trap 'rm -rf "$T"' EXIT
failed=0

start() { # test
	(s=$SECONDS; "./$1/run.sh" >"$T/$1.out" 2>&1 </dev/null; echo "$? $((SECONDS - s))" >"$T/$1.end") &
}
result() { # test
	local code=1 time=0
	[ ! -s "$T/$1.end" ] || read -r code time <"$T/$1.end"
	if [ "$code" = 0 ]; then echo "ok      $1 ($time s)"
	else echo "FAILED  $1 (ended with $code)"; sed 's/^/        /' "$T/$1.out"; failed=1; fi
}

together=""
for t in */run.sh; do
	t="${t%/run.sh}"
	# The first counts in tenths of a second and needs the computer for itself, the second starts virtual machines
	case "$t" in cpuclock-guard | vm) ;; *) together="$together $t"; start "$t" ;; esac
done
wait
for t in $together; do result "$t"; done
start cpuclock-guard; wait; result cpuclock-guard
exit $failed
