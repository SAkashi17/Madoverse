#pragma once

// Hands from the camera (2026-10-22, the user's "grab and move a small planet"): MediaPipe's hand
// landmarker (hand_landmarker.task, float16 version 1, Apache-2.0; docs/model-manifest.md) through
// OpenCV DNN (TFLite, OpenCV 4.8+): the palm detector (192 x 192, SSD with 2016 anchors) finds a
// hand when none is followed, then the landmark model (224 x 224 crop turned so the hand points up)
// gives 21 points in the image and in metres around the hand; the next crop comes from them
// (tracking mode). Opens no camera; the caller passes frames.
#include <opencv2/core.hpp>
#include <opencv2/dnn.hpp>

#include <array>
#include <string>
#include <vector>

namespace portal {

inline constexpr const char* kHandDetectorFilename = "hand_detector.tflite";
inline constexpr const char* kHandDetectorSha256 = "945f713bc23570bd4ed60f848c401dc8eaf95713183d43ba14cf12e467d27a7d";
inline constexpr const char* kHandLandmarksFilename = "hand_landmarks_detector.tflite";
inline constexpr const char* kHandLandmarksSha256 = "6acda74af3fbf40e68265c20c7394b2bad81a16a481dcd79ad7a081887c3d6b9";
inline constexpr const char* kHandBundleSha256 = "fbc2a30080c3c557093b5ddfc334698132eb341044ccee322ccf8bcf3607cde1";

struct TrackedHand {
    std::array<cv::Point2f, 21> imagePx{}; // the frame's pixels
    std::array<cv::Point3f, 21> metres{};  // around the hand's centre, in metres (the model's world landmarks)
    double presence = 0, rightHanded = 0;  // probabilities
    bool tracked = false;                  // from the previous frame's points (not the palm detector)
};

class HandTracker {
public:
    HandTracker(const std::string& detectorPath, const std::string& landmarksPath, int maxHands = 1);
    // One frame (BGR). Runs the palm detector only while fewer than maxHands hands are followed.
    std::vector<TrackedHand> process(const cv::Mat& bgr);
    void reset() { rois_.clear(); }
    double lastMs() const { return lastMs_; }
    double bestPalmScore() const { return bestPalm_; } // of the last detector run (diagnostics)

private:
    struct Roi {
        cv::Point2f centre;
        float size = 0, angle = 0; // square side in pixels; radians, the hand turned to point up
    };
    std::vector<Roi> detectPalms(const cv::Mat& bgr);
    bool landmarks(const cv::Mat& bgr, const Roi& roi, TrackedHand& out, Roi& next);
    cv::dnn::Net detector_, landmarker_;
    std::vector<cv::Point2f> anchors_;
    std::vector<Roi> rois_;
    int maxHands_ = 1;
    double lastMs_ = 0, bestPalm_ = 0;
};

} // namespace portal
