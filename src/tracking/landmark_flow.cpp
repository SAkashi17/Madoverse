#include "portal/landmark_flow.hpp"

#include <opencv2/video/tracking.hpp>

#include <cmath>
#include <stdexcept>

namespace portal {

LandmarkFlow::LandmarkFlow(int detectInterval,double maxForwardBackwardPx,int windowPx)
    :interval_(detectInterval),window_(windowPx),maxFb_(maxForwardBackwardPx) {
    if(detectInterval<1||detectInterval>30) throw std::invalid_argument("detect interval must be 1..30");
    if(!std::isfinite(maxForwardBackwardPx)||maxForwardBackwardPx<=0) throw std::invalid_argument("forward-backward limit must be positive");
    if(windowPx<5||windowPx>101) throw std::invalid_argument("flow window must be 5..101 px");
}

bool LandmarkFlow::detectNext() const {
    return interval_==1||forceDetect_||faces_.empty()||sinceDetection_+1>=interval_;
}

void LandmarkFlow::seed(const cv::Mat& gray,std::vector<FlowFace> detected) {
    if(gray.type()!=CV_8UC1) throw std::invalid_argument("landmark flow needs an 8-bit grey frame");
    previous_=gray.clone();
    for(auto& f:detected) f.tracked=false;
    faces_=std::move(detected);
    sinceDetection_=0;
    forceDetect_=false;
}

std::vector<FlowFace> LandmarkFlow::track(const cv::Mat& gray) {
    if(gray.type()!=CV_8UC1) throw std::invalid_argument("landmark flow needs an 8-bit grey frame");
    std::vector<FlowFace> out;
    if(previous_.empty()||faces_.empty()||previous_.size()!=gray.size()) {
        forceDetect_=true;
        previous_=gray.clone();
        return out;
    }
    const cv::Size window(window_,window_);
    const cv::TermCriteria criteria(cv::TermCriteria::COUNT|cv::TermCriteria::EPS,30,0.01);
    for(const auto& face:faces_) {
        std::vector<cv::Point2f> from,to,back;
        for(const auto& p:face.landmarksPx) from.emplace_back(float(p[0]),float(p[1]));
        std::vector<uchar> status,statusBack;
        std::vector<float> err,errBack;
        cv::calcOpticalFlowPyrLK(previous_,gray,from,to,status,err,window,3,criteria);
        cv::calcOpticalFlowPyrLK(gray,previous_,to,back,statusBack,errBack,window,3,criteria);
        bool ok=true;
        for(size_t i=0;i<from.size()&&ok;i++)
            ok=status[i]&&statusBack[i]&&cv::norm(back[i]-from[i])<=maxFb_&&
               to[i].x>=0&&to[i].y>=0&&to[i].x<=gray.cols-1&&to[i].y<=gray.rows-1;
        if(!ok) {++lost_;continue;}
        FlowFace moved=face;
        double dx=0,dy=0;
        for(size_t i=0;i<5;i++) {
            moved.landmarksPx[i]={to[i].x,to[i].y};
            dx+=to[i].x-from[i].x;dy+=to[i].y-from[i].y;
        }
        moved.rectanglePx[0]+=dx/5;moved.rectanglePx[1]+=dy/5;
        moved.tracked=true;
        out.push_back(moved);
    }
    if(out.size()<faces_.size()) forceDetect_=true; // a lost face: look again on the next frame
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
