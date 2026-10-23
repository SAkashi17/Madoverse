// The phone's camera pose from printed markers (M14, SPEC 10.7, T61 registration part;
// docs/madoverse/phone-markers.md). Synthetic: a pinhole camera with known pose and intrinsics
// projects the corners of markers-stereo.json, Gaussian noise is added, and the pose is solved
// back. These are software results, never a real phone's pass (SPEC 0.5).
#include "madoverse/aruco.hpp"
#include "madoverse/marker_pose.hpp"

#include <opencv2/calib3d.hpp>
#include <opencv2/imgproc.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <functional>
#include <iomanip>
#include <iostream>
#include <random>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

using namespace madoverse;

namespace {

int checks = 0;
const std::string root = PORTAL_RESOURCE_ROOT;
constexpr double kPi = 3.14159265358979323846;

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

// ---- Synthetic camera -----------------------------------------------------------------------------

// An iPhone-like main camera: 4:3, horizontal field of view 67 degrees (fx 1450 at 1920 px).
CameraIntrinsics phoneIntrinsics() {
    CameraIntrinsics k;
    k.width = 1920;
    k.height = 1440;
    k.fx = k.fy = 1450;
    k.cx = 960;
    k.cy = 720;
    return k;
}

struct Camera {
    CameraIntrinsics k;
    RigidTransform worldFromCamera;
};

// Looks from eye at target with the image's top towards upHint, then rolls by rollDeg.
Camera lookAt(const CameraIntrinsics& k, const Vec3& eye, const Vec3& target, Vec3 upHint, double rollDeg = 0) {
    const Vec3 z = portal::normalized(target - eye);
    if (std::abs(portal::dot(z, portal::normalized(upHint))) > 0.95) upHint = {0, 0, -1};
    Vec3 x = portal::normalized(portal::cross(z, upHint));
    Vec3 y = portal::cross(z, x);
    const double a = rollDeg * kPi / 180;
    const Vec3 xr = x * std::cos(a) + y * std::sin(a), yr = y * std::cos(a) - x * std::sin(a);
    Camera c;
    c.k = k;
    const Vec3 axes[3] = {xr, yr, z};
    for (int col = 0; col < 3; ++col) {
        c.worldFromCamera.r[0 * 3 + col] = axes[col].x;
        c.worldFromCamera.r[1 * 3 + col] = axes[col].y;
        c.worldFromCamera.r[2 * 3 + col] = axes[col].z;
    }
    c.worldFromCamera.t = eye;
    return c;
}

struct DetectOptions {
    double sigmaPx = 0.5;
    double borderPx = 2;            // a detector needs the whole marker and a little margin
    double minSidePx = 12;
    double maxObliquityDeg = 75;    // flatter views are not detected
    bool keepPartial = false;       // report markers whose corners leave the image (a broken phone)
};

// What a detector on the phone would report: markers facing the camera, not too oblique, entirely
// inside the image and large enough, with noisy corners.
std::vector<MarkerDetection> detect(const MarkerLayout& layout, const Camera& camera, std::mt19937& rng,
                                    const DetectOptions& o = {}) {
    std::normal_distribution<double> noise(0, 1);
    const RigidTransform cameraFromWorld = camera.worldFromCamera.inverse();
    const Vec3 eye = camera.worldFromCamera.t;
    std::vector<MarkerDetection> out;
    for (const auto& m : layout.markers) {
        const Vec3 toEye = eye - m.centre();
        if (portal::dot(m.normal(), toEye) <= std::cos(o.maxObliquityDeg * kPi / 180) * portal::length(toEye)) continue;
        MarkerDetection d;
        d.id = m.id;
        bool front = true, inside = true;
        for (int j = 0; j < 4; ++j) {
            const Vec3 p = cameraFromWorld.apply(m.corners[j]);
            front = front && p.z > 0.01;
            std::vector<cv::Point3d> object{{p.x, p.y, p.z}};
            std::vector<cv::Point2d> pixel;
            const cv::Mat dist = camera.k.distortion.empty() ? cv::Mat() : cv::Mat(camera.k.distortion, true);
            cv::projectPoints(object, cv::Vec3d(0, 0, 0), cv::Vec3d(0, 0, 0), camera.k.matrix(), dist, pixel);
            d.corners[j] = pixel[0];
            inside = inside && pixel[0].x >= o.borderPx && pixel[0].y >= o.borderPx && pixel[0].x <= camera.k.width - o.borderPx &&
                     pixel[0].y <= camera.k.height - o.borderPx;
        }
        if (!front || (!inside && !o.keepPartial)) continue;
        double shortest = 1e30;
        for (int j = 0; j < 4; ++j) shortest = std::min(shortest, cv::norm(d.corners[(j + 1) % 4] - d.corners[j]));
        if (shortest < o.minSidePx) continue;
        for (auto& p : d.corners) p += cv::Point2d(noise(rng) * o.sigmaPx, noise(rng) * o.sigmaPx);
        out.push_back(d);
    }
    return out;
}

double positionErrorMm(const MarkerPose& p, const Camera& c) { return portal::length(p.position() - c.worldFromCamera.t) * 1000; }
double rotationErrorDeg(const MarkerPose& p, const Camera& c) { return rotationDifferenceDeg(p.worldFromCamera, c.worldFromCamera); }

double percentile(std::vector<double> v, double q) {
    if (v.empty()) return 0;
    std::sort(v.begin(), v.end());
    return v[std::min(v.size() - 1, static_cast<size_t>(std::ceil(q * v.size())) - 1)];
}

std::string fixed(double v, int digits) {
    std::ostringstream o;
    o << std::fixed << std::setprecision(digits) << v;
    return o.str();
}

MarkerLayout sampleLayout() { return loadMarkerLayout(root + "/config/sample/madoverse/markers-stereo.json"); }

MarkerLayout subset(const MarkerLayout& layout, const std::function<bool(const MarkerPlacement&)>& keep) {
    MarkerLayout out = layout;
    out.markers.clear();
    for (const auto& m : layout.markers)
        if (keep(m)) out.markers.push_back(m);
    return out;
}

// The sample box (screens-stereo.json of the CG branch): A front (+Z), B right (+X), C top (+Y).
const Vec3 kBoxCentre{0.005, 0.005, -0.155};
bool insideBox(const Vec3& p, double margin) {
    return p.x > -0.15 - margin && p.x < 0.16 + margin && p.y > -0.15 - margin && p.y < 0.16 + margin && p.z > -0.31 - margin &&
           p.z < 0.0 + margin;
}

// ---- Layout file ------------------------------------------------------------------------------------

void layoutFile() {
    const MarkerLayout layout = sampleLayout();
    expect(layout.dictionary == "aruco_4x4_50" && layout.calibrationStatus == "sample", "sample header");
    expect(layout.markers.size() == 29, "sample has 29 markers");
    for (const auto& m : layout.markers) {
        expect(std::abs(m.side() - 0.03) < 1e-9, "sample markers are 3 cm");
        expect(!insideBox(m.centre(), -0.001), "sample markers are outside the box");
    }
    auto normalOf = [&](int id) { return layout.find(id)->normal(); };
    expect(portal::length(normalOf(0) - Vec3{0, 0, 1}) < 1e-9, "A's strip faces +Z");
    expect(portal::length(normalOf(9) - Vec3{1, 0, 0}) < 1e-9, "B's strip faces +X");
    expect(portal::length(normalOf(18) - Vec3{0, 1, 0}) < 1e-9, "C's strip faces +Y");
    expect(portal::length(normalOf(14) - Vec3{0, 1, 0}) < 1e-9, "desk markers face up");
    // The printed order: top-left of marker 0 is up and to the left.
    const auto& m0 = *layout.find(0);
    expect(m0.corners[0].x < m0.corners[1].x && m0.corners[0].y > m0.corners[3].y, "corners in the printed order");

    const MarkerLayout again = parseMarkerLayout(markerLayoutJson(layout));
    expect(again.markers.size() == layout.markers.size(), "round trip count");
    for (size_t i = 0; i < layout.markers.size(); ++i) {
        expect(again.markers[i].id == layout.markers[i].id && again.markers[i].label == layout.markers[i].label, "round trip id");
        for (int j = 0; j < 4; ++j)
            expect(portal::length(again.markers[i].corners[j] - layout.markers[i].corners[j]) < 1e-9, "round trip corners");
    }

    const std::string head = R"({"schema_version": 1, "world_units": "meters", "dictionary": "aruco_4x4_50", "calibration_status": "measured", "markers": [)";
    const std::string good = R"({"id": 3, "center_m": [0, 0, 0], "right": [1, 0, 0], "up": [0, 1, 0], "size_m": 0.04})";
    expect(parseMarkerLayout(head + good + "]}").markers.size() == 1, "minimal layout");
    auto bad = [&](const std::string& markers, const std::string& fragment, const std::string& what) {
        expectThrows([&] { parseMarkerLayout(head + markers + "]}"); }, fragment, what);
    };
    bad(R"({"id": 3, "center_m": [0, 0, 0], "right": [1, 0, 0], "up": [0, 1, 0], "size_m": 0.04, "colour": 1})", "unknown key", "unknown marker key");
    bad(good + "," + good, "twice", "duplicate id");
    bad(R"({"id": 50, "center_m": [0, 0, 0], "right": [1, 0, 0], "up": [0, 1, 0], "size_m": 0.04})", "outside aruco_4x4_50", "id outside the dictionary");
    bad(R"({"id": 1, "center_m": [0, 0, 0], "right": [1, 0, 0], "up": [0, 1, 0], "size_m": 0.004})", "must be in", "too small");
    bad(R"({"id": 1, "center_m": [0, 0, 0], "right": [1, 0, 0], "up": [0.1, 0.995, 0], "size_m": 0.04})", "orthogonal", "right and up not orthogonal");
    bad(R"({"id": 1, "center_m": [0, 0, 0], "right": [2, 0, 0], "up": [0, 1, 0], "size_m": 0.04})", "unit vector", "right not a unit vector");
    bad(R"({"id": 1, "center_m": [0, 0, 0], "right": [1, 0, 0], "up": [0, 1, 0]})", "missing", "size missing");
    bad(R"({"id": 1})", "either corners_m", "no geometry");
    bad(R"({"id": 1, "size_m": 0.03, "corners_m": [[0, 0.03, 0], [0.03, 0.03, 0], [0.03, 0, 0], [0, 0, 0]]})", "either corners_m", "both forms");
    bad(R"({"id": 1, "corners_m": [[0, 0.03, 0], [0.03, 0.03, 0], [0.03, 0, 0], [0, 0, 0.002]]})", "not flat", "corner off the plane");
    bad(R"({"id": 1, "corners_m": [[0, 0.03, 0], [0.04, 0.03, 0], [0.04, 0, 0], [0, 0, 0]]})", "not a square", "rectangle");
    bad(R"({"id": 1, "corners_m": [[0, 0.03, 0], [0.03, 0.03, 0], [0.04, 0, 0], [0.01, 0, 0]]})", "not a square", "rhombus");
    bad(R"({"id": 1, "corners_m": [[0, 0.03, 0], [0.03, 0.03, 0], [0.03, 0, 0]]})", "four points", "three corners");
    bad("", "1 to 256", "no markers");
    auto badFile = [&](const std::string& text, const std::string& fragment, const std::string& what) {
        expectThrows([&] { parseMarkerLayout(text); }, fragment, what);
    };
    badFile(R"({"schema_version": 2, "world_units": "meters", "dictionary": "aruco_4x4_50", "calibration_status": "measured", "markers": [)" + good + "]}",
            "schema_version", "schema 2");
    badFile(R"({"schema_version": 1, "world_units": "mm", "dictionary": "aruco_4x4_50", "calibration_status": "measured", "markers": [)" + good + "]}",
            "meters", "millimetres");
    badFile(R"({"schema_version": 1, "world_units": "meters", "dictionary": "qr", "calibration_status": "measured", "markers": [)" + good + "]}",
            "unknown dictionary", "unknown dictionary");
    badFile(R"({"schema_version": 1, "world_units": "meters", "dictionary": "aruco_4x4_50", "calibration_status": "guess", "markers": [)" + good + "]}",
            "calibration_status", "status");
    badFile(R"({"schema_version": 1, "world_units": "meters", "dictionary": "aruco_4x4_50", "calibration_status": "measured", "markers": [)" + good + "], \"extra\": 1}",
            "unknown key", "unknown top-level key");
    expect(markerDictionarySize("apriltag_36h11") == 587 && markerDictionarySize("aruco_6x6_250") == 250 && markerDictionarySize("x") == 0,
           "dictionary sizes");
    std::cout << "  layout: sample 29 markers, round trip, 20 rejected files\n";
}

void intrinsicsAndInputs() {
    const MarkerLayout layout = sampleLayout();
    std::mt19937 rng(7);
    CameraIntrinsics k = phoneIntrinsics();
    const Camera camera = lookAt(k, {0.25, 0.25, 0.40}, kBoxCentre, {0, 1, 0});
    const auto detections = detect(layout, camera, rng);
    expect(detections.size() >= 6, "the oblique view sees several markers");

    auto badK = [&](const std::function<void(CameraIntrinsics&)>& change, const std::string& fragment) {
        CameraIntrinsics b = k;
        change(b);
        expectThrows([&] { estimateMarkerPose(layout, detections, b); }, fragment, "intrinsics: " + fragment);
    };
    badK([](CameraIntrinsics& b) { b.fx = 0; }, "focal length");
    badK([](CameraIntrinsics& b) { b.cx = 2000; }, "principal point");
    badK([](CameraIntrinsics& b) { b.distortion = {0.1, 0.1, 0.1}; }, "distortion");
    badK([](CameraIntrinsics& b) { b.fy = std::nan(""); }, "nonfinite");
    badK([](CameraIntrinsics& b) { b.width = 8; }, "16..8192");

    MarkerPose none = estimateMarkerPose(layout, {}, k);
    expect(!none.ok && none.reason == "no_markers", "no detections");

    // Every kind of unusable detection is ignored and counted; the rest still gives the pose.
    std::vector<MarkerDetection> mixed = detections;
    MarkerDetection unknown = detections[0];
    unknown.id = 45; // in the dictionary, not in the layout
    MarkerDetection nan = detections[1];
    nan.id = 49;
    nan.corners[2].x = std::nan("");
    MarkerDetection mirrored = detections[2];
    std::reverse(mirrored.corners.begin(), mirrored.corners.end());
    mirrored.id = 40;
    MarkerDetection tiny{41, {cv::Point2d(100, 100), cv::Point2d(105, 100), cv::Point2d(105, 105), cv::Point2d(100, 105)}};
    MarkerDetection outside{42, {cv::Point2d(-5, 100), cv::Point2d(40, 100), cv::Point2d(40, 145), cv::Point2d(-5, 145)}};
    MarkerDetection twisted{43, {cv::Point2d(100, 100), cv::Point2d(200, 200), cv::Point2d(200, 100), cv::Point2d(100, 200)}};
    // Unknown ids are ignored before the shape checks, so give the shaped ones real ids of the
    // layout that are not detected in this view.
    std::vector<int> unseen;
    for (const auto& m : layout.markers)
        if (std::none_of(detections.begin(), detections.end(), [&](const MarkerDetection& d) { return d.id == m.id; })) unseen.push_back(m.id);
    expect(unseen.size() >= 5, "enough unseen ids for the shape checks");
    nan.id = unseen[0];
    mirrored.id = unseen[1];
    tiny.id = unseen[2];
    outside.id = unseen[3];
    twisted.id = unseen[4];
    MarkerDetection duplicate = detections[3];
    for (auto& p : duplicate.corners) p += cv::Point2d(30, 0);
    mixed.insert(mixed.end(), {unknown, nan, mirrored, tiny, outside, twisted, duplicate});
    const MarkerPose p = estimateMarkerPose(layout, mixed, k);
    expect(p.ok, "pose with junk detections: " + p.reason);
    expect(p.ignored.at("unknown_id") == 1 && p.ignored.at("nonfinite") == 1 && p.ignored.at("mirrored") == 1 &&
               p.ignored.at("too_small") == 1 && p.ignored.at("outside_image") == 1 && p.ignored.at("not_convex") == 1 &&
               p.ignored.at("duplicate_id") == 2,
           "every unusable detection is counted");
    expect(static_cast<int>(p.usedIds.size()) == static_cast<int>(detections.size()) - 1, "the duplicated marker is not used");
    expect(positionErrorMm(p, camera) < 2 && rotationErrorDeg(p, camera) < 0.2, "pose with junk detections is accurate");
    std::cout << "  inputs: 5 bad intrinsics rejected, 8 junk detections ignored by reason, pose error "
              << fixed(positionErrorMm(p, camera), 2) << " mm\n";

    // Garbage from a broken phone (random quads under random ids) never throws.
    std::uniform_real_distribution<double> ux(0, k.width), uy(0, k.height), spread(-80, 80);
    std::uniform_int_distribution<int> anyId(0, 49), howMany(0, 12);
    int poses = 0;
    for (int frame = 0; frame < 500; ++frame) {
        std::vector<MarkerDetection> junk(howMany(rng));
        for (auto& d : junk) {
            d.id = anyId(rng);
            const cv::Point2d c(ux(rng), uy(rng));
            for (auto& q : d.corners) q = c + cv::Point2d(spread(rng), spread(rng));
        }
        poses += estimateMarkerPose(layout, junk, k).ok;
    }
    expect(true, "random detections never throw");
    std::cout << "  random junk: 500 frames without an exception (" << poses << " accepted by chance)\n";
}

// ---- T61: accuracy around the box at 0.5 m ---------------------------------------------------------

struct SweepStats {
    int poses = 0, ok = 0;
    std::vector<double> position, rotation, markers, sigma;
    std::vector<double> gatedPosition, gatedRotation; // frames whose predicted uncertainty is small
    void add(const MarkerPose& p, const Camera& c) {
        ++ok;
        position.push_back(positionErrorMm(p, c));
        rotation.push_back(rotationErrorDeg(p, c));
        markers.push_back(p.usedIds.size());
        sigma.push_back(p.positionSigmaM * 1000);
        if (wellConditioned(p)) {
            gatedPosition.push_back(position.back());
            gatedRotation.push_back(rotation.back());
        }
    }
    // The pose's own 1-sigma uncertainty: 1.5 mm and 0.2 degrees. Markers on one plane seen from
    // far and flat (the desk from a low view) fail it; the smoother weighs such frames less.
    static bool wellConditioned(const MarkerPose& p) { return p.positionSigmaM <= 0.0015 && p.rotationSigmaDeg <= 0.2; }
};

Camera randomPoseAt(std::mt19937& rng, double distanceLo, double distanceHi) {
    std::uniform_real_distribution<double> ux(-0.45, 0.85), uy(-0.10, 0.75), uz(-0.60, 0.85), offset(-0.08, 0.08), roll(-25, 25);
    for (;;) {
        const Vec3 eye{ux(rng), uy(rng), uz(rng)};
        const double d = portal::length(eye - kBoxCentre);
        if (d < distanceLo || d > distanceHi || insideBox(eye, 0.05)) continue;
        const Vec3 target = kBoxCentre + Vec3{offset(rng), offset(rng), offset(rng)};
        return lookAt(phoneIntrinsics(), eye, target, {0, 1, 0}, roll(rng));
    }
}

SweepStats sweep(const MarkerLayout& layout, double sigmaPx, int poses, unsigned seed, double outlierShare = 0) {
    std::mt19937 rng(seed);
    std::uniform_real_distribution<double> unit(0, 1), shift(8, 60), angle(0, 2 * kPi);
    SweepStats s;
    while (s.poses < poses) {
        const Camera camera = randomPoseAt(rng, 0.45, 0.55);
        DetectOptions o;
        o.sigmaPx = sigmaPx;
        auto detections = detect(layout, camera, rng, o);
        if (detections.size() < 3) continue; // the T61 statistic is for the normal view of several markers
        std::vector<int> corrupted;
        if (outlierShare > 0) {
            // Outliers are told apart only when the good markers are the clear majority: six or more
            // markers, at most a third of them wrong (the swapped id included).
            if (detections.size() < 6) continue;
            const size_t most = detections.size() / 3 - 1;
            for (size_t i = 0; i + 1 < detections.size(); ++i) {
                auto& d = detections[i];
                if (unit(rng) < outlierShare && corrupted.size() < most) {
                    const double a = angle(rng), r = shift(rng);
                    for (auto& p : d.corners) p += cv::Point2d(r * std::cos(a) + 3 * (unit(rng) - 0.5), r * std::sin(a) + 3 * (unit(rng) - 0.5));
                    corrupted.push_back(d.id);
                }
            }
            // A swapped id: one marker reported with the id of another marker of the layout.
            if (detections.size() >= 4) {
                MarkerDetection swapped = detections.back();
                for (const auto& m : layout.markers)
                    if (std::none_of(detections.begin(), detections.end(), [&](const MarkerDetection& d) { return d.id == m.id; })) {
                        swapped.id = m.id;
                        break;
                    }
                detections.back() = swapped;
                corrupted.push_back(swapped.id);
            }
        }
        ++s.poses;
        const MarkerPose p = estimateMarkerPose(layout, detections, camera.k);
        if (!p.ok) continue;
        s.add(p, camera);
        for (int id : corrupted)
            expect(std::find(p.usedIds.begin(), p.usedIds.end(), id) == p.usedIds.end(), "a corrupted marker is never used");
    }
    return s;
}

void report(const std::string& name, const SweepStats& s) {
    std::cout << "  " << name << ": " << s.ok << "/" << s.poses << " ok, markers used median " << fixed(percentile(s.markers, 0.5), 0)
              << " (min " << fixed(s.markers.empty() ? 0 : *std::min_element(s.markers.begin(), s.markers.end()), 0) << ")"
              << ", position p95 " << fixed(percentile(s.position, 0.95), 2) << " mm max " << fixed(percentile(s.position, 1.0), 2)
              << " mm, rotation p95 " << fixed(percentile(s.rotation, 0.95), 3) << " deg max " << fixed(percentile(s.rotation, 1.0), 3)
              << " deg, predicted sigma median " << fixed(percentile(s.sigma, 0.5), 2) << " mm\n";
    if (!s.gatedPosition.empty() && s.gatedPosition.size() != s.position.size())
        std::cout << "      well conditioned (sigma <= 1.5 mm, 0.2 deg) " << s.gatedPosition.size() << "/" << s.ok << ": position max "
                  << fixed(percentile(s.gatedPosition, 1.0), 2) << " mm, rotation max " << fixed(percentile(s.gatedRotation, 1.0), 3) << " deg\n";
}

// T61: "at 0.5 m, position within 5 mm and rotation within 0.5 degrees", for 95 % of all frames and
// for every well-conditioned frame.
void expectT61(const SweepStats& s, const std::string& name) {
    expect(percentile(s.position, 0.95) <= 5.0 && percentile(s.rotation, 0.95) <= 0.5, name + ": T61 for 95 % of the frames");
    expect(!s.gatedPosition.empty() && percentile(s.gatedPosition, 1.0) <= 5.0 && percentile(s.gatedRotation, 1.0) <= 0.5,
           name + ": T61 for every well-conditioned frame");
    expect(s.gatedPosition.size() >= 0.6 * s.ok, name + ": most frames are well conditioned");
}

void t61Accuracy() {
    const MarkerLayout layout = sampleLayout();
    const SweepStats normal = sweep(layout, 0.5, 300, 61);
    report("T61 0.5 m, sigma 0.5 px", normal);
    expect(normal.ok == normal.poses, "every normal view gives a pose");
    expectT61(normal, "sigma 0.5 px");

    const SweepStats noisy = sweep(layout, 1.0, 300, 62);
    report("T61 0.5 m, sigma 1.0 px", noisy);
    expect(noisy.ok == noisy.poses, "every noisy view gives a pose");
    expectT61(noisy, "sigma 1.0 px");

    // Outliers: about 20 % of the markers moved 8-60 px, and one marker under another id.
    const SweepStats outliers = sweep(layout, 0.5, 300, 63, 0.2);
    report("T61 0.5 m, sigma 0.5 px, 20 % outliers + 1 swapped id", outliers);
    expect(outliers.ok >= outliers.poses * 0.97, "outliers rarely prevent a pose");
    expectT61(outliers, "outliers");

    // Lens distortion known to both sides gives the same accuracy.
    std::mt19937 rng(64);
    int ok = 0;
    double worst = 0;
    for (int i = 0; i < 100; ++i) {
        Camera camera = randomPoseAt(rng, 0.45, 0.55);
        camera.k.distortion = {0.08, -0.15, 0.0005, -0.0003, 0.05};
        const auto d = detect(layout, camera, rng);
        if (d.size() < 3) continue;
        const MarkerPose p = estimateMarkerPose(layout, d, camera.k);
        ok += p.ok;
        if (p.ok) worst = std::max(worst, positionErrorMm(p, camera));
    }
    expect(ok > 50 && worst <= 5.0, "accuracy with lens distortion");
    std::cout << "  distortion k1 0.08: " << ok << " poses, position max " << fixed(worst, 2) << " mm\n";

    // Time per frame (the Window solves every frame, 60 Hz).
    std::mt19937 trng(65);
    std::vector<std::pair<Camera, std::vector<MarkerDetection>>> frames;
    while (frames.size() < 200) {
        Camera c = randomPoseAt(trng, 0.45, 0.55);
        auto d = detect(layout, c, trng);
        if (d.size() >= 3) frames.push_back({c, d});
    }
    const auto start = std::chrono::steady_clock::now();
    size_t markers = 0;
    for (const auto& [c, d] : frames) markers += estimateMarkerPose(layout, d, c.k).usedIds.size();
    const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count() / frames.size();
    std::cout << "  time per frame " << fixed(ms, 3) << " ms (" << fixed(double(markers) / frames.size(), 1) << " markers)\n";
}

// ---- Few markers, corners outside the image, frontal views --------------------------------------------

void fewMarkers() {
    const MarkerLayout layout = sampleLayout();
    std::mt19937 rng(71);
    // One, two and three markers chosen from the visible ones, many random views at 0.5 m.
    for (int count : {1, 2, 3}) {
        SweepStats s;
        int ambiguous = 0, poses = 0;
        while (poses < 300) {
            const Camera camera = randomPoseAt(rng, 0.45, 0.55);
            auto d = detect(layout, camera, rng);
            if (static_cast<int>(d.size()) < count) continue;
            std::shuffle(d.begin(), d.end(), rng);
            d.resize(count);
            ++poses;
            MarkerPoseOptions o;
            o.rejectAmbiguous = false; // measure everything, then count the flag
            const MarkerPose p = estimateMarkerPose(layout, d, camera.k, o);
            if (!p.ok) continue;
            ambiguous += p.ambiguous;
            if (p.ambiguous) continue;
            s.add(p, camera);
        }
        s.poses = poses;
        report(std::to_string(count) + " marker(s) at 0.5 m (unambiguous " + std::to_string(s.ok) + ", ambiguous " + std::to_string(ambiguous) + ")", s);
        expect(s.ok + ambiguous > 0, "few markers still give poses");
        // The reported uncertainty follows the real error (within a factor that covers the spread).
        if (!s.position.empty())
            expect(percentile(s.position, 0.5) <= 4 * percentile(s.sigma, 0.5) + 0.5, "predicted sigma is not far below the error");
    }

    // A single 3 cm marker from 0.5 m: its two IPPE poses (the camera mirrored about the line of
    // sight) fit almost equally. Straight on, both are a few degrees off and the estimator must not
    // claim more: it refuses the pose as ambiguous or reports a large uncertainty. From 45 degrees
    // the two are far apart, and the previous pose picks the right one.
    const MarkerLayout one = subset(layout, [](const MarkerPlacement& m) { return m.id == 1; });
    const Vec3 c1 = one.markers[0].centre();
    std::uniform_real_distribution<double> wobble(-0.02, 0.02);
    int refused = 0, modest = 0, trials = 0;
    std::vector<double> frontalRotation;
    for (int i = 0; i < 50; ++i) {
        const Camera camera = lookAt(phoneIntrinsics(), c1 + Vec3{wobble(rng), wobble(rng), 0.5}, c1, {0, 1, 0});
        const auto d = detect(one, camera, rng);
        if (d.size() != 1) continue;
        ++trials;
        const MarkerPose alone = estimateMarkerPose(one, d, camera.k);
        refused += !alone.ok && alone.reason == "ambiguous";
        if (alone.ok) {
            modest += alone.rotationSigmaDeg >= 0.5 && !SweepStats::wellConditioned(alone);
            frontalRotation.push_back(rotationErrorDeg(alone, camera));
        }
    }
    std::cout << "  1 marker straight on at 0.5 m: refused as ambiguous " << refused << "/" << trials << ", the rest report sigma >= 0.5 deg "
              << modest << "/" << trials - refused << " (rotation error max " << fixed(percentile(frontalRotation, 1.0), 2) << " deg)\n";
    expect(trials == 50 && refused + modest == trials, "a lone frontal marker is never reported as a good pose");

    int obliqueAmbiguous = 0, decided = 0, wrongSide = 0;
    std::vector<double> obliqueRotation;
    for (int i = 0; i < 50; ++i) {
        const double a = (45 + 10 * wobble(rng) / 0.02) * kPi / 180;
        const Vec3 eye = c1 + Vec3{0.5 * std::sin(a), wobble(rng), 0.5 * std::cos(a)};
        const Camera camera = lookAt(phoneIntrinsics(), eye, c1, {0, 1, 0});
        const auto d = detect(one, camera, rng);
        if (d.size() != 1) continue;
        MarkerPoseOptions o;
        o.rejectAmbiguous = false;
        obliqueAmbiguous += estimateMarkerPose(one, d, camera.k, o).ambiguous;
        MarkerPose previous; // where the camera was a moment ago: 1 cm and 2 degrees away
        previous.ok = true;
        previous.worldFromCamera = lookAt(phoneIntrinsics(), eye + Vec3{0.01, 0, 0}, c1 + Vec3{0, 0.01, 0}, {0, 1, 0}).worldFromCamera;
        const MarkerPose p = estimateMarkerPose(one, d, camera.k, {}, &previous);
        if (!p.ok) continue;
        ++decided;
        obliqueRotation.push_back(rotationErrorDeg(p, camera));
        wrongSide += rotationErrorDeg(p, camera) > 10;
    }
    std::cout << "  1 marker from 45 deg at 0.5 m: ambiguous alone " << obliqueAmbiguous << "/50, with the previous pose " << decided
              << "/50 ok, wrong side " << wrongSide << ", rotation error max " << fixed(percentile(obliqueRotation, 1.0), 2) << " deg\n";
    expect(decided >= 45 && wrongSide == 0, "the previous pose picks the right one of the two poses");
}

void cornersOutside() {
    const MarkerLayout layout = sampleLayout();
    std::mt19937 rng(81);
    int frames = 0, withPartial = 0;
    SweepStats s;
    for (int i = 0; i < 300; ++i) {
        const Camera camera = randomPoseAt(rng, 0.30, 0.45); // nearer: markers at the image edge
        DetectOptions o;
        o.keepPartial = true;
        const auto d = detect(layout, camera, rng, o);
        int partial = 0;
        for (const auto& m : d)
            for (const auto& p : m.corners)
                if (p.x < 0 || p.y < 0 || p.x > camera.k.width || p.y > camera.k.height) {
                    ++partial;
                    break;
                }
        if (partial == 0 || static_cast<int>(d.size()) - partial < 3) continue;
        ++frames;
        withPartial += partial;
        const MarkerPose p = estimateMarkerPose(layout, d, camera.k);
        expect(p.ignored.count("outside_image") && p.ignored.at("outside_image") == partial, "markers leaving the image are ignored");
        if (p.ok) s.add(p, camera);
    }
    s.poses = frames;
    report("corners outside the image (" + std::to_string(withPartial) + " partial markers ignored)", s);
    expect(frames >= 50 && s.ok == frames, "partial markers do not prevent the pose");
    expectT61(s, "partial markers");

    // Only partial markers: nothing to use.
    const Camera camera = lookAt(phoneIntrinsics(), {-0.18, 0.0, 0.12}, {-0.18 + 0.12, 0.0, 0.0}, {0, 1, 0});
    DetectOptions o;
    o.keepPartial = true;
    o.sigmaPx = 0;
    std::vector<MarkerDetection> partialOnly;
    for (const auto& m : detect(layout, camera, rng, o)) {
        bool out = false;
        for (const auto& p : m.corners) out = out || p.x < 0 || p.x > camera.k.width || p.y < 0 || p.y > camera.k.height;
        if (out) partialOnly.push_back(m);
    }
    if (!partialOnly.empty()) {
        const MarkerPose p = estimateMarkerPose(layout, partialOnly, camera.k);
        expect(!p.ok && p.reason == "no_markers", "only partial markers: no pose");
    }
}

void frontal() {
    const MarkerLayout layout = sampleLayout();
    std::mt19937 rng(91);
    // (a) Straight in front of A at 0.5 m with the whole sample layout: A's strip and the desk.
    // (b) A's coplanar strip only (one column of markers: a weak, nearly collinear set).
    // (c) A frame of markers on all four sides of a screen, coplanar but spread.
    MarkerLayout frame;
    frame.dictionary = "aruco_4x4_50";
    frame.calibrationStatus = "sample";
    int id = 0;
    for (int side = 0; side < 4; ++side)
        for (int i = 0; i < 4; ++i) {
            const double s = -0.105 + 0.07 * i, o = 0.18;
            const Vec3 centre = side == 0 ? Vec3{-o, s, 0} : side == 1 ? Vec3{o, s, 0} : side == 2 ? Vec3{s, -o, 0} : Vec3{s, o, 0};
            MarkerPlacement m;
            m.id = id++;
            m.corners = {centre + Vec3{-0.015, 0.015, 0}, centre + Vec3{0.015, 0.015, 0}, centre + Vec3{0.015, -0.015, 0},
                         centre + Vec3{-0.015, -0.015, 0}};
            frame.markers.push_back(m);
        }
    struct Case {
        std::string name;
        MarkerLayout layout;
        bool expectTarget;
    };
    const std::vector<Case> cases{
        {"frontal, whole sample layout", layout, true},
        {"frontal, A's strip only (one column)", subset(layout, [](const MarkerPlacement& m) { return m.id <= 4; }), false},
        {"frontal, frame on 4 sides", frame, true},
    };
    std::uniform_real_distribution<double> wobble(-0.03, 0.03);
    for (const auto& c : cases) {
        SweepStats s;
        int planar = 0, ambiguous = 0;
        for (int i = 0; i < 200; ++i) {
            const Vec3 eye{wobble(rng), wobble(rng), 0.5 + wobble(rng)};
            const Camera camera = lookAt(phoneIntrinsics(), eye, {wobble(rng), wobble(rng), -0.10}, {0, 1, 0});
            const auto d = detect(c.layout, camera, rng);
            if (d.empty()) continue;
            ++s.poses;
            const MarkerPose p = estimateMarkerPose(c.layout, d, camera.k);
            planar += p.planar;
            ambiguous += p.ambiguous;
            if (!p.ok) continue;
            s.add(p, camera);
        }
        report(c.name + " (planar " + std::to_string(planar) + ", ambiguous " + std::to_string(ambiguous) + ")", s);
        if (c.expectTarget) {
            expect(s.ok == s.poses && s.poses >= 190, c.name + ": every frame gives a pose");
            expectT61(s, c.name);
        }
    }
}

// ---- Synthetic photographs through OpenCV's detector --------------------------------------------------

// The printed markers (black pattern, white quiet zone of one cell) seen by the camera: drawn at
// twice the resolution and averaged down, slightly blurred, with sensor noise.
cv::Mat photograph(const MarkerLayout& layout, const std::vector<MarkerDetection>& truth, const CameraIntrinsics& k) {
    const int scale = 2, cell = 16;
    cv::Mat big(k.height * scale, k.width * scale, CV_32FC1);
    for (int y = 0; y < big.rows; ++y) big.row(y).setTo(90 + 60.0 * y / big.rows); // a dim, uneven room
    for (const auto& t : truth) {
        const cv::Mat cells = arucoCells(layout.dictionary, t.id);
        const int n = cells.rows;
        cv::Mat framed(n + 2, n + 2, CV_8UC1, cv::Scalar(255));
        cells.copyTo(framed(cv::Rect(1, 1, n, n)));
        cv::Mat texture;
        cv::resize(framed, texture, {}, cell, cell, cv::INTER_NEAREST);
        texture.convertTo(texture, CV_32F, (215.0 - 25.0) / 255.0, 25.0); // paper 215, ink 25
        // Texture pixel u covers [u - 0.5, u + 0.5]; image pixel p of the 1x image is 2p + 0.5 at 2x.
        const double a = cell - 0.5, b = cell + n * cell - 0.5;
        const std::vector<cv::Point2f> from{{float(a), float(a)}, {float(b), float(a)}, {float(b), float(b)}, {float(a), float(b)}};
        std::vector<cv::Point2f> to;
        for (const auto& p : t.corners) to.emplace_back(float(p.x * scale + 0.5), float(p.y * scale + 0.5));
        const cv::Mat h = cv::getPerspectiveTransform(from, to);
        std::vector<cv::Point2f> outline{{-0.5f, -0.5f}, {texture.cols - 0.5f, -0.5f}, {texture.cols - 0.5f, texture.rows - 0.5f}, {-0.5f, texture.rows - 0.5f}};
        cv::perspectiveTransform(outline, outline, h);
        const cv::Rect box = cv::boundingRect(outline) & cv::Rect(0, 0, big.cols, big.rows);
        if (box.empty()) continue;
        const cv::Mat shift(cv::Matx33d(1, 0, -box.x, 0, 1, -box.y, 0, 0, 1));
        cv::Mat warped, alpha;
        cv::warpPerspective(texture, warped, shift * h, box.size(), cv::INTER_LINEAR, cv::BORDER_CONSTANT, 0);
        cv::warpPerspective(cv::Mat(texture.size(), CV_32FC1, cv::Scalar(1)), alpha, shift * h, box.size(), cv::INTER_LINEAR, cv::BORDER_CONSTANT, 0);
        cv::Mat roi = big(box);
        roi = roi.mul(1 - alpha) + warped.mul(alpha);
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

void syntheticPhotographs() {
    if (!arucoAvailable()) {
        std::cout << "  synthetic photographs: not_run (this OpenCV has no ArUco)\n";
        return;
    }
    const MarkerLayout layout = sampleLayout();
    std::mt19937 rng(111);
    cv::setRNGSeed(111);
    SweepStats s;
    std::vector<double> cornerError;
    int expected = 0, found = 0, wrong = 0, frames = 0;
    while (frames < 40) {
        const Camera camera = randomPoseAt(rng, 0.45, 0.55);
        DetectOptions o;
        o.sigmaPx = 0;
        const auto truth = detect(layout, camera, rng, o); // the visible markers, noise-free
        if (truth.size() < 3) continue;
        ++frames;
        const cv::Mat image = photograph(layout, truth, camera.k);
        std::vector<MarkerDetection> detections;
        for (const auto& f : arucoDetect(image, layout.dictionary)) {
            MarkerDetection d;
            d.id = f.id;
            d.corners = f.corners;
            detections.push_back(d);
            const auto t = std::find_if(truth.begin(), truth.end(), [&](const MarkerDetection& m) { return m.id == f.id; });
            if (t == truth.end()) {
                ++wrong;
                continue;
            }
            ++found;
            for (int j = 0; j < 4; ++j) cornerError.push_back(cv::norm(f.corners[j] - t->corners[j]));
        }
        expected += static_cast<int>(truth.size());
        ++s.poses;
        const MarkerPose p = estimateMarkerPose(layout, detections, camera.k);
        if (p.ok) s.add(p, camera);
    }
    std::cout << "  synthetic photographs (OpenCV ArUco, sub-pixel): found " << found << "/" << expected << " markers, " << wrong
              << " wrong ids, corner error median " << fixed(percentile(cornerError, 0.5), 2) << " px p95 " << fixed(percentile(cornerError, 0.95), 2)
              << " px max " << fixed(percentile(cornerError, 1.0), 2) << " px\n";
    report("pose from the photographs", s);
    expect(found >= 0.8 * expected && wrong == 0, "the detector finds most markers and no wrong ids");
    expect(s.ok >= s.poses - 1, "the photographs give poses");
    expectT61(s, "photographs");
}

// ---- Close to a screen: how often markers are in view ------------------------------------------------

void closeRange() {
    const MarkerLayout layout = sampleLayout();
    std::mt19937 rng(101);
    struct Face {
        std::string name;
        Vec3 centre, normal, right, up;
    };
    const std::vector<Face> faces{
        {"A", {0, 0, 0}, {0, 0, 1}, {1, 0, 0}, {0, 1, 0}},
        {"B", {0.16, 0, -0.16}, {1, 0, 0}, {0, 0, -1}, {0, 1, 0}},
        {"C", {0, 0.16, -0.16}, {0, 1, 0}, {1, 0, 0}, {0, 0, -1}},
    };
    std::uniform_real_distribution<double> lateral(-0.10, 0.10), look(-0.08, 0.08), depth(0.05, 0.15), roll(-25, 25);
    std::cout << "  close to a screen (phone 12-28 cm in front, looking into the box; share of frames):\n";
    for (const auto& f : faces) {
        std::cout << "    " << f.name << ":";
        for (double lo : {0.12, 0.16, 0.20, 0.24}) {
            int frames = 0, one = 0, two = 0, good = 0;
            for (int i = 0; i < 400; ++i) {
                std::uniform_real_distribution<double> distance(lo, lo + 0.04);
                const Vec3 eye = f.centre + f.normal * distance(rng) + f.right * lateral(rng) + f.up * lateral(rng);
                const Vec3 target = f.centre - f.normal * depth(rng) + f.right * look(rng) + f.up * look(rng);
                const Camera camera = lookAt(phoneIntrinsics(), eye, target, f.name == "C" ? Vec3{0, 0, -1} : Vec3{0, 1, 0}, roll(rng));
                const auto d = detect(layout, camera, rng);
                ++frames;
                one += d.size() >= 1;
                two += d.size() >= 2;
                if (!d.empty()) {
                    const MarkerPose p = estimateMarkerPose(layout, d, camera.k);
                    good += p.ok && positionErrorMm(p, camera) <= 5 && rotationErrorDeg(p, camera) <= 0.5;
                }
            }
            std::cout << "  " << int(lo * 100) << "-" << int(lo * 100 + 4) << " cm: >=1 " << int(100.0 * one / frames) << "% >=2 "
                      << int(100.0 * two / frames) << "% good " << int(100.0 * good / frames) << "%";
        }
        std::cout << "\n";
    }
    ++checks;
}

} // namespace

int main() {
    try {
        std::cout << "madoverse marker pose (synthetic camera; not a real phone, SPEC 0.5)\n";
        layoutFile();
        intrinsicsAndInputs();
        t61Accuracy();
        fewMarkers();
        cornersOutside();
        frontal();
        syntheticPhotographs();
        closeRange();
    } catch (const std::exception& e) {
        std::cerr << "FAIL after " << checks << " checks: " << e.what() << "\n";
        return 1;
    }
    std::cout << "madoverse marker pose: " << checks << " checks passed (T61 registration part, synthetic)\n";
    return 0;
}
