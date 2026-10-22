#include "portal/face_landmarker.hpp"
#include "portal/tracking.hpp"
#include "detector_input.hpp"

#include <opencv2/imgproc.hpp>

#include <cmath>
#include <stdexcept>

namespace portal {

FaceLandmarker::FaceLandmarker(cv::Ptr<cv::FaceDetectorYN> detector, int width, int height, int detectorWidth, int detectInterval, double fusion)
    : detector_(std::move(detector)), width_(width), height_(height), detectorWidth_(detectorWidth), fusion_(fusion), flow_(detectInterval) {
    if (!(fusion >= 0 && fusion <= 0.9)) throw std::invalid_argument("landmark fusion must be 0..0.9");
}
FaceLandmarker::~FaceLandmarker() = default;

std::vector<FlowFace> FaceLandmarker::process(const cv::Mat& bgr, bool& detected) {
    cv::Mat gray;
    cv::cvtColor(bgr, gray, cv::COLOR_BGR2GRAY);
    if (!flow_.detectNext()) {
        auto followed = flow_.track(gray);
        if (!followed.empty()) {
            detected = false;
            return followed;
        }
    }
    const bool following = flow_.hasFaces();
    // Landmark fusion: where the flow carries the previous points to in this frame (before the
    // detector's points replace them).
    std::vector<FlowFace> carried;
    if (fusion_ > 0 && following) carried = flow_.track(gray);
    detected = true;
    const tracking_detail::DetectorInput input(width_, height_, detectorWidth_);
    cv::Mat faces;
    detector_->detect(input.prepare(bgr), faces);
    std::vector<FlowFace> found;
    for (int row = 0; row < faces.rows; row++) {
        const float* values = faces.ptr<float>(row);
        EyeCandidate candidate;
        for (int i = 0; i < 4; i++) candidate.rectanglePx[i] = values[i];
        for (int i = 0; i < 5; i++) candidate.landmarksPx[i] = {values[4 + i * 2], values[5 + i * 2]};
        input.restore(candidate); // PnP and association keep the frame's pixel coordinates / K
        FlowFace face;
        face.confidence = values[14];
        face.rectanglePx = candidate.rectanglePx;
        face.landmarksPx = candidate.landmarksPx;
        found.push_back(face);
    }
    if (fusion_ > 0 && !carried.empty())
        for (auto& face : found) {
            const double cx = face.rectanglePx[0] + face.rectanglePx[2] / 2, cy = face.rectanglePx[1] + face.rectanglePx[3] / 2;
            const FlowFace* match = nullptr;
            double best = face.rectanglePx[2] / 2;
            for (const auto& c : carried) {
                const double d = std::hypot(c.rectanglePx[0] + c.rectanglePx[2] / 2 - cx, c.rectanglePx[1] + c.rectanglePx[3] / 2 - cy);
                if (d < best) {
                    best = d;
                    match = &c;
                }
            }
            if (!match) continue;
            const double limit = 0.15 * face.rectanglePx[2];
            for (size_t i = 0; i < 5; ++i) {
                if (!match->visible[i]) continue;
                const auto& a = face.landmarksPx[i];
                const auto& b = match->landmarksPx[i];
                if (std::hypot(a[0] - b[0], a[1] - b[1]) > limit) continue;
                face.landmarksPx[i] = {(1 - fusion_) * a[0] + fusion_ * b[0], (1 - fusion_) * a[1] + fusion_ * b[1]};
            }
        }
    if (found.empty() && following && carried.empty()) {
        // SPEC 10.5: the detector misses a face cut by the image edge; keep following its points.
        auto followed = flow_.track(gray, true);
        if (!followed.empty()) {
            detected = false;
            return followed;
        }
    }
    if (found.empty() && !carried.empty()) {
        detected = false;
        return carried; // the detector missed the face the flow still follows (SPEC 10.5)
    }
    return flow_.seed(gray, found);
}

} // namespace portal
