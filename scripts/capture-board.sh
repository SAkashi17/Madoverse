#!/usr/bin/env bash
# Explicit camera acquisition, separate from the offline calibration tool.
set -euo pipefail
project_root="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)"
if [ -f "$project_root/local/env.sh" ]; then
  source "$project_root/local/env.sh"
fi
if [ ! -x "$project_root/build/portal-capture" ]; then
  echo 'Build the capture utility with make all first.' >&2
  exit 1
fi
cd -- "$project_root"
exec "$project_root/build/portal-capture" "$@"
