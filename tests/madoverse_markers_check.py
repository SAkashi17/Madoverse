#!/usr/bin/env python3
"""Printable markers for the stereo mode's box (M14, docs/madoverse/phone-markers.md):
build/madoverse-make-markers writes a vector PDF at the physical size, one PNG per marker, and with
--check renders the same drawing and finds every marker with OpenCV's ArUco detector.

Runs in a private temporary directory; no camera, display, browser or network. Without ArUco in
OpenCV (Ubuntu's 4.6 without opencv_contrib) the check reports not_run.
"""
import re
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
TOOL = ROOT / "build" / "madoverse-make-markers"
LAYOUT = ROOT / "config" / "sample" / "madoverse" / "markers-stereo.json"
MM_TO_PT = 72 / 25.4


def run(*args):
    return subprocess.run([str(TOOL), *map(str, args)], capture_output=True, text=True, timeout=120)


class MarkersCheck(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory(prefix="madoverse-markers-")
        self.out = Path(self.tmp.name)

    def tearDown(self):
        self.tmp.cleanup()

    def test_sample_layout(self):
        result = run("--layout", LAYOUT, "--output", self.out / "a", "--check")
        self.assertEqual(result.returncode, 0, result.stderr + result.stdout)
        self.assertIn("29 markers (aruco_4x4_50) on 2 page(s), a4", result.stdout)
        self.assertEqual(len(re.findall(r"check page \d: (\d+)/\1 markers found", result.stdout)), 2, result.stdout)
        errors = [float(e) for e in re.findall(r"corner error max ([0-9.]+) px", result.stdout)]
        self.assertTrue(errors and max(errors) <= 0.5, result.stdout)
        pdf = (self.out / "a" / "markers.pdf").read_bytes()
        self.assertTrue(pdf.startswith(b"%PDF-1.4\n") and pdf.rstrip().endswith(b"%%EOF"))
        self.assertEqual(pdf.count(b"/Type /Page /Parent"), 2)
        # A4 in points, so a printer at 100 % gives the physical size.
        self.assertIn(b"/MediaBox [0 0 595.2756 841.8898]", pdf)
        # The 3 cm markers: a 6 x 6 cell pattern, 5 mm cells (14.173 pt), drawn as filled rectangles.
        self.assertIn(b"14.173", pdf)
        self.assertIn(b"(id 7 | desk in front of A 3 | 30.0 mm) Tj", pdf)
        self.assertEqual(len(list((self.out / "a").glob("marker-*.png"))), 29)
        self.assertTrue((self.out / "a" / "page-1.png").exists() and (self.out / "a" / "page-2.png").exists())

        # The same input gives the same bytes (no dates in the PDF).
        again = run("--layout", LAYOUT, "--output", self.out / "b")
        self.assertEqual(again.returncode, 0, again.stderr)
        self.assertEqual((self.out / "b" / "markers.pdf").read_bytes(), pdf)

    def test_ids_and_paper(self):
        result = run("--ids", "0-3,10", "--size-mm", "45", "--dictionary", "apriltag_36h11", "--paper", "letter",
                     "--output", self.out / "c", "--check")
        self.assertEqual(result.returncode, 0, result.stderr + result.stdout)
        self.assertIn("5 markers (apriltag_36h11) on 1 page(s), letter", result.stdout)
        self.assertIn(b"/MediaBox [0 0 612.0000 792.0000]", (self.out / "c" / "markers.pdf").read_bytes())

    def test_rejected(self):
        cases = [
            (["--output", self.out / "d"], "usage"),
            (["--layout", LAYOUT, "--ids", "1", "--output", self.out / "d"], "usage"),
            (["--layout", LAYOUT, "--size-mm", "30", "--output", self.out / "d"], "comes from the layout"),
            (["--ids", "0-3", "--size-mm", "2", "--output", self.out / "d"], "5 to 180"),
            (["--ids", "0,0", "--size-mm", "30", "--output", self.out / "d"], "distinct"),
            (["--ids", "50", "--size-mm", "30", "--output", self.out / "d"], "outside aruco_4x4_50"),
            (["--ids", "1", "--size-mm", "30", "--dictionary", "qr", "--output", self.out / "d"], "unknown dictionary"),
            (["--ids", "1", "--size-mm", "30", "--paper", "a3", "--output", self.out / "d"], "a4 or letter"),
            (["--ids", "1", "--size-mm", "190", "--output", self.out / "d"], "5 to 180"),
        ]
        for args, fragment in cases:
            result = run(*args)
            self.assertNotEqual(result.returncode, 0, args)
            self.assertIn(fragment, result.stderr, args)
        self.assertFalse((self.out / "d" / "markers.pdf").exists())


def main():
    if not TOOL.exists():
        print(f"missing {TOOL}; run make build/madoverse-make-markers", file=sys.stderr)
        return 1
    with tempfile.TemporaryDirectory(prefix="madoverse-markers-probe-") as probe_dir:
        probe = run("--ids", "0", "--size-mm", "30", "--output", probe_dir)
    if "has no ArUco" in probe.stderr:
        print("madoverse markers: not_run (this OpenCV has no ArUco: OpenCV 4.7+, or opencv_contrib's aruco with 4.6)")
        return 0
    suite = unittest.defaultTestLoader.loadTestsFromTestCase(MarkersCheck)
    result = unittest.TextTestRunner(verbosity=1).run(suite)
    if result.wasSuccessful():
        print("madoverse markers: %d checks passed (printable markers, synthetic detection)" % result.testsRun)
        return 0
    return 1


if __name__ == "__main__":
    sys.exit(main())
