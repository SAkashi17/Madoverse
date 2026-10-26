#!/usr/bin/env bash
# Explicit opt-in preparation only. The application never invokes this script, and nothing is
# downloaded on startup: its output is committed (third_party/natural-earth/, docs/dependencies.md).
# usage: scripts/fetch-natural-earth-land.sh [OUTPUT]
# Natural Earth's 1:110m land polygons (version 5.1.2, public domain) are fetched from the tagged
# natural-earth-vector repository, checked against their pinned SHA-256 and size, and converted into
# the small form the library's globe draws (ui-design-brief.md 6 C): rings of longitude and latitude,
# rounded to 0.01 degree. The download is untrusted: it stays in memory, only numbers within range are
# kept, and the sizes are bounded.
set -euo pipefail
project_root="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)"
python3 -I - "${1:-$project_root/third_party/natural-earth/ne_110m_land.json}" <<'PY'
import hashlib
import json
import math
from pathlib import Path
import sys
import urllib.request

VERSION = '5.1.2'
URL = f'https://raw.githubusercontent.com/nvkelso/natural-earth-vector/v{VERSION}/geojson/ne_110m_land.geojson'
SHA256, SIZE = '9e0729ee253ca7d7a5c4ae9395fb1902264c5377c52e224d13dd85010e2835d9', 138160
MAX_RINGS, MAX_POINTS = 2000, 200000
destination = Path(sys.argv[1]).resolve()

with urllib.request.urlopen(URL, timeout=60) as response:
    data = response.read(SIZE + 1)
if len(data) != SIZE or hashlib.sha256(data).hexdigest() != SHA256:
    raise SystemExit('ne_110m_land.geojson: hash or size mismatch; refusing to use it')

def number(v, low, high):
    if isinstance(v, bool) or not isinstance(v, (int, float)) or not math.isfinite(v) or not low <= v <= high:
        raise SystemExit('ne_110m_land.geojson: a coordinate out of range')
    return round(float(v), 2)

root = json.loads(data.decode('utf-8'))
if not isinstance(root, dict) or root.get('type') != 'FeatureCollection' or not isinstance(root.get('features'), list):
    raise SystemExit('ne_110m_land.geojson: not a feature collection')
rings, points = [], 0
for feature in root['features']:
    geometry = feature.get('geometry') if isinstance(feature, dict) else None
    kind = geometry.get('type') if isinstance(geometry, dict) else None
    if kind not in ('Polygon', 'MultiPolygon') or not isinstance(geometry.get('coordinates'), list):
        raise SystemExit('ne_110m_land.geojson: a feature that is not a polygon')
    polygons = [geometry['coordinates']] if kind == 'Polygon' else geometry['coordinates']
    for polygon in polygons:
        for ring in polygon if isinstance(polygon, list) else []:
            flat = []
            for p in ring if isinstance(ring, list) else []:
                if not isinstance(p, list) or len(p) < 2:
                    raise SystemExit('ne_110m_land.geojson: a malformed position')
                lon, lat = number(p[0], -180, 180), number(p[1], -90, 90)
                if flat[-2:] != [lon, lat]:  # rounding can repeat a point
                    flat += [lon, lat]
            if len(flat) >= 4 and flat[:2] == flat[-2:]:
                flat = flat[:-2]  # the reader closes each ring
            if len(flat) >= 6:
                rings.append(flat)
                points += len(flat) // 2
            if len(rings) > MAX_RINGS or points > MAX_POINTS:
                raise SystemExit('ne_110m_land.geojson: larger than expected')
out = {'schema_version': 1, 'name': 'ne_110m_land', 'title': 'Natural Earth 1:110m physical vectors: land',
       'version': VERSION, 'license': 'public domain (Natural Earth, naturalearthdata.com)', 'source_url': URL,
       'source_sha256': SHA256, 'precision_deg': 0.01, 'rings': rings}
destination.parent.mkdir(parents=True, exist_ok=True)
temporary = destination.with_suffix('.partial')
temporary.write_text(json.dumps(out, separators=(',', ':')) + '\n', encoding='utf-8')
temporary.replace(destination)
print(f'{destination}: {len(rings)} rings, {points} points')
PY
