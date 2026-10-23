// The phone app's marker detector on synthetic camera images (SPEC T64, automated part; docs/madoverse/phone-app.md).
//
// The markers are the PNGs of `madoverse-make-markers` (one cell = 40 px, a white quiet zone of one cell). Each is
// placed as a 3D square in front of a pinhole camera like the iPhone's wide camera (1920×1440, fx 1450 px): the
// corners' projection gives a homography, the image is drawn at twice the resolution with 4×4 samples per pixel,
// reduced by area, blurred (σ 0.6 px), given noise (σ 2 levels) and uneven light, with clutter around the markers.
// The same ArucoCore.cpp and MDVArucoDetector.mm as the app (through a CVPixelBuffer in 420f) find the markers;
// the test compares ids and corners with the truth.
//
// Usage: detector_synthetic_test <directory with marker-<id>.png> [--frames N]
#import <CoreVideo/CoreVideo.h>
#import <Foundation/Foundation.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <map>
#include <random>
#include <string>
#include <vector>

#include <opencv2/core.hpp>
#include <opencv2/imgcodecs.hpp>
#include <opencv2/imgproc.hpp>

#include "../MadoversePhone/Detection/ArucoCore.hpp"
#import "../MadoversePhone/Detection/MDVArucoDetector.h"

namespace {

constexpr int kWidth = 1920, kHeight = 1440;
constexpr double kF = 1450, kCx = 959.5, kCy = 719.5;

struct Truth {
    int id;
    cv::Point2d corners[4];  // final image, pixel centres at integers
    double side;              // mean side in px
    double tiltDeg;
};

struct Scene {
    cv::Mat grey;
    std::vector<Truth> truth;
};

// The homography taking the four src points to dst (core only: OpenCV 5 moved getPerspectiveTransform to geometry).
cv::Matx33d homography(const cv::Point2f src[4], const cv::Point2f dst[4]) {
    cv::Matx<double, 8, 8> a;
    cv::Matx<double, 8, 1> b;
    for (int i = 0; i < 4; ++i) {
        const double x = src[i].x, y = src[i].y, u = dst[i].x, v = dst[i].y;
        const double r0[8] = {x, y, 1, 0, 0, 0, -u * x, -u * y};
        const double r1[8] = {0, 0, 0, x, y, 1, -v * x, -v * y};
        for (int k = 0; k < 8; ++k) {
            a(2 * i, k) = r0[k];
            a(2 * i + 1, k) = r1[k];
        }
        b(2 * i) = u;
        b(2 * i + 1) = v;
    }
    cv::Matx<double, 8, 1> h;
    cv::solve(a, b, h, cv::DECOMP_LU);
    return {h(0), h(1), h(2), h(3), h(4), h(5), h(6), h(7), 1};
}

double meanSide(const cv::Point2d c[4]) {
    double s = 0;
    for (int k = 0; k < 4; ++k) s += cv::norm(c[k] - c[(k + 1) % 4]);
    return s / 4;
}

cv::Matx33d rotation(double yaw, double pitch, double roll) {
    const cv::Matx33d ry(std::cos(yaw), 0, std::sin(yaw), 0, 1, 0, -std::sin(yaw), 0, std::cos(yaw));
    const cv::Matx33d rx(1, 0, 0, 0, std::cos(pitch), -std::sin(pitch), 0, std::sin(pitch), std::cos(pitch));
    const cv::Matx33d rz(std::cos(roll), -std::sin(roll), 0, std::sin(roll), std::cos(roll), 0, 0, 0, 1);
    return rz * rx * ry;
}

Scene makeScene(const std::map<int, cv::Mat>& pngs, std::mt19937& rng, int count) {
    std::uniform_real_distribution<double> u(0, 1);
    // Background at 2x: uneven light and clutter (rectangles and lines of random grey).
    cv::Mat big(kHeight * 2, kWidth * 2, CV_32F);
    const double phase = u(rng) * 6.28;
    for (int y = 0; y < big.rows; ++y) {
        float* row = big.ptr<float>(y);
        for (int x = 0; x < big.cols; ++x) row[x] = float(125 + 35 * std::sin(x / 610.0 + phase) * std::cos(y / 470.0));
    }
    for (int i = 0; i < 40; ++i) {
        const cv::Point a(int(u(rng) * big.cols), int(u(rng) * big.rows));
        const cv::Point b = a + cv::Point(int((u(rng) - 0.5) * 500), int((u(rng) - 0.5) * 500));
        if (i % 2) cv::rectangle(big, a, b, cv::Scalar(30 + u(rng) * 190), cv::FILLED);
        else cv::line(big, a, b, cv::Scalar(30 + u(rng) * 190), 2 + int(u(rng) * 10));
    }

    Scene scene;
    std::vector<cv::Rect> used;
    std::vector<int> ids;
    for (const auto& kv : pngs) ids.push_back(kv.first);
    std::shuffle(ids.begin(), ids.end(), rng);
    for (int attempt = 0; attempt < 400 && int(scene.truth.size()) < count; ++attempt) {
        const int id = ids[scene.truth.size() % ids.size()];
        const double side = 20 + std::pow(u(rng), 1.5) * 150;  // more small markers than large ones
        const double tilt = u(rng) * 60 * M_PI / 180, azimuth = u(rng) * 2 * M_PI, roll = u(rng) * 2 * M_PI;
        const cv::Matx33d r = rotation(tilt * std::cos(azimuth), tilt * std::sin(azimuth), roll);
        const double a = 0.015, z = kF * 2 * a / side;
        const double u0 = 120 + u(rng) * (kWidth - 240), v0 = 120 + u(rng) * (kHeight - 240);
        const cv::Vec3d t((u0 - kCx) * z / kF, (v0 - kCy) * z / kF, z);
        const cv::Vec3d local[4] = {{-a, -a, 0}, {a, -a, 0}, {a, a, 0}, {-a, a, 0}};
        Truth truth{id, {}, 0, tilt * 180 / M_PI};
        bool inside = true;
        for (int k = 0; k < 4; ++k) {
            const cv::Vec3d p = r * local[k] + t;
            truth.corners[k] = {kF * p[0] / p[2] + kCx, kF * p[1] / p[2] + kCy};
            inside = inside && truth.corners[k].x > 12 && truth.corners[k].y > 12 && truth.corners[k].x < kWidth - 13 &&
                     truth.corners[k].y < kHeight - 13;
        }
        if (!inside) continue;
        truth.side = meanSide(truth.corners);
        // The quiet zone (one cell = side / 6) must not touch another marker.
        double x0 = 1e9, y0 = 1e9, x1 = -1e9, y1 = -1e9;
        for (const auto& c : truth.corners) {
            x0 = std::min(x0, c.x);
            y0 = std::min(y0, c.y);
            x1 = std::max(x1, c.x);
            y1 = std::max(y1, c.y);
        }
        cv::Rect box(int(std::floor(x0)), int(std::floor(y0)), int(std::ceil(x1) - std::floor(x0)) + 1, int(std::ceil(y1) - std::floor(y0)) + 1);
        const int pad = int(truth.side / 3) + 4;
        box = cv::Rect(box.x - pad, box.y - pad, box.width + 2 * pad, box.height + 2 * pad);
        bool overlaps = false;
        for (const cv::Rect& other : used) overlaps = overlaps || (box & other).area() > 0;
        if (overlaps) continue;
        used.push_back(box);

        // Black square of the PNG (pixel centres): 39.5 ... 279.5. In the 2x image: 2q + 0.5.
        const cv::Point2f src[4] = {{39.5f, 39.5f}, {279.5f, 39.5f}, {279.5f, 279.5f}, {39.5f, 279.5f}};
        cv::Point2f dst[4];
        for (int k = 0; k < 4; ++k) dst[k] = cv::Point2f(float(2 * truth.corners[k].x + 0.5), float(2 * truth.corners[k].y + 0.5));
        const cv::Matx33d inverse = homography(src, dst).inv();
        const cv::Mat& png = pngs.at(id);
        const double black = 25 + u(rng) * 20, white = 200 + u(rng) * 40;
        const cv::Rect area = cv::Rect(box.x * 2, box.y * 2, box.width * 2, box.height * 2) & cv::Rect(0, 0, big.cols, big.rows);
        for (int y = area.y; y < area.y + area.height; ++y) {
            float* row = big.ptr<float>(y);
            for (int x = area.x; x < area.x + area.width; ++x) {
                double sum = 0;
                int hits = 0;
                for (int sy = 0; sy < 4; ++sy) {
                    for (int sx = 0; sx < 4; ++sx) {
                        const cv::Vec3d p = inverse * cv::Vec3d(x - 0.375 + sx * 0.25, y - 0.375 + sy * 0.25, 1);
                        const int px = int(std::lround(p[0] / p[2])), py = int(std::lround(p[1] / p[2]));
                        if (px < 0 || py < 0 || px >= png.cols || py >= png.rows) continue;
                        sum += black + (white - black) * png.at<uchar>(py, px) / 255.0;
                        ++hits;
                    }
                }
                if (hits == 16) row[x] = float(sum / 16);
                else if (hits > 0) row[x] = float((sum + row[x] * (16 - hits)) / 16);
            }
        }
        scene.truth.push_back(truth);
    }
    cv::Mat small;
    cv::resize(big, small, cv::Size(kWidth, kHeight), 0, 0, cv::INTER_AREA);
    cv::GaussianBlur(small, small, cv::Size(0, 0), 0.6);
    cv::Mat noise(small.size(), CV_32F);
    cv::randn(noise, 0, 2);
    small += noise;
    small.convertTo(scene.grey, CV_8U);
    return scene;
}

/// The image in a 420f pixel buffer with a padded row stride, as the camera delivers it.
CVPixelBufferRef makePixelBuffer(const cv::Mat& grey) {
    CVPixelBufferRef buffer = nullptr;
    NSDictionary* attributes = @{(id)kCVPixelBufferIOSurfacePropertiesKey: @{}};
    CVPixelBufferCreate(kCFAllocatorDefault, grey.cols, grey.rows, kCVPixelFormatType_420YpCbCr8BiPlanarFullRange,
                        (__bridge CFDictionaryRef)attributes, &buffer);
    CVPixelBufferLockBaseAddress(buffer, 0);
    auto* y = static_cast<uint8_t*>(CVPixelBufferGetBaseAddressOfPlane(buffer, 0));
    const size_t stride = CVPixelBufferGetBytesPerRowOfPlane(buffer, 0);
    for (int r = 0; r < grey.rows; ++r) std::memcpy(y + r * stride, grey.ptr(r), grey.cols);
    auto* uv = static_cast<uint8_t*>(CVPixelBufferGetBaseAddressOfPlane(buffer, 1));
    std::memset(uv, 128, CVPixelBufferGetBytesPerRowOfPlane(buffer, 1) * CVPixelBufferGetHeightOfPlane(buffer, 1));
    CVPixelBufferUnlockBaseAddress(buffer, 0);
    return buffer;
}

double percentile(std::vector<double> v, double p) {
    if (v.empty()) return NAN;
    std::sort(v.begin(), v.end());
    return v[std::min(v.size() - 1, size_t(p * (v.size() - 1) + 0.5))];
}

struct Result {
    int truthLarge = 0, foundLarge = 0;  // markers with a side of 25 px or more
    int truthSmall = 0, foundSmall = 0;  // 20-25 px
    int wrong = 0;                       // an id that is not there, or the corners of another marker
    std::vector<double> cornerErrors;
    std::vector<double> ms;
};

}  // namespace

int main(int argc, char** argv) {
    @autoreleasepool {
        if (argc < 2) {
            std::fprintf(stderr, "usage: %s <markers dir> [--frames N]\n", argv[0]);
            return 2;
        }
        int frames = 40;
        for (int i = 2; i + 1 < argc; ++i) if (std::string(argv[i]) == "--frames") frames = std::atoi(argv[i + 1]);
        std::map<int, cv::Mat> pngs;
        for (int id = 0; id < 50; ++id) {
            cv::Mat m = cv::imread(std::string(argv[1]) + "/marker-" + std::to_string(id) + ".png", cv::IMREAD_GRAYSCALE);
            if (!m.empty()) pngs[id] = m;
        }
        if (pngs.empty() || pngs.begin()->second.cols != 320) {
            std::fprintf(stderr, "no 320x320 marker PNGs in %s\n", argv[1]);
            return 2;
        }
        std::printf("OpenCV %s, %zu marker images, %d frames of %dx%d\n", mdvphone::ArucoCore::openCVVersion().c_str(),
                    pngs.size(), frames, kWidth, kHeight);
        bool ok = mdvphone::ArucoCore::available() && [MDVArucoDetector isAvailable];
        ok = ok && [[MDVArucoDetector alloc] initWithDictionary:@"qr" fast:NO] == nil;
        ok = ok && [[MDVArucoDetector alloc] initWithDictionary:@"aruco_4x4_50" fast:NO] != nil;
        std::printf("detector available, unknown dictionary refused: %s\n", ok ? "pass" : "FAIL");

        std::mt19937 rng(20261023);
        std::vector<Scene> scenes;
        for (int i = 0; i < frames; ++i) scenes.push_back(makeScene(pngs, rng, 12));

        for (const bool fast : {false, true}) {
            MDVArucoDetector* detector = [[MDVArucoDetector alloc] initWithDictionary:@"aruco_4x4_50" fast:fast];
            Result r;
            std::vector<int32_t> ids(64);
            std::vector<float> corners(64 * 8);
            for (const Scene& scene : scenes) {
                CVPixelBufferRef buffer = makePixelBuffer(scene.grey);
                const auto t0 = std::chrono::steady_clock::now();
                const NSInteger n = [detector detectInPixelBuffer:buffer ids:ids.data() corners:corners.data() capacity:64];
                r.ms.push_back(std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count());
                CVPixelBufferRelease(buffer);
                std::vector<bool> matched(scene.truth.size(), false);
                for (NSInteger i = 0; i < n; ++i) {
                    int best = -1;
                    for (size_t j = 0; j < scene.truth.size(); ++j) if (scene.truth[j].id == ids[i] && !matched[j]) best = int(j);
                    double worst = 0;
                    std::vector<double> errors;
                    if (best >= 0) {
                        for (int k = 0; k < 4; ++k) {
                            const double e = cv::norm(cv::Point2d(corners[i * 8 + k * 2], corners[i * 8 + k * 2 + 1]) - scene.truth[best].corners[k]);
                            errors.push_back(e);
                            worst = std::max(worst, e);
                        }
                    }
                    if (best < 0 || worst > 3) {
                        ++r.wrong;
                        continue;
                    }
                    matched[best] = true;
                    r.cornerErrors.insert(r.cornerErrors.end(), errors.begin(), errors.end());
                }
                for (size_t j = 0; j < scene.truth.size(); ++j) {
                    const bool large = scene.truth[j].side >= 25;
                    (large ? r.truthLarge : r.truthSmall) += 1;
                    if (matched[j]) (large ? r.foundLarge : r.foundSmall) += 1;
                }
            }
            const double rate = r.truthLarge ? double(r.foundLarge) / r.truthLarge : 0;
            const double median = percentile(r.cornerErrors, 0.5), p95 = percentile(r.cornerErrors, 0.95);
            const double maxError = r.cornerErrors.empty() ? NAN : *std::max_element(r.cornerErrors.begin(), r.cornerErrors.end());
            // The app uses the default search; the faster ArUco 3 search is only reported (it misses small markers).
            const bool pass = r.wrong == 0 && (fast || (rate >= 0.95 && median <= 0.3 && p95 <= 0.7));
            std::printf("%s: found %d/%d (side >= 25 px, %.1f%%) and %d/%d (20-25 px); wrong ids or corners %d; "
                        "corner error median %.3f px, p95 %.3f px, max %.3f px; time median %.1f ms, max %.1f ms (this Mac): %s\n",
                        fast ? "fast (ArUco 3)" : "default", r.foundLarge, r.truthLarge, 100 * rate, r.foundSmall, r.truthSmall,
                        r.wrong, median, p95, maxError, percentile(r.ms, 0.5), percentile(r.ms, 1.0),
                        fast ? (r.wrong == 0 ? "reported (no wrong ids)" : "FAIL (wrong ids)") : (pass ? "pass" : "FAIL"));
            ok = ok && pass;
        }

        // A frame with clutter and no markers finds nothing.
        {
            MDVArucoDetector* detector = [[MDVArucoDetector alloc] initWithDictionary:@"aruco_4x4_50" fast:NO];
            std::mt19937 rng2(7);
            Scene empty = makeScene({{0, pngs.begin()->second}}, rng2, 0);
            std::vector<int32_t> ids(64);
            std::vector<float> corners(64 * 8);
            CVPixelBufferRef buffer = makePixelBuffer(empty.grey);
            const NSInteger n = [detector detectInPixelBuffer:buffer ids:ids.data() corners:corners.data() capacity:64];
            CVPixelBufferRelease(buffer);
            const bool pass = n == 0;
            std::printf("frame with clutter and no markers: %ld found: %s\n", long(n), pass ? "pass" : "FAIL");
            ok = ok && pass;
        }
        std::printf("%s\n", ok ? "PASS" : "FAIL");
        return ok ? 0 : 1;
    }
}
