"""scripts/make-screens.py builds the same corners as the SPEC 16.1 samples (no camera or GPU)."""
import json
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
SCRIPT = ROOT / "scripts" / "make-screens.py"
SAMPLES = ROOT / "config" / "sample" / "madoverse"
SIDE = ["600", "400", "960", "640", "10", "0", "0", "90"]


def generate(directory, name, *args):
    path = Path(directory) / name
    result = subprocess.run([sys.executable, str(SCRIPT), "--front", "600", "400", "960", "640", *args,
                             "--output", str(path)], capture_output=True, text=True, timeout=60)
    return result, path


class MakeScreens(unittest.TestCase):
    def assert_same_corners(self, generated, sample):
        mine = {s["id"]: s for s in json.loads(generated.read_text())["surfaces"]}
        reference = {s["id"]: s for s in json.loads((SAMPLES / sample).read_text())["surfaces"]}
        self.assertEqual(set(mine), set(reference))
        for identifier, surface in reference.items():
            for key in ("bottom_left_m", "bottom_right_m", "top_left_m"):
                for got, expected in zip(mine[identifier][key], surface[key]):
                    self.assertAlmostEqual(got, expected, places=9, msg=f"{identifier} {key}")

    def test_l_shape_and_three_screens_match_the_samples(self):
        with tempfile.TemporaryDirectory() as directory:
            result, path = generate(directory, "l2.json", "--right", *SIDE)
            self.assertEqual(result.returncode, 0, result.stderr + result.stdout)
            self.assert_same_corners(path, "screens-l2.json")
            self.assertEqual(json.loads(path.read_text())["adjacency"][0]["gap_m"], 0.01)
            result, path = generate(directory, "flr.json", "--right", *SIDE, "--left", *SIDE)
            self.assertEqual(result.returncode, 0, result.stderr + result.stdout)
            self.assert_same_corners(path, "screens-flr.json")

    def test_refuses_to_overwrite_and_rejects_invalid_angles(self):
        with tempfile.TemporaryDirectory() as directory:
            result, path = generate(directory, "l2.json", "--right", *SIDE)
            self.assertEqual(result.returncode, 0)
            again, _ = generate(directory, "l2.json", "--right", *SIDE)
            self.assertNotEqual(again.returncode, 0)
            self.assertIn("exists", again.stderr)
            bad = SIDE[:7] + ["10"]
            invalid, _ = generate(directory, "bad.json", "--right", *bad)
            self.assertNotEqual(invalid.returncode, 0)


if __name__ == "__main__":
    unittest.main()
