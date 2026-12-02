#!/usr/bin/env bash
set -euo pipefail
system3_root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)
python3 "$system3_root/tools/build_retrom_candidate.py" "${1:?absolute empty output directory required}"
