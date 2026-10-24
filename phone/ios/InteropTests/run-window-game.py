#!/usr/bin/env python3
"""The trick-art game through the phone app's PhoneLink: the real Window sends "game" and "cleared" (M15).

The Window runs the stereo mode on the island of build/madoverse-make-island (a private library), with its phone
listener on the loopback interface only (interop_common.py). The app's PhoneLink pairs and sends marker corners of a
synthetic camera that walks, for one figure after another, from 15 degrees off to the middle of the figure's
viewpoint range and holds there, with the screen's top towards the figure's up (the M15 test's path,
tests/madoverse_game_check.py). Checked: every "game" and "cleared" is decoded by the app (no protocol error, no
reconnection), the hint rises to 1, the hold is reported for the figure, one "cleared" with the figure's id and
label, and the Window counts the figure found.

A synthetic camera is never a real phone's pass (SPEC 0.5): the iPhone with three screens stays not_run.

Usage: phone/ios/InteropTests/run-window-game.py [--window-repo DIR]
Exit status: 0 all pass, 1 a failure, 2 not run (no Window or island tool).
"""
import json, math, random, subprocess, sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import interop_common as ic  # noqa: E402

REPO = ic.window_repo()
ISLAND = REPO / "build" / "madoverse-make-island"
if not ISLAND.exists():
    print(f"not_run: {ISLAND} is missing (make build/madoverse-make-island)")
    sys.exit(2)
HARNESS = ic.build_harness()
results = ic.Results()
check, wait = results.check, ic.wait


def tilted(v, up, angle_deg):
    """v turned by angle_deg towards the side (up x v), as in tests/madoverse_game_check.py."""
    up_on = ic.norm(ic.sub(up, ic.mul(v, ic.dot(up, v))))
    side = ic.cross(v, up_on)
    a = math.radians(angle_deg)
    return ic.add(ic.mul(v, math.cos(a)), ic.mul(side, math.sin(a)))


def path_frames(figure, markers, rng, seconds=4.0):
    """60 Hz frames: 15 degrees off for 0.3 s, to the middle of the range by 1.3 s, then held."""
    middle = sum(figure["distance_m"]) / 2
    centre, view = figure["center_m"], figure["view_direction"]
    off = tilted(view, figure["up"], 15)
    keys = [(0.0, off), (0.3, off), (1.3, view), (9.0, view)]
    frames = []
    for i in range(int(seconds * 60)):
        t = i / 60
        for (t0, d0), (t1, d1) in zip(keys, keys[1:]):
            if t <= t1:
                a = (t - t0) / (t1 - t0)
                d = ic.add(ic.mul(d0, 1 - a), ic.mul(d1, a))
                break
        eye = ic.add(centre, ic.mul(d, middle))  # the mock phone interpolates the eye linearly, too
        axes = ic.camera(eye, centre, figure["up"], rotation_deg=90)
        frames.append((eye, ic.project(markers, eye, axes, rng, noise_px=0.2)))
    return frames


window = ic.StereoWindow("madoverse-phone-game-")
harness = None
try:
    run = subprocess.run([str(ISLAND), "--screens", str(window.samples / "screens-stereo.json"), "--library", str(window.library)],
                         capture_output=True, text=True, env=window.env, timeout=300)
    check("island pack made (madoverse-make-island)", run.returncode == 0, run.stderr[-300:])
    figures = json.loads((window.library / "stereo_island" / "1" / "trick.json").read_text())["figures"]
    markers = ic.layout_markers(window.work / "markers-stereo.json")
    rng = random.Random(11)
    for f in figures:
        mean = ic.write_frames(window.work / f"frames-{f['id']}.json", path_frames(f, markers, rng))
        print(f"figure {f['id']}: {mean:.1f} markers a frame", flush=True)
    server = window.start("--scene", "stereo_island")
    ready = wait(lambda: (lambda e: e if e["phone"]["listening"] and e["game"] and e["game"].get("figures") else None)(window.status()["experience"]), 30)
    check("Window: stereo island with its game, listener on the loopback interface", ready and ready["game"]["state"] == "playing",
          ready and {"game": ready["game"]["state"], "total": ready["game"]["total"], "port": window.port})
    harness = ic.Harness(HARNESS, window.work / f"frames-{figures[0]['id']}.json")
    say = harness.say
    code, _, body = server.request("/api/v1/phone/pairing", "POST")
    say("pair " + json.loads(body)["qr_text"])
    r = say("wait connected 10")
    check("pairing: PhoneLink connected", r["ok"])
    figure, s = None, None
    tries = 0
    for f in figures:
        tries += 1
        frames_file = window.work / ("frames-" + f["id"] + ".json")
        say(f"frames {frames_file}")
        say("send 3.6")
        s = say("summary")
        if s["cleared"]:
            figure = f
            break
    check("a figure is cleared from its viewpoint (the app's markers)", figure is not None,
          f"tried {[f['id'] for f in figures][: figures.index(figure) + 1 if figure else len(figures)]}")
    s = say("summary")
    problems = [x for x in s["states"] if not x.startswith("connect")]
    check("the app decodes every game and cleared: no protocol error, no reconnection",
          not problems and s["connected"] == 1 and s["last_state"] == "connected", problems or s["last_state"])
    check("game messages reach the app (at most 10 Hz)", 5 < s["games"] <= 10 * 3.6 * tries + 10, f"{s['games']} game messages over {tries} figure(s)")
    check("the hint rises to 1 and the hold is reported for the figure",
          s["max_hint"] == 1 and s["max_hold"] > 0 and figure and figure["id"] in s["held_figures"], f"hint {s['max_hint']}, hold {s['max_hold']}, held {s['held_figures']}")
    label = figure and (figure.get("title") or figure["id"])
    c = s["cleared"][0] if s["cleared"] else {}
    check("one cleared with the figure's id, label and counts",
          len(s["cleared"]) == 1 and figure and (c["figure_id"], c["label"], c["figures_cleared"], c["figures_total"]) == (figure["id"], label, 1, len(figures)), s["cleared"])
    check("the last game counts the figure found", s["last_game"].get("figures_cleared") == 1, s["last_game"])
    game = wait(lambda: (lambda g: g if g["found"] == 1 else None)(window.status()["experience"]["game"]), 5)
    check("Window: the figure found (experience.game), nothing rejected from the phone",
          game is not None and not window.phone()["rejected"], window.phone()["rejected"])
    say("stop")
finally:
    if harness:
        harness.kill()
    window.stop()

results.finish()
