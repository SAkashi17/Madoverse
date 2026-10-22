#include "portal/hand_tracker.hpp"

#include <opencv2/core/version.hpp>
#include <opencv2/imgproc.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <stdexcept>

namespace portal {
namespace {
constexpr int kPalmInput = 192, kHandInput = 224, kAnchors = 2016;

cv::dnn::Net readTflite(const std::string& path) {
#if CV_VERSION_MAJOR > 4
    // The classic engine: OpenCV 5's new graph engine does not expose every output by name.
    cv::dnn::Net net = cv::dnn::readNetFromTFLite(cv::String(path), cv::dnn::ENGINE_CLASSIC);
#elif CV_VERSION_MAJOR == 4 && CV_VERSION_MINOR >= 8
    cv::dnn::Net net = cv::dnn::readNetFromTFLite(path);
#else
    (void)path;
    cv::dnn::Net net;
    throw std::runtime_error("the hand models (TFLite) need OpenCV 4.8 or newer; this build has " CV_VERSION);
#endif
    if (net.empty()) throw std::runtime_error("cannot read the hand model " + path);
    return net;
}

double sigmoid(double x) { return 1 / (1 + std::exp(-std::clamp(x, -100.0, 100.0))); }

// The crop's pixel (x, y) -> the frame: centre + R(angle) * (size / n) * ((x, y) - n / 2).
cv::Matx23d cropToFrame(const cv::Point2f& centre, float size, float angle, int n) {
    const double k = size / n, a = std::cos(angle) * k, b = std::sin(angle) * k;
    return {a, -b, centre.x - (a - b) * n / 2, b, a, centre.y - (a + b) * n / 2};
}
cv::Point2f apply(const cv::Matx23d& m, double x, double y) {
    return {float(m(0, 0) * x + m(0, 1) * y + m(0, 2)), float(m(1, 0) * x + m(1, 1) * y + m(1, 2))};
}
// The angle that turns the vector from -> to (image coordinates, y down) to point up in the crop.
float upAngle(const cv::Point2f& from, const cv::Point2f& to) { return float(std::atan2(to.x - from.x, -(to.y - from.y))); }
} // namespace

HandTracker::HandTracker(const std::string& detectorPath, const std::string& landmarksPath, int maxHands)
    : detector_(readTflite(detectorPath)), landmarker_(readTflite(landmarksPath)), maxHands_(std::max(1, maxHands)) {
    // MediaPipe's palm detection anchors (192 x 192): strides 8 (2 per cell) and 16 (6 per cell, three
    // layers merged), centred in their cells, fixed size.
    for (const auto& [stride, perCell] : {std::pair<int, int>{8, 2}, std::pair<int, int>{16, 6}}) {
        const int cells = kPalmInput / stride;
        for (int y = 0; y < cells; ++y)
            for (int x = 0; x < cells; ++x)
                for (int k = 0; k < perCell; ++k) anchors_.emplace_back((x + 0.5f) / cells, (y + 0.5f) / cells);
    }
    if (int(anchors_.size()) != kAnchors) throw std::logic_error("palm anchors");
}

std::vector<HandTracker::Roi> HandTracker::detectPalms(const cv::Mat& bgr) {
    // Letterbox into the square input (the whole frame, its aspect kept, zero borders).
    const double scale = double(kPalmInput) / std::max(bgr.cols, bgr.rows);
    const int w = int(std::lround(bgr.cols * scale)), h = int(std::lround(bgr.rows * scale));
    const int padX = (kPalmInput - w) / 2, padY = (kPalmInput - h) / 2;
    cv::Mat input(kPalmInput, kPalmInput, CV_8UC3, cv::Scalar(0, 0, 0)), small;
    cv::resize(bgr, small, cv::Size(w, h), 0, 0, cv::INTER_AREA);
    small.copyTo(input(cv::Rect(padX, padY, w, h)));
    detector_.setInput(cv::dnn::blobFromImage(input, 1.0 / 255.0, cv::Size(), cv::Scalar(), true, false));
    std::vector<cv::Mat> out;
    detector_.forward(out, std::vector<std::string>{"Identity", "Identity_1"});
    if (out.size() != 2 || out[0].total() != size_t(kAnchors) * 18 || out[1].total() != size_t(kAnchors)) throw std::runtime_error("unexpected palm detector outputs");
    const float* boxes = out[0].ptr<float>();
    const float* scores = out[1].ptr<float>();
    struct Candidate {
        double score;
        cv::Rect2d box; // frame pixels
        cv::Point2f wrist, middle;
    };
    auto toFrame = [&](double nx, double ny) { return cv::Point2f(float((nx * kPalmInput - padX) / scale), float((ny * kPalmInput - padY) / scale)); };
    std::vector<Candidate> candidates;
    bestPalm_ = 0;
    for (int i = 0; i < kAnchors; ++i) {
        const double s = sigmoid(scores[i]);
        bestPalm_ = std::max(bestPalm_, s);
        if (s < 0.5) continue;
        const float* r = boxes + size_t(i) * 18;
        const double cx = r[0] / kPalmInput + anchors_[size_t(i)].x, cy = r[1] / kPalmInput + anchors_[size_t(i)].y;
        const double bw = r[2] / kPalmInput, bh = r[3] / kPalmInput;
        const cv::Point2f c = toFrame(cx, cy);
        const double pw = bw * kPalmInput / scale, ph = bh * kPalmInput / scale;
        candidates.push_back({s, cv::Rect2d(c.x - pw / 2, c.y - ph / 2, pw, ph),
                              toFrame(r[4] / kPalmInput + anchors_[size_t(i)].x, r[5] / kPalmInput + anchors_[size_t(i)].y),
                              toFrame(r[8] / kPalmInput + anchors_[size_t(i)].x, r[9] / kPalmInput + anchors_[size_t(i)].y)});
    }
    std::sort(candidates.begin(), candidates.end(), [](const Candidate& a, const Candidate& b) { return a.score > b.score; });
    // Weighted non-maximum suppression (IoU 0.3), then the hand's square crop: turned so the wrist ->
    // middle finger points up, 2.6 times the palm, shifted half a palm towards the fingers.
    std::vector<Roi> rois;
    std::vector<bool> used(candidates.size(), false);
    for (size_t i = 0; i < candidates.size() && int(rois.size()) < maxHands_; ++i) {
        if (used[i]) continue;
        double total = 0;
        cv::Point2d centre, wrist, middle;
        double size = 0;
        for (size_t j = i; j < candidates.size(); ++j) {
            if (used[j]) continue;
            const cv::Rect2d inter = candidates[i].box & candidates[j].box;
            const double iou = inter.area() / (candidates[i].box.area() + candidates[j].box.area() - inter.area());
            if (j != i && iou < 0.3) continue;
            used[j] = true;
            const double s = candidates[j].score;
            total += s;
            centre += cv::Point2d(candidates[j].box.x + candidates[j].box.width / 2, candidates[j].box.y + candidates[j].box.height / 2) * s;
            wrist += cv::Point2d(candidates[j].wrist) * s;
            middle += cv::Point2d(candidates[j].middle) * s;
            size += std::max(candidates[j].box.width, candidates[j].box.height) * s;
        }
        centre /= total, wrist /= total, middle /= total, size /= total;
        Roi roi;
        roi.angle = upAngle(wrist, middle);
        const double shift = -0.5 * size; // along the crop's y (towards the fingers)
        roi.centre = cv::Point2f(float(centre.x - shift * std::sin(roi.angle)), float(centre.y + shift * std::cos(roi.angle)));
        roi.size = float(2.6 * size);
        rois.push_back(roi);
    }
    return rois;
}

bool HandTracker::landmarks(const cv::Mat& bgr, const Roi& roi, TrackedHand& out, Roi& next) {
    if (!(roi.size > 16)) return false;
    const cv::Matx23d toFrame = cropToFrame(roi.centre, roi.size, roi.angle, kHandInput);
    cv::Mat crop;
    cv::warpAffine(bgr, crop, cv::Mat(toFrame), cv::Size(kHandInput, kHandInput), cv::INTER_LINEAR | cv::WARP_INVERSE_MAP, cv::BORDER_CONSTANT);
    landmarker_.setInput(cv::dnn::blobFromImage(crop, 1.0 / 255.0, cv::Size(), cv::Scalar(), true, false));
    std::vector<cv::Mat> o;
    // Identity: 21 x (x, y, z) in crop pixels; Identity_1: the hand's presence; Identity_2: right-handedness;
    // Identity_3: 21 x (x, y, z) in metres around the hand.
    landmarker_.forward(o, std::vector<std::string>{"Identity", "Identity_1", "Identity_2", "Identity_3"});
    if (o.size() != 4 || o[0].total() != 63 || o[3].total() != 63) throw std::runtime_error("unexpected hand landmark outputs");
    out.presence = o[1].ptr<float>()[0];
    out.rightHanded = o[2].ptr<float>()[0];
    if (out.presence < 0.5) return false;
    const float* p = o[0].ptr<float>();
    const float* m = o[3].ptr<float>();
    for (int i = 0; i < 21; ++i) {
        out.imagePx[size_t(i)] = apply(toFrame, p[3 * i], p[3 * i + 1]);
        out.metres[size_t(i)] = cv::Point3f(m[3 * i], m[3 * i + 1], m[3 * i + 2]);
    }
    // The next crop (MediaPipe's hand landmarks -> ROI): the palm and finger bases, turned so the
    // wrist -> middle finger base points up, twice their extent, a tenth towards the fingers.
    next.angle = upAngle(out.imagePx[0], out.imagePx[9]);
    const float c = std::cos(-next.angle), s = std::sin(-next.angle);
    float lo[2] = {1e9f, 1e9f}, hi[2] = {-1e9f, -1e9f};
    for (int i : {0, 1, 2, 3, 5, 6, 9, 10, 13, 14, 17, 18}) {
        const cv::Point2f& q = out.imagePx[size_t(i)];
        const float u = c * q.x - s * q.y, v = s * q.x + c * q.y;
        lo[0] = std::min(lo[0], u), hi[0] = std::max(hi[0], u), lo[1] = std::min(lo[1], v), hi[1] = std::max(hi[1], v);
    }
    const float size = std::max(hi[0] - lo[0], hi[1] - lo[1]);
    const float u = (lo[0] + hi[0]) / 2, v = (lo[1] + hi[1]) / 2 - 0.1f * (hi[1] - lo[1]);
    next.centre = {std::cos(next.angle) * u - std::sin(next.angle) * v, std::sin(next.angle) * u + std::cos(next.angle) * v};
    next.size = 2.0f * size;
    return true;
}

std::vector<TrackedHand> HandTracker::process(const cv::Mat& bgr) {
    const auto started = std::chrono::steady_clock::now();
    std::vector<TrackedHand> hands;
    std::vector<Roi> next;
    std::vector<Roi> rois = rois_;
    std::vector<bool> fromTracking(rois.size(), true);
    if (int(rois.size()) < maxHands_) {
        for (const Roi& r : detectPalms(bgr)) {
            bool duplicate = false; // a palm already followed
            for (const Roi& t : rois_)
                if (cv::norm(t.centre - r.centre) < 0.5 * std::max(t.size, r.size)) duplicate = true;
            if (!duplicate && int(rois.size()) < maxHands_) {
                rois.push_back(r);
                fromTracking.push_back(false);
            }
        }
    }
    for (size_t i = 0; i < rois.size(); ++i) {
        TrackedHand hand;
        Roi n;
        if (!landmarks(bgr, rois[i], hand, n)) continue;
        hand.tracked = fromTracking[i];
        hands.push_back(hand);
        next.push_back(n);
    }
    rois_ = next;
    lastMs_ = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count();
    return hands;
}

} // namespace portal
