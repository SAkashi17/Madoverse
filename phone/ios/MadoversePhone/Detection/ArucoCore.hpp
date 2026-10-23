// Finding the printed ArUco markers in a grey image (SPEC 10.7, docs/madoverse/phone-markers.md 5). Plain C++ so
// that the same file is built into the iPhone app (OpenCV for iOS) and into the Mac's synthetic test (Homebrew
// OpenCV). Without OpenCV's objdetect the class exists but finds nothing (available() is false).
#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace mdvphone {

struct FoundMarker {
    int id = 0;
    // Corners of the printed square: top-left, top-right, bottom-right, bottom-left of the printed marker,
    // in pixels of the image (OpenCV's convention: integer coordinates at pixel centres), sub-pixel refined.
    float x[4] = {0, 0, 0, 0};
    float y[4] = {0, 0, 0, 0};
};

struct ArucoOptions {
    // OpenCV's faster "ArUco 3" search (a reduced image first, corners refined in the full image).
    bool fast = false;
};

class ArucoCore {
public:
    // Throws std::invalid_argument for a dictionary outside the protocol's list.
    explicit ArucoCore(const std::string& dictionary, ArucoOptions options = {});
    ~ArucoCore();
    ArucoCore(const ArucoCore&) = delete;
    ArucoCore& operator=(const ArucoCore&) = delete;

    // grey: 8-bit, `stride` bytes per row (the Y plane of the camera's YUV buffer). The image is only read.
    std::vector<FoundMarker> detect(const std::uint8_t* grey, int width, int height, std::size_t stride);

    static bool available();
    static std::string openCVVersion();
    static bool knownDictionary(const std::string& dictionary);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace mdvphone
