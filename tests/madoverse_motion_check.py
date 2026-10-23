#!/usr/bin/env python3
"""M9 checks of procedural motion in the running Window (SPEC 6.7, 12.7, F55; T56), run again with the
raindrops on the glass of M13 (SPEC 12.8, F58; T59 in the running Window).

The reference packs motion_lab (an image-based D2 without media), a variant with a looping partial
video, and rain_lab (motion_lab in the rain: rain particles, glass_drops and a rain bed linked by
rain_link) run in madoverse-window with software EGL (the GPU on macOS) on private loopback ports,
libraries and state directories. No camera, display or browser; the sound goes to no device.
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
from madoverse_window_app_check import BINARY, ENV, ROOT, Server, small_screens  # noqa: E402
from madoverse_scene_app_check import read_png  # noqa: E402

MAKE_LAB = ROOT / "build" / "madoverse-make-window-lab"
SAMPLES = ROOT / "config" / "sample" / "madoverse"


def manifests(directory):
    return [json.loads(line) for line in (Path(directory) / "manifests.jsonl").read_text().splitlines()]


def largest_difference(a_path, b_path):
    """Largest channel difference outside the live set code (top right), as in the F50 check."""
    w1, h1, c1, a = read_png(a_path)
    w2, h2, c2, b = read_png(b_path)
    assert (w1, h1) == (w2, h2)
    cell = max(8, round(h1 / 40))
    worst = 0
    for y in range(0, h1, 2):
        for x in range(0, w1, 2):
            if y < 4 + cell + 2 and x > w1 - 4 - 17 * cell - 2:
                continue
            for k in range(3):
                worst = max(worst, abs(a[y][x * c1 + k] - b[y][x * c2 + k]))
    return worst


class Motion(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.library = Path(tempfile.mkdtemp(prefix="madoverse-motion-library-"))
        subprocess.run([str(MAKE_LAB), str(cls.library), "all"], check=True, capture_output=True)
        # motion_loop: motion_lab with a 4 s partial video over the sea (the window_lab time code), so
        # the clock loops while the procedural motion must not.
        loop = cls.library / "motion_loop" / "1"
        shutil.copytree(cls.library / "motion_lab" / "1", loop)
        shutil.copy(cls.library / "window_lab" / "1" / "media" / "timecode.mkv", loop / "media" / "falls.mkv")
        manifest = json.loads((loop / "manifest.json").read_text())
        manifest["id"] = "motion_loop"
        manifest["assets"].append({"id": "falls", "kind": "video", "path": "media/falls.mkv"})
        manifest["timeline"] = {"duration_ns": "4000000000", "loop": True}
        (loop / "manifest.json").write_text(json.dumps(manifest))
        motion = json.loads((loop / "motion.json").read_text())
        motion["effects"].append({"id": "falls", "type": "video_patch", "node": "far", "mask": "masks/sea.png", "asset_id": "falls",
                                  "rect_px": [900, 560, 1220, 740]})
        (loop / "motion.json").write_text(json.dumps(motion))

    @classmethod
    def tearDownClass(cls):
        shutil.rmtree(cls.library, ignore_errors=True)

    def setUp(self):
        self.directory = Path(tempfile.mkdtemp(prefix="madoverse-motion-run-"))
        self.env = dict(ENV, XDG_STATE_HOME=str(self.directory / "state"))
        self.screens = small_screens("screens-l2.json", self.directory)

    def tearDown(self):
        shutil.rmtree(self.directory, ignore_errors=True)

    def run_window(self, *extra, timeout=180):
        return subprocess.run([str(BINARY), "--run", "--screens", str(self.screens), "--library", str(self.library), "--audio-backend", "none", *extra],
                              check=True, env=self.env, capture_output=True, text=True, timeout=timeout)

    def test_schemas_match_motion_lab(self):
        """The v3 and motion.json schemas describe what the Window reads (a guard, not a validator):
        every key of motion_lab is declared, required keys are present, each effect type is known."""
        schema = json.loads((ROOT / "schemas" / "manifest-v3.schema.json").read_text())
        manifest = json.loads((self.library / "motion_lab" / "1" / "manifest.json").read_text())
        self.assertEqual(manifest["schema_version"], schema["properties"]["schema_version"]["const"])
        self.assertTrue(set(manifest) <= set(schema["properties"]), set(manifest) - set(schema["properties"]))
        self.assertTrue(set(schema["required"]) <= set(manifest))
        for asset in manifest["assets"]:
            self.assertTrue(set(asset) <= set(schema["$defs"]["asset"]["properties"]), asset)
        for node in manifest["nodes"]:
            self.assertTrue(set(node) <= set(schema["$defs"]["node"]["properties"]), node)
        motion_schema = json.loads((ROOT / "schemas" / "motion.schema.json").read_text())
        by_type = {e["properties"]["type"]["const"]: e for e in motion_schema["properties"]["effects"]["items"]["oneOf"]}
        self.assertEqual(set(by_type), {"sky_drift", "cloud_shadow", "water_ripple", "foliage_sway", "mist", "particles", "light_drift", "video_patch",
                                        "glass_drops", "glow"})
        seen = set()
        for pack in ("motion_loop", "rain_lab"):
            motion = json.loads((self.library / pack / "1" / "motion.json").read_text())
            self.assertTrue(set(motion) <= set(motion_schema["properties"]))
            self.assertTrue(set(motion["wind"]) <= set(motion_schema["properties"]["wind"]["properties"]))
            for effect in motion["effects"]:
                entry = by_type[effect["type"]]
                self.assertTrue(set(effect) <= set(entry["properties"]), effect)
                self.assertTrue(set(entry["required"]) <= set(effect), effect)
                seen.add(effect["type"])
        # glow (M15, the trick-art game) is checked by madoverse-trick-judge-test and madoverse_trick_check.py.
        self.assertEqual(seen, set(by_type) - {"glow"}, "motion_loop and rain_lab use every type but glow")

    def test_t56_validate_with_motion_phases(self):
        for pack in ("motion_lab", "motion_loop", "rain_lab"):
            run = subprocess.run([str(BINARY), "--validate-pack", str(self.library / pack / "1"), "--screens", str(SAMPLES / "screens-l2.json")],
                                 env=self.env, capture_output=True, text=True, timeout=600)
            report = json.loads(run.stdout)
            self.assertEqual(run.returncode, 0, report)
            self.assertEqual(report["coverage_totals"], {"holes_px": 0, "layer_edge_px": 0, "back_face_px": 0})
            phases = {c["point"].split("_motion")[1] if "_motion" in c["point"] else "" for c in report["coverage"]}
            self.assertEqual(len(phases), 9, f"{pack}: P15 at the normal phase and with every displacement forced in 8 directions")
            # The motion's cost (the glass drops included, measured once the rain has settled) within
            # motion.max_cost_ms (SPEC 12.7, 12.8). Judged on a hardware renderer only (not a hardware pass, SPEC 0.5).
            cost = report["motion_cost"]
            if cost["judged"]:
                self.assertLessEqual(cost["cost_ms"], cost["max_cost_ms"], f"{pack}: T56/T59 the motion's cost")
        broken = self.directory / "broken" / "1"
        shutil.copytree(self.library / "motion_lab" / "1", broken)
        motion = json.loads((broken / "motion.json").read_text())
        motion["effects"].append({"id": "x", "type": "aurora", "node": "far"})
        (broken / "motion.json").write_text(json.dumps(motion))
        run = subprocess.run([str(BINARY), "--validate-pack", str(broken)], env=self.env, capture_output=True, text=True, timeout=120)
        self.assertEqual(run.returncode, 2)
        self.assertIn("unknown type", run.stdout, "T56 an unknown motion fails the check")

    def test_t56_preview_matches_live(self):
        """The Window's picture at a content time equals the preview at that exact time (motion included;
        with rain_lab, the raindrops on both surfaces' glass too: T59)."""
        for pack in ("motion_lab", "rain_lab"):
            live, preview = self.directory / pack / "live", self.directory / pack / "preview"
            eye = "0.04,-0.02,0.9"
            self.run_window("--scene", pack, "--mode", "fixed", "--eye", eye, "--frames", "20", "--output", str(live), "--output-png")
            last = manifests(live)[-1]
            t = int(last["content"]["content_time_ns"])
            self.assertGreater(t, 0, "the clock of a pack without media runs")
            self.assertEqual(int(last["content"]["motion_time_ns"]), t, "no loop yet: motion time is the content time")
            result = subprocess.run([str(BINARY), "--render-preview", "--screens", str(self.screens), "--library", str(self.library), "--scene", pack,
                                     "--eye", eye, "--time-ns", str(t), "--output", str(preview)], env=self.env, capture_output=True, text=True, timeout=120)
            self.assertEqual(result.returncode, 0, result.stderr)
            for surface in ("A", "B"):
                worst = largest_difference(live / f"{surface}.png", preview / "eye0" / f"{surface}.png")
                self.assertLessEqual(worst, 1, f"T56 {pack}: the preview at the same time equals the live picture on {surface} (largest difference {worst})")
            other = self.directory / pack / "other"
            subprocess.run([str(BINARY), "--render-preview", "--screens", str(self.screens), "--library", str(self.library), "--scene", pack,
                            "--eye", eye, "--time-ns", str(t + 700_000_000), "--output", str(other)], check=True, env=self.env, capture_output=True, timeout=120)
            self.assertGreater(largest_difference(live / "A.png", other / "eye0" / "A.png"), 10, f"{pack}: 0.7 s later the picture has moved")
        # An hour into the rain the preview's glass has drops: against the same picture without glass_drops
        # (the drops' exact places and their lens are checked by madoverse-scene-test, T59).
        dry = self.directory / "dry_lib"
        shutil.copytree(self.library / "rain_lab", dry / "rain_lab")
        motion = json.loads((dry / "rain_lab" / "1" / "motion.json").read_text())
        motion["effects"] = [e for e in motion["effects"] if e["type"] != "glass_drops"]
        (dry / "rain_lab" / "1" / "motion.json").write_text(json.dumps(motion))
        images = {}
        for name, library in (("wet", self.library), ("dry", dry)):
            out = self.directory / name
            run = subprocess.run([str(BINARY), "--render-preview", "--screens", str(self.screens), "--library", str(library), "--scene", "rain_lab",
                                  "--eye", "0,0,0.9", "--time-ns", "3600000000000", "--output", str(out)], env=self.env, capture_output=True, text=True,
                                 timeout=120)
            self.assertEqual(run.returncode, 0, run.stderr)
            images[name] = read_png(out / "eye0" / "A.png")
        (w, h, cw, wet), (_, _, cd, dryp) = images["wet"], images["dry"]
        changed = sum(1 for y in range(h) for x in range(w) if sum(abs(wet[y][x * cw + k] - dryp[y][x * cd + k]) for k in range(3)) > 6)
        self.assertGreater(changed, 200, f"T59 an hour into the rain the glass has drops ({changed} pixels)")

    def test_t56_record_and_replay(self):
        for pack in ("motion_lab", "rain_lab"):
            first, second, record = self.directory / pack / "first", self.directory / pack / "second", self.directory / pack / "record"
            self.run_window("--scene", pack, "--frames", "40", "--output", str(first), "--record", str(record))
            self.run_window("--scene", pack, "--mode", "replay", "--replay", str(record / "render-eye.csv"), "--media-replay",
                            str(record / "media.csv"), "--frames", "40", "--output", str(second))
            a = {m["eye"]["cycle"]: m for m in manifests(first)}
            b = {m["eye"]["cycle"]: m for m in manifests(second)}
            common = set(a) & set(b)
            self.assertGreater(len(common), 10)
            wrong = [c for c in common if a[c]["content"]["motion_time_ns"] != b[c]["content"]["motion_time_ns"] or
                     a[c]["eye"]["render_eye_world_m"] != b[c]["eye"]["render_eye_world_m"]]
            # The drops are a function of the motion time (madoverse-scene-test T59), so they replay too.
            self.assertEqual(wrong, [], f"T56/T59 {pack}: a replay reproduces the motion time (so the motion and the drops) of every recorded cycle")

    def test_t59_status_and_pause(self):
        """The running Window reports the drops (drawn, left out, the rain's strength) and stops them when paused."""
        server = Server(self.screens, "--library", str(self.library), "--scene", "rain_lab", "--mode", "fixed", "--eye", "0,0,0.9",
                        "--audio-backend", "null", env=self.env)
        try:
            status = server.wait_for(lambda: (lambda s: s if s["scene"]["pack_id"] == "rain_lab" and s["glass_drops"] and s["glass_drops"]["drawn"] > 0
                                              else None)(server.json("/api/v1/status")), 20)
            self.assertIsNotNone(status, "drops are drawn")
            g = status["glass_drops"]
            self.assertEqual((g["id"], g["enabled"], g["intensity"], g["max_drops"]), ("drops", True, 0.8, 300))
            self.assertTrue(0.55 * 0.8 - 1e-6 <= g["strength"] <= 0.8 + 1e-6, g)
            self.assertLessEqual(g["drawn"], 2 * 300, "at most max_drops a surface")
            render = server.json("/api/v1/metrics")["render"]
            self.assertIn("glass_drops", render)
            self.assertIn("glass_evaluate_ms", render)
            self.assertEqual(server.request("/api/v1/playback?action=pause", "POST")[0], 204)
            time.sleep(0.4)
            a = server.json("/api/v1/status")
            time.sleep(0.5)
            b = server.json("/api/v1/status")
            self.assertEqual((a["glass_drops"]["drawn"], a["glass_drops"]["strength"]), (b["glass_drops"]["drawn"], b["glass_drops"]["strength"]),
                             "T59 paused: the drops stand still")
        finally:
            self.assertEqual(server.stop()[0], 0)
        # The user's rain (SPEC 2.4): POST /api/v1/glass-drops turns the drops on or off and scales the rain
        # (the drops, the linked rain and its sound), kept in runtime.json; paused, so the counts compare.
        runtime = self.directory / "runtime-rain.json"
        runtime.write_text(json.dumps({"schema_version": 1, "app": "madoverse_window"}))
        server = Server(self.screens, "--library", str(self.library), "--scene", "rain_lab", "--mode", "fixed", "--eye", "0,0,0.9",
                        "--audio-backend", "null", "--runtime", str(runtime), env=self.env)
        try:
            status = server.wait_for(lambda: (lambda s: s if s["scene"]["pack_id"] == "rain_lab" and s["glass_drops"] and s["glass_drops"]["drawn"] > 0
                                              else None)(server.json("/api/v1/status")), 20)
            self.assertIsNotNone(status)
            self.assertEqual(status["glass_drops_setting"]["enabled"], True)
            self.assertEqual((status["glass_drops_setting"]["scale"], status["glass_drops_setting"]["max_scale"]), (1, 2))
            self.assertEqual(server.request("/api/v1/playback?action=pause", "POST")[0], 204)
            time.sleep(0.3)

            def drawn(body):
                self.assertEqual(server.request("/api/v1/glass-drops", "POST", body=body)[0], 204, body)
                time.sleep(0.4)
                return server.json("/api/v1/status")

            light, heavy = drawn({"scale": 0.1}), drawn({"scale": 2})
            self.assertLess(light["glass_drops"]["drawn"], heavy["glass_drops"]["drawn"], "less rain, fewer drops")
            self.assertLessEqual(light["glass_drops"]["strength"], 0.08 + 1e-6, "the rain's strength follows the scale")
            self.assertEqual((heavy["glass_drops"]["user_intensity"], heavy["glass_drops_setting"]["scale"]), (1, 2), "at most 1")
            none = drawn({"scale": 0})
            self.assertEqual((none["glass_drops"]["drawn"], none["glass_drops"]["strength"]), (0, 0), "no rain")
            off = drawn({"scale": 1, "enabled": False})
            self.assertEqual((off["glass_drops"]["drawn"], off["glass_drops"]["shown"], off["glass_drops_setting"]["enabled"]), (0, False, False),
                             "the drops switched off by the user")
            saved = json.loads(runtime.read_text())
            self.assertEqual(saved["glass_drops"], {"enabled": False, "scale": 1}, "kept in runtime.json like the volume")
            for bad in ({}, {"scale": 3}, {"scale": -1}, {"enabled": "no"}, {"intensity": 1}):
                self.assertEqual(server.request("/api/v1/glass-drops", "POST", body=bad)[0], 400, bad)
            # A state-changing request: the Host, Origin and token checks (SPEC 7.2).
            self.assertEqual(server.request("/api/v1/glass-drops", "POST", body={"scale": 2}, token=False)[0], 403)
            self.assertEqual(server.request("/api/v1/glass-drops", "POST", body={"scale": 2}, headers={"Origin": "http://example.com"})[0], 403)
            self.assertEqual(server.json("/api/v1/status")["glass_drops_setting"]["scale"], 1)
        finally:
            self.assertEqual(server.stop()[0], 0)
        # The next start reads it back.
        server = Server(self.screens, "--library", str(self.library), "--scene", "rain_lab", "--mode", "fixed", "--eye", "0,0,0.9",
                        "--audio-backend", "null", "--runtime", str(runtime), env=self.env)
        try:
            self.assertEqual(server.json("/api/v1/status")["glass_drops_setting"]["enabled"], False)
        finally:
            self.assertEqual(server.stop()[0], 0)
        # The user's switch (library.json "switches", SPEC 2.4, 5.9) turns the drops off; the rain goes on.
        library = self.directory / "switched"
        shutil.copytree(self.library / "rain_lab", library / "rain_lab")
        (library / "rain_lab" / "library.json").write_text(json.dumps({"switches": {"drops": False}}))
        server = Server(self.screens, "--library", str(library), "--scene", "rain_lab", "--mode", "fixed", "--eye", "0,0,0.9",
                        "--audio-backend", "null", env=self.env)
        try:
            status = server.wait_for(lambda: (lambda s: s if s["scene"]["pack_id"] == "rain_lab" and s["glass_drops"] else None)(server.json("/api/v1/status")), 20)
            time.sleep(0.5)
            g = server.json("/api/v1/status")["glass_drops"]
            self.assertEqual((g["enabled"], g["drawn"]), (False, 0), "T59 switched off: no drops")
            self.assertEqual(status["scene"]["switches"], {"drops": False})
        finally:
            self.assertEqual(server.stop()[0], 0)

    def test_t56_clock_pause_and_loop(self):
        server = Server(self.screens, "--library", str(self.library), "--scene", "motion_lab", "--mode", "fixed", "--eye", "0,0,0.9",
                        "--audio-backend", "none", env=self.env)
        try:
            status = server.wait_for(lambda: (lambda s: s if s["scene"]["pack_id"] == "motion_lab" else None)(server.json("/api/v1/status")), 20)
            self.assertTrue(status["playback"]["clock_only"], "a pack without media has a clock of its own")

            def two_sets():
                first = server.wait_for(lambda: (lambda m: m if m and m["content"]["pack_id"] == "motion_lab" else None)(server.latest()[2]), 10)
                second = server.wait_for(lambda: (lambda m: m if m and int(m["frame_set_id"]) > int(first["frame_set_id"]) else None)(
                    server.latest(after=first["frame_set_id"], epoch=first["server_epoch"])[2]), 10)
                return first, second

            a, b = two_sets()
            self.assertGreater(int(b["content"]["motion_time_ns"]), int(a["content"]["motion_time_ns"]), "the motion time runs")
            self.assertEqual(server.request("/api/v1/playback?action=pause", "POST")[0], 204)
            time.sleep(0.3)
            a, b = two_sets()
            # The same motion time draws the same picture (madoverse-scene-test, and the preview check
            # above); the JPEGs themselves differ by the frame-set code, so the time is compared here.
            self.assertEqual((a["content"]["motion_time_ns"], a["content"]["content_time_ns"]),
                             (b["content"]["motion_time_ns"], b["content"]["content_time_ns"]), "T56 paused: the motion stops")
            self.assertEqual(server.request("/api/v1/playback?action=play", "POST")[0], 204)
            time.sleep(0.3)
            a, b = two_sets()
            self.assertGreater(int(b["content"]["motion_time_ns"]), int(a["content"]["motion_time_ns"]), "playing again, it moves")
        finally:
            self.assertEqual(server.stop()[0], 0)
        # Across the 4 s loop of a pack with a partial video the content time wraps; the motion time does not.
        server = Server(self.screens, "--library", str(self.library), "--scene", "motion_loop", "--mode", "fixed", "--eye", "0,0,0.9",
                        "--audio-backend", "none", env=self.env)
        try:
            seen, end = [], time.time() + 9
            while time.time() < end:
                m = server.latest()[2]
                if m and m["content"]["pack_id"] == "motion_loop":
                    seen.append((int(m["content"]["loop_index"]), int(m["content"]["content_time_ns"]), int(m["content"]["motion_time_ns"])))
                time.sleep(0.1)
            wraps = [(p, q) for p, q in zip(seen, seen[1:]) if q[0] > p[0]]
            self.assertTrue(wraps, f"the clock looped within 9 s ({seen[-1] if seen else None})")
            for (lp, cp, mp), (lq, cq, mq) in wraps:
                self.assertLess(cq, cp, "the content time wraps at the loop")
                self.assertGreater(mq, mp, "T56 the motion time keeps running across the loop (no seam)")
                self.assertEqual(mq, lq * 4_000_000_000 + cq)
        finally:
            self.assertEqual(server.stop()[0], 0)


if __name__ == "__main__":
    for binary in (BINARY, MAKE_LAB):
        if not binary.exists():
            sys.exit(f"{binary} is missing; run make first")
    unittest.main(verbosity=2)
