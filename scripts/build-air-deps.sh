#!/bin/bash
# Builds, on this Mac, what the stereo mode's remote renderer needs on the 2018 MacBook Air (Intel, macOS 14),
# so nothing is installed on the Air (docs/madoverse/remote-surface.md 9.4): OpenCV's core, imgproc, imgcodecs
# and calib3d (with features2d and flann) with the bundled zlib, libpng and libjpeg-turbo, and no FFmpeg, IPP,
# OpenCL or downloads at configure time; and OpenSSL's libssl and libcrypto (TLS 1.3 to the host). Both static,
# x86_64, for macOS 14.
#
#   scripts/build-air-deps.sh [OUT_DIR]      (default local/air-build; needs cmake, about 2 GB and 15 minutes)
#
# Explicit only: no normal build or start fetches anything. Each source archive is downloaded into a new empty
# directory, checked against its pinned size and SHA-256 (docs/dependencies.md), its member paths checked to stay
# inside, and only then unpacked and built; nothing from it is run except its build.
set -euo pipefail

ROOT=$(cd "$(dirname "$0")/.." && pwd)
OUT=${1:-$ROOT/local/air-build}
VERSION=4.12.0
URL=https://github.com/opencv/opencv/archive/refs/tags/$VERSION.tar.gz
SIZE=95254890
SHA256=44c106d5bb47efec04e531fd93008b3fcd1d27138985c5baf4eafac0e1ec9e9d
SSL_VERSION=3.5.9
SSL_URL=https://github.com/openssl/openssl/releases/download/openssl-$SSL_VERSION/openssl-$SSL_VERSION.tar.gz
SSL_SIZE=53279637
SSL_SHA256=603f5602e2eef00d77fbd429d34dcd5822bb301757a1bc9cdb24c670f1eb859a
SSL_PREFIX=$OUT/openssl-x86_64
ARCHIVE=$OUT/download/opencv-$VERSION.tar.gz
SRC=$OUT/src
BUILD=$OUT/build-opencv
PREFIX=$OUT/opencv-x86_64

command -v cmake >/dev/null || { echo "build-air-deps: cmake is required (brew install cmake)" >&2; exit 1; }
free_kb=$(df -k "$ROOT" | awk 'NR == 2 { print $4 }')
[ "$free_kb" -gt 3000000 ] || { echo "build-air-deps: less than 3 GB free" >&2; exit 1; }

# fetch ARCHIVE URL SIZE SHA256 TOP: downloaded once, checked every time, unpacked into $SRC/TOP once.
fetch() {
    local archive=$1 url=$2 size=$3 sha=$4 top=$5
    if [ ! -f "$archive" ]; then
        mkdir -p "$OUT/download"
        local tmp
        tmp=$(mktemp -d "$OUT/download/fetch.XXXXXX")
        curl -fsSL -o "$tmp/archive.tar.gz" "$url"
        mv "$tmp/archive.tar.gz" "$archive"
        rmdir "$tmp"
    fi
    local actual_size actual_sha
    actual_size=$(stat -f %z "$archive")
    actual_sha=$(shasum -a 256 "$archive" | awk '{ print $1 }')
    if [ "$actual_size" != "$size" ] || [ "$actual_sha" != "$sha" ]; then
        echo "build-air-deps: $archive is $actual_size bytes, SHA-256 $actual_sha; expected $size, $sha" >&2
        exit 1
    fi
    if tar tzf "$archive" | grep -qvE "^$top(/|$)" || tar tzf "$archive" | grep -qE '(^|/)\.\.(/|$)'; then
        echo "build-air-deps: $archive has paths outside $top/" >&2
        exit 1
    fi
    if [ ! -d "$SRC/$top" ]; then
        mkdir -p "$SRC"
        tar xzf "$archive" -C "$SRC" --no-same-owner
    fi
}

fetch "$ARCHIVE" "$URL" "$SIZE" "$SHA256" "opencv-$VERSION"
fetch "$OUT/download/openssl-$SSL_VERSION.tar.gz" "$SSL_URL" "$SSL_SIZE" "$SSL_SHA256" "openssl-$SSL_VERSION"

cmake -S "$SRC/opencv-$VERSION" -B "$BUILD" -G "Unix Makefiles" \
    -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX="$PREFIX" \
    -DCMAKE_OSX_ARCHITECTURES=x86_64 -DCMAKE_OSX_DEPLOYMENT_TARGET=14.0 \
    -DBUILD_SHARED_LIBS=OFF -DBUILD_LIST=core,imgproc,imgcodecs,calib3d,features2d,flann \
    -DBUILD_TESTS=OFF -DBUILD_PERF_TESTS=OFF -DBUILD_EXAMPLES=OFF -DBUILD_opencv_apps=OFF -DBUILD_DOCS=OFF -DBUILD_JAVA=OFF \
    -DBUILD_opencv_python3=OFF -DBUILD_opencv_python_bindings_generator=OFF -DBUILD_opencv_js_bindings_generator=OFF \
    -DBUILD_ZLIB=ON -DBUILD_PNG=ON -DBUILD_JPEG=ON -DENABLE_LIBJPEG_TURBO_SIMD=OFF \
    -DWITH_PNG=ON -DWITH_JPEG=ON -DWITH_TIFF=OFF -DWITH_WEBP=OFF -DWITH_OPENJPEG=OFF -DWITH_JASPER=OFF -DWITH_OPENEXR=OFF \
    -DWITH_AVIF=OFF -DWITH_IMGCODEC_HDR=OFF -DWITH_IMGCODEC_SUNRASTER=OFF -DWITH_IMGCODEC_PXM=OFF -DWITH_IMGCODEC_PFM=OFF \
    -DWITH_FFMPEG=OFF -DWITH_IPP=OFF -DWITH_ITT=OFF -DWITH_OPENCL=OFF -DWITH_EIGEN=OFF -DWITH_LAPACK=OFF -DWITH_PROTOBUF=OFF \
    -DWITH_ADE=OFF -DWITH_FLATBUFFERS=OFF -DWITH_OBSENSOR=OFF -DWITH_AVFOUNDATION=OFF -DWITH_CAROTENE=OFF -DWITH_KLEIDICV=OFF \
    -DOPENCV_GENERATE_PKGCONFIG=ON -DOPENCV_SKIP_PYTHON_LOADER=ON
cmake --build "$BUILD" -j "$(sysctl -n hw.ncpu)"
cmake --install "$BUILD"
echo "build-air-deps: OpenCV $VERSION (x86_64, macOS 14, static) in $PREFIX"

# OpenSSL: the TLS 1.3 client to the host only (no apps, no tests, no shared libraries).
if [ ! -f "$SSL_PREFIX/lib/libssl.a" ]; then
    (
        cd "$SRC/openssl-$SSL_VERSION"
        ./Configure darwin64-x86_64-cc no-shared no-tests no-apps no-docs no-legacy no-engine -mmacosx-version-min=14.0 --prefix="$SSL_PREFIX" --libdir=lib
        make -j "$(sysctl -n hw.ncpu)" build_libs
        make install_dev
    )
fi
echo "build-air-deps: OpenSSL $SSL_VERSION (x86_64, macOS 14, static) in $SSL_PREFIX"
