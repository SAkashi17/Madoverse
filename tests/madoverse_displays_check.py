#!/usr/bin/env python3
"""The Window's own screens on several displays (docs/madoverse/stereo-displays.md): with the test
presenter (--present-fake, nothing opened) the Window shows each surface on the display its screens
file names, every display of a cycle shows that cycle (the timecode read back from each surface's
picture), a display that goes leaves its surface unshown while the others go on (status, log, notice)
and its surface comes back on it, new screens (SIGHUP) bring their displays, the stereo mode cannot be
chosen while its displays are missing, and without any "display" the anchor surface is on the built-in
display as before (the window mode). The timecode is in the published pictures and in timecode.csv.

The Window runs on the GPU (macOS) or software EGL in fixed-eye mode on a private loopback port with a
private library, runtime and state; no camera, display, window, browser or LAN listener.
"""
import json
import shutil
import signal
import subprocess
import sys
import tempfile
import time
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from madoverse_window_app_check import BINARY, ENV, ROOT, SAMPLES, Server  # noqa: E402

TIMING = ROOT / "build" / "madoverse-display-timing"
MAC = {"id": 1, "uuid": "1E6A6C2E-1111-4A4A-8B8B-0123456789AB", "name": "Built-in Retina Display", "builtin": True, "main": True,
       "size_pt": [1512, 982], "size_px": [3024, 1964], "safe_area_top_pt": 32, "refresh_hz": 120}
AIR = {"id": 7, "uuid": "5E0A1C11-AAAA-4B4B-8C8C-0123456789AB", "name": "MacBook Air", "size_pt": [1470, 956], "size_px": [2940, 1912], "refresh_hz": 60}
PAD = {"id": 9, "uuid": "9F1E2D3C-BBBB-4C4C-9D9D-FEDCBA987654", "name": "iPad", "size_pt": [1210, 834], "size_px": [2420, 1668], "refresh_hz": 60}
EYE = "0.45,0.42,0.45"  # the stereo sample's reference eye: all three surfaces in front


def stereo_screens(path, displays=None):
    """The stereo sample at 480x480 per surface, with each surface's display (None: no display keys)."""
    layout = json.loads((SAMPLES / "screens-stereo.json").read_text())
    for i, surface in enumerate(layout["surfaces"]):
        surface["output_size_px"] = [480, 480]
        if displays and displays[i]:
            surface["display"] = displays[i]
    Path(path).write_text(json.dumps(layout))
    return path


class Displays(unittest.TestCase):
    def setUp(self):
        self.directory = Path(tempfile.mkdtemp(prefix="madoverse-displays-"))
        self.env = dict(ENV, XDG_STATE_HOME=str(self.directory / "state"))
        (self.directory / "library").mkdir()
        self.servers = []

    def tearDown(self):
        for s in self.servers:
            if s.process.poll() is None:
                s.process.terminate()
                try:
                    s.process.wait(10)
                except subprocess.TimeoutExpired:
                    s.process.kill()
            s.process.stdout.close()
            s.process.stderr.close()
        shutil.rmtree(self.directory, ignore_errors=True)

    def displays(self, *items):
        path = self.directory / f"displays-{len(list(self.directory.glob('displays-*')))}.json"
        path.write_text(json.dumps({"displays": list(items)}))
        return path

    def runtime(self, **settings):
        path = self.directory / "runtime.json"
        path.write_text(json.dumps({"schema_version": 1, "app": "madoverse_window", **settings}))
        return path

    def server(self, screens, displays, *extra, runtime=None):
        s = Server(screens, "--mode", "fixed", "--eye", EYE, "--runtime", str(runtime or self.runtime()), "--library", str(self.directory / "library"),
                   "--audio-backend", "none", "--present-fake", str(displays), "--test-hooks", *extra, env=self.env)
        self.servers.append(s)
        return s

    def display_status(self, server):
        return server.json("/api/v1/status")["display"]

    def wait_display(self, server, predicate, timeout=20):
        value = server.wait_for(lambda: (lambda d: d if predicate(d) else None)(self.display_status(server)), timeout)
        self.assertIsNotNone(value, json.dumps(self.display_status(server), ensure_ascii=False)[:2000])
        return value

    def test_three_displays_show_the_same_cycle(self):
        screens = stereo_screens(self.directory / "screens.json", [{"builtin": True}, {"name": "MacBook Air"}, {"uuid": PAD["uuid"].lower()}])
        record = self.directory / "record"
        server = self.server(screens, self.displays(MAC, AIR, PAD), "--timecode", "--record", str(record))
        d = self.wait_display(server, lambda d: d["checks"] and all(s.get("checked", 0) >= 20 for s in d["checks"]["surfaces"].values())
                              and len(d["checks"]["surfaces"]) == 3)
        outputs = {o["surface"]: o for o in d["outputs"]}
        self.assertEqual({k: o["state"] for k, o in outputs.items()}, {"A": "shown", "B": "shown", "C": "shown"})
        self.assertEqual((outputs["A"]["name"], outputs["B"]["name"], outputs["C"]["name"]), ("Built-in Retina Display", "MacBook Air", "iPad"))
        self.assertTrue(outputs["A"]["primary"] and not outputs["B"]["primary"] and not outputs["C"]["primary"], "the built-in display paces the loop")
        self.assertEqual((d["surface"], d["refresh_hz"], d["publish_every"], d["timecode"]), ("A", 120, 4, True))
        self.assertEqual(outputs["C"]["drawable_px"], [2420, 1668])
        checks = d["checks"]
        self.assertEqual(checks["mixed_cycles"], 0, "every display of a cycle shows that cycle")
        for surface, c in checks["surfaces"].items():
            self.assertEqual((c["mismatched"], c["unreadable"]), (0, 0), f"{surface} shows the cycle's own picture")
        self.assertEqual(len(d["connected"]), 3)
        self.assertEqual(server.json("/api/v1/status")["experience"]["mode"], "window")

        # The published pictures carry the same code on every surface, and the log has it.
        status, _, body = server.request("/api/v1/frame-sets/latest?after=0&wait_ms=500")
        self.assertEqual(status, 200)
        server.process.send_signal(signal.SIGTERM)
        server.process.wait(20)
        lines = (record / "timecode.csv").read_text().splitlines()
        self.assertEqual(lines[0], "# surfaces A,B,C")
        self.assertEqual(lines[1], "# primary A")
        self.assertEqual(lines[2], "code,cycle,render_ns,others_done_ns,primary_done_ns")
        rows = [list(map(int, line.split(","))) for line in lines[3:]]
        self.assertGreaterEqual(len(rows), 20, "every presented cycle is logged")
        self.assertTrue(all(r[0] == r[1] % 65536 for r in rows), "the code is the cycle's low 16 bits")
        self.assertTrue(all(r[2] > 0 and r[3] >= r[2] and r[4] >= r[2] for r in rows), "shown after it was rendered")

    def test_published_pictures_carry_the_code(self):
        if not TIMING.exists():
            self.skipTest("build/madoverse-display-timing is missing")
        screens = stereo_screens(self.directory / "screens.json", [{"builtin": True}, {"name": "MacBook Air"}, {"name": "iPad"}])
        output, record = self.directory / "out", self.directory / "record"
        run = subprocess.run([str(BINARY), "--run", "--screens", str(screens), "--mode", "fixed", "--eye", EYE, "--runtime", str(self.runtime()),
                              "--library", str(self.directory / "library"), "--audio-backend", "none", "--present-fake", str(self.displays(MAC, AIR, PAD)),
                              "--timecode", "--frames", "60", "--output", str(output), "--output-png", "--record", str(record)],
                             capture_output=True, text=True, env=self.env, timeout=120)
        self.assertEqual(run.returncode, 0, run.stderr)
        read = subprocess.run([str(TIMING), "--read", *(str(output / f"{s}.png") for s in "ABC")], capture_output=True, text=True, timeout=60)
        if read.returncode == 3:
            self.skipTest("no ArUco in this OpenCV")
        self.assertEqual(read.returncode, 0, read.stderr)
        pictures = json.loads(read.stdout)
        codes = []
        for index, picture in enumerate(pictures):
            self.assertEqual(len(picture["panels"]), 1, picture)
            panel = picture["panels"][0]
            self.assertEqual((panel["surface"], panel["markers"]), (index, 2), "surface k shows markers 2k and 2k+1")
            self.assertIsNotNone(panel["code"], picture)
            codes.append(panel["code"])
        self.assertEqual(len(set(codes)), 1, f"one FrameSet, one code: {codes}")
        logged = {int(line.split(",")[0]) for line in (record / "timecode.csv").read_text().splitlines()[3:]}
        self.assertIn(codes[0], logged)

    def test_a_display_goes_and_comes_back(self):
        screens = stereo_screens(self.directory / "screens.json", [{"builtin": True}, {"name": "MacBook Air"}, {"name": "iPad"}])
        server = self.server(screens, self.displays(MAC, AIR, PAD))
        self.wait_display(server, lambda d: len(d["checks"]["surfaces"]) == 3)
        # Sidecar disconnected: C is no longer shown; A and B go on; nothing moves to another display.
        status, _, body = server.request("/api/v1/debug/displays", "POST", body={"displays": [MAC, AIR]})
        self.assertEqual(status, 204, body)
        d = self.wait_display(server, lambda d: {o["surface"]: o["state"] for o in d["outputs"]} == {"A": "shown", "B": "shown", "C": "missing"})
        self.assertTrue(any(e["surface"] == "C" and e["from"] == "shown" and e["to"] == "missing" and e["display"] == "iPad" for e in d["events"]), d["events"])
        self.assertIn("つながっていません", next(o for o in d["outputs"] if o["surface"] == "C")["reason"])
        notice = server.json("/api/v1/status")["notice"]["text"]
        self.assertIn("残りの面で続けます", notice)
        before = {k: v["presented"] for k, v in self.display_status(server)["checks"]["surfaces"].items()}
        time.sleep(0.5)
        after = {k: v["presented"] for k, v in self.display_status(server)["checks"]["surfaces"].items()}
        self.assertGreater(after["A"], before["A"])
        self.assertGreater(after["B"], before["B"])
        self.assertEqual(after["C"], before["C"], "a surface without its display is not shown anywhere")
        self.assertEqual(server.json("/api/v1/status")["experience"]["surfaces"], 3, "the surface is still drawn and published")
        # Back, with a new display number: on the iPad again.
        pad = dict(PAD, id=12)
        self.assertEqual(server.request("/api/v1/debug/displays", "POST", body={"displays": [MAC, AIR, pad]})[0], 204)
        d = self.wait_display(server, lambda d: all(o["state"] == "shown" for o in d["outputs"]))
        self.assertEqual(next(o for o in d["outputs"] if o["surface"] == "C")["name"], "iPad")
        self.assertGreaterEqual(d["changes"], 2)
        # The built-in display stays the one that paces, whatever else comes and goes.
        self.assertEqual(d["surface"], "A")
        # The hook is for tests only, and checks its input.
        self.assertEqual(server.request("/api/v1/debug/displays", "POST", body={"displays": [{"id": 1}]})[0], 400)
        # The log (stderr; the app's log file) says what happened.
        server.process.send_signal(signal.SIGTERM)
        _, log = server.process.communicate(timeout=20)
        self.assertIn("display: surface C shown -> missing (iPad)", log)
        self.assertIn("display: surface C missing -> shown (iPad)", log)

    def test_the_window_mode_as_before(self):
        # No "display" anywhere: the anchor surface on the built-in display (the window mode's screen).
        screens = self.directory / "one.json"
        layout = json.loads((SAMPLES / "screens-mbp14-full.json").read_text())
        screens.write_text(json.dumps(layout))
        server = Server(screens, "--mode", "fixed", "--eye", "0,0,0.6", "--runtime", str(self.runtime()), "--library", str(self.directory / "library"),
                        "--audio-backend", "none", "--present-fake", str(self.displays(MAC, AIR)), env=self.env)
        self.servers.append(server)
        d = self.wait_display(server, lambda d: d["presented"] > 10)
        self.assertEqual([(o["surface"], o["state"], o["primary"], o["display"]) for o in d["outputs"]], [("A", "shown", True, {"builtin": True})])
        self.assertEqual((d["surface"], d["refresh_hz"], d["publish_every"], d["drawable_px"]), ("A", 120, 4, [3024, 1964]))
        # Without the built-in display the window mode has nothing to show: the Window refuses to start.
        run = subprocess.run([str(BINARY), "--run", "--screens", str(screens), "--mode", "fixed", "--eye", "0,0,0.6", "--runtime", str(self.runtime()),
                              "--library", str(self.directory / "library"), "--audio-backend", "none", "--present-fake", str(self.displays(AIR)),
                              "--frames", "5"], capture_output=True, text=True, env=self.env, timeout=60)
        self.assertNotEqual(run.returncode, 0)
        self.assertIn("no built-in display", run.stderr)

    def test_new_screens_bring_their_displays(self):
        screens = stereo_screens(self.directory / "screens.json")
        server = self.server(screens, self.displays(MAC, AIR, PAD))
        d = self.wait_display(server, lambda d: d["presented"] > 5)
        self.assertEqual([(o["surface"], o["state"]) for o in d["outputs"]], [("A", "shown")], "no display keys: the anchor only")
        stereo_screens(screens, [{"builtin": True}, {"name": "MacBook Air"}, {"name": "iPad"}])
        server.process.send_signal(signal.SIGHUP)
        d = self.wait_display(server, lambda d: len(d["outputs"]) == 3 and all(o["state"] == "shown" for o in d["outputs"]))
        self.assertEqual([o["surface"] for o in d["outputs"]], ["A", "B", "C"])

    def test_the_stereo_mode_needs_its_displays(self):
        one = self.directory / "one.json"
        one.write_text((SAMPLES / "screens-mbp14-full.json").read_text())
        stereo = stereo_screens(self.directory / "screens-stereo.json", [{"builtin": True}, {"name": "MacBook Air"}, {"name": "iPad"}])
        runtime = self.runtime(experience_screens={"stereo": str(stereo)}, phone={"enabled": True, "interface": "en0"})
        server = Server(one, "--mode", "fixed", "--eye", "0,0,0.6", "--runtime", str(runtime), "--library", str(self.directory / "library"),
                        "--audio-backend", "none", "--present-fake", str(self.displays(MAC)), "--test-hooks", env=self.env)
        self.servers.append(server)

        def stereo_mode():
            return next(m for m in server.json("/api/v1/status")["experience"]["modes"] if m["id"] == "stereo")
        m = stereo_mode()
        self.assertEqual((m["available"], m["reason_code"]), (False, "displays_missing"))
        self.assertIn("面B", m["reason"])
        self.assertIn("面C", m["reason"])
        status, _, body = server.request("/api/v1/experience", "POST", body={"mode": "stereo"})
        self.assertEqual(status, 409, body)
        self.assertEqual(json.loads(body)["reason_code"], "displays_missing")
        # Sidecar and AirPlay connected: the stereo mode can be chosen (it is not switched to here: the
        # phone's listener would open on a LAN interface).
        self.assertEqual(server.request("/api/v1/debug/displays", "POST", body={"displays": [MAC, AIR, PAD]})[0], 204)
        self.assertTrue(server.wait_for(lambda: stereo_mode()["available"], 10), stereo_mode())


if __name__ == "__main__":
    unittest.main(verbosity=2)
