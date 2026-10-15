#!/usr/bin/env bash
set -euo pipefail
project_root="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)"
if [ -f "$project_root/local/env.sh" ]; then
  # shellcheck disable=SC1091
  source "$project_root/local/env.sh"
fi
if [ ! -x "$project_root/build/portal" ]; then
  echo 'Portal is not built. Run make in the project checkout first.' >&2
  exit 1
fi
cd -- "$project_root"
exec "$project_root/build/portal" "$@"
