#!/usr/bin/env python3
"""Explicit GPU/EGL test entrypoint. A missing renderer is a failure, never a silent skip."""
import argparse
import json
from pathlib import Path
import os
import subprocess
import math
import struct
import zlib


def preview_grid(folder):
    """A deterministic tone-mapped comparison artifact using only the stdlib."""
    names = ["reference-1024spp", "fresh-frame31", "temporal-32frames", "filtered-32frames", "moved-eye", "disocclusion-moved"]
    images = []
    for name in names:
        with (folder / (name + ".pfm")).open("rb") as source:
            if source.readline() != b"PF\n":
                raise ValueError("Expected RGB PFM")
            width, height = map(int, source.readline().split())
            scale = float(source.readline())
            pixels = struct.unpack(("<" if scale < 0 else ">") + "f" * (width * height * 3), source.read())
        rgb = bytearray()
        for y in range(height - 1, -1, -1):
            for x in range(width):
                for channel in range(3):
                    value = pixels[(y * width + x) * 3 + channel]
                    if not math.isfinite(value):
                        raise ValueError("Nonfinite preview value")
                    value = max(0.0, value) / (1.0 + max(0.0, value))
                    value = 12.92 * value if value <= .0031308 else 1.055 * value ** (1.0 / 2.4) - .055
                    rgb.append(round(max(0.0, min(1.0, value)) * 255))
        images.append(rgb)
    zoom = 3
    output_width, output_height = width * 3 * zoom, height * 2 * zoom
    raw = bytearray()
    for y in range(output_height):
        raw.append(0)
        grid_y, source_y = divmod(y // zoom, height)
        for x in range(output_width):
            grid_x, source_x = divmod(x // zoom, width)
            offset = (source_y * width + source_x) * 3
            raw.extend(images[grid_y * 3 + grid_x][offset:offset + 3])
    def chunk(kind, payload):
        return struct.pack(">I", len(payload)) + kind + payload + struct.pack(">I", zlib.crc32(kind + payload) & 0xffffffff)
    content = b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", output_width, output_height, 8, 2, 0, 0, 0))
    content += chunk(b"tEXt", b"Cells\0" + ", ".join(names).encode())
    content += chunk(b"IDAT", zlib.compress(raw)) + chunk(b"IEND", b"")
    (folder / "comparison.png").write_bytes(content)

if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("--binary", default="build/render-checks")
    parser.add_argument("--output", default="artifacts/render")
    parser.add_argument("--software", action="store_true")
    args = parser.parse_args()
    root = Path(__file__).resolve().parents[1]
    env = os.environ.copy()
    if args.software:
        env["LIBGL_ALWAYS_SOFTWARE"] = "1"
    result = subprocess.run([str((root / args.binary).resolve()), str(root), str((root / args.output).resolve())], env=env, cwd=root)
    if result.returncode:
        raise SystemExit(result.returncode)
    report = json.loads((root / args.output / "checks.json").read_text())
    if report["environment"]["nonfinite_diagnostic_values"]:
        raise SystemExit("Nonfinite GPU pathtrace diagnostic detected")
    preview_grid(root / args.output)
    print(json.dumps(report, indent=2))
