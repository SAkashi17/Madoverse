#!/usr/bin/env bash
set -euo pipefail
project_root="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)"
if [ -f "$project_root/local/env.sh" ]; then
  source "$project_root/local/env.sh"
fi
cd -- "$project_root"
exec python3 "$project_root/scripts/prepare-camera-check.py" "$@"
