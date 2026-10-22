#pragma once

#include <opencv2/core/mat.hpp>
#include <cstdint>
#include <functional>
#include <string>

namespace portal {
// Explicit acquisition only: no model, PnP, world coordinates, or calibration claim.
struct CameraCaptureSettings {
    std::string device="/dev/video0";
    int width=1280,height=720;
    int decodeScale=1; // as CameraTrackerOptions: frames are width/scale x height/scale
    double requestedFps=30,timeoutSeconds=120;
    std::string pixelFormat="auto",exposureMode="unchanged"; // as CameraTrackerOptions
    int exposureAbsolute=0;
    bool keepFrameRate=false;
};
struct CameraCaptureSummary {
    uint64_t decoded=0,dequeued=0;
    double elapsedSeconds=0;
    std::string pixelFormat;
    std::string controls; // exposure controls the camera accepted
};
// Uses the same nonblocking V4L2 acquisition as CameraTracker. Return false from
// the consumer to stop. Driver ioctl/decode blocking is not forcibly cancelled.
CameraCaptureSummary captureCameraFrames(const CameraCaptureSettings&,
    const std::function<bool(const cv::Mat&,int64_t)>& consumer,
    const std::function<bool()>& cancelled={});
}
