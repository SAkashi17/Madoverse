#!/usr/bin/env python3
"""Pictures of the stereo-mode island as the phone's camera would see them (M15, a development aid).

Builds the island (madoverse-make-island: the manifest v4 stereo pack), renders the three screens with
the Window's renderer from chosen eyes (madoverse-window --render-preview on that pack) and puts them
onto a pinhole camera at that eye (madoverse-phone-view). For every figure: its viewpoint (the figure
forms), two eyes 15 degrees off around the figure (the rocks fall apart); and the whole island before any
figure is found and once every one is (the island changes, 2026-10-26). A hidden figure is drawn with the
figures it waits for found (its rocks come out only then).
Everything goes to build/stereo-island/ (or --out): synthetic pictures to look at, not a hardware or a
real-phone result (SPEC 0.5). No window, camera or browser opens; nothing is downloaded.

    python3 scripts/stereo-island-preview.py [--screens config/sample/madoverse/screens-stereo.json]
        [--out build/stereo-island] [--seed N] [--stage sky|sunset|snow|desert|night] [--figures drop,star,key]
"""
import argparse
import json
import math
import os
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
BUILD = ROOT / "build"


def unit(v):
    n = math.sqrt(sum(x * x for x in v))
    return [x / n for x in v]


def cross(a, b):
    return [a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]]


def tilted(v, up, angle_deg, azimuth_deg):
    """v turned by angle_deg towards the direction at azimuth_deg around it (0: towards up), as trick.cpp."""
    d = sum(a * b for a, b in zip(up, v))
    u = unit([a - d * b for a, b in zip(up, v)])
    r = cross(v, u)
    az, an = math.radians(azimuth_deg), math.radians(angle_deg)
    side = [u[k] * math.cos(az) + r[k] * math.sin(az) for k in range(3)]
    return unit([v[k] * math.cos(an) + side[k] * math.sin(an) for k in range(3)])


def inside(volume, p, margin=0.0):
    return all(volume["min_m"][k] + margin <= p[k] <= volume["max_m"][k] - margin for k in range(3))


def run(command, env):
    done = subprocess.run([str(c) for c in command], capture_output=True, text=True, env=env, timeout=600)
    if done.returncode != 0:
        sys.exit(f"failed ({done.returncode}): {' '.join(map(str, command))}\n{done.stdout}\n{done.stderr}")
    return done.stdout


def main():
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--screens", default=str(ROOT / "config" / "sample" / "madoverse" / "screens-stereo.json"))
    parser.add_argument("--out", default=str(BUILD / "stereo-island"))
    parser.add_argument("--seed", default="1")
    parser.add_argument("--stage", default="sky", help="sky, sunset, snow, desert or night (madoverse-make-island --stage)")
    parser.add_argument("--figures", default="", help="the stage's figures when empty")
    args = parser.parse_args()
    out = Path(args.out).resolve()
    out.mkdir(parents=True, exist_ok=True)
    state = Path(tempfile.mkdtemp(prefix="madoverse-island-state-"))
    env = dict(os.environ, XDG_STATE_HOME=str(state))

    report_path = out / "report.json"
    run([BUILD / "madoverse-make-island", "--screens", args.screens, "--output", out / "pack",
         "--report", report_path, "--seed", args.seed, "--stage", args.stage, *(["--figures", args.figures] if args.figures else [])], env)
    report = json.loads(report_path.read_text())
    screens = json.loads(Path(args.screens).read_text())
    volume = screens["observation_volume_m"]

    trick = json.loads((out / "pack" / "trick.json").read_text())
    waits = {f["id"]: f.get("after", []) for f in trick["figures"]}
    views = []
    for f in report["figures"]:
        centre, direction, up = f["centre"], f["view_direction"], f["up"]
        middle = sum(f["distance_m"]) / 2
        found = waits.get(f["id"], [])
        views.append((f["id"], f["eye"], centre, up, f"{f['id']}: the viewpoint ({f['surface']})", found))
        # 15 degrees off: the two azimuths whose eyes stay furthest inside the observation range.
        candidates = []
        for azimuth in range(0, 360, 45):
            d = tilted(direction, up, 15, azimuth)
            eye = [centre[k] + d[k] * middle for k in range(3)]
            slack = min(min(eye[k] - volume["min_m"][k], volume["max_m"][k] - eye[k]) for k in range(3))
            candidates.append((slack, azimuth, eye))
        candidates.sort(key=lambda c: -c[0])
        for slack, azimuth, eye in candidates[:2]:
            views.append((f"{f['id']}_off15_{azimuth}", eye, centre, up, f"{f['id']}: 15 deg off (azimuth {azimuth})", found))
    views.append(("overview", report["overview_eye"], report["island_centre"], [0, 1, 0], "the whole island", []))
    views.append(("overview_found", report["overview_eye"], report["island_centre"], [0, 1, 0], "every figure found", list(waits)))

    pictures = []
    for name, eye, look, up, label, found in views:
        render = out / "render" / name
        run([BUILD / "madoverse-window", "--render-preview", "--screens", args.screens, "--pack", out / "pack", "--eye", ",".join(f"{x:.6f}" for x in eye),
             "--output", render, *[a for f in found for a in ("--cleared", f)]], env)
        picture = out / "phone" / f"{name}.png"
        run([BUILD / "madoverse-phone-view", "--screens", args.screens, "--preview", render, "--eye", ",".join(f"{x:.6f}" for x in eye),
             "--look", ",".join(f"{x:.6f}" for x in look), "--up", ",".join(f"{x:.6f}" for x in up), "--reticle", "--label", label, "--output", picture], env)
        pictures.append(picture)
        print(f"{name}: eye {[round(x, 3) for x in eye]} inside the observation range: {inside(volume, eye)} -> {picture}")
    run([BUILD / "madoverse-phone-view", "--montage", out / "contact-sheet.png", "--columns", "3", *pictures], env)
    print(f"contact sheet: {out / 'contact-sheet.png'}")
    print(json.dumps({f["id"]: {"pass": all(f["checks"].values()), "off_overlaps_max": max(f["off_overlaps"]), "inside_overlap": f["inside_overlap"]} for f in report["figures"]}))


if __name__ == "__main__":
    main()
