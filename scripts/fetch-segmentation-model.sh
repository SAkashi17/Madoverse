#!/usr/bin/env bash
# Explicit opt-in preparation only (SPEC 3.3): the Window and Studio never download at start.
# Fetches the CSAIL ADE20K scene-parsing model MobileNetV2dilated + C1_deepsup (PyTorch weights,
# BSD-3-Clause code and weights; trained on ADE20K, whose images are for non-commercial research
# and education only: used here for personal use, to be replaced before any distribution, see
# docs/dependencies.md), verifies every file's SHA-256 and converts it to ONNX for OpenCV DNN with
# scripts/convert-segmentation-model.py (standard library only, restricted unpickling).
set -euo pipefail
project_root="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)"
destination="${1:-$project_root/local/models}"
python3 -I - "$destination" "$project_root/scripts/convert-segmentation-model.py" <<'PY'
import hashlib
import subprocess
import sys
import urllib.request
from pathlib import Path

commit = '8f27c9b97d2ca7c6e05333d5766d144bf7d8c31b'  # CSAILVision/semantic-segmentation-pytorch master, 2020-10-31
base = 'http://sceneparsing.csail.mit.edu/model/pytorch/ade20k-mobilenetv2dilated-c1_deepsup/'
files = [
    ('ade20k_mobilenetv2_encoder_epoch_20.pth', base + 'encoder_epoch_20.pth',
     'f9271676aee82c928746d7454dfa93d51fcf51c9ac169e3c61999fa545aee6d7', 7583995),
    ('ade20k_mobilenetv2_decoder_epoch_20.pth', base + 'decoder_epoch_20.pth',
     '23acb59ae788d6987927013167e3253068dfcc4505dfee379e77304a0f985c29', 1486984),
    ('CSAIL_SEGMENTATION_LICENSE', f'https://raw.githubusercontent.com/CSAILVision/semantic-segmentation-pytorch/{commit}/LICENSE',
     'c745c9e08731a11492360b4c7a9f6737f570c55167a6af3cd5978da4acc480f0', None),
    ('ade20k_object150_info.csv', f'https://raw.githubusercontent.com/CSAILVision/semantic-segmentation-pytorch/{commit}/data/object150_info.csv',
     '62a130b2db22741a03a296418106dd1cd1242f9d27a76677436e77fbba5336bd', None),
]
onnx_name, onnx_sha = 'ade20k_mobilenetv2dilated_c1.onnx', '6e6129146d25fae381bec06f8d66a68a971fb6d0a0f6efc13cbcc5aae468427d'
destination = Path(sys.argv[1]).resolve()
work = destination / 'segmentation'
work.mkdir(parents=True, exist_ok=True)
for name, url, expected, size in files:
    path = work / name
    if path.is_file() and hashlib.sha256(path.read_bytes()).hexdigest() == expected:
        print(f'{name}: present, sha256 ok')
        continue
    with urllib.request.urlopen(url, timeout=300) as response:
        data = response.read()
    # The weights come over plain HTTP: the pinned hash is what makes them trustworthy.
    if hashlib.sha256(data).hexdigest() != expected or (size is not None and len(data) != size):
        raise SystemExit(f'{name}: hash or size mismatch; not written')
    partial = path.with_suffix(path.suffix + '.partial')
    partial.write_bytes(data)
    partial.replace(path)
    print(f'{name}: fetched, sha256 ok')
model = destination / onnx_name
partial = model.with_suffix('.onnx.partial')
subprocess.run([sys.executable, '-I', sys.argv[2], str(work / files[0][0]), str(work / files[1][0]), str(partial)], check=True)
if hashlib.sha256(partial.read_bytes()).hexdigest() != onnx_sha:
    partial.unlink()
    raise SystemExit(f'{onnx_name}: the converted model differs from the verified conversion; not written')
partial.replace(model)
print(f'{onnx_name}: converted, sha256 ok')
(destination / 'segmentation.manifest').write_text(
    f'model_filename={onnx_name}\nsha256={onnx_sha}\nsize_bytes={model.stat().st_size}\n'
    f'source=CSAILVision/semantic-segmentation-pytorch ({commit}), {base}{{encoder,decoder}}_epoch_20.pth\n'
    f'source_sha256={files[0][2]},{files[1][2]}\nlicense=BSD-3-Clause (code and weights)\n'
    'training_data=ADE20K (images: non-commercial research and education only; personal use, replace before distribution)\n'
    'input=RGB, short side 384 (multiple of 8), mean (0.485,0.456,0.406), std (0.229,0.224,0.225)\n'
    'output=150 ADE20K class logits at 1/8 resolution\n')
PY
