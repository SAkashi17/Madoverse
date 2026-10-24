#!/usr/bin/env bash
# Installs Madoverse.app (macOS; `make install-app` builds it first): copies build/Madoverse.app to
# ~/Applications and, unless it exists (or --rewrite-config), writes the app's arguments to
# ~/Library/Application Support/Madoverse/app.json with absolute paths into this repository
# (the Mac's calibration and models in local/, the library local/mac-library). Nothing else is
# changed: no login item, no Dock entry. Edit app.json to change what the app starts with.
# The Studio starts and stops with the app (docs/madoverse/app-ui.md, 2026-10-23): app.json
# "studio" is its command (added to an existing app.json that has none), studio.json next to it its
# settings (the same library; state, work and the import folder in local/), and its Python is
# local/studio-venv (made here from python3 3.12+ when missing; the Studio uses the standard library only).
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
if [ ! -x "$root/local/studio-venv/bin/python" ]; then
    if python3 -I -c 'import sys; sys.exit(sys.version_info < (3, 12))'; then
        python3 -I -m venv --without-pip "$root/local/studio-venv" && echo "made $root/local/studio-venv ($(python3 --version))"
    else
        echo "install-app: warning, no Python 3.12 or newer as python3: the Studio (import) will not start with the app" >&2
    fi
fi
python3 -I - "$root" "$config" "${1:-}" <<'PY'
import json
from pathlib import Path
import sys

root, config, rewrite = Path(sys.argv[1]), Path(sys.argv[2]), sys.argv[3] == '--rewrite-config'
support = config.parent
studio_config = support / 'studio.json'
studio_command = [str(root / 'bin/madoverse-studio'), '--config', str(studio_config), 'serve']


def alignment_on_request(runtime):
    # The app opens on Home and aligns when a mode starts (docs/madoverse/ui-design-brief.md 4.4): a
    # runtime that aligned at start (true) now aligns when asked. false and "on_request" are kept.
    if not runtime.exists():
        return
    settings = json.loads(runtime.read_text())
    if settings.get('startup_alignment') is True:
        settings['startup_alignment'] = 'on_request'
        runtime.write_text(json.dumps(settings, ensure_ascii=False, indent=2) + '\n')
        print(f'{runtime}: startup_alignment "on_request" (Home first, the alignment when a mode starts)')


if rewrite or not studio_config.exists():
    studio = {
        'schema_version': 1,
        'library_dir': str(root / 'local/mac-library'),                # the Window's library (app.json --library)
        'state_dir': str(root / 'local/mac-studio/state'),
        'work_dir': str(root / 'local/mac-studio/work'),
        'import_dir': str(root / 'local/mac-import'),                   # files dropped on the app are copied here
        'sound_library_dir': str(root / 'local/mac-studio/sounds'),
        'screens_path': str(root / 'config/sample/madoverse/screens-mbp14-full.json'),
    }
    studio_config.write_text(json.dumps(studio, ensure_ascii=False, indent=2) + '\n')
    print(f'wrote {studio_config}')
else:
    print(f'kept {studio_config}')
if config.exists() and not rewrite:
    current = json.loads(config.read_text())
    args = current.get('args', [])
    if '--runtime' in args[:-1]:
        alignment_on_request(Path(args[args.index('--runtime') + 1]))
    if 'studio' not in current:
        current['studio'] = studio_command
        config.write_text(json.dumps(current, ensure_ascii=False, indent=2) + '\n')
        print(f'added the Studio to {config}')
    print(f'kept the arguments in {config} (--rewrite-config writes them again)')
    sys.exit(0)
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
args += ['--audio-backend', 'default']  # the Mac's own output (the user, 2026-10-24); tests pass none themselves
config.write_text(json.dumps({'schema_version': 1, 'args': args, 'studio': studio_command}, ensure_ascii=False, indent=2) + '\n')
print(f'wrote {config}')
alignment_on_request(files['--runtime'])
PY
