#!/usr/bin/env bash
# Explicit opt-in preparation only. The application never invokes this script.
# usage: scripts/fetch-hand-models.sh [DIR]
# MediaPipe's hand_landmarker.task (float16, version 1; Apache-2.0, docs/model-manifest.md) is fetched,
# checked against its pinned SHA-256 and size, and its two models (hand_detector.tflite, the palm
# detector, and hand_landmarks_detector.tflite, 21 points) are taken out of it, each checked against its
# own pinned SHA-256 (include/portal/hand_tracker.hpp), with hand-models.manifest beside them.
# Reading TFLite needs OpenCV 4.8+ (macOS); OpenCV 4.6 cannot.
set -euo pipefail
project_root="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)"
python3 -I - "${1:-$project_root/local/models/hand_landmarker}" <<'PY'
import hashlib
import io
from pathlib import Path
import sys
import urllib.request
import zipfile

URL = 'https://storage.googleapis.com/mediapipe-models/hand_landmarker/hand_landmarker/float16/1/hand_landmarker.task'
BUNDLE_SHA256, BUNDLE_SIZE = 'fbc2a30080c3c557093b5ddfc334698132eb341044ccee322ccf8bcf3607cde1', 7819105
MODELS = {'hand_detector.tflite': ('945f713bc23570bd4ed60f848c401dc8eaf95713183d43ba14cf12e467d27a7d', 2339878),
          'hand_landmarks_detector.tflite': ('6acda74af3fbf40e68265c20c7394b2bad81a16a481dcd79ad7a081887c3d6b9', 5478949)}
destination = Path(sys.argv[1]).resolve()
destination.mkdir(parents=True, exist_ok=True)

def valid(data, sha256, size):
    return len(data) == size and hashlib.sha256(data).hexdigest() == sha256

missing = [n for n, (h, s) in MODELS.items() if not ((destination / n).is_file() and valid((destination / n).read_bytes(), h, s))]
if missing:
    with urllib.request.urlopen(URL, timeout=60) as response:
        bundle = response.read(BUNDLE_SIZE + 1)
    if not valid(bundle, BUNDLE_SHA256, BUNDLE_SIZE):
        raise SystemExit('hand_landmarker.task: hash or size mismatch; refusing to use it')
    # The bundle is a zip: read each member by its exact name, never extract by member paths.
    with zipfile.ZipFile(io.BytesIO(bundle)) as archive:
        for name in missing:
            sha256, size = MODELS[name]
            info = archive.getinfo(name)
            if info.file_size != size:
                raise SystemExit(f'{name}: unexpected size in the bundle')
            data = archive.read(info)
            if not valid(data, sha256, size):
                raise SystemExit(f'{name}: hash mismatch; refusing to write it')
            temporary = (destination / name).with_suffix('.partial')
            temporary.write_bytes(data)
            temporary.replace(destination / name)
(destination / 'hand-models.manifest').write_text(
    f'detector_filename=hand_detector.tflite\ndetector_sha256={MODELS["hand_detector.tflite"][0]}\n'
    f'landmarks_filename=hand_landmarks_detector.tflite\nlandmarks_sha256={MODELS["hand_landmarks_detector.tflite"][0]}\n'
    f'bundle=hand_landmarker.task\nbundle_sha256={BUNDLE_SHA256}\nbundle_size_bytes={BUNDLE_SIZE}\nlicense=Apache-2.0\nsource_url={URL}\n')
print(f'{destination}: hand models verified')
PY
