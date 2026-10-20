#include "portal/landmark_flow.hpp"

#include <opencv2/video/tracking.hpp>

#include <cmath>
#include <stdexcept>

namespace portal {

namespace {
bool inside(double x,double y,const cv::Mat& image,double margin=0) {
    return x>=margin&&y>=margin&&x<=image.cols-1-margin&&y<=image.rows-1-margin;
}
} // namespace

int FlowFace::visibleCount() const {
    int n=0;
    for(bool v:visible) n+=v?1:0;
    return n;
}

LandmarkFlow::LandmarkFlow(int detectInterval,double maxForwardBackwardPx,int windowPx,int maxFlowFrames)
    :interval_(detectInterval),window_(windowPx),maxFlowFrames_(maxFlowFrames),maxFb_(maxForwardBackwardPx) {
    if(detectInterval<1||detectInterval>30) throw std::invalid_argument("detect interval must be 1..30");
    if(!std::isfinite(maxForwardBackwardPx)||maxForwardBackwardPx<=0) throw std::invalid_argument("forward-backward limit must be positive");
    if(windowPx<5||windowPx>101) throw std::invalid_argument("flow window must be 5..101 px");
    if(maxFlowFrames<1||maxFlowFrames>300) throw std::invalid_argument("flow frames without detection must be 1..300");
}

bool LandmarkFlow::detectNext() const {
    return interval_==1||forceDetect_||faces_.empty()||sinceDetection_+1>=interval_;
}

const std::vector<FlowFace>& LandmarkFlow::seed(const cv::Mat& gray,std::vector<FlowFace> detected) {
    if(gray.type()!=CV_8UC1) throw std::invalid_argument("landmark flow needs an 8-bit grey frame");
    previous_=gray.clone();
    faces_.clear();
    for(auto& f:detected) {
        f.tracked=false;
        for(size_t i=0;i<5;i++) f.visible[i]=f.visible[i]&&inside(f.landmarksPx[i][0],f.landmarksPx[i][1],gray);
        if(f.visibleCount()>=3) faces_.push_back(f);
    }
    sinceDetection_=0;
    forceDetect_=false;
    return faces_;
}

std::vector<FlowFace> LandmarkFlow::track(const cv::Mat& gray,bool afterDetectionMiss) {
    if(gray.type()!=CV_8UC1) throw std::invalid_argument("landmark flow needs an 8-bit grey frame");
    std::vector<FlowFace> out;
    if(afterDetectionMiss&&!faces_.empty()) ++misses_;
    if(previous_.empty()||faces_.empty()||previous_.size()!=gray.size()||sinceDetection_+1>maxFlowFrames_) {
        // Nothing to follow, or followed too long without the detector confirming it.
        lost_+=faces_.size();
        faces_.clear();
        forceDetect_=true;
        previous_=gray.clone();
        return out;
    }
    const cv::Size window(window_,window_);
    const cv::TermCriteria criteria(cv::TermCriteria::COUNT|cv::TermCriteria::EPS,30,0.01);
    for(const auto& face:faces_) {
        std::vector<cv::Point2f> from,to,back;
        std::vector<int> index;
        for(size_t i=0;i<5;i++)
            if(face.visible[i]) {
                from.emplace_back(float(face.landmarksPx[i][0]),float(face.landmarksPx[i][1]));
                index.push_back(int(i));
            }
        std::vector<uchar> status,statusBack;
        std::vector<float> err,errBack;
        cv::calcOpticalFlowPyrLK(previous_,gray,from,to,status,err,window,3,criteria);
        cv::calcOpticalFlowPyrLK(gray,previous_,to,back,statusBack,errBack,window,3,criteria);
        FlowFace moved=face;
        double dx=0,dy=0;
        int kept=0;
        for(size_t k=0;k<from.size();k++) {
            const size_t i=size_t(index[k]);
            // Within half a window of the border the flow window leaves the image: such a point is about
            // to leave and its position is no longer reliable, so it counts as not seen.
            const bool ok=status[k]&&statusBack[k]&&cv::norm(back[k]-from[k])<=maxFb_&&inside(to[k].x,to[k].y,gray,window_/2);
            if(!ok) {moved.visible[i]=false;continue;}
            moved.landmarksPx[i]={to[k].x,to[k].y};
            dx+=to[k].x-from[k].x;dy+=to[k].y-from[k].y;
            ++kept;
        }
        if(kept<3) {++lost_;continue;}
        moved.rectanglePx[0]+=dx/kept;moved.rectanglePx[1]+=dy/kept;
        moved.tracked=true;
        out.push_back(moved);
    }
    // A lost face, or a detector that found nothing: look again on the next frame.
    if(out.size()<faces_.size()||afterDetectionMiss) forceDetect_=true;
    faces_=out;
    previous_=gray.clone();
    ++sinceDetection_;
    if(!out.empty()) ++tracked_;
    return out;
}

void LandmarkFlow::reset() {
    previous_.release();
    faces_.clear();
    sinceDetection_=0;
    forceDetect_=true;
}

} // namespace portal
