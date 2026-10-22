#!/usr/bin/env bash
# Installs Madoverse.app (macOS; `make install-app` builds it first): copies build/Madoverse.app to
# ~/Applications and, unless it exists (or --rewrite-config), writes the app's arguments to
# ~/Library/Application Support/Madoverse/app.json with absolute paths into this repository
# (the Mac's calibration and models in local/, the library local/mac-library). Nothing else is
# changed: no login item, no Dock entry. Edit app.json to change what the app starts with.
# usage: scripts/install-app.sh [--rewrite-config]
set -euo pipefail
if [ "$(uname -s)" != Darwin ]; then
    echo "install-app: macOS only" >&2
    exit 1
fi
root="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)"
app="$root/build/Madoverse.app"
[ -d "$app" ] || { echo "install-app: $app is missing (make app)" >&2; exit 1; }
support="$HOME/Library/Application Support/Madoverse"
config="$support/app.json"
mkdir -p "$HOME/Applications" "$support"
rm -rf "$HOME/Applications/Madoverse.app"
cp -R "$app" "$HOME/Applications/Madoverse.app"
echo "installed $HOME/Applications/Madoverse.app"
if [ -f "$config" ] && [ "${1:-}" != "--rewrite-config" ]; then
    echo "kept $config (--rewrite-config writes it again)"
    exit 0
fi
python3 -I - "$root" "$config" <<'PY'
import json
from pathlib import Path
import sys

root, config = Path(sys.argv[1]), Path(sys.argv[2])
cal, models = root / 'local/mac-calibration', root / 'local/models'
files = {
    '--screens': root / 'config/sample/madoverse/screens-mbp14-full.json',  # the whole panel, with the notch band
    '--runtime': cal / 'runtime-present.json',
    '--cameras': cal / 'cameras-mesh-full.json',
    '--tracking-config': cal / 'tracking-runtime.json',
    '--viewer': cal / 'viewer.json',
    '--model': models / 'face_detection_yunet_2023mar.onnx',
    '--model-manifest': models / 'yunet-2023mar.manifest',
    '--face-mesh': models / 'face_landmarker/face_landmarks_detector.tflite',
    '--face-mesh-manifest': models / 'face_landmarker/face-mesh.manifest',
    '--hand-models': models / 'hand_landmarker',
    '--library': root / 'local/mac-library',
}
missing = [f'{k} {v}' for k, v in files.items() if not v.exists()]
if missing:
    print('install-app: warning, not found (the app will report it):\n  ' + '\n  '.join(missing), file=sys.stderr)
args = ['--run', '--present', '--serve', '--mode', 'camera']
for key, path in files.items():
    args += [key, str(path)]
args += ['--audio-backend', 'none']
config.write_text(json.dumps({'schema_version': 1, 'args': args}, ensure_ascii=False, indent=2) + '\n')
print(f'wrote {config}')
PY
