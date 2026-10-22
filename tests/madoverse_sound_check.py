#!/usr/bin/env python3
"""M10 checks of the multi-source sound in the running Window (SPEC 6.8, 11.3, F56; T58).

The reference pack sound_lab (motion_lab with a bed, a chime fixed at azimuth +60 and calls linked
to the gulls) runs in madoverse-window with software EGL and miniaudio's null backend (no sound
card, nothing audible) on private loopback ports, libraries and state directories. The mix's
waveform rules (placement, seamless beds, gusts, no clicks) are checked in madoverse-sound-test;
here: the mix runs on the content clock, its events are the same in separate runs and in a
replay, a pause holds it, and a scene change away and back works.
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

MAKE_LAB = ROOT / "build" / "madoverse-make-window-lab"


def manifests(directory):
    return [json.loads(line) for line in (Path(directory) / "manifests.jsonl").read_text().splitlines()]


class Sound(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.library = Path(tempfile.mkdtemp(prefix="madoverse-sound-library-"))
        subprocess.run([str(MAKE_LAB), str(cls.library), "all"], check=True, capture_output=True)

    @classmethod
    def tearDownClass(cls):
        shutil.rmtree(cls.library, ignore_errors=True)

    def setUp(self):
        self.directory = Path(tempfile.mkdtemp(prefix="madoverse-sound-run-"))
        self.env = dict(ENV, XDG_STATE_HOME=str(self.directory / "state"))
        self.screens = small_screens("screens-l2.json", self.directory)
        self.runtime = self.directory / "runtime.json"
        self.runtime.write_text(json.dumps({"schema_version": 1, "audio": {"backend": "null"}}))

    def tearDown(self):
        shutil.rmtree(self.directory, ignore_errors=True)

    def server(self, *extra):
        return Server(self.screens, "--library", str(self.library), "--runtime", str(self.runtime), "--mode", "fixed", "--eye", "0,0,0.9", *extra,
                      env=self.env)

    def mix(self, server, at_least_s=0.0):
        def ready():
            s = server.json("/api/v1/status")
            a = s.get("playback", {}).get("audio") or {}
            return a if s["scene"]["pack_id"] == "sound_lab" and "mix" in a and a["mix"]["motion_time_s"] >= at_least_s else None
        audio = server.wait_for(ready, 40)
        self.assertTrue(audio, f"sound_lab's mix reaches {at_least_s} s: {server.json('/api/v1/status')['scene']['transition']}")
        return audio

    def test_schema_matches_sound_lab(self):
        """schemas/sound.schema.json declares every key sound_lab uses (a guard, not a validator)."""
        schema = json.loads((ROOT / "schemas" / "sound.schema.json").read_text())
        sound = json.loads((self.library / "sound_lab" / "1" / "sound.json").read_text())
        self.assertTrue(set(sound) <= set(schema["properties"]))
        for bed in sound["beds"]:
            self.assertTrue(set(bed) <= set(schema["properties"]["beds"]["items"]["properties"]), bed)
        for point in sound["point_sources"]:
            self.assertTrue(set(point) <= set(schema["properties"]["point_sources"]["items"]["properties"]), point)
        manifest = json.loads((self.library / "sound_lab" / "1" / "manifest.json").read_text())
        self.assertEqual(manifest["sound_file"], "sound.json")

    def test_t58_mix_on_the_clock(self):
        server = self.server("--scene", "sound_lab")
        try:
            audio = self.mix(server, 6.0)
            self.assertEqual((audio["state"], audio["backend"]), ("running", "Null"))
            self.assertGreater(audio["frames"], 48000, "the device has asked for sound")
            self.assertLess(abs(audio["drift_ms"]), 20, "T58 the mix follows the content clock")
            mix = audio["mix"]
            self.assertEqual([b["id"] for b in mix["beds"]], ["hum_bed"])
            self.assertTrue(-12 - 1e-9 <= mix["beds"][0]["gain_db"] <= -6 + 1e-9, "the bed's gain within its wind range")
            chimes = [e for e in mix["events"] if e["source"] == "chime"]
            self.assertGreaterEqual(len(chimes), 1, mix)
            for a, b in zip(chimes, chimes[1:]):
                self.assertTrue(2 - 1e-6 <= b["start_s"] - a["start_s"] <= 4 + 1e-6, "T58 the chime's gaps within interval_s")
            for e in chimes:
                self.assertEqual((e["azimuth_deg"], e["elevation_deg"], e["distance_m"], e["asset"]), (60, 10, 20, "chime"))
            status = server.json("/api/v1/status")
            for e in mix["events"]:
                if e["source"] == "gull_calls":
                    self.assertEqual(e["asset"], "call")
            self.assertIn("audio", status["playback"])
        finally:
            self.assertEqual(server.stop()[0], 0)

    def test_t58_same_events_in_separate_runs_and_replay(self):
        """The events are a function of seed and motion time: two runs and a replay agree on every event they share."""
        record = self.directory / "record"
        runs = []
        first = self.directory / "first"
        subprocess.run([str(BINARY), "--run", "--screens", str(self.screens), "--library", str(self.library), "--runtime", str(self.runtime),
                        "--scene", "sound_lab", "--frames", "150", "--output", str(first), "--record", str(record)],
                       check=True, env=self.env, capture_output=True, timeout=300)
        for _ in range(2):
            server = self.server("--scene", "sound_lab")
            try:
                runs.append(self.mix(server, 5.0)["mix"])
            finally:
                self.assertEqual(server.stop()[0], 0)
        replay = Server(self.screens, "--library", str(self.library), "--runtime", str(self.runtime), "--scene", "sound_lab", "--mode", "replay",
                        "--replay", str(record / "render-eye.csv"), "--media-replay", str(record / "media.csv"), env=self.env)
        try:
            replayed = self.mix(replay, 2.0)
            self.assertEqual(replayed["state"], "disabled", "a replay reproduces pictures, not sound")
            runs.append(replayed["mix"])
        finally:
            replay.stop()
        key = lambda e: (e["source"], e["slot"])  # noqa: E731
        shared = 0
        for a in runs:
            for b in runs:
                common = {key(e): e for e in a["events"]}.keys() & {key(e): e for e in b["events"]}.keys()
                ea, eb = {key(e): e for e in a["events"]}, {key(e): e for e in b["events"]}
                for k in common:
                    shared += 1
                    self.assertEqual(ea[k], eb[k], f"T58 the event {k} is the same in every run")
        self.assertGreater(shared, len(runs), "the runs share events to compare")

    def test_t58_pause_holds_and_scene_change(self):
        server = self.server("--scene", "sound_lab")
        try:
            self.mix(server, 1.0)
            self.assertEqual(server.request("/api/v1/playback?action=pause", "POST")[0], 204)
            time.sleep(0.5)
            a = server.json("/api/v1/status")["playback"]["audio"]
            time.sleep(0.6)
            b = server.json("/api/v1/status")["playback"]["audio"]
            self.assertEqual(a["mix"], b["mix"], "T58 paused: the mix's time and events hold")
            self.assertEqual(server.request("/api/v1/playback?action=play", "POST")[0], 204)
            self.mix(server, b["mix"]["motion_time_s"] + 0.3)
            # Away to a pack without sound and back: the mix starts again from the new scene's clock.
            self.assertEqual(server.request("/api/v1/scenes/activate", "POST", body={"pack_id": "motion_lab"})[0], 202)
            changed = server.wait_for(lambda: (lambda s: s if s["scene"]["pack_id"] == "motion_lab" else None)(server.json("/api/v1/status")), 30)
            self.assertTrue(changed, f"T58 the change to motion_lab commits: {server.json('/api/v1/status')['scene']['transition']}")
            self.assertNotIn("audio", server.json("/api/v1/status").get("playback", {}), "motion_lab has no sound")
            self.assertEqual(server.request("/api/v1/scenes/activate", "POST", body={"pack_id": "sound_lab"})[0], 202)
            audio = self.mix(server, 0.5)
            self.assertEqual(audio["state"], "running")
        finally:
            self.assertEqual(server.stop()[0], 0)


if __name__ == "__main__":
    for binary in (BINARY, MAKE_LAB):
        if not binary.exists():
            sys.exit(f"{binary} is missing; run make first")
    unittest.main(verbosity=2)
