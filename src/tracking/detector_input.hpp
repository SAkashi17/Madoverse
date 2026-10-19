#pragma once
#include "portal/tracking.hpp"
#include <opencv2/imgproc.hpp>
#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace portal::tracking_detail {
struct DetectorInput {
    cv::Size source,size;
    DetectorInput(int width,int height,int requestedWidth):source(width,height) {
        if(width<1||height<1||requestedWidth<0||requestedWidth>8192||(requestedWidth>0&&requestedWidth<64))
            throw std::invalid_argument("detector width must be 0 or 64..8192; source dimensions must be positive");
        const int w=requestedWidth==0?width:std::min(width,requestedWidth);
        size={w,std::max(1,int(std::lround(double(height)*w/width)))};
    }
    cv::Mat prepare(const cv::Mat& frame) const {
        if(frame.size()!=source) throw std::runtime_error("detector source dimensions changed");
        if(size==source) return frame;
        cv::Mat resized;cv::resize(frame,resized,size,0,0,cv::INTER_AREA);return resized;
    }
    void restore(EyeCandidate& candidate) const {
        const double sx=double(source.width)/size.width,sy=double(source.height)/size.height;
        // Rectangles denote edges; landmark locations use OpenCV's pixel-centre resize mapping.
        candidate.rectanglePx[0]*=sx;candidate.rectanglePx[2]*=sx;
        candidate.rectanglePx[1]*=sy;candidate.rectanglePx[3]*=sy;
        for(auto& p:candidate.landmarksPx) {p[0]=(p[0]+.5)*sx-.5;p[1]=(p[1]+.5)*sy-.5;}
    }
};
}
