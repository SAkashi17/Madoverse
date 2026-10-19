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
# Existing private launch scripts call this wrapper without forwarding extra
# arguments. An explicit CLI value wins over this opt-in environment setting.
if [ -n "${PORTAL_SCENE_DEPTH_OFFSET_M:-}" ]; then
  portal_depth_argument_present=false
  for portal_argument in "$@"; do
    if [ "$portal_argument" = --scene-depth-offset-m ]; then portal_depth_argument_present=true; fi
  done
  if [ "$portal_depth_argument_present" = false ]; then
    set -- "$@" --scene-depth-offset-m "$PORTAL_SCENE_DEPTH_OFFSET_M"
  fi
fi
exec "$project_root/build/portal" "$@"
