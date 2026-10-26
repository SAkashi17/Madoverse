#!/usr/bin/env python3
"""Experience modes (SPEC 2.4, 6.9, 14.1, 16.2; M13): the Window's two modes, the window mode and the
stereo mode. The library and N/P only show the current mode's packs, a pack of the other mode is
refused (409), POST /api/v1/experience switches the mode in the black (the mode's screens and eye
source) and refuses a mode that cannot be chosen with the reason, /api/v1/status reports the mode,
and each mode's viewpoint profile applies. The stereo mode's eye is the phone (M14,
madoverse_phone_check.py); without a phone it is the stereo screens' reference eye.

The Window runs with software EGL (the GPU on macOS) in mouse mode on a private loopback port, with a
private library (build/madoverse-make-miniature and a small hand-made stereo pack), runtime and state;
no camera, display, browser or LAN listener.
"""
import json
import shutil
import subprocess
import sys
import tempfile
import time
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from madoverse_miniature_check import TOOL, write_png  # noqa: E402
from madoverse_window_app_check import BINARY, ENV, Server, small_screens  # noqa: E402


def write_stereo_pack(library, pack_id="stereo_lab"):
    """A small stereo-mode pack (manifest v4): a sky and two planes 5 m and 3 m behind the front surface."""
    root = Path(library) / pack_id / "1"
    (root / "media").mkdir(parents=True)
    write_png(root / "media" / "sky.png", 128, 64, (120, 150, 200))
    write_png(root / "media" / "plate.png", 64, 32, (200, 120, 60))
    (root / "manifest.json").write_text(json.dumps({
        "schema_version": 4, "id": pack_id, "version": 1, "title": "stereo lab", "representation": "layered_scene_image", "depth_level": "D2",
        "origin": "authored", "world_units": "meters", "experience": {"mode": "stereo"},
        "supported_eye_volume": {"min_m": [-1, -1, 0.2], "max_m": [1, 1, 2]},
        "assets": [{"id": "sky", "kind": "image", "path": "media/sky.png", "projection": "equirectangular_360x180"},
                   {"id": "plate", "kind": "image", "path": "media/plate.png"}],
        "nodes": [{"id": "sky", "geometry": "infinite_direction_background", "asset_id": "sky"},
                  {"id": "plate", "geometry": "plane", "asset_id": "plate",
                   "corners_m": {"bottom_left": [-2, -1, -5], "bottom_right": [2, -1, -5], "top_left": [-2, 1, -5]}},
                  {"id": "near", "geometry": "plane", "asset_id": "plate",
                   "corners_m": {"bottom_left": [-0.5, -0.6, -3], "bottom_right": [0.5, -0.6, -3], "top_left": [-0.5, -0.4, -3]}}]}))
    return root


class Modes(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.shared = Path(tempfile.mkdtemp(prefix="madoverse-modes-library-"))
        cls.library = cls.shared / "library"
        screens = small_screens("screens-one.json", cls.shared)
        far, sky = cls.shared / "far.png", cls.shared / "sky.png"
        write_png(far, 160, 90, (90, 120, 160))
        write_png(sky, 128, 64, (150, 170, 200))
        for extra in ([], ["--kind", "door-fuji", "--far", str(far), "--sky", str(sky)]):
            run = subprocess.run([str(TOOL), "--screens", str(screens), "--library", str(cls.library), *extra], capture_output=True, text=True, timeout=120)
            assert run.returncode == 0, run.stderr
        write_stereo_pack(cls.library)

    @classmethod
    def tearDownClass(cls):
        shutil.rmtree(cls.shared, ignore_errors=True)

    def setUp(self):
        self.directory = Path(tempfile.mkdtemp(prefix="madoverse-modes-"))
        self.env = dict(ENV, XDG_STATE_HOME=str(self.directory / "state"))
        self.screens = small_screens("screens-one.json", self.directory)
        self.box = small_screens("screens-flr.json", self.directory, "screens-stereo.json")  # three surfaces (synthetic)

    def tearDown(self):
        shutil.rmtree(self.directory, ignore_errors=True)

    def runtime(self, **settings):
        path = self.directory / "runtime.json"
        path.write_text(json.dumps({"schema_version": 1, "app": "madoverse_window", **settings}))
        return path

    def server(self, runtime, *extra):
        return Server(self.screens, "--mode", "mouse", "--runtime", str(runtime), "--library", str(self.library), "--audio-backend", "none",
                      *extra, env=self.env)

    def show(self, server, pack_id):
        """Activates a library pack; returns the status once it is the active scene."""
        self.assertEqual(server.request("/api/v1/scenes/activate", "POST", body={"pack_id": pack_id})[0], 202)
        status = server.wait_for(lambda: (lambda s: s if s["scene"]["pack_id"] == pack_id else None)(server.json("/api/v1/status")), 60)
        self.assertIsNotNone(status, f"{pack_id} becomes the active scene")
        return status

    def switch(self, server, mode):
        status, _, body = server.request("/api/v1/experience", "POST", body={"mode": mode})
        self.assertEqual(status, 202, body)
        reply = json.loads(body)
        done = server.wait_for(lambda: (lambda s: s if s["experience"]["mode"] == mode and s["scene"]["pack_id"] == reply["pack_id"] else None)(
            server.json("/api/v1/status")), 60)
        self.assertIsNotNone(done, f"the {mode} mode with {reply['pack_id']}")
        return reply, done

    def listed(self, server, everything=False):
        return [s["pack_id"] for s in server.json("/api/v1/scenes" + ("?all=1" if everything else ""))["scenes"]]

    def test_the_two_modes_and_the_library(self):
        server = self.server(self.runtime())
        try:
            status = server.json("/api/v1/status")
            e = status["experience"]
            self.assertEqual((e["mode"], e["title"], e["surfaces_required"], e["surfaces"], e["surfaces_ok"], e["eye_source"], e["eye_input"]),
                             ("window", "窓モード", 1, 1, True, "face", "mouse"))
            self.assertEqual((e["phone"], e["game"], e["switching"]), (None, None, False))
            self.assertNotIn("experience_modes", status, "the prototype's list is gone")
            modes = {m["id"]: m for m in e["modes"]}
            self.assertEqual(list(modes), ["window", "stereo"], "only two modes (SPEC 0.1)")
            self.assertTrue(modes["window"]["current"] and modes["window"]["available"])
            self.assertEqual((modes["stereo"]["available"], modes["stereo"]["reason_code"], modes["stereo"]["surfaces_required"]), (False, "no_screens", 2))
            self.assertIn("experience_screens.stereo", modes["stereo"]["reason"], "the reason says what is missing")
            # The words of the app's mode screen come from the Window's mode definitions (mode.cpp).
            self.assertEqual((modes["window"]["title_en"], modes["stereo"]["title_en"]), ("Window", "Stereo"))
            self.assertTrue(all(len(m["description"]) > 20 for m in modes.values()), "each mode says what it is")
            self.assertEqual((modes["window"]["eye_source"], modes["stereo"]["eye_source"]), ("face", "phone"))

            # The library and N/P: the window mode's packs only; ?all=1 shows every mode's.
            self.assertEqual(sorted(self.listed(server)), ["door_fuji", "foundation_lab", "miniature_island"])
            self.assertIn("stereo_lab", self.listed(server, everything=True))
            scenes = {s["pack_id"]: s for s in server.json("/api/v1/scenes?all=1")["scenes"]}
            self.assertEqual((scenes["stereo_lab"]["experience"], scenes["door_fuji"]["experience"]), ("stereo", "window"))
            # A pack of the other mode is refused (409); nothing changes.
            code, _, body = server.request("/api/v1/scenes/activate", "POST", body={"pack_id": "stereo_lab"})
            self.assertEqual(code, 409, body)
            self.assertIn("stereo mode", json.loads(body)["error"])
            island = self.show(server, "miniature_island")
            self.assertEqual(island["scene"]["experience"], {"mode": "window", "source": "pack", "game_file": ""})
            seen = set()
            for _ in range(4):
                before = server.json("/api/v1/status")["scene"]["transition"]["commits"]
                self.assertEqual(server.request("/api/v1/scenes/step", "POST", body={"step": 1})[0], 202)
                after = server.wait_for(lambda: (lambda s: s if s["scene"]["transition"]["commits"] > before else None)(server.json("/api/v1/status")), 30)
                self.assertIsNotNone(after)
                seen.add(after["scene"]["pack_id"])
            self.assertEqual(seen, {"door_fuji", "miniature_island"}, "N/P step through the window mode's packs only")

            # The stereo mode cannot be chosen without its screens: 409 with the reason, nothing changes.
            code, _, body = server.request("/api/v1/experience", "POST", body={"mode": "stereo"})
            self.assertEqual(code, 409, body)
            self.assertEqual(json.loads(body)["reason_code"], "no_screens")
            self.assertEqual(server.request("/api/v1/experience", "POST", body={"mode": "window"})[0], 200, "the current mode: nothing to do")
            for bad in ({"mode": "door"}, {"mode": "stereo", "x": 1}, {}, {"mode": 3}):
                self.assertEqual(server.request("/api/v1/experience", "POST", body=bad)[0], 400, bad)
            # State-changing requests pass the Host, Origin and token checks (SPEC 7.2).
            self.assertEqual(server.request("/api/v1/experience", "POST", body={"mode": "stereo"}, token=False)[0], 403)
            self.assertEqual(server.request("/api/v1/experience", "POST", body={"mode": "stereo"}, headers={"Origin": "http://example.com"})[0], 403)
            self.assertEqual(server.request("/api/v1/experience", "POST", body={"mode": "stereo"}, headers={"Host": "example.com"})[0], 403)
            self.assertEqual(server.json("/api/v1/status")["experience"]["mode"], "window")
        finally:
            self.assertEqual(server.stop()[0], 0)

    def test_switching_modes(self):
        # Three surfaces but no phone settings: still not available (SPEC 14.1).
        server = self.server(self.runtime(experience_screens={"stereo": "screens-stereo.json"}))
        try:
            code, _, body = server.request("/api/v1/experience", "POST", body={"mode": "stereo"})
            self.assertEqual((code, json.loads(body)["reason_code"]), (409, "no_phone_settings"), body)
        finally:
            self.assertEqual(server.stop()[0], 0)
        # Too few surfaces for the stereo mode.
        server = self.server(self.runtime(experience_screens={"stereo": "screens.json"}, phone={"enabled": True, "interface": "lo0"}))
        try:
            stereo = {m["id"]: m for m in server.json("/api/v1/status")["experience"]["modes"]}["stereo"]
            self.assertEqual((stereo["available"], stereo["reason_code"], stereo["surfaces"]), (False, "too_few_surfaces", 1))
        finally:
            self.assertEqual(server.stop()[0], 0)

        runtime = self.runtime(experience_screens={"stereo": "screens-stereo.json"}, phone={"enabled": True, "interface": "lo0"},
                               viewpoint={"gain": [1.3, 1, 1]})
        server = self.server(runtime)
        try:
            self.show(server, "door_fuji")
            window_eye = server.json("/api/v1/status")["experience"]
            self.assertTrue({m["id"]: m for m in window_eye["modes"]}["stereo"]["available"])
            # To the stereo mode: its screens (three surfaces, a new surface set) and its first pack, in the black.
            before = server.json("/api/v1/status")
            reply, status = self.switch(server, "stereo")
            self.assertEqual(reply["pack_id"], "stereo_lab", "the stereo mode's first pack")
            e = status["experience"]
            self.assertEqual((e["surfaces"], e["surfaces_ok"], e["eye_source"], e["eye_input"], e["switches"]), (3, True, "phone", "phone", 1))
            # stereo_lab has no trick.json: no game (M15; a pack with one shows its figures, madoverse_game_check.py).
            self.assertEqual((e["phone"]["state"], e["phone"]["listening"], e["game"]["state"]), ("phone_disconnected", False, "none"))
            self.assertEqual([s["id"] for s in status["surfaces"]], ["A", "B", "C"])
            self.assertGreater(int(status["screens"]["surface_set_generation"]), int(before["screens"]["surface_set_generation"]))
            self.assertTrue(e["screens"].endswith("screens-stereo.json"))
            box = json.loads(self.box.read_text())
            manifest = server.wait_for(lambda: (lambda m: m if m and m["content"]["pack_id"] == "stereo_lab" else None)(server.latest()[2]), 20)
            self.assertIsNotNone(manifest)
            self.assertEqual([s["id"] for s in manifest["surfaces"]], ["A", "B", "C"], "a complete frame set of the three surfaces")
            for a, b in zip(manifest["eye"]["render_eye_world_m"], box["reference_eye_world_m"]):
                self.assertAlmostEqual(a, b, places=6, msg="no phone (and no markers' layout here): the stereo screens' reference eye")
            self.assertEqual(manifest["eye"]["gain"], [1, 1, 1], "no viewpoint gain in the stereo mode (SPEC 10.7)")
            # In the stereo mode the library is the stereo mode's; a window pack is refused.
            self.assertEqual(sorted(self.listed(server)), ["foundation_lab", "stereo_lab"])
            self.assertEqual(server.request("/api/v1/scenes/activate", "POST", body={"pack_id": "door_fuji"})[0], 409)
            self.assertEqual(server.json("/api/v1/scenes")["experience"], "stereo")
            # Back to the window mode: its screens, the face's input, and the scene it showed last.
            reply, status = self.switch(server, "window")
            self.assertEqual(reply["pack_id"], "door_fuji", "the window mode's last scene again")
            e = status["experience"]
            self.assertEqual((e["surfaces"], e["eye_input"], e["phone"], e["switches"]), (1, "mouse", None, 2))
            self.assertEqual([s["id"] for s in status["surfaces"]], ["A"])
            manifest = server.wait_for(lambda: (lambda m: m if m and m["content"]["pack_id"] == "door_fuji" and m["eye"]["gain"] == [1.3, 1, 1] else None)(
                server.latest()[2]), 20)
            self.assertIsNotNone(manifest, "the window mode's gain again")
        finally:
            self.assertEqual(server.stop()[0], 0)
        state = json.loads((self.directory / "state" / "madoverse" / "window-state.json").read_text())
        self.assertEqual((state["last_scenes"]["window"]["pack_id"], state["last_scenes"]["stereo"]["pack_id"], state["last_scene"]["pack_id"]),
                         ("door_fuji", "stereo_lab", "door_fuji"), "each mode remembers its scene")

        # Starting in the stereo mode (runtime experience): its last scene; --experience asks for it explicitly.
        server = self.server(self.runtime(experience="stereo", experience_screens={"stereo": "screens-stereo.json"},
                                          phone={"enabled": True, "interface": "lo0"}))
        try:
            status = server.wait_for(lambda: (lambda s: s if s["scene"]["pack_id"] == "stereo_lab" else None)(server.json("/api/v1/status")), 30)
            self.assertIsNotNone(status, "the stereo mode's remembered scene at start")
            self.assertEqual((status["experience"]["mode"], status["experience"]["surfaces"]), ("stereo", 3))
        finally:
            self.assertEqual(server.stop()[0], 0)
        # A start mode that cannot be chosen falls back to the window mode, with the reason ...
        server = self.server(self.runtime(experience="stereo"))
        try:
            e = server.json("/api/v1/status")["experience"]
            self.assertEqual(e["mode"], "window")
            self.assertIn("no_screens", e["last_error"])
        finally:
            self.assertEqual(server.stop()[0], 0)
        # ... unless --experience asked for it.
        run = subprocess.run([str(BINARY), "--run", "--screens", str(self.screens), "--runtime", str(self.runtime()), "--library", str(self.library),
                              "--experience", "stereo", "--frames", "2", "--audio-backend", "none"], env=self.env, capture_output=True, text=True, timeout=60)
        self.assertNotEqual(run.returncode, 0)
        self.assertIn("not available", run.stderr)
        run = subprocess.run([str(BINARY), "--run", "--screens", str(self.screens), "--library", str(self.library), "--scene", "stereo_lab",
                              "--frames", "2", "--audio-backend", "none"], env=self.env, capture_output=True, text=True, timeout=60)
        self.assertNotEqual(run.returncode, 0, "a stereo pack is not shown in the window mode")
        self.assertIn("stereo mode", run.stderr)

    def test_profiles_follow_the_mode(self):
        runtime = self.runtime(viewpoint={"z_smoothed_gain": 0.5},
                               viewpoint_profiles={"window": {"eye_z_mode": "fixed", "gain": [1.2, 1, 1]}, "stereo": {"display_smoothing_ms": 0}})
        server = self.server(runtime)
        try:
            status = server.json("/api/v1/status")
            self.assertIsNone(status["scene"]["experience"], "the built-in lab is no pack")
            self.assertEqual(status["viewpoint"]["profile"], "window", "the mode's profile, whatever the scene")
            door = self.show(server, "door_fuji")
            vp = door["viewpoint"]
            self.assertEqual((vp["profile"], vp["scene_z_mode"], vp["scene_z_mode_source"]), ("window", "fixed", "mode"))
            self.assertEqual((vp["z_smoothed_gain"], vp["gain"]), (0.5, [1.2, 1, 1]), "the window profile over viewpoint")
            manifest = server.wait_for(lambda: (lambda m: m if m and m["eye"]["gain"] == [1.2, 1, 1] else None)(server.latest()[2]))
            self.assertIsNotNone(manifest, "the eye is drawn with the profile's gain")
            fixed = server.wait_for(lambda: (lambda s: s if s["eye"]["z_mode"] == "fixed" else None)(server.json("/api/v1/status")))
            self.assertIsNotNone(fixed, "the window profile's eye_z_mode applies to a pack without one")

            # The user's change of a key the profile sets goes to the profile (and is saved there).
            self.assertEqual(server.request("/api/v1/viewpoint", "POST", body={"gain": [1.4, 1, 1]})[0], 204)
            saved = json.loads(runtime.read_text())
            self.assertEqual((saved["viewpoint_profiles"]["window"]["gain"], saved["viewpoint"]["gain"]), ([1.4, 1, 1], [1.4, 1, 1]))
            self.assertEqual(saved["viewpoint_profiles"]["stereo"], {"display_smoothing_ms": 0}, "other profiles are kept as written")
            self.assertEqual(saved["experience"], "window")

            # The user's eye_z_mode (not auto) wins over every profile (SPEC 10.6).
            self.assertEqual(server.request("/api/v1/viewpoint", "POST", body={"eye_z_mode": "tracked"})[0], 204)
            tracked = server.wait_for(lambda: (lambda s: s if s["eye"]["z_mode"] == "tracked" else None)(server.json("/api/v1/status")))
            self.assertIsNotNone(tracked, "the user's override wins")
        finally:
            self.assertEqual(server.stop()[0], 0)
        # The prototype's profile names are refused at start.
        bad = self.runtime(viewpoint_profiles={"far": {"eye_z_mode": "fixed"}})
        run = subprocess.run([str(BINARY), "--run", "--screens", str(self.screens), "--runtime", str(bad), "--frames", "1"], env=self.env,
                             capture_output=True, text=True, timeout=60)
        self.assertNotEqual(run.returncode, 0)
        self.assertIn("viewpoint_profiles.far", run.stderr)


if __name__ == "__main__":
    for binary in (BINARY, TOOL):
        if not binary.exists():
            sys.exit(f"{binary} is missing; run make first")
    unittest.main(verbosity=2)
