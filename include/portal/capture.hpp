#pragma once

#include <opencv2/core/mat.hpp>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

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
    std::string timing;   // the camera's own lag where the platform reports it (macOS), else empty
};
// The camera is attached: a V4L2 device node on Linux, an AVFoundation device on macOS
// ("default", an index, a unique ID or part of the name). Opens nothing.
bool cameraDevicePresent(const std::string& device);
struct CameraDeviceDescription {
    std::string device, name;       // device: what --device / cameras.json "device" takes
    std::vector<std::string> modes; // "WxH@min-maxfps" (macOS); empty where not listed
};
// The pinned-provenance and SHA-256 check the camera tracker runs before loading YuNet
// (the release this OpenCV reads, yunet_model.hpp). Returns the SHA-256; throws on any mismatch.
std::string verifyYunetModel(const std::string& modelPath,const std::string& manifestPath);
// The same check for the face mesh model (face_mesh.hpp pins its file name and SHA-256).
std::string verifyFaceMeshModel(const std::string& modelPath,const std::string& manifestPath);
// The same check for the two hand models (hand_tracker.hpp pins their file names and SHA-256).
std::string verifyHandModels(const std::string& detectorPath,const std::string& landmarksPath,const std::string& manifestPath);
// The attached cameras without opening any (macOS: AVFoundation; Linux: the /dev/video* nodes).
std::vector<CameraDeviceDescription> listCameraDevices();
// Uses the same nonblocking V4L2 (macOS: AVFoundation) acquisition as CameraTracker. Return false from
// the consumer to stop. Driver ioctl/decode blocking is not forcibly cancelled.
CameraCaptureSummary captureCameraFrames(const CameraCaptureSettings&,
    const std::function<bool(const cv::Mat&,int64_t)>& consumer,
    const std::function<bool()>& cancelled={});
}
