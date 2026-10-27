// I4-I7 (SPEC 5.0, 5.5, 5.6): a normalised clip or a photo to a D2 pack. Depth from MiDaS small
// through OpenCV DNN (or a given depth map), layers by depth, disocclusion fill and edge
// extrapolation with OpenCV, displaced grid meshes in S, the direction background, the manifest.
#include "madoverse/import.hpp"
#include "madoverse/image_file.hpp"

#include "madoverse/audio.hpp"
#include "madoverse/http.hpp"
#include "madoverse/motion.hpp"
#include "madoverse/pack.hpp"
#include "madoverse/segmentation.hpp"
#include "madoverse/video.hpp"

#include <opencv2/dnn.hpp>
#include <opencv2/imgcodecs.hpp>
#include <opencv2/imgproc.hpp>
#include <opencv2/photo.hpp>
#include "portal/opencv_compat.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <map>
#include <numeric>
#include <sstream>
#include <stdexcept>

namespace madoverse {
namespace fs = std::filesystem;
namespace {

constexpr double kPi = 3.14159265358979323846;

double msSince(std::chrono::steady_clock::time_point t) {
    return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t).count();
}

// Per-pixel median of a stack of same-size images (any channel count, 8-bit or 32F).
cv::Mat medianOf(const std::vector<cv::Mat>& stack) {
    if (stack.empty()) throw std::runtime_error("no frames for the median");
    const cv::Mat& first = stack.front();
    cv::Mat out(first.size(), first.type());
    const size_t n = stack.size(), values = first.total() * size_t(first.channels());
    std::vector<float> column(n);
    for (size_t i = 0; i < values; ++i) {
        for (size_t k = 0; k < n; ++k)
            column[k] = first.depth() == CV_8U ? float(stack[k].data[i]) : reinterpret_cast<const float*>(stack[k].data)[i];
        std::nth_element(column.begin(), column.begin() + long(n / 2), column.end());
        if (first.depth() == CV_8U) out.data[i] = uint8_t(column[n / 2]);
        else reinterpret_cast<float*>(out.data)[i] = column[n / 2];
    }
    return out;
}

// Extends an image by margins with its edge content, blurred more the farther from the original
// (SPEC 5.0 I6: stretch and blur).
cv::Mat extendEdges(const cv::Mat& src, int left, int top, int right, int bottom) {
    cv::Mat out;
    cv::copyMakeBorder(src, out, top, bottom, left, right, cv::BORDER_REPLICATE);
    if (left + top + right + bottom == 0) return out;
    cv::Mat blurred;
    cv::GaussianBlur(out, blurred, {0, 0}, std::max(4.0, 0.05 * std::max(src.cols, src.rows)));
    cv::Mat weight(out.size(), CV_32F);
    for (int y = 0; y < out.rows; ++y)
        for (int x = 0; x < out.cols; ++x) {
            const int dx = std::max({left - x, x - (left + src.cols - 1), 0}), dy = std::max({top - y, y - (top + src.rows - 1), 0});
            weight.at<float>(y, x) = float(std::clamp(std::hypot(dx, dy) / 24.0, 0.0, 1.0));
        }
    cv::Mat a, b, w;
    out.convertTo(a, CV_32F);
    blurred.convertTo(b, CV_32F);
    std::vector<cv::Mat> ws(size_t(out.channels()), weight);
    cv::merge(ws, w);
    cv::Mat ones(w.size(), w.type(), cv::Scalar::all(1));
    cv::Mat mixed = a.mul(ones - w) + b.mul(w);
    mixed.convertTo(out, src.type());
    return out;
}

void writePng(const fs::path& path, const cv::Mat& m) {
    if (!cv::imwrite(path.string(), m)) throw std::runtime_error("cannot write " + path.string());
}

std::string num(double v) {
    std::ostringstream o;
    o << std::setprecision(10) << v;
    return o.str();
}

// 1-D k-means on values (log depth), initialised at quantiles; returns the sorted centres.
std::vector<float> kmeans1d(std::vector<float> values, int k) {
    std::sort(values.begin(), values.end());
    std::vector<float> centres;
    for (int i = 0; i < k; ++i) centres.push_back(values[values.size() * size_t(2 * i + 1) / size_t(2 * k)]);
    for (int iteration = 0; iteration < 20; ++iteration) {
        std::vector<double> sum(size_t(k), 0);
        std::vector<size_t> count(size_t(k), 0);
        size_t c = 0;
        for (float v : values) {
            while (c + 1 < size_t(k) && v > 0.5f * (centres[c] + centres[c + 1])) ++c;
            sum[c] += v;
            ++count[c];
        }
        bool moved = false;
        for (size_t i = 0; i < size_t(k); ++i)
            if (count[i]) {
                const float next = float(sum[i] / double(count[i]));
                moved = moved || std::abs(next - centres[i]) > 1e-5f;
                centres[i] = next;
            }
        std::sort(centres.begin(), centres.end());
        if (!moved) break;
    }
    return centres;
}

// The processing view: a pinhole camera C. For a planar clip C is the clip itself (scaled); for a
// 360x180 clip C is a perspective view of it turned by the front azimuth, and S is the clip's
// frame (azimuth 0 at the centre column, as the direction background).
struct View {
    SourceCamera camera;
    bool equirect = false;
    double azimuthRad = 0;        // C's axis in S (equirect only)
    int sourceW = 0, sourceH = 0; // source pixels (video pixels for uv_space video, photo pixels)
    Vec3 toS(const Vec3& c) const {
        const double ca = std::cos(azimuthRad), sa = std::sin(azimuthRad);
        return {c.x * ca - c.z * sa, c.y, c.x * sa + c.z * ca};
    }
    Vec3 toC(const Vec3& s) const {
        const double ca = std::cos(azimuthRad), sa = std::sin(azimuthRad);
        return {s.x * ca + s.z * sa, s.y, -s.x * sa + s.z * ca};
    }
    // C pixel position (may lie outside the frame) to a source pixel position.
    std::array<double, 2> sourcePx(double u, double v) const {
        if (!equirect) return {u * sourceW / camera.width, v * sourceH / camera.height};
        const Vec3 d = toS(camera.directionOf(u, v));
        return {(azimuthDeg(d) / 360 + 0.5) * sourceW, (0.5 - elevationDeg(d) / 180) * sourceH};
    }
};

// A perspective view of an equirectangular image (S frame) through the view's camera.
cv::Mat perspectiveOf(const cv::Mat& equirect, const View& view) {
    const int W = view.camera.width, H = view.camera.height;
    cv::Mat mapX(H, W, CV_32F), mapY(H, W, CV_32F);
    for (int y = 0; y < H; ++y)
        for (int x = 0; x < W; ++x) {
            const Vec3 d = view.toS(view.camera.directionOf(x + 0.5, y + 0.5));
            mapX.at<float>(y, x) = float((azimuthDeg(d) / 360 + 0.5) * equirect.cols - 0.5);
            mapY.at<float>(y, x) = float((0.5 - elevationDeg(d) / 180) * equirect.rows - 0.5);
        }
    cv::Mat out;
    cv::remap(equirect, out, mapX, mapY, cv::INTER_LINEAR, cv::BORDER_WRAP);
    return out;
}

// A plate in C space (extended by left/top) placed on a source-pixel rectangle.
struct SourcePlate {
    std::array<double, 4> rect{0, 0, 0, 0}; // source pixels x0, y0, x1, y1
    cv::Mat mapX, mapY;                      // empty: the plate is C space scaled (planar)
    cv::Mat resample(const cv::Mat& cSpace, int interpolation) const {
        if (mapX.empty()) return cSpace.clone();
        cv::Mat out;
        cv::remap(cSpace, out, mapX, mapY, interpolation, cv::BORDER_CONSTANT, cv::Scalar::all(0));
        return out;
    }
};

SourcePlate sourcePlateFor(const View& view, int left, int top, int PW, int PH) {
    SourcePlate plate;
    if (!view.equirect) {
        const double sx = double(view.sourceW) / view.camera.width, sy = double(view.sourceH) / view.camera.height;
        plate.rect = {-left * sx, -top * sy, (PW - left) * sx, (PH - top) * sy};
        return plate;
    }
    // Bounding box of the extended plate's border in source pixels.
    double x0 = 1e30, y0 = 1e30, x1 = -1e30, y1 = -1e30;
    auto add = [&](double u, double v) {
        const auto p = view.sourcePx(u - left, v - top);
        x0 = std::min(x0, p[0]);
        y0 = std::min(y0, p[1]);
        x1 = std::max(x1, p[0]);
        y1 = std::max(y1, p[1]);
    };
    for (int i = 0; i <= 64; ++i) {
        add(PW * i / 64.0, 0);
        add(PW * i / 64.0, PH);
        add(0, PH * i / 64.0);
        add(PW, PH * i / 64.0);
    }
    if (x0 < 0 || x1 > view.sourceW) throw std::runtime_error("the front view crosses the 360 clip's seam; choose a front azimuth nearer the centre");
    plate.rect = {x0, y0, x1, y1};
    // Plate pixels per source pixel: the view's focal length over the equirectangular one.
    const double k = std::min(1.5, view.camera.focalPx() / (view.sourceW / (2 * kPi)));
    const int w = std::max(2, int(std::ceil((x1 - x0) * k))), h = std::max(2, int(std::ceil((y1 - y0) * k)));
    plate.mapX.create(h, w, CV_32F);
    plate.mapY.create(h, w, CV_32F);
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            const double sx = x0 + (x + 0.5) * (x1 - x0) / w, sy = y0 + (y + 0.5) * (y1 - y0) / h;
            const double lon = (sx / view.sourceW - 0.5) * 2 * kPi, lat = (0.5 - sy / view.sourceH) * kPi;
            const Vec3 dS{std::cos(lat) * std::sin(lon), std::sin(lat), -std::cos(lat) * std::cos(lon)};
            const auto px = view.camera.pixelOf(view.toC(dS));
            plate.mapX.at<float>(y, x) = px ? float((*px)[0] + left - 0.5) : -1e6f;
            plate.mapY.at<float>(y, x) = px ? float((*px)[1] + top - 0.5) : -1e6f;
        }
    return plate;
}

std::array<double, 16> multiply(const std::array<double, 16>& a, const std::array<double, 16>& b) {
    std::array<double, 16> r{};
    for (int i = 0; i < 4; ++i)
        for (int j = 0; j < 4; ++j)
            for (int k = 0; k < 4; ++k) r[size_t(i * 4 + j)] += a[size_t(i * 4 + k)] * b[size_t(k * 4 + j)];
    return r;
}

} // namespace

// ---- depth model ------------------------------------------------------------------------------

struct DepthModel::Impl {
    cv::dnn::Net net;
};

DepthModel::DepthModel(const std::string& onnx) : impl_(std::make_unique<Impl>()) {
    impl_->net = cv::dnn::readNetFromONNX(onnx);
    impl_->net.setPreferableBackend(cv::dnn::DNN_BACKEND_OPENCV);
    impl_->net.setPreferableTarget(cv::dnn::DNN_TARGET_CPU);
}
DepthModel::~DepthModel() = default;

cv::Mat DepthModel::inverseDepth(const cv::Mat& bgr) {
    // MiDaS v2.1 small: 256x256 RGB, ImageNet mean and std; output relative inverse depth.
    cv::Mat blob = cv::dnn::blobFromImage(bgr, 1 / 255.0, {256, 256}, cv::Scalar(123.675, 116.28, 103.53), true, false);
    const double stdev[3] = {0.229, 0.224, 0.225};
    for (int c = 0; c < 3; ++c) {
        cv::Mat plane(256, 256, CV_32F, blob.ptr<float>(0, c));
        plane /= stdev[c];
    }
    impl_->net.setInput(blob);
    const cv::Mat out = impl_->net.forward();
    const cv::Mat map(out.size[1], out.size[2], CV_32F, const_cast<float*>(out.ptr<float>()));
    cv::Mat resized;
    cv::resize(map, resized, bgr.size(), 0, 0, cv::INTER_CUBIC);
    return resized;
}

cv::Mat tiledInverseDepth(const std::function<cv::Mat(const cv::Mat&)>& estimate, const cv::Mat& bgr, double& disagreement, int& tiles) {
    const int W = bgr.cols, H = bgr.rows;
    disagreement = 0;
    tiles = 1;
    if (W <= int(1.4 * H)) return estimate(bgr);
    const int T = H, n = int(std::ceil(double(W - T) / (0.6 * T))) + 1;
    tiles = n;
    cv::Mat merged(H, W, CV_32F, cv::Scalar(0)), weight(H, W, CV_32F, cv::Scalar(0));
    int previousEnd = 0;
    for (int i = 0; i < n; ++i) {
        const int x0 = int(std::lround(double(i) * (W - T) / (n - 1)));
        cv::Mat tile = estimate(bgr(cv::Rect(x0, 0, T, H)).clone());
        if (i > 0) {
            // Overlap with what is merged so far: columns x0 .. previousEnd.
            double sxx = 0, sx = 0, sxy = 0, sy = 0, cnt = 0;
            for (int y = 0; y < H; y += 2)
                for (int x = x0; x < previousEnd; x += 2) {
                    const double a = tile.at<float>(y, x - x0), b = merged.at<float>(y, x) / weight.at<float>(y, x);
                    sxx += a * a, sx += a, sxy += a * b, sy += b, cnt += 1;
                }
            const double det = cnt * sxx - sx * sx;
            const double scale = std::abs(det) > 1e-12 ? (cnt * sxy - sx * sy) / det : 1, shift = cnt > 0 ? (sy - scale * sx) / cnt : 0;
            tile = tile * scale + shift;
            std::vector<float> diff, level;
            for (int y = 0; y < H; y += 2)
                for (int x = x0; x < previousEnd; x += 2) {
                    const float b = merged.at<float>(y, x) / weight.at<float>(y, x);
                    diff.push_back(std::abs(tile.at<float>(y, x - x0) - b));
                    level.push_back(std::abs(b));
                }
            if (!diff.empty()) {
                std::nth_element(diff.begin(), diff.begin() + long(diff.size() / 2), diff.end());
                std::nth_element(level.begin(), level.begin() + long(level.size() / 2), level.end());
                disagreement = std::max(disagreement, double(diff[diff.size() / 2]) / std::max(1e-6, double(level[level.size() / 2])));
            }
        }
        // Weight rising from the tile's edges, so overlaps blend without a seam.
        for (int y = 0; y < H; ++y)
            for (int x = 0; x < T; ++x) {
                const float w = float(std::min({x + 1, T - x, 64}) / 64.0);
                merged.at<float>(y, x0 + x) += w * tile.at<float>(y, x);
                weight.at<float>(y, x0 + x) += w;
            }
        previousEnd = x0 + T;
    }
    return merged / weight;
}

namespace {

// A cylindrical panorama (x proportional to the azimuth, y to the tangent of the elevation) as a
// 360x180 panorama at the same pixels per radian. Outside the photo the edge rows and columns
// carry on, blurred and graded to the mean colours above and below the horizon (SPEC 5.7: no
// black holes; the quality says these directions are extrapolated). captured: 255 inside the photo.
struct CylindricalMaps {
    cv::Mat x, y, captured, away; // away: distance outside the photo, 0 .. 1 at 0.5 rad
};
CylindricalMaps cylindricalMaps(cv::Size src, double hfovDeg, double vfovDeg) {
    const double hfov = hfovDeg * kPi / 180, halfV = vfovDeg * kPi / 360;
    const double fx = src.width / hfov, fy = (src.height / 2.0) / std::tan(halfV);
    const int Wp = std::min(8192, int(std::lround(2 * kPi * fx)) & ~1); // the sampling below follows the angles, any width
    const int Hp = Wp / 2;
    CylindricalMaps m{cv::Mat(Hp, Wp, CV_32F), cv::Mat(Hp, Wp, CV_32F), cv::Mat::zeros(Hp, Wp, CV_8U), cv::Mat(Hp, Wp, CV_32F)};
    for (int y = 0; y < Hp; ++y)
        for (int x = 0; x < Wp; ++x) {
            const double lon = ((x + 0.5) / Wp - 0.5) * 2 * kPi, lat = (0.5 - (y + 0.5) / Hp) * kPi;
            const double sx = src.width / 2.0 + lon * fx, sy = src.height / 2.0 - std::tan(std::clamp(lat, -1.45, 1.45)) * fy;
            m.x.at<float>(y, x) = float(std::clamp(sx, 0.0, src.width - 1.0));
            m.y.at<float>(y, x) = float(std::clamp(sy, 0.0, src.height - 1.0));
            const bool in = std::abs(lon) <= hfov / 2 && std::abs(lat) <= halfV && sx >= 0 && sx < src.width && sy >= 0 && sy < src.height;
            if (in) m.captured.at<uint8_t>(y, x) = 255;
            const double dLon = std::max(0.0, std::abs(lon) - hfov / 2), dLat = std::max(0.0, std::abs(lat) - halfV);
            m.away.at<float>(y, x) = float(std::clamp(std::hypot(dLon, dLat) / 0.5, 0.0, 1.0));
        }
    return m;
}

cv::Mat cylindricalToEquirect(const cv::Mat& src, double hfovDeg, double vfovDeg, cv::Mat& captured) {
    const CylindricalMaps maps = cylindricalMaps(src.size(), hfovDeg, vfovDeg);
    const cv::Mat& away = maps.away;
    captured = maps.captured;
    const int Wp = away.cols, Hp = away.rows;
    cv::Mat pano;
    cv::remap(src, pano, maps.x, maps.y, cv::INTER_LINEAR, cv::BORDER_REPLICATE);
    cv::Mat soft;
    cv::GaussianBlur(pano, soft, {0, 0}, 6);
    const cv::Scalar above = cv::mean(src.rowRange(0, std::max(1, src.rows / 10))), below = cv::mean(src.rowRange(src.rows - std::max(1, src.rows / 10), src.rows));
    for (int y = 0; y < Hp; ++y)
        for (int x = 0; x < Wp; ++x) {
            if (captured.at<uint8_t>(y, x)) continue;
            const double a = away.at<float>(y, x);
            const cv::Scalar& g = y < Hp / 2 ? above : below;
            cv::Vec3b& p = pano.at<cv::Vec3b>(y, x);
            const cv::Vec3b q = soft.at<cv::Vec3b>(y, x);
            for (int c = 0; c < 3; ++c) p[c] = uint8_t(std::lround(q[c] * (1 - a) + g[c] * a));
        }
    return pano;
}


} // namespace

cv::Mat levelPhoto(const cv::Mat& src, double rollDeg, int interpolation, double& k) {
    const double a = std::abs(rollDeg) * kPi / 180, w = src.cols, h = src.rows;
    k = std::min(w / (w * std::cos(a) + h * std::sin(a)), h / (w * std::sin(a) + h * std::cos(a)));
    const cv::Mat r = cv::getRotationMatrix2D({float(w / 2 - 0.5), float(h / 2 - 0.5)}, -rollDeg, 1 / k);
    cv::Mat out;
    cv::warpAffine(src, out, r, src.size(), interpolation, cv::BORDER_REPLICATE);
    return out;
}

// ---- reconstruction ---------------------------------------------------------------------------

ReconstructReport reconstructPack(const ReconstructOptions& o) {
    using clock = std::chrono::steady_clock;
    ReconstructReport report;
    if (o.clipPath.empty() == o.imagePath.empty()) throw std::invalid_argument("give a clip or an image");
    if (o.outputDir.empty() || fs::exists(o.outputDir)) throw std::invalid_argument("output directory must be new: " + o.outputDir);
    if (o.layers < 2 || o.layers > 5) throw std::invalid_argument("layers must be 2..5");
    if (!(o.nearM > 0.3 && o.farM > o.nearM)) throw std::invalid_argument("need 0.3 m < near < far");
    if (o.packId.empty()) throw std::invalid_argument("pack id missing");
    const Screens screens = loadScreens(o.screensPath);
    const EyeBox volume = o.eyeVolume ? *o.eyeVolume
                                      : screens.hasObservationVolume
                                            ? screens.observationVolume
                                            : EyeBox{screens.layout.referenceEye - Vec3{0.2, 0.15, 0.3}, screens.layout.referenceEye + Vec3{0.2, 0.15, 0.3}};
    if (!(volume.min.x < volume.max.x && volume.min.y < volume.max.y && volume.min.z < volume.max.z)) throw std::invalid_argument("eye volume must have min below max");
    const bool video = !o.clipPath.empty();
    if (o.cylindrical && (video || o.equirectangular || !(o.vfovDeg > 0 && o.vfovDeg < 170) || !(o.hfovDeg > 0 && o.hfovDeg <= 360)))
        throw std::invalid_argument("a cylindrical panorama is a photo with hfov 0..360 and vfov 0..170 degrees");
    if (o.rollDeg != 0 && (video || o.equirectangular || o.cylindrical || std::abs(o.rollDeg) > 10))
        throw std::invalid_argument("a roll correction is for perspective photos, within 10 degrees");
    // A cylindrical panorama is imported as the 360x180 panorama made from it (SPEC 5.7); a tilted
    // photo, levelled (SPEC 5.4). A given element map goes through the same transform.
    std::string imagePath = o.imagePath;
    cv::Mat givenElements;
    if (!o.elementMapPath.empty()) {
        givenElements = cv::imread(o.elementMapPath, cv::IMREAD_GRAYSCALE);
        if (givenElements.empty()) throw std::runtime_error("cannot read " + o.elementMapPath);
    }
    double viewHfovDeg = o.cylindrical ? std::min(o.viewHfovDeg, o.hfovDeg) : o.hfovDeg;
    if (o.cylindrical || o.rollDeg != 0) {
        fs::create_directories(fs::path(o.outputDir) / "media");
        const cv::Mat photo = readImageFile(o.imagePath, cv::IMREAD_COLOR);
        if (photo.empty()) throw std::runtime_error("cannot read " + o.imagePath);
        if (!givenElements.empty() && givenElements.size() != photo.size()) throw std::runtime_error("the element map must be an 8-bit image of the photo's size");
        if (o.cylindrical) {
            cv::Mat captured;
            imagePath = (fs::path(o.outputDir) / "media/background.png").string();
            writePng(imagePath, cylindricalToEquirect(photo, o.hfovDeg, o.vfovDeg, captured));
            report.quality["panorama_captured_ratio"] = cv::countNonZero(captured) / double(captured.total());
            report.approximations.push_back("extrapolated_directions");
            if (!givenElements.empty()) {
                const CylindricalMaps maps = cylindricalMaps(photo.size(), o.hfovDeg, o.vfovDeg);
                cv::Mat pano;
                cv::remap(givenElements, pano, maps.x, maps.y, cv::INTER_NEAREST, cv::BORDER_REPLICATE);
                givenElements = pano;
            }
        } else {
            double k = 1;
            // An intermediate, not part of the pack: kept in the debug directory, else removed at the end.
            if (!o.debugDir.empty()) fs::create_directories(o.debugDir);
            imagePath = (o.debugDir.empty() ? fs::path(o.outputDir) / ".levelled_source.png" : fs::path(o.debugDir) / "source_levelled.png").string();
            writePng(imagePath, levelPhoto(photo, o.rollDeg, cv::INTER_LINEAR, k));
            if (!givenElements.empty()) givenElements = levelPhoto(givenElements, o.rollDeg, cv::INTER_NEAREST, k);
            viewHfovDeg = 2 * std::atan(k * std::tan(o.hfovDeg * kPi / 360)) * 180 / kPi;
            report.quality["roll_corrected_deg"] = o.rollDeg;
            report.approximations.push_back("levelled_horizon");
        }
    }
    const bool equirect = o.equirectangular || o.cylindrical;

    // 1. Samples of the source at the processing size, in the view C.
    auto t0 = clock::now();
    View view;
    view.equirect = equirect;
    view.azimuthRad = o.frontAzimuthDeg * kPi / 180;
    std::vector<cv::Mat> samples;
    int64_t durationNs = o.durationNs;
    const int W = o.workWidth;
    int H = 0;
    auto toView = [&](const cv::Mat& frame) -> cv::Mat {
        if (view.equirect) return perspectiveOf(frame, view);
        cv::Mat out;
        cv::resize(frame, out, {W, H}, 0, 0, cv::INTER_AREA);
        return out;
    };
    if (video) {
        const VideoInfo info = probeVideo(o.clipPath);
        if (durationNs == 0) durationNs = info.loopLengthNs;
        FrameReader reader(o.clipPath);
        view.sourceW = reader.width();
        view.sourceH = reader.height();
    } else {
        const cv::Mat img = readImageFile(imagePath, cv::IMREAD_COLOR);
        if (img.empty()) throw std::runtime_error("cannot read " + imagePath);
        view.sourceW = img.cols;
        view.sourceH = img.rows;
    }
    if (view.equirect && std::abs(view.sourceW - 2 * view.sourceH) > 1) throw std::invalid_argument("a 360x180 source must be 2:1");
    H = view.equirect ? (int(std::lround(W * 9.0 / 16)) & ~1) : std::max(2, int(std::lround(double(W) * view.sourceH / view.sourceW)) & ~1);
    view.camera = SourceCamera{W, H, viewHfovDeg};
    if (video) {
        // Decoded at the processing width (360: as many pixels per degree as the view).
        const int readW = view.equirect ? std::min(view.sourceW, int(std::ceil(2 * kPi * view.camera.focalPx())) & ~1) : W;
        FrameReader reader(o.clipPath, readW, view.equirect ? readW / 2 : 0);
        cv::Mat frame;
        int64_t t = 0, nextSample = 0;
        const int64_t every = int64_t(1e9 / o.sampleFps);
        while (reader.next(frame, t))
            if (t >= nextSample) {
                samples.push_back(toView(frame));
                nextSample += every;
            }
    } else {
        samples.push_back(toView(readImageFile(imagePath, cv::IMREAD_COLOR)));
    }
    if (samples.empty()) throw std::runtime_error("no frames decoded");
    const cv::Mat plate = samples.size() > 2 ? medianOf(samples) : samples.front().clone();
    // Dynamic regions: the temporal spread of luminance (SPEC 5.5 step 3).
    cv::Mat dynamic = cv::Mat::zeros(H, W, CV_8U);
    if (samples.size() > 2) {
        cv::Mat sum = cv::Mat::zeros(H, W, CV_32F), sum2 = cv::Mat::zeros(H, W, CV_32F);
        for (const auto& s : samples) {
            cv::Mat g;
            cv::cvtColor(s, g, cv::COLOR_BGR2GRAY);
            g.convertTo(g, CV_32F);
            sum += g;
            sum2 += g.mul(g);
        }
        sum /= double(samples.size());
        const cv::Mat var = sum2 / double(samples.size()) - sum.mul(sum);
        cv::Mat moving = var > 6.0 * 6.0;
        cv::morphologyEx(moving, moving, cv::MORPH_OPEN, cv::getStructuringElement(cv::MORPH_ELLIPSE, {5, 5}));
        cv::morphologyEx(moving, moving, cv::MORPH_CLOSE, cv::getStructuringElement(cv::MORPH_ELLIPSE, {15, 15}));
        cv::GaussianBlur(moving, dynamic, {0, 0}, 6);
    }
    report.timingsMs["plate"] = msSince(t0);

    // Scene elements for procedural motion (photos, SPEC 5.6): probabilities in C, and in the source
    // frame for a 360x180 photo (its direction background is the photo itself).
    t0 = clock::now();
    std::array<cv::Mat, kSceneElements> elementC, elementSource;
    const bool elements = !video && o.motion && (!o.elementMapPath.empty() || !o.segmentationModelPath.empty());
    if (elements) {
        const cv::Mat source = readImageFile(imagePath, cv::IMREAD_COLOR);
        if (!givenElements.empty()) {
            if (givenElements.size() != source.size()) throw std::runtime_error("the element map must be an 8-bit image of the photo's size");
            cv::Mat sure;
            if (!o.elementConfidencePath.empty()) {
                sure = cv::imread(o.elementConfidencePath, cv::IMREAD_GRAYSCALE);
                if (sure.empty()) throw std::runtime_error("cannot read " + o.elementConfidencePath);
                if (o.cylindrical || o.rollDeg != 0) throw std::invalid_argument("--element-confidence is for plain photos");
                if (sure.size() != source.size()) throw std::runtime_error("the confidence map must be the photo's size");
                sure.convertTo(sure, CV_32F, 1 / 255.0);
            }
            for (int e = 0; e < kSceneElements; ++e) {
                cv::Mat m = givenElements == (e + 1);
                m.convertTo(elementSource[size_t(e)], CV_32F, 1 / 255.0);
                if (!sure.empty()) elementSource[size_t(e)] = elementSource[size_t(e)].mul(sure);
                cv::GaussianBlur(elementSource[size_t(e)], elementSource[size_t(e)], {0, 0}, 1.0);
            }
            report.approximations.push_back("given_element_map");
        } else {
            SegmentationModel model(o.segmentationModelPath);
            const ElementMaps maps = view.equirect ? model.segmentEquirect(source, source.cols, source.rows) : model.segment(source);
            elementSource = maps.probability;
            report.approximations.push_back("segmented_elements");
        }
        for (int e = 0; e < kSceneElements; ++e) {
            if (view.equirect) elementC[size_t(e)] = perspectiveOf(elementSource[size_t(e)], view);
            else cv::resize(elementSource[size_t(e)], elementC[size_t(e)], {W, H}, 0, 0, cv::INTER_AREA);
            const cv::Mat present = elementC[size_t(e)] > 0.5;
            const double area = cv::countNonZero(present) / double(W * H);
            report.elements[std::string(toString(SceneElement(e))) + "_area_ratio"] = area;
            report.elements[std::string(toString(SceneElement(e))) + "_confidence"] = area > 0 ? cv::mean(elementC[size_t(e)], present)[0] : 0;
        }
        report.timingsMs["elements"] = msSince(t0);
    }

    // 2. Depth in metres along C's axis, and the sky (infinitely far: the direction background).
    t0 = clock::now();
    cv::Mat depth(H, W, CV_32F), sky = cv::Mat::zeros(H, W, CV_8U);
    if (!o.depthInputPath.empty()) {
        cv::Mat given = cv::imread(o.depthInputPath, cv::IMREAD_UNCHANGED);
        if (given.empty() || given.type() != CV_32F) throw std::runtime_error("depth input must be a 32-bit float single-channel TIFF");
        cv::resize(given, given, {W, H}, 0, 0, cv::INTER_NEAREST);
        for (int y = 0; y < H; ++y)
            for (int x = 0; x < W; ++x) {
                const float z = given.at<float>(y, x);
                const bool infinite = !std::isfinite(z) || z >= 1000;
                sky.at<uint8_t>(y, x) = infinite ? 255 : 0;
                depth.at<float>(y, x) = infinite ? float(o.farM) : std::max(z, 0.1f);
            }
        report.approximations.push_back("given_depth");
    } else {
        if (o.modelPath.empty()) throw std::runtime_error("no depth model (scripts/fetch-depth-model.sh)");
        DepthModel model(o.modelPath);
        std::vector<cv::Mat> inv;
        if (video)
            for (const auto& s : samples) inv.push_back(model.inverseDepth(s));
        else {
            double disagreement = 0;
            int tiles = 1;
            inv.push_back(tiledInverseDepth([&](const cv::Mat& m) { return model.inverseDepth(m); }, samples.front(), disagreement, tiles));
            report.quality["depth_tiles"] = tiles;
            if (tiles > 1) report.quality["depth_tile_disagreement"] = disagreement;
        }
        // Static depth: the temporal median removes the flicker of single estimates (SPEC 5.5 step 1).
        const cv::Mat inverse = inv.size() > 2 ? medianOf(inv) : inv.front();
        std::vector<float> values(inverse.begin<float>(), inverse.end<float>());
        std::sort(values.begin(), values.end());
        const double lo0 = values[values.size() / 100], hi0 = values[values.size() * 99 / 100];
        // Sky: the farthest few per cent of the inverse-depth range, connected to the top edge.
        const cv::Mat farthest = inverse <= float(lo0 + 0.04 * (hi0 - lo0));
        cv::Mat labels;
        const int n = cv::connectedComponents(farthest, labels, 8, CV_32S);
        std::vector<bool> top(size_t(n), false);
        for (int x = 0; x < W; ++x)
            if (farthest.at<uint8_t>(0, x)) top[size_t(labels.at<int>(0, x))] = true;
        for (int y = 0; y < H; ++y)
            for (int x = 0; x < W; ++x)
                if (farthest.at<uint8_t>(y, x) && top[size_t(labels.at<int>(y, x))]) sky.at<uint8_t>(y, x) = 255;
        if (elements) {
            // The segmented sky joins where it touches the top edge (depth alone misses bright clouds).
            const cv::Mat seg = elementC[size_t(SceneElement::sky)] > 0.5;
            cv::Mat segLabels;
            const int ns = cv::connectedComponents(seg, segLabels, 8, CV_32S);
            std::vector<bool> segTop(size_t(ns), false);
            for (int x = 0; x < W; ++x)
                if (seg.at<uint8_t>(0, x)) segTop[size_t(segLabels.at<int>(0, x))] = true;
            for (int y = 0; y < H; ++y)
                for (int x = 0; x < W; ++x)
                    if (seg.at<uint8_t>(y, x) && segTop[size_t(segLabels.at<int>(y, x))]) sky.at<uint8_t>(y, x) = 255;
        }
        if (inv.size() > 2) {
            // T41: flicker of the single estimates in static regions (sky excluded). Each frame is first fitted to
            // the median by scale and shift (relative depth has neither), then the per-pixel
            // coefficient of variation over time; the median over static pixels is reported.
            const cv::Mat still = (dynamic < 8) & (sky == 0); // static, not sky (inverse depth ~0 there)
            std::vector<cv::Mat> aligned;
            for (const auto& f : inv) {
                double sxx = 0, sx = 0, sxy = 0, sy = 0, n = 0;
                for (int y = 0; y < H; y += 2)
                    for (int x = 0; x < W; x += 2)
                        if (still.at<uint8_t>(y, x)) {
                            const double a = f.at<float>(y, x), b = inverse.at<float>(y, x);
                            sxx += a * a;
                            sx += a;
                            sxy += a * b;
                            sy += b;
                            n += 1;
                        }
                const double det = n * sxx - sx * sx;
                const double scale = std::abs(det) > 1e-12 ? (n * sxy - sx * sy) / det : 1, shift = n > 0 ? (sy - scale * sx) / n : 0;
                aligned.push_back(f * scale + shift);
            }
            std::vector<float> cvs;
            for (int y = 0; y < H; y += 2)
                for (int x = 0; x < W; x += 2) {
                    if (!still.at<uint8_t>(y, x)) continue;
                    double s = 0, s2 = 0;
                    for (const auto& f : aligned) {
                        const double v = f.at<float>(y, x);
                        s += v;
                        s2 += v * v;
                    }
                    const double mean = s / double(aligned.size()), var = std::max(0.0, s2 / double(aligned.size()) - mean * mean);
                    if (mean > 1e-6) cvs.push_back(float(std::sqrt(var) / mean));
                }
            if (!cvs.empty()) {
                std::nth_element(cvs.begin(), cvs.begin() + long(cvs.size() / 2), cvs.end());
                report.quality["depth_temporal_cv_median"] = cvs[cvs.size() / 2];
            }
        }
        // Scale and shift in inverse depth (SPEC 5.5 step 2): the 2nd/98th percentiles of the
        // non-sky content become the assumed far/near distances (scale_source estimated).
        std::vector<float> ground;
        for (int y = 0; y < H; ++y)
            for (int x = 0; x < W; ++x)
                if (!sky.at<uint8_t>(y, x)) ground.push_back(inverse.at<float>(y, x));
        if (ground.size() < size_t(W * H / 50)) throw std::runtime_error("almost the whole frame is sky: nothing to make layers of");
        std::sort(ground.begin(), ground.end());
        const double lo = ground[ground.size() / 50], hi = ground[ground.size() * 49 / 50];
        for (int y = 0; y < H; ++y)
            for (int x = 0; x < W; ++x) {
                const double t = std::clamp((inverse.at<float>(y, x) - lo) / std::max(1e-6, hi - lo), 0.0, 1.0);
                depth.at<float>(y, x) = float(1.0 / (1.0 / o.farM + t * (1.0 / o.nearM - 1.0 / o.farM)));
            }
        report.approximations.insert(report.approximations.end(), {"relative_depth", "assumed_depth_range"});
    }
    report.timingsMs["depth"] = msSince(t0);

    // 3. Layers: k-means on log depth (the histogram's clusters), nearest first (SPEC 5.5 step 4).
    //    Islands smaller than 0.2 % of the frame (estimation noise) join the class around them, so
    //    layers do not break into confetti. A class map from the user (manual correction) wins.
    t0 = clock::now();
    cv::Mat logZ;
    cv::log(cv::max(depth, 0.1f), logZ);
    cv::Mat cls(H, W, CV_8U);
    std::vector<float> centres;
    if (!o.classMapPath.empty()) {
        cv::Mat given = cv::imread(o.classMapPath, cv::IMREAD_GRAYSCALE);
        if (given.empty()) throw std::runtime_error("cannot read class map " + o.classMapPath);
        cv::resize(given, cls, {W, H}, 0, 0, cv::INTER_NEAREST);
        for (int y = 0; y < H; ++y)
            for (int x = 0; x < W; ++x) {
                uint8_t& c = cls.at<uint8_t>(y, x);
                if (c == 255) c = uint8_t(o.layers);
                else if (c >= o.layers) throw std::runtime_error("class map values must be 0.." + std::to_string(o.layers - 1) + " or 255 (sky)");
            }
        sky = cls == o.layers;
        report.approximations.push_back("manual_layers");
    } else {
        cv::Mat smoothLog;
        cv::medianBlur(logZ, smoothLog, 5);
        std::vector<float> logs;
        for (int y = 0; y < H; ++y)
            for (int x = 0; x < W; ++x)
                if (!sky.at<uint8_t>(y, x)) logs.push_back(smoothLog.at<float>(y, x));
        if (logs.size() < size_t(W * H / 50)) throw std::runtime_error("almost the whole frame is sky: nothing to make layers of");
        centres = kmeans1d(logs, o.layers);
        std::vector<float> cuts; // class k: logZ below cuts[k]
        for (size_t k = 0; k + 1 < centres.size(); ++k) cuts.push_back(0.5f * (centres[k] + centres[k + 1]));
        for (int y = 0; y < H; ++y)
            for (int x = 0; x < W; ++x)
                cls.at<uint8_t>(y, x) = sky.at<uint8_t>(y, x) ? uint8_t(o.layers) // beyond every layer
                                                               : uint8_t(std::upper_bound(cuts.begin(), cuts.end(), smoothLog.at<float>(y, x)) - cuts.begin());
        // Small islands of any class (sky included) take the class of the nearest kept pixel.
        const int minArea = std::max(16, W * H / 500);
        cv::Mat unassigned = cv::Mat::zeros(H, W, CV_8U);
        for (int k = 0; k <= o.layers; ++k) {
            cv::Mat labels, stats, centroids;
            const int n = cv::connectedComponentsWithStats(cls == k, labels, stats, centroids, 8, CV_32S);
            for (int y = 0; y < H; ++y)
                for (int x = 0; x < W; ++x) {
                    const int l = labels.at<int>(y, x);
                    if (l > 0 && l < n && stats.at<int>(l, cv::CC_STAT_AREA) < minArea) unassigned.at<uint8_t>(y, x) = 255;
                }
        }
        if (cv::countNonZero(unassigned) && cv::countNonZero(unassigned) < W * H) {
            cv::Mat distance, nearest;
            cv::distanceTransform(unassigned, distance, nearest, cv::DIST_L2, 3, cv::DIST_LABEL_PIXEL);
            std::vector<uint8_t> classOfLabel(1, 0); // labels number the zero (kept) pixels in raster order from 1
            for (int y = 0; y < H; ++y)
                for (int x = 0; x < W; ++x)
                    if (!unassigned.at<uint8_t>(y, x)) classOfLabel.push_back(cls.at<uint8_t>(y, x));
            for (int y = 0; y < H; ++y)
                for (int x = 0; x < W; ++x)
                    if (unassigned.at<uint8_t>(y, x)) {
                        const int l = nearest.at<int>(y, x);
                        if (l > 0 && size_t(l) < classOfLabel.size()) cls.at<uint8_t>(y, x) = classOfLabel[size_t(l)];
                    }
        }
        sky = cls == o.layers;
    }
    for (int k = 0; k < o.layers; ++k) {
        std::vector<float> d;
        for (int y = 0; y < H; ++y)
            for (int x = 0; x < W; ++x)
                if (cls.at<uint8_t>(y, x) == k) d.push_back(depth.at<float>(y, x));
        std::sort(d.begin(), d.end());
        if (d.empty() && centres.empty()) throw std::runtime_error("class map has no pixels of layer " + std::to_string(k));
        report.layerDepthsM.push_back(d.empty() ? std::exp(double(centres[size_t(k)])) : d[d.size() / 2]);
    }
    report.timingsMs["layers"] = msSince(t0);
    if (!o.debugDir.empty()) {
        // Intermediate maps at the processing size: classes.png is the editable class map
        // (0..layers-1 nearest first, 255 sky) that --class-map accepts back.
        fs::create_directories(o.debugDir);
        cv::Mat classes = cls.clone();
        classes.setTo(255, sky);
        writePng(fs::path(o.debugDir) / "classes.png", classes);
        writePng(fs::path(o.debugDir) / "plate.png", plate);
        writePng(fs::path(o.debugDir) / "dynamic.png", dynamic);
        cv::Mat depth16;
        logZ.convertTo(depth16, CV_16U, 65535.0 / std::log(1000.0), 0); // log metres, 0..1000 m
        writePng(fs::path(o.debugDir) / "log_depth16.png", depth16);
        cv::Mat preview(H, W, CV_8UC3);
        const cv::Vec3b colours[6] = {{40, 40, 220}, {40, 200, 40}, {220, 120, 40}, {200, 40, 200}, {40, 200, 200}, {200, 200, 200}};
        for (int y = 0; y < H; ++y)
            for (int x = 0; x < W; ++x) preview.at<cv::Vec3b>(y, x) = colours[std::min<int>(cls.at<uint8_t>(y, x), 5)] / 2 + plate.at<cv::Vec3b>(y, x) / 2;
        writePng(fs::path(o.debugDir) / "classes_preview.png", preview);
    }

    // 4. Coverage plan (SPEC 5.6) for the view C: T_W_C puts C at the reference eye facing the
    //    anchor; T_W_S = T_W_C * (S -> C).
    const auto twc = cameraAtReferenceEye(screens, o.yawDeg);
    std::array<double, 16> sToC{};
    {
        const Vec3 ex = view.toC({1, 0, 0}), ey = view.toC({0, 1, 0}), ez = view.toC({0, 0, 1});
        sToC = {ex.x, ey.x, ez.x, 0, ex.y, ey.y, ez.y, 0, ex.z, ey.z, ez.z, 0, 0, 0, 0, 1};
    }
    const auto tws = multiply(twc, sToC);
    report.coverage = planCoverage(screens, volume, twc, view.camera, report.layerDepthsM);

    // 4b. Scene elements: where each is and how far (SPEC 5.9 step 3), and the plan of motion and
    //     sound from them (steps 4-6). Directions are W's from the reference eye.
    ElementSummaries summaries{};
    ScenePlan plan;
    if (elements) {
        auto toW = [&](const Vec3& s) {
            const Vec3 w{tws[0] * s.x + tws[1] * s.y + tws[2] * s.z, tws[4] * s.x + tws[5] * s.y + tws[6] * s.z, tws[8] * s.x + tws[9] * s.y + tws[10] * s.z};
            return w * (1.0 / std::max(1e-12, portal::length(w)));
        };
        for (int e = 0; e < kSceneElements; ++e) {
            ElementSummary& s = summaries[size_t(e)];
            const cv::Mat& pc = elementC[size_t(e)];
            Vec3 dirS{0, 0, 0};
            if (view.equirect) {
                // The whole panorama, each pixel weighted by its solid angle.
                const cv::Mat& ps = elementSource[size_t(e)];
                double total = 0, area = 0, prob = 0;
                for (int y = 0; y < ps.rows; y += 2) {
                    const double lat = (0.5 - (y + 0.5) / ps.rows) * kPi, w = std::cos(lat);
                    for (int x = 0; x < ps.cols; x += 2) {
                        total += w;
                        const float p = ps.at<float>(y, x);
                        if (p <= 0.5f) continue;
                        const double lon = ((x + 0.5) / ps.cols - 0.5) * 2 * kPi;
                        area += w;
                        prob += w * p;
                        dirS = dirS + Vec3{std::cos(lat) * std::sin(lon), std::sin(lat), -std::cos(lat) * std::cos(lon)} * w;
                    }
                }
                s.areaRatio = total > 0 ? area / total : 0;
                s.confidence = area > 0 ? prob / area : 0;
            } else {
                const cv::Mat present = pc > 0.5;
                s.areaRatio = cv::countNonZero(present) / double(W * H);
                s.confidence = s.areaRatio > 0 ? cv::mean(pc, present)[0] : 0;
                const cv::Moments mo = cv::moments(present, true);
                if (mo.m00 > 0) dirS = view.toS(view.camera.directionOf(mo.m10 / mo.m00 + 0.5, mo.m01 / mo.m00 + 0.5));
            }
            if (portal::length(dirS) > 0) {
                const Vec3 w = toW(dirS);
                s.azimuthDeg = std::atan2(w.x, -w.z) * 180 / kPi;
                s.elevationDeg = std::asin(std::clamp(w.y, -1.0, 1.0)) * 180 / kPi;
            }
            // Distance: the median depth where the element shows in the view (the sky: infinitely far).
            std::vector<float> d;
            for (int y = 0; y < H; y += 2)
                for (int x = 0; x < W; x += 2)
                    if (pc.at<float>(y, x) > 0.5f && !sky.at<uint8_t>(y, x)) d.push_back(depth.at<float>(y, x));
            if (SceneElement(e) == SceneElement::sky) s.distanceM = 1000;
            else if (d.empty()) s.distanceM = o.farM;
            else {
                std::nth_element(d.begin(), d.begin() + long(d.size() / 2), d.end());
                s.distanceM = d[d.size() / 2];
            }
        }
        plan = planScene(summaries, report.layerDepthsM.back());
    }

    // 5. Per layer: matte, fill, extrapolation, masks, mesh (SPEC 5.5 steps 4-7, 5.0 I6).
    const fs::path out = o.outputDir;
    fs::create_directories(out / "media");
    fs::create_directories(out / "layers");
    double visibleSum = 0, inpaintSum = 0, outpaintSum = 0;
    std::ostringstream nodes, plateAssets;
    std::vector<std::string> effects;              // motion.json entries (SPEC 6.7)
    std::vector<std::string> writtenLayers;        // finite layers in the pack, far to near
    bool shadeDone = false;
    // Restrained defaults (SPEC 5.6): noticed in the first seconds, not watched. The sway (3 px)
    // is the largest displacement (the sea 2.5 px); fills behind moving regions reach that far.
    constexpr double kSwayAmplitudePx = 3;
    const double maxAmplitude = elements ? kSwayAmplitudePx : 0;
    // Depth steps (SPEC 5.5 step 4): a triangle is not built when, seen from the farthest eye of
    // the supported volume, its two ends would part by more than 3 source pixels (the rubber
    // sheet that would otherwise cover what was never seen). Continuous slopes such as ground
    // running to the horizon stay whole; occlusion edges between objects do not.
    double baseline = 0;
    for (int i = 0; i < 8; ++i) {
        const Vec3 corner{i & 1 ? volume.max.x : volume.min.x, i & 2 ? volume.max.y : volume.min.y, i & 4 ? volume.max.z : volume.min.z};
        baseline = std::max(baseline, portal::length(corner - screens.layout.referenceEye));
    }
    const double maxInverseStep = 3.0 / (view.camera.focalPx() * std::max(baseline, 0.01)); // 1/m
    report.discontinuityRule = "parallax_px>3 from " + num(baseline) + " m";
    for (int k = o.layers - 1; k >= 0; --k) {
        t0 = clock::now();
        const LayerNeed& need = report.coverage.layers[size_t(k)];
        // As far as the needed rays meet the layer, at most one frame beyond each edge.
        const int left = std::clamp(int(std::ceil(-need.rectPx[0])) + 8, 8, W), top = std::clamp(int(std::ceil(-need.rectPx[1])) + 8, 8, H);
        const int right = std::clamp(int(std::ceil(need.rectPx[2] - W)) + 8, 8, W), bottom = std::clamp(int(std::ceil(need.rectPx[3] - H)) + 8, 8, H);
        // Membership: this layer and everything nearer (what shows when nearer layers move aside).
        cv::Mat member = (cls <= k) / 255;
        member.convertTo(member, CV_32F);
        cv::GaussianBlur(member, member, {0, 0}, 2.0);
        // Colour: the plate; under nearer layers, filled from the surroundings (step 5).
        cv::Mat nearer = cls < k;
        // Swaying and rippling regions move by up to their amplitude: what lies under nearer layers is
        // filled that much wider (SPEC 5.5 step 4).
        const int reach = std::max(7, 2 * int(std::ceil(maxAmplitude)) + 5);
        cv::dilate(nearer, nearer, cv::getStructuringElement(cv::MORPH_ELLIPSE, {reach, reach}));
        nearer &= (cls <= k);
        cv::Mat colour = plate.clone();
        if (cv::countNonZero(nearer)) cv::inpaint(plate, nearer, colour, 8, cv::INPAINT_TELEA);
        // Depth: the layer's own depth, carried smoothly under nearer layers and past its edges.
        const cv::Mat own = cls == k, notOwn = cls != k;
        cv::Mat logOwn = logZ.clone(), layerDepth;
        if (cv::countNonZero(own) == 0) logOwn.setTo(std::log(report.layerDepthsM[size_t(k)]));
        else if (cv::countNonZero(notOwn)) {
            cv::Mat smallLog, smallMask, filled;
            cv::resize(logZ, smallLog, {}, 0.25, 0.25, cv::INTER_AREA);
            cv::resize(notOwn, smallMask, smallLog.size(), 0, 0, cv::INTER_NEAREST);
            cv::inpaint(smallLog, smallMask, filled, 6, cv::INPAINT_TELEA);
            cv::resize(filled, filled, {W, H}, 0, 0, cv::INTER_LINEAR);
            filled.copyTo(logOwn, notOwn);
        }
        // Smoothed within the layer (estimation noise would otherwise tear the mesh at the 8 % rule).
        if (o.depthInputPath.empty()) cv::GaussianBlur(logOwn, logOwn, {0, 0}, 3.0);
        cv::exp(logOwn, layerDepth);
        // Extrapolation beyond the frame (step 6) in C space.
        const cv::Mat extColour = extendEdges(colour, left, top, right, bottom);
        const cv::Mat extDepth = extendEdges(layerDepth, left, top, right, bottom);
        const cv::Mat extMember = extendEdges(member, left, top, right, bottom);
        const int PW = extColour.cols, PH = extColour.rows;
        cv::Mat outpaint(PH, PW, CV_8U, cv::Scalar(255)), inpaint = cv::Mat::zeros(PH, PW, CV_8U);
        outpaint(cv::Rect(left, top, W, H)).setTo(0);
        nearer.copyTo(inpaint(cv::Rect(left, top, W, H)));
        // Alpha: membership, faded over the outer border so the plate never ends in a hard edge.
        cv::Mat alpha(PH, PW, CV_8U);
        for (int y = 0; y < PH; ++y)
            for (int x = 0; x < PW; ++x) {
                const int d = std::min({x, y, PW - 1 - x, PH - 1 - y});
                const double edge = std::clamp((d - 2.0) / 16.0, 0.0, 1.0);
                alpha.at<uint8_t>(y, x) = uint8_t(std::lround(255 * std::clamp(double(extMember.at<float>(y, x)), 0.0, 1.0) * edge * edge * (3 - 2 * edge)));
            }
        cv::Mat dyn;
        bool hasDynamic = false;
        if (video) {
            dyn = cv::Mat::zeros(PH, PW, CV_8U);
            cv::Mat ownDyn = dynamic.clone();
            ownDyn.setTo(0, cls != k);
            ownDyn.copyTo(dyn(cv::Rect(left, top, W, H)));
            hasDynamic = cv::countNonZero(dyn > 8) > 0;
        }
        // The plate in source pixels (360: resampled onto the clip's equirectangular pixels).
        const SourcePlate sp = sourcePlateFor(view, left, top, PW, PH);
        std::vector<cv::Mat> ch;
        cv::split(sp.resample(extColour, cv::INTER_LINEAR), ch);
        const cv::Mat plateAlpha = sp.resample(alpha, cv::INTER_LINEAR);
        ch.push_back(plateAlpha);
        cv::Mat bgra;
        cv::merge(ch, bgra);
        const cv::Mat plateInpaint = sp.resample(inpaint, cv::INTER_NEAREST), plateOutpaint = sp.resample(outpaint, cv::INTER_NEAREST);
        const cv::Mat visible = plateAlpha > 0;
        // Motion masks of this layer, in plate pixels (SPEC 5.6): water where the layer shows water;
        // a sway weight per plant region, 0 at its lowest point (root) to 1 at its top, reaching
        // past the silhouette by the amplitude so the edge moves too.
        // Each candidate: plate area, the effect's id, list item, mask file suffix, motion.json
        // entry (without node, mask and enabled), and the mask. At most four per node (SPEC 6.7):
        // the largest are kept.
        struct LayerEffect {
            double area;
            std::string id, item, suffix, json;
            cv::Mat mask;
        };
        std::vector<LayerEffect> layerEffects;
        if (elements) {
            const cv::Mat own = cls == k;
            auto toPlate = [&](const cv::Mat& cSpace) {
                cv::Mat ext;
                cv::copyMakeBorder(cSpace, ext, top, bottom, left, right, cv::BORDER_CONSTANT, cv::Scalar(0));
                cv::Mat p = sp.resample(ext, cv::INTER_LINEAR), out;
                p.convertTo(out, CV_8U, 255.0);
                return out;
            };
            const std::string ks = std::to_string(k);
            cv::Mat anyWater = cv::Mat::zeros(H, W, CV_8U);
            for (SceneElement x : {SceneElement::sea, SceneElement::lake, SceneElement::river, SceneElement::waterfall}) {
                if (!plan.item(toString(x))) continue;
                cv::Mat water = elementC[size_t(x)].clone();
                water.setTo(0, ~own);
                anyWater |= water > 0.5;
                const cv::Mat waterPlate = toPlate(water);
                const double area = cv::countNonZero(waterPlate > 128);
                if (area <= 0.002 * cv::countNonZero(visible)) continue;
                // The sea moves most; a river and a waterfall flow (SPEC 5.9's table).
                std::ostringstream e;
                if (x == SceneElement::sea) e << "\"type\":\"water_ripple\",\"amplitude_px\":2.5,\"wavelength_px\":32,\"glint\":0.6";
                else if (x == SceneElement::lake) e << "\"type\":\"water_ripple\",\"amplitude_px\":1.2,\"wavelength_px\":20,\"glint\":0.5";
                else if (x == SceneElement::waterfall) e << "\"type\":\"water_ripple\",\"amplitude_px\":2,\"wavelength_px\":14,\"glint\":0.3,\"flow_deg\":-90";
                else {
                    // A river flows along its longer axis, towards the viewer (down the picture).
                    const cv::Moments mo = cv::moments(water > 0.5, true);
                    double flow = -90;
                    if (mo.m00 > 0) {
                        const double angle = 0.5 * std::atan2(2 * mo.mu11, mo.mu20 - mo.mu02); // image axes, y down
                        double dx = std::cos(angle), dy = std::sin(angle);
                        if (dy < 0) dx = -dx, dy = -dy;
                        flow = std::atan2(-dy, dx) * 180 / kPi;
                    }
                    e << "\"type\":\"water_ripple\",\"amplitude_px\":1.5,\"wavelength_px\":18,\"glint\":0.4,\"flow_deg\":" << num(flow);
                }
                layerEffects.push_back({area, std::string(toString(x)) + ks, toString(x), toString(x), e.str(), waterPlate});
            }
            for (SceneElement x : {SceneElement::trees, SceneElement::plants}) {
                if (!plan.item(toString(x))) continue;
                const cv::Mat plants = (elementC[size_t(x)] > 0.5) & own;
                if (cv::countNonZero(plants) <= 0.002 * W * H) continue;
                cv::Mat labels, stats, centroids, weight = cv::Mat::zeros(H, W, CV_32F);
                cv::connectedComponentsWithStats(plants, labels, stats, centroids, 8, CV_32S);
                for (int y = 0; y < H; ++y)
                    for (int x = 0; x < W; ++x) {
                        const int l = labels.at<int>(y, x);
                        if (l <= 0) continue;
                        const int topY = stats.at<int>(l, cv::CC_STAT_TOP), bottomY = topY + stats.at<int>(l, cv::CC_STAT_HEIGHT) - 1;
                        const double up = bottomY > topY ? double(bottomY - y) / (bottomY - topY) : 0;
                        weight.at<float>(y, x) = float(up * up);
                    }
                const int grow = 2 * int(std::ceil(kSwayAmplitudePx)) + 1;
                cv::dilate(weight, weight, cv::getStructuringElement(cv::MORPH_ELLIPSE, {grow, grow}));
                cv::GaussianBlur(weight, weight, {0, 0}, 1.5);
                std::ostringstream e;
                e << "\"type\":\"foliage_sway\",\"amplitude_px\":" << kSwayAmplitudePx << ",\"frequency_hz\":" << (x == SceneElement::trees ? 0.4 : 0.6);
                layerEffects.push_back({double(cv::countNonZero(plants)), std::string(toString(x)) + ks, toString(x), toString(x), e.str(), toPlate(weight)});
            }
            // Cloud shadows on the ground (SPEC 5.9): the farthest layer with land under a sky.
            if (plan.skyDrift && !shadeDone) {
                const cv::Mat land = own & ~anyWater & (sky == 0);
                if (cv::countNonZero(land) > 0.05 * cv::countNonZero(own) && cv::countNonZero(land) > 0.01 * W * H) {
                    cv::Mat landF;
                    land.convertTo(landF, CV_32F, 1 / 255.0);
                    layerEffects.push_back({double(cv::countNonZero(land)), "shade" + ks, "sky", "land", "\"type\":\"cloud_shadow\",\"strength\":0.12", toPlate(landF)});
                    shadeDone = true;
                }
            }
            std::stable_sort(layerEffects.begin(), layerEffects.end(), [](const LayerEffect& a, const LayerEffect& b) { return a.area > b.area; });
            if (layerEffects.size() > size_t(kMaxEffectsPerNode)) layerEffects.resize(size_t(kMaxEffectsPerNode));
        }
        // Mesh: a grid displaced to the layer depth, in S (step 7).
        MeshData mesh;
        const int step = 8, gw = (PW - 1) / step + 2, gh = (PH - 1) / step + 2;
        auto gxPx = [&](int gx) { return std::min(gx * step, PW - 1); };
        auto gyPx = [&](int gy) { return std::min(gy * step, PH - 1); };
        auto depthAt = [&](int gx, int gy) { return extDepth.at<float>(gyPx(gy), gxPx(gx)); };
        const double rw = sp.rect[2] - sp.rect[0], rh = sp.rect[3] - sp.rect[1];
        const bool videoUv = hasDynamic;
        for (int gy = 0; gy < gh; ++gy)
            for (int gx = 0; gx < gw; ++gx) {
                const double u = gxPx(gx) - left + 0.5, v = gyPx(gy) - top + 0.5;
                const Vec3 d = view.camera.directionOf(u, v);
                const Vec3 p = view.toS(d * (double(depthAt(gx, gy)) / -d.z));
                mesh.positions.insert(mesh.positions.end(), {float(p.x), float(p.y), float(p.z)});
                const auto src = view.sourcePx(u, v);
                if (videoUv) mesh.uvs.insert(mesh.uvs.end(), {float(src[0]), float(src[1])});
                else mesh.uvs.insert(mesh.uvs.end(), {float((src[0] - sp.rect[0]) / rw), float((src[1] - sp.rect[1]) / rh)});
            }
        for (int gy = 0; gy + 1 < gh; ++gy)
            for (int gx = 0; gx + 1 < gw; ++gx) {
                const uint32_t a = uint32_t(gy * gw + gx), b = a + 1, c = a + uint32_t(gw), d = c + 1;
                const float za = depthAt(gx, gy), zb = depthAt(gx + 1, gy), zc = depthAt(gx, gy + 1), zd = depthAt(gx + 1, gy + 1);
                bool any = false;
                for (int yy = gyPx(gy); yy <= gyPx(gy + 1) && !any; yy += 2)
                    for (int xx = gxPx(gx); xx <= gxPx(gx + 1) && !any; xx += 2) any = alpha.at<uint8_t>(yy, xx) > 0;
                if (!any) continue;
                const std::array<std::array<uint32_t, 3>, 2> tris{{{a, c, d}, {a, d, b}}};
                for (const auto& tri : tris) {
                    auto zOf = [&](uint32_t i) { return i == a ? za : i == b ? zb : i == c ? zc : zd; };
                    const float lo = std::min({zOf(tri[0]), zOf(tri[1]), zOf(tri[2])}), hi = std::max({zOf(tri[0]), zOf(tri[1]), zOf(tri[2])});
                    if (1.0 / lo - 1.0 / hi > maxInverseStep) {
                        ++report.discontinuityTrianglesDropped;
                        continue;
                    }
                    mesh.indices.insert(mesh.indices.end(), {tri[0], tri[1], tri[2]});
                }
            }
        if (mesh.indices.empty()) continue;
        visibleSum += cv::countNonZero(visible);
        inpaintSum += cv::countNonZero(plateInpaint & visible);
        outpaintSum += cv::countNonZero(plateOutpaint & visible);
        const std::string base = "layers/layer" + std::to_string(k);
        writePng(out / (base + "_plate.png"), bgra);
        writePng(out / (base + "_inpaint.png"), plateInpaint);
        writePng(out / (base + "_outpaint.png"), plateOutpaint);
        if (hasDynamic) writePng(out / (base + "_dynamic.png"), sp.resample(dyn, cv::INTER_LINEAR));
        // Photos: an image-based layer is a GLB whose UVs map the plate (manifest v3, SPEC 6.2, 6.4).
        const std::string meshFile = video ? base + ".mesh" : base + ".glb";
        if (video) writeMeshFile((out / meshFile).string(), mesh);
        else writeGlb((out / meshFile).string(), mesh, {0, 0, 0});
        for (const auto& le : layerEffects) {
            const std::string path = base + "_" + le.suffix + ".png";
            writePng(out / path, le.mask);
            ListedItem* item = plan.item(le.item);
            effects.push_back("{\"id\":\"" + le.id + "\",\"node\":\"layer" + std::to_string(k) + "\",\"mask\":\"" + path + "\"," + le.json +
                              ",\"enabled\":" + (item->enabled ? "true" : "false") + "}");
            item->motion.push_back(le.id);
            report.motionEffects.push_back(le.id);
        }
        writtenLayers.push_back("layer" + std::to_string(k));
        plateAssets << ",\n {\"id\":\"plate" << k << "\",\"kind\":\"image\",\"path\":\"" << base << "_plate.png\",\"alpha\":\"straight\",\"transfer\":\"srgb\"}";
        nodes << ",\n {\"id\":\"layer" << k << "\",\"geometry\":\"mesh\",\"mesh\":\"" << meshFile << "\",\"asset_id\":\"plate" << k << "\",\"uv_space\":";
        if (videoUv)
            nodes << "\"video\",\"plate_rect_px\":[" << num(sp.rect[0]) << ',' << num(sp.rect[1]) << ',' << num(sp.rect[2]) << ',' << num(sp.rect[3])
                  << "],\"dynamic_mask\":\"" << base << "_dynamic.png\",\"dynamic_asset_id\":\"clip\"";
        else nodes << "\"unit\"";
        nodes << ",\"inpaint_mask\":\"" << base << "_inpaint.png\",\"outpaint_mask\":\"" << base << "_outpaint.png\",\"opaque\":false}";
        report.timingsMs["layer" + std::to_string(k)] = msSince(t0);
    }

    // 6. Direction background (SPEC 5.6). 360: the clip (or photo) itself. Otherwise the plate in a
    //    360x180 panorama, the rest continued cylindrically from the frame's edges and graded to
    //    the sky's and the ground's colours.
    t0 = clock::now();
    std::string backgroundAsset;
    if (view.equirect) {
        if (video) backgroundAsset = "clip";
        else {
            const std::string name = o.cylindrical ? "media/background.png" : "media/background" + fs::path(o.imagePath).extension().string();
            if (!o.cylindrical) fs::copy_file(o.imagePath, out / name);
            if (elements) {
                cv::Mat skyMask;
                elementSource[size_t(SceneElement::sky)].convertTo(skyMask, CV_8U, 255.0);
                writePng(out / "media/background_sky.png", skyMask);
            }
            backgroundAsset = " {\"id\":\"background\",\"kind\":\"image\",\"path\":\"" + name + "\",\"projection\":\"equirectangular_360x180\",\"transfer\":\"srgb\"}";
        }
    } else {
        const int PWb = 2048, PHb = 1024;
        cv::Mat pano(PHb, PWb, CV_8UC3), captured(PHb, PWb, CV_8U, cv::Scalar(0)), skyPano(PHb, PWb, CV_8U, cv::Scalar(0));
        // The sky beyond the frame: the segmented sky carried out from the frame's edges, graded to
        // the top rows' sky fraction above the horizon (SPEC 5.6: the sky drifts all around).
        cv::Mat wideSky;
        double topSky = 0;
        if (elements) {
            wideSky = extendEdges(elementC[size_t(SceneElement::sky)], W, H / 2, W, H / 2);
            topSky = cv::mean(elementC[size_t(SceneElement::sky)].rowRange(0, std::max(1, H / 20)))[0];
        }
        cv::Mat topRow, bottomRow;
        cv::reduce(plate.rowRange(0, std::max(1, H / 20)), topRow, 0, cv::REDUCE_AVG, CV_32F);
        cv::reduce(plate.rowRange(H - std::max(1, H / 20), H), bottomRow, 0, cv::REDUCE_AVG, CV_32F);
        const cv::Scalar skyColour = cv::mean(topRow), groundColour = cv::mean(bottomRow);
        const cv::Mat wide = extendEdges(plate, W, H / 2, W, H / 2);
        const double f = view.camera.focalPx(), halfFov = viewHfovDeg * kPi / 360;
        for (int y = 0; y < PHb; ++y)
            for (int x = 0; x < PWb; ++x) {
                const double lon = ((x + 0.5) / PWb - 0.5) * 2 * kPi, lat = (0.5 - (y + 0.5) / PHb) * kPi;
                const Vec3 d{std::cos(lat) * std::sin(lon), std::sin(lat), -std::cos(lat) * std::cos(lon)};
                cv::Vec3b c;
                const auto px = view.camera.pixelOf(d);
                if (px && (*px)[0] >= 0 && (*px)[0] < W && (*px)[1] >= 0 && (*px)[1] < H) {
                    c = plate.at<cv::Vec3b>(int((*px)[1]), int((*px)[0]));
                    captured.at<uint8_t>(y, x) = 255;
                    if (elements) skyPano.at<uint8_t>(y, x) = uint8_t(std::lround(255 * elementC[size_t(SceneElement::sky)].at<float>(int((*px)[1]), int((*px)[0]))));
                } else {
                    const double cu = W / 2.0 + f * std::tan(std::clamp(lon, -1.45, 1.45)), cv_ = H / 2.0 - f * std::tan(std::clamp(lat, -1.2, 1.2));
                    const int wx = std::clamp(int(cu) + W, 0, wide.cols - 1), wy = std::clamp(int(cv_) + H / 2, 0, wide.rows - 1);
                    const cv::Vec3b e = wide.at<cv::Vec3b>(wy, wx);
                    const cv::Scalar g = lat >= 0 ? skyColour : groundColour;
                    const double away = std::clamp((std::abs(lon) - halfFov) / 0.6, 0.0, 1.0);
                    for (int i = 0; i < 3; ++i) c[i] = uint8_t(std::lround(e[i] * (1 - away) + g[i] * away));
                    if (elements) {
                        const double extended = wideSky.at<float>(wy, wx), graded = lat >= 0 ? topSky : 0;
                        skyPano.at<uint8_t>(y, x) = uint8_t(std::lround(255 * std::clamp(extended * (1 - away) + graded * away, 0.0, 1.0)));
                    }
                }
                pano.at<cv::Vec3b>(y, x) = c;
            }
        cv::Mat soft;
        cv::GaussianBlur(pano, soft, {0, 0}, 3);
        soft.copyTo(pano, captured == 0);
        writePng(out / "media/background.png", pano);
        if (elements) {
            cv::GaussianBlur(skyPano, skyPano, {0, 0}, 2);
            writePng(out / "media/background_sky.png", skyPano);
        }
        backgroundAsset = " {\"id\":\"background\",\"kind\":\"image\",\"path\":\"media/background.png\",\"projection\":\"equirectangular_360x180\",\"transfer\":\"srgb\"}";
    }
    report.timingsMs["background"] = msSince(t0);
    if (elements && plan.skyDrift) {
        effects.insert(effects.begin(), std::string("{\"id\":\"clouds\",\"type\":\"sky_drift\",\"node\":\"background\",\"mask\":\"media/background_sky.png\",") +
                                            "\"speed_deg_per_min\":1.5,\"enabled\":" + (plan.skyDriftEnabled ? "true" : "false") + "}");
        report.motionEffects.insert(report.motionEffects.begin(), "clouds");
    }
    if (elements && plan.birds.wanted) {
        std::ostringstream e;
        e << "{\"id\":\"birds\",\"type\":\"particles\",\"kind\":\"birds\",\"count\":" << plan.birds.count << ",\"depth_m\":[" << num(plan.birds.nearM) << ','
          << num(plan.birds.farM) << "],\"enabled\":" << (plan.birds.enabled ? "true" : "false") << '}';
        effects.push_back(e.str());
        report.motionEffects.push_back("birds");
    }
    if (elements && plan.lightDrift) {
        effects.push_back(std::string("{\"id\":\"daylight\",\"type\":\"light_drift\",\"period_min\":30,\"amplitude\":0.04,\"enabled\":") +
                          (plan.lightDriftEnabled ? "true" : "false") + "}");
        report.motionEffects.push_back("daylight");
    }
    if (elements && plan.mist && writtenLayers.size() >= 2) {
        // A candidate only (Off): haze between the two farthest layers.
        effects.push_back("{\"id\":\"haze\",\"type\":\"mist\",\"between\":[\"" + writtenLayers[0] + "\",\"" + writtenLayers[1] + "\"],\"density\":0.1,\"enabled\":false}");
        report.motionEffects.push_back("haze");
    } else if (ListedItem* mist = plan.item("mist")) {
        mist->motion.clear();
        mist->note = "a candidate, but the pack has a single finite layer";
    }
    // Sound (SPEC 5.9 "音の組み立て", 6.8): beds and point sources from the library, copied into the pack.
    std::ostringstream soundAssets;
    std::string soundJson;
    if (elements && !o.soundLibraryPath.empty() && (!plan.beds.empty() || !plan.points.empty())) {
        const SoundLibrary library = loadSoundLibrary(o.soundLibraryPath);
        fs::create_directories(out / "media/sounds");
        std::map<std::string, bool> copied;
        auto take = [&](const SoundLibraryEntry& entry) {
            if (copied.count(entry.id)) return;
            const std::string rel = "media/sounds/" + entry.id + fs::path(entry.file).extension().string();
            fs::copy_file(library.path(entry), out / rel);
            soundAssets << ",\n {\"id\":" << jsonQuote(entry.id) << ",\"kind\":\"audio\",\"path\":" << jsonQuote(rel) << ",\"sha256\":" << jsonQuote(entry.sha256) << '}';
            report.sounds.push_back(entry);
            copied[entry.id] = true;
        };
        std::ostringstream s;
        s << "{\"schema_version\":1,\"seed\":1,\"beds\":[";
        bool first = true;
        for (const auto& b : plan.beds) {
            const auto found = library.find(b.tag, "bed");
            if (found.empty()) {
                plan.item(b.item)->note += (plan.item(b.item)->note.empty() ? "" : "; ") + std::string("no library sound for ") + b.tag;
                continue;
            }
            take(*found.front());
            s << (first ? "\n " : ",\n ") << "{\"id\":" << jsonQuote(b.id) << ",\"asset_id\":" << jsonQuote(found.front()->id) << ",\"gain_db\":" << num(b.gainDb)
              << ",\"wind_gain_db\":" << num(b.windGainDb) << ",\"enabled\":" << (b.enabled ? "true" : "false") << '}';
            first = false;
            report.soundSources.push_back(b.id);
        }
        s << "],\"point_sources\":[";
        first = true;
        for (const auto& p : plan.points) {
            auto found = library.find(p.tag, "point");
            if (found.empty()) {
                plan.item(p.item)->note += (plan.item(p.item)->note.empty() ? "" : "; ") + std::string("no library sound for ") + p.tag;
                continue;
            }
            if (found.size() > size_t(p.variants)) found.resize(size_t(p.variants));
            s << (first ? "\n " : ",\n ") << "{\"id\":" << jsonQuote(p.id) << ",\"asset_ids\":[";
            for (size_t i = 0; i < found.size(); ++i) {
                take(*found[i]);
                s << (i ? "," : "") << jsonQuote(found[i]->id);
            }
            s << ']';
            if (p.linkEffect.empty())
                s << ",\"azimuth_deg\":" << num(p.azimuthDeg) << ",\"elevation_deg\":" << num(p.elevationDeg) << ",\"distance_m\":" << num(std::max(0.5, p.distanceM));
            else s << ",\"link\":{\"effect\":" << jsonQuote(p.linkEffect) << '}';
            s << ",\"gain_db\":" << num(p.gainDb) << ",\"interval_s\":[" << num(p.intervalMinS) << ',' << num(p.intervalMaxS)
              << "],\"enabled\":" << (p.enabled ? "true" : "false") << '}';
            first = false;
            report.soundSources.push_back(p.id);
        }
        s << "]}\n";
        if (!report.soundSources.empty()) {
            soundJson = s.str();
            std::ofstream(out / "sound.json") << soundJson;
            report.approximations.push_back("procedural_sound");
        }
        // Items keep only the sounds that were written.
        for (auto& item : plan.items)
            item.sound.erase(std::remove_if(item.sound.begin(), item.sound.end(),
                                            [&](const std::string& id) { return std::find(report.soundSources.begin(), report.soundSources.end(), id) == report.soundSources.end(); }),
                             item.sound.end());
    } else
        for (auto& item : plan.items) item.sound.clear();
    report.sceneItems = plan.items;
    if (!effects.empty()) {
        // One gentle wind for every effect (SPEC 5.9 phase 1: no wind cues from the image yet).
        std::ofstream m(out / "motion.json");
        m << "{\"schema_version\":1,\"wind\":{\"direction_deg\":90,\"speed\":0.3,\"gust_strength\":0.2,\"seed\":1},\"effects\":[\n";
        for (size_t i = 0; i < effects.size(); ++i) m << ' ' << effects[i] << (i + 1 < effects.size() ? ",\n" : "\n");
        m << "]}\n";
        report.approximations.push_back("procedural_motion");
    }

    // 7. Media, provenance, quality and the manifest.
    if (video) fs::copy_file(o.clipPath, out / "media/clip.mp4");
    if (!o.audioPath.empty()) {
        fs::copy_file(o.audioPath, out / "media/ambience.wav");
        if (!video && durationNs == 0) durationNs = loadAudioClip((out / "media/ambience.wav").string(), 48000, 1ull << 30).durationNs();
    }
    std::ofstream(out / "provenance.json") << (o.provenanceJson.empty() ? "{\"schema_version\":1,\"sources\":[]}" : o.provenanceJson) << '\n';
    report.quality["coverage_ratio"] = view.equirect ? 1.0 : report.coverage.capturedRatio;
    report.quality["parallax_coverage_ratio"] = report.coverage.capturedRatio;
    report.quality["inpainted_ratio"] = visibleSum > 0 ? inpaintSum / visibleSum : 0;
    report.quality["outpainted_ratio"] = visibleSum > 0 ? outpaintSum / visibleSum : 0;
    report.approximations.insert(report.approximations.end(), {"inpainted_disocclusion", "extrapolated_edges", "static_depth"});
    if (view.equirect) report.approximations.push_back("direction_background_without_parallax");
    else if (!report.coverage.deficientSurfaces.empty()) report.approximations.push_back("extrapolated_directions");
    if (o.hfovSource != "metadata" && o.hfovSource != "measured" && o.hfovSource != "specified") report.approximations.push_back("unmeasured_hfov");
    std::ostringstream m;
    // Clips stay manifest v2 (layered_scene_video); photos are image-based D2 (v3, SPEC 6.1, 6.4).
    m << "{\n\"schema_version\":" << (video ? 2 : 3) << ",\"id\":" << jsonQuote(o.packId) << ",\"version\":" << o.version
      << ",\"title\":" << jsonQuote(o.title.empty() ? o.packId : o.title) << ",\n\"representation\":\""
      << (video ? "layered_scene_video" : "layered_scene_image") << "\",\"depth_level\":\"D2\",\"origin\":\"imported\",\"world_units\":\"meters\",\n\"T_W_S\":[";
    for (int r = 0; r < 4; ++r) {
        m << (r ? "," : "") << '[';
        for (int c = 0; c < 4; ++c) m << (c ? "," : "") << num(tws[size_t(r * 4 + c)]);
        m << ']';
    }
    m << "],\n\"source_camera\":{\"hfov_deg\":" << num(o.hfovDeg) << ",\"hfov_source\":" << jsonQuote(o.hfovSource) << "},\n\"supported_eye_volume\":{\"min_m\":["
      << num(volume.min.x) << ',' << num(volume.min.y) << ',' << num(volume.min.z) << "],\"max_m\":[" << num(volume.max.x) << ',' << num(volume.max.y) << ','
      << num(volume.max.z) << "]},\n";
    if (durationNs > 0) m << "\"timeline\":{\"duration_ns\":\"" << durationNs << "\",\"loop\":true,\"loop_trim_last_frame\":false,\"loop_crossfade_ns\":\"0\"},\n";
    m << "\"assets\":[\n";
    bool firstAsset = true;
    if (video) {
        m << " {\"id\":\"clip\",\"kind\":\"video\",\"path\":\"media/clip.mp4\",\"sha256\":\"" << sha256File((out / "media/clip.mp4").string())
          << "\",\"timeline_offset_ns\":\"0\",\"matrix\":\"bt709\",\"range\":\"limited\",\"color_primaries\":\"bt709\",\"transfer\":\"bt709\""
          << (view.equirect ? ",\"projection\":\"equirectangular_360x180\"" : "") << '}';
        firstAsset = false;
    }
    if (!o.audioPath.empty()) {
        m << (firstAsset ? "" : ",\n") << " {\"id\":\"ambience\",\"kind\":\"audio\",\"path\":\"media/ambience.wav\"}";
        firstAsset = false;
    }
    if (backgroundAsset != "clip") {
        m << (firstAsset ? "" : ",\n") << backgroundAsset;
        firstAsset = false;
    }
    m << plateAssets.str() << soundAssets.str() << "\n],\n\"nodes\":[\n {\"id\":\"background\",\"geometry\":\"infinite_direction_background\",\"asset_id\":\""
      << (backgroundAsset == "clip" ? "clip" : "background") << "\"}" << nodes.str() << "\n],\n"
      << "\"quality\":{\"coverage_ratio\":" << num(report.quality["coverage_ratio"]) << ",\"inpainted_ratio\":" << num(report.quality["inpainted_ratio"])
      << ",\"outpainted_ratio\":" << num(report.quality["outpainted_ratio"]) << ",\"scale_source\":\"estimated\",\"approximations\":[";
    for (size_t i = 0; i < report.approximations.size(); ++i) m << (i ? "," : "") << jsonQuote(report.approximations[i]);
    m << "]},\n" << (effects.empty() ? "" : "\"motion_file\":\"motion.json\",\n") << (soundJson.empty() ? "" : "\"sound_file\":\"sound.json\",\n")
      << "\"provenance_file\":\"provenance.json\"\n}\n";
    std::ofstream(out / "manifest.json") << m.str();
    loadPackManifest(out.string()); // never hand over a manifest the Window cannot read
    if (o.rollDeg != 0 && o.debugDir.empty()) fs::remove(imagePath);
    return report;
}

std::string reconstructJson(const ReconstructReport& r) {
    std::ostringstream o;
    o << std::setprecision(6) << "{\"quality\":{";
    bool first = true;
    for (const auto& [k, v] : r.quality) {
        o << (first ? "" : ",") << jsonQuote(k) << ':' << v;
        first = false;
    }
    o << "},\"layer_depths_m\":[";
    for (size_t i = 0; i < r.layerDepthsM.size(); ++i) o << (i ? "," : "") << r.layerDepthsM[i];
    o << "],\"discontinuity_rule\":" << jsonQuote(r.discontinuityRule) << ",\"discontinuity_triangles_dropped\":" << r.discontinuityTrianglesDropped << ",\"coverage\":{\"captured_ratio\":" << r.coverage.capturedRatio
      << ",\"azimuth_deg\":[" << r.coverage.azimuth.minDeg << ',' << r.coverage.azimuth.maxDeg << "],\"elevation_deg\":[" << r.coverage.elevation.minDeg << ','
      << r.coverage.elevation.maxDeg << "],\"deficient_surfaces\":[";
    for (size_t i = 0; i < r.coverage.deficientSurfaces.size(); ++i) o << (i ? "," : "") << jsonQuote(r.coverage.deficientSurfaces[i]);
    o << "],\"surfaces\":[";
    for (size_t i = 0; i < r.coverage.surfaces.size(); ++i) {
        const auto& s = r.coverage.surfaces[i];
        o << (i ? "," : "") << "{\"id\":" << jsonQuote(s.surfaceId) << ",\"azimuth_deg\":[" << s.azimuth.minDeg << ',' << s.azimuth.maxDeg << "],\"elevation_deg\":["
          << s.elevation.minDeg << ',' << s.elevation.maxDeg << "]}";
    }
    o << "],\"layers\":[";
    for (size_t i = 0; i < r.coverage.layers.size(); ++i) {
        const auto& l = r.coverage.layers[i];
        o << (i ? "," : "") << "{\"depth_m\":" << l.depthM << ",\"rect_px\":[" << l.rectPx[0] << ',' << l.rectPx[1] << ',' << l.rectPx[2] << ',' << l.rectPx[3]
          << "],\"reachable\":" << (l.reachable ? "true" : "false") << '}';
    }
    o << "]},\"timings_ms\":{";
    first = true;
    for (const auto& [k, v] : r.timingsMs) {
        o << (first ? "" : ",") << jsonQuote(k) << ':' << v;
        first = false;
    }
    o << "},\"approximations\":[";
    for (size_t i = 0; i < r.approximations.size(); ++i) o << (i ? "," : "") << jsonQuote(r.approximations[i]);
    o << "],\"elements\":{";
    first = true;
    for (const auto& [k, v] : r.elements) {
        o << (first ? "" : ",") << jsonQuote(k) << ':' << v;
        first = false;
    }
    o << "},\"motion_effects\":[";
    for (size_t i = 0; i < r.motionEffects.size(); ++i) o << (i ? "," : "") << jsonQuote(r.motionEffects[i]);
    o << "],\"sound_sources\":[";
    for (size_t i = 0; i < r.soundSources.size(); ++i) o << (i ? "," : "") << jsonQuote(r.soundSources[i]);
    o << "],\"sounds\":[";
    for (size_t i = 0; i < r.sounds.size(); ++i) {
        const auto& s = r.sounds[i];
        o << (i ? "," : "") << "{\"asset_id\":" << jsonQuote(s.id) << ",\"origin\":" << jsonQuote(s.origin) << ",\"license\":" << jsonQuote(s.license)
          << ",\"author\":" << jsonQuote(s.author) << ",\"source\":" << jsonQuote(s.source) << ",\"sha256\":" << jsonQuote(s.sha256) << '}';
    }
    o << "],\"scene_items\":" << sceneItemsJson(r.sceneItems) << '}';
    return o.str();
}

// A direction background (equirectangular, width x width/2) around a picture of horizontal field of
// view hfovDeg seen straight ahead: the picture itself where it reaches, carried out from its edges
// and graded to its top and bottom colours beyond, blurred (planar video and flat photo imports).
static cv::Mat directionBackground(const cv::Mat& frame, double hfovDeg, int width) {
    const SourceCamera cam{frame.cols, frame.rows, hfovDeg};
    const int PW = width, PH = width / 2;
    cv::Mat pano(PH, PW, CV_8UC3);
    const cv::Scalar top = cv::mean(frame.rowRange(0, std::max(1, frame.rows / 10))), bottom = cv::mean(frame.rowRange(frame.rows - std::max(1, frame.rows / 10), frame.rows));
    for (int y = 0; y < PH; ++y)
        for (int x = 0; x < PW; ++x) {
            const double lon = ((x + 0.5) / PW - 0.5) * 2 * kPi, lat = (0.5 - (y + 0.5) / PH) * kPi;
            const double cu = frame.cols / 2.0 + cam.focalPx() * std::tan(std::clamp(lon, -1.45, 1.45)),
                         cv_ = frame.rows / 2.0 - cam.focalPx() * std::tan(std::clamp(lat, -1.2, 1.2));
            const cv::Vec3b e = frame.at<cv::Vec3b>(std::clamp(int(cv_), 0, frame.rows - 1), std::clamp(int(cu), 0, frame.cols - 1));
            const double away = std::clamp((std::abs(lon) - hfovDeg * kPi / 360) / 0.6, 0.0, 1.0);
            const cv::Scalar& g = lat >= 0 ? top : bottom;
            cv::Vec3b c;
            for (int i = 0; i < 3; ++i) c[i] = uint8_t(std::lround(e[i] * (1 - away) + g[i] * away));
            pano.at<cv::Vec3b>(y, x) = c;
        }
    cv::GaussianBlur(pano, pano, {0, 0}, 6.0 * width / 2048);
    return pano;
}

std::string writePlanarPack(const PlanarOptions& o) {
    if (o.clipPath.empty() || o.outputDir.empty() || o.packId.empty()) throw std::invalid_argument("planar: clip, output and id required");
    if (fs::exists(o.outputDir)) throw std::invalid_argument("output directory must be new: " + o.outputDir);
    if (!(o.hfovDeg > 5 && o.hfovDeg < 170) || !(o.distanceM > 0)) throw std::invalid_argument("planar: hfov 5..170 degrees, distance above 0");
    const Screens screens = loadScreens(o.screensPath);
    const VideoInfo info = probeVideo(o.clipPath);
    const fs::path out = o.outputDir;
    fs::create_directories(out / "media");
    fs::copy_file(o.clipPath, out / "media/clip.mp4");
    if (!o.audioPath.empty()) fs::copy_file(o.audioPath, out / "media/ambience.wav");
    // The anchor's width seen from the reference eye against the camera's field of view.
    const Surface* anchor = findSurface(screens, screens.anchorSurfaceId);
    if (!anchor) throw std::runtime_error("planar: no anchor surface");
    const SurfaceFrame f = surfaceFrame(*anchor);
    const Vec3 middle = f.origin + f.axisR * (f.widthM / 2) + f.axisU * (f.heightM / 2);
    const double eyeDistance = portal::dot(screens.layout.referenceEye - middle, f.normal);
    const double fill = 2 * eyeDistance * std::tan(o.hfovDeg * kPi / 360) / f.widthM;
    PackManifest p = planarVideoPack(screens, "media/clip.mp4", info.displayAspect, o.audioPath.empty() ? "" : "media/ambience.wav", info.loopLengthNs, true,
                                     o.distanceM, fill);
    // Around the plane: the first picture carried out from its edges and graded to its top and
    // bottom colours (as an image import's direction background), so no surface shows nothing.
    {
        FrameReader reader(o.clipPath, 640);
        cv::Mat frame;
        int64_t t = 0;
        if (!reader.next(frame, t)) throw std::runtime_error("planar: no picture in " + o.clipPath);
        writePng(out / "media/background.png", directionBackground(frame, o.hfovDeg, 2048));
    }
    const PackNode& n = p.nodes.front();
    std::ostringstream m;
    auto v3 = [&](const Vec3& v) { return "[" + num(v.x) + "," + num(v.y) + "," + num(v.z) + "]"; };
    m << "{\n\"schema_version\":2,\"id\":" << jsonQuote(o.packId) << ",\"version\":" << o.version << ",\"title\":" << jsonQuote(o.title.empty() ? o.packId : o.title)
      << ",\n\"representation\":\"planar_video\",\"depth_level\":\"D0\",\"origin\":\"imported\",\"world_units\":\"meters\",\n"
      << "\"source_camera\":{\"hfov_deg\":" << num(o.hfovDeg) << "},\n"
      << "\"supported_eye_volume\":{\"min_m\":" << v3(p.supportedEyeVolume.min) << ",\"max_m\":" << v3(p.supportedEyeVolume.max) << "},\n"
      << "\"timeline\":{\"duration_ns\":\"" << info.loopLengthNs << "\",\"loop\":true,\"loop_trim_last_frame\":false,\"loop_crossfade_ns\":\"0\"},\n"
      << "\"assets\":[\n {\"id\":\"video\",\"kind\":\"video\",\"path\":\"media/clip.mp4\",\"sha256\":\"" << sha256File((out / "media/clip.mp4").string())
      << "\",\"timeline_offset_ns\":\"0\"}" << (o.audioPath.empty() ? "" : ",\n {\"id\":\"audio\",\"kind\":\"audio\",\"path\":\"media/ambience.wav\"}") 
      << ",\n {\"id\":\"background\",\"kind\":\"image\",\"path\":\"media/background.png\",\"projection\":\"equirectangular_360x180\",\"transfer\":\"srgb\"}\n],\n"
      << "\"nodes\":[\n {\"id\":\"background\",\"geometry\":\"infinite_direction_background\",\"asset_id\":\"background\"},\n {\"id\":\"video_plane\",\"geometry\":\"plane\",\"asset_id\":\"video\",\"corners_m\":{\"bottom_left\":" << v3(n.corners[0])
      << ",\"bottom_right\":" << v3(n.corners[1]) << ",\"top_left\":" << v3(n.corners[2]) << "}}\n],\n"
      << "\"quality\":{\"coverage_ratio\":0,\"inpainted_ratio\":0,\"outpainted_ratio\":0,\"scale_source\":\"unknown\",\"approximations\":[\"planar_video_no_depth\",\"extrapolated_directions\"]},\n"
      << "\"provenance_file\":\"provenance.json\"\n}\n";
    std::ofstream(out / "manifest.json") << m.str();
    std::ofstream(out / "provenance.json") << (o.provenanceJson.empty() ? "{\"schema_version\":1,\"sources\":[]}" : o.provenanceJson) << '\n';
    loadPackManifest(out.string());
    return "{\"depth_level\":\"D0\",\"quality\":{\"coverage_ratio\":0,\"inpainted_ratio\":0,\"outpainted_ratio\":0},\"approximations\":[\"planar_video_no_depth\",\"extrapolated_directions\"],"
           "\"layer_depths_m\":[],\"duration_ns\":" + std::to_string(info.loopLengthNs) + "}";
}

std::string writeFlatPhotoPack(const FlatPhotoOptions& o) {
    if (o.imagePath.empty() || o.outputDir.empty() || o.packId.empty()) throw std::invalid_argument("flat-photo: image, output and id required");
    if (fs::exists(o.outputDir)) throw std::invalid_argument("output directory must be new: " + o.outputDir);
    if (!(o.hfovDeg >= 10 && o.hfovDeg <= 150) || !(o.distanceM >= 1) || std::abs(o.rollDeg) > 10)
        throw std::invalid_argument("flat-photo: hfov 10..150 degrees, distance from 1 m, roll within 10 degrees");
    const Screens screens = loadScreens(o.screensPath);
    cv::Mat photo = readImageFile(o.imagePath, cv::IMREAD_COLOR); // upright (the camera's orientation applied); HEIC on macOS
    if (photo.empty()) throw std::runtime_error("flat-photo: cannot read " + o.imagePath);
    std::vector<std::string> approximations{"flat_photo_no_depth", "extrapolated_directions"};
    if (o.hfovSource != "metadata" && o.hfovSource != "measured" && o.hfovSource != "specified") approximations.push_back("unmeasured_hfov");
    double hfov = o.hfovDeg;
    if (o.rollDeg != 0) { // levelled as the image checks found it (SPEC 5.4): the view narrows by the zoom
        double k = 1;
        photo = levelPhoto(photo, o.rollDeg, cv::INTER_LINEAR, k);
        hfov = 2 * std::atan(k * std::tan(hfov * kPi / 360)) * 180 / kPi;
        approximations.push_back("levelled_horizon");
    }
    if (std::max(photo.cols, photo.rows) > o.maxLongEdge) {
        const double s = double(o.maxLongEdge) / std::max(photo.cols, photo.rows);
        cv::resize(photo, photo, cv::Size(), s, s, cv::INTER_AREA);
    }
    const fs::path out = o.outputDir;
    fs::create_directories(out / "media");
    if (!cv::imwrite((out / "media/photo.jpg").string(), photo, {cv::IMWRITE_JPEG_QUALITY, 95}))
        throw std::runtime_error("flat-photo: cannot write the photo");
    cv::Mat small;
    const double s = 640.0 / std::max(photo.cols, photo.rows);
    cv::resize(photo, small, cv::Size(), std::min(1.0, s), std::min(1.0, s), cv::INTER_AREA);
    writePng(out / "media/background.png", directionBackground(small, hfov, 4096));
    // The plane: distanceM behind the anchor, covering the photo's field of view from the reference eye.
    const Surface* anchor = findSurface(screens, screens.anchorSurfaceId);
    if (!anchor) throw std::runtime_error("flat-photo: no anchor surface");
    const SurfaceFrame f = surfaceFrame(*anchor);
    const Vec3 middle = f.origin + f.axisR * (f.widthM / 2) + f.axisU * (f.heightM / 2);
    const double eyeDistance = portal::dot(screens.layout.referenceEye - middle, f.normal);
    if (!(eyeDistance > 0)) throw std::runtime_error("flat-photo: the reference eye is behind the anchor surface");
    const double fill = 2 * eyeDistance * std::tan(hfov * kPi / 360) / f.widthM;
    const PackManifest geometry = planarVideoPack(screens, "media/photo.jpg", double(photo.cols) / photo.rows, "", 1, true, o.distanceM, fill);
    const PackNode& n = geometry.nodes.front();
    std::ostringstream m;
    auto v3 = [&](const Vec3& v) { return "[" + num(v.x) + "," + num(v.y) + "," + num(v.z) + "]"; };
    auto list = [&](const std::vector<std::string>& items) {
        std::string t;
        for (size_t i = 0; i < items.size(); ++i) t += (i ? "," : "") + jsonQuote(items[i]);
        return "[" + t + "]";
    };
    m << "{\n\"schema_version\":4,\"id\":" << jsonQuote(o.packId) << ",\"version\":" << o.version << ",\"title\":" << jsonQuote(o.title.empty() ? o.packId : o.title)
      << ",\n\"representation\":\"planar_image\",\"depth_level\":\"D0\",\"origin\":\"imported\",\"world_units\":\"meters\",\n"
      << "\"experience\":{\"mode\":\"window\"},\"eye_z_mode\":\"fixed\",\n"
      << "\"source_camera\":{\"hfov_deg\":" << num(hfov) << "},\n"
      << "\"supported_eye_volume\":{\"min_m\":" << v3(geometry.supportedEyeVolume.min) << ",\"max_m\":" << v3(geometry.supportedEyeVolume.max) << "},\n"
      << "\"assets\":[\n {\"id\":\"photo\",\"kind\":\"image\",\"path\":\"media/photo.jpg\",\"transfer\":\"srgb\"},\n"
      << " {\"id\":\"background\",\"kind\":\"image\",\"path\":\"media/background.png\",\"projection\":\"equirectangular_360x180\",\"transfer\":\"srgb\"}\n],\n"
      << "\"nodes\":[\n {\"id\":\"background\",\"geometry\":\"infinite_direction_background\",\"asset_id\":\"background\"},\n {\"id\":\"photo\",\"geometry\":\"plane\",\"asset_id\":\"photo\",\"corners_m\":{\"bottom_left\":"
      << v3(n.corners[0]) << ",\"bottom_right\":" << v3(n.corners[1]) << ",\"top_left\":" << v3(n.corners[2]) << "}}\n],\n"
      << "\"quality\":{\"coverage_ratio\":0,\"inpainted_ratio\":0,\"outpainted_ratio\":0,\"scale_source\":\"unknown\",\"approximations\":" << list(approximations) << "},\n"
      << "\"provenance_file\":\"provenance.json\"\n}\n";
    std::ofstream(out / "manifest.json") << m.str();
    std::ofstream(out / "provenance.json") << (o.provenanceJson.empty() ? "{\"schema_version\":1,\"sources\":[]}" : o.provenanceJson) << '\n';
    loadPackManifest(out.string());
    return "{\"depth_level\":\"D0\",\"quality\":{\"coverage_ratio\":0,\"inpainted_ratio\":0,\"outpainted_ratio\":0" +
           std::string(o.rollDeg != 0 ? ",\"roll_corrected_deg\":" + num(o.rollDeg) : "") + "},\"approximations\":" + list(approximations) +
           ",\"layer_depths_m\":[" + num(o.distanceM) + "],\"hfov_deg\":" + num(hfov) + ",\"photo_px\":[" + std::to_string(photo.cols) + "," +
           std::to_string(photo.rows) + "]}";
}

} // namespace madoverse
