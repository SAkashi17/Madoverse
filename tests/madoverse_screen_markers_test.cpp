// Markers shown on the screens (stereo mode, the user's decision of 2026-10-26; screen_markers.hpp,
// SPEC 10.7): the Window's own bit table against OpenCV's dictionary, where the markers sit on each
// surface, the picture the Window draws found by OpenCV's detector, and the phone's pose solved from
// a synthetic photograph of two screens. Software results, never a real phone's pass (SPEC 0.5).
#include "madoverse/aruco.hpp"
#include "madoverse/marker_pose.hpp"
#include "madoverse/screen_markers.hpp"

#include <opencv2/calib3d.hpp>
#include <opencv2/imgproc.hpp>

#include <algorithm>
#include <bitset>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <unistd.h>
#include <vector>

using namespace madoverse;
namespace fs = std::filesystem;

namespace {

int checks = 0;
const std::string root = PORTAL_RESOURCE_ROOT;

void expect(bool condition, const std::string& message) {
    ++checks;
    if (!condition) throw std::runtime_error(message);
}

template <class F>
void expectThrows(F f, const std::string& fragment, const std::string& message) {
    ++checks;
    try {
        f();
    } catch (const std::exception& e) {
        if (std::string(e.what()).find(fragment) == std::string::npos)
            throw std::runtime_error(message + ": unexpected error '" + e.what() + "'");
        return;
    }
    throw std::runtime_error(message + ": no error");
}

std::string fixed(double v, int digits) {
    std::ostringstream o;
    o << std::fixed << std::setprecision(digits) << v;
    return o.str();
}

Surface surface(const std::string& id, Vec3 a, Vec3 b, Vec3 c, int width, int height) {
    Surface s;
    s.id = id;
    s.a = a;
    s.b = b;
    s.c = c;
    s.outputWidth = width;
    s.outputHeight = height;
    return s;
}

// The trial of 2026-10-25 (docs/madoverse/stereo-displays.md): a MacBook Pro 14 in front (A, facing +Z)
// and an iPad Air beside it on the right (B, facing +X), in output points as the displays report them;
// A's right edge and B's left edge are the seam (without it: four markers on each).
Screens twoScreens(bool seam = true) {
    Screens s;
    s.layout.calibrationStatus = "approximate";
    s.layout.surfaces.push_back(surface("A", {-0.1512, -0.0982, 0}, {0.1512, -0.0982, 0}, {-0.1512, 0.0982, 0}, 1512, 982));
    s.layout.surfaces.push_back(surface("B", {0.1624, -0.1103, -0.0165}, {0.1624, -0.1103, -0.2312}, {0.1624, 0.0325, -0.0165}, 1116, 742));
    if (seam) s.layout.adjacency.push_back({"A", "right", "B", "left", false, 0.06866});
    return s;
}

ScreenMarkerSettings on() {
    ScreenMarkerSettings m;
    m.enabled = true;
    return m;
}

// Surface coordinates (metres from the bottom-left along the bottom and left edges) of a point on it.
std::pair<double, double> onSurface(const Surface& s, const Vec3& p) {
    const Vec3 r = s.b - s.a, u = s.c - s.a;
    return {portal::dot(p - s.a, r) / portal::length(r), portal::dot(p - s.a, u) / portal::length(u)};
}

Vec3 surfaceNormal(const Surface& s) { return portal::normalized(portal::cross(s.b - s.a, s.c - s.a)); }

// ---- The bit table ------------------------------------------------------------------------------------

void bitTable() {
    if (!arucoAvailable()) {
        std::cout << "  bit table against OpenCV: not_run (this OpenCV has no ArUco)\n";
        return;
    }
    for (int id = 0; id < 50; ++id) {
        const cv::Mat cells = arucoCells(kScreenMarkerDictionary, id); // 6 x 6 with the black frame, row 0 on top
        expect(cells.rows == 6 && cells.cols == 6, "aruco_4x4_50 has 6 x 6 cells");
        uint16_t bits = 0;
        bool frame = true;
        for (int r = 0; r < 6; ++r)
            for (int c = 0; c < 6; ++c) {
                const bool white = cells.at<uint8_t>(r, c) > 127;
                if (r == 0 || c == 0 || r == 5 || c == 5) frame = frame && !white;
                else if (white) bits |= uint16_t(1u << (15 - ((r - 1) * 4 + (c - 1))));
            }
        expect(frame, "the frame is black");
        expect(bits == screenMarkerBits(id), "id " + std::to_string(id) + ": the Window's bits are OpenCV's (" + std::bitset<16>(bits).to_string() +
                                                 " vs " + std::bitset<16>(screenMarkerBits(id)).to_string() + ")");
    }
    expectThrows([] { screenMarkerBits(50); }, "0..49", "ids past the dictionary");
    std::cout << "  bit table: the 50 ids of aruco_4x4_50 match OpenCV's\n";
}

// ---- Where they are ------------------------------------------------------------------------------------

void placements() {
    const Screens screens = twoScreens(false);
    ScreenMarkerSettings m = on();
    const auto markers = screenMarkerPlacements(screens, m);
    expect(markers.size() == 8, "four markers on each of the two surfaces");
    std::set<int> ids;
    for (size_t i = 0; i < markers.size(); ++i) {
        const MarkerPlacement& p = markers[i];
        ids.insert(p.id);
        expect(p.id == m.firstId + int(i), "ids firstId + 4n + corner, in order");
        const Surface& s = screens.layout.surfaces[i / 4];
        expect(p.label.find("screen " + s.id) == 0, "the label names the surface");
        expect(std::abs(p.side() - m.sizeM) < 1e-9, "the black square is size_m");
        expect(portal::dot(p.normal(), surfaceNormal(s)) > 1 - 1e-9, "the marker faces where its screen faces");
        for (const Vec3& corner : p.corners) {
            const auto [u, v] = onSurface(s, corner);
            const double w = portal::length(s.b - s.a), h = portal::length(s.c - s.a);
            expect(u >= m.insetM - 1e-9 && v >= m.insetM - 1e-9 && u <= w - m.insetM + 1e-9 && v <= h - m.insetM + 1e-9,
                   "inside the lit area, inset_m in from the edges");
            expect(std::abs(portal::dot(corner - s.a, surfaceNormal(s))) < 1e-9, "on the surface");
        }
        // Upright on the surface: top-left above bottom-left, top-right right of top-left.
        const auto tl = onSurface(s, p.corners[0]), tr = onSurface(s, p.corners[1]), bl = onSurface(s, p.corners[3]);
        expect(tl.second > bl.second && std::abs(tl.first - bl.first) < 1e-9 && tr.first > tl.first && std::abs(tr.second - tl.second) < 1e-9,
               "upright, in ArUco's corner order");
        // Corner k: 0 bottom-left, 1 bottom-right, 2 top-right, 3 top-left.
        const int k = int(i % 4);
        const auto c = onSurface(s, p.centre());
        const double w = portal::length(s.b - s.a), h = portal::length(s.c - s.a);
        expect((c.first > w / 2) == (k == 1 || k == 2) && (c.second > h / 2) == (k == 2 || k == 3), "corner " + std::to_string(k) + " of the surface");
    }
    expect(ids.size() == 8 && *ids.begin() == 30 && *ids.rbegin() == 37, "ids 30..37 by default");

    // A disabled surface takes no ids; the next one moves up.
    Screens one = screens;
    one.layout.surfaces[0].enabled = false;
    const auto onlyB = screenMarkerPlacements(one, m);
    expect(onlyB.size() == 4 && onlyB[0].id == 30 && onlyB[0].label.find("screen B") == 0, "a disabled surface is skipped (enabled surface n)");

    Screens small = screens;
    small.layout.surfaces[1].c = small.layout.surfaces[1].a + Vec3{0, 0.04, 0}; // 2 x (4 mm + 20 mm) do not fit
    expectThrows([&] { screenMarkerPlacements(small, m); }, "too small", "a surface too small for the markers");
    ScreenMarkerSettings late = m;
    late.firstId = 46;
    expectThrows([&] { screenMarkerPlacements(screens, late); }, "past aruco_4x4_50", "ids past the dictionary");

    // The layout for the pose: screen markers alone, or with the printed ones.
    const MarkerLayout alone = markerLayoutWithScreens(screens, "", m);
    expect(alone.dictionary == "aruco_4x4_50" && alone.calibrationStatus == "sample" && alone.markers.size() == 8,
           "screen markers alone: their own layout (sample: the screens are approximate)");
    // The layout parser's own checks (a flat square of the stated size) accept them.
    const MarkerLayout parsed = parseMarkerLayout(markerLayoutJson(alone));
    expect(parsed.markers.size() == 8, "the screen markers are a valid marker layout");
    Screens measured = screens;
    measured.layout.calibrationStatus = "measured";
    expect(markerLayoutWithScreens(measured, "", m).calibrationStatus == "measured", "as good as the screens they come from");

    char dirTemplate[] = "/tmp/madoverse-screen-markers-XXXXXX";
    const char* made = mkdtemp(dirTemplate);
    expect(made != nullptr, "a private directory");
    const fs::path dir(made);
    MarkerLayout printed;
    printed.dictionary = "aruco_4x4_50";
    printed.calibrationStatus = "measured";
    MarkerPlacement desk;
    desk.id = 3;
    desk.label = "desk front";
    desk.corners = {Vec3{-0.02, -0.13, 0.12}, Vec3{0.02, -0.13, 0.12}, Vec3{0.02, -0.13, 0.16}, Vec3{-0.02, -0.13, 0.16}};
    printed.markers.push_back(desk);
    std::ofstream(dir / "printed.json") << markerLayoutJson(printed);
    const MarkerLayout both = markerLayoutWithScreens(screens, (dir / "printed.json").string(), m);
    expect(both.markers.size() == 9 && both.find(3) && both.find(30) && both.calibrationStatus == "measured", "printed and screen markers together");
    ScreenMarkerSettings clash = m;
    clash.firstId = 0;
    expectThrows([&] { markerLayoutWithScreens(screens, (dir / "printed.json").string(), clash); }, "also a printed marker", "no id twice");
    printed.dictionary = "aruco_5x5_100";
    std::ofstream(dir / "printed5.json") << markerLayoutJson(printed);
    expectThrows([&] { markerLayoutWithScreens(screens, (dir / "printed5.json").string(), m); }, "aruco_5x5_100", "one dictionary");
    ScreenMarkerSettings off = m;
    off.enabled = false;
    expect(markerLayoutWithScreens(screens, (dir / "printed.json").string(), off).markers.size() == 1, "off: the printed markers only");
    expectThrows([&] { markerLayoutWithScreens(screens, "", off); }, "no markers", "no markers at all");
    fs::remove_all(dir);

    // By default in the corners at the seams too: the same places as without the seam.
    const Screens seamed = twoScreens();
    const auto inCorners = screenMarkerPlacements(seamed, m);
    expect(inCorners.size() == 8, "four on each screen");
    for (size_t i = 0; i < inCorners.size(); ++i)
        expect(portal::length(inCorners[i].centre() - markers[i].centre()) < 1e-12, "seam_gap_m 0: in the corners at the seam (" + inCorners[i].label + ")");
    // With seam_gap_m: that far from an edge shared with another enabled surface, along the lit edge.
    m.seamGapM = 0.05;
    const auto seamMarkers = screenMarkerPlacements(seamed, m);
    expect(seamMarkers.size() == 8 && seamMarkers.front().id == 30 && seamMarkers.back().id == 37, "still four on each screen, the same ids");
    for (const auto& p : seamMarkers) {
        const Surface& s = *findSurface(seamed, p.label.substr(7, 1));
        const double w = portal::length(s.b - s.a), h = portal::length(s.c - s.a);
        const auto [u, v] = onSurface(s, p.centre());
        const double fromSeam = s.id == "A" ? w - (u + m.sizeM / 2) : u - m.sizeM / 2;
        const bool bySeam = p.label.find(s.id == "A" ? "right" : "left") != std::string::npos;
        expect(bySeam ? std::abs(fromSeam - m.seamGapM) < 1e-9 : fromSeam > 0.1, "seam_gap_m from the seam, the others in their corners (" + p.label + ")");
        const bool bottom = p.label.find("bottom") != std::string::npos;
        expect(std::abs((bottom ? v : h - v) - (m.insetM + m.sizeM / 2)) < 1e-9, "by the lit top or bottom edge, inset_m in (" + p.label + ")");
    }
    Screens withoutB = seamed;
    withoutB.layout.surfaces[1].enabled = false;
    const auto aAlone = screenMarkerSpots(withoutB, "A", m);
    expect(aAlone.size() == 4 && std::abs(aAlone[1].u - (portal::length(withoutB.layout.surfaces[0].b - withoutB.layout.surfaces[0].a) - m.insetM - m.sizeM / 2)) < 1e-9,
           "no seam beside a disabled screen: back in the corner");
    ScreenMarkerSettings wide = m;
    wide.seamGapM = 0.19;
    expectThrows([&] { screenMarkerPlacements(seamed, wide); }, "too small", "markers that would overlap");
    // The sample's box of three (front, right, top): where the three meet, seam_gap_m in from both seams.
    const Screens box = loadScreens(root + "/config/sample/madoverse/screens-stereo.json");
    for (const char* id : {"A", "B", "C"}) {
        const Surface& s = *findSurface(box, id);
        const auto spots = screenMarkerSpots(box, id, m);
        expect(spots.size() == 4, std::string("the box: four on ") + id);
        const int meet = std::string(id) == "A" ? 2 : std::string(id) == "B" ? 3 : 1; // A top-right, B top-left, C bottom-right
        const auto& spot = spots[size_t(meet)];
        const double w = portal::length(s.b - s.a), h = portal::length(s.c - s.a), off = m.seamGapM + m.sizeM / 2;
        expect(std::abs(std::min(spot.u, w - spot.u) - off) < 1e-9 && std::abs(std::min(spot.v, h - spot.v) - off) < 1e-9,
               std::string("the box: in from both seams where the three meet (") + id + ")");
    }
    std::cout << "  placements: 8 markers on two surfaces, upright, inside the lit area, in the corners or " << m.seamGapM * 100
              << " cm off the seams (also where three meet); layouts merged and checked\n";
}

// ---- What the Window draws, found by OpenCV --------------------------------------------------------------

// The surface as the Window shows it: the scene (a mid grey with a gradient) and the markers over it.
cv::Mat screenPicture(const Screens& screens, const Surface& s, int index, const ScreenMarkerSettings& m) {
    cv::Mat image(s.outputHeight, s.outputWidth, CV_8UC1);
    for (int y = 0; y < image.rows; ++y) image.row(y).setTo(80 + 100.0 * y / image.rows);
    drawScreenMarkers(image, s, index, screenMarkerSpots(screens, s.id, m), m);
    return image;
}

void drawnAndFound() {
    const Screens screens = twoScreens();
    const ScreenMarkerSettings m = on();
    const auto markers = screenMarkerPlacements(screens, m);
    for (int n = 0; n < 2; ++n) {
        const Surface& s = screens.layout.surfaces[size_t(n)];
        const auto spots = screenMarkerSpots(screens, s.id, m);
        const auto rects = screenMarkerRects(s, n, spots, m);
        for (const auto& r : rects)
            expect(r.x0 >= 0 && r.y0 >= 0 && r.x1 <= s.outputWidth && r.y1 <= s.outputHeight && r.x1 > r.x0 && r.y1 > r.y0, "rectangles inside the picture");
        size_t expected = 0;
        for (const auto& spot : spots) expected += 1 + 36 - std::bitset<16>(screenMarkerBits(m.firstId + 4 * n + spot.corner)).count();
        expect(spots.size() == 4 && rects.size() == expected, "per marker: the white border, the frame and the 0 bits");
        if (!arucoAvailable()) continue;
        // In the black bezel the camera sees around the lit area (OpenCV misses a white border at the image's edge).
        const int bezel = 20;
        cv::Mat image;
        cv::copyMakeBorder(screenPicture(screens, s, n, m), image, bezel, bezel, bezel, bezel, cv::BORDER_CONSTANT, cv::Scalar(15));
        const auto found = arucoDetect(image, kScreenMarkerDictionary);
        expect(found.size() == 4, "surface " + s.id + ": the detector finds its four markers (" + std::to_string(found.size()) + ")");
        const double sx = s.outputWidth / portal::length(s.b - s.a), sy = s.outputHeight / portal::length(s.c - s.a);
        double worst = 0;
        for (const auto& f : found) {
            const auto p = std::find_if(markers.begin(), markers.end(), [&](const MarkerPlacement& x) { return x.id == f.id; });
            expect(p != markers.end() && p->label.find("screen " + s.id) == 0, "surface " + s.id + ": its own ids");
            for (int j = 0; j < 4; ++j) {
                // W corner to output pixels (y down; pixel centres at +0.5, OpenCV's corners on pixel edges at -0.5).
                const auto [u, v] = onSurface(s, p->corners[size_t(j)]);
                const cv::Point2d want(bezel + u * sx - 0.5, bezel + (portal::length(s.c - s.a) - v) * sy - 0.5);
                worst = std::max(worst, cv::norm(f.corners[size_t(j)] - want));
            }
        }
        expect(worst < 1.0, "surface " + s.id + ": the corners where the layout says (" + fixed(worst, 2) + " px)");
        std::cout << "  drawn on " << s.id << " (" << s.outputWidth << "x" << s.outputHeight << "): 4 found, corners within " << fixed(worst, 2) << " px\n";
    }
    if (!arucoAvailable()) std::cout << "  drawn and found: not_run (this OpenCV has no ArUco)\n";
}

// ---- A photograph of the two screens and the pose from it -------------------------------------------------

CameraIntrinsics phoneIntrinsics() {
    CameraIntrinsics k;
    k.width = 1920;
    k.height = 1440;
    k.fx = k.fy = 1450;
    k.cx = 960;
    k.cy = 720;
    return k;
}

// The camera at eye looking at target, image top towards +Y (OpenCV axes: x right, y down, z forward).
RigidTransform lookAt(const Vec3& eye, const Vec3& target) {
    const Vec3 z = portal::normalized(target - eye);
    const Vec3 x = portal::normalized(portal::cross(z, Vec3{0, 1, 0}));
    const Vec3 y = portal::cross(z, x);
    RigidTransform t;
    const Vec3 axes[3] = {x, y, z};
    for (int col = 0; col < 3; ++col) {
        t.r[0 * 3 + col] = axes[col].x;
        t.r[1 * 3 + col] = axes[col].y;
        t.r[2 * 3 + col] = axes[col].z;
    }
    t.t = eye;
    return t;
}

cv::Point2d project(const RigidTransform& cameraFromWorld, const CameraIntrinsics& k, const Vec3& w) {
    const Vec3 p = cameraFromWorld.apply(w);
    return {k.fx * p.x / p.z + k.cx, k.fy * p.y / p.z + k.cy};
}

// The screens the camera faces, warped into a dim room at twice the resolution and averaged down,
// slightly blurred, with sensor noise (as the printed markers' photographs, madoverse_marker_pose_test).
cv::Mat photograph(const Screens& screens, const ScreenMarkerSettings& m, const RigidTransform& worldFromCamera, const CameraIntrinsics& k) {
    const int scale = 2;
    const RigidTransform cameraFromWorld = worldFromCamera.inverse();
    cv::Mat big(k.height * scale, k.width * scale, CV_32FC1, cv::Scalar(35));
    int index = 0;
    for (const auto& s : screens.layout.surfaces) {
        if (!s.enabled) continue;
        const int n = index++;
        if (portal::dot(surfaceNormal(s), worldFromCamera.t - s.a) <= 0) continue; // seen from behind
        cv::Mat picture;
        screenPicture(screens, s, n, m).convertTo(picture, CV_32F, 0.85, 10); // a screen's black is not black
        // Picture pixel u covers [u - 0.5, u + 0.5]: its outline's corners are the surface's corners.
        const float w = float(s.outputWidth), h = float(s.outputHeight);
        const std::vector<cv::Point2f> from{{-0.5f, -0.5f}, {w - 0.5f, -0.5f}, {w - 0.5f, h - 0.5f}, {-0.5f, h - 0.5f}};
        std::vector<cv::Point2f> to;
        for (const Vec3& corner : {s.c, s.c + (s.b - s.a), s.b, s.a}) {
            const cv::Point2d p = project(cameraFromWorld, k, corner);
            to.emplace_back(float(p.x * scale + 0.5 * (scale - 1)), float(p.y * scale + 0.5 * (scale - 1)));
        }
        const cv::Mat hm = cv::getPerspectiveTransform(from, to);
        cv::Mat warped, alpha;
        cv::warpPerspective(picture, warped, hm, big.size(), cv::INTER_LINEAR, cv::BORDER_CONSTANT, 0);
        cv::warpPerspective(cv::Mat(picture.size(), CV_32FC1, cv::Scalar(1)), alpha, hm, big.size(), cv::INTER_LINEAR, cv::BORDER_CONSTANT, 0);
        big = big.mul(1 - alpha) + warped.mul(alpha);
    }
    cv::Mat image;
    cv::resize(big, image, {k.width, k.height}, 0, 0, cv::INTER_AREA);
    cv::GaussianBlur(image, image, {0, 0}, 0.6);
    cv::Mat noise(image.size(), CV_32FC1);
    cv::randn(noise, 0, 2.0);
    image += noise;
    cv::Mat out;
    image.convertTo(out, CV_8U);
    return out;
}

void poseFromPhotographs() {
    if (!arucoAvailable()) {
        std::cout << "  pose from photographs: not_run (this OpenCV has no ArUco)\n";
        return;
    }
    cv::setRNGSeed(126);
    const Screens screens = twoScreens();
    const ScreenMarkerSettings m = on();
    const MarkerLayout layout = markerLayoutWithScreens(screens, "", m);
    const CameraIntrinsics k = phoneIntrinsics();
    // Front-right of the box, 45-60 cm from its corner, looking at it: both screens in view, each 50-65 degrees off its normal.
    const std::vector<std::pair<Vec3, Vec3>> poses{
        {{0.45, 0.20, 0.30}, {0.10, 0.0, -0.08}}, {{0.40, 0.10, 0.35}, {0.08, 0.0, -0.06}}, {{0.50, 0.30, 0.35}, {0.10, -0.01, -0.08}},
        {{0.38, 0.05, 0.28}, {0.10, 0.0, -0.08}}, {{0.48, 0.25, 0.40}, {0.07, 0.0, -0.05}}, {{0.52, 0.15, 0.28}, {0.12, 0.0, -0.10}},
    };
    double worstMm = 0, worstDeg = 0;
    int bothSurfaces = 0;
    for (const auto& [eye, target] : poses) {
        const RigidTransform truth = lookAt(eye, target);
        const cv::Mat image = photograph(screens, m, truth, k);
        std::vector<MarkerDetection> detections;
        std::set<char> surfacesSeen;
        for (const auto& f : arucoDetect(image, kScreenMarkerDictionary)) {
            const MarkerPlacement* p = layout.find(f.id);
            expect(p != nullptr, "no wrong ids in the photograph");
            surfacesSeen.insert(p->label[7]);
            MarkerDetection d;
            d.id = f.id;
            d.corners = f.corners;
            detections.push_back(d);
        }
        bothSurfaces += surfacesSeen.size() == 2;
        expect(detections.size() >= 6, "most markers found from " + fixed(eye.x, 2) + "," + fixed(eye.y, 2) + "," + fixed(eye.z, 2) + " (" +
                                           std::to_string(detections.size()) + ")");
        const MarkerPose pose = estimateMarkerPose(layout, detections, k);
        expect(pose.ok, "a pose (" + pose.reason + ")");
        const double mm = portal::length(pose.position() - eye) * 1000, deg = rotationDifferenceDeg(pose.worldFromCamera, truth);
        worstMm = std::max(worstMm, mm);
        worstDeg = std::max(worstDeg, deg);
        expect(!pose.planar && !pose.ambiguous, "two screens at an angle: not planar, not ambiguous");
    }
    expect(bothSurfaces == int(poses.size()), "markers of both screens in every photograph");
    expect(worstMm <= 5 && worstDeg <= 0.5, "the eye within 5 mm and 0.5 degrees (" + fixed(worstMm, 2) + " mm, " + fixed(worstDeg, 3) + " deg)");
    std::cout << "  pose from " << poses.size() << " photographs of the two screens: worst " << fixed(worstMm, 2) << " mm, " << fixed(worstDeg, 3)
              << " deg (synthetic, not a real phone)\n";
}

} // namespace

int main() {
    try {
        std::cout << "madoverse screen markers (synthetic; not a real phone, SPEC 0.5)\n";
        bitTable();
        placements();
        drawnAndFound();
        poseFromPhotographs();
    } catch (const std::exception& e) {
        std::cerr << "FAIL after " << checks << " checks: " << e.what() << "\n";
        return 1;
    }
    std::cout << "madoverse screen markers: " << checks << " checks passed\n";
    return 0;
}
