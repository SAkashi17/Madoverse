#!/usr/bin/env python3
"""M7 checks (SPEC 10.4, 10.6): the depth-axis mode in the running Window and the eye tuning tool.

The Window runs with software EGL in mouse mode on a private loopback port with private runtime,
viewer and state files; no camera, display or browser. madoverse-eye-tune runs on its synthetic
recording (not a hardware measurement).
"""
import json
import subprocess
import sys
import tempfile
import shutil
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from madoverse_window_app_check import BINARY, ENV, ROOT, Server, small_screens  # noqa: E402

TUNE = ROOT / "build" / "madoverse-eye-tune"
CALIBRATE = ROOT / "build" / "madoverse-calibrate"


class Viewpoint(unittest.TestCase):
    def setUp(self):
        self.directory = Path(tempfile.mkdtemp(prefix="madoverse-viewpoint-"))

    def tearDown(self):
        shutil.rmtree(self.directory, ignore_errors=True)

    def eye_z(self, server, expected, timeout=5):
        """Waits until the published render eye has the expected z; returns that manifest."""
        def check():
            m = server.latest()[2]
            return m if m and abs(m["eye"]["render_eye_world_m"][2] - expected) < 1e-9 else None
        manifest = server.wait_for(check, timeout)
        self.assertIsNotNone(manifest, f"render eye z reaches {expected}")
        return manifest

    def test_t53_mode_setting_in_the_window(self):
        screens = small_screens("screens-l2.json", self.directory)
        runtime = self.directory / "runtime.json"
        runtime.write_text(json.dumps({"schema_version": 1, "app": "madoverse_window"}))
        viewer = self.directory / "viewer.json"
        run = subprocess.run([str(CALIBRATE), "viewer", "--output", str(viewer), "--eye-z-ref-m", "0.85"], capture_output=True, text=True, timeout=30)
        self.assertEqual(run.returncode, 0, run.stderr)
        self.assertEqual(json.loads(viewer.read_text()), {"schema_version": 1, "eye_z_ref_m": 0.85})
        self.assertEqual(subprocess.run([str(CALIBRATE), "viewer", "--output", str(viewer), "--eye-z-ref-m", "0.1"],
                                        capture_output=True, timeout=30).returncode, 1, "implausible distance refused")
        server = Server(screens, "--mode", "mouse", "--runtime", str(runtime), "--viewer", str(viewer))
        try:
            status = server.json("/api/v1/status")
            vp = status["viewpoint"]
            self.assertEqual((vp["eye_z_mode_setting"], vp["scene_z_mode"], vp["scene_z_mode_source"]), ("auto", "tracked", "builtin"),
                             "foundation_lab follows the estimated z")
            self.assertAlmostEqual(vp["eye_z_ref_m"], 0.85, places=12)
            self.assertEqual(vp["render_time_extrapolation_ms"], 100)
            self.assertEqual(server.request("/api/v1/eye?u=0.5&v=0.5", "POST")[0], 204)
            self.eye_z(server, 0.9)  # the mouse eye at the middle depth of the range, z tracked
            self.assertEqual(server.request("/api/v1/viewpoint", "POST", body={"eye_z_mode": "fixed"})[0], 204)
            saved = json.loads(runtime.read_text())
            self.assertEqual(saved["viewpoint"]["eye_z_mode"], "fixed", "the setting is kept in runtime.json")
            manifest = self.eye_z(server, 0.85)
            self.assertAlmostEqual(manifest["eye"]["render_eye_world_m"][0], 0.0, places=9, msg="x kept")
            status = server.wait_for(lambda: (lambda s: s if s["eye"]["z_mode"] == "fixed" and s["eye"]["z_blend"] == 1 else None)(
                server.json("/api/v1/status")))
            self.assertIsNotNone(status, "status shows the mode")
            self.assertAlmostEqual(status["eye"]["measured_world_m"][2], 0.9, places=9, msg="the input z is kept as measured")
            self.assertEqual(server.request("/api/v1/viewpoint", "POST", body={"eye_z_mode": "sideways"})[0], 400)
            self.assertEqual(server.request("/api/v1/viewpoint", "POST", body={"eye_z_mode": "fixed", "x": 1})[0], 400)
            self.assertEqual(server.request("/api/v1/viewpoint", "POST", body={"eye_z_mode": "smoothed"}, token=False)[0], 403)
            self.assertEqual(server.request("/api/v1/viewpoint", "POST", body={"eye_z_mode": "auto"})[0], 204)
            self.eye_z(server, 0.9)
        finally:
            self.assertEqual(server.stop()[0], 0)
        # The saved setting applies from the start.
        saved = json.loads(runtime.read_text())
        saved["viewpoint"]["eye_z_mode"] = "fixed"
        runtime.write_text(json.dumps(saved))
        server = Server(screens, "--mode", "mouse", "--runtime", str(runtime), "--viewer", str(viewer))
        try:
            self.assertEqual(server.json("/api/v1/status")["viewpoint"]["eye_z_mode_setting"], "fixed")
            self.assertEqual(server.request("/api/v1/eye?u=0.5&v=0.5", "POST")[0], 204)
            self.eye_z(server, 0.85)
        finally:
            self.assertEqual(server.stop()[0], 0)
        # The exact diagnostic eye ignores the mode; a replay refuses the setting.
        server = Server(screens, "--mode", "fixed", "--eye", "0.05,0.02,0.7", "--runtime", str(runtime))
        try:
            self.eye_z(server, 0.7)
        finally:
            self.assertEqual(server.stop()[0], 0)
        bad = self.directory / "bad-runtime.json"
        bad.write_text(json.dumps({"schema_version": 1, "viewpoint": {"eye_z_mode": "sometimes"}}))
        run = subprocess.run([str(BINARY), "--run", "--screens", str(screens), "--runtime", str(bad), "--frames", "1"],
                             capture_output=True, text=True, env=ENV, timeout=60)
        self.assertNotEqual(run.returncode, 0)
        self.assertIn("eye_z_mode", run.stderr)
        # The tuned filter settings are read from --tracking-config (SPEC 10.4); a broken file stops the start.
        run = subprocess.run([str(BINARY), "--run", "--screens", str(screens), "--frames", "1", "--tracking-config",
                              str(ROOT / "config/sample/tracking-runtime.json")], capture_output=True, text=True, env=ENV, timeout=60)
        self.assertEqual(run.returncode, 0, run.stderr)
        broken = json.loads((ROOT / "config/sample/tracking-runtime.json").read_text())
        broken["filter"]["beta"] = -1
        (self.directory / "tracking.json").write_text(json.dumps(broken))
        run = subprocess.run([str(BINARY), "--run", "--screens", str(screens), "--frames", "1", "--tracking-config",
                              str(self.directory / "tracking.json")], capture_output=True, text=True, env=ENV, timeout=60)
        self.assertNotEqual(run.returncode, 0)
        self.assertIn("beta", run.stderr)

    def test_t54_eye_tune_tool(self):
        report = self.directory / "tune.json"
        run = subprocess.run([str(TUNE), "--synthetic", "--screens", str(ROOT / "config/sample/madoverse/screens-l2.json"), "--output", str(report)],
                             capture_output=True, text=True, timeout=120)
        self.assertEqual(run.returncode, 0, run.stderr)
        data = json.loads(report.read_text())
        self.assertEqual(json.loads(run.stdout), data)
        self.assertIn("not a hardware measurement", data["input"]["source"])
        v = {x["name"]: x for x in data["variants"]}
        current = v["current_defaults"]
        self.assertGreater(current["stair_ratio"], 0.4, "30 Hz observations shown at 60 Hz without extrapolation: steps")
        for name, x in v.items():
            for key in ("static_jitter_mm", "lag_ms", "overshoot_mm", "stair_ratio"):
                self.assertIn(key, x, name)
            if name == "current_defaults":
                continue
            self.assertLess(x["stair_ratio"], 0.1, name + ": extrapolation fills the render cycles")
            self.assertLess(x["static_jitter_mm"]["z"], 1e-6, name + ": fixed z")
            self.assertLess(x["overshoot_mm"], 0.1, name + ": no overshoot")
        for cutoff in ("1", "0.5", "0.25"):
            lags = [v[f"cutoff_{cutoff}_beta_{b}"]["lag_ms"] for b in ("0", "0.04", "0.4", "4")]
            self.assertEqual(lags, sorted(lags, reverse=True), f"cutoff {cutoff}: a larger beta shortens the lag while moving")
        jitter = [v[f"cutoff_{c}_beta_0"]["static_jitter_mm"]["lateral"] for c in ("1", "0.5", "0.25")]
        self.assertEqual(jitter, sorted(jitter, reverse=True), "a lower min_cutoff lowers the jitter at rest")
        self.assertLess(v["cutoff_1_beta_0"]["static_jitter_mm"]["lateral"], current["static_jitter_mm"]["lateral"],
                        "fixed z removes the depth noise from the lateral jitter")
        variants = self.directory / "variants.json"
        variants.write_text(json.dumps({"variants": [{"name": "tracked_plain", "z_mode": "tracked", "extrapolation_ms": 0, "beta": 0}]}))
        run = subprocess.run([str(TUNE), "--synthetic", "--screens", str(ROOT / "config/sample/madoverse/screens-l2.json"),
                              "--variants", str(variants)], capture_output=True, text=True, timeout=60)
        self.assertEqual(run.returncode, 0, run.stderr)
        only = json.loads(run.stdout)["variants"]
        self.assertEqual([x["name"] for x in only], ["tracked_plain"])
        self.assertEqual(only[0]["settings"]["z_mode"], "tracked")
        self.assertEqual(subprocess.run([str(TUNE), "--screens", "x.json"], capture_output=True, timeout=10).returncode, 1, "input required")


if __name__ == "__main__":
    for binary in (BINARY, TUNE, CALIBRATE):
        if not binary.exists():
            sys.exit(f"{binary} is missing; run make first")
    unittest.main(verbosity=2)
