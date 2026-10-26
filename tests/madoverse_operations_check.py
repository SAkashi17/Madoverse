#!/usr/bin/env python3
"""M11 checks of everyday operation in the running Window (SPEC 14.1, 14.5, 5.9 step 6).

- Camera: a camera that is missing (a device path that does not exist: no real camera is ever
  opened) is waited for and retried every 3 s; the windows keep running, the eye waits.
- Notices: a scene that cannot be opened keeps the current one and says so in the windows; a
  Studio job that finishes or needs a decision is announced once (a stand-in Studio on loopback).
- Library switches: library.json's On/Off of effects and sound sources is applied when the pack
  is shown, without changing the pack.
Software EGL, the null audio device, private loopback ports, libraries and state directories.
"""
import json
import os
import shutil
import subprocess
import sys
import tempfile
import threading
import time
import unittest
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from madoverse_window_app_check import BINARY, ENV, ROOT, Server, small_screens  # noqa: E402

MAKE_LAB = ROOT / "build" / "madoverse-make-window-lab"
# The release the Window's OpenCV reads: 2023mar on macOS (OpenCV 5), 2022mar with OpenCV 4.6.
YUNET = ROOT / "local" / "models" / ("face_detection_yunet_2023mar.onnx" if sys.platform == "darwin" else "face_detection_yunet_2022mar.onnx")
YUNET_MANIFEST = ROOT / "local" / "models" / ("yunet-2023mar.manifest" if sys.platform == "darwin" else "yunet.manifest")


class FakeStudio:
    """Answers /studio/api/v1/health like the Studio, with the jobs that want the user."""

    def __init__(self):
        self.attention = {"preview_ready": [], "needs_decision": []}
        outer = self

        class Handler(BaseHTTPRequestHandler):
            def log_message(self, *args):
                pass

            def do_GET(self):  # noqa: N802
                body = json.dumps({"ok": True, "attention": outer.attention}).encode()
                self.send_response(200 if self.path == "/studio/api/v1/health" else 404)
                self.send_header("Content-Type", "application/json")
                self.send_header("Content-Length", str(len(body)))
                self.end_headers()
                self.wfile.write(body)

        self.httpd = ThreadingHTTPServer(("127.0.0.1", 0), Handler)
        self.port = self.httpd.server_address[1]
        threading.Thread(target=self.httpd.serve_forever, daemon=True).start()

    def close(self):
        self.httpd.shutdown()


class Operations(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.library = Path(tempfile.mkdtemp(prefix="madoverse-operations-library-"))
        subprocess.run([str(MAKE_LAB), str(cls.library), "all"], check=True, capture_output=True)
        # A pack that lists but cannot be opened: a mask it needs is gone.
        broken = cls.library / "broken_motion" / "1"
        shutil.copytree(cls.library / "motion_lab" / "1", broken)
        manifest = json.loads((broken / "manifest.json").read_text())
        manifest["id"] = "broken_motion"
        (broken / "manifest.json").write_text(json.dumps(manifest))
        (broken / "masks" / "sea.png").unlink()

    @classmethod
    def tearDownClass(cls):
        shutil.rmtree(cls.library, ignore_errors=True)

    def setUp(self):
        self.directory = Path(tempfile.mkdtemp(prefix="madoverse-operations-run-"))
        self.env = dict(ENV, XDG_STATE_HOME=str(self.directory / "state"), XDG_RUNTIME_DIR=str(self.directory / "run"))
        (self.directory / "run").mkdir(mode=0o700)
        self.screens = small_screens("screens-l2.json", self.directory)

    def tearDown(self):
        shutil.rmtree(self.directory, ignore_errors=True)

    def runtime(self, **extra):
        path = self.directory / "runtime.json"
        path.write_text(json.dumps({"schema_version": 1, "audio": {"backend": "null"}, **extra}))
        return path

    def notice(self, server, text, timeout=15):
        def seen():
            s = server.json("/api/v1/status")
            m = server.latest()[2]
            return (s, m) if text in s["notice"]["text"] and m and text in m["content"]["notice"] else None
        found = server.wait_for(seen, timeout)
        self.assertTrue(found, f"the notice '{text}' in the status and the frame sets")
        return found

    @unittest.skipUnless(YUNET.exists() and YUNET_MANIFEST.exists(), "the YuNet model is not installed (scripts/fetch-yunet.sh)")
    def test_14_5_missing_camera_is_waited_for(self):
        cameras = json.loads((ROOT / "config/sample/madoverse/cameras-mono.json").read_text())
        cameras["cameras"][0]["device"] = str(self.directory / "no-such-camera")  # never a real device
        cameras["cameras"][0]["tracking_calibration"] = str(ROOT / "config/sample/tracking-calibration.sample.json")
        (self.directory / "cameras.json").write_text(json.dumps(cameras))
        server = Server(self.screens, "--runtime", str(self.runtime()), "--mode", "camera", "--cameras", str(self.directory / "cameras.json"),
                        "--model", str(YUNET), "--model-manifest", str(YUNET_MANIFEST), env=self.env)
        try:
            self.notice(server, "カメラが見つかりません")
            first = server.json("/api/v1/status")["camera"]
            self.assertEqual(first["state"], "reconnecting")
            self.assertIn("no-such-camera", first["last_error"])
            time.sleep(6.5)
            later = server.json("/api/v1/status")["camera"]
            self.assertGreaterEqual(later["attempts"] - first["attempts"], 2, "SPEC 14.5 the camera is tried again every 3 s")
            m = server.latest()[2]
            self.assertEqual(m["eye"]["state"], "unacquired", "the eye waits; the windows keep running")
        finally:
            self.assertEqual(server.stop()[0], 0)

    def test_14_5_failed_scene_keeps_the_current_one(self):
        server = Server(self.screens, "--runtime", str(self.runtime()), "--library", str(self.library), "--scene", "motion_lab", env=self.env)
        try:
            server.wait_for(lambda: (lambda m: m if m and m["content"]["pack_id"] == "motion_lab" else None)(server.latest()[2]), 30)
            self.assertEqual(server.request("/api/v1/scenes/activate", "POST", body={"pack_id": "broken_motion"})[0], 202)
            s, m = self.notice(server, "風景を開けませんでした")
            self.assertEqual(s["scene"]["pack_id"], "motion_lab", "the current scene stays")
            self.assertIn("sea.png", s["scene"]["transition"]["last_error"], "the control page shows why")
            self.assertEqual(m["content"]["pack_id"], "motion_lab")
        finally:
            self.assertEqual(server.stop()[0], 0)

    def test_14_1_studio_jobs_are_announced_once(self):
        studio = FakeStudio()
        secret = self.directory / "run" / "madoverse" / "studio.secret"
        secret.parent.mkdir(mode=0o700)
        secret.write_text("s" * 32)
        secret.chmod(0o600)
        server = Server(self.screens, "--runtime", str(self.runtime(studio_port=studio.port)), env=self.env)
        try:
            server.wait_for(lambda: server.json("/api/v1/status")["studio"]["available"], 15)
            time.sleep(0.5)
            count = server.json("/api/v1/status")["notice"]["count"]
            studio.attention = {"preview_ready": ["job1"], "needs_decision": []}
            self.notice(server, "取込が終わりました", timeout=12)
            studio.attention = {"preview_ready": ["job1"], "needs_decision": ["job2"]}
            self.notice(server, "取込で確認が必要です", timeout=12)
            time.sleep(6)
            self.assertEqual(server.json("/api/v1/status")["notice"]["count"], count + 2, "each job is announced once")
        finally:
            self.assertEqual(server.stop()[0], 0)
            studio.close()

    def test_5_9_library_switches_apply_to_the_shown_pack(self):
        (self.library / "sound_lab" / "library.json").write_text(json.dumps({"favorite": False, "tags": [], "order": 0, "trashed_at": None,
                                                                              "switches": {"gulls": False, "chime": False, "haze": False},
                                                                              "place": {"lat": 35.41, "lon": 138.73, "source": "manual"}}))
        try:
            server = Server(self.screens, "--runtime", str(self.runtime()), "--library", str(self.library), "--scene", "sound_lab", "--mode", "fixed",
                            "--eye", "0,0,0.9", env=self.env)
            try:
                def mixed():
                    s = server.json("/api/v1/status")
                    a = s.get("playback", {}).get("audio") or {}
                    return s if s["scene"]["pack_id"] == "sound_lab" and "mix" in a and a["mix"]["motion_time_s"] > 9 else None
                s = server.wait_for(mixed, 40)
                self.assertEqual(s["scene"]["switches"], {"chime": False, "gulls": False, "haze": False})
                sources = {e["source"] for e in s["playback"]["audio"]["mix"]["events"]}
                self.assertNotIn("chime", sources, "a switched-off source is silent")
                self.assertNotIn("gull_calls", sources, "switched-off birds make no calls")
                # The place on the app's library globe (ui-design-brief.md 6 C) comes with the scene list.
                places = {sc["pack_id"]: sc["place"] for sc in server.json("/api/v1/scenes?all=1")["scenes"]}
                self.assertEqual(places["sound_lab"], {"lat": 35.41, "lon": 138.73, "source": "manual"})
                self.assertIsNone(places["foundation_lab"])
            finally:
                self.assertEqual(server.stop()[0], 0)
            # The pack itself is unchanged.
            sound = json.loads((self.library / "sound_lab" / "1" / "sound.json").read_text())
            self.assertTrue(all(p.get("enabled", True) for p in sound["point_sources"]))
        finally:
            (self.library / "sound_lab" / "library.json").unlink()


if __name__ == "__main__":
    for binary in (BINARY, MAKE_LAB):
        if not binary.exists():
            sys.exit(f"{binary} is missing; run make first")
    unittest.main(verbosity=2)
