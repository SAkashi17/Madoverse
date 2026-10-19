#!/usr/bin/env python3
"""Checks for the madoverse-window M0 entry point (SPEC 19, M0).

Runs the built binary only: no camera, window, browser or network socket is opened.
The --doctor check forces Mesa's software renderer so the result does not depend on the
GPU; it is an environment check, not a hardware or performance result.
"""
import json
import os
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
BINARY = ROOT / "build" / "madoverse-window"
SAMPLES = {
    "one_screen.json": ["A"],
    "l_two.json": ["A", "B"],
    "front_left_right.json": ["A", "B", "C"],
    "front_left_right_floor.json": ["A", "B", "C", "D"],
}


def run(*args, env=None):
    return subprocess.run([str(BINARY), *args], capture_output=True, text=True, timeout=60, env=env)


class MadoverseWindowEntry(unittest.TestCase):
    def test_version_and_help(self):
        version = run("--version")
        self.assertEqual(version.returncode, 0)
        self.assertTrue(version.stdout.startswith("madoverse-window "))
        self.assertEqual(run("--help").returncode, 0)

    def test_unknown_arguments_are_usage_errors(self):
        for args in ([], ["--camera"], ["--check-config"], ["--doctor", "extra"]):
            with self.subTest(args=args):
                result = run(*args)
                self.assertEqual(result.returncode, 1)
                self.assertIn("Exit codes", result.stderr)

    def test_sample_layouts_for_one_to_four_surfaces(self):
        for name, ids in SAMPLES.items():
            with self.subTest(layout=name):
                result = run("--check-config", str(ROOT / "config" / "sample" / name))
                self.assertEqual(result.returncode, 0, result.stdout)
                summary = json.loads(result.stdout)
                self.assertTrue(summary["ok"])
                self.assertEqual([s["id"] for s in summary["surfaces"]], ids)
                # Every sample surface faces the reference eye at [0, 0, 0.8].
                for surface in summary["surfaces"]:
                    self.assertTrue(surface["renderable_at_reference_eye"], surface)

    def test_invalid_layouts_are_rejected_with_a_reason(self):
        with tempfile.TemporaryDirectory() as directory:
            layout = json.loads((ROOT / "config" / "sample" / "l_two.json").read_text())
            layout["surfaces"][1]["id"] = "A"  # duplicate stable ID
            duplicate = Path(directory) / "duplicate.json"
            duplicate.write_text(json.dumps(layout))
            cases = {duplicate: "Duplicate surface ID", Path(directory) / "missing.json": "Cannot read layout"}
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
