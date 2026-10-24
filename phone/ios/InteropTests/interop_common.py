"""Shared parts of the phone app's checks against the real Window (run-window-interop.py, run-window-game.py).

The Window runs in the stereo mode with its phone listener on the loopback interface only and private library,
state and phone directories. The Swift harness (Harness/) drives MadoversePhoneKit's PhoneLink from commands on
its standard input. Marker corners are synthetic: the layout's markers projected through an iPhone-like pinhole
camera (the mock phone's model, src/madoverse/phone_mock*.cpp), never camera images.
"""
import argparse, json, math, platform, random, shutil, socket, subprocess, sys, tempfile, time
from pathlib import Path

HERE = Path(__file__).resolve().parent
LOOPBACK = "lo0" if platform.system() == "Darwin" else "lo"
K = {"width": 1920, "height": 1440, "fx": 1450.0, "fy": 1450.0, "cx": 960.0, "cy": 720.0}


def window_repo():
    """The checkout whose build/madoverse-window is used (--window-repo, default this repository); exits 2 if missing."""
    parser = argparse.ArgumentParser()
    parser.add_argument("--window-repo", default=str(HERE.parents[2]))
    repo = Path(parser.parse_args().window_repo).resolve()
    if not (repo / "build" / "madoverse-window").exists():
        print(f"not_run: {repo / 'build' / 'madoverse-window'} is missing (make build/madoverse-window)")
        sys.exit(2)
    sys.path.insert(0, str(repo / "tests"))
    return repo


def build_harness():
    subprocess.run(["swift", "build", "--package-path", str(HERE / "Harness")], check=True, stdout=subprocess.DEVNULL)
    return HERE / "Harness" / ".build" / "debug" / "PhoneInterop"


def free_port():
    with socket.socket() as s:
        s.bind(("127.0.0.1", 0))
        return s.getsockname()[1]


class Results:
    def __init__(self):
        self.items = []

    def check(self, name, ok, detail=""):
        self.items.append((name, bool(ok)))
        print(("PASS " if ok else "FAIL ") + name + (f"  [{detail}]" if detail else ""), flush=True)

    def finish(self):
        passed = sum(1 for _, ok in self.items if ok)
        print(f"\n{passed}/{len(self.items)} pass")
        sys.exit(0 if passed == len(self.items) else 1)


def wait(pred, timeout=10):
    end = time.time() + timeout
    while time.time() < end:
        v = pred()
        if v:
            return v
        time.sleep(0.05)
    return pred()


class Harness:
    """The Swift harness: one command a line in, JSON lines out (events, then the command's answer)."""

    def __init__(self, binary, frames):
        self.process = subprocess.Popen([str(binary), str(frames)], stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True, bufsize=1)
        print(json.loads(self.process.stdout.readline()), flush=True)

    def say(self, command, until="done", timeout=60):
        self.process.stdin.write(command + "\n")
        self.process.stdin.flush()
        end = time.time() + timeout
        while time.time() < end:
            line = self.process.stdout.readline()
            if not line:
                raise RuntimeError("the harness ended")
            msg = json.loads(line)
            if until in msg:
                return msg
            print("   phone:", line.strip(), flush=True)
        raise TimeoutError(command)

    def kill(self):
        try:
            self.process.kill()
        except Exception:
            pass


# Vectors and the camera.
def sub(a, b): return [a[i] - b[i] for i in range(3)]
def add(a, b): return [a[i] + b[i] for i in range(3)]
def mul(a, s): return [x * s for x in a]
def dot(a, b): return sum(a[i] * b[i] for i in range(3))
def cross(a, b): return [a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]]
def norm(a): return mul(a, 1 / math.sqrt(dot(a, a)))


def camera(eye, target, up=(0, 1, 0), rotation_deg=None):
    """Camera axes (x right, y down, z forward) in W. Without rotation_deg: the look-at camera (lookAtCamera).
    With it: turned about the line of sight so that the image, turned clockwise by rotation_deg on the phone's
    screen, has its top towards up (phoneCamera in phone_mock_main.cpp)."""
    z = norm(sub(target, eye))
    x = norm(cross(z, list(up)))
    y = cross(z, x)
    if rotation_deg is not None:
        a = math.radians(rotation_deg)
        x, y = add(mul(x, math.cos(a)), mul(y, math.sin(a))), add(mul(x, -math.sin(a)), mul(y, math.cos(a)))
    return x, y, z


def layout_markers(layout_path):
    markers = []
    for m in json.loads(Path(layout_path).read_text())["markers"]:
        if "corners_m" in m:
            corners = m["corners_m"]
        else:
            c, r, u, h = m["center_m"], m["right"], m["up"], m["size_m"] / 2
            corners = [add(sub(c, mul(r, h)), mul(u, h)), add(add(c, mul(r, h)), mul(u, h)),
                       sub(add(c, mul(r, h)), mul(u, h)), sub(sub(c, mul(r, h)), mul(u, h))]
        markers.append((m["id"], corners))
    return markers


def project(markers, eye, axes, rng, noise_px=0.3):
    """The markers the camera sees whole, facing it within 75 degrees, with sides of 12 px or more."""
    x, y, z = axes
    seen = []
    for marker_id, corners in markers:
        centre = mul(add(add(corners[0], corners[1]), add(corners[2], corners[3])), 0.25)
        normal = norm(cross(sub(corners[1], corners[0]), sub(corners[0], corners[3])))
        if dot(normal, norm(sub(eye, centre))) < math.cos(math.radians(75)):
            continue
        points = []
        for p in corners:
            d = sub(p, eye)
            zc = dot(d, z)
            if zc < 0.03:
                break
            u = K["fx"] * dot(d, x) / zc + K["cx"] + rng.gauss(0, noise_px)
            v = K["fy"] * dot(d, y) / zc + K["cy"] + rng.gauss(0, noise_px)
            if not (2 <= u <= K["width"] - 3 and 2 <= v <= K["height"] - 3):
                break
            points.append([round(u, 3), round(v, 3)])
        if len(points) == 4 and min(math.dist(points[j], points[(j + 1) % 4]) for j in range(4)) >= 12:
            seen.append({"id": marker_id, "corners": points})
    return seen


def write_frames(out, frames):
    """frames: [(eye, markers)] at 60 Hz, for the harness."""
    out.write_text(json.dumps(dict(K, frames=[{"eye": e, "markers": m} for e, m in frames])))
    return sum(len(m) for _, m in frames) / max(1, len(frames))


class StereoWindow:
    """A private directory with the stereo screens, the marker layout, a runtime with the phone listener on the
    loopback interface, and a library (empty unless the caller fills it)."""

    def __init__(self, prefix):
        from madoverse_window_app_check import ENV, SAMPLES, small_screens
        self.work = Path(tempfile.mkdtemp(prefix=prefix))
        self.env = dict(ENV, XDG_STATE_HOME=str(self.work / "state"))
        self.samples = SAMPLES
        self.window_screens = small_screens("screens-one.json", self.work)
        small_screens("screens-stereo.json", self.work, "screens-stereo.json")
        shutil.copy(SAMPLES / "markers-stereo.json", self.work / "markers-stereo.json")
        self.library = self.work / "library"
        self.library.mkdir()
        self.port = free_port()
        self.runtime = self.work / "runtime.json"
        self.runtime.write_text(json.dumps({"schema_version": 1, "app": "madoverse_window", "experience": "stereo",
                                            "experience_screens": {"stereo": "screens-stereo.json"},
                                            "phone": {"enabled": True, "interface": LOOPBACK, "port": self.port, "markers": "markers-stereo.json",
                                                      "pairing_code_ttl_s": 120}}))
        self.server = None

    def start(self, *extra):
        from madoverse_window_app_check import Server
        self.server = Server(self.window_screens, "--mode", "mouse", "--runtime", str(self.runtime), "--library", str(self.library),
                             "--audio-backend", "none", "--phone-dir", str(self.work / "phone"), *extra, env=self.env)
        return self.server

    def status(self):
        return self.server.json("/api/v1/status")

    def phone(self):
        return self.status()["experience"]["phone"]

    def stop(self):
        if self.server:
            self.server.stop()
        shutil.rmtree(self.work, ignore_errors=True)
