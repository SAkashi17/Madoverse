#!/usr/bin/env python3
"""The phone app's PhoneLink (MadoversePhoneKit) against the real Window's PhoneGateway on the loopback interface.

First written by the M14 Window session (docs/madoverse/phone-gateway.md 9.1); kept with the phone app so that it can
be run again after changes on either side. The Window runs in the stereo mode with its phone listener on lo0 only,
with private library, state and phone directories that are removed afterwards. The marker corners are synthetic
(the layout's markers projected through an iPhone-like pinhole camera along a path), never camera images.

Usage: phone/ios/InteropTests/run-window-interop.py [--window-repo DIR]
  DIR is a checkout whose build/madoverse-window is built with OpenSSL (default: this repository).
Exit status: 0 all pass, 1 a failure, 2 not run (no Window binary).
"""
import argparse, json, math, random, shutil, socket, subprocess, sys, tempfile, time
from pathlib import Path

HERE = Path(__file__).resolve().parent
parser = argparse.ArgumentParser()
parser.add_argument("--window-repo", default=str(HERE.parents[2]))
args = parser.parse_args()
REPO = Path(args.window_repo).resolve()
if not (REPO / "build" / "madoverse-window").exists():
    print(f"not_run: {REPO / 'build' / 'madoverse-window'} is missing (make build/madoverse-window)")
    sys.exit(2)
sys.path.insert(0, str(REPO / "tests"))
from madoverse_window_app_check import ENV, SAMPLES, Server, small_screens  # noqa: E402

subprocess.run(["swift", "build", "--package-path", str(HERE / "Harness")], check=True, stdout=subprocess.DEVNULL)
HARNESS = HERE / "Harness" / ".build" / "debug" / "PhoneInterop"
results = []


def check(name, ok, detail=""):
    results.append((name, bool(ok), detail))
    print(("PASS " if ok else "FAIL ") + name + (f"  [{detail}]" if detail else ""), flush=True)


def free_port():
    with socket.socket() as s:
        s.bind(("127.0.0.1", 0))
        return s.getsockname()[1]


# Synthetic frames: the mock phone's camera model (phone_mock.cpp: 1920x1440, fx 1450, looking at the box's centre).
def sub(a, b): return [a[i] - b[i] for i in range(3)]
def add(a, b): return [a[i] + b[i] for i in range(3)]
def mul(a, s): return [x * s for x in a]
def dot(a, b): return sum(a[i] * b[i] for i in range(3))
def cross(a, b): return [a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]]
def norm(a): return mul(a, 1 / math.sqrt(dot(a, a)))


def write_frames(layout_path, out, count=240):
    k = {"width": 1920, "height": 1440, "fx": 1450.0, "fy": 1450.0, "cx": 960.0, "cy": 720.0}
    markers = []
    for m in json.loads(Path(layout_path).read_text())["markers"]:
        if "corners_m" in m:
            corners = m["corners_m"]
        else:
            c, r, u, h = m["center_m"], m["right"], m["up"], m["size_m"] / 2
            corners = [add(sub(c, mul(r, h)), mul(u, h)), add(add(c, mul(r, h)), mul(u, h)),
                       sub(add(c, mul(r, h)), mul(u, h)), sub(sub(c, mul(r, h)), mul(u, h))]
        markers.append((m["id"], corners))
    rng = random.Random(7)
    frames = []
    for i in range(count):
        eye = [0.20 + 0.05 * i / 60, 0.25, 0.42]
        z = norm(sub([0.005, 0.005, -0.155], eye))
        x = norm(cross(z, [0, 1, 0]))
        y = cross(z, x)  # image down
        seen = []
        for marker_id, corners in markers:
            centre = mul(add(add(corners[0], corners[1]), add(corners[2], corners[3])), 0.25)
            normal = norm(cross(sub(corners[1], corners[0]), sub(corners[0], corners[3])))
            to_eye = norm(sub(eye, centre))
            if dot(normal, to_eye) < math.cos(math.radians(75)):
                continue
            points = []
            for p in corners:
                d = sub(p, eye)
                zc = dot(d, z)
                if zc < 0.03:
                    break
                u = k["fx"] * dot(d, x) / zc + k["cx"] + rng.gauss(0, 0.3)
                v = k["fy"] * dot(d, y) / zc + k["cy"] + rng.gauss(0, 0.3)
                if not (2 <= u <= k["width"] - 3 and 2 <= v <= k["height"] - 3):
                    break
                points.append([round(u, 3), round(v, 3)])
            if len(points) == 4 and min(math.dist(points[j], points[(j + 1) % 4]) for j in range(4)) >= 12:
                seen.append({"id": marker_id, "corners": points})
        frames.append({"eye": eye, "markers": seen})
    out.write_text(json.dumps(dict(k, frames=frames)))
    return sum(len(f["markers"]) for f in frames) / count


work = Path(tempfile.mkdtemp(prefix="madoverse-phone-interop-"))
env = dict(ENV, XDG_STATE_HOME=str(work / "state"))
window_screens = small_screens("screens-one.json", work)
small_screens("screens-stereo.json", work, "screens-stereo.json")
shutil.copy(SAMPLES / "markers-stereo.json", work / "markers-stereo.json")
(work / "library").mkdir()
mean_markers = write_frames(work / "markers-stereo.json", work / "frames.json")
port = free_port()
runtime = work / "runtime.json"
runtime.write_text(json.dumps({"schema_version": 1, "app": "madoverse_window", "experience": "stereo", "experience_screens": {"stereo": "screens-stereo.json"},
                               "phone": {"enabled": True, "interface": "lo0", "port": port, "markers": "markers-stereo.json", "pairing_code_ttl_s": 120}}))
print(f"Window {REPO}, listener lo0:{port}, {mean_markers:.1f} markers a frame", flush=True)
server = Server(window_screens, "--mode", "mouse", "--runtime", str(runtime), "--library", str(work / "library"), "--audio-backend", "none",
                "--phone-dir", str(work / "phone"), env=env)
phone = subprocess.Popen([str(HARNESS), str(work / "frames.json")], stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True, bufsize=1)


def say(command, until="done", timeout=60):
    """Sends a command; returns the harness's answer to it (other lines are events, printed)."""
    phone.stdin.write(command + "\n")
    phone.stdin.flush()
    end = time.time() + timeout
    while time.time() < end:
        line = phone.stdout.readline()
        if not line:
            raise RuntimeError("the harness ended")
        msg = json.loads(line)
        if until in msg:
            return msg
        print("   phone:", line.strip(), flush=True)
    raise TimeoutError(command)


def status():
    return server.json("/api/v1/status")


def p():
    return status()["experience"]["phone"]


def wait(pred, timeout=10):
    end = time.time() + timeout
    while time.time() < end:
        v = pred()
        if v:
            return v
        time.sleep(0.05)
    return pred()


try:
    print(json.loads(phone.stdout.readline()), flush=True)
    check("Window listener open on lo0 (TLS 1.3)", wait(lambda: p()["listening"], 20), f"port {port}")
    code, _, body = server.request("/api/v1/phone/pairing", "POST")
    qr = json.loads(body)["qr_text"]
    # 1. Pairing with the QR code's text, as the app does after scanning it.
    say("pair " + qr)
    r = say("wait connected 10")
    s = say("summary")
    check("pairing: PhoneLink.pair -> connected, welcome with the device token, .paired", r["ok"] and s["paired"] == 1 and s["welcome_had_token"])
    st = wait(lambda: (lambda x: x if x["connected"] else None)(p()), 3) or p()
    check("Window: connected device is the app (device_name)", st["connected"] and st["device"]["name"] == "PhoneLink interop", st["device"])
    # 2. Markers at 60 Hz from PhoneLink.send: the Window's eye follows.
    say("send 3")
    st = p()
    check("Window: tracking from the app's markers", st["state"] == "tracking" and st["pose"]["markers_used"] >= 3,
          f"state {st['state']}, used {st['pose']['markers_used']}, rms {st['pose']['rms_px']:.3f} px, messages {st['counts']['messages']}")
    check("markers rate: the app's 60/s limit, nothing rejected", st["counts"]["messages"] >= 120 and not st["rejected"],
          f"{st['counts']['messages']} in 3 s, rejected {st['rejected']}")
    check("clock: round trips from the app's last_pong", st["clock"]["synced"] and st["clock"]["method"] == "round_trip" and st["clock"]["rtt_ms"] < 20,
          f"offset {st['clock']['offset_ms']:.1f} ms, rtt {st['clock']['rtt_ms']:.2f} ms, exchanges {st['clock']['exchanges']}")
    check("capture times on the Window's clock", st["pose"]["time_source"] == "clock" and 0 <= st["pose"]["age_ms"] < 100, f"pose age {st['pose']['age_ms']:.1f} ms")
    m = server.latest()[2]
    eye = m["eye"]["render_eye_world_m"] if m else None
    check("frame sets drawn from the app's camera (source phone)",
          m and m["eye"]["source"] == "phone" and 0.20 <= eye[0] <= 0.40 and abs(eye[1] - 0.25) < 0.01 and abs(eye[2] - 0.42) < 0.01, eye)
    s = say("summary")
    check("app: pose_status decoded (10 Hz)", 20 <= s["types"].get("pose_status", 0) <= 40 and s["last_pose"]["state"] == "tracking" and s["last_pose"]["ok"],
          f"{s['types']}, last {s['last_pose']}")
    check("app: pong decoded, round trip measured", s["types"].get("pong", 0) >= 2 and 0 <= s["rtt_ms"] < 50, f"rtt {s['rtt_ms']:.2f} ms")
    # 3. Frames without markers: held, the reason no_markers on both sides.
    say("empty 1")
    st = p()
    s = say("summary")
    check("no markers: phone_stale / no_markers (Window and app)",
          st["state"] == "phone_stale" and st["reason"] == "no_markers" and s["last_pose"]["state"] == "phone_stale" and s["last_pose"]["reason"] == "no_markers",
          f"{st['state']} {st['reason']} / {s['last_pose']}")
    # 4. Nothing sent for 2.5 s (pings go on): phone_lost and its notice; back again: the notice is cleared.
    say("quiet 2.5")
    st = p()
    s = say("summary")
    check("silent: phone_lost and the notice reaches the app", st["state"] == "phone_lost" and "phone_lost" in s["notices"], f"{st['state']} {st['reason']}, notices {s['notices']}")
    say("send 1")
    s = say("summary")
    check("back: tracking and the notice cleared (none)", p()["state"] == "tracking" and s["notices"][-1:] == ["none"], s["notices"])
    # 5. The window mode closes the listener (4004): the app waits and reconnects with its token when the stereo mode is back.
    say("mark")
    server.request("/api/v1/experience", "POST", body={"mode": "window"})
    r = say("wait waiting 10")
    states = say("summary")["states"]
    check("mode closed (4004): the app waits to reconnect", r["ok"] and any(x.startswith("waiting:stereo mode closed") for x in states),
          [x for x in states if x.startswith("waiting")][-2:])
    wait(lambda: status()["experience"]["mode"] == "window", 30)
    server.request("/api/v1/experience", "POST", body={"mode": "stereo"})
    wait(lambda: status()["experience"]["mode"] == "stereo" and p()["listening"], 30)
    r = say("wait connected 20")
    s = say("summary")
    check("stereo again: reconnected with the stored token (no new pairing)", r["ok"] and s["connected"] == 2 and s["paired"] == 1, f"connected {s['connected']} times")
    say("send 1")
    check("tracking again after the reconnection", p()["state"] == "tracking")
    # 6. Revoked on the Window: 4002, the app forgets its pairing and stops.
    devices = server.json("/api/v1/phone/devices")["devices"]
    say("mark")
    server.request("/api/v1/phone/devices/revoke", "POST", body={"id": devices[0]["id"]})
    r = say("wait stopped 10")
    s = say("summary")
    check("revoked (4002): the app forgets the pairing and stops", r["ok"] and s["forgotten"] == 1 and s["last_state"].startswith("stopped:deviceUnknown"), s["last_state"])
    # 7. A QR code with another certificate: the app refuses the Window (pinning) before sending anything.
    code, _, body = server.request("/api/v1/phone/pairing", "POST")
    fresh = json.loads(json.loads(body)["qr_text"])
    wrong = dict(fresh, cert_sha256="0" * 64)
    before = p()["rejected"].get("tls_handshake", 0)
    say("pair " + json.dumps(wrong))
    r = say("wait stopped 10")
    s = say("summary")
    check("another certificate: the app stops (certificateMismatch)", r["ok"] and s["last_state"].startswith("stopped:certificateMismatch"), s["last_state"])
    check("  ... and the Window saw no hello (only a failed TLS handshake)",
          wait(lambda: p()["rejected"].get("tls_handshake", 0) > before, 3) and not p()["connected"], p()["rejected"])
    # 8. The fresh code pairs again.
    say("pair " + json.dumps(fresh))
    r = say("wait connected 10")
    s = say("summary")
    devices = wait(lambda: p()["devices"] == 1, 3)
    check("pairs again with a new code after the revocation", r["ok"] and s["paired"] == 2 and devices, f"devices {p()['devices']}")
    # 9. The app stops: the Window sees the disconnection.
    say("stop")
    check("app stops: Window phone_disconnected", wait(lambda: p()["state"] == "phone_disconnected", 5))
finally:
    try:
        phone.kill()
    except Exception:
        pass
    server.stop()
    shutil.rmtree(work, ignore_errors=True)

passed = sum(1 for _, ok, _ in results if ok)
print(f"\n{passed}/{len(results)} pass")
sys.exit(0 if passed == len(results) else 1)
