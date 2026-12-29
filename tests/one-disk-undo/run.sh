#!/usr/bin/env bash
# "one-disk undo" with stand-ins for the kernel's files and the flash tools: requests, refusals, interruptions.
#
#   tests/one-disk-undo/run.sh
set -euo pipefail
PYTHONDONTWRITEBYTECODE=1 exec python3 "$(dirname "$0")/test.py"
