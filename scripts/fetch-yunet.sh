#!/usr/bin/env bash
# Explicit opt-in preparation only. The application never invokes this script.
set -euo pipefail
project_root="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)"
python3 - "${1:-$project_root/local/models}" <<'PY'
import hashlib
from pathlib import Path
import sys
import urllib.error
import urllib.request

commit = '7e062e54cf5410c09b795ff71b4a255e58498c79'
filename = 'face_detection_yunet_2022mar.onnx'
expected_sha256 = '50ef07f702a31741ca46a4c0d947773b64143b9362780237bf0d427d6c79bab7'
expected_size = 345478
pointer_sha256 = 'f7f0eec2e4eb57fd14a39b11582aaa1c543a4b9c59ebbc00ff6e6b7439898db5'
license_sha256 = 'c83b8120c50ccbd4c4f96edf53141bdd566ebb8f8e9227e415326aa1b1aba958'
base = f'https://raw.githubusercontent.com/opencv/opencv_zoo/{commit}/models/face_detection_yunet/'
model_url = f'https://github.com/opencv/opencv_zoo/raw/{commit}/models/face_detection_yunet/{filename}'
destination = Path(sys.argv[1]).resolve()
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
    pointer = acquire('yunet-lfs-pointer.txt', base + filename, pointer_sha256)
    fields = dict(line.split(' ', 1) for line in pointer.read_text().splitlines())
    if fields.get('oid') != 'sha256:' + expected_sha256 or fields.get('size') != str(expected_size):
        raise RuntimeError('Pinned upstream LFS pointer does not match expected model identity')
    acquire('YUNET_LICENSE', base + 'LICENSE', license_sha256)
    model = acquire(filename, model_url, expected_sha256, expected_size)
    manifest = destination / 'yunet.manifest'
    manifest.write_text(
        f'model_filename={filename}\nsource_commit={commit}\nsha256={expected_sha256}\n'
        f'size_bytes={expected_size}\nlicense=MIT\nsource_url={model_url}\n')
    print(f'Verified local model: {model}')
    print(f'SHA-256: {expected_sha256}; bytes: {expected_size}')
    print(f'Manifest: {manifest}')
except (OSError, urllib.error.URLError, RuntimeError, ValueError) as error:
    raise SystemExit(f'YuNet preparation failed: {error}. No new verified manifest was written.') from error
PY
