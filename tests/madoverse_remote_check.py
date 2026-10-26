#!/usr/bin/env python3
"""The stereo mode's surface drawn by another Mac, in the Window (remote_surface.hpp, docs/madoverse/remote-surface.md).

The Window runs the stereo mode with the island (build/madoverse-make-island) on the sample's three surfaces at
480x480, A on a fake display (--present-fake, nothing opened: the local display waits for the cycle's present
time), and remote_surfaces for B bound to the loopback interface (lo0 / lo, never a LAN interface) with TLS 1.3
and its own certificate in a private directory. The real remote renderer (build/madoverse-remote-renderer
--headless, on this Mac) pairs with the text of POST /api/v1/remote/pairing, draws the views and reports.
Checked: pairing and the link file (0600 in 0700), views drawn and shown at T_N (late, missed, the clock), the
status, the token on the second run, a changed pack refused, the remote port answering no HTTP and never the
session token, the devices and revocation, and the listener closing in the window mode. No camera, display,
browser or LAN listener. A remote on the same Mac is never a hardware pass of the remote surface (SPEC 0.5).
"""
import hashlib
import json
import math
import os
import platform
import shutil
import socket
import ssl
import subprocess
import sys
import tempfile
import time
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from madoverse_window_app_check import ENV, ROOT, SAMPLES, Server  # noqa: E402

# MADOVERSE_REMOTE_RENDERER: another build of it (build/air/..., x86_64 for the Air: Rosetta here).
REMOTE = Path(os.environ.get("MADOVERSE_REMOTE_RENDERER", ROOT / "build" / "madoverse-remote-renderer"))
ISLAND = ROOT / "build" / "madoverse-make-island"
LOOPBACK = "lo0" if platform.system() == "Darwin" else "lo"
MAC = {"id": 1, "uuid": "1E6A6C2E-1111-4A4A-8B8B-0123456789AB", "name": "Built-in Retina Display", "builtin": True, "main": True,
       "size_pt": [1512, 982], "size_px": [3024, 1964], "safe_area_top_pt": 32, "refresh_hz": 120}
EYE = "0.45,0.42,0.45"  # the stereo sample's reference eye: all three surfaces in front


def free_port():
    with socket.socket() as s:
        s.bind(("127.0.0.1", 0))
        return s.getsockname()[1]


def port_open(port):
    with socket.socket() as s:
        s.settimeout(0.5)
        return s.connect_ex(("127.0.0.1", port)) == 0


@unittest.skipUnless(platform.system() == "Darwin", "the remote renderer is built for macOS (the MacBook Air)")
class RemoteSurface(unittest.TestCase):
    def setUp(self):
        self.directory = Path(tempfile.mkdtemp(prefix="madoverse-remote-"))
        self.env = dict(ENV, XDG_STATE_HOME=str(self.directory / "state"), XDG_CACHE_HOME=str(self.directory / "cache"))
        layout = json.loads((SAMPLES / "screens-stereo.json").read_text())
        for surface in layout["surfaces"]:
            surface["output_size_px"] = [480, 480]
        layout["surfaces"][0]["display"] = {"builtin": True}
        self.screens = self.directory / "screens-stereo.json"
        self.screens.write_text(json.dumps(layout))
        self.window_screens = self.directory / "screens-window.json"
        window = json.loads((SAMPLES / "screens-one.json").read_text())
        window["surfaces"][0]["output_size_px"] = [480, 320]
        self.window_screens.write_text(json.dumps(window))
        self.library = self.directory / "library"
        made = subprocess.run([str(ISLAND), "--screens", str(self.screens), "--library", str(self.library)], capture_output=True, text=True, timeout=120)
        self.assertEqual(made.returncode, 0, made.stderr)
        self.pack = self.library / "stereo_island" / "1"
        self.phone_dir = self.directory / "phone"
        self.displays = self.directory / "displays.json"
        self.displays.write_text(json.dumps({"displays": [MAC]}))
        self.port = free_port()
        self.remote_port = free_port()
        self.servers = []

    def tearDown(self):
        for s in self.servers:
            if s.process.poll() is None:
                s.stop()
        shutil.rmtree(self.directory, ignore_errors=True)

    def server(self):
        runtime = self.directory / "runtime.json"
        runtime.write_text(json.dumps({
            "schema_version": 1, "app": "madoverse_window", "experience": "stereo", "experience_screens": {"stereo": "screens-stereo.json"},
            "phone": {"enabled": True, "interface": LOOPBACK, "port": self.port, "markers": "", "screen_markers": {"enabled": True}},
            "remote_surfaces": {"enabled": True, "interface": LOOPBACK, "port": self.remote_port, "budget_ms": 15, "surfaces": ["B"]}}))
        s = Server(self.window_screens, "--mode", "fixed", "--eye", EYE, "--runtime", str(runtime), "--library", str(self.library), "--scene", "stereo_island",
                   "--audio-backend", "none", "--phone-dir", str(self.phone_dir), "--present-fake", str(self.displays), env=self.env)
        self.servers.append(s)
        return s

    def remote_status(self, server):
        return server.json("/api/v1/status")["experience"]["remote_surfaces"]

    def run_remote(self, *extra, pack=None, seconds="3"):
        command = [str(REMOTE), "--headless", "--surface", "B", "--screens", str(self.screens), "--pack", str(pack or self.pack),
                   "--link", str(self.directory / "remote" / "link.json"), "--name", "test remote", "--seconds", seconds, *extra]
        run = subprocess.run(command, capture_output=True, text=True, timeout=60, env=self.env)
        lines = run.stdout.strip().splitlines()
        return run.returncode, (json.loads(lines[-1]) if lines else {}), run.stderr

    def test_the_remote_follows_the_next_pack(self):
        """The trick-art stages (2026-10-26): the host turns to another pack; the remote (registered, with --library)
        hears its id, version and SHA-256 with pack_mismatch, loads it from its library and comes again."""
        made = subprocess.run([str(ISLAND), "--screens", str(self.screens), "--library", str(self.library), "--stage", "sunset", "--seed", "1",
                               "--min-screen-distance", "0.15"], capture_output=True, text=True, timeout=300)
        self.assertEqual(made.returncode, 0, made.stderr[-2000:])
        server = self.server()
        status = server.wait_for(lambda: (lambda r: r if r and r["listening"] else None)(self.remote_status(server)), 30)
        self.assertIsNotNone(status)
        code, _, body = server.request("/api/v1/remote/pairing", "POST")
        self.assertEqual(code, 200, body)
        pairing_file = self.directory / "pairing.json"
        pairing_file.write_text(json.loads(body)["pairing_text"])
        proc = subprocess.Popen([str(REMOTE), "--headless", "--surface", "B", "--screens", str(self.screens), "--pack", str(self.pack), "--library",
                                 str(self.library), "--pairing", str(pairing_file), "--link", str(self.directory / "remote" / "link.json"), "--name", "test remote",
                                 "--seconds", "12"], stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True, env=self.env)
        try:
            self.assertIsNotNone(server.wait_for(lambda: (lambda r: r if r["connected"] and r["counts"]["presented"] > 20 else None)(self.remote_status(server)), 15))
            code, _, body = server.request("/api/v1/scenes/activate", "POST", body={"pack_id": "stereo_island_sunset"})
            self.assertIn(code, (200, 202), body)
            back = server.wait_for(lambda: (lambda r: r if r["connected"] and r["counts"]["connections"] >= 2 and r["counts"]["presented"] > 60 else None)(
                self.remote_status(server)), 20)
            self.assertIsNotNone(back, self.remote_status(server))
            out, err = proc.communicate(timeout=40)
        finally:
            if proc.poll() is None:
                proc.kill()
        report = json.loads(out.strip().splitlines()[-1])
        self.assertEqual((report["packs_loaded"], report["pack"]), (2, "stereo_island_sunset"), err)
        self.assertGreater(report["drawn"], 60, report)
        self.assertNotIn("bad_message", json.dumps(self.remote_status(server)["rejected"]), self.remote_status(server))

    def test_another_mac_draws_b(self):
        # A placement kept from an earlier calibration of these screens (B turned 0.5 degree; SPEC 10.7): the host
        # draws with it and sends it to the remote after the welcome.
        self.phone_dir.mkdir(mode=0o700)
        a = math.radians(0.5)
        (self.phone_dir / "placement.json").write_text(json.dumps({
            "schema_version": 1, "screens_sha256": hashlib.sha256(self.screens.read_bytes()).hexdigest(), "calibrated_unix_s": 0,
            "surfaces": [{"id": "B", "r": [math.cos(a), 0, math.sin(a), 0, 1, 0, -math.sin(a), 0, math.cos(a)], "t": [0.001, 0, 0], "samples": 150}],
            "excluded_markers": []}))
        server = self.server()
        status = server.wait_for(lambda: (lambda r: r if r and r["listening"] else None)(self.remote_status(server)), 30)
        self.assertIsNotNone(status, server.json("/api/v1/status")["experience"])
        self.assertEqual((status["address"], status["port"], status["transport"], status["surfaces"], status["budget_ms"]),
                         ("127.0.0.1", self.remote_port, "tls", ["B"], 15))
        self.assertEqual(server.json("/api/v1/status")["experience"]["mode"], "stereo")
        calibration = server.json("/api/v1/status")["experience"]["phone"]["calibration"]
        self.assertEqual((calibration["source"], [s["id"] for s in calibration["surfaces"]], calibration["state"]), ("saved", ["B"], "off"), calibration)
        # Pairing through the loopback API only, with the session token (SPEC 7.2).
        self.assertEqual(server.request("/api/v1/remote/pairing", "POST", token=False)[0], 403)
        code, _, body = server.request("/api/v1/remote/pairing", "POST")
        self.assertEqual(code, 200, body)
        text = json.loads(body)["pairing_text"]
        pairing = json.loads(text)
        self.assertEqual((pairing["madoverse"], pairing["host"], pairing["port"], len(pairing["code"]), len(pairing["cert_sha256"])),
                         ("remote-pairing", "127.0.0.1", self.remote_port, 32, 64))
        self.assertNotIn(pairing["code"], json.dumps(server.json("/api/v1/status")), "the status never shows the code")
        pairing_file = self.directory / "pairing.json"
        pairing_file.write_text(text)
        # The remote: paired, three seconds of views drawn and shown at their present time.
        returncode, report, stderr = self.run_remote("--pairing", str(pairing_file))
        self.assertEqual(returncode, 0, stderr)
        self.assertTrue(report["welcome"] and report["paired"], report)
        self.assertEqual(report["budget_ms"], 15)
        self.assertGreater(report["drawn"], 30, report)
        self.assertLess(report["missed"], max(3, report["views"] // 10), report)
        self.assertEqual(report["wrong_pack"], 0)
        self.assertEqual(report["placements"], 1, "the kept placement, once after the welcome")
        self.assertLess(report["late_ms"]["p95"], 5, "headless: shown at T_N on this Mac's clock")
        self.assertGreaterEqual(report["clock"]["exchanges"], 3)
        self.assertLess(abs(report["clock"]["offset_ms"]), 2, "the same machine's clock")
        link = self.directory / "remote" / "link.json"
        self.assertEqual(os.stat(link).st_mode & 0o777, 0o600)
        self.assertEqual(os.stat(link.parent).st_mode & 0o777, 0o700)
        kept = json.loads(link.read_text())
        self.assertEqual((kept["host"], kept["port"], kept["cert_sha256"], len(kept["device_token"])),
                         ("127.0.0.1", self.remote_port, pairing["cert_sha256"], 64))
        remote = self.remote_status(server)
        self.assertGreater(remote["counts"]["presented"], 30, remote)
        self.assertLess(remote["late_ms"]["p95"], 5, remote)
        self.assertNotIn(kept["device_token"], json.dumps(server.json("/api/v1/status")), "never the token")
        # Again with the link: no new token; and while it runs the status shows it connected.
        proc = subprocess.Popen([str(REMOTE), "--headless", "--surface", "B", "--screens", str(self.screens), "--pack", str(self.pack), "--link", str(link),
                                 "--seconds", "2"], stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True, env=self.env)
        connected = server.wait_for(lambda: (lambda r: r if r["connected"] else None)(self.remote_status(server)), 10)
        self.assertIsNotNone(connected)
        self.assertEqual((connected["device"]["name"], connected["device"]["surface"]), ("test remote", "B"))
        out, err = proc.communicate(timeout=30)
        second = json.loads(out.strip().splitlines()[-1])
        self.assertTrue(second["welcome"] and not second["paired"] and second["drawn"] > 10, second)
        self.assertTrue(server.wait_for(lambda: not self.remote_status(server)["connected"], 10), "disconnected when it stops")
        # A pack that differs from the host's: refused with the reason.
        changed = self.directory / "changed"
        shutil.copytree(self.pack, changed)
        with open(changed / "motion.json", "a") as f:
            f.write(" ")
        returncode, report, stderr = self.run_remote(pack=changed, seconds="1")
        self.assertEqual(returncode, 1)
        self.assertEqual((report["welcome"], report["close_code"], report["notice"]), (False, 4005, "pack_mismatch"), report)
        self.assertIn("パック", stderr)
        rejected = server.wait_for(lambda: (lambda r: r if r["rejected"].get("pack_mismatch", 0) >= 1 else None)(self.remote_status(server)), 5)
        self.assertIsNotNone(rejected, self.remote_status(server))
        # The remote port: TLS for the WebSocket only; plain HTTP gets no answer, a TLS request for the API 404.
        with socket.create_connection(("127.0.0.1", self.remote_port), timeout=3) as s:
            s.sendall(b"GET /api/v1/status HTTP/1.1\r\nHost: 127.0.0.1\r\n\r\n")
            s.settimeout(3)
            try:
                answer = s.recv(4096)
            except (TimeoutError, socket.timeout, ConnectionResetError):
                answer = b""
        self.assertNotIn(b"HTTP/1.1 200", answer)
        context = ssl.SSLContext(ssl.PROTOCOL_TLS_CLIENT)
        context.check_hostname = False
        context.verify_mode = ssl.CERT_NONE
        with socket.create_connection(("127.0.0.1", self.remote_port), timeout=3) as raw, context.wrap_socket(raw) as s:
            self.assertEqual(s.version(), "TLSv1.3")
            s.sendall(b"GET /api/v1/status HTTP/1.1\r\nHost: 127.0.0.1\r\n\r\n")
            answer = s.recv(4096)
        self.assertTrue(answer.startswith(b"HTTP/1.1 404"), answer)
        self.assertNotIn(server.token().encode(), answer)
        # The devices: listed without tokens, revoked, then refused (4002).
        devices = server.json("/api/v1/remote/devices")["devices"]
        self.assertEqual([(d["name"], d["revoked"]) for d in devices], [("test remote", False)])
        self.assertNotIn("token", json.dumps(devices))
        self.assertEqual(os.stat(self.phone_dir / "remote-devices.json").st_mode & 0o777, 0o600)
        self.assertEqual(server.request("/api/v1/remote/devices/revoke", "POST", body={"id": devices[0]["id"]})[0], 204)
        returncode, report, _ = self.run_remote(seconds="1")
        self.assertEqual((returncode, report["welcome"], report["close_code"]), (1, False, 4002), report)
        # The window mode: the listener closes.
        code, _, body = server.request("/api/v1/experience", "POST", body={"mode": "window"})
        self.assertEqual(code, 202, body)
        closed = server.wait_for(lambda: (lambda s: s if s["experience"]["mode"] == "window" else None)(server.json("/api/v1/status")), 30)
        self.assertIsNotNone(closed)
        self.assertIsNone(closed["experience"]["remote_surfaces"])
        self.assertTrue(server.wait_for(lambda: not port_open(self.remote_port), 5), "the port is closed in the window mode")
        self.assertEqual(server.request("/api/v1/remote/pairing", "POST")[0], 409)


if __name__ == "__main__":
    unittest.main()
