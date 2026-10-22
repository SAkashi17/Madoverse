#!/usr/bin/env python3
"""Integration checks of `madoverse-window --run --serve` (SPEC 18.1, M3).

Starts the real binary with software EGL on a free loopback port and talks HTTP to it:
T07 manifest/image identity, T08 reload 2->3->4->2 and back-facing exclusion, T23/T25 retention,
epoch and viewport, T24 stalled clients, T26 bounds, T27 restart/shutdown/memory, T28 legacy
layout, T32 running alone, mouse input and render-eye replay. No camera, display or browser.
"""
import atexit
import json
import os
import shutil
import signal
import socket
import subprocess
import sys
import tempfile
import time
import unittest
import urllib.error
import urllib.request
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
BINARY = ROOT / "build" / "madoverse-window"
SAMPLES = ROOT / "config" / "sample" / "madoverse"
# Tests never read or write the user's remembered scene: a private state directory.
STATE = tempfile.mkdtemp(prefix="madoverse-test-state-")
atexit.register(shutil.rmtree, STATE, True)
ENV = dict(os.environ, LIBGL_ALWAYS_SOFTWARE="1", MESA_SHADER_CACHE_DISABLE="true", XDG_STATE_HOME=STATE)
if sys.platform == "darwin":
    # Apple's software renderer is about ten times slower than llvmpipe: the realtime checks miss
    # their cycle deadlines with it. On macOS they draw on the GPU; that is still no hardware
    # measurement (SPEC 0.5). The --doctor check asks for the software renderer itself.
    del ENV["LIBGL_ALWAYS_SOFTWARE"]


def small_screens(name, directory, target="screens.json"):
    """A sample at half output size, so software rendering keeps up."""
    layout = json.loads((SAMPLES / name).read_text())
    for surface in layout["surfaces"]:
        surface["output_size_px"] = [surface["output_size_px"][0] // 2, surface["output_size_px"][1] // 2]
    path = Path(directory) / target
    path.write_text(json.dumps(layout))
    return path


def jpeg_size(data):
    i = 2
    while i < len(data) - 9:
        if data[i] == 0xFF and data[i + 1] in (0xC0, 0xC2):
            return int.from_bytes(data[i + 7:i + 9], "big"), int.from_bytes(data[i + 5:i + 7], "big")
        if data[i] == 0xFF and data[i + 1] not in (0x00, 0xFF):
            i += 2 + int.from_bytes(data[i + 2:i + 4], "big")
        else:
            i += 1
    raise ValueError("no SOF marker")


class Server:
    def __init__(self, screens, *extra, port=0, env=None):
        self.process = subprocess.Popen([str(BINARY), "--run", "--screens", str(screens), "--serve", "--port", str(port), *extra],
                                        stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True, env=env or ENV)
        line = self.process.stdout.readline()
        if "listening on" not in line:
            self.process.kill()
            raise RuntimeError("server did not start: " + line + self.process.stderr.read())
        self.port = int(line.split("127.0.0.1:")[1].split("/")[0])
        self.base = f"http://127.0.0.1:{self.port}"

    def token(self):
        """The session token, read from a page this server serves (as the browser page does)."""
        if not getattr(self, "_token", None):
            page = urllib.request.urlopen(self.base + "/control", timeout=5).read().decode()
            self._token = page.split('name="madoverse-token" content="')[1].split('"')[0]
        return self._token

    def request(self, path, method="GET", headers=None, body=None, token=True):
        headers = dict(headers or {})
        if method not in ("GET", "HEAD") and token and "X-Madoverse-Token" not in headers:
            headers["X-Madoverse-Token"] = self.token()
        data = None
        if body is not None:
            data = json.dumps(body).encode() if not isinstance(body, (bytes, str)) else (body.encode() if isinstance(body, str) else body)
            headers.setdefault("Content-Type", "application/json")
        request = urllib.request.Request(self.base + path, method=method, headers=headers, data=data)
        try:
            with urllib.request.urlopen(request, timeout=5) as response:
                return response.status, dict(response.headers), response.read()
        except urllib.error.HTTPError as error:
            return error.code, dict(error.headers), error.read()

    def json(self, path):
        status, _, body = self.request(path)
        assert status == 200, (path, status, body)
        return json.loads(body)

    def latest(self, after="0", epoch="", wait=300):
        status, headers, body = self.request(f"/api/v1/frame-sets/latest?after={after}&epoch={epoch}&wait_ms={wait}")
        return status, headers, (json.loads(body) if status == 200 else None)

    def wait_for(self, predicate, timeout=10):
        end = time.time() + timeout
        while time.time() < end:
            value = predicate()
            if value:
                return value
            time.sleep(0.05)
        return predicate()

    def rss_kib(self):
        status = Path(f"/proc/{self.process.pid}/status")
        if not status.exists():  # macOS: no /proc
            out = subprocess.run(["ps", "-o", "rss=", "-p", str(self.process.pid)], capture_output=True, text=True).stdout
            return int(out.strip() or 0)
        for line in status.read_text().splitlines():
            if line.startswith("VmRSS:"):
                return int(line.split()[1])
        return 0

    def stop(self, timeout=3):
        self.process.send_signal(signal.SIGTERM)
        started = time.time()
        code = self.process.wait(timeout=timeout)
        self.process.stdout.close()
        self.process.stderr.close()
        return code, time.time() - started


class MadoverseWindowApp(unittest.TestCase):
    def setUp(self):
        self.directory = tempfile.mkdtemp(prefix="madoverse-window-app-")

    def tearDown(self):
        shutil.rmtree(self.directory, ignore_errors=True)

    def test_t32_runs_alone_and_t07_identity(self):
        server = Server(small_screens("screens-flrf.json", self.directory))
        try:
            status = server.json("/api/v1/status")
            self.assertFalse(status["studio"]["available"], "no Studio in these checks")
            self.assertEqual(status["mode"], "trajectory")
            self.assertNotIn("camera", status)
            self.assertEqual(server.request("/view/A")[0], 200)
            after, epoch, checked = "0", "", 0
            for _ in range(15):
                code, _, manifest = server.latest(after, epoch)
                if code != 200:
                    continue
                after, epoch = manifest["frame_set_id"], manifest["server_epoch"]
                self.assertEqual([s["id"] for s in manifest["surfaces"]], ["A", "B", "C", "D"])
                eye = manifest["eye"]["render_eye_world_m"]
                for surface in manifest["surfaces"]:
                    code, headers, body = server.request(surface["url"])
                    if code == 410:
                        continue  # retention moved on; never another set's image
                    self.assertEqual(code, 200)
                    self.assertEqual(headers["X-Server-Epoch"], manifest["server_epoch"])
                    self.assertEqual(headers["X-Frame-Set-Id"], manifest["frame_set_id"])
                    self.assertEqual(headers["X-Surface-Id"], surface["id"])
                    self.assertEqual(headers["X-Surface-Set-Generation"], manifest["surface_set_generation"])
                    self.assertEqual(jpeg_size(body), (surface["width"], surface["height"]))
                    checked += 1
                self.assertEqual(len(eye), 3)
            self.assertGreater(checked, 20, "T07 images checked against their manifests")
        finally:
            code, seconds = server.stop()
            self.assertEqual(code, 0)
            self.assertLess(seconds, 3)

    def test_t08_reload_and_exclusion(self):
        screens = small_screens("screens-l2.json", self.directory)
        server = Server(screens)
        try:
            def surfaces():
                return [s["id"] for s in server.json("/api/v1/status")["surfaces"]]
            self.assertEqual(surfaces(), ["A", "B"])
            for name, expected, generation in (("screens-flr.json", ["A", "B", "C"], "2"),
                                               ("screens-flrf.json", ["A", "B", "C", "D"], "3"),
                                               ("screens-l2.json", ["A", "B"], "4")):
                small_screens(name, self.directory)
                server.process.send_signal(signal.SIGHUP)
                self.assertTrue(server.wait_for(lambda: server.json("/api/v1/status")["screens"]["surface_set_generation"] == generation))
                self.assertEqual(surfaces(), expected)
                manifest = server.wait_for(lambda: (lambda r: r[2] if r[0] == 200 and r[2]["surface_set_generation"] == generation else None)(server.latest()))
                self.assertEqual([s["id"] for s in manifest["surfaces"]], expected, "T08 manifest follows the reload")
                for surface in manifest["surfaces"]:
                    self.assertIn(f"/{surface['id']}.jpg", surface["url"])
                self.assertEqual(server.request("/view/C")[0], 200 if "C" in expected else 404)
            # An invalid file keeps the current configuration.
            (Path(self.directory) / "screens.json").write_text("{ not json")
            server.process.send_signal(signal.SIGHUP)
            self.assertTrue(server.wait_for(lambda: server.json("/api/v1/status")["reload"]["failed"] == 1))
            self.assertEqual(surfaces(), ["A", "B"])
        finally:
            self.assertEqual(server.stop()[0], 0)
        # An eye behind a non-required side window, inside a wide observation range: B is excluded
        # with a reason while A keeps rendering. (Behind a required surface the eye is outside the
        # range and the last admitted eye is held instead, SPEC 6.3.)
        layout = json.loads(small_screens("screens-l2.json", self.directory).read_text())
        layout["required_surface_ids"] = ["A"]
        layout["observation_volume_m"] = {"min_m": [-0.5, -0.3, 0.3], "max_m": [0.5, 0.3, 1.5]}
        optional = Path(self.directory) / "optional-b.json"
        optional.write_text(json.dumps(layout))
        server = Server(optional, "--mode", "fixed", "--eye", "0.35,0,0.8")
        try:
            manifest = server.wait_for(lambda: server.latest()[2])
            self.assertEqual(manifest["eye"]["state"], "tracking")
            self.assertEqual([s["id"] for s in manifest["surfaces"]], ["A"])
            self.assertEqual(manifest["excluded"][0]["id"], "B")
            self.assertIn("behind", manifest["excluded"][0]["reason"])
            self.assertFalse(manifest["required_surface_missing"])
            self.assertEqual(server.request("/view/B")[0], 200, "registered surface keeps its page")
        finally:
            self.assertEqual(server.stop()[0], 0)
        # Behind the required B: the eye is held at the last admitted position for every surface.
        server = Server(small_screens("screens-l2.json", self.directory), "--mode", "fixed", "--eye", "0.35,0,0.8")
        try:
            manifest = server.wait_for(lambda: server.latest()[2])
            self.assertEqual(manifest["eye"]["state"], "outside_eyebox")
            self.assertEqual(manifest["eye"]["render_eye_world_m"], [0, 0, 0.8])
            self.assertEqual([s["id"] for s in manifest["surfaces"]], ["A", "B"])
        finally:
            self.assertEqual(server.stop()[0], 0)

    def test_t23_t25_retention_epoch_viewport(self):
        screens = small_screens("screens-l2.json", self.directory)
        server = Server(screens)
        port = server.port
        try:
            first = server.wait_for(lambda: server.latest()[2])
            old_url = first["surfaces"][0]["url"]
            server.wait_for(lambda: int(server.latest()[2]["frame_set_id"]) > int(first["frame_set_id"]) + 6)
            self.assertEqual(server.request(old_url)[0], 410, "T23 expired set answers 410")
            wrong_epoch = old_url.replace(first["server_epoch"], "other-epoch")
            self.assertEqual(server.request(wrong_epoch)[0], 410)
            self.assertEqual(server.request(old_url.replace("/A.jpg", "/Z.jpg"))[0], 404, "T23 unknown surface 404")
            # Viewport reports: a changed image rectangle raises the display generation.
            self.assertEqual(server.request("/api/v1/viewport/A?width=800&height=533&dpr=2", "POST")[0], 204)
            self.assertEqual(server.request("/api/v1/viewport/A?width=1000&height=667&dpr=2", "POST")[0], 204)
            def viewport_a():
                found = next(s for s in server.json("/api/v1/status")["surfaces"] if s["id"] == "A").get("viewport")
                return found if found and found["display_generation"] == "2" else None
            viewport = server.wait_for(viewport_a)
            self.assertIsNotNone(viewport, "T25 a changed image rectangle raises the display generation")
            self.assertTrue(viewport["needs_size_check"])
            self.assertEqual(server.request("/api/v1/viewport/Z?width=1&height=1&dpr=1", "POST")[0], 404)
        finally:
            self.assertEqual(server.stop()[0], 0)
        # Restart on the same port: a new epoch; old URLs answer 410, an old epoch gets the new manifest.
        server = Server(screens, port=port)
        try:
            code, _, manifest = server.wait_for(lambda: (lambda r: r if r[0] == 200 else None)(server.latest(after="999999", epoch=first["server_epoch"])))
            self.assertEqual(code, 200)
            self.assertNotEqual(manifest["server_epoch"], first["server_epoch"], "T25 new server epoch after restart")
            self.assertEqual(server.request(old_url)[0], 410, "T25 image of the previous run answers 410")
            code, headers, _ = server.latest(after=manifest["frame_set_id"], epoch=manifest["server_epoch"], wait=0)
            if code == 204:
                self.assertEqual(headers["X-Server-Epoch"], manifest["server_epoch"], "T25 204 carries the server epoch")
        finally:
            self.assertEqual(server.stop()[0], 0)

    def test_t24_stalled_clients_t26_bounds(self):
        server = Server(small_screens("screens-flrf.json", self.directory))
        stalled = []
        try:
            server.wait_for(lambda: server.json("/api/v1/metrics")["render"]["published_hz_10s"] > 0)
            time.sleep(1.5)
            before = server.json("/api/v1/metrics")["publisher"]["published"]
            time.sleep(1.0)
            rate_before = server.json("/api/v1/metrics")["publisher"]["published"] - before
            # Clients that send a partial request and stop, and ones that connect and say nothing.
            for i in range(6):
                s = socket.create_connection(("127.0.0.1", server.port))
                if i % 2 == 0:
                    s.sendall(b"GET /api/v1/frame-sets/latest HTTP/1.1\r\nHost: 127.0.0.1:%d\r\n" % server.port)
                stalled.append(s)
            before = server.json("/api/v1/metrics")["publisher"]["published"]
            started = time.time()
            for _ in range(10):
                code, _, manifest = server.latest(wait=100)
                self.assertIn(code, (200, 204))
            time.sleep(max(0, 1.0 - (time.time() - started)))
            rate_during = server.json("/api/v1/metrics")["publisher"]["published"] - before
            self.assertGreaterEqual(rate_during, 0.8 * rate_before, f"T24 publication continues ({rate_during} vs {rate_before} per second)")
            # The server closes stalled connections after its read deadline.
            time.sleep(1.2)
            self.assertLessEqual(server.json("/api/v1/metrics")["http"]["active"], 2, "T24 stalled connections closed")
            for _ in range(20):
                metrics = server.json("/api/v1/metrics")
                publisher, render = metrics["publisher"], metrics["render"]
                self.assertLessEqual(publisher["building"], publisher["limits"]["max_building"])
                self.assertLessEqual(publisher["max_building_seen"], publisher["limits"]["max_building"])
                self.assertLessEqual(publisher["retained"], publisher["limits"]["max_retained"])
                self.assertLessEqual(publisher["retained_bytes"], publisher["limits"]["max_retained_bytes"])
                self.assertLessEqual(render["inflight_cycles"], render["max_inflight_cycles"])
                self.assertLessEqual(render["owned_gpu_bytes"], render["max_owned_gpu_bytes"])
                time.sleep(0.05)
        finally:
            for s in stalled:
                s.close()
            self.assertEqual(server.stop()[0], 0)

    def test_t27_reload_memory_and_t28_legacy(self):
        screens = small_screens("screens-l2.json", self.directory)
        server = Server(screens)
        try:
            names = ["screens-flr.json", "screens-flrf.json", "screens-l2.json"]
            rss = []
            for round_index in range(12):
                small_screens(names[round_index % 3], self.directory)
                server.process.send_signal(signal.SIGHUP)
                target = str(2 + round_index)
                self.assertTrue(server.wait_for(lambda: server.json("/api/v1/status")["screens"]["surface_set_generation"] == target))
                time.sleep(0.15)
                rss.append(server.rss_kib())
            self.assertLess(rss[-1] - rss[2], 30 * 1024, f"T27 memory stays bounded across reloads (KiB {rss})")
            metrics = server.json("/api/v1/metrics")["render"]
            self.assertEqual(metrics["framebuffers"], 2)
            self.assertEqual(metrics["pixel_buffers"], 6)
        finally:
            code, seconds = server.stop()
            self.assertEqual(code, 0)
            self.assertLess(seconds, 3, "T27 shutdown within 3 s")
        legacy = Server(ROOT / "config" / "sample" / "l_two.json")
        try:
            status = legacy.json("/api/v1/status")
            self.assertTrue(status["screens"]["migrated_from_legacy"], "T28 legacy layout runs")
            self.assertTrue(legacy.wait_for(lambda: legacy.latest()[0] == 200))
        finally:
            self.assertEqual(legacy.stop()[0], 0)

    def test_mouse_input_and_render_eye_replay(self):
        screens = small_screens("screens-l2.json", self.directory)
        server = Server(screens, "--mode", "mouse")
        try:
            self.assertEqual(server.request("/api/v1/eye?u=0&v=1", "POST")[0], 204)
            manifest = server.wait_for(lambda: (lambda m: m if m and m["eye"]["source"] == "mouse" else None)(server.latest()[2]))
            x, y, z = manifest["eye"]["render_eye_world_m"]
            self.assertAlmostEqual(x, -0.2, places=9)
            self.assertAlmostEqual(y, 0.15, places=9)
            self.assertAlmostEqual(z, 0.9, places=9)
            cross_site = server.request("/api/v1/eye?u=1&v=0", "POST", {"Origin": "http://example.com"})
            self.assertEqual(cross_site[0], 403, "cross-site POST rejected")
        finally:
            self.assertEqual(server.stop()[0], 0)
        trajectory = Server(screens)
        try:
            self.assertEqual(trajectory.request("/api/v1/eye?u=0&v=0", "POST")[0], 409, "mouse input refused outside mouse mode")
        finally:
            self.assertEqual(trajectory.stop()[0], 0)
        # Record render eyes, then replay them: every published eye is one of the recorded ones.
        record = Path(self.directory) / "record"
        output = Path(self.directory) / "replayed"
        run = subprocess.run([str(BINARY), "--run", "--screens", str(screens), "--frames", "30", "--record", str(record)],
                             capture_output=True, text=True, env=ENV, timeout=60)
        self.assertEqual(run.returncode, 0, run.stderr)
        lines = (record / "render-eye.csv").read_text().splitlines()
        header = lines[0].split(",")
        index = [header.index(k) for k in ("render_x_m", "render_y_m", "render_z_m")]
        recorded = {tuple(float(line.split(",")[i]) for i in index) for line in lines[1:]}
        run = subprocess.run([str(BINARY), "--run", "--screens", str(screens), "--mode", "replay", "--replay", str(record / "render-eye.csv"),
                              "--frames", "30", "--output", str(output)], capture_output=True, text=True, env=ENV, timeout=60)
        self.assertEqual(run.returncode, 0, run.stderr)
        published = [tuple(json.loads(line)["eye"]["render_eye_world_m"]) for line in (output / "manifests.jsonl").read_text().splitlines()]
        self.assertGreater(len(published), 20)
        for eye in published:
            self.assertIn(eye, recorded, "replayed render eye equals a recorded one exactly")


if __name__ == "__main__":
    if not BINARY.exists():
        sys.exit(f"{BINARY} is missing; run make build/madoverse-window first")
    unittest.main(verbosity=2)
