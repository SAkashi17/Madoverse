#!/usr/bin/env python3
"""The stereo mode's phone in the Window (M14; SPEC 6.9, 10.7, 13.6, 18.2 T61, T62).

The Window runs the stereo mode (the sample's three surfaces at half size, software EGL / the GPU on
macOS) with the phone listener bound to the loopback interface (lo0 / lo, never a LAN interface), TLS
1.3 with its own certificate in a private directory, a private library, runtime and state. The mock
phone (build/madoverse-phone-mock) pairs through POST /api/v1/phone/pairing and sends the marker corners
a synthetic camera sees from a known pose. Checked: the eye's source phone and its position, the
status (connection, markers used, residuals, state and reason), the holds (no_markers, no_messages,
phone_lost), the device list and revocation, the markers drawn on the screens without printed ones, that the listener is closed in the window mode or without
the settings, that the phone's port answers no HTTP and never carries the session token, the files'
permissions, and the stereo rule (surfaces seen from behind are left out). No camera, display, browser
or LAN listener. A mock phone's results are never a real phone's pass (SPEC 0.5).
"""
import json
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
from madoverse_window_app_check import BINARY, ENV, ROOT, SAMPLES, Server, small_screens  # noqa: E402
from madoverse_icon_check import png  # noqa: E402

MOCK = ROOT / "build" / "madoverse-phone-mock"
LOOPBACK = "lo0" if platform.system() == "Darwin" else "lo"


def free_port():
    with socket.socket() as s:
        s.bind(("127.0.0.1", 0))
        return s.getsockname()[1]


def port_open(port):
    with socket.socket() as s:
        s.settimeout(0.5)
        return s.connect_ex(("127.0.0.1", port)) == 0


class Phone(unittest.TestCase):
    def setUp(self):
        self.directory = Path(tempfile.mkdtemp(prefix="madoverse-phone-"))
        self.env = dict(ENV, XDG_STATE_HOME=str(self.directory / "state"))
        self.window_screens = small_screens("screens-one.json", self.directory)
        small_screens("screens-stereo.json", self.directory, "screens-stereo.json")
        shutil.copy(SAMPLES / "markers-stereo.json", self.directory / "markers-stereo.json")
        self.library = self.directory / "library"
        self.library.mkdir()
        self.phone_dir = self.directory / "phone"
        self.port = free_port()

    def tearDown(self):
        shutil.rmtree(self.directory, ignore_errors=True)

    def runtime(self, **phone):
        settings = {"enabled": True, "interface": LOOPBACK, "port": self.port, "markers": "markers-stereo.json", "pairing_code_ttl_s": 60}
        settings.update(phone)
        path = self.directory / "runtime.json"
        path.write_text(json.dumps({"schema_version": 1, "app": "madoverse_window", "experience": "stereo",
                                    "experience_screens": {"stereo": "screens-stereo.json"}, "phone": settings}))
        return path

    def server(self, runtime, *extra):
        return Server(self.window_screens, "--mode", "mouse", "--runtime", str(runtime), "--library", str(self.library), "--audio-backend", "none",
                      "--phone-dir", str(self.phone_dir), *extra, env=self.env)

    def phone(self, server):
        return server.json("/api/v1/status")["experience"]["phone"]

    def mock(self, *args, background=False):
        command = [str(MOCK), "--port", str(self.port), *args]
        if background:
            return subprocess.Popen(command, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
        run = subprocess.run(command, capture_output=True, text=True, timeout=60)
        return json.loads(run.stdout.strip().splitlines()[-1]) if run.stdout.strip() else {"stderr": run.stderr}

    def test_the_phone_is_the_eye(self):
        server = self.server(self.runtime())
        try:
            status = server.wait_for(lambda: (lambda s: s if s["experience"]["phone"]["listening"] else None)(server.json("/api/v1/status")), 20)
            self.assertIsNotNone(status, server.json("/api/v1/status")["experience"]["phone"])
            e = status["experience"]
            p = e["phone"]
            if "tls_unavailable" in p["error"]:
                self.skipTest("built without OpenSSL: " + p["tls"])  # not_run
            self.assertEqual((e["mode"], e["eye_source"], e["eye_input"]), ("stereo", "phone", "phone"))
            self.assertEqual((p["address"], p["port"], p["transport"], p["state"], p["connected"]), ("127.0.0.1", self.port, "tls", "phone_disconnected", False))
            self.assertIn("OpenSSL", p["tls"])
            # The private files: the TLS key 0600 in a 0700 directory.
            self.assertEqual(os.stat(self.phone_dir).st_mode & 0o777, 0o700)
            self.assertEqual(os.stat(self.phone_dir / "phone-tls-key.pem").st_mode & 0o777, 0o600)
            # Pairing through the loopback API only, with the session token (SPEC 7.2).
            self.assertEqual(server.request("/api/v1/phone/pairing", "POST", token=False)[0], 403)
            self.assertEqual(server.request("/api/v1/phone/pairing", "POST", headers={"Origin": "http://example.com"})[0], 403)
            code, _, body = server.request("/api/v1/phone/pairing", "POST")
            self.assertEqual(code, 200, body)
            pairing = json.loads(body)
            qr = json.loads(pairing["qr_text"])
            self.assertEqual((qr["madoverse"], qr["v"], qr["host"], qr["port"], len(qr["code"]), qr["cert_sha256"]),
                             ("phone-pairing", 1, "127.0.0.1", self.port, 32, pairing["cert_sha256"]))
            self.assertTrue(server.wait_for(lambda: self.phone(server)["pairing"]["active"], 2), "the status shows a pairing (never its code)")
            self.assertNotIn(qr["code"], json.dumps(server.json("/api/v1/status")))
            # The mock phone: paired with the code, moving 5 cm/s, its clock 7 s ahead, frames 30 ms late;
            # it stops seeing the markers after 2 s and keeps sending (pings, empty frames) until 3.5 s.
            token_file, received = self.directory / "token", self.directory / "received.jsonl"
            run = self.mock("--cert-sha256", qr["cert_sha256"], "--pair", qr["code"], "--seconds", "3.5", "--speed", "0.05,0,0",
                            "--clock-offset-ms", "7000", "--latency-ms", "30", "--no-markers-after", "2", "--token-out", str(token_file),
                            "--received-out", str(received), background=True)
            tracking = server.wait_for(lambda: (lambda s: s if s["experience"]["phone"]["state"] == "tracking" else None)(server.json("/api/v1/status")), 10)
            self.assertIsNotNone(tracking, self.phone(server))
            time.sleep(0.5)
            status = server.json("/api/v1/status")
            p = status["experience"]["phone"]
            self.assertTrue(p["connected"] and p["device"]["name"] == "madoverse-phone-mock", p)
            self.assertEqual(p["state"], "tracking", p)
            self.assertGreaterEqual(p["pose"]["markers_used"], 3, p)
            self.assertLess(p["pose"]["rms_px"], 1.0, p)
            self.assertTrue(p["clock"]["synced"] and p["clock"]["method"] == "round_trip" and abs(p["clock"]["offset_ms"] + 7000) < 5, p["clock"])
            self.assertEqual(p["pose"]["time_source"], "clock")
            self.assertEqual((status["eye"]["source"], status["eye"]["state"]), ("phone", "tracking"))
            # The frame sets carry the phone's eye: near the mock's camera (x moves at 5 cm/s from 0.20).
            manifest = server.wait_for(lambda: (lambda m: m if m and m["eye"]["source"] == "phone" and m["eye"]["state"] == "tracking" else None)(
                server.latest()[2]), 10)
            self.assertIsNotNone(manifest)
            eye = manifest["eye"]["render_eye_world_m"]
            self.assertTrue(0.20 <= eye[0] <= 0.40 and abs(eye[1] - 0.25) < 0.01 and abs(eye[2] - 0.42) < 0.01, eye)
            self.assertEqual(manifest["eye"]["gain"], [1, 1, 1], "no gain in the stereo mode")
            self.assertEqual([s["id"] for s in manifest["surfaces"]], ["A", "B", "C"], "from in front of the box's corner: all three")
            # No markers: held with the reason; the phone hears pose_status (and the state).
            stale = server.wait_for(lambda: (lambda p: p if p["state"] in ("phone_stale", "phone_lost") else None)(self.phone(server)), 5)
            self.assertIsNotNone(stale)
            self.assertEqual(stale["reason"], "no_markers", stale)
            out, err = run.communicate(timeout=30)
            summary = json.loads(out.strip().splitlines()[-1])
            self.assertTrue(summary["welcome"] and summary["paired"] and summary["types"].get("pose_status", 0) >= 5, summary)
            self.assertLessEqual(summary["types"]["pose_status"], 10 * 3.5 + 2, "pose_status at most 10 Hz")
            self.assertEqual(summary["last_pose_status"]["state"], "phone_stale", summary)
            self.assertEqual(summary["last_pose_status"]["reason"], "no_markers", summary)
            # Disconnected now.
            gone = server.wait_for(lambda: (lambda p: p if p["state"] == "phone_disconnected" else None)(self.phone(server)), 5)
            self.assertIsNotNone(gone)
            # T62: nothing the phone received carries the session token or another API's answer.
            texts = received.read_text().splitlines()
            self.assertTrue(texts)
            for line in texts:
                self.assertNotIn(server.token(), line)
                self.assertIn(json.loads(line)["type"], ("welcome", "pong", "pose_status", "notice"))
            self.assertEqual(os.stat(token_file).st_mode & 0o777, 0o600)
            devices = self.phone_dir / "phone-devices.json"
            self.assertEqual(os.stat(devices).st_mode & 0o777, 0o600)
            self.assertNotIn(token_file.read_text().strip(), devices.read_text(), "only the token's hash is kept")
            # Again with the token: silent after 0.4 s: no_messages, then lost after 2 s with the notice.
            run = self.mock("--cert-sha256", qr["cert_sha256"], "--token-file", str(token_file), "--seconds", "3.2", "--silent-after", "0.4", background=True)
            reason = server.wait_for(lambda: (lambda p: p if p["state"] == "phone_stale" and p["reason"] == "no_messages" else None)(self.phone(server)), 5)
            self.assertIsNotNone(reason, self.phone(server))
            lost = server.wait_for(lambda: (lambda p: p if p["state"] == "phone_lost" else None)(self.phone(server)), 5)
            self.assertIsNotNone(lost)
            out, _ = run.communicate(timeout=30)
            summary = json.loads(out.strip().splitlines()[-1])
            self.assertFalse(summary["paired"], "a registered phone gets no new token")
            self.assertIn("phone_lost", summary["notices"], summary)
            # The devices: listed without tokens, revoked, then refused (4002).
            listed = server.json("/api/v1/phone/devices")["devices"]
            self.assertEqual([(d["name"], d["revoked"]) for d in listed], [("madoverse-phone-mock", False)])
            self.assertNotIn("token", json.dumps(listed))
            self.assertEqual(server.request("/api/v1/phone/devices/revoke", "POST", body={"id": "nope"})[0], 404)
            self.assertEqual(server.request("/api/v1/phone/devices/revoke", "POST", body={"id": listed[0]["id"]})[0], 204)
            refused = self.mock("--cert-sha256", qr["cert_sha256"], "--token-file", str(token_file), "--seconds", "0.5")
            self.assertEqual((refused.get("welcome"), refused.get("close_code")), (False, 4002), refused)
            # A wrong certificate fingerprint: the mock phone refuses the connection.
            wrong = self.mock("--cert-sha256", "0" * 64, "--pair", "0" * 32, "--seconds", "0.5")
            self.assertEqual((wrong.get("connected"), wrong.get("error")), (False, "fingerprint_mismatch"), wrong)
            # T62: the phone's port is TLS for the phone's WebSocket only: plain HTTP gets no answer, and a TLS
            # request for the loopback API gets 404 without any of its data.
            with socket.create_connection(("127.0.0.1", self.port), timeout=3) as s:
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
            with socket.create_connection(("127.0.0.1", self.port), timeout=3) as raw, context.wrap_socket(raw) as s:
                self.assertEqual(s.version(), "TLSv1.3")
                s.sendall(b"GET /api/v1/status HTTP/1.1\r\nHost: 127.0.0.1\r\n\r\n")
                answer = s.recv(4096)
            self.assertTrue(answer.startswith(b"HTTP/1.1 404"), answer)
            self.assertNotIn(server.token().encode(), answer)
            tls12 = ssl.SSLContext(ssl.PROTOCOL_TLS_CLIENT)
            tls12.check_hostname = False
            tls12.verify_mode = ssl.CERT_NONE
            tls12.maximum_version = ssl.TLSVersion.TLSv1_2
            with socket.create_connection(("127.0.0.1", self.port), timeout=3) as raw:
                with self.assertRaises(ssl.SSLError, msg="TLS 1.2 is refused"):
                    tls12.wrap_socket(raw).do_handshake()
            # Back to the window mode: the listener closes (SPEC 13.6).
            code, _, body = server.request("/api/v1/experience", "POST", body={"mode": "window"})
            self.assertEqual(code, 202, body)
            closed = server.wait_for(lambda: (lambda s: s if s["experience"]["mode"] == "window" else None)(server.json("/api/v1/status")), 30)
            self.assertIsNotNone(closed)
            self.assertIsNone(closed["experience"]["phone"])
            self.assertTrue(server.wait_for(lambda: not port_open(self.port), 5), "the port is closed in the window mode")
            self.assertEqual(server.request("/api/v1/phone/pairing", "POST")[0], 409)
        finally:
            server.stop()

    def test_the_listener_stays_closed_without_its_settings(self):
        for phone, why in (({"enabled": False}, "phone.enabled false"), ({"interface": ""}, "no interface")):
            server = self.server(self.runtime(**phone))
            try:
                status = server.json("/api/v1/status")
                self.assertEqual(status["experience"]["mode"], "window", why + ": the stereo mode is not available (no_phone_settings)")
                stereo = {m["id"]: m for m in status["experience"]["modes"]}["stereo"]
                self.assertEqual(stereo["reason_code"], "no_phone_settings")
                self.assertFalse(port_open(self.port), why + ": nothing listens")
                self.assertFalse(self.phone_dir.exists(), why + ": no key is made")
            finally:
                server.stop()
        # A missing markers' layout: the stereo mode runs from the reference eye and says why; no listener.
        server = self.server(self.runtime(markers="missing.json"))
        try:
            p = self.phone(server)
            self.assertEqual((p["listening"], p["state"]), (False, "phone_disconnected"))
            self.assertIn("missing.json", p["markers_error"])
            self.assertFalse(port_open(self.port))
        finally:
            server.stop()

    def test_markers_on_the_screens_alone(self):
        """No printed markers (phone.markers ""), the Window's own on the screens (phone.screen_markers; the user's
        decision of 2026-10-26): drawn in the stereo mode's pictures where the screens put them, and the mock
        phone seeing only them makes the phone the eye."""
        runtime = self.runtime(markers="", screen_markers={"enabled": True})
        out = self.directory / "out"
        run = subprocess.run([str(BINARY), "--run", "--screens", str(self.window_screens), "--runtime", str(runtime), "--experience", "stereo",
                              "--mode", "fixed", "--eye", "0.20,0.25,0.42", "--frames", "4", "--output", str(out), "--output-png",
                              "--library", str(self.library), "--audio-backend", "none", "--phone-dir", str(self.phone_dir)],
                             env=self.env, capture_output=True, text=True, timeout=120)
        self.assertEqual(run.returncode, 0, run.stderr)
        width, height, channels, rows = png(out / "A.png")
        self.assertEqual((width, height), (480, 480), "the sample's A at half size: 0.3 m, 1600 px/m")

        def grey(x, y):
            return rows[y][x * channels]

        # 20 mm (32 px, cells of 5.3 px) 4 mm in from A's free left and bottom edges; its bottom-right one 5 cm off
        # the seam with B. Black square of the bottom-left: x 6.4-38.4, y 441.6-473.6 (y down).
        for left, where in ((6.4, "bottom-left, by the lit edges"), (368.0, "bottom-right, 5 cm off the seam")):
            self.assertLess(grey(int(left + 2.7), 444), 30, where + ": the black frame")
            self.assertGreater(grey(int(left - 2.7), 457), 225, where + ": the white border")
        self.assertFalse(self.phone_dir.exists(), "fixed: no listener and no key")
        server = self.server(runtime)
        try:
            status = server.wait_for(lambda: (lambda s: s if s["experience"]["phone"]["listening"] else None)(server.json("/api/v1/status")), 20)
            self.assertIsNotNone(status, server.json("/api/v1/status")["experience"]["phone"])
            p = status["experience"]["phone"]
            if "tls_unavailable" in p["error"]:
                self.skipTest("built without OpenSSL: " + p["tls"])  # not_run
            self.assertEqual((p["markers_file"], p["markers_error"]), ("", ""), p)
            code, _, body = server.request("/api/v1/phone/pairing", "POST")
            self.assertEqual(code, 200, body)
            qr = json.loads(json.loads(body)["qr_text"])
            # From the box's corner: the markers of all three screens in view.
            run = self.mock("--cert-sha256", qr["cert_sha256"], "--pair", qr["code"], "--seconds", "4", "--eye", "0.40,0.35,0.40",
                            "--target", "0.0,0.0,-0.15", "--screen-markers", str(self.directory / "screens-stereo.json"), background=True)
            tracking = server.wait_for(lambda: (lambda p: p if p["state"] == "tracking" else None)(self.phone(server)), 10)
            self.assertIsNotNone(tracking, self.phone(server))
            self.assertGreaterEqual(tracking["pose"]["markers_used"], 8, tracking)
            self.assertFalse(tracking["pose"]["planar"], tracking)
            self.assertLess(tracking["pose"]["rms_px"], 1.0, tracking)
            # The frame sets carry the phone's eye once the eye's filter has come from the reference eye.
            def near(m):
                return m and m["eye"]["source"] == "phone" and all(abs(a - b) < 0.01 for a, b in zip(m["eye"]["render_eye_world_m"], (0.40, 0.35, 0.40)))
            manifest = server.wait_for(lambda: (lambda m: m if near(m) else None)(server.latest()[2]), 3)
            self.assertIsNotNone(manifest, server.latest()[2] and server.latest()[2]["eye"])
            out, _ = run.communicate(timeout=30)
            self.assertTrue(json.loads(out.strip().splitlines()[-1])["paired"], out)
        finally:
            server.stop()

    def test_the_stereo_rule_and_the_record(self):
        # From in front of B only (behind A and C): only B is drawn, A and C are "seen from behind" and not missing.
        out = self.directory / "out"
        record = self.directory / "record"
        run = subprocess.run([str(BINARY), "--run", "--screens", str(self.window_screens), "--runtime", str(self.runtime(enabled=False)),
                              "--experience", "stereo", "--mode", "fixed", "--eye", "0.45,0.0,-0.16", "--frames", "3", "--output", str(out),
                              "--library", str(self.library), "--audio-backend", "none"], env=self.env, capture_output=True, text=True, timeout=120)
        self.assertNotEqual(run.returncode, 0, "the stereo mode needs the phone's settings")
        runtime = self.directory / "runtime-fixed.json"
        runtime.write_text(json.dumps({"schema_version": 1, "app": "madoverse_window", "experience_screens": {"stereo": "screens-stereo.json"},
                                       "phone": {"enabled": True, "interface": LOOPBACK, "port": self.port, "markers": "markers-stereo.json"}}))
        run = subprocess.run([str(BINARY), "--run", "--screens", str(self.window_screens), "--runtime", str(runtime), "--experience", "stereo",
                              "--mode", "fixed", "--eye", "0.45,0.0,-0.16", "--frames", "4", "--output", str(out), "--record", str(record),
                              "--library", str(self.library), "--audio-backend", "none", "--phone-dir", str(self.phone_dir)],
                             env=self.env, capture_output=True, text=True, timeout=120)
        self.assertEqual(run.returncode, 0, run.stderr)
        manifests = [json.loads(line) for line in (out / "manifests.jsonl").read_text().splitlines()]
        self.assertTrue(manifests)
        last = manifests[-1]
        self.assertEqual([s["id"] for s in last["surfaces"]], ["B"])
        self.assertEqual(sorted((x["id"], x["reason"]) for x in last["excluded"]), [("A", "seen from behind"), ("C", "seen from behind")])
        self.assertFalse(last["required_surface_missing"])
        self.assertFalse(self.phone_dir.exists(), "fixed: the phone is not the eye, no listener and no key")
        # The stereo mode can be replayed now (M14): the render-eye log's eyes.
        run = subprocess.run([str(BINARY), "--run", "--screens", str(self.window_screens), "--runtime", str(runtime), "--experience", "stereo",
                              "--mode", "replay", "--replay", str(record / "render-eye.csv"), "--frames", "3", "--library", str(self.library),
                              "--audio-backend", "none", "--phone-dir", str(self.phone_dir)], env=self.env, capture_output=True, text=True, timeout=120)
        self.assertEqual(run.returncode, 0, run.stderr)


if __name__ == "__main__":
    unittest.main()
