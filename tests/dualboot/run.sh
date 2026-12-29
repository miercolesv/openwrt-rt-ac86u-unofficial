#!/usr/bin/env bash
# "dualboot setup", the switch and the page in LuCI, with files as flash. The tools that write flash are stand-ins.
#
#   tests/dualboot/run.sh        about 20 seconds. The page is tested only if node is installed
set -euo pipefail
cd "$(dirname "$0")"
export PYTHONDONTWRITEBYTECODE=1
python3 test_setup.py
if command -v node >/dev/null; then node test_controls.js; else echo "node is not installed, page not tested"; fi
