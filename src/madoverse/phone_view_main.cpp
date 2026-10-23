// madoverse-phone-view: what the phone's camera would see of the screens (the stereo mode, SPEC
// 10.7): the pictures madoverse-window --render-preview drew for one eye, put onto a pinhole camera
// at that eye by one homography per screen (a screen is a plane), over a dark room with the
// screens' bezels. A synthetic picture to look at, not a measurement (SPEC 0.5).
//
//   madoverse-phone-view --screens SCREENS --preview DIR [--point NAME] --eye X,Y,Z --look X,Y,Z
//                        [--up X,Y,Z] [--hfov DEG] [--size WxH] [--reticle] [--label TEXT] --output OUT.png
//   madoverse-phone-view --montage OUT.png [--columns N] IN.png...
//
// DIR is the --render-preview output (DIR/<point>/<surface>.png; the point of a single --eye is eye0).
// The camera looks from --eye at --look with --up the top of the picture (default +Y), the horizontal
// field of view --hfov (default 67 degrees, about an iPhone's wide camera) and --size (default 1440x1080).
#include "madoverse/geometry.hpp"
#include "madoverse/trick.hpp"
#include "portal/opencv_compat.hpp"

#include <opencv2/core.hpp>
#include <opencv2/imgcodecs.hpp>
#include <opencv2/imgproc.hpp>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

namespace fs = std::filesystem;
using portal::Vec3;

namespace {

Vec3 parseVec(const std::string& text) {
    Vec3 v;
    char tail = 0;
    if (std::sscanf(text.c_str(), "%lf,%lf,%lf%c", &v.x, &v.y, &v.z, &tail) != 3 || !portal::finite(v)) throw std::runtime_error("expected X,Y,Z: " + text);
    return v;
}

int montage(const std::vector<std::string>& inputs, const std::string& output, int columns) {
    if (inputs.empty()) throw std::runtime_error("--montage needs pictures");
    std::vector<cv::Mat> images;
    for (const auto& path : inputs) {
        cv::Mat m = cv::imread(path, cv::IMREAD_COLOR);
        if (m.empty()) throw std::runtime_error("cannot read " + path);
        images.push_back(m);
    }
    const int w = images[0].cols, h = images[0].rows, gap = 8;
    const int rows = int((images.size() + size_t(columns) - 1) / size_t(columns));
    cv::Mat sheet(rows * h + (rows + 1) * gap, columns * w + (columns + 1) * gap, CV_8UC3, cv::Scalar(255, 255, 255));
    for (size_t i = 0; i < images.size(); ++i) {
        cv::Mat m;
        cv::resize(images[i], m, {w, h}, 0, 0, cv::INTER_AREA);
        const int r = int(i) / columns, c = int(i) % columns;
        m.copyTo(sheet(cv::Rect(gap + c * (w + gap), gap + r * (h + gap), w, h)));
    }
    if (!cv::imwrite(output, sheet)) throw std::runtime_error("cannot write " + output);
    return 0;
}

} // namespace

int main(int argc, char** argv) {
    try {
        std::string screensPath, previewDir, point = "eye0", output, label, montageOut;
        Vec3 eye, look, up{0, 1, 0};
        bool haveEye = false, haveLook = false, reticle = false;
        double hfov = 67;
        int width = 1440, height = 1080, columns = 3;
        std::vector<std::string> inputs;
        for (int i = 1; i < argc; ++i) {
            const std::string key = argv[i];
            if (key == "--help" || key == "-h") {
                std::cout << "usage: madoverse-phone-view --screens SCREENS --preview DIR [--point NAME] --eye X,Y,Z --look X,Y,Z [--up X,Y,Z] [--hfov DEG] [--size WxH] "
                             "[--reticle] [--label TEXT] --output OUT.png\n       madoverse-phone-view --montage OUT.png [--columns N] IN.png...\n";
                return 0;
            }
            if (key == "--reticle") {
                reticle = true;
                continue;
            }
            if (!montageOut.empty() && key.rfind("--", 0) != 0) {
                inputs.push_back(key);
                continue;
            }
            if (i + 1 >= argc) throw std::runtime_error("missing value for " + key);
            const std::string v = argv[++i];
            if (key == "--screens") screensPath = v;
            else if (key == "--preview") previewDir = v;
            else if (key == "--point") point = v;
            else if (key == "--eye") eye = parseVec(v), haveEye = true;
            else if (key == "--look") look = parseVec(v), haveLook = true;
            else if (key == "--up") up = parseVec(v);
            else if (key == "--hfov") hfov = std::stod(v);
            else if (key == "--size") {
                if (std::sscanf(v.c_str(), "%dx%d", &width, &height) != 2 || width < 16 || height < 16 || width > 8192 || height > 8192)
                    throw std::runtime_error("--size takes WxH");
            } else if (key == "--label") label = v;
            else if (key == "--output") output = v;
            else if (key == "--montage") montageOut = v;
            else if (key == "--columns") columns = std::max(1, std::stoi(v));
            else throw std::runtime_error("unknown option " + key);
        }
        if (!montageOut.empty()) return montage(inputs, montageOut, columns);
        if (screensPath.empty() || previewDir.empty() || output.empty() || !haveEye || !haveLook || !(hfov > 1 && hfov < 170))
            throw std::runtime_error("needs --screens, --preview, --eye, --look and --output (madoverse-phone-view --help)");
        const madoverse::Screens screens = madoverse::loadScreens(screensPath);
        const madoverse::TrickCamera camera = madoverse::TrickCamera::lookAt(eye, look, up, hfov, width, height);
        cv::Mat picture(height, width, CV_8UC3, cv::Scalar(46, 42, 40)); // a dim room
        // Draw the screens far to near so a nearer one covers a farther one.
        std::vector<std::pair<double, const portal::Surface*>> order;
        for (const auto& s : screens.layout.surfaces)
            if (s.enabled) order.push_back({portal::length((s.b + s.c) / 2.0 - eye), &s});
        std::sort(order.begin(), order.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
        int drawn = 0;
        for (const auto& [distance, s] : order) {
            const madoverse::SurfaceFrame f = madoverse::surfaceFrame(*s);
            if (portal::dot(eye - f.origin, f.normal) <= screens.layout.minEyeDistance) continue; // its back: not seen
            const Vec3 d = s->b + (s->c - s->a);
            // A quad in W, cut by the camera's near plane (1 cm) and projected; empty when all of it is behind.
            auto projected = [&](const std::vector<Vec3>& quad) {
                std::vector<Vec3> kept;
                for (size_t i = 0; i < quad.size(); ++i) {
                    const Vec3& p = quad[i];
                    const Vec3& q = quad[(i + 1) % quad.size()];
                    const double dp = portal::dot(p - eye, camera.forward) - 0.01, dq = portal::dot(q - eye, camera.forward) - 0.01;
                    if (dp >= 0) kept.push_back(p);
                    if ((dp >= 0) != (dq >= 0)) kept.push_back(p + (q - p) * (dp / (dp - dq)));
                }
                std::vector<cv::Point2d> out;
                for (const auto& p : kept) {
                    cv::Point2d x;
                    if (camera.project(p, x)) out.push_back(x);
                }
                return out;
            };
            auto fill = [&](cv::Mat& target, const std::vector<cv::Point2d>& polygon, const cv::Scalar& colour) {
                std::vector<cv::Point> poly;
                for (const auto& p : polygon) poly.push_back({int(std::lround(p.x * 16)), int(std::lround(p.y * 16))});
                if (poly.size() >= 3) cv::fillConvexPoly(target, poly, colour, cv::LINE_AA, 4);
            };
            // The bezel: 1 cm around the active area, a little lighter than the room.
            const Vec3 r = f.axisR * 0.01, u = f.axisU * 0.01;
            const std::vector<cv::Point2d> bezel = projected({s->a - r - u, s->b + r - u, d + r + u, s->c - r + u});
            const std::vector<cv::Point2d> active = projected({s->a, s->b, d, s->c});
            if (active.size() < 3) continue;
            fill(picture, bezel, cv::Scalar(20, 20, 22));
            const fs::path file = fs::path(previewDir) / point / (s->id + ".png");
            const cv::Mat screen = cv::imread(file.string(), cv::IMREAD_COLOR);
            if (screen.empty()) {
                std::cerr << "madoverse-phone-view: no picture for surface " << s->id << " (" << file.string() << "), drawn dark\n";
                continue;
            }
            // The screen is a plane: one homography from its picture (row 0 is the top edge c-d) to the camera,
            // fitted to the points of a 5 x 5 grid on the screen that lie in front of the camera.
            std::vector<cv::Point2f> from, to;
            for (int j = 0; j < 5; ++j)
                for (int i = 0; i < 5; ++i) {
                    const double uu = i / 4.0, vv = j / 4.0;
                    const Vec3 p = s->a + (s->b - s->a) * uu + (s->c - s->a) * vv;
                    cv::Point2d x;
                    if (portal::dot(p - eye, camera.forward) < 0.01 || !camera.project(p, x)) continue;
                    from.push_back(cv::Point2f(float(uu * screen.cols), float((1 - vv) * screen.rows)));
                    to.push_back(cv::Point2f(float(x.x), float(x.y)));
                }
            if (from.size() < 4) continue;
            const cv::Mat h = cv::findHomography(from, to, 0);
            if (h.empty()) continue;
            cv::Mat warped, mask(picture.size(), CV_8UC1, cv::Scalar(0));
            cv::warpPerspective(screen, warped, h, picture.size(), cv::INTER_LINEAR, cv::BORDER_CONSTANT);
            fill(mask, active, cv::Scalar(255));
            cv::threshold(mask, mask, 127, 255, cv::THRESH_BINARY);
            warped.copyTo(picture, mask);
            ++drawn;
        }
        if (reticle) {
            const cv::Point c(width / 2, height / 2);
            const int r = std::min(width, height) / 28;
            for (const auto& colour : {cv::Scalar(0, 0, 0), cv::Scalar(255, 255, 255)}) {
                const int t = colour[0] == 0 ? 4 : 2;
                cv::circle(picture, c, r, colour, t, cv::LINE_AA);
                cv::line(picture, c - cv::Point(r * 2, 0), c - cv::Point(r + r / 3, 0), colour, t, cv::LINE_AA);
                cv::line(picture, c + cv::Point(r + r / 3, 0), c + cv::Point(r * 2, 0), colour, t, cv::LINE_AA);
                cv::line(picture, c - cv::Point(0, r * 2), c - cv::Point(0, r + r / 3), colour, t, cv::LINE_AA);
                cv::line(picture, c + cv::Point(0, r + r / 3), c + cv::Point(0, r * 2), colour, t, cv::LINE_AA);
            }
        }
        if (!label.empty()) {
            // ASCII only (OpenCV's Hershey fonts).
            const double scale = height / 900.0;
            cv::putText(picture, label, {int(20 * scale), int(48 * scale)}, cv::FONT_HERSHEY_SIMPLEX, 1.1 * scale, cv::Scalar(0, 0, 0), int(5 * scale), cv::LINE_AA);
            cv::putText(picture, label, {int(20 * scale), int(48 * scale)}, cv::FONT_HERSHEY_SIMPLEX, 1.1 * scale, cv::Scalar(255, 255, 255), int(2 * scale), cv::LINE_AA);
        }
        fs::create_directories(fs::absolute(output).parent_path());
        if (!cv::imwrite(output, picture)) throw std::runtime_error("cannot write " + output);
        std::cout << "{\"output\":\"" << output << "\",\"screens_drawn\":" << drawn << "}\n";
        return drawn > 0 ? 0 : 2;
    } catch (const std::exception& e) {
        std::cerr << "madoverse-phone-view: " << e.what() << "\n";
        return 1;
    }
}
