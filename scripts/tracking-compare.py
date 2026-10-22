#!/usr/bin/env python3
"""Compare eye settings on a recorded video, step by step (docs/madoverse/tracking-research.md).

The landmark logs come from build/madoverse-video-track (one per detection setting, named
LABEL=PATH); each is cut into the steps of the recording protocol (seconds from the first frame)
and replayed by build/madoverse-eye-tune with every variant of VARIANTS.json. Prints one table per
step: lag, jitter at rest, wobble around the true path while moving, judder (jerk), overshoot and
the depth error. Standard library only; opens no camera.
"""
import argparse
import json
import pathlib
import subprocess
import sys
import tempfile

ROOT = pathlib.Path(__file__).resolve().parents[1]
STEPS = {"all": (0, 1e9), "still": (0, 10), "slow_lr": (10, 25), "fast_lr": (25, 35), "fwd_back": (35, 50), "updown_peek": (50, 70)}


def cut(log, t0, start, end, out):
    rows = log.read_text().splitlines()
    kept = [r for r in rows[1:] if start <= (int(r.split(",")[4]) - t0) / 1e9 < end]
    out.write_text("\n".join([rows[0]] + kept) + "\n")
    return len(kept)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--video-dir", required=True, help="the recording (frames.csv gives the start time)")
    ap.add_argument("--landmarks", nargs="+", required=True, help="LABEL=landmark log from madoverse-video-track")
    ap.add_argument("--variants", required=True)
    ap.add_argument("--steps", default=",".join(STEPS), help="steps to report (default: all of them)")
    ap.add_argument("--step-times", help="other step times, NAME=START:END,... in seconds (a recording with a different protocol)")
    ap.add_argument("--calibration", default="local/mac-calibration/tracking-half.yml")
    ap.add_argument("--screens", default="config/sample/madoverse/screens-mbp14.json")
    ap.add_argument("--viewer", default="local/mac-calibration/viewer.json")
    ap.add_argument("--tracking-config", default="local/mac-calibration/tracking-runtime.json")
    ap.add_argument("--render-hz", default="120")
    ap.add_argument("--json", help="also write all results here")
    a = ap.parse_args()
    if a.step_times:
        for item in a.step_times.split(","):
            name, span = item.split("=", 1)
            STEPS[name] = tuple(float(x) for x in span.split(":"))
    t0 = int((pathlib.Path(a.video_dir) / "frames.csv").read_text().splitlines()[1].split(",")[1])
    results = {}
    with tempfile.TemporaryDirectory() as tmp:
        for item in a.landmarks:
            label, path = item.split("=", 1)
            for step in a.steps.split(","):
                start, end = STEPS[step]
                part = pathlib.Path(tmp) / f"{label}-{step}.csv"
                if cut(pathlib.Path(path), t0, start, end, part) < 30:
                    continue
                out = pathlib.Path(tmp) / f"{label}-{step}.json"
                run = subprocess.run([str(ROOT / "build/madoverse-eye-tune"), "--landmarks", str(part), "--calibration", a.calibration,
                                      "--screens", a.screens, "--viewer", a.viewer, "--tracking-config", a.tracking_config,
                                      "--variants", a.variants, "--render-hz", a.render_hz, "--output", str(out)],
                                     capture_output=True, text=True)
                if run.returncode != 0:
                    print(f"{label} {step}: eye-tune failed: {run.stderr.strip()[-300:]}", file=sys.stderr)
                    continue
                results.setdefault(step, {})[label] = json.loads(out.read_text())["variants"]
    num = lambda v, f="%.2f": "-" if v is None else f % v
    for step in a.steps.split(","):
        if step not in results:
            continue
        print(f"\n== {step}")
        print("%-8s %-24s %7s %8s %8s %8s %9s %9s %9s" % ("landmark", "variant", "lag_ms", "jitter", "wobble", "jerk", "overshoot", "depth_err",
                                                       "depth_lag"))
        for label, variants in results[step].items():
            for v in variants:
                print("%-8s %-24s %7s %8s %8s %8s %9s %9s %9s" % (label, v["name"], num(v["lag_ms"], "%.0f"), num(v["static_jitter_mm"]["lateral"]),
                                                            num(v["wobble_mm"]), num(v["jerk_mm"], "%.3f"), num(v["overshoot_mm"], "%.1f"),
                                                            num(v["depth_error_mm"], "%.1f"), num(v.get("depth_lag_ms"), "%.0f")))
    if a.json:
        pathlib.Path(a.json).write_text(json.dumps(results, indent=1))


if __name__ == "__main__":
    main()
