#pragma once

// Following face landmarks between detector frames with pyramidal Lucas-Kanade (Madoverse SPEC
// 10.4, 10.5): the detector runs on every detectInterval-th frame; in between the five landmarks
// are tracked from the previous frame and checked forward-backward. A point that fails the check
// or comes within half a flow window of the image border is no longer seen; a face keeps going while at least three of its points
// are seen (a face cut by the image edge). When the detector finds nothing, the faces it had are
// followed by flow instead (and the next frame is a detector frame again), for at most
// maxFlowFrames frames since the last detection.
#include <opencv2/core.hpp>

#include <array>
#include <cstdint>
#include <vector>

namespace portal {

struct FlowFace {
    std::array<double,4> rectanglePx{};                // x, y, w, h (capture pixels)
    std::array<std::array<double,2>,5> landmarksPx{};  // capture pixels (a point not seen keeps its last place)
    std::array<bool,5> visible{{true,true,true,true,true}};
    double confidence=0;                               // from the last detection
    bool tracked=false;                                // true: followed by flow, not detected
    int visibleCount() const;
};

class LandmarkFlow {
public:
    explicit LandmarkFlow(int detectInterval=1,double maxForwardBackwardPx=1.0,int windowPx=21,int maxFlowFrames=30);
    // Whether the next frame should go to the detector.
    bool detectNext() const;
    bool hasFaces() const { return !faces_.empty(); }
    // A detector frame: the faces become the new points to follow; points outside the image are
    // marked as not seen. gray: 8-bit single channel.
    // Returns the faces kept (at least three points inside the image).
    const std::vector<FlowFace>& seed(const cv::Mat& gray,std::vector<FlowFace> detected);
    // A frame between detections, or a detector frame where the detector found nothing
    // (afterDetectionMiss): the faces followed from the previous frame (empty: lost all).
    std::vector<FlowFace> track(const cv::Mat& gray,bool afterDetectionMiss=false);
    void reset();
    uint64_t trackedFrames() const { return tracked_; }
    uint64_t lostFaces() const { return lost_; }
    uint64_t detectionMisses() const { return misses_; }
private:
    int interval_,window_,maxFlowFrames_;
    double maxFb_;
    int sinceDetection_=0;
    bool forceDetect_=true;
    cv::Mat previous_;
    std::vector<FlowFace> faces_;
    uint64_t tracked_=0,lost_=0,misses_=0;
};

} // namespace portal
