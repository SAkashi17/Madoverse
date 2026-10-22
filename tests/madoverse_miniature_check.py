#!/usr/bin/env python3
"""The peeking-mode prototype (SPEC 20.2, M12): build/madoverse-make-miniature writes a valid D3 pack
behind surface A, the same files for the same seed, and turns its level scene by the lid's tilt.
Packs go to a private directory; no window, camera or browser opens."""
import hashlib
import json
import math
import shutil
import struct
import subprocess
import tempfile
import unittest
import zlib
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
TOOL = ROOT / "build" / "madoverse-make-miniature"
WINDOW = ROOT / "build" / "madoverse-window"
SCREENS = ROOT / "config" / "sample" / "madoverse" / "screens-one.json"


def write_png(path, width, height, colour):
    """A plain RGB PNG of one colour (standard library only)."""
    row = b"\x00" + bytes(colour) * width
    def chunk(kind, data):
        return struct.pack(">I", len(data)) + kind + data + struct.pack(">I", zlib.crc32(kind + data) & 0xFFFFFFFF)
    path.write_bytes(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", width, height, 8, 2, 0, 0, 0))
                     + chunk(b"IDAT", zlib.compress(row * height)) + chunk(b"IEND", b""))


class Miniature(unittest.TestCase):
    def setUp(self):
        self.directory = Path(tempfile.mkdtemp(prefix="madoverse-miniature-"))

    def tearDown(self):
        shutil.rmtree(self.directory, ignore_errors=True)

    def make(self, name, *extra):
        out = self.directory / name
        run = subprocess.run([str(TOOL), "--screens", str(SCREENS), "--output", str(out), *extra], capture_output=True, text=True, timeout=120)
        self.assertEqual(run.returncode, 0, run.stderr)
        return out

    def digest(self, pack):
        return {p.name: hashlib.sha256(p.read_bytes()).hexdigest() for p in sorted((pack / "meshes").glob("*.glb"))}

    def test_level_pack_is_valid_and_deterministic(self):
        a, b = self.make("a"), self.make("b")
        self.assertEqual(self.digest(a), self.digest(b), "the same seed gives the same meshes")
        self.assertNotEqual(self.digest(a), self.digest(self.make("c", "--seed", "8")), "another seed gives another town")
        manifest = json.loads((a / "manifest.json").read_text())
        self.assertEqual((manifest["representation"], manifest["depth_level"], manifest["origin"]), ("world_scene", "D3", "authored"))
        self.assertEqual(manifest["T_W_S"], [[1, 0, 0, 0], [0, 1, 0, 0], [0, 0, 1, 0], [0, 0, 0, 1]])
        check = subprocess.run([str(WINDOW), "--validate-pack", str(a), "--screens", str(SCREENS)], capture_output=True, text=True, timeout=300)
        report = json.loads(check.stdout)
        self.assertEqual(check.returncode, 0, report)
        self.assertEqual(report["coverage_totals"], {"holes_px": 0, "layer_edge_px": 0, "back_face_px": 0})
        # The peek mode (manifest v4): level for the lid, the near viewpoint profile, no eye_z_mode of its own.
        self.assertEqual((manifest["schema_version"], manifest["experience"]), (4, {"mode": "peek"}))
        self.assertNotIn("eye_z_mode", manifest)
        self.assertEqual((report["experience"]["mode"], report["turn_with_lid"], report["experience"]["axes"]["viewpoint_profile"]), ("peek", True, "near"))

    def test_tilt_turns_the_level_scene(self):
        pack = self.make("t20", "--tilt-deg", "20", "--id", "tilted")
        manifest = json.loads((pack / "manifest.json").read_text())
        c, s = math.cos(math.radians(20)), math.sin(math.radians(20))
        expected = [[1, 0, 0, 0], [0, c, -s, 0], [0, s, c, 0], [0, 0, 0, 1]]
        for row, want in zip(manifest["T_W_S"], expected):
            for value, w in zip(row, want):
                self.assertAlmostEqual(value, w, places=8)
        self.assertEqual(manifest["id"], "tilted")
        provenance = json.loads((pack / "provenance.json").read_text())
        self.assertEqual(provenance["sources"][0]["tilt_deg"], 20)
        self.assertEqual(manifest["screen_tilt_deg"], 20)  # the Window turns it by the lid's change (runtime screen_tilt)

    def test_door_packs(self):
        # Door mode (2026-10-23): the far landscape as a plate 1.5 km away and a 360 sky, the railing
        # and plants as meshes; not turned by the lid; the horizon a few degrees down (T_W_S).
        far, sky = self.directory / "far.png", self.directory / "sky.png"
        write_png(far, 160, 90, (90, 120, 160))
        write_png(sky, 128, 64, (150, 170, 200))
        for kind in ("door-fuji", "door-sea"):
            pack = self.make(kind, "--kind", kind, "--far", str(far), "--sky", str(sky), "--far-hfov", "80", "--far-turn", "-2,0", "--horizon-drop", "3")
            manifest = json.loads((pack / "manifest.json").read_text())
            self.assertEqual(manifest["id"], kind.replace("-", "_"))
            # The door mode (manifest v4, docs/madoverse/modes.md) gives turn_with_lid false and the far profile.
            self.assertEqual((manifest["schema_version"], manifest["experience"]), (4, {"mode": "door"}))
            self.assertNotIn("turn_with_lid", manifest)
            self.assertNotIn("eye_z_mode", manifest)
            self.assertEqual(manifest["screen_tilt_deg"], 0)
            c, s = math.cos(math.radians(-3)), math.sin(math.radians(-3))
            for row, want in zip(manifest["T_W_S"], [[1, 0, 0, 0], [0, c, -s, 0], [0, s, c, 0], [0, 0, 0, 1]]):
                for value, w in zip(row, want):
                    self.assertAlmostEqual(value, w, places=8)
            nodes = {n["id"]: n for n in manifest["nodes"]}
            self.assertEqual(nodes["sky"]["geometry"], "infinite_direction_background")
            self.assertEqual((nodes["far"]["geometry"], nodes["far"]["opaque"]), ("plane", False))
            corners = nodes["far"]["corners_m"]
            self.assertAlmostEqual(-(corners["bottom_left"][2] + corners["top_left"][2]) / 2, 1500, delta=1)
            self.assertTrue({"railing", "plants"} <= set(nodes))
            for path in ("media/far.png", "media/sky.png"):
                self.assertTrue((pack / path).is_file(), path)
            check = subprocess.run([str(WINDOW), "--validate-pack", str(pack), "--screens", str(SCREENS)], capture_output=True, text=True, timeout=300)
            self.assertEqual(check.returncode, 0, check.stdout + check.stderr)
            report = json.loads(check.stdout)
            self.assertEqual(report["issues"], [])
            self.assertEqual((report["experience"]["mode"], report["experience"]["source"], report["turn_with_lid"]), ("door", "pack", False))
            self.assertEqual(report["experience"]["axes"]["viewpoint_profile"], "far")
        run = subprocess.run([str(TOOL), "--screens", str(SCREENS), "--output", str(self.directory / "nofar"), "--kind", "door-sea"],
                             capture_output=True, text=True, timeout=60)
        self.assertNotEqual(run.returncode, 0, "a door pack needs --far and --sky")

    def test_refuses_bad_options(self):
        for extra in (["--tilt-deg", "60"], ["--depth-m", "0.05"], ["--nonsense", "1"]):
            run = subprocess.run([str(TOOL), "--screens", str(SCREENS), "--output", str(self.directory / "x"), *extra],
                                 capture_output=True, text=True, timeout=60)
            self.assertNotEqual(run.returncode, 0, extra)
        self.assertFalse((self.directory / "x").exists())


if __name__ == "__main__":
    unittest.main()
