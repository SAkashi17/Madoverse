#!/usr/bin/env bash
set -euo pipefail

project_root="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)"
local_dependency_setup() {
  echo 'Using the pinned OpenCV 4.6.0 local dependency overlay; /usr is unchanged.'
  "$project_root/scripts/bootstrap-local.sh"
  # shellcheck disable=SC1091
  source "$project_root/local/env.sh"
  cd -- "$project_root"
  make verify
  exit 0
}

# Newer distribution packages can provide OpenCV 4.10 rather than the required
# 4.6.0. Use the explicit lock instead of installing an incompatible system set.
if [ -r /etc/os-release ]; then
  # shellcheck disable=SC1091
  source /etc/os-release
  case "${ID:-}:${VERSION_ID:-}" in
    ubuntu:24.04|debian:12) ;;
    *) local_dependency_setup ;;
  esac
fi
if ! command -v apt-get >/dev/null 2>&1; then
  local_dependency_setup
fi
if [ "$(id -u)" -eq 0 ]; then
  task_sudo=()
elif command -v sudo >/dev/null 2>&1 && sudo -n true; then
  task_sudo=(sudo -n)
else
  local_dependency_setup
fi

"${task_sudo[@]}" apt-get update
"${task_sudo[@]}" env DEBIAN_FRONTEND=noninteractive apt-get install -y --no-install-recommends \
  build-essential make pkg-config python3 ca-certificates curl git \
  libopencv-dev libegl-dev libgl-dev libegl-mesa0 libgl1-mesa-dri libglx-mesa0 \
  freeglut3-dev libglew-dev

actual_opencv="$(pkg-config --modversion opencv4)"
if [ "$actual_opencv" != '4.6.0' ]; then
  echo "OpenCV 4.6.0 is required; this environment provides $actual_opencv." >&2
  echo 'Use an Ubuntu 24.04 package environment or configure a separate pinned OpenCV 4.6.0 installation.' >&2
  exit 1
fi

cd -- "$project_root"
make verify

