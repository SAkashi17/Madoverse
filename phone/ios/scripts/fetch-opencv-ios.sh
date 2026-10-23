#!/bin/sh
# The explicit fetch of OpenCV for iOS, the phone app's only third-party library (SPEC 3.3; the user's approval of
# OpenCV 5.0.0 on 2026-10-23; docs/dependencies.md). Never run on a normal build or start.
#
# The archive is untrusted until checked: it goes to a new empty directory, its size and SHA-256 must match the
# pinned values, its entries must stay inside the directory, and nothing in it is executed. The framework lands in
# phone/ios/Vendor/ (git-ignored) with Vendor/opencv.xcconfig, which Config/MadoversePhone.xcconfig includes.
#
# Usage: phone/ios/scripts/fetch-opencv-ios.sh
set -eu

VERSION=5.0.0
URL=https://github.com/opencv/opencv/releases/download/5.0.0/opencv-5.0.0-ios-framework.zip
SIZE=44136996
SHA256=c844d3466f7999b6e920d4ee53c71310c4cdd34b13f1547f373723834e308b0e

here=$(cd "$(dirname "$0")/.." && pwd)
vendor="$here/Vendor"
target="$vendor/opencv-$VERSION"
fail() { echo "fetch-opencv-ios: $*" >&2; exit 1; }

if [ -e "$target" ]; then
    echo "already there: $target (remove it to fetch again)"
else
    work=$(mktemp -d "${TMPDIR:-/tmp}/madoverse-opencv-ios.XXXXXX")
    trap 'rm -rf "$work"' EXIT
    mkdir "$work/download" "$work/unpacked"
    zip="$work/download/opencv-$VERSION-ios-framework.zip"
    curl --fail --location --proto '=https' --proto-redir '=https' --max-filesize $((SIZE + 1)) --silent --show-error \
        -o "$zip" "$URL"
    size=$(stat -f %z "$zip")
    [ "$size" = "$SIZE" ] || fail "size $size, expected $SIZE"
    sum=$(shasum -a 256 "$zip" | cut -d' ' -f1)
    [ "$sum" = "$SHA256" ] || fail "SHA-256 $sum, expected $SHA256"
    echo "verified: $SIZE bytes, SHA-256 $SHA256"
    if unzip -Z1 "$zip" | grep -E '^/|(^|/)\.\.(/|$)' >/dev/null; then fail "an entry leaves the directory"; fi
    unzip -q "$zip" -d "$work/unpacked"
    bad=$(find "$work/unpacked" -type l -exec sh -c 'for l; do case $(readlink "$l") in /* | *..*) echo "$l" ;; esac; done' _ {} +)
    [ -z "$bad" ] || fail "symbolic links out of the framework: $bad"
    mkdir -p "$vendor"
    mv "$work/unpacked" "$target"
fi

# Where the framework is, and which platforms its library has (read with lipo/otool; nothing is run).
framework=$(find "$target" -maxdepth 2 -name 'opencv2.framework' -type d | head -1)
xcframework=$(find "$target" -maxdepth 2 -name 'opencv2.xcframework' -type d | head -1)
{
    echo "// Written by scripts/fetch-opencv-ios.sh: OpenCV $VERSION for iOS (SHA-256 $SHA256)."
    echo "// OpenCV's headers trip the documentation-comment warnings; they are not ours to fix."
    echo "CLANG_WARN_DOCUMENTATION_COMMENTS = NO"
    if [ -n "$xcframework" ]; then
        device=$(find "$xcframework" -maxdepth 1 -type d -name 'ios-arm64' | head -1)
        simulator=$(find "$xcframework" -maxdepth 1 -type d -name 'ios-*simulator' | head -1)
        [ -n "$device" ] || fail "no ios-arm64 slice in $xcframework"
        echo "FRAMEWORK_SEARCH_PATHS[sdk=iphoneos*] = \$(inherited) $device"
        echo "OTHER_LDFLAGS[sdk=iphoneos*] = \$(inherited) -framework opencv2 -framework Accelerate"
        if [ -n "$simulator" ] && lipo -archs "$simulator/opencv2.framework/opencv2" | grep -q arm64; then
            echo "FRAMEWORK_SEARCH_PATHS[sdk=iphonesimulator*] = \$(inherited) $simulator"
            echo "OTHER_LDFLAGS[sdk=iphonesimulator*] = \$(inherited) -framework opencv2 -framework Accelerate"
        else
            echo "// no arm64 simulator slice: the simulator build has no marker detection"
        fi
    elif [ -n "$framework" ]; then
        # A single framework: its arm64 is for devices only when it is built for iOS (not the simulator).
        archs=$(lipo -archs "$framework/opencv2")
        echo "// architectures: $archs"
        echo "FRAMEWORK_SEARCH_PATHS[sdk=iphoneos*] = \$(inherited) $(dirname "$framework")"
        echo "OTHER_LDFLAGS[sdk=iphoneos*] = \$(inherited) -framework opencv2 -framework Accelerate"
        echo "// the simulator build has no marker detection (the framework's slices are for devices and x86_64 simulators)"
    else
        fail "no opencv2.framework or opencv2.xcframework in $target"
    fi
} | sed "s|$here|\$(PROJECT_DIR)|g" > "$vendor/opencv.xcconfig"
echo "wrote $vendor/opencv.xcconfig"
cat "$vendor/opencv.xcconfig"
