#!/usr/bin/env python3
"""End-to-end software EGL/HTTP checks. Does not open a browser or camera."""
import concurrent.futures
import csv
import hashlib
import http.client
import json
import os
from pathlib import Path
import signal
import socket
import subprocess
import time

ROOT = Path(__file__).resolve().parents[1]
OUT = ROOT / "artifacts" / "integration"
LAYOUTS = ["one_screen", "l_two", "front_left_right", "front_left_right_floor"]


def request(port, path, method="GET"):
    connection = http.client.HTTPConnection("127.0.0.1", port, timeout=4)
    try:
        connection.request(method, path)
        result = connection.getresponse()
        return result.status, dict((k.lower(), v) for k, v in result.getheaders()), result.read()
    finally:
        connection.close()


def port_number():
    with socket.socket() as sock:
        sock.bind(("127.0.0.1", 0))
        return sock.getsockname()[1]


def wait_for(fn, timeout=15):
    deadline = time.monotonic() + timeout
    last = None
    while time.monotonic() < deadline:
        try:
            value = fn()
            if value:
                return value
        except (OSError, http.client.HTTPException) as exc:
            last = exc
        time.sleep(.025)
    raise AssertionError(f"condition timeout: {last}")


def frame(port, surface, after=0, epoch=""):
    status, headers, data = request(port, f"/api/v1/frame/{surface}?after={after}&epoch={epoch}&wait_ms=100")
    if status == 204:
        return None
    assert status == 200, (surface, status, data)
    assert headers["x-surface-id"] == surface
    assert data[:2] == b"\xff\xd8" and data[-2:] == b"\xff\xd9"
    assert "no-store" in headers["cache-control"]
    return headers, data


def write_config(path, name, reorder=False):
    layout = json.loads((ROOT / "config/sample" / (name + ".json")).read_text())
    # Keep dimensions constant while changing count, so T17 can test preservation.
    layout["quality"] = {"policy": "fixed_per_surface", "internal_scale": .5,
                         "total_internal_pixel_budget": 307200}
    for surface in layout["surfaces"]:
        ratio = surface["output_height_px"] / surface["output_width_px"]
        surface["output_width_px"] = 96
        surface["output_height_px"] = round(96 * ratio)
    if reorder:
        layout["surfaces"].reverse()
    temp = path.with_suffix(".new")
    temp.write_text(json.dumps(layout))
    temp.replace(path)


def run_layout(name):
    directory = OUT / name
    directory.mkdir(parents=True, exist_ok=True)
    config = directory / "layout.json"
    write_config(config, name)
    port = port_number()
    command = [str(ROOT / "build/portal"), "--config", str(config), "--mode", "demo",
               "--frames", "0", "--serve", "--port", str(port), "--scene-depth-offset-m", ".5", "--output", str(directory)]
    log = (directory / "process.log").open("w")
    process = subprocess.Popen(command, cwd="/tmp", stdout=log, stderr=subprocess.STDOUT)
    slow = None
    try:
        wait_for(lambda: request(port, "/api/v1/status")[0] == 200)
        ids = [s["id"] for s in json.loads(config.read_text())["surfaces"]]
        with concurrent.futures.ThreadPoolExecutor(max_workers=4) as pool:
            results = list(pool.map(lambda id_: wait_for(lambda: frame(port, id_)), ids))
        fingerprints = [hashlib.sha256(data).hexdigest() for _, data in results]
        assert len(set(fingerprints)) == len(ids), "surface projections must differ"
        for id_ in ids:
            assert request(port, "/view/" + id_)[0] == 200
        assert request(port, "/view/not-registered")[0] == 404
        assert request(port, "/api/v1/frame/not-registered")[0] == 404
        assert request(port, "/api/v1/tracking/reset", "POST")[0] == 400, "demo must not offer camera reset"
        live = json.loads(request(port, "/api/v1/status")[2])
        assert live["tracking"]["accepted"] and live["tracking"]["rejection_reason"] == ""
        assert isinstance(live["tracking"]["sequence"], str) and live["tracking"]["sequence"].isdigit()
        assert isinstance(live["status_updated_ns"], str) and live["status_updated_ns"].isdigit()
        assert live["renderer"]["scene_depth_offset_m"] == .5
        # One intentionally stalled request for D while A continues publishing.
        if len(ids) == 4:
            slow = socket.socket()
            slow.connect(("127.0.0.1", port))
            slow.sendall(b"GET /stream/D.mjpeg HTTP/1.1\r\nHost: localhost\r\n\r\n")
            first_a = results[0][0]
            newer = wait_for(lambda: frame(port, "A", int(first_a["x-frame-id"]), first_a["x-frame-epoch"]))
            assert int(newer[0]["x-frame-id"]) > int(first_a["x-frame-id"])
        reload_results = []
        if name == "l_two":
            a_epoch = results[0][0]["x-frame-epoch"]
            for layout_name in ["front_left_right", "front_left_right_floor", "l_two"]:
                write_config(config, layout_name, reorder=True)
                process.send_signal(signal.SIGHUP)
                expected = {s["id"] for s in json.loads(config.read_text())["surfaces"]}
                def changed():
                    surfaces = json.loads(request(port, "/api/v1/surfaces")[2])
                    actual = {s["id"] for s in (surfaces.get("surfaces", []) if isinstance(surfaces, dict) else surfaces)}
                    return actual == expected
                wait_for(changed)
                for id_ in expected:
                    got = wait_for(lambda: frame(port, id_))
                    if id_ == "A":
                        assert got[0]["x-frame-epoch"] == a_epoch, "unchanged A epoch lost"
                reload_results.append(sorted(expected))
            # Failed reload must preserve the previous configuration and service.
            config.write_text('{"schema_version":999}')
            process.send_signal(signal.SIGHUP)
            wait_for(lambda: frame(port, "A"))
            # Viewport invalidation must rotate the surface epoch and keep other faces.
            old = wait_for(lambda: frame(port, "A"))[0]
            assert request(port, "/api/v1/viewport/A?width=900&height=600&dpr=2", "POST")[0] == 200
            wait_for(lambda: (value := frame(port, "A")) and value[0]["x-frame-epoch"] != old["x-frame-epoch"])
        status, _, metrics = request(port, "/api/v1/metrics")
        assert status == 200
        return {"layout": name, "surface_ids": ids, "jpeg_sha256": fingerprints,
                "reload_surface_sets": reload_results, "http_metrics": json.loads(metrics)}
    finally:
        if slow:
            slow.close()
        process.send_signal(signal.SIGTERM)
        try:
            code = process.wait(timeout=15)
        except subprocess.TimeoutExpired:
            process.kill()
            process.wait()
            raise AssertionError("application shutdown timeout")
        log.close()
        assert code == 0, (name, code, (directory / "process.log").read_text())
        final_metrics = json.loads((directory / "metrics.json").read_text())
        if name == "l_two":
            assert final_metrics["reloads"] == 3 and final_metrics["reload_failures"] == 1
            assert {s["id"] for s in final_metrics["renderer"]["surfaces"]} == {"A", "B"}
        grouped = {}
        for line in (directory / "cycles.jsonl").read_text().splitlines():
            cycle = json.loads(line)
            assert cycle["scene_depth_offset_m"] == .5
            key = cycle["frame_id"]
            frozen = (cycle["eye_sequence"], tuple(cycle["eye_world_m"]),
                      cycle["scene_time_s"], cycle["render_started_ns"], cycle["layout_revision"])
            assert grouped.setdefault(key, frozen) == frozen, "surfaces used different snapshots"
        assert grouped, "missing snapshot log"


def run_tracking_diagnostics():
    """A rejected synthetic observation must be visible while frames keep arriving."""
    directory = OUT / "tracking-diagnostics"
    directory.mkdir(parents=True, exist_ok=True)
    with (ROOT / "config/sample/eye-trajectory.csv").open() as source:
        reader = csv.DictReader(source)
        fields, row = reader.fieldnames, next(reader)
    row.update(sequence="9007199254740995", capture_received_ns="10000000000000001",
               estimate_completed_ns="10000000007000001", state="waiting", accepted="0",
               rejection_reason='synthetic, quoted "rejection"')
    replay = directory / "rejected.csv"
    with replay.open("w", newline="") as target:
        writer = csv.DictWriter(target, fields)
        writer.writeheader()
        writer.writerow(row)
    port = port_number()
    with (directory / "process.log").open("w") as log:
        process = subprocess.Popen([str(ROOT / "build/portal"), "--config", "config/sample/one_screen.json",
                                    "--mode", "replay", "--replay", str(replay), "--frames", "0", "--serve",
                                    "--port", str(port), "--output-width", "96", "--output", str(directory)],
                                   stdout=log, stderr=subprocess.STDOUT)
        try:
            def sample():
                data = json.loads(request(port, "/api/v1/status")[2])
                return data if "tracking" in data else None
            first = wait_for(sample)
            tracking = first["tracking"]
            assert tracking["sequence"] == row["sequence"] and tracking["accepted"] is False
            assert tracking["state"] == "waiting" and tracking["rejection_reason"] == row["rejection_reason"]
            assert tracking["capture_received_ns"] == row["capture_received_ns"]
            assert tracking["estimate_completed_ns"] == row["estimate_completed_ns"]
            newer = wait_for(lambda: (s := sample()) and int(s["frame_id"]) > int(first["frame_id"]) and s)
            assert int(newer["status_updated_ns"]) > int(first["status_updated_ns"])
            wait_for(lambda: frame(port, "A"))
        finally:
            process.send_signal(signal.SIGTERM)
            try:
                code = process.wait(timeout=15)
            except subprocess.TimeoutExpired:
                process.kill();process.wait()
                raise AssertionError("tracking diagnostics shutdown timeout")
            assert code == 0, (code, (directory / "process.log").read_text())
    return {"rejected_observation_with_continuing_frames": "pass", "exact_64bit_strings_and_reason": "pass",
            "scope": "synthetic replay; no camera, YuNet, native browser, or physical tracking recovery"}


def run_cli_checks():
    def run(*args, okay=True):
        result = subprocess.run([str(ROOT / "build/portal"), *args], cwd="/tmp",
                                capture_output=True, text=True, timeout=30)
        assert (result.returncode == 0) == okay, (args, result.stdout, result.stderr)
        return result
    run("--config", "config/sample/l_two.json", "--check-config")
    run("--check-config", "--detector-width", "0", "--eye-transition-ms", "0")
    run("--check-config", "--scene-depth-offset-m", "10")
    for option,value in (("--detector-width","32"),("--detector-width","-1"),("--eye-transition-ms","101"),("--eye-transition-ms","nan")):
        run("--check-config",option,value,okay=False)
    for bad in ("-.1","10.1","nan","inf"):
        run("--check-config","--scene-depth-offset-m",bad,okay=False)
    missing_model = run("--mode", "camera", "--frames", "1", "--output", str(OUT / "no-model"), okay=False)
    assert "local YuNet model" in missing_model.stderr
    unavailable = run("--scene", "aquarium_preview", "--frames", "1", "--output", str(OUT / "missing-aquarium"), okay=False)
    assert "not supplied" in unavailable.stderr
    run("--mode", "replay", "--replay", "config/sample/eye-trajectory.csv", "--frames", "12",
        "--output-width", "96", "--internal-scale", ".5", "--output", str(OUT / "replay"))
    run("--mode", "demo", "--frames", "8", "--output-width", "96", "--internal-scale", ".5",
        "--record", str(OUT / "recorded.csv"), "--output", str(OUT / "record"))
    run("--mode", "replay", "--replay", str(OUT / "recorded.csv"), "--frames", "8",
        "--output-width", "96", "--internal-scale", ".5", "--output", str(OUT / "replayed"))
    behind = json.loads((ROOT / "config/sample/l_two.json").read_text())
    behind["reference_eye_world_m"] = [0, 0, -.8]
    behind_path = OUT / "behind.json"
    behind_path.write_text(json.dumps(behind))
    run("--config", str(behind_path), "--frames", "3", "--output-width", "96",
        "--internal-scale", ".5", "--output", str(OUT / "behind"))
    behind_metrics = json.loads((OUT / "behind/metrics.json").read_text())
    assert behind_metrics["renderer"]["invalid_surfaces"] > 0
    assert not (OUT / "behind/A.png").exists(), "backface rendered"
    # A and B are both behind at x>.16,z<0. No valid display may still shut down cleanly.
    behind["reference_eye_world_m"] = [.4, 0, -.8]
    behind_path.write_text(json.dumps(behind))
    run("--config", str(behind_path), "--frames", "3", "--output-width", "96",
        "--internal-scale", ".5", "--output", str(OUT / "all-behind"))
    with (ROOT / "config/sample/eye-trajectory.csv").open() as source:
        reader = csv.DictReader(source)
        fields = reader.fieldnames
        original = next(reader)
    discontinuity = OUT / "valid-then-behind.csv"
    with discontinuity.open("w", newline="") as target:
        writer = csv.DictWriter(target, fields)
        writer.writeheader()
        for i, position in enumerate([(0, 0, .8), (.4, 0, -.8)]):
            row = original.copy()
            row.update(sequence=str(i+1), capture_received_ns=str(i*33333333),
                       estimate_completed_ns=str(i*33333333), reset_generation=str(i+1))
            for prefix in ["raw", "filtered"]:
                for axis, value in zip("xyz", position):
                    row[f"{prefix}_{axis}_m"] = str(value)
            writer.writerow(row)
    run("--mode", "replay", "--replay", str(discontinuity), "--frames", "4", "--output-width", "96",
        "--internal-scale", ".5", "--output", str(OUT / "valid-then-behind"))
    assert (OUT / "valid-then-behind/A.pfm").exists(), "last valid HDR was lost on transition to all-invalid"
    dotted = json.loads((ROOT / "config/sample/one_screen.json").read_text())
    dotted["surfaces"][0]["id"] = "front.main"
    dotted_path = OUT / "dotted-id.json"
    dotted_path.write_text(json.dumps(dotted))
    run("--config", str(dotted_path), "--frames", "2", "--output-width", "96",
        "--internal-scale", ".5", "--output", str(OUT / "dotted-id"))
    assert (OUT / "dotted-id/front.main.png").exists()
    # Test the actual wrapper used by existing private launch scripts, keeping
    # scene depth independent of their calibration and eye input arguments.
    wrapper_env = dict(os.environ, PORTAL_SCENE_DEPTH_OFFSET_M=".5")
    depth_images = []
    for name, extra, expected in (("env-depth", [], .5), ("cli-depth-wins", ["--scene-depth-offset-m", "0"], 0)):
        directory = OUT / name
        command = ["bash", str(ROOT / "scripts/run.sh"), "--config", "config/sample/one_screen.json",
                   "--mode", "mouse", "--scene", "calibration_grid", "--render-mode", "preview",
                   "--frames", "2", "--output-width", "320", "--internal-scale", "1", "--output", str(directory), *extra]
        result = subprocess.run(command, env=wrapper_env, cwd="/tmp", capture_output=True, text=True, timeout=30)
        assert result.returncode == 0, (result.stdout, result.stderr)
        metrics = json.loads((directory / "metrics.json").read_text())
        assert metrics["renderer"]["scene_depth_offset_m"] == expected
        depth_images.append(hashlib.sha256((directory / "A.png").read_bytes()).hexdigest())
    assert depth_images[0] != depth_images[1], "Scene depth must visibly change the fixed-eye image"
    return {"other_working_directory": "pass", "missing_model_diagnostic": "pass",
            "missing_aquarium_diagnostic": "pass", "synthetic_replay": "pass", "record_then_replay": "pass",
            "per_surface_backface_and_all_invalid": "pass", "valid_to_all_invalid_shutdown": "pass",
            "dotted_stable_surface_id": "pass", "wrapper_scene_depth_and_CLI_precedence": "pass"}


def main():
    OUT.mkdir(parents=True, exist_ok=True)
    report = {"scope": "software EGL and loopback HTTP; no physical display/camera/performance acceptance",
              "layouts": [], "ok": False}
    for name in LAYOUTS:
        report["layouts"].append(run_layout(name))
        print(name, "render/encode/HTTP PASS", flush=True)
    report["cli"] = run_cli_checks()
    report["tracking_diagnostics"] = run_tracking_diagnostics()
    report["ok"] = True
    (OUT / "results.json").write_text(json.dumps(report, indent=2) + "\n")
    print("T04/T12/T14/T16/T17/T19 integration PASS; results:", OUT)


if __name__ == "__main__":
    main()
