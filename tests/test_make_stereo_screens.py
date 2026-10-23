#!/usr/bin/env python3
"""scripts/make-stereo-screens.py (docs/madoverse/stereo-displays.md, chapter 3): the sample box comes out
of its measurements again, the displays are written per surface, a MacBook / MacBook / iPad box passes
the Window's check with every way the top picture can lie and with the side on either hand, and an
existing file is never overwritten. Private temporary directories; nothing is opened."""
import json
import math
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
SCRIPT = ROOT / "scripts" / "make-stereo-screens.py"
SAMPLE = ROOT / "config" / "sample" / "madoverse" / "screens-stereo.json"
WINDOW = ROOT / "build" / "madoverse-window"


def run(*args):
    return subprocess.run([sys.executable, str(SCRIPT), *map(str, args)], capture_output=True, text=True, timeout=60)


def normal(s):
    a, b, c = s["bottom_left_m"], s["bottom_right_m"], s["top_left_m"]
    u = [b[i] - a[i] for i in range(3)]
    v = [c[i] - a[i] for i in range(3)]
    n = [u[1] * v[2] - u[2] * v[1], u[2] * v[0] - u[0] * v[2], u[0] * v[1] - u[1] * v[0]]
    length = math.sqrt(sum(x * x for x in n))
    return [round(x / length, 6) + 0.0 for x in n]


class MakeStereoScreens(unittest.TestCase):
    def setUp(self):
        self.directory = Path(tempfile.mkdtemp(prefix="madoverse-stereo-screens-"))

    def tearDown(self):
        import shutil
        shutil.rmtree(self.directory, ignore_errors=True)

    def test_the_sample_box(self):
        out = self.directory / "screens.json"
        result = run("--front", 300, 300, 960, 960, "none", "--side", 300, 300, 960, 960, 10, 10, 0, "none",
                     "--top", 300, 300, 960, 960, 10, 10, 0, "none", "--output", out)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        made, sample = json.loads(out.read_text()), json.loads(SAMPLE.read_text())
        for m, s in zip(made["surfaces"], sample["surfaces"]):
            for key in ("bottom_left_m", "bottom_right_m", "top_left_m"):
                self.assertTrue(all(abs(x - y) < 1e-9 for x, y in zip(m[key], s[key])), (m["id"], key, m[key], s[key]))
            self.assertNotIn("display", m)
        self.assertEqual(made["reference_eye_world_m"], sample["reference_eye_world_m"])
        self.assertEqual(made["observation_volume_m"], sample["observation_volume_m"])
        self.assertEqual([(a["surface_a"], a["edge_a"], a["surface_b"], a["edge_b"]) for a in made["adjacency"]],
                         [(a["surface_a"], a["edge_a"], a["surface_b"], a["edge_b"]) for a in sample["adjacency"]])
        for a in made["adjacency"]:
            self.assertAlmostEqual(a["gap_m"], 0.014142, places=5)

    def test_macbooks_and_an_ipad(self):
        # A MacBook Pro 14 (whole panel), an AirPlay receiver showing a 16:10 picture, an iPad in Sidecar.
        for side in ("right", "left"):
            for up in ("away", "toward", "right", "left"):
                out = self.directory / f"box-{side}-{up}.json"
                result = run("--front", 302.4, 196.4, 1512, 982, "builtin", "--side", 286.0, 178.8, 1440, 900, 12, 15, -4, "name:MacBook Air",
                             "--top", 247.6, 178.5, 1194, 861, 8, 12, 20, "uuid:9F1E2D3C-BBBB-4C4C-9D9D-FEDCBA987654",
                             "--side-on", side, "--top-up", up, "--output", out)
                self.assertEqual(result.returncode, 0, (side, up, result.stdout, result.stderr))
                made = json.loads(out.read_text())
                a, b, c = made["surfaces"]
                self.assertEqual((a["display"], b["display"], c["display"]),
                                 ({"builtin": True}, {"name": "MacBook Air"}, {"uuid": "9F1E2D3C-BBBB-4C4C-9D9D-FEDCBA987654"}))
                self.assertEqual(normal(a), [0, 0, 1])
                self.assertEqual(normal(b), [1, 0, 0] if side == "right" else [-1, 0, 0])
                self.assertEqual(normal(c), [0, 1, 0], "the top faces up")
                self.assertEqual(c["output_size_px"], [1194, 861])
                # C's front edge lies 12 mm behind A's glass, 8 mm above A's top edge.
                corners = [c["bottom_left_m"], c["bottom_right_m"], c["top_left_m"]]
                self.assertAlmostEqual(max(p[2] for p in corners), -0.012, places=6)
                self.assertTrue(all(abs(p[1] - (0.0982 + 0.008)) < 1e-6 for p in corners))
                eye = made["reference_eye_world_m"]
                self.assertTrue(eye[0] > 0.3 if side == "right" else eye[0] < -0.3)
                if WINDOW.exists():
                    check = json.loads(subprocess.run([str(WINDOW), "--check-config", str(out)], capture_output=True, text=True).stdout)
                    self.assertTrue(check["ok"], check)
                    self.assertFalse(check["required_surface_missing"], "the reference eye sees all three")
                    self.assertEqual([s["display"] for s in check["surfaces"]], [a["display"], b["display"], c["display"]])

    def test_refusals(self):
        out = self.directory / "x.json"
        good = ["--front", 300, 300, 960, 960, "builtin", "--side", 300, 300, 960, 960, 10, 10, 0, "name:B", "--top", 300, 300, 960, 960, 10, 10, 0, "name:C"]
        self.assertEqual(run(*good, "--output", out).returncode, 0)
        again = run(*good, "--output", out)
        self.assertNotEqual(again.returncode, 0)
        self.assertIn("exists", again.stderr)
        bad = list(good)
        bad[14] = "screen:B"
        self.assertIn("DISPLAY must be", run(*bad, "--output", self.directory / "y.json").stderr)
        bad = list(good)
        bad[11] = -1
        self.assertIn("GAP", run(*bad, "--output", self.directory / "z.json").stderr)
        # The same display for two surfaces is refused by the Window's check.
        if WINDOW.exists():
            same = list(good)
            same[23] = "name:B"
            result = run(*same, "--output", self.directory / "same.json")
            self.assertNotEqual(result.returncode, 0)
            self.assertIn("share one display", result.stdout)


if __name__ == "__main__":
    unittest.main(verbosity=2)
