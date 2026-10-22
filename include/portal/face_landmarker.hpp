#pragma once

// The five face landmarks of one frame, as the camera tracker finds them (Madoverse SPEC 10.4,
// 10.5): YuNet on detector frames (every detectInterval-th, and whenever the followed faces are
// lost), pyramidal Lucas-Kanade in between, the followed points when the detector misses a face
// cut by the image edge. Landmarks are in the pixels of the frame given (the decoded size).
// Shared by the live camera and the recorded-video replay (madoverse-video-track).
#include "portal/landmark_flow.hpp"

#include <opencv2/core.hpp>
#include <opencv2/objdetect.hpp>

#include <memory>
#include <vector>

namespace portal {

class FaceLandmarker {
public:
    // detector: created for the detector input size of DetectorInput(width, height, detectorWidth).
    // fusion (0..0.9): on detector frames, the weight of the previous points carried by optical flow
    // in the landmarks (the rest from the detector); the flow follows the motion, so this lowers the
    // detector's frame-to-frame noise without lag. Points that disagree by more than 15 % of the face
    // width take the detector's. 0: the detector's points as they are.
    FaceLandmarker(cv::Ptr<cv::FaceDetectorYN> detector, int width, int height, int detectorWidth, int detectInterval, double fusion = 0);
    ~FaceLandmarker();
    // One frame (BGR). detected: the landmarks came from the detector (not from flow).
    std::vector<FlowFace> process(const cv::Mat& bgr, bool& detected);
    const LandmarkFlow& flow() const { return flow_; }

private:
    cv::Ptr<cv::FaceDetectorYN> detector_;
    int width_, height_, detectorWidth_;
    double fusion_;
    LandmarkFlow flow_;
};

} // namespace portal
