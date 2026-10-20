#pragma once

// Following face landmarks between detector frames with pyramidal Lucas-Kanade (Madoverse SPEC
// 10.4): the detector runs on every detectInterval-th frame; in between the five landmarks are
// tracked from the previous frame and checked forward-backward. A face whose points cannot all
// be followed is dropped and the next frame goes to the detector again.
#include <opencv2/core.hpp>

#include <array>
#include <cstdint>
#include <vector>

namespace portal {

struct FlowFace {
    std::array<double,4> rectanglePx{};                // x, y, w, h (capture pixels)
    std::array<std::array<double,2>,5> landmarksPx{};  // capture pixels
    double confidence=0;                               // from the last detection
    bool tracked=false;                                // true: followed by flow, not detected
};

class LandmarkFlow {
public:
    explicit LandmarkFlow(int detectInterval=1,double maxForwardBackwardPx=1.0,int windowPx=21);
    // Whether the next frame should go to the detector.
    bool detectNext() const;
    // A detector frame: the faces become the new points to follow. gray: 8-bit single channel.
    void seed(const cv::Mat& gray,std::vector<FlowFace> detected);
    // A frame between detections: the faces followed from the previous frame (empty: lost all).
    std::vector<FlowFace> track(const cv::Mat& gray);
    void reset();
    uint64_t trackedFrames() const { return tracked_; }
    uint64_t lostFaces() const { return lost_; }
private:
    int interval_,window_;
    double maxFb_;
    int sinceDetection_=0;
    bool forceDetect_=true;
    cv::Mat previous_;
    std::vector<FlowFace> faces_;
    uint64_t tracked_=0,lost_=0;
};

} // namespace portal
