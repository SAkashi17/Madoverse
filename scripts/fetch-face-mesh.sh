#!/usr/bin/env bash
# Explicit opt-in preparation only. The application never invokes this script.
# usage: scripts/fetch-face-mesh.sh [DIR]
# MediaPipe's face_landmarker.task (float16, version 1; Apache-2.0, docs/model-manifest.md) is fetched,
# checked against its pinned SHA-256 and size, and only face_landmarks_detector.tflite (Face Mesh V2,
# 478 points) is taken out of it, checked against its own pinned SHA-256 (include/portal/face_mesh.hpp),
# with face-mesh.manifest beside it. Reading TFLite needs OpenCV 4.8+ (macOS); OpenCV 4.6 cannot.
set -euo pipefail
project_root="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)"
python3 -I - "${1:-$project_root/local/models}" <<'PY'
import hashlib
import io
from pathlib import Path
import sys
import urllib.request
import zipfile

URL = 'https://storage.googleapis.com/mediapipe-models/face_landmarker/face_landmarker/float16/1/face_landmarker.task'
BUNDLE_SHA256, BUNDLE_SIZE = '64184e229b263107bc2b804c6625db1341ff2bb731874b0bcc2fe6544e0bc9ff', 3758596
MODEL, MODEL_SHA256, MODEL_SIZE = 'face_landmarks_detector.tflite', 'c7d54204ce0448474c7f3fa9af494787c0965cbdd6f20fc72867e43046bd43d5', 2553590
destination = Path(sys.argv[1]).resolve()
destination.mkdir(parents=True, exist_ok=True)
model_path = destination / MODEL

def valid(data, sha256, size):
    return len(data) == size and hashlib.sha256(data).hexdigest() == sha256

if not (model_path.is_file() and valid(model_path.read_bytes(), MODEL_SHA256, MODEL_SIZE)):
    with urllib.request.urlopen(URL, timeout=60) as response:
        bundle = response.read(BUNDLE_SIZE + 1)
    if not valid(bundle, BUNDLE_SHA256, BUNDLE_SIZE):
        raise SystemExit('face_landmarker.task: hash or size mismatch; refusing to use it')
    # The bundle is a zip: read the one member by its exact name, never extract by member paths.
    with zipfile.ZipFile(io.BytesIO(bundle)) as archive:
        info = archive.getinfo(MODEL)
        if info.file_size != MODEL_SIZE:
            raise SystemExit(f'{MODEL}: unexpected size in the bundle')
        data = archive.read(info)
    if not valid(data, MODEL_SHA256, MODEL_SIZE):
        raise SystemExit(f'{MODEL}: hash mismatch; refusing to write it')
    temporary = model_path.with_suffix('.partial')
    temporary.write_bytes(data)
    temporary.replace(model_path)
(destination / 'face-mesh.manifest').write_text(
    f'model_filename={MODEL}\nsha256={MODEL_SHA256}\nsize_bytes={MODEL_SIZE}\n'
    f'bundle=face_landmarker.task\nbundle_sha256={BUNDLE_SHA256}\nbundle_size_bytes={BUNDLE_SIZE}\n'
    f'license=Apache-2.0\nsource_url={URL}\n')
print(f'{model_path} verified (SHA-256 {MODEL_SHA256})')
PY
