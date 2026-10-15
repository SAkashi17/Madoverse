#!/usr/bin/env python3
"""Short software-only 2/3/4-surface budget comparison; no hardware acceptance."""
import argparse
from datetime import datetime, timezone
import hashlib
import json
import math
import os
from pathlib import Path
import statistics
import subprocess
import time


ROOT = Path(__file__).resolve().parents[1]
LAYOUTS = {
    2: "l_two.json",
    3: "front_left_right.json",
    4: "front_left_right_floor.json",
}


def distribution(values):
    if not values:
        return None
    ordered = sorted(values)
    return {
        "count": len(values),
        "mean": statistics.fmean(values),
        "median": statistics.median(values),
        "p95_nearest_rank": ordered[math.ceil(len(values) * .95) - 1],
        "min": ordered[0],
        "max": ordered[-1],
    }


def run_case(count, policy, args, cases_root, budget):
    output = cases_root / f"{policy}-{count}"
    output.mkdir(parents=True, exist_ok=True)
    source = ROOT / "config/sample" / LAYOUTS[count]
    layout = json.loads(source.read_text())
    for surface in layout["surfaces"]:
        height = args.width * surface["output_height_px"] / surface["output_width_px"]
        surface["output_width_px"] = args.width
        # Preserve every sample surface's physical/output aspect, including the square floor.
        surface["output_height_px"] = max(8, math.floor(height + .5))
    layout["quality"]["policy"] = policy
    layout["quality"]["internal_scale"] = .5
    layout["quality"]["total_internal_pixel_budget"] = budget
    config = output / "layout.json"
    config.write_text(json.dumps(layout, indent=2) + "\n")
    command = [
        str(ROOT / "scripts/run.sh"), "--config", str(config),
        "--mode", "mouse", "--scene", "portal_showcase",
        "--render-mode", "pt_realtime", "--seed", str(args.seed),
        "--spp", str(args.spp), "--frames", str(args.frames),
        "--benchmark", "--output", str(output),
    ]
    environment = os.environ.copy()
    forced_environment = {"LIBGL_ALWAYS_SOFTWARE": "1", "MESA_SHADER_CACHE_DISABLE": "true"}
    environment.update(forced_environment)
    started = time.perf_counter()
    completed = subprocess.run(command, cwd=ROOT, env=environment, capture_output=True,
                               text=True, timeout=args.timeout)
    process_elapsed = time.perf_counter() - started
    (output / "stdout.log").write_text(completed.stdout)
    (output / "stderr.log").write_text(completed.stderr)
    if completed.returncode:
        raise RuntimeError(f"{policy}/{count} exited {completed.returncode}: {completed.stderr[-1200:]}")
    metrics = json.loads((output / "metrics.json").read_text())
    renderer = metrics["renderer"]
    if not renderer.get("software_renderer"):
        raise RuntimeError("Expected a reported software renderer; refusing a hardware benchmark claim")
    surfaces = renderer["surfaces"]
    if metrics["cycles"] != args.frames or len(surfaces) != count:
        raise RuntimeError("Incomplete render cycles or surface count")
    if any(s["frames"] != args.frames for s in surfaces):
        raise RuntimeError("A surface did not render every cycle")
    if renderer.get("invalid_surfaces") or renderer.get("nonfinite_diagnostic_values"):
        raise RuntimeError("Renderer reported invalid surfaces or values")
    actual_pixels = sum(s["internal_width"] * s["internal_height"] for s in surfaces)
    expected_per_surface_pixels = sum(
        math.floor(s["output_width_px"] * .5 + .5) * math.floor(s["output_height_px"] * .5 + .5)
        for s in layout["surfaces"] if s["enabled"]
    )
    if policy == "fixed_per_surface" and actual_pixels != expected_per_surface_pixels:
        raise RuntimeError("Fixed-per-surface policy changed the expected internal dimensions")
    if policy == "fixed_total_pixels" and actual_pixels > budget:
        raise RuntimeError("Fixed-total policy exceeded its internal pixel budget")
    cycle_starts = {}
    for line in (output / "cycles.jsonl").read_text().splitlines():
        cycle = json.loads(line)
        frame = int(cycle["frame_id"])
        timestamp = int(cycle["render_started_ns"])
        if frame in cycle_starts and cycle_starts[frame] != timestamp:
            raise RuntimeError("Surfaces within one cycle used different timestamps")
        cycle_starts[frame] = timestamp
    times = [stamp for frame, stamp in sorted(cycle_starts.items()) if frame >= args.warmup]
    intervals = [(b - a) / 1e6 for a, b in zip(times, times[1:])]
    if len(cycle_starts) != args.frames:
        raise RuntimeError("Cycle log was incomplete")
    return {
        "surface_count": count,
        "policy": policy,
        "source_layout": str(source.relative_to(ROOT)),
        "source_layout_sha256": hashlib.sha256(source.read_bytes()).hexdigest(),
        "config": str(config),
        "command": command,
        "forced_environment": forced_environment,
        "actual_total_internal_pixels": actual_pixels,
        "total_internal_pixel_budget": budget,
        "estimated_application_gpu_bytes": sum(s["gpu_bytes"] for s in surfaces),
        "process_wall_s_including_startup_and_exports": process_elapsed,
        "app_elapsed_s_including_final_exports": metrics["elapsed_s"],
        "cycle_start_interval_ms_after_warmup": distribution(intervals),
        "raw_metrics": metrics,
    }


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output", type=Path, default=ROOT / "artifacts/software-budget-benchmark.json")
    parser.add_argument("--frames", type=int, default=24)
    parser.add_argument("--warmup", type=int, default=4)
    parser.add_argument("--width", type=int, default=96)
    parser.add_argument("--spp", type=int, default=1)
    parser.add_argument("--seed", type=int, default=7)
    parser.add_argument("--timeout", type=float, default=120)
    args = parser.parse_args()
    if not 48 <= args.width <= 960 or args.frames < 3 or not 0 <= args.warmup < args.frames - 1:
        parser.error("width must be 48..960, frames >=3, and warmup must leave >=2 frames")
    if not 1 <= args.spp <= 64 or not 0 <= args.seed <= 4294967295 or not math.isfinite(args.timeout) or args.timeout <= 0:
        parser.error("spp must be 1..64, seed must be uint32, and timeout must be finite and positive")
    if not (ROOT / "build/portal").is_file():
        parser.error("Build the application with make before running this comparison")
    args.output = args.output.resolve()
    cases_root = args.output.parent / (args.output.stem + "-cases")
    # Keep the two-surface, scale=0.5 total as the same budget for all face counts.
    baseline = json.loads((ROOT / "config/sample/l_two.json").read_text())
    budget = 0
    for surface in baseline["surfaces"]:
        height = max(8, math.floor(args.width * surface["output_height_px"] / surface["output_width_px"] + .5))
        budget += math.floor(args.width * .5 + .5) * math.floor(height * .5 + .5)
    report = {
        "schema_version": 1,
        "scope": "cloud_software_budget_comparison_only",
        "hardware_acceptance": "not_measured",
        "created_at_utc": datetime.now(timezone.utc).isoformat(),
        "executable_sha256": hashlib.sha256((ROOT / "build/portal").read_bytes()).hexdigest(),
        "shader_sources_sha256": {
            str(path.relative_to(ROOT)): hashlib.sha256(path.read_bytes()).hexdigest()
            for path in sorted((ROOT / "shaders").glob("*")) if path.is_file()
        },
        "settings": {"output_width": args.width, "output_height_policy": "preserve_each_source_aspect",
                     "internal_scale_per_surface": .5,
                     "fixed_total_internal_pixel_budget": budget, "spp": args.spp,
                     "seed": args.seed, "frames": args.frames, "warmup_frames": args.warmup},
        "limitations": [
            "Forced software EGL; values do not establish Intel GPU or Ubuntu hardware performance.",
            "Short fixed-eye runs; no camera, physical display, browser, network skew or motion-to-photon measurement.",
            "Outputs preserve source aspect at the same width; the square floor has more pixels than a vertical surface. Sample layouts are not physical calibration.",
            "Cycle-start intervals include backpressure and host scheduling; they are not GPU timer measurements.",
            "Process time includes startup and final diagnostic exports; app elapsed also includes final exports.",
            "GPU byte values are application allocation estimates and exclude driver overhead.",
            "Fixed-total integer dimensions may use slightly fewer pixels than the budget.",
        ],
        "cases": [],
    }
    args.output.parent.mkdir(parents=True, exist_ok=True)
    try:
        for policy in ("fixed_per_surface", "fixed_total_pixels"):
            for count in (2, 3, 4):
                result = run_case(count, policy, args, cases_root, budget)
                report["cases"].append(result)
                args.output.write_text(json.dumps(report, indent=2) + "\n")
                timing = result["cycle_start_interval_ms_after_warmup"]
                print(f'{policy} surfaces={count} pixels={result["actual_total_internal_pixels"]} '
                      f'cycle-start mean={timing["mean"]:.3f}ms p95={timing["p95_nearest_rank"]:.3f}ms', flush=True)
    except (OSError, ValueError, KeyError, RuntimeError, subprocess.TimeoutExpired) as error:
        report["ok"] = False
        report["error"] = str(error)
        args.output.write_text(json.dumps(report, indent=2) + "\n")
        raise SystemExit(str(error)) from error
    report["ok"] = True
    args.output.write_text(json.dumps(report, indent=2) + "\n")
    print(f"Software comparison saved to {args.output}")


if __name__ == "__main__":
    main()
