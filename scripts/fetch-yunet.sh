#!/usr/bin/env bash
# Explicit opt-in preparation only. The application never invokes this script.
# usage: scripts/fetch-yunet.sh [DIR] [2022mar|2023mar]
# The release must be the one this build's OpenCV reads (include/portal/yunet_model.hpp):
# 2022mar for OpenCV 4.6 (Ubuntu, the default there), 2023mar for 4.8+ (macOS, the default there).
set -euo pipefail
project_root="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)"
if [ "$(uname -s)" = Darwin ]; then default_release=2023mar; else default_release=2022mar; fi
python3 - "${1:-$project_root/local/models}" "${2:-$default_release}" <<'PY'
import hashlib
from pathlib import Path
import sys
import urllib.error
import urllib.request

# Each release: the OpenCV Zoo commit, the model identity from its Git LFS pointer, the pointer's
# own SHA-256, and the local file names. The LICENSE (MIT) is the same file in both commits.
RELEASES = {
    '2022mar': dict(commit='7e062e54cf5410c09b795ff71b4a255e58498c79', filename='face_detection_yunet_2022mar.onnx',
                    sha256='50ef07f702a31741ca46a4c0d947773b64143b9362780237bf0d427d6c79bab7', size=345478,
                    pointer_sha256='f7f0eec2e4eb57fd14a39b11582aaa1c543a4b9c59ebbc00ff6e6b7439898db5',
                    pointer='yunet-lfs-pointer.txt', manifest='yunet.manifest'),
    '2023mar': dict(commit='f12e12798e8314f7c074a6656816c048dcc95b7a', filename='face_detection_yunet_2023mar.onnx',
                    sha256='8f2383e4dd3cfbb4553ea8718107fc0423210dc964f9f4280604804ed2552fa4', size=232589,
                    pointer_sha256='0b6ceccb83e3d6cb38ae9a92499469937eb210e0267f26f7e68c5a13b53818c3',
                    pointer='yunet-2023mar-lfs-pointer.txt', manifest='yunet-2023mar.manifest'),
}
license_sha256 = 'c83b8120c50ccbd4c4f96edf53141bdd566ebb8f8e9227e415326aa1b1aba958'
destination = Path(sys.argv[1]).resolve()
if sys.argv[2] not in RELEASES:
    raise SystemExit(f'unknown YuNet release {sys.argv[2]!r}; use 2022mar or 2023mar')
r = RELEASES[sys.argv[2]]
commit, filename, expected_sha256, expected_size = r['commit'], r['filename'], r['sha256'], r['size']
base = f'https://raw.githubusercontent.com/opencv/opencv_zoo/{commit}/models/face_detection_yunet/'
model_url = f'https://github.com/opencv/opencv_zoo/raw/{commit}/models/face_detection_yunet/{filename}'
destination.mkdir(parents=True, exist_ok=True)

def acquire(name, url, expected_hash, expected_length=None):
    path = destination / name
    def valid(data):
        return hashlib.sha256(data).hexdigest() == expected_hash and (expected_length is None or len(data) == expected_length)
    if path.is_file() and valid(path.read_bytes()):
        return path
    # Preserve injected proxy and CA settings, including normal GitHub redirects.
    # A blocked redirect remains a failure; no direct connection or mirror fallback.
    with urllib.request.urlopen(url, timeout=60) as response:
        data = response.read()
    if not valid(data):
        raise RuntimeError(f'Hash or size mismatch for {name}; refusing to write it')
    temporary = path.with_suffix(path.suffix + '.partial')
    temporary.write_bytes(data)
    temporary.replace(path)
    return path

try:
    pointer = acquire(r['pointer'], base + filename, r['pointer_sha256'])
    fields = dict(line.split(' ', 1) for line in pointer.read_text().splitlines())
    if fields.get('oid') != 'sha256:' + expected_sha256 or fields.get('size') != str(expected_size):
        raise RuntimeError('Pinned upstream LFS pointer does not match expected model identity')
    acquire('YUNET_LICENSE', base + 'LICENSE', license_sha256)
    model = acquire(filename, model_url, expected_sha256, expected_size)
    manifest = destination / r['manifest']
    manifest.write_text(
        f'model_filename={filename}\nsource_commit={commit}\nsha256={expected_sha256}\n'
        f'size_bytes={expected_size}\nlicense=MIT\nsource_url={model_url}\n')
    print(f'Verified local model: {model}')
    print(f'SHA-256: {expected_sha256}; bytes: {expected_size}')
    print(f'Manifest: {manifest}')
except (OSError, urllib.error.URLError, RuntimeError, ValueError) as error:
    raise SystemExit(f'YuNet preparation failed: {error}. No new verified manifest was written.') from error
PY
