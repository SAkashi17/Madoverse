#!/usr/bin/env python3
"""Compare offscreen surface budgets on software EGL or a verified hardware renderer.

No camera, HTTP socket, browser or SSH connection is opened. Physical display
acceptance is separate from these render/readback/JPEG measurements.
"""
import argparse
from datetime import datetime, timezone
import hashlib
import json
import math
import os
from pathlib import Path
import platform
import statistics
import subprocess
import tempfile
import time


ROOT = Path(__file__).resolve().parents[1]
LAYOUTS = {
    1: "one_screen.json",
    2: "l_two.json",
    3: "front_left_right.json",
    4: "front_left_right_floor.json",
}
POLICIES = ("fixed_per_surface", "fixed_total_pixels")


def execution_environment(selection):
    forced = {"MESA_SHADER_CACHE_DISABLE": "true"}
    if selection == "software":
        forced["LIBGL_ALWAYS_SOFTWARE"] = "1"
    environment = os.environ.copy()
    environment.update(forced)
    return environment, forced


def check_renderer(renderer, selection):
    software = renderer.get("software_renderer")
    name = renderer.get("renderer", "").lower()
    known_software = any(word in name for word in
                         ("llvmpipe", "softpipe", "swrast", "swiftshader", "software rasterizer"))
    if not isinstance(software, bool) or not name:
        raise RuntimeError("Renderer did not report a device name and software classification")
    if selection == "hardware" and (software or known_software):
        raise RuntimeError(f'Hardware renderer required, but got {renderer["renderer"]}; '
                           "GPU performance was not measured")
    if selection == "software" and not software:
        raise RuntimeError("Expected a reported software renderer")


def run_process(command, output, selection, timeout):
    environment, forced = execution_environment(selection)
    started = time.perf_counter()
    # Direct files retain partial diagnostics if subprocess.run kills a timeout.
    with (output / "stdout.log").open("w") as stdout, (output / "stderr.log").open("w") as stderr:
        completed = subprocess.run(command, cwd=ROOT, env=environment, stdout=stdout,
                                   stderr=stderr, timeout=timeout)
    if completed.returncode:
        detail = (output / "stderr.log").read_text()[-1200:]
        raise RuntimeError(f"Process exited {completed.returncode}: {detail}")
    return time.perf_counter() - started, forced


def cycle_intervals(rows, expected_ids, frames, warmup):
    """Require one complete immutable snapshot per frame before deriving a rate."""
    grouped = {}
    for row in rows:
        frame = int(row["frame_id"])
        surface = row["surface_id"]
        if not 0 <= frame < frames or surface not in expected_ids or row["renderable"] is not True:
            raise RuntimeError("Unexpected frame, surface, or non-renderable cycle")
        snapshot = (int(row["eye_sequence"]), tuple(row["eye_world_m"]), row["scene_time_s"],
                    int(row["render_started_ns"]), row["layout_revision"])
        if (len(snapshot[1]) != 3 or
                not all(math.isfinite(value) for value in (*snapshot[1], snapshot[2]))):
            raise RuntimeError("Nonfinite or invalid eye/scene snapshot")
        surfaces, previous = grouped.setdefault(frame, (set(), snapshot))
        if surface in surfaces or previous != snapshot:
            raise RuntimeError("Duplicate surface or inconsistent immutable cycle snapshot")
        surfaces.add(surface)
    if set(grouped) != set(range(frames)) or any(ids != expected_ids for ids, _ in grouped.values()):
        raise RuntimeError("Cycle log was incomplete")
    all_times = [grouped[frame][1][3] for frame in range(frames)]
    if any(b <= a for a, b in zip(all_times, all_times[1:])):
        raise RuntimeError("Cycle timestamps did not increase strictly")
    times = all_times[warmup:]
    return [(b - a) / 1e6 for a, b in zip(times, times[1:])]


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
    process_elapsed, forced_environment = run_process(command, output, args.renderer, args.timeout)
    metrics = json.loads((output / "metrics.json").read_text())
    renderer = metrics["renderer"]
    check_renderer(renderer, args.renderer)
    surfaces = renderer["surfaces"]
    if metrics["cycles"] != args.frames or len(surfaces) != count:
        raise RuntimeError("Incomplete render cycles or surface count")
    if any(s["frames"] != args.frames for s in surfaces):
        raise RuntimeError("A surface did not render every cycle")
    expected_ids = {s["id"] for s in layout["surfaces"] if s["enabled"]}
    if {s["id"] for s in surfaces} != expected_ids:
        raise RuntimeError("Renderer surface IDs did not match the configuration")
    if any(not (output / (id_ + suffix)).is_file()
           for id_ in expected_ids for suffix in (".png", ".pfm")):
        raise RuntimeError("A surface image export was missing")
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
    rows = [json.loads(line) for line in (output / "cycles.jsonl").read_text().splitlines()]
    intervals = cycle_intervals(rows, expected_ids, args.frames, args.warmup)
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
        "generation_hz_after_warmup": 1000 / statistics.fmean(intervals),
        "snapshot_validation": "pass_all_frames_all_surfaces",
        "raw_metrics": metrics,
    }


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output", type=Path,
                        help="new JSON path; existing report/case directories are refused")
    parser.add_argument("--renderer", choices=("software", "hardware"), default="software",
                        help="hardware mode refuses CPU renderers; default: software")
    parser.add_argument("--surfaces", type=int, nargs="+", choices=tuple(LAYOUTS), default=[2, 3, 4])
    parser.add_argument("--policies", nargs="+", choices=POLICIES, default=list(POLICIES))
    parser.add_argument("--frames", type=int, default=24)
    parser.add_argument("--warmup", type=int, default=4)
    parser.add_argument("--width", type=int, default=96)
    parser.add_argument("--spp", type=int, default=1)
    parser.add_argument("--seed", type=int, default=7)
    parser.add_argument("--timeout", type=float, default=120)
    args = parser.parse_args()
    if len(set(args.surfaces)) != len(args.surfaces) or len(set(args.policies)) != len(args.policies):
        parser.error("surface counts and policies must not contain duplicates")
    if not 48 <= args.width <= 960 or args.frames < 3 or not 0 <= args.warmup < args.frames - 1:
        parser.error("width must be 48..960, frames >=3, and warmup must leave >=2 frames")
    if not 1 <= args.spp <= 64 or not 0 <= args.seed <= 4294967295 or not math.isfinite(args.timeout) or args.timeout <= 0:
        parser.error("spp must be 1..64, seed must be uint32, and timeout must be finite and positive")
    if not (ROOT / "build/portal").is_file():
        parser.error("Build the application with make before running this comparison")
    if args.output is None:
        (ROOT / "local").mkdir(exist_ok=True)
        directory = Path(tempfile.mkdtemp(prefix="surface-benchmark-", dir=ROOT / "local"))
        args.output = directory / "report.json"
    args.output = args.output.resolve()
    cases_root = args.output.parent / (args.output.stem + "-cases")
    if args.output.exists() or cases_root.exists():
        parser.error("report or case directory already exists; use a new --output path")
    # Keep the two-surface, scale=0.5 total as the same budget for all face counts.
    baseline = json.loads((ROOT / "config/sample/l_two.json").read_text())
    budget = 0
    for surface in baseline["surfaces"]:
        height = max(8, math.floor(args.width * surface["output_height_px"] / surface["output_width_px"] + .5))
        budget += math.floor(args.width * .5 + .5) * math.floor(height * .5 + .5)
    report = {
        "schema_version": 2,
        "scope": f"{args.renderer}_offscreen_budget_comparison_only",
        "renderer_selection": args.renderer,
        "hardware_acceptance": "not_measured",
        "host": {"system": platform.system(), "kernel": platform.release(),
                 "os_release": platform.freedesktop_os_release()},
        "renderer_environment": {key: os.environ[key] for key in
                                 ("LIBGL_ALWAYS_SOFTWARE", "MESA_LOADER_DRIVER_OVERRIDE",
                                  "GALLIUM_DRIVER", "DRI_PRIME", "EGL_PLATFORM") if key in os.environ},
        "created_at_utc": datetime.now(timezone.utc).isoformat(),
        "benchmark_script_sha256": hashlib.sha256(Path(__file__).read_bytes()).hexdigest(),
        "executable_sha256": hashlib.sha256((ROOT / "build/portal").read_bytes()).hexdigest(),
        "shader_sources_sha256": {
            str(path.relative_to(ROOT)): hashlib.sha256(path.read_bytes()).hexdigest()
            for path in sorted((ROOT / "shaders").glob("*")) if path.is_file()
        },
        "settings": {"output_width": args.width, "output_height_policy": "preserve_each_source_aspect",
                     "internal_scale_per_surface": .5,
                     "fixed_total_internal_pixel_budget": budget, "spp": args.spp,
                     "seed": args.seed, "frames": args.frames, "warmup_frames": args.warmup,
                     "surface_counts": args.surfaces, "policies": args.policies},
        "limitations": [
            ("Forced software EGL; values do not establish Intel GPU or Ubuntu hardware performance."
             if args.renderer == "software" else
             "Hardware device is verified from runtime metrics; this is offscreen generation, not physical display acceptance."),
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
    cases_root.mkdir(parents=True)
    # Reserve the new report before starting; do not truncate previous evidence.
    with args.output.open("x") as destination:
        destination.write(json.dumps(report, indent=2) + "\n")
    print(f"Starting {args.renderer} offscreen comparison; report: {args.output}", flush=True)
    try:
        probe = cases_root / "renderer-probe"
        probe.mkdir()
        probe_command = [str(ROOT / "scripts/run.sh"), "--config", "config/sample/one_screen.json",
                         "--mode", "mouse", "--render-mode", "preview", "--frames", "1",
                         "--output-width", "48", "--internal-scale", ".5", "--output", str(probe)]
        run_process(probe_command, probe, args.renderer, args.timeout)
        report["renderer_probe"] = json.loads((probe / "environment.json").read_text())
        report["renderer_probe_command"] = probe_command
        check_renderer(report["renderer_probe"]["renderer"], args.renderer)
        for policy in args.policies:
            for count in args.surfaces:
                result = run_case(count, policy, args, cases_root, budget)
                report["cases"].append(result)
                args.output.write_text(json.dumps(report, indent=2) + "\n")
                timing = result["cycle_start_interval_ms_after_warmup"]
                print(f'{policy} surfaces={count} pixels={result["actual_total_internal_pixels"]} '
                      f'cycle-start mean={timing["mean"]:.3f}ms p95={timing["p95_nearest_rank"]:.3f}ms '
                      f'generation={result["generation_hz_after_warmup"]:.2f}Hz', flush=True)
    except (OSError, ValueError, KeyError, RuntimeError, subprocess.TimeoutExpired) as error:
        report["ok"] = False
        report["error"] = str(error)
        args.output.write_text(json.dumps(report, indent=2) + "\n")
        raise SystemExit(str(error)) from error
    report["ok"] = True
    args.output.write_text(json.dumps(report, indent=2) + "\n")
    print(f"{args.renderer.capitalize()} offscreen comparison saved to {args.output}")


if __name__ == "__main__":
    main()
