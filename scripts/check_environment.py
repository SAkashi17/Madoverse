#!/usr/bin/env python3
import argparse
import ctypes.util
import json
import os
from pathlib import Path
import platform
import shutil
import subprocess
import tempfile


def run(command):
    try:
        result = subprocess.run(command, capture_output=True, text=True, timeout=60)
        return {"ok": result.returncode == 0, "exit_code": result.returncode,
                "output": (result.stdout + result.stderr).strip()}
    except (OSError, subprocess.TimeoutExpired) as exc:
        return {"ok": False, "output": str(exc)}


def diagnose():
    report = {"system": platform.system(), "machine": platform.machine(),
              "python": platform.python_version(), "checks": {}}
    checks = report["checks"]
    compiler = shutil.which(os.environ.get("CXX", "g++"))
    checks["compiler"] = run([compiler, "--version"]) if compiler else {"ok": False, "output": "g++ unavailable"}
    with tempfile.TemporaryDirectory(prefix="portal-cxx17-") as directory:
        source = Path(directory) / "probe.cpp"
        binary = Path(directory) / "probe"
        source.write_text('#include <optional>\n#include <filesystem>\nint main(){std::optional<int> x=17;return *x==17 && std::filesystem::path("a").filename()=="a" ? 0 : 1;}\n')
        checks["cxx17"] = run([compiler, "-std=c++17", "-Wall", "-Wextra", "-Werror", str(source), "-o", str(binary)]) if compiler else {"ok": False}
        if checks["cxx17"]["ok"]:
            checks["cxx17"]["run"] = run([str(binary)])
            checks["cxx17"]["ok"] = checks["cxx17"]["run"]["ok"]
        pkg = shutil.which("pkg-config")
        for package in ["opencv4", "egl", "gl"]:
            checks[package] = run([pkg, "--modversion", package]) if pkg else {"ok": False, "output": "pkg-config unavailable"}
        checks["opencv_4_6"] = {"ok": checks["opencv4"].get("output") == "4.6.0", "actual": checks["opencv4"].get("output")}
        if compiler and pkg and all(checks[p]["ok"] for p in ["opencv4", "egl", "gl"]):
            flags = subprocess.run([pkg, "--cflags", "--libs", "opencv4", "egl", "gl"], capture_output=True, text=True, check=True).stdout.split()
            native = Path(directory) / "native.cpp"
            native.write_text('#include <opencv2/core.hpp>\n#include <opencv2/imgcodecs.hpp>\n#include <opencv2/objdetect/face.hpp>\n#include <EGL/egl.h>\n#include <GL/gl.h>\n#include <iostream>\n#include <string>\nint main(){cv::Ptr<cv::FaceDetectorYN> face;cv::Mat image(2,2,CV_8UC3,cv::Scalar(10,20,30));std::vector<unsigned char> jpeg;bool encoded=cv::imencode(".jpg",image,jpeg);std::cout<<"headers="<<CV_VERSION<<" runtime="<<cv::getVersionString()<<" JPEG="<<jpeg.size()<<" EGL="<<eglQueryAPI()<<"\\n";return std::string(CV_VERSION)=="4.6.0" && cv::getVersionString()=="4.6.0" && encoded && !jpeg.empty() ? 0 : 1;}\n')
            checks["native_build"] = run([compiler, "-std=c++17", str(native), "-o", str(binary), *flags])
            if checks["native_build"]["ok"]:
                checks["native_build"]["run"] = run([str(binary)])
                checks["native_build"]["ok"] = checks["native_build"]["run"]["ok"]
        else:
            checks["native_build"] = {"ok": False, "output": "Native dependencies not available"}
    report["runtime_libraries"] = {name: ctypes.util.find_library(name) for name in ["EGL", "GL"]}
    report["dev_ready"] = all(c["ok"] for c in checks.values())
    return report


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("--require-dev", action="store_true")
    parser.add_argument("--output")
    args = parser.parse_args()
    report = diagnose()
    text = json.dumps(report, ensure_ascii=False, indent=2)
    print(text)
    if args.output:
        destination = Path(args.output)
        destination.parent.mkdir(parents=True, exist_ok=True)
        destination.write_text(text + "\n")
    raise SystemExit(1 if args.require_dev and not report["dev_ready"] else 0)

