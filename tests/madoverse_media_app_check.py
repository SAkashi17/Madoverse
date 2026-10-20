#!/usr/bin/env python3
"""Integration checks of video and ambient audio in `madoverse-window` (SPEC 11, 18.1, M4).

Runs the real binary with software EGL on synthetic media written by build/madoverse-make-media:
T15 one decoder for 1..4 surfaces and one PTS vector per frame set, T16 a decode stall holds
content time while frame sets and eye positions keep updating, T17 seek / loop / pause / no-loop,
T29 media log record and replay, playback API, volume and mute saved to runtime.json, audio on
miniaudio's null device. No camera, display, browser or sound card.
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

MAKE_MEDIA = ROOT / "build" / "madoverse-make-media"


def content(manifest):
    return manifest["content"]


def video_pts(manifest):
    video = content(manifest)["asset_pts"].get("video")
    return None if video is None else (int(video["loop_index"]), int(video["frame_index"]), int(video["pts"]))


class MediaWindow(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.media = Path(tempfile.mkdtemp(prefix="madoverse-media-app-"))
        subprocess.run([str(MAKE_MEDIA), str(cls.media)], check=True, capture_output=True)

    @classmethod
    def tearDownClass(cls):
        shutil.rmtree(cls.media, ignore_errors=True)

    def setUp(self):
        self.directory = tempfile.mkdtemp(prefix="madoverse-media-run-")

    def tearDown(self):
        shutil.rmtree(self.directory, ignore_errors=True)

    def server(self, layout, *extra):
        return Server(small_screens(layout, self.directory), "--video", str(self.media / "clip.mkv"), "--audio-backend", "none", *extra)

    def manifests(self, server, seconds):
        """Every frame set published during `seconds`."""
        out, after, epoch = [], "0", ""
        end = time.time() + seconds
        while time.time() < end:
            code, _, manifest = server.latest(after, epoch, wait=200)
            if code == 200:
                out.append(manifest)
                after, epoch = manifest["frame_set_id"], manifest["server_epoch"]
        return out

    def playback(self, server):
        return server.json("/api/v1/status")["playback"]

    def post(self, server, query):
        status, _, body = server.request("/api/v1/playback?" + query, method="POST")
        return status, body

    def test_t15_one_decoder_for_all_surfaces(self):
        server = self.server("screens-l2.json")
        try:
            sets = self.manifests(server, 2.0)
            self.assertGreater(len(sets), 20)
            with_video = [m for m in sets if video_pts(m)]
            self.assertGreater(len(with_video), 20, "frame sets carry the video PTS")
            for m in with_video:
                c = content(m)
                self.assertTrue(c["media"])
                video = c["asset_pts"]["video"]
                self.assertEqual(video["time_base"], "1/1000")
                # The PTS shown is the frame valid at (or just before) the requested content time.
                self.assertLessEqual(int(video["start_ns"]), int(c["content_time_ns"]) + 34_000_000)
            frames = [video_pts(m) for m in with_video]
            self.assertGreater(len(set(frames)), 10, "the picture advances")
            self.assertEqual(frames, sorted(frames), "PTS never goes backwards within the run")
            status = self.playback(server)
            self.assertEqual(status["video"]["decoder"]["live_decoders"], 1)
            # Surface count 2 -> 4 -> 1 by reload: still one decoder, every set one PTS vector.
            for layout in ("screens-flrf.json", "screens-one.json"):
                small_screens(layout, self.directory)
                server.process.send_signal(1)
                time.sleep(1.0)
                sets = self.manifests(server, 1.0)
                self.assertTrue(sets and all(video_pts(m) for m in sets[-5:]))
                self.assertEqual(self.playback(server)["video"]["decoder"]["live_decoders"], 1, layout)
            metrics = server.json("/api/v1/metrics")
            new_frames = metrics["media"]["video_new_frames"]
            self.assertLessEqual(metrics["render"]["video_uploads"], new_frames + 3, "one upload per new picture, not per surface")
            self.assertGreater(metrics["media"]["video_new_frames_hz_10s"], 10)
            self.assertEqual(metrics["media"]["nominal_fps"], 24)
        finally:
            self.assertEqual(server.stop()[0], 0)

    def test_t16_decode_stall_holds_content_and_keeps_projection(self):
        server = self.server("screens-l2.json", "--test-hooks")
        try:
            self.manifests(server, 0.8)
            self.assertEqual(server.request("/api/v1/debug/decode-stall?on=1", method="POST")[0], 204)
            time.sleep(0.6)  # the queued frames run out
            stalled = self.manifests(server, 1.2)
            self.assertGreater(len(stalled), 15, "frame sets keep being published during the stall")
            tail = stalled[len(stalled) // 2:]
            self.assertEqual(len({video_pts(m) for m in tail}), 1, "one picture held")
            self.assertEqual(len({content(m)["content_time_ns"] for m in tail}), 1, "content time held")
            self.assertTrue(all(content(m)["buffering"] for m in tail))
            eyes = {tuple(m["eye"]["render_eye_world_m"]) for m in tail}
            self.assertGreater(len(eyes), 5, "the eye keeps moving: projections are updated")
            held = int(content(tail[-1])["content_time_ns"])
            self.assertTrue(self.playback(server)["buffering"])
            self.assertEqual(server.request("/api/v1/debug/decode-stall?on=0", method="POST")[0], 204)
            resumed = self.manifests(server, 1.0)
            moving = [m for m in resumed if not content(m)["buffering"]]
            self.assertTrue(moving, "playback resumes")
            first = int(content(moving[0])["content_time_ns"])
            self.assertGreaterEqual(first, held)
            self.assertLess(first - held, 300_000_000, "resumes from the held time, no catch-up jump")
            self.assertGreater(len({video_pts(m) for m in moving}), 5)
            self.assertGreaterEqual(self.playback(server)["buffering_events"], 1)
        finally:
            self.assertEqual(server.stop()[0], 0)

    def test_t17_seek_loop_and_pause(self):
        server = self.server("screens-one.json")
        try:
            sets = self.manifests(server, 2.6)  # the 2 s clip loops once
            loops = {int(content(m)["loop_index"]) for m in sets}
            self.assertTrue({0, 1} <= loops, f"loop index advances: {loops}")
            wrap = next(m for m in sets if int(content(m)["loop_index"]) == 1)
            self.assertLess(int(content(wrap)["content_time_ns"]), 200_000_000, "content time wraps to the start")
            self.assertTrue(all(video_pts(m) is None or video_pts(m)[0] == int(content(m)["loop_index"]) for m in sets),
                            "a set never shows a picture of another loop")
            epoch = int(content(sets[-1])["content_epoch"])
            status, body = self.post(server, "seek_ms=1500")
            self.assertEqual(status, 204, body)
            after = self.manifests(server, 0.6)
            committed = [m for m in after if int(content(m)["content_epoch"]) == epoch + 1]
            self.assertTrue(committed, "the seek commits a new content epoch")
            first = committed[0]
            self.assertEqual(video_pts(first)[1], 36, "frame 36 (1.5 s at 24 fps) after the seek")
            before = [m for m in after if int(content(m)["content_epoch"]) == epoch]
            self.assertTrue(all(int(content(m)["content_time_ns"]) >= 1_500_000_000 or video_pts(m)[1] != 36 for m in before))
            # Pause: content time and picture held while frame sets continue; resume without skipping.
            self.assertEqual(self.post(server, "action=pause")[0], 204)
            time.sleep(0.3)
            paused = self.manifests(server, 0.8)
            self.assertGreater(len(paused), 10)
            self.assertEqual(len({content(m)["content_time_ns"] for m in paused}), 1)
            self.assertTrue(all(not content(m)["playing"] for m in paused))
            held = int(content(paused[-1])["content_time_ns"])
            self.assertEqual(self.post(server, "action=play")[0], 204)
            resumed = self.manifests(server, 0.5)
            playing = [m for m in resumed if content(m)["playing"]]
            delta = int(content(playing[0])["content_time_ns"]) - held
            self.assertTrue(0 <= delta < 150_000_000 or int(content(playing[0])["loop_index"]) > int(content(paused[-1])["loop_index"]),
                            f"resume continues from the paused time ({delta} ns)")
            # Bad requests.
            self.assertEqual(self.post(server, "seek_ms=5000")[0], 400)
            self.assertEqual(self.post(server, "action=rewind")[0], 400)
            self.assertEqual(server.request("/api/v1/debug/decode-stall?on=1", method="POST")[0], 404, "test hooks are off")
            status = self.playback(server)
            self.assertEqual(status["seek_commits"], 1)
            self.assertEqual(status["video"]["decoder"]["seeks"], 1)
        finally:
            self.assertEqual(server.stop()[0], 0)

    def test_t17_no_loop_holds_the_last_frame(self):
        server = Server(small_screens("screens-one.json", self.directory), "--video", str(self.media / "short.mkv"), "--audio-backend",
                        "none", "--no-loop")
        try:
            time.sleep(1.6)
            sets = self.manifests(server, 0.5)
            self.assertTrue(sets)
            last = sets[-1]
            self.assertEqual(video_pts(last)[1], 23, "the last frame stays")
            self.assertEqual(content(last)["content_time_ns"], str(1_000_000_000 - 1))
            self.assertTrue(self.playback(server)["ended"])
            self.assertEqual(self.post(server, "loop=1")[0], 204)
            time.sleep(0.5)
            self.assertTrue(self.playback(server)["loop"])
        finally:
            self.assertEqual(server.stop()[0], 0)

    def test_t29_media_record_and_replay(self):
        screens = small_screens("screens-l2.json", self.directory)
        first, second, record = (Path(self.directory) / name for name in ("first", "second", "record"))
        video = str(self.media / "clip.mkv")
        run = [str(BINARY), "--run", "--screens", str(screens), "--video", video, "--audio-backend", "none"]
        subprocess.run(run + ["--frames", "75", "--output", str(first), "--record", str(record)], check=True, env=ENV, timeout=60,
                       capture_output=True)
        media_log = (record / "media.csv").read_text().splitlines()
        self.assertTrue(media_log[0].startswith("schema_version,cycle,render_ns"))
        self.assertEqual(len(media_log) - 1, 75, "one media record per cycle")
        subprocess.run(run[:-2] + ["--audio-backend", "none", "--mode", "replay", "--replay", str(record / "render-eye.csv"), "--media-replay",
                                   str(record / "media.csv"), "--frames", "75", "--output", str(second)],
                       check=True, env=ENV, timeout=60, capture_output=True)

        def by_cycle(path):
            out = {}
            for line in (path / "manifests.jsonl").read_text().splitlines():
                m = json.loads(line)
                out.setdefault(m["eye"]["cycle"], m)
            return out

        original, replayed = by_cycle(first), by_cycle(second)
        common = set(original) & set(replayed)
        self.assertGreater(len(common), 40, f"replayed sets match recorded cycles ({len(common)})")
        mismatches = 0
        for cycle in common:
            a, b = content(original[cycle]), content(replayed[cycle])
            for key in ("content_time_ns", "loop_index", "content_epoch", "asset_pts", "playing", "buffering"):
                if a[key] != b[key]:
                    mismatches += 1
            if original[cycle]["eye"]["render_eye_world_m"] != replayed[cycle]["eye"]["render_eye_world_m"]:
                mismatches += 1
        self.assertEqual(mismatches, 0, "T29 the replay reproduces eye, content time and the PTS vector")
        # A media log must come with its eye log of the same length.
        broken = Path(self.directory) / "broken.csv"
        broken.write_text("\n".join(media_log[:10]) + "\n")
        result = subprocess.run(run[:-2] + ["--audio-backend", "none", "--mode", "replay", "--replay", str(record / "render-eye.csv"),
                                            "--media-replay", str(broken), "--frames", "5"], env=ENV, timeout=30, capture_output=True, text=True)
        self.assertEqual(result.returncode, 5)
        self.assertIn("differ in length", result.stderr)

    def test_audio_null_device_and_saved_volume(self):
        runtime = Path(self.directory) / "runtime.json"
        runtime.write_text(json.dumps({"schema_version": 1, "audio": {"volume_db": -6, "muted": False}}))
        server = Server(small_screens("screens-one.json", self.directory), "--runtime", str(runtime), "--audio", str(self.media / "tone.wav"),
                        "--audio-backend", "null")
        try:
            audio = server.wait_for(lambda: (lambda a: a if a.get("callbacks", 0) > 20 else None)(self.playback(server)["audio"]))
            self.assertEqual(audio["state"], "running")
            self.assertEqual(audio["backend"], "Null")
            self.assertEqual(audio["envelope"], 1)
            sets = self.manifests(server, 0.5)
            self.assertTrue(sets and all(content(m)["media"] and not content(m)["asset_pts"] for m in sets), "audio only: no video PTS")
            self.assertEqual(self.post(server, "volume_db=-20&mute=1")[0], 204)
            saved = json.loads(runtime.read_text())
            self.assertEqual(saved["audio"]["volume_db"], -20)
            self.assertTrue(saved["audio"]["muted"])
            # The status snapshot is rebuilt every 100 ms.
            audio = server.wait_for(lambda: (lambda a: a if (a["volume_db"], a["muted"]) == (-20, True) else None)(self.playback(server)["audio"]), 3)
            self.assertIsNotNone(audio, "status shows the new volume and mute")
            self.assertEqual(self.post(server, "volume_db=5")[0], 400)
            self.assertEqual(json.loads(runtime.read_text())["audio"]["volume_db"], -20, "a refused value is not saved")
        finally:
            self.assertEqual(server.stop()[0], 0)
        # The saved settings are what the next start uses.
        server = Server(small_screens("screens-one.json", self.directory), "--runtime", str(runtime), "--audio", str(self.media / "tone.wav"),
                        "--audio-backend", "null")
        try:
            audio = self.playback(server)["audio"]
            self.assertEqual((audio["volume_db"], audio["muted"]), (-20, True))
        finally:
            server.stop()

    def test_playback_api_without_media(self):
        server = Server(small_screens("screens-one.json", self.directory))
        try:
            self.assertEqual(server.request("/api/v1/playback?action=pause", method="POST")[0], 409)
            status = server.json("/api/v1/status")
            self.assertEqual(status["content"]["media"], "none")
            self.assertNotIn("playback", status)
        finally:
            server.stop()


if __name__ == "__main__":
    unittest.main(verbosity=2)
