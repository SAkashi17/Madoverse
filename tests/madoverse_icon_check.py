#!/usr/bin/env python3
"""The app's icon tool (docs/madoverse/ui-design-brief.md 7.5): build/madoverse-make-icon writes the ten
PNGs of an .iconset at their sizes without a window, the same bytes every time, clear outside the
face and drawn inside it. macOS only (Core Graphics, Core Text); elsewhere the test is skipped."""
import shutil
import struct
import subprocess
import sys
import tempfile
import unittest
import zlib
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
TOOL = ROOT / "build" / "madoverse-make-icon"
ICONS = {"icon_16x16.png": 16, "icon_16x16@2x.png": 32, "icon_32x32.png": 32, "icon_32x32@2x.png": 64,
         "icon_128x128.png": 128, "icon_128x128@2x.png": 256, "icon_256x256.png": 256, "icon_256x256@2x.png": 512,
         "icon_512x512.png": 512, "icon_512x512@2x.png": 1024}


def png(path):
    """(width, height, colour type, RGBA rows) of an 8-bit non-interlaced PNG."""
    data = path.read_bytes()
    assert data[:8] == b"\x89PNG\r\n\x1a\n", path
    pos, chunks, idat = 8, {}, b""
    while pos < len(data):
        length, kind = struct.unpack(">I4s", data[pos:pos + 8])
        body = data[pos + 8:pos + 8 + length]
        if kind == b"IDAT":
            idat += body
        else:
            chunks.setdefault(kind, body)
        pos += 12 + length
    width, height, depth, colour, _, _, interlace = struct.unpack(">IIBBBBB", chunks[b"IHDR"])
    assert depth == 8 and interlace == 0, (path, depth, interlace)
    channels = {6: 4, 2: 3}[colour]
    raw, stride, rows, prev = zlib.decompress(idat), width * channels, [], bytearray(width * channels)
    for y in range(height):
        f, line = raw[y * (stride + 1)], bytearray(raw[y * (stride + 1) + 1:(y + 1) * (stride + 1)])
        for i in range(stride):
            a = line[i - channels] if i >= channels else 0
            b, c = prev[i], prev[i - channels] if i >= channels else 0
            if f == 1:
                line[i] = (line[i] + a) & 255
            elif f == 2:
                line[i] = (line[i] + b) & 255
            elif f == 3:
                line[i] = (line[i] + (a + b) // 2) & 255
            elif f == 4:
                p = a + b - c
                pa, pb, pc = abs(p - a), abs(p - b), abs(p - c)
                line[i] = (line[i] + (a if pa <= pb and pa <= pc else b if pb <= pc else c)) & 255
        rows.append(bytes(line))
        prev = line
    return width, height, channels, rows


@unittest.skipUnless(sys.platform == "darwin", "macOS only: the icon is drawn with Core Graphics and Core Text")
class Icon(unittest.TestCase):
    def setUp(self):
        self.directory = Path(tempfile.mkdtemp(prefix="madoverse-icon-"))

    def tearDown(self):
        shutil.rmtree(self.directory, ignore_errors=True)

    def make(self, name):
        out = self.directory / name
        run = subprocess.run([str(TOOL), str(out)], capture_output=True, text=True, timeout=120)
        self.assertEqual(run.returncode, 0, run.stderr)
        return out

    def test_ten_icons_the_same_every_time(self):
        first, second = self.make("a.iconset"), self.make("b.iconset")
        self.assertEqual(sorted(p.name for p in first.iterdir()), sorted(ICONS))
        for name, side in ICONS.items():
            self.assertEqual((first / name).read_bytes(), (second / name).read_bytes(), f"{name}: not the same twice")
            width, height, channels, rows = png(first / name)
            self.assertEqual((width, height, channels), (side, side, 4), name)
            # The grid: clear in the corner outside the face, opaque in the middle of the face.
            self.assertEqual(rows[0][3], 0, f"{name}: the corner is not clear")
            middle = rows[side // 2][(side // 2) * 4:(side // 2) * 4 + 4]
            self.assertEqual(middle[3], 255, f"{name}: the face is not opaque")
            # The logo: some pixels dark (the ink), some blue (the light).
            pixels = [row[i:i + 4] for row in rows for i in range(0, len(row), 4)]
            self.assertTrue(any(p[3] == 255 and max(p[:3]) < 60 for p in pixels), f"{name}: no ink")
            self.assertTrue(any(p[3] == 255 and p[2] > p[0] + 60 for p in pixels), f"{name}: no blue light")

    def test_usage(self):
        run = subprocess.run([str(TOOL)], capture_output=True, text=True, timeout=30)
        self.assertEqual(run.returncode, 2)
        self.assertIn("usage", run.stderr)


if __name__ == "__main__":
    unittest.main(verbosity=2)
