#!/usr/bin/env python3
"""Checks for the madoverse-window entry point (SPEC 19, M0 and M1).

Runs the built binary only: no camera, window, browser or network socket is opened.
The --doctor check forces Mesa's software renderer so the result does not depend on the
GPU; it is an environment check, not a hardware or performance result.
"""
import json
import os
import struct
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
BINARY = ROOT / "build" / "madoverse-window"
SAMPLES = {
    "madoverse/screens-one.json": ["A"],
    "madoverse/screens-l2.json": ["A", "B"],
    "madoverse/screens-flr.json": ["A", "B", "C"],
    "madoverse/screens-flrf.json": ["A", "B", "C", "D"],
}
LEGACY = {
    "one_screen.json": ["A"],
    "l_two.json": ["A", "B"],
    "front_left_right.json": ["A", "B", "C"],
    "front_left_right_floor.json": ["A", "B", "C", "D"],
}


def png_size(path):
    with open(path, "rb") as handle:
        header = handle.read(24)
    assert header[:8] == b"\x89PNG\r\n\x1a\n", path
    return struct.unpack(">II", header[16:24])


def run(*args, env=None):
    return subprocess.run([str(BINARY), *args], capture_output=True, text=True, timeout=60, env=env)


class MadoverseWindowEntry(unittest.TestCase):
    def test_version_and_help(self):
        version = run("--version")
        self.assertEqual(version.returncode, 0)
        self.assertTrue(version.stdout.startswith("madoverse-window "))
        self.assertEqual(run("--help").returncode, 0)

    def test_unknown_arguments_are_usage_errors(self):
        for args in ([], ["--camera"], ["--check-config"], ["--doctor", "extra"],
                     ["--diagnose-geometry", "x.json"], ["--diagnose-geometry", "x.json", "--output"],
                     ["--diagnose-geometry", "x.json", "--output", "d", "--eye", "0,0"],
                     ["--diagnose-geometry", "x.json", "--output", "d", "--eye", "0,0,nan"]):
            with self.subTest(args=args):
                result = run(*args)
                self.assertEqual(result.returncode, 1)
                self.assertIn("Exit codes", result.stderr)

    def test_sample_screens_for_one_to_four_surfaces(self):
        for samples, form in ((SAMPLES, "screens"), (LEGACY, "legacy_layout")):
            for name, ids in samples.items():
                with self.subTest(layout=name):
                    result = run("--check-config", str(ROOT / "config" / "sample" / name))
                    self.assertEqual(result.returncode, 0, result.stdout)
                    summary = json.loads(result.stdout)
                    self.assertTrue(summary["ok"])
                    self.assertEqual(summary["format"], form)
                    self.assertEqual(summary["world_anchor_surface_id"], "A")
                    self.assertEqual(summary["required_surface_ids"], ids)
                    self.assertEqual([s["id"] for s in summary["surfaces"]], ids)
                    self.assertFalse(summary["required_surface_missing"])
                    # Every sample surface faces the reference eye at [0, 0, 0.8].
                    for surface in summary["surfaces"]:
                        self.assertTrue(surface["renderable"], surface)

    def test_geometry_diagnostics_images(self):
        with tempfile.TemporaryDirectory() as directory:
            screens = ROOT / "config" / "sample" / "madoverse" / "screens-flrf.json"
            result = run("--diagnose-geometry", str(screens), "--output", directory, "--eye", "0.05,-0.02,0.9")
            self.assertEqual(result.returncode, 0, result.stderr)
            report = json.loads((Path(directory) / "diagnostics.json").read_text())
            self.assertEqual(report["eye_world_m"], [0.05, -0.02, 0.9])
            self.assertTrue(report["inside_observation_range"])
            self.assertEqual(report["images"], ["A.png", "B.png", "C.png", "D.png"])
            sizes = {"A": (960, 640), "B": (960, 640), "C": (960, 640), "D": (960, 960)}
            for name, size in sizes.items():
                self.assertEqual(png_size(Path(directory) / f"{name}.png"), size)

    def test_geometry_diagnostics_report_a_missing_required_surface(self):
        with tempfile.TemporaryDirectory() as directory:
            screens = ROOT / "config" / "sample" / "madoverse" / "screens-l2.json"
            # An eye behind the side window B: A is drawn, B is excluded with a reason.
            result = run("--diagnose-geometry", str(screens), "--output", directory, "--eye", "0.35,0,0.8")
            self.assertEqual(result.returncode, 2)
            report = json.loads((Path(directory) / "diagnostics.json").read_text())
            self.assertFalse(report["inside_observation_range"])
            self.assertTrue(report["required_surface_missing"])
            surfaces = {s["id"]: s for s in report["surfaces"]}
            self.assertTrue(surfaces["A"]["renderable"])
            self.assertFalse(surfaces["B"]["renderable"])
            self.assertIn("behind", surfaces["B"]["reason"])
            self.assertEqual(report["images"], ["A.png"])

    def test_invalid_layouts_are_rejected_with_a_reason(self):
        with tempfile.TemporaryDirectory() as directory:
            layout = json.loads((ROOT / "config" / "sample" / "madoverse" / "screens-l2.json").read_text())
            layout["surfaces"][1]["id"] = "A"  # duplicate stable ID
            duplicate = Path(directory) / "duplicate.json"
            duplicate.write_text(json.dumps(layout))
            cases = {duplicate: "Duplicate surface ID", Path(directory) / "missing.json": "Cannot read screens"}
            for path, reason in cases.items():
                with self.subTest(path=path.name):
                    result = run("--check-config", str(path))
                    self.assertEqual(result.returncode, 2)
                    summary = json.loads(result.stdout)
                    self.assertFalse(summary["ok"])
                    self.assertIn(reason, summary["error"])

    def test_doctor_with_software_renderer(self):
        env = dict(os.environ, LIBGL_ALWAYS_SOFTWARE="1", MESA_SHADER_CACHE_DISABLE="true")
        result = run("--doctor", env=env)
        report = json.loads(result.stdout)
        self.assertEqual(result.returncode, 0, result.stdout)
        self.assertTrue(report["ok"])
        self.assertFalse(report["camera_opened"])
        if report.get("platform") == "macos":  # Homebrew's OpenCV: headers and runtime agree
            self.assertEqual(report["opencv"]["runtime"], report["opencv"]["headers"])
        else:
            self.assertEqual(report["opencv"]["runtime"], "4.6.0")
        gl = report["gl"]
        self.assertTrue(gl["core_profile"])
        self.assertTrue(gl["software_renderer"], gl["renderer"])
        for key in ("fbo_rgba8", "readback_rgba8", "fbo_rgba16f", "pbo_readback_rgba16f"):
            self.assertTrue(gl[key], key)


if __name__ == "__main__":
    if not BINARY.exists():
        sys.exit(f"{BINARY} is missing; run make build/madoverse-window first")
    unittest.main(verbosity=2)
