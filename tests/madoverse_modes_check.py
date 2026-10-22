#!/usr/bin/env python3
"""Experience modes (docs/madoverse/modes.md): the Window reports the active pack's mode and applies
its viewpoint profile (runtime viewpoint_profiles) when the scene changes.

The Window runs with software EGL in mouse mode on a private loopback port, with a private library
(packs from build/madoverse-make-miniature), runtime and state; no camera, display or browser.
"""
import json
import shutil
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from madoverse_miniature_check import TOOL, write_png  # noqa: E402
from madoverse_window_app_check import Server, small_screens  # noqa: E402


class Modes(unittest.TestCase):
    def setUp(self):
        self.directory = Path(tempfile.mkdtemp(prefix="madoverse-modes-"))
        self.screens = small_screens("screens-one.json", self.directory)
        self.library = self.directory / "library"
        far, sky = self.directory / "far.png", self.directory / "sky.png"
        write_png(far, 160, 90, (90, 120, 160))
        write_png(sky, 128, 64, (150, 170, 200))
        for extra in ([], ["--kind", "door-fuji", "--far", str(far), "--sky", str(sky)]):
            run = subprocess.run([str(TOOL), "--screens", str(self.screens), "--library", str(self.library), *extra],
                                 capture_output=True, text=True, timeout=120)
            self.assertEqual(run.returncode, 0, run.stderr)

    def tearDown(self):
        shutil.rmtree(self.directory, ignore_errors=True)

    def show(self, server, pack_id):
        """Activates a library pack; returns the status once it is the active scene."""
        self.assertEqual(server.request("/api/v1/scenes/activate", "POST", body={"pack_id": pack_id})[0], 202)
        status = server.wait_for(lambda: (lambda s: s if s["scene"]["pack_id"] == pack_id else None)(server.json("/api/v1/status")), 60)
        self.assertIsNotNone(status, f"{pack_id} becomes the active scene")
        return status

    def test_profiles_follow_the_mode(self):
        runtime = self.directory / "runtime.json"
        runtime.write_text(json.dumps({
            "schema_version": 1, "app": "madoverse_window",
            "viewpoint": {"z_smoothed_gain": 0.5},
            "viewpoint_profiles": {"far": {"eye_z_mode": "fixed"}, "near": {"eye_z_mode": "smoothed", "z_smoothed_gain": 1, "gain": [1.2, 1, 1]}},
        }))
        server = Server(self.screens, "--mode", "mouse", "--runtime", str(runtime), "--library", str(self.library))
        try:
            status = server.json("/api/v1/status")
            self.assertEqual([m["id"] for m in status["experience_modes"]], ["door", "peek", "surround", "trick"])
            self.assertIsNone(status["scene"]["experience"], "the built-in lab has no mode")
            self.assertEqual(status["viewpoint"]["profile"], "")

            peek = self.show(server, "miniature_island")
            self.assertEqual((peek["scene"]["experience"]["mode"], peek["scene"]["experience"]["source"], peek["scene"]["experience"]["surfaces_ok"]),
                             ("peek", "pack", True))
            vp = peek["viewpoint"]
            self.assertEqual((vp["profile"], vp["scene_z_mode"], vp["scene_z_mode_source"]), ("near", "smoothed", "mode"))
            self.assertEqual((vp["z_smoothed_gain"], vp["gain"]), (1, [1.2, 1, 1]), "the near profile over viewpoint")
            manifest = server.wait_for(lambda: (lambda m: m if m and m["eye"]["gain"] == [1.2, 1, 1] else None)(server.latest()[2]))
            self.assertIsNotNone(manifest, "the eye is drawn with the profile's gain")

            # The user's change of a key the profile sets goes to the profile (and is saved there).
            self.assertEqual(server.request("/api/v1/viewpoint", "POST", body={"gain": [1.4, 1, 1]})[0], 204)
            saved = json.loads(runtime.read_text())
            self.assertEqual((saved["viewpoint_profiles"]["near"]["gain"], saved["viewpoint"]["gain"]), ([1.4, 1, 1], [1.4, 1, 1]))
            self.assertEqual(saved["viewpoint_profiles"]["far"], {"eye_z_mode": "fixed"}, "other profiles are kept as written")

            door = self.show(server, "door_fuji")
            self.assertEqual(door["scene"]["experience"]["mode"], "door")
            vp = door["viewpoint"]
            self.assertEqual((vp["profile"], vp["scene_z_mode"], vp["scene_z_mode_source"]), ("far", "fixed", "mode"))
            self.assertEqual(vp["z_smoothed_gain"], 0.5, "far does not set the gain of z: viewpoint's")
            fixed = server.wait_for(lambda: (lambda s: s if s["eye"]["z_mode"] == "fixed" else None)(server.json("/api/v1/status")))
            self.assertIsNotNone(fixed, "the door scene is drawn with z fixed")

            # The user's eye_z_mode (not auto) wins over every profile (SPEC 10.6).
            self.assertEqual(server.request("/api/v1/viewpoint", "POST", body={"eye_z_mode": "tracked"})[0], 204)
            tracked = server.wait_for(lambda: (lambda s: s if s["eye"]["z_mode"] == "tracked" else None)(server.json("/api/v1/status")))
            self.assertIsNotNone(tracked, "the user's override wins")
        finally:
            self.assertEqual(server.stop()[0], 0)


if __name__ == "__main__":
    unittest.main()
