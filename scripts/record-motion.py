#!/usr/bin/env python3
"""Save synthetic motion JPEGs, metadata and a preview video; no camera/browser."""
import argparse
import http.client
import json
import os
from pathlib import Path
import shutil
import signal
import socket
import subprocess
import time

ROOT = Path(__file__).resolve().parents[1]


def get(port, path):
    connection = http.client.HTTPConnection("127.0.0.1", port, timeout=3)
    try:
        connection.request("GET", path)
        response = connection.getresponse()
        return response.status, dict((k.lower(), v) for k, v in response.getheaders()), response.read()
    finally:
        connection.close()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--scene", choices=["mirror_test", "disocclusion_test", "portal_showcase"], default="disocclusion_test")
    parser.add_argument("--frames", type=int, default=60)
    parser.add_argument("--output", type=Path, default=ROOT / "artifacts/motion")
    args = parser.parse_args()
    if not 2 <= args.frames <= 1000:
        parser.error("frames must be 2..1000")
    output = args.output.resolve() / args.scene
    output.mkdir(parents=True, exist_ok=True)
    with socket.socket() as sock:
        sock.bind(("127.0.0.1", 0))
        port = sock.getsockname()[1]
    command = [str(ROOT / "scripts/run.sh"), "--config", "config/sample/one_screen.json", "--mode", "demo",
               "--scene", args.scene, "--serve", "--port", str(port), "--output-width", "192",
               "--internal-scale", "1", "--frames", "0", "--seed", "19", "--output", str(output / "run")]
    env = os.environ.copy()
    env.update(LIBGL_ALWAYS_SOFTWARE="1", MESA_SHADER_CACHE_DISABLE="true")
    records, after, epoch = [], "0", ""
    with (output / "process.log").open("w") as log:
        process = subprocess.Popen(command, env=env, stdout=log, stderr=subprocess.STDOUT)
        try:
            deadline = time.monotonic() + 120
            while len(records) < args.frames:
                if time.monotonic() >= deadline or process.poll() is not None:
                    raise RuntimeError("motion capture timed out or application exited")
                try:
                    status, headers, jpeg = get(port, f"/api/v1/frame/A?after={after}&epoch={epoch}&wait_ms=100")
                except (OSError, http.client.HTTPException):
                    time.sleep(.03)
                    continue
                if status == 204:
                    continue
                if status != 200 or not jpeg.startswith(b"\xff\xd8"):
                    raise RuntimeError("invalid motion JPEG response")
                after, epoch = headers["x-frame-id"], headers["x-frame-epoch"]
                filename = f"{len(records):05}.jpg"
                (output / filename).write_bytes(jpeg)
                records.append({"file": filename, "frame_id": after, "epoch": epoch,
                                "render_started_ns": headers["x-render-started-ns"],
                                "eye_sequence": headers["x-eye-sequence"]})
        finally:
            process.send_signal(signal.SIGTERM)
            try:
                code = process.wait(timeout=15)
            except subprocess.TimeoutExpired:
                process.kill()
                process.wait()
                raise RuntimeError("application did not stop")
            if code:
                raise RuntimeError(f"application failed: {code}; see {output / 'process.log'}")
    (output / "frames.json").write_text(json.dumps({
        "scope": "synthetic eye demo and software EGL; not physical display or latency evidence",
        "command": command, "frames": records,
        "video_timing": "30 fps preview of selected frames; original frame IDs/times remain in this manifest",
    }, indent=2) + "\n")
    encoder = shutil.which("ffmpeg")
    if not encoder:
        print("JPEG sequence saved; MP4 not produced because ffmpeg is unavailable:", output)
        return
    encode_command = [encoder, "-hide_banner", "-loglevel", "error", "-y", "-framerate", "30",
                      "-i", str(output / "%05d.jpg"), "-frames:v", str(len(records)),
                      "-c:v", "libx264", "-pix_fmt", "yuv420p", str(output / "motion.mp4")]
    subprocess.run(encode_command, check=True, timeout=60)
    print("Synthetic motion preview saved:", output / "motion.mp4")


if __name__ == "__main__":
    main()
