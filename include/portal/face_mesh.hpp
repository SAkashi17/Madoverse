#pragma once

// The dense face landmarks (MediaPipe Face Mesh V2: 478 points with the irises, Apache-2.0,
// docs/model-manifest.md) run through OpenCV DNN on a face crop, as a second stage after the face
// detector and optical flow (portal::FaceLandmarker). The crop follows MediaPipe's: the face's
// square box with a 25 % margin on each side, turned so the eyes are level, 256 x 256 RGB in 0..1;
// in tracking mode the box comes from the previous frame's mesh. The five points the PnP uses
// (Madoverse SPEC 10.4) are made from the mesh: each eye's centre as the middle of its two corners
// (independent of the gaze), the nose tip and the mouth corners.
// Reading TFLite needs OpenCV 4.8 or newer (the Mac's Homebrew OpenCV); with older OpenCV the
// constructor throws.
#include "portal/landmark_flow.hpp"

#include <opencv2/core.hpp>
#include <opencv2/dnn.hpp>

#include <array>
#include <string>

namespace portal {

// The pinned model (docs/model-manifest.md; scripts/fetch-face-mesh.sh): face_landmarks_detector.tflite
// from MediaPipe's face_landmarker.task (float16, version 1).
inline constexpr const char* kFaceMeshFilename = "face_landmarks_detector.tflite";
inline constexpr const char* kFaceMeshSha256 = "c7d54204ce0448474c7f3fa9af494787c0965cbdd6f20fc72867e43046bd43d5";
inline constexpr const char* kFaceMeshBundleSha256 = "64184e229b263107bc2b804c6625db1341ff2bb731874b0bcc2fe6544e0bc9ff";

class FaceMesh {
public:
    static constexpr int kPoints = 478;
    explicit FaceMesh(const std::string& tflitePath);
    // Refines one face of the frame (BGR, the frame's pixels): its five landmarks, which of them lie
    // inside the image, and the rectangle. The previous mesh is the crop when it is near this face
    // (tracking mode), else the face's own box and eyes. False (face unchanged) when the mesh's face
    // probability is below minPresence.
    bool refine(const cv::Mat& bgr, FlowFace& face, double minPresence = 0.5);
    void reset() { haveLast_ = false; }
    const std::array<cv::Point2f, kPoints>& points() const { return last_; } // of the last refined face
    double presence() const { return presence_; }
    double lastMs() const { return lastMs_; }

private:
    struct Roi {
        cv::Point2f centre;
        float size = 0, angle = 0; // square side (pixels), radians (eyes level)
    };
    cv::dnn::Net net_;
    std::array<cv::Point2f, kPoints> last_{};
    bool haveLast_ = false;
    double presence_ = 0, lastMs_ = 0;
};

} // namespace portal
