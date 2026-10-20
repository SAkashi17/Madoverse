#!/usr/bin/env python3
"""The Window's Studio relay with both processes running (SPEC 7.2; T46 through the page's API,
T50 Studio down, T51 relay part, T47 software part).

A real madoverse-window (software EGL, null audio, private state and library) and a real Studio
(mock reconstruction) share a private XDG_RUNTIME_DIR. Everything the control page does goes
through the Window's /studio/api/v1 relay with the page's token. No camera, display or browser.
"""

from __future__ import annotations

import json
import sys
import time
import unittest
import urllib.request
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import madoverse_studio_check as sc  # noqa: E402  (Studio harness, private temp tree)
import madoverse_window_app_check as wc  # noqa: E402  (Window harness)


def runtime(directory: Path, studio_port: int) -> Path:
    path = directory / "runtime.json"
    path.write_text(json.dumps({"schema_version": 1, "audio": {"backend": "null"}, "studio_port": studio_port}))
    return path


class Relay(unittest.TestCase):
    def window(self, studio: sc.Studio, studio_port: int | None = None) -> wc.Server:
        directory = studio.dir / "window"
        directory.mkdir(exist_ok=True)
        env = dict(wc.ENV, XDG_RUNTIME_DIR=str(studio.run_dir), XDG_STATE_HOME=str(directory / "state"))
        return wc.Server(wc.small_screens("screens-l2.json", directory), "--library", str(studio.dir / "library"),
                         "--runtime", str(runtime(directory, studio_port or studio.port)), env=env)

    def test_studio_down_leaves_the_window_alone(self):
        studio = sc.Studio("relay-down")  # never started: no secret, nothing listening
        server = self.window(studio)
        try:
            status, _, body = server.request("/studio/api/v1/health")
            self.assertEqual(status, 503)
            self.assertIn("not running", json.loads(body)["error"])
            status, _, body = server.request("/studio/api/v1/imports", "POST", body={"candidate": "x.mkv"})
            self.assertEqual(status, 503)
            s = server.json("/api/v1/status")
            self.assertEqual(s["studio"]["available"], False)
            first = server.latest()[2]["frame_set_id"]
            self.assertTrue(server.wait_for(lambda: int(server.latest(first)[2]["frame_set_id"]) > int(first)), "the Window keeps rendering")
            self.assertEqual(server.json("/api/v1/scenes")["current"]["pack_id"], "foundation_lab")
        finally:
            server.stop()

    def test_page_flow_through_the_relay(self):
        studio = sc.Studio("relay").start()
        server = self.window(studio)
        try:
            self.assertTrue(server.wait_for(lambda: server.json("/api/v1/status")["studio"]["available"], timeout=12), "the probe sees the Studio")
            # T51 (relay part): the Window's own checks run first.
            body = {"candidate": "landscape.mkv", "params": {"loop_length_s": 10, "auto_accept": True},
                    "rights": {"confirmed": True, "author": "test", "license": "own recording"}}
            self.assertEqual(server.request("/studio/api/v1/imports", "POST", body=body, token=False)[0], 403, "no session token")
            self.assertEqual(server.request("/studio/api/v1/imports", "POST", body=body, headers={"Origin": "http://evil.example"})[0], 403,
                             "another origin")
            self.assertEqual(server.request("/studio/api/v1/health", headers={"Host": "evil.example"})[0], 403, "foreign Host")
            path_body = {"path": str(sc.media() / "landscape.mkv"), "rights": body["rights"]}
            self.assertEqual(server.request("/studio/api/v1/imports", "POST", body=path_body)[0], 400, "pages import from the folder only")
            self.assertEqual(studio.call("GET", "/jobs")[1]["jobs"], [], "nothing started by the refused requests")
            # The page's flow: candidate, import, preview, approve, switch.
            target = studio.dir / "import" / "landscape.mkv"
            target.write_bytes((sc.media() / "landscape.mkv").read_bytes())
            import os
            os.utime(target, (time.time() - 60,) * 2)
            candidates = server.json("/studio/api/v1/candidates")["candidates"]
            self.assertEqual([c["name"] for c in candidates], ["landscape.mkv"])
            started = time.time()
            status, _, created = server.request("/studio/api/v1/imports", "POST", body=body)
            self.assertEqual(status, 201, created)
            job_id = json.loads(created)["id"]
            worst = 0.0
            while True:
                job = server.json(f"/studio/api/v1/jobs/{job_id}")
                worst = max(worst, server.json("/api/v1/metrics")["render"]["cycle_interval_max_ms_10s"])
                if job["state"] == "preview_ready":
                    break
                self.assertNotIn(job["state"], ("failed", "cancelled"), job.get("reason"))
                self.assertLess(time.time() - started, 600)
                time.sleep(0.5)
            # T47 (software): the Window keeps its cycle while the Studio works (GPU numbers: hardware run).
            print(f"\n  relay import: {time.time() - started:.1f} s, Window cycle interval max (10 s windows, software GL) {worst:.1f} ms",
                  file=sys.stderr)
            self.assertLess(worst, 1500)
            status, headers, png = server.request(f"/studio/api/v1/jobs/{job_id}/preview/p7/center/A.png")
            self.assertEqual((status, headers.get("Content-Type"), png[:4]), (200, "image/png", b"\x89PNG"))
            status, _, approved = server.request(f"/studio/api/v1/jobs/{job_id}/approve", "POST", body={})
            self.assertEqual(status, 200, approved)
            result = json.loads(approved)["result"]
            scenes = server.json("/api/v1/scenes")
            self.assertIn(result["pack_id"], [s["pack_id"] for s in scenes["scenes"]], "the Window lists the installed pack")
            status, _, _ = server.request("/api/v1/scenes/activate", "POST", body={"pack_id": result["pack_id"], "version": result["version"]})
            self.assertEqual(status, 202)
            self.assertTrue(server.wait_for(lambda: server.json("/api/v1/scenes")["current"]["pack_id"] == result["pack_id"], timeout=60),
                            "the Window switched to the imported pack")
            # The status is a snapshot the render loop refreshes; it follows within a moment.
            self.assertTrue(server.wait_for(lambda: server.json("/api/v1/status")["scene"]["pack_id"] == result["pack_id"], timeout=10))
            scene = server.json("/api/v1/status")["scene"]
            self.assertEqual((scene["depth_level"], scene["origin"], scene["depth_window"]), ("D2", "imported", True))
            # Trash through the relay hides it from the Window's list (the displayed one stays shown).
            self.assertEqual(server.request(f"/studio/api/v1/library/{result['pack_id']}/trash", "POST", body={})[0], 200)
            self.assertNotIn(result["pack_id"], [s["pack_id"] for s in server.json("/api/v1/scenes")["scenes"]])
            self.assertEqual(server.json("/api/v1/scenes")["current"]["pack_id"], result["pack_id"])
            # T50: the Studio stops; the Window goes on and says so.
            studio.kill()
            self.assertEqual(server.request("/studio/api/v1/jobs")[0], 503)
            self.assertTrue(server.wait_for(lambda: not server.json("/api/v1/status")["studio"]["available"], timeout=12))
            first = server.latest()[2]["frame_set_id"]
            self.assertTrue(server.wait_for(lambda: int(server.latest(first)[2]["frame_set_id"]) > int(first)))
            self.assertEqual(server.json("/api/v1/scenes")["current"]["pack_id"], result["pack_id"])
            relay = server.json("/api/v1/status")["studio"]
            self.assertGreater(relay["relay_requests"], 5)
        finally:
            server.stop()
            studio.stop()


if __name__ == "__main__":
    for tool in ("madoverse-import", "madoverse-window", "madoverse-make-import-media"):
        if not (sc.BUILD / tool).exists():
            sys.exit(f"build/{tool} missing (make)")
    unittest.main(verbosity=2)
