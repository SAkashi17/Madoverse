#!/bin/sh
# The phone app's marker detector (ArucoCore.cpp, MDVArucoDetector.mm) on synthetic images, built on this Mac with
# Homebrew's OpenCV (the same detector code as in the app). Marker images come from madoverse-make-markers.
# Everything goes to a temporary directory that is removed afterwards. Opens no camera and no window.
#
# Usage: phone/ios/scripts/test-detector-macos.sh [--frames N]
set -eu

here=$(cd "$(dirname "$0")/.." && pwd)
repo=$(cd "$here/../.." && pwd)
work=$(mktemp -d "${TMPDIR:-/tmp}/madoverse-phone-detector.XXXXXX")
trap 'rm -rf "$work"' EXIT

if pkg-config --exists opencv5; then opencv=opencv5; else opencv=opencv4; fi
cflags=$(pkg-config --cflags "$opencv")
libdir=$(pkg-config --variable=libdir "$opencv")

make -C "$repo" build/madoverse-make-markers >/dev/null
"$repo/build/madoverse-make-markers" --ids 0-49 --size-mm 30 --output "$work/markers" >/dev/null

clang++ -std=c++17 -O2 -fobjc-arc -Wall -Wextra $cflags \
    "$here/DetectorTests/detector_synthetic_test.mm" \
    "$here/MadoversePhone/Detection/MDVArucoDetector.mm" \
    "$here/MadoversePhone/Detection/ArucoCore.cpp" \
    -L"$libdir" -lopencv_objdetect -lopencv_imgproc -lopencv_imgcodecs -lopencv_core \
    -framework Foundation -framework CoreVideo \
    -o "$work/detector_synthetic_test"

"$work/detector_synthetic_test" "$work/markers" "$@"
