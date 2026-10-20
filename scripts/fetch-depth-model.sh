#!/usr/bin/env bash
# Explicit opt-in preparation only (SPEC 3.3): the Window and Studio never download at start.
# Fetches MiDaS v2.1 small (ONNX, MIT) for the import depth step and verifies its hash.
set -euo pipefail
project_root="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)"
python3 - "${1:-$project_root/local/models}" <<'PY'
import hashlib
import sys
import urllib.request
from pathlib import Path

tag_commit = '94afff70fe0873c3af70355e5388e4d482bfc807'  # isl-org/MiDaS tag v2_1
files = [
    ('midas_v21_small.onnx', 'https://github.com/isl-org/MiDaS/releases/download/v2_1/model-small.onnx',
     '2d8c6cb8f415229daf1eb041024208e2608c9f98e17c81cc7c6ecb449c56fd58', 66764249),
    ('MIDAS_LICENSE', f'https://raw.githubusercontent.com/isl-org/MiDaS/{tag_commit}/LICENSE',
     '99ec0b9f9bcc9234b649787b8f03b07dbece95764b7879e1e72fb76cb0f96876', None),
]
destination = Path(sys.argv[1]).resolve()
destination.mkdir(parents=True, exist_ok=True)
for name, url, expected, size in files:
    path = destination / name
    if path.is_file() and hashlib.sha256(path.read_bytes()).hexdigest() == expected:
        print(f'{name}: present, sha256 ok')
        continue
    with urllib.request.urlopen(url, timeout=300) as response:
        data = response.read()
    if hashlib.sha256(data).hexdigest() != expected or (size is not None and len(data) != size):
        raise SystemExit(f'{name}: hash or size mismatch; not written')
    partial = path.with_suffix(path.suffix + '.partial')
    partial.write_bytes(data)
    partial.replace(path)
    print(f'{name}: fetched, sha256 ok')
(destination / 'midas.manifest').write_text(
    'model_filename=midas_v21_small.onnx\nsource=https://github.com/isl-org/MiDaS/releases/download/v2_1/model-small.onnx\n'
    f'source_tag=v2_1 ({tag_commit})\nsha256={files[0][2]}\nsize_bytes={files[0][3]}\nlicense=MIT\n'
    'input=256x256 RGB, mean (0.485,0.456,0.406), std (0.229,0.224,0.225)\noutput=relative inverse depth 256x256\n')
PY
