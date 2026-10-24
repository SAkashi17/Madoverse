#!/usr/bin/env python3
"""The phone app's PhoneLink (MadoversePhoneKit) against the real Window's PhoneGateway on the loopback interface.

First written by the M14 Window session (docs/madoverse/phone-gateway.md 9.1); kept with the phone app so that it can
be run again after changes on either side. The Window runs in the stereo mode with its phone listener on lo0 only,
with private library, state and phone directories that are removed afterwards (interop_common.py). The marker corners
are synthetic (the layout's markers projected through an iPhone-like pinhole camera along a path), never camera images.

Usage: phone/ios/InteropTests/run-window-interop.py [--window-repo DIR]
  DIR is a checkout whose build/madoverse-window is built with OpenSSL (default: this repository).
Exit status: 0 all pass, 1 a failure, 2 not run (no Window binary).
"""
import json, random, sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import interop_common as ic  # noqa: E402

REPO = ic.window_repo()
HARNESS = ic.build_harness()
results = ic.Results()
check, wait = results.check, ic.wait

# The camera moves along x in front of the box, looking at its centre (the M14 session's path).
markers = ic.layout_markers(ic.HERE.parents[2] / "config" / "sample" / "madoverse" / "markers-stereo.json")
rng = random.Random(7)
frames = []
for i in range(240):
    eye = [0.20 + 0.05 * i / 60, 0.25, 0.42]
    frames.append((eye, ic.project(markers, eye, ic.camera(eye, [0.005, 0.005, -0.155]), rng)))

window = ic.StereoWindow("madoverse-phone-interop-")
mean_markers = ic.write_frames(window.work / "frames.json", frames)
port = window.port
print(f"Window {REPO}, listener {ic.LOOPBACK}:{port}, {mean_markers:.1f} markers a frame", flush=True)
server = window.start()
harness = ic.Harness(HARNESS, window.work / "frames.json")
say, status, p = harness.say, window.status, window.phone

try:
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
    harness.kill()
    window.stop()

results.finish()
