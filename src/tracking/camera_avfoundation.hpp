#pragma once

// macOS camera capture through AVFoundation (docs/madoverse/macos-port.md). The same contract as
// the V4L2 capture in camera.cpp: only the newest frame is handed over, each with its reception
// time, and a lost camera is an error. Internal to src/tracking.
#include <opencv2/core/mat.hpp>

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace portal::avfoundation {

struct CaptureRequest {
    // "default", an index ("0", or "/dev/videoN" as in the Linux settings), a unique ID, or a
    // part of the device name.
    std::string device;
    int width = 1280, height = 720; // must be offered by the camera exactly
    int decodeScale = 1;            // frames are resized to width/scale x height/scale
    double fps = 30;
    std::string exposureMode = "unchanged"; // unchanged | auto | manual (manual is not offered on macOS)
    bool keepFrameRate = false;             // fix the frame duration at 1/fps
};

struct DeviceInfo {
    std::string uniqueId, name;
    std::vector<std::string> modes; // "WxH@min-maxfps"
};

class Capture {
public:
    Capture();
    ~Capture();
    Capture(const Capture&) = delete;
    Capture& operator=(const Capture&) = delete;
    // Asks for camera access when it was never decided (macOS shows its dialog once).
    void open(const CaptureRequest&);
    void close();
    // Waits up to 100 ms. drained: frames delivered since the previous call (older ones dropped).
    // receivedNs (steady clock) is the frame's capture time stamp when the camera gives one (it
    // arrives about 56 ms later on a MacBook Pro M3), else the delivery time.
    bool next(cv::Mat& frame, int64_t& receivedNs, uint64_t& drained);
    bool captureTimeKnown() const; // the last frame's time came from the capture time stamp
    std::string pixelFormat() const;
    std::string controls() const;
    // The camera's own lag so far: capture time stamp to delivery (empty before the first frame).
    std::string timing() const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

std::vector<DeviceInfo> devices();
bool devicePresent(const std::string& device);

} // namespace portal::avfoundation
