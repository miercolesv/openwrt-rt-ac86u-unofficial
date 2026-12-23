#!/usr/bin/env bash
# The source of the CPU clock driver, compiled for a computer and run against a model of the chip.
# The model stops with CRASH where the real chip could hang. Needs gcc.
#
#   tests/cpuclock/run.sh
set -euo pipefail
cd "$(dirname "$0")"
T="$(mktemp -d)"; trap 'rm -rf "$T"' EXIT
gcc -Wall -Wno-unused -Wno-misleading-indentation -Wno-format-truncation -I. \
	-I../../openwrt/files/package/kernel/bcm4908-cpuclock/src -o "$T/sim" sim.c
"$T/sim" 2>&1 | tee "$T/out"
# Not cut short by a normal exit somewhere in between
[ "$(tail -n 1 "$T/out")" = "ALL PASSED" ]
