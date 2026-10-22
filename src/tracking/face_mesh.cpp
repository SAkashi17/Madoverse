#include "portal/face_mesh.hpp"

#include <opencv2/core/version.hpp>
#include <opencv2/imgproc.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <stdexcept>

namespace portal {
namespace {
constexpr int kInput = 256;
// Mesh indices (the person's right eye is on the image's left).
constexpr int kRightEyeOuter = 33, kRightEyeInner = 133, kLeftEyeInner = 362, kLeftEyeOuter = 263;
constexpr int kNoseTip = 1, kRightMouth = 61, kLeftMouth = 291;

cv::Point2f mid(const cv::Point2f& a, const cv::Point2f& b) { return (a + b) * 0.5f; }
} // namespace

FaceMesh::FaceMesh(const std::string& tflitePath) {
#if CV_VERSION_MAJOR > 4 || (CV_VERSION_MAJOR == 4 && CV_VERSION_MINOR >= 8)
#if CV_VERSION_MAJOR > 4
    // The classic engine: OpenCV 5's new graph engine exposes only the face probability output.
    net_ = cv::dnn::readNetFromTFLite(cv::String(tflitePath), cv::dnn::ENGINE_CLASSIC);
#else
    net_ = cv::dnn::readNetFromTFLite(tflitePath);
#endif
    if (net_.empty()) throw std::runtime_error("cannot read the face mesh model: " + tflitePath);
#else
    (void)tflitePath;
    throw std::runtime_error("the face mesh (TFLite) needs OpenCV 4.8 or newer; this build has " CV_VERSION);
#endif
}

bool FaceMesh::refine(const cv::Mat& bgr, FlowFace& face, double minPresence) {
    const auto started = std::chrono::steady_clock::now();
    const cv::Point2f boxCentre(float(face.rectanglePx[0] + face.rectanglePx[2] / 2), float(face.rectanglePx[1] + face.rectanglePx[3] / 2));
    Roi roi;
    const cv::Point2f lastCentre = haveLast_ ? mid(mid(last_[kRightEyeOuter], last_[kRightEyeInner]), mid(last_[kLeftEyeInner], last_[kLeftEyeOuter]))
                                             : cv::Point2f();
    if (haveLast_ && cv::norm(lastCentre - boxCentre) < 0.5 * face.rectanglePx[2]) {
        // Tracking mode: the previous mesh, in the frame turned so its eye corners are level.
        roi.angle = std::atan2(last_[kLeftEyeOuter].y - last_[kRightEyeOuter].y, last_[kLeftEyeOuter].x - last_[kRightEyeOuter].x);
        const float c = std::cos(-roi.angle), s = std::sin(-roi.angle);
        float lo[2] = {1e9f, 1e9f}, hi[2] = {-1e9f, -1e9f};
        for (const auto& p : last_) {
            const float u = c * p.x - s * p.y, v = s * p.x + c * p.y;
            lo[0] = std::min(lo[0], u), hi[0] = std::max(hi[0], u), lo[1] = std::min(lo[1], v), hi[1] = std::max(hi[1], v);
        }
        const float u = (lo[0] + hi[0]) / 2, v = (lo[1] + hi[1]) / 2;
        roi.centre = {std::cos(roi.angle) * u - std::sin(roi.angle) * v, std::sin(roi.angle) * u + std::cos(roi.angle) * v};
        roi.size = 1.5f * std::max(hi[0] - lo[0], hi[1] - lo[1]);
    } else {
        // From the detector: its box, turned by its eyes.
        const auto& r = face.landmarksPx[0];
        const auto& l = face.landmarksPx[1];
        roi.angle = float(std::atan2(l[1] - r[1], l[0] - r[0]));
        roi.centre = boxCentre;
        roi.size = 1.5f * float(std::max(face.rectanglePx[2], face.rectanglePx[3]));
    }
    if (!(roi.size > 8)) return false;
    // Crop pixel (x, y) -> frame: centre + R(angle) * (size / 256) * ((x, y) - 128).
    const double k = roi.size / kInput, a = std::cos(roi.angle) * k, b = std::sin(roi.angle) * k;
    const cv::Matx23d toFrame(a, -b, roi.centre.x - (a - b) * kInput / 2, b, a, roi.centre.y - (a + b) * kInput / 2);
    cv::Mat crop;
    cv::warpAffine(bgr, crop, cv::Mat(toFrame), cv::Size(kInput, kInput), cv::INTER_LINEAR | cv::WARP_INVERSE_MAP, cv::BORDER_CONSTANT);
    net_.setInput(cv::dnn::blobFromImage(crop, 1.0 / 255.0, cv::Size(), cv::Scalar(), true, false));
    std::vector<cv::Mat> out;
    // Identity: 478 x (x, y, z) in crop pixels; Identity_1: the face flag's logit (OpenCV reports a
    // larger shape; its first value is the flag); Identity_2 is a blendshape (tongue out), unused.
    net_.forward(out, std::vector<std::string>{"Identity", "Identity_1"});
    lastMs_ = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count();
    if (out.size() != 2 || out[0].total() != size_t(kPoints) * 3 || out[1].total() < 1) throw std::runtime_error("unexpected face mesh outputs");
    presence_ = 1 / (1 + std::exp(-double(out[1].ptr<float>()[0])));
    if (!(presence_ >= minPresence)) {
        haveLast_ = false;
        return false;
    }
    const float* xyz = out[0].ptr<float>();
    for (int i = 0; i < kPoints; ++i) {
        const double x = xyz[3 * i], y = xyz[3 * i + 1];
        last_[size_t(i)] = cv::Point2f(float(toFrame(0, 0) * x + toFrame(0, 1) * y + toFrame(0, 2)),
                                       float(toFrame(1, 0) * x + toFrame(1, 1) * y + toFrame(1, 2)));
    }
    haveLast_ = true;
    const cv::Point2f five[5] = {mid(last_[kRightEyeOuter], last_[kRightEyeInner]), mid(last_[kLeftEyeInner], last_[kLeftEyeOuter]),
                                 last_[kNoseTip], last_[kRightMouth], last_[kLeftMouth]};
    for (int i = 0; i < 5; ++i) {
        face.landmarksPx[size_t(i)] = {five[i].x, five[i].y};
        face.visible[size_t(i)] = five[i].x >= 0 && five[i].y >= 0 && five[i].x < float(bgr.cols) && five[i].y < float(bgr.rows);
    }
    float lo[2] = {1e9f, 1e9f}, hi[2] = {-1e9f, -1e9f};
    for (const auto& p : last_) lo[0] = std::min(lo[0], p.x), hi[0] = std::max(hi[0], p.x), lo[1] = std::min(lo[1], p.y), hi[1] = std::max(hi[1], p.y);
    face.rectanglePx = {lo[0], lo[1], hi[0] - lo[0], hi[1] - lo[1]};
    return true;
}

} // namespace portal
