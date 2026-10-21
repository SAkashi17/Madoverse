#include "madoverse/segmentation.hpp"

#include "madoverse/pack.hpp"

#include <opencv2/dnn.hpp>
#include <opencv2/imgproc.hpp>

#include <algorithm>
#include <cmath>
#include <map>
#include <stdexcept>

namespace madoverse {

const char* const kSegmentationModelSha256 = "6e6129146d25fae381bec06f8d66a68a971fb6d0a0f6efc13cbcc5aae468427d";

namespace {
constexpr double kPi = 3.14159265358979323846;
constexpr int kClasses = 150;
} // namespace

const char* toString(SceneElement e) {
    static const char* names[kSceneElements] = {"sky", "sea", "lake", "river", "waterfall", "trees", "plants", "fire", "town", "mountain", "beach", "movers"};
    const int i = int(e);
    if (i < 0 || i >= kSceneElements) throw std::invalid_argument("unknown scene element");
    return names[i];
}

const std::vector<int>& elementClasses(SceneElement e) {
    // object150_info.csv lists them 1-based: sky 3; sea 27; water 22, swimming pool 110, lake 129;
    // river 61; waterfall 114; tree 5, palm 73; grass 10, plant 18, flower 67; fireplace 50;
    // building 2, road 7, sidewalk 12, house 26, skyscraper 49, path 53, tower 85; mountain 17,
    // hill 69; sand 47; person 13, car 21, boat 77, bus 81, truck 84, airplane 91, van 103, ship 104,
    // minibike 117, animal 127, bicycle 128.
    static const std::array<std::vector<int>, kSceneElements> classes{
        std::vector<int>{2},          std::vector<int>{26},  std::vector<int>{21, 109, 128}, std::vector<int>{60},
        std::vector<int>{113},        std::vector<int>{4, 72}, std::vector<int>{9, 17, 66},  std::vector<int>{49},
        std::vector<int>{1, 6, 11, 25, 48, 52, 84}, std::vector<int>{16, 68}, std::vector<int>{46},
        std::vector<int>{12, 20, 76, 80, 83, 90, 102, 103, 116, 126, 127}};
    return classes[size_t(e)];
}

bool isWater(SceneElement e) { return e == SceneElement::sea || e == SceneElement::lake || e == SceneElement::river || e == SceneElement::waterfall; }
bool isFoliage(SceneElement e) { return e == SceneElement::trees || e == SceneElement::plants; }

struct SegmentationModel::Impl {
    cv::dnn::Net net;
};

SegmentationModel::SegmentationModel(const std::string& onnxPath) : impl_(std::make_unique<Impl>()) {
    if (sha256File(onnxPath) != kSegmentationModelSha256)
        throw std::runtime_error("segmentation model " + onnxPath + " is not the verified conversion (scripts/fetch-segmentation-model.sh)");
    impl_->net = cv::dnn::readNetFromONNX(onnxPath);
    impl_->net.setPreferableBackend(cv::dnn::DNN_BACKEND_OPENCV);
    impl_->net.setPreferableTarget(cv::dnn::DNN_TARGET_CPU);
}

SegmentationModel::~SegmentationModel() = default;

std::vector<cv::Mat> SegmentationModel::classProbabilities(const cv::Mat& bgr) {
    if (bgr.empty() || bgr.type() != CV_8UC3) throw std::invalid_argument("segmentation needs an 8-bit BGR image");
    // Short side 384, both sides multiples of 8 (output stride 8); RGB, ImageNet mean and std.
    const double s = 384.0 / std::min(bgr.cols, bgr.rows);
    const int w = std::max(8, int(std::lround(bgr.cols * s / 8)) * 8), h = std::max(8, int(std::lround(bgr.rows * s / 8)) * 8);
    cv::Mat small, rgb;
    cv::resize(bgr, small, {w, h}, 0, 0, cv::INTER_AREA);
    cv::cvtColor(small, rgb, cv::COLOR_BGR2RGB);
    rgb.convertTo(rgb, CV_32F, 1 / 255.0);
    const float mean[3] = {0.485f, 0.456f, 0.406f}, std[3] = {0.229f, 0.224f, 0.225f};
    std::vector<cv::Mat> ch;
    cv::split(rgb, ch);
    for (int k = 0; k < 3; ++k) ch[size_t(k)] = (ch[size_t(k)] - mean[k]) / std[k];
    cv::merge(ch, rgb);
    impl_->net.setInput(cv::dnn::blobFromImage(rgb));
    const cv::Mat logits = impl_->net.forward();
    if (logits.dims != 4 || logits.size[1] != kClasses) throw std::runtime_error("unexpected segmentation output");
    const int H = logits.size[2], W = logits.size[3];
    // Softmax over the classes per output cell.
    std::vector<cv::Mat> out(kClasses);
    for (int c = 0; c < kClasses; ++c) out[size_t(c)] = cv::Mat(H, W, CV_32F, const_cast<float*>(logits.ptr<float>(0, c))).clone();
    cv::Mat maxLogit = out[0].clone();
    for (int c = 1; c < kClasses; ++c) maxLogit = cv::max(maxLogit, out[size_t(c)]);
    cv::Mat sum = cv::Mat::zeros(H, W, CV_32F);
    for (auto& m : out) {
        cv::exp(m - maxLogit, m);
        sum += m;
    }
    for (auto& m : out) m /= sum;
    return out;
}

ElementMaps SegmentationModel::segment(const cv::Mat& bgr) {
    const std::vector<cv::Mat> p = classProbabilities(bgr);
    ElementMaps maps;
    for (int e = 0; e < kSceneElements; ++e) {
        cv::Mat sum = cv::Mat::zeros(p[0].size(), CV_32F);
        for (int c : elementClasses(SceneElement(e))) sum += p[size_t(c)];
        cv::resize(sum, maps.probability[size_t(e)], bgr.size(), 0, 0, cv::INTER_LINEAR);
        cv::min(maps.probability[size_t(e)], 1.0, maps.probability[size_t(e)]);
    }
    return maps;
}

ElementMaps SegmentationModel::segmentEquirect(const cv::Mat& bgr, int outWidth, int outHeight) {
    if (std::abs(bgr.cols - 2 * bgr.rows) > 1) throw std::invalid_argument("a 360x180 image must be 2:1");
    struct Tile {
        double yaw, pitch;
        ElementMaps maps;
    };
    std::vector<Tile> tiles;
    for (int k = 0; k < 8; ++k) tiles.push_back({k * kPi / 4, 0, {}});
    tiles.push_back({0, kPi / 2, {}});
    tiles.push_back({0, -kPi / 2, {}});
    const int T = 384;
    const double f = T / 2.0; // 90-degree field of view
    auto axes = [](double yaw, double pitch) {
        // Forward, right, up of a view turned by yaw (right of -Z) and pitch (up).
        const cv::Vec3d fwd(std::cos(pitch) * std::sin(yaw), std::sin(pitch), -std::cos(pitch) * std::cos(yaw));
        cv::Vec3d right(std::cos(yaw), 0, std::sin(yaw));
        if (std::abs(pitch) > 1.5) right = cv::Vec3d(1, 0, 0);
        const cv::Vec3d up = right.cross(fwd);
        return std::array<cv::Vec3d, 3>{fwd, right, up};
    };
    for (auto& t : tiles) {
        const auto [fwd, right, up] = axes(t.yaw, t.pitch);
        cv::Mat mapX(T, T, CV_32F), mapY(T, T, CV_32F);
        for (int y = 0; y < T; ++y)
            for (int x = 0; x < T; ++x) {
                const cv::Vec3d d = cv::normalize(fwd + right * ((x + 0.5 - f) / f) + up * ((f - y - 0.5) / f));
                const double lon = std::atan2(d[0], -d[2]), lat = std::asin(std::clamp(d[1], -1.0, 1.0));
                mapX.at<float>(y, x) = float((lon / (2 * kPi) + 0.5) * bgr.cols - 0.5);
                mapY.at<float>(y, x) = float((0.5 - lat / kPi) * bgr.rows - 0.5);
            }
        cv::Mat view;
        cv::remap(bgr, view, mapX, mapY, cv::INTER_LINEAR, cv::BORDER_WRAP);
        t.maps = segment(view);
    }
    // Every output pixel takes the tile whose axis is nearest its direction: one lookup map per tile.
    std::vector<cv::Mat> mapsX(tiles.size()), mapsY(tiles.size()), owner(tiles.size());
    for (size_t i = 0; i < tiles.size(); ++i) {
        mapsX[i] = cv::Mat(outHeight, outWidth, CV_32F, cv::Scalar(-1));
        mapsY[i] = cv::Mat(outHeight, outWidth, CV_32F, cv::Scalar(-1));
        owner[i] = cv::Mat::zeros(outHeight, outWidth, CV_8U);
    }
    for (int y = 0; y < outHeight; ++y)
        for (int x = 0; x < outWidth; ++x) {
            const double lon = ((x + 0.5) / outWidth - 0.5) * 2 * kPi, lat = (0.5 - (y + 0.5) / outHeight) * kPi;
            const cv::Vec3d d(std::cos(lat) * std::sin(lon), std::sin(lat), -std::cos(lat) * std::cos(lon));
            size_t best = 0;
            double bestDot = -2;
            for (size_t i = 0; i < tiles.size(); ++i) {
                const double dot = d.dot(axes(tiles[i].yaw, tiles[i].pitch)[0]);
                if (dot > bestDot) {
                    bestDot = dot;
                    best = i;
                }
            }
            const auto [fwd, right, up] = axes(tiles[best].yaw, tiles[best].pitch);
            const double z = d.dot(fwd);
            mapsX[best].at<float>(y, x) = float(f + f * d.dot(right) / z - 0.5);
            mapsY[best].at<float>(y, x) = float(f - f * d.dot(up) / z - 0.5);
            owner[best].at<uint8_t>(y, x) = 255;
        }
    ElementMaps out;
    for (auto& m : out.probability) m = cv::Mat::zeros(outHeight, outWidth, CV_32F);
    for (size_t i = 0; i < tiles.size(); ++i)
        for (int e = 0; e < kSceneElements; ++e) {
            cv::Mat part;
            cv::remap(tiles[i].maps.probability[size_t(e)], part, mapsX[i], mapsY[i], cv::INTER_LINEAR, cv::BORDER_REPLICATE);
            part.copyTo(out.probability[size_t(e)], owner[i]);
        }
    return out;
}

} // namespace madoverse
