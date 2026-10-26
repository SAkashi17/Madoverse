#!/usr/bin/env python3
"""The trick-art game in the running Window (M15; SPEC 6.9, 6.10, 13.6, 17.3; T63 through the Window).

The Window runs the stereo mode (the sample's three surfaces at half size, software EGL / the GPU on
macOS) on the island from build/madoverse-make-island, which writes a glow with a cue for every figure's
pieces (motion.json, trick.json effect) and a hidden fourth figure (after the other three), the phone listener on the loopback interface only and TLS in a private
directory, a private library, runtime and state. The mock phone (build/madoverse-phone-mock) pairs, and
walks a synthetic camera from 15 degrees off to the middle of a figure's viewpoint range and holds it
there, sending the marker corners it sees. Checked: the phone hears "game" (the hint rising, the hold)
and "cleared"; experience.game counts the figure found; its glow's cue starts at the clear's motion time;
the progress file remembers it; a reset forgets it; the record's game.jsonl replays (--game-replay) to the
same clears at the same render and motion times without touching the progress file. The light arrow
(clear: shoot, 2026-10-26): holding does not clear; the mock phone shoots once from 15 degrees off (a
miss) and once from the viewpoint (a hit); the phone hears "shot" for both and "cleared" for the hit,
which clears when the arrow arrives; the record's shots replay to the same hit and clear.

No camera, display, browser or LAN listener. A mock phone's results are never a real phone's pass
(SPEC 0.5): the real iPhone with three screens stays not_run.
"""
import json
import math
import os
import platform
import shutil
import socket
import subprocess
import sys
import tempfile
import time
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from madoverse_window_app_check import BINARY, ENV, ROOT, SAMPLES, Server, small_screens  # noqa: E402

MOCK = ROOT / "build" / "madoverse-phone-mock"
ISLAND = ROOT / "build" / "madoverse-make-island"
LOOPBACK = "lo0" if platform.system() == "Darwin" else "lo"


def free_port():
    with socket.socket() as s:
        s.bind(("127.0.0.1", 0))
        return s.getsockname()[1]


def tilted(v, up, angle_deg):
    """v turned by angle_deg towards the side (up x v), as tiltedDirection at azimuth 90."""
    up_on = [u - x * sum(a * b for a, b in zip(up, v)) for u, x in zip(up, v)]
    n = math.sqrt(sum(a * a for a in up_on))
    up_on = [a / n for a in up_on]
    side = [v[1] * up_on[2] - v[2] * up_on[1], v[2] * up_on[0] - v[0] * up_on[2], v[0] * up_on[1] - v[1] * up_on[0]]
    a = math.radians(angle_deg)
    return [math.cos(a) * x + math.sin(a) * s for x, s in zip(v, side)]


class Game(unittest.TestCase):
    def setUp(self):
        self.directory = Path(tempfile.mkdtemp(prefix="madoverse-game-"))
        self.state = self.directory / "state"
        self.env = dict(ENV, XDG_STATE_HOME=str(self.state))
        self.window_screens = small_screens("screens-one.json", self.directory)
        small_screens("screens-stereo.json", self.directory, "screens-stereo.json")
        shutil.copy(SAMPLES / "markers-stereo.json", self.directory / "markers-stereo.json")
        self.library = self.directory / "library"
        run = subprocess.run([str(ISLAND), "--screens", str(SAMPLES / "screens-stereo.json"), "--library", str(self.library), "--clear", "hold"],
                             capture_output=True, text=True, env=self.env, timeout=300)
        self.assertEqual(run.returncode, 0, run.stderr[-2000:])
        self.pack = self.library / "stereo_island" / "1"
        # A glow with a cue on every figure's pieces, started by its clear (SPEC 6.7, 6.10): the generator's.
        trick = json.loads((self.pack / "trick.json").read_text())
        motion = {e["id"]: e for e in json.loads((self.pack / "motion.json").read_text())["effects"]}
        for f in trick["figures"]:
            self.assertEqual(f["effect"]["motion_ids"][0], f["id"] + "_glow")
            self.assertIn("cue", motion[f["id"] + "_glow"])
        self.figures = trick["figures"]
        self.open_figures = [f for f in self.figures if "after" not in f]  # the hidden one waits for these
        self.phone_dir = self.directory / "phone"
        self.port = free_port()
        self.runtime = self.directory / "runtime.json"
        self.runtime.write_text(json.dumps({"schema_version": 1, "app": "madoverse_window", "experience": "stereo",
                                            "experience_screens": {"stereo": "screens-stereo.json"},
                                            "phone": {"enabled": True, "interface": LOOPBACK, "port": self.port, "markers": "markers-stereo.json",
                                                      "pairing_code_ttl_s": 60}}))

    def tearDown(self):
        shutil.rmtree(self.directory, ignore_errors=True)

    def path_to(self, figure, name):
        """15 degrees off to the middle of the range over 1 s, then held: lines t,eye,target."""
        middle = sum(figure["distance_m"]) / 2
        centre, view = figure["center_m"], figure["view_direction"]
        off = tilted(view, figure["up"], 15)
        path = self.directory / name
        lines = []
        for t, d in ((0.0, off), (0.3, off), (1.3, view), (9.0, view)):
            eye = [c + x * middle for c, x in zip(centre, d)]
            lines.append(",".join(f"{v:.9f}" for v in [t, *eye, *centre]))
        path.write_text("\n".join(lines) + "\n")
        return path

    def mock(self, *args):
        return subprocess.Popen([str(MOCK), "--port", str(self.port), *args], stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)

    def test_a_figure_cleared_through_the_phone_and_replayed(self):
        record = self.directory / "record"
        server = Server(self.window_screens, "--mode", "mouse", "--runtime", str(self.runtime), "--library", str(self.library), "--scene", "stereo_island",
                        "--audio-backend", "none", "--phone-dir", str(self.phone_dir), "--record", str(record), env=self.env)
        try:
            def experience():
                return server.json("/api/v1/status")["experience"]

            ready = server.wait_for(lambda: (lambda e: e if e["phone"]["listening"] and e["game"] and e["game"].get("figures") else None)(experience()), 30)
            self.assertIsNotNone(ready, experience())
            if "tls_unavailable" in ready["phone"]["error"]:
                self.skipTest("built without OpenSSL: " + ready["phone"]["tls"])  # not_run
            game = ready["game"]
            self.assertEqual((game["state"], game["pack_id"], game["version"], game["found"], game["total"], game["order"], game["hint_mode"]),
                             ("playing", "stereo_island", 1, 0, len(self.figures), "free", "soft"), game)
            self.assertEqual([f["id"] for f in game["figures"]], [f["id"] for f in self.figures])
            self.assertTrue(game["progress_file"].startswith(str(self.state)), game["progress_file"])
            self.assertEqual(server.request("/api/v1/experience/game", "POST", body={"action": "again"})[0], 400)
            self.assertEqual(server.request("/api/v1/experience/game", "POST", body={"action": "reset"}, token=False)[0], 403)
            code, _, body = server.request("/api/v1/phone/pairing", "POST")
            self.assertEqual(code, 200, body)
            qr = json.loads(json.loads(body)["qr_text"])
            # Walk to each figure in turn until one is cleared (a viewpoint must see enough printed markers).
            token, cleared, figure = self.directory / "token", None, None
            for i, f in enumerate(self.open_figures):
                received = self.directory / f"received-{f['id']}.jsonl"
                auth = ["--pair", qr["code"], "--token-out", str(token)] if i == 0 else ["--token-file", str(token)]
                run = self.mock("--cert-sha256", qr["cert_sha256"], *auth, "--seconds", "3.4", "--path", str(self.path_to(f, f"path-{f['id']}.csv")),
                                "--up", ",".join(map(str, f["up"])), "--orientation-deg", "90", "--noise-px", "0.2", "--received-out", str(received))
                out, err = run.communicate(timeout=60)
                self.assertEqual(run.returncode, 0, out + err)
                summary = json.loads(out.strip().splitlines()[-1])
                if summary["types"].get("cleared"):
                    cleared, figure = summary, f
                    break
                time.sleep(0.3)
            self.assertIsNotNone(cleared, "no figure was cleared from its viewpoint")
            messages = [json.loads(line) for line in received.read_text().splitlines()]
            done = [m for m in messages if m["type"] == "cleared"]
            self.assertEqual(len(done), 1, done)
            label = figure.get("title") or figure["id"]
            self.assertEqual((done[0]["v"], done[0]["figure_id"], done[0]["label"], done[0]["figures_cleared"], done[0]["figures_total"]),
                             (1, figure["id"], label, 1, len(self.figures)))
            games = [m for m in messages if m["type"] == "game"]
            self.assertGreater(len(games), 5, "the phone hears the game")
            self.assertLessEqual(len(games), 10 * 3.4 + 5, "at most 10 Hz (and once on the clear)")
            for m in games:
                self.assertTrue(set(m) <= {"v", "type", "figures_total", "figures_cleared", "figure_id", "hold", "hint", "clear", "ready"}, m)
                self.assertEqual((m["clear"], m["ready"]), ("hold", False), m)
                self.assertTrue(0 <= m["hint"] <= 1 and 0 <= m["hold"] <= 1, m)
            hints = [m["hint"] for m in games if m["figures_cleared"] == 0]
            self.assertTrue(any(0 < h < 1 for h in hints) and max(hints) == 1, hints)
            self.assertTrue(any(m["hold"] > 0 and m.get("figure_id") == figure["id"] for m in games), "the hold is reported")
            self.assertEqual(games[-1]["figures_cleared"], 1)
            # The status, the effect's cue and the progress file.
            game = server.wait_for(lambda: (lambda g: g if g["found"] == 1 else None)(experience()["game"]), 5)
            self.assertIsNotNone(game)
            self.assertEqual([f["found"] for f in game["figures"]], [f["id"] == figure["id"] for f in self.figures])
            self.assertEqual(game["clears"], 1)
            self.assertEqual([c["id"] for c in game["cues"]["motion"]], [figure["id"] + "_glow"])
            cue = game["cues"]["motion"][0]
            progress = json.loads(Path(game["progress_file"]).read_text())
            self.assertEqual(progress["packs"]["stereo_island"]["1"]["found"], [figure["id"]])
            # Play again: the figure is hidden again and the progress forgotten.
            self.assertEqual(server.request("/api/v1/experience/game", "POST", body={"action": "reset"})[0], 202)
            game = server.wait_for(lambda: (lambda g: g if g["found"] == 0 else None)(experience()["game"]), 5)
            self.assertIsNotNone(game)
            self.assertEqual(game["cues"]["motion"], [], "the effects stop")
            self.assertNotIn("stereo_island", json.loads(Path(game["progress_file"]).read_text())["packs"])
            time.sleep(0.3)
        finally:
            server.stop(10)
        # The record: the figure's clear, its cue at the clear's motion time, the reset.
        log = [json.loads(line) for line in (record / "game.jsonl").read_text().splitlines()]
        clears = [(l["figure"], l["render_ns"], l["motion_ns"]) for l in log if l["type"] == "clear"]
        self.assertEqual([c[0] for c in clears], [figure["id"]])
        self.assertEqual([l["type"] for l in log if l["type"] in ("start", "reset")], ["start", "reset"])
        self.assertEqual(cue["start_ns"], clears[0][2], "the glow starts at the clear's motion time")
        views = [l for l in log if l["type"] == "view"]
        self.assertTrue(any(l["tracking"] for l in views) and all(len(l["r"]) == 9 and l["rotation_deg"] in (0, 90) for l in views))
        # Replay: the same clears at the same times, the progress file untouched (another state directory).
        replay_state = self.directory / "replay-state"
        again = self.directory / "again"
        frames = len((record / "render-eye.csv").read_text().splitlines()) - 1
        run = subprocess.run([str(BINARY), "--run", "--screens", str(self.window_screens), "--runtime", str(self.runtime), "--experience", "stereo",
                              "--mode", "replay", "--replay", str(record / "render-eye.csv"), "--media-replay", str(record / "media.csv"),
                              "--game-replay", str(record / "game.jsonl"), "--scene", "stereo_island", "--frames", str(frames + 30),
                              "--library", str(self.library), "--audio-backend", "none", "--phone-dir", str(self.phone_dir), "--record", str(again)],
                             env=dict(self.env, XDG_STATE_HOME=str(replay_state)), capture_output=True, text=True, timeout=600)
        self.assertEqual(run.returncode, 0, run.stderr[-3000:])
        replayed = [json.loads(line) for line in (again / "game.jsonl").read_text().splitlines()]
        self.assertEqual([(l["figure"], l["render_ns"], l["motion_ns"]) for l in replayed if l["type"] == "clear"], clears,
                         "the replay clears the same figure at the same render and motion times")
        self.assertEqual([l["type"] for l in replayed if l["type"] in ("start", "reset")], ["start", "reset"])
        self.assertFalse((replay_state / "madoverse" / "trick-progress.json").exists(), "a replay never writes the progress")
        hold = [l for l in log if l["type"] == "view" and l["tracking"]]
        print(f"\n  cleared {figure['id']} (tried {[f['id'] for f in self.figures].index(figure['id']) + 1} figure(s)); clear at render {clears[0][1]} ns, "
              f"motion {clears[0][2]} ns; replayed alike from {len(views)} logged views ({len(hold)} tracked)", file=sys.stderr)
        self.assertEqual(server.process.returncode, 0)

    def test_a_figure_shot_through_the_phone_and_replayed(self):
        # The same island, cleared by the light arrow (the generator's default since 2026-10-26).
        trick = json.loads((self.pack / "trick.json").read_text())
        trick["clear"] = "shoot"
        (self.pack / "trick.json").write_text(json.dumps(trick, ensure_ascii=False))
        record = self.directory / "record"
        server = Server(self.window_screens, "--mode", "mouse", "--runtime", str(self.runtime), "--library", str(self.library), "--scene", "stereo_island",
                        "--audio-backend", "none", "--phone-dir", str(self.phone_dir), "--record", str(record), env=self.env)
        try:
            def experience():
                return server.json("/api/v1/status")["experience"]

            ready = server.wait_for(lambda: (lambda e: e if e["phone"]["listening"] and e["game"] and e["game"].get("figures") else None)(experience()), 30)
            self.assertIsNotNone(ready, experience())
            if "tls_unavailable" in ready["phone"]["error"]:
                self.skipTest("built without OpenSSL: " + ready["phone"]["tls"])  # not_run
            self.assertEqual((ready["game"]["clear"], ready["game"]["shots"]["count"]), ("shoot", 0))
            code, _, body = server.request("/api/v1/phone/pairing", "POST")
            self.assertEqual(code, 200, body)
            qr = json.loads(json.loads(body)["qr_text"])
            # 15 degrees off until 0.3 s, at the viewpoint from 1.3 s: a shot at 0.15 s misses, one at 2.6 s
            # (held 1.3 s, more than hold_s: holding alone does not clear) hits.
            token, hit, figure = self.directory / "token", None, None
            for i, f in enumerate(self.open_figures):
                received = self.directory / f"shot-{f['id']}.jsonl"
                auth = ["--pair", qr["code"], "--token-out", str(token)] if i == 0 else ["--token-file", str(token)]
                run = self.mock("--cert-sha256", qr["cert_sha256"], *auth, "--seconds", "3.4", "--path", str(self.path_to(f, f"shot-{f['id']}.csv")),
                                "--up", ",".join(map(str, f["up"])), "--orientation-deg", "90", "--noise-px", "0.2", "--shoot-at", "0.15,2.6",
                                "--received-out", str(received))
                out, err = run.communicate(timeout=60)
                self.assertEqual(run.returncode, 0, out + err)
                summary = json.loads(out.strip().splitlines()[-1])
                self.assertEqual(summary["shots"], 2)
                if summary["types"].get("cleared"):
                    hit, figure = summary, f
                    break
                time.sleep(0.3)
            self.assertIsNotNone(hit, "no figure was shot from its viewpoint")
            messages = [json.loads(line) for line in received.read_text().splitlines()]
            shots = [m for m in messages if m["type"] == "shot"]
            self.assertEqual([(m["seq"], m["hit"], m.get("figure_id")) for m in shots], [(0, False, None), (1, True, figure["id"])])
            done = [m for m in messages if m["type"] == "cleared"]
            self.assertEqual([m["figure_id"] for m in done], [figure["id"]], "cleared once, by the arrow")
            games = [m for m in messages if m["type"] == "game"]
            self.assertTrue(all(m["clear"] == "shoot" and m["hold"] == 0 for m in games), "no hold with the arrow")
            self.assertTrue(any(m["ready"] for m in games if m["figures_cleared"] == 0), "the phone hears when the figure forms")
            game = server.wait_for(lambda: (lambda g: g if g["found"] == 1 else None)(experience()["game"]), 5)
            self.assertIsNotNone(game)
            self.assertEqual((game["shots"]["count"], game["shots"]["hits"], game["clears"]), (2, 1, 1))
            self.assertEqual(server.request("/api/v1/experience/game", "POST", body={"action": "shoot"})[0], 202, "the API shoots too")
            self.assertIsNotNone(server.wait_for(lambda: (lambda g: g if g["shots"]["count"] == 3 else None)(experience()["game"]), 5))
            self.assertEqual(experience()["game"]["shots"]["hits"], 1, "without the phone tracked it misses")
            self.assertEqual(server.json("/api/v1/status")["experience"]["phone"]["counts"]["shots"], 2)
        finally:
            server.stop(10)
        log = [json.loads(line) for line in (record / "game.jsonl").read_text().splitlines()]
        shots = [(l["seq"], l["figure"], l["render_ns"], l["motion_ns"]) for l in log if l["type"] == "shoot"]
        clears = [(l["figure"], l["render_ns"], l["motion_ns"]) for l in log if l["type"] == "clear"]
        self.assertEqual([(s[0], s[1]) for s in shots[:2]], [(0, ""), (1, figure["id"])])
        self.assertEqual(clears, [(figure["id"], shots[1][2] + 300_000_000, shots[1][3] + 300_000_000)], "the clear when the arrow arrives")
        replay_state = self.directory / "replay-state"
        again = self.directory / "again"
        frames = len((record / "render-eye.csv").read_text().splitlines()) - 1
        run = subprocess.run([str(BINARY), "--run", "--screens", str(self.window_screens), "--runtime", str(self.runtime), "--experience", "stereo",
                              "--mode", "replay", "--replay", str(record / "render-eye.csv"), "--media-replay", str(record / "media.csv"),
                              "--game-replay", str(record / "game.jsonl"), "--scene", "stereo_island", "--frames", str(frames + 30),
                              "--library", str(self.library), "--audio-backend", "none", "--phone-dir", str(self.phone_dir), "--record", str(again)],
                             env=dict(self.env, XDG_STATE_HOME=str(replay_state)), capture_output=True, text=True, timeout=600)
        self.assertEqual(run.returncode, 0, run.stderr[-3000:])
        replayed = [json.loads(line) for line in (again / "game.jsonl").read_text().splitlines()]
        self.assertEqual([(l["seq"], l["figure"], l["render_ns"], l["motion_ns"]) for l in replayed if l["type"] == "shoot"], shots,
                         "the replay shoots the same arrows on the same views")
        self.assertEqual([(l["figure"], l["render_ns"], l["motion_ns"]) for l in replayed if l["type"] == "clear"], clears)
        print(f"\n  shot {figure['id']}: a miss from 15 degrees off, a hit from the viewpoint, cleared {clears[0][1] - shots[1][2]} ns after the shot; "
              f"replayed alike", file=sys.stderr)
        self.assertEqual(server.process.returncode, 0)

    def test_the_next_stage_after_the_last_figure(self):
        """A run of stages (the user, 2026-10-26: "次のステージに自動的に進みたい"): stage 1 of 2 (one figure, next
        stage_b) and stage 2 of 2. The last figure of stage 1 shot from its viewpoint: the phone hears the stage in
        its game messages, the status counts down, and the Window goes on to stage_b by itself; stage 2 has no next."""
        for pack_id, figure, stage, extra in (("stage_a", "drop", "1/2", ["--next", "stage_b"]), ("stage_b", "star", "2/2", [])):
            run = subprocess.run([str(ISLAND), "--screens", str(SAMPLES / "screens-stereo.json"), "--library", str(self.library), "--id", pack_id,
                                  "--figures", figure, "--hidden", "none", "--stage-number", stage, *extra,
                                  "--min-screen-distance", "0.15"],  # the sample's small box: the stages are what is tested here
                                 capture_output=True, text=True,
                                 env=self.env, timeout=300)
            self.assertEqual(run.returncode, 0, run.stderr[-2000:])
        trick = json.loads((self.library / "stage_a" / "1" / "trick.json").read_text())
        self.assertEqual((trick["clear"], trick["stage"]), ("shoot", {"number": 1, "count": 2, "next": "stage_b"}))
        self.assertEqual(json.loads((self.library / "stage_b" / "1" / "trick.json").read_text())["stage"], {"number": 2, "count": 2})
        f = trick["figures"][0]
        server = Server(self.window_screens, "--mode", "mouse", "--runtime", str(self.runtime), "--library", str(self.library), "--scene", "stage_a",
                        "--audio-backend", "none", "--phone-dir", str(self.phone_dir), env=self.env)
        try:
            def game():
                return server.json("/api/v1/status")["experience"]["game"]

            ready = server.wait_for(lambda: (lambda e: e if e["phone"]["listening"] and e["game"] and e["game"].get("figures") else None)(
                server.json("/api/v1/status")["experience"]), 30)
            self.assertIsNotNone(ready)
            if "tls_unavailable" in ready["phone"]["error"]:
                self.skipTest("built without OpenSSL: " + ready["phone"]["tls"])  # not_run
            self.assertEqual((ready["game"]["pack_id"], ready["game"]["stage"]["number"], ready["game"]["stage"]["next"]), ("stage_a", 1, "stage_b"))
            code, _, body = server.request("/api/v1/phone/pairing", "POST")
            self.assertEqual(code, 200, body)
            qr = json.loads(json.loads(body)["qr_text"])
            received = self.directory / "stage.jsonl"
            run = self.mock("--cert-sha256", qr["cert_sha256"], "--pair", qr["code"], "--seconds", "3.4", "--path", str(self.path_to(f, "stage.csv")),
                            "--up", ",".join(map(str, f["up"])), "--orientation-deg", "90", "--noise-px", "0.2", "--shoot-at", "2.6",
                            "--received-out", str(received))
            out, err = run.communicate(timeout=60)
            self.assertEqual(run.returncode, 0, out + err)
            messages = [json.loads(line) for line in received.read_text().splitlines()]
            self.assertEqual([m["figure_id"] for m in messages if m["type"] == "cleared"], ["drop"], out)
            games = [m for m in messages if m["type"] == "game"]
            self.assertTrue(games and all(m.get("stage") == {"number": 1, "count": 2} for m in games), "the phone hears the stage")
            waiting = server.wait_for(lambda: (lambda g: g if g["pack_id"] == "stage_a" and g["state"] == "complete" else None)(game()), 5)
            self.assertIsNotNone(waiting)
            self.assertTrue(0 < waiting["stage"]["advance_in_s"] <= 6, waiting["stage"])
            nxt = server.wait_for(lambda: (lambda g: g if g["pack_id"] == "stage_b" else None)(game()), 15)
            self.assertIsNotNone(nxt, game())
            self.assertEqual((nxt["stage"]["number"], nxt["stage"]["count"], nxt["stage"]["next"], nxt["state"], nxt["found"]), (2, 2, "", "playing", 0))
        finally:
            server.stop(10)

    def test_no_game_without_the_phone_and_found_figures_kept(self):
        # Found before: the progress file is read when the scene starts; a fixed eye (no phone) never clears.
        progress = self.state / "madoverse" / "trick-progress.json"
        progress.parent.mkdir(parents=True)
        progress.write_text(json.dumps({"schema_version": 1, "packs": {"stereo_island": {"1": {"found": [self.figures[0]["id"]]}}}}))
        f = self.figures[1]
        eye = [c + v * sum(f["distance_m"]) / 2 for c, v in zip(f["center_m"], f["view_direction"])]
        server = Server(self.window_screens, "--mode", "fixed", "--eye", ",".join(map(str, eye)), "--runtime", str(self.runtime), "--experience", "stereo",
                        "--library", str(self.library), "--scene", "stereo_island", "--audio-backend", "none", "--phone-dir", str(self.phone_dir), env=self.env)
        try:
            game = server.wait_for(lambda: (lambda g: g if g and g.get("figures") else None)(server.json("/api/v1/status")["experience"]["game"]), 30)
            self.assertIsNotNone(game)
            self.assertEqual((game["found"], [x["found"] for x in game["figures"]]), (1, [True] + [False] * (len(self.figures) - 1)))
            time.sleep(1.0)
            game = server.json("/api/v1/status")["experience"]["game"]
            self.assertEqual((game["found"], game["hint"]["strength"], game["holding"]), (1, 0, None), "no phone: nothing is judged as tracked")
            # The window mode has no game.
            code, _, body = server.request("/api/v1/experience", "POST", body={"mode": "window"})
            self.assertEqual(code, 202, body)
            done = server.wait_for(lambda: (lambda e: e if e["mode"] == "window" else None)(server.json("/api/v1/status")["experience"]), 30)
            self.assertIsNotNone(done)
            self.assertIsNone(done["game"])
            self.assertEqual(server.request("/api/v1/experience/game", "POST", body={"action": "reset"})[0], 409)
        finally:
            server.stop(10)
        self.assertEqual(json.loads(progress.read_text())["packs"]["stereo_island"]["1"]["found"], [self.figures[0]["id"]], "untouched")

    def test_processing_view_in_the_stereo_mode(self):
        """--debug-view in the stereo mode (the user, 2026-10-26): the processing view (the phone's markers, the maps,
        the numbers; here no phone) over the top centre of surface A, the corners and the other surfaces unchanged."""
        from madoverse_scene_app_check import read_png
        f = self.figures[1]
        eye = [c + v * sum(f["distance_m"]) / 2 for c, v in zip(f["center_m"], f["view_direction"])]
        pictures = {}

        def drawn(out):  # the surfaces of the last frame set: from this viewpoint A and C are seen from behind
            return [s["id"] for s in json.loads((out / "latest.json").read_text())["surfaces"]]
        for name, extra in (("plain", []), ("view", ["--debug-view"])):
            out = self.directory / name
            run = subprocess.run([str(BINARY), "--run", "--screens", str(self.window_screens), "--mode", "fixed", "--eye", ",".join(map(str, eye)),
                                  "--runtime", str(self.runtime), "--experience", "stereo", "--library", str(self.library), "--scene", "stereo_island",
                                  "--audio-backend", "none", "--phone-dir", str(self.phone_dir), "--paused", "--frames", "45", "--output", str(out),
                                  "--output-png", *extra], env=self.env, capture_output=True, text=True, timeout=180)
            self.assertEqual(run.returncode, 0, run.stderr[-2000:])
            status = json.loads((out / "status.json").read_text())
            self.assertEqual(status["debug_view"], {"enabled": name == "view", "available": True, "camera": False, "mode": "stereo"})
            pictures[name] = {s: read_png(out / f"{s}.png") for s in drawn(out)}

        def changed(surface, x0, x1, y0, y1):
            w, h, c, plain = pictures["plain"][surface]
            view = pictures["view"][surface][3]
            total = same = 0
            for y in range(int(y0 * h) + 2, int(y1 * h) - 2, 3):
                for x in range(int(x0 * w) + 2, int(x1 * w) - 2, 3):
                    total += 1
                    p, q = plain[y][x * c:x * c + 3], view[y][x * c:x * c + 3]
                    same += max(abs(p[k] - q[k]) for k in range(3)) <= 2
            return 1 - same / total
        shown = list(pictures["view"])
        self.assertEqual(shown, list(pictures["plain"]))
        # The anchor A is not drawn from this viewpoint: the view goes to the first surface drawn.
        self.assertNotIn("A", shown)
        first, others = shown[0], shown[1:]
        self.assertGreater(changed(first, 0.30, 0.70, 0.03, 0.28), 0.5, f"the view at the top centre of {first}")
        for corner in ((0, 0.12, 0, 0.12), (0.88, 1, 0, 0.12), (0, 0.12, 0.88, 1), (0.88, 1, 0.88, 1)):
            self.assertLess(changed(first, *corner), 0.01, f"{first}'s corner {corner} keeps what was there (the screen markers)")
        for surface in others:
            self.assertLess(changed(surface, 0, 1, 0, 1), 0.01, f"{surface} unchanged")


if __name__ == "__main__":
    unittest.main(verbosity=2)
