#!/usr/bin/env python3
"""M11: the everyday launcher (bin/madoverse). Units are written into a private directory and
checked with systemd-analyze; no service is installed, reloaded or started, and no browser opens."""
import json
import os
import shutil
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
LAUNCHER = ROOT / "bin" / "madoverse"


class Launcher(unittest.TestCase):
    def setUp(self):
        self.directory = Path(tempfile.mkdtemp(prefix="madoverse-launcher-"))
        self.env = {**os.environ, "XDG_CONFIG_HOME": str(self.directory / "config")}

    def tearDown(self):
        shutil.rmtree(self.directory, ignore_errors=True)

    def install(self, *extra):
        units = self.directory / "units"
        run = subprocess.run([sys.executable, str(LAUNCHER), "install", "--unit-dir", str(units), "--no-reload", *extra],
                             env=self.env, capture_output=True, text=True, timeout=60)
        self.assertEqual(run.returncode, 0, run.stderr)
        return {p.stem: p.read_text() for p in units.glob("*.service")}

    def exec_start(self, unit):
        return next(line for line in unit.splitlines() if line.startswith("ExecStart=")).split("=", 1)[1].split()

    def test_units_for_mouse_and_camera(self):
        units = self.install("--screens", "config/sample/madoverse/screens-l2.json", "--library", "lib")
        self.assertEqual(set(units), {"madoverse-window", "madoverse-studio"})
        window = self.exec_start(units["madoverse-window"])
        self.assertEqual(window[0], str(ROOT / "build" / "madoverse-window"))
        self.assertIn("--serve", window)
        self.assertEqual(window[window.index("--screens") + 1], str((Path.cwd() / "config/sample/madoverse/screens-l2.json").resolve()),
                         "absolute paths: systemd starts in another directory")
        self.assertEqual(window[window.index("--mode") + 1], "mouse", "no cameras.json: the mouse")
        self.assertIn("Restart=on-failure", units["madoverse-window"])
        self.assertIn("Nice=10", units["madoverse-studio"], "the Studio yields to the Window (SPEC 3.2)")
        self.assertIn("madoverse-studio serve", units["madoverse-studio"])
        cameras = self.directory / "config" / "madoverse" / "cameras.json"
        cameras.parent.mkdir(parents=True)
        cameras.write_text(json.dumps({"schema_version": 1}))
        window = self.exec_start(self.install()["madoverse-window"])
        self.assertEqual(window[window.index("--mode") + 1], "camera")
        self.assertEqual(window[window.index("--cameras") + 1], str(cameras.resolve()))
        release = "2023mar" if sys.platform == "darwin" else "2022mar"  # what the Window's OpenCV reads
        self.assertTrue(window[window.index("--model") + 1].endswith(f"face_detection_yunet_{release}.onnx"))
        verify = shutil.which("systemd-analyze")
        if verify:
            run = subprocess.run([verify, "--user", "verify", *[str(p) for p in (self.directory / "units").glob("*.service")]],
                                 capture_output=True, text=True, timeout=60)
            self.assertEqual(run.returncode, 0, run.stderr)

    def test_urls_without_a_window(self):
        runtime = self.directory / "config" / "madoverse" / "runtime.json"
        runtime.parent.mkdir(parents=True)
        runtime.write_text(json.dumps({"schema_version": 1, "listen": {"port": 9}}))
        run = subprocess.run([sys.executable, str(LAUNCHER), "urls"], env=self.env, capture_output=True, text=True, timeout=30)
        self.assertEqual(run.returncode, 0)
        self.assertIn("control: http://127.0.0.1:9/control", run.stdout, "the port from runtime.json")
        self.assertIn("not answering", run.stdout)


if __name__ == "__main__":
    unittest.main(verbosity=2)
