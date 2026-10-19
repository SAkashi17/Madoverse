// M2 tracking tests (SPEC 18.1): T09, T10, T11, T12, T28, T29 (eye/landmark/render-eye part).
// Synthetic, noise-free input: the five face-model points are placed at a known world eye and
// projected into known cameras with distortion; expected values come from that construction.
#include "madoverse/stereo.hpp"
#include "madoverse/tracking.hpp"

#include <opencv2/calib3d.hpp>
#include <opencv2/imgcodecs.hpp>
#include <opencv2/imgproc.hpp>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <random>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

using namespace madoverse;

namespace {

int checks = 0;
const std::string root = PORTAL_RESOURCE_ROOT;
constexpr double kPi = 3.14159265358979323846;
constexpr int64_t kMs = 1'000'000;
constexpr int64_t kFrameNs = 33'333'333;

void expect(bool condition, const std::string& message) {
    ++checks;
    if (!condition) throw std::runtime_error(message);
}

void nearly(double actual, double expected, double tolerance, const std::string& message) {
    ++checks;
    if (!(std::abs(actual - expected) <= tolerance)) {
        std::ostringstream out;
        out << message << ": actual " << actual << ", expected " << expected << ", tolerance " << tolerance;
        throw std::runtime_error(out.str());
    }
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

std::filesystem::path tempDir(const std::string& name) {
    auto p = std::filesystem::temp_directory_path() / ("madoverse-tracking-" + name);
    std::filesystem::remove_all(p);
    std::filesystem::create_directories(p);
    return p;
}

// ---- Synthetic rig: two cameras above screen A looking at the viewer (+Z in W).
Mat4 pose(const Vec3& xAxis, const Vec3& yAxis, const Vec3& zAxis, const Vec3& position) {
    Mat4 m = Mat4::identity();
    const Vec3 axes[3] = {xAxis, yAxis, zAxis};
    for (int col = 0; col < 3; ++col) {
        m.m[col * 4 + 0] = axes[col].x;
        m.m[col * 4 + 1] = axes[col].y;
        m.m[col * 4 + 2] = axes[col].z;
    }
    m.m[12] = position.x;
    m.m[13] = position.y;
    m.m[14] = position.z;
    return m;
}

portal::TrackingCalibration camera(const Mat4& worldFromCamera, double k1, double fx = 900) {
    portal::TrackingCalibration c;
    c.imageWidth = 1280;
    c.imageHeight = 720;
    c.cameraMatrix = {fx, 0, 640, 0, fx, 360, 0, 0, 1};
    c.distortion = {k1, -0.01, 0, 0, 0};
    c.worldFromCamera = worldFromCamera;
    c.approximate = false;
    portal::validateTrackingCalibration(c);
    return c;
}

portal::TrackingCalibration leftCamera(double k1 = 0.03) {
    return camera(pose({-1, 0, 0}, {0, -1, 0}, {0, 0, 1}, {0, 0.22, 0}), k1);
}

portal::TrackingCalibration rightCamera(double k1 = -0.02) {
    const double t = 5 * kPi / 180; // toe-in towards the centre line
    return camera(pose({-std::cos(t), 0, -std::sin(t)}, {0, -1, 0}, {-std::sin(t), 0, std::cos(t)}, {0.12, 0.22, 0}), k1);
}

StereoCalibration rig(const portal::TrackingCalibration& left, const portal::TrackingCalibration& right) {
    StereoCalibration s;
    s.leftId = "cam_primary";
    s.rightId = "cam_secondary";
    s.leftIntrinsicsHash = intrinsicsHash(left);
    s.rightIntrinsicsHash = intrinsicsHash(right);
    s.rightFromLeft = RigidTransform::fromMatrix(right.worldFromCamera).inverse() * RigidTransform::fromMatrix(left.worldFromCamera);
    s.board = {9, 6, 0.03};
    return s;
}

// Face-model points (personal scale 1) for a world eye position and a head yaw, as seen from
// the left camera at neutral pose (head axes = camera axes), in world coordinates.
std::array<Vec3, 5> facePoints(const portal::TrackingCalibration& left, const Vec3& eyeWorld, double yawDegrees) {
    const RigidTransform worldFromCamera = RigidTransform::fromMatrix(left.worldFromCamera);
    const Vec3 eyeCamera = worldFromCamera.inverse().apply(eyeWorld);
    const double y = yawDegrees * kPi / 180;
    const cv::Matx33d head(std::cos(y), 0, std::sin(y), 0, 1, 0, -std::sin(y), 0, std::cos(y));
    const cv::Vec3d eyeHead(left.eyeHeadM.x, left.eyeHeadM.y, left.eyeHeadM.z);
    const cv::Vec3d translation = cv::Vec3d(eyeCamera.x, eyeCamera.y, eyeCamera.z) - head * eyeHead;
    std::array<Vec3, 5> out;
    for (int i = 0; i < 5; ++i) {
        const auto& m = left.facePointsHeadM[i];
        const cv::Vec3d c = head * cv::Vec3d(m.x, m.y, m.z) + translation;
        out[i] = worldFromCamera.apply({c[0], c[1], c[2]});
    }
    return out;
}

Landmarks project(const portal::TrackingCalibration& cam, const std::array<Vec3, 5>& world) {
    const RigidTransform cameraFromWorld = RigidTransform::fromMatrix(cam.worldFromCamera).inverse();
    std::vector<cv::Point3d> points;
    for (const auto& w : world) {
        const Vec3 c = cameraFromWorld.apply(w);
        points.emplace_back(c.x, c.y, c.z);
    }
    std::vector<cv::Point2d> pixels;
    cv::projectPoints(points, cv::Vec3d(0, 0, 0), cv::Vec3d(0, 0, 0), cv::Matx33d(cam.cameraMatrix.data()),
                      cv::Mat(cam.distortion), pixels);
    Landmarks out{};
    for (int i = 0; i < 5; ++i) out[i] = {pixels[i].x, pixels[i].y};
    return out;
}

LandmarkObservation face(const std::string& cameraId, uint64_t sequence, int64_t receivedNs, const Landmarks& l,
                         int index = 0) {
    LandmarkObservation o;
    o.cameraId = cameraId;
    o.frameSequence = sequence;
    o.receivedNs = receivedNs;
    o.completedNs = receivedNs + 15 * kMs;
    o.candidateIndex = index;
    o.confidence = 0.95;
    double minX = 1e9, minY = 1e9, maxX = -1e9, maxY = -1e9;
    for (const auto& p : l) {
        minX = std::min(minX, p[0]), maxX = std::max(maxX, p[0]);
        minY = std::min(minY, p[1]), maxY = std::max(maxY, p[1]);
    }
    o.rectanglePx = {minX - 30, minY - 40, maxX - minX + 60, maxY - minY + 80};
    o.landmarksPx = l;
    return o;
}

Screens l2() { return loadScreens(root + "/config/sample/madoverse/screens-l2.json"); }

// ---------------------------------------------------------------------------------------------
void t10StereoGeometry() {
    const auto L = leftCamera(), R = rightCamera();
    const StereoCalibration stereo = rig(L, R);
    validateStereoCalibration(stereo, L, R);
    nearly(stereo.baselineM(), 0.12, 1e-12, "T10 rig baseline");
    for (const Vec3& eye : {Vec3{0, 0, 0.75}, Vec3{0.1, -0.05, 0.6}, Vec3{-0.15, 0.1, 1.1}})
        for (double yaw : {0.0, 20.0, -25.0}) {
            const auto world = facePoints(L, eye, yaw);
            const Landmarks lp = project(L, world), rp = project(R, world);
            const StereoEye s = triangulateFace(stereo, L, R, lp, rp);
            expect(s.valid, "T10 noise-free stereo is valid: " + s.reason);
            nearly(portal::length(s.eyeWorldM - eye), 0, 1e-5, "T10 stereo eye within 1e-5 m");
            expect(s.reprojectionRmsPx < 1e-3 && s.minIntersectionDegrees >= 2 && s.fitRmsM < 1e-6, "T10 residuals");
            nearly(s.yawDegrees, yaw, 1e-4, "T10 head yaw");
            // The mono path of either camera agrees (used by the fallback).
            nearly(portal::length(portal::estimateFacePose(L, lp).eyeWorldM - eye), 0, 1e-5, "T10 mono left agrees");
        }
    const auto world = facePoints(L, {0.02, 0.03, 0.8}, 10);
    const Landmarks lp = project(L, world), rp = project(R, world);
    Landmarks swappedEyes = rp;
    std::swap(swappedEyes[0], swappedEyes[1]);
    expect(!triangulateFace(stereo, L, R, lp, swappedEyes).valid, "T10 wrong correspondence (eyes swapped in one camera) rejected");
    Landmarks swappedMouth = rp;
    std::swap(swappedMouth[2], swappedMouth[3]);
    expect(!triangulateFace(stereo, L, R, lp, swappedMouth).valid, "T10 wrong correspondence (nose/mouth) rejected");
    expect(!triangulateFace(stereo, L, R, rp, lp).valid, "T10 left and right images swapped rejected");
    // A face 12 m away: the rays meet at less than 2 degrees.
    const auto far = facePoints(L, {0, 0, 12}, 0);
    const StereoEye farEye = triangulateFace(stereo, L, R, project(L, far), project(R, far));
    expect(!farEye.valid && farEye.reason == "small_intersection_angle", "T10 insufficient intersection angle: " + farEye.reason);
    // Points behind the cameras (mirrored through the left optical centre).
    std::array<Vec3, 5> behind;
    const RigidTransform wl = RigidTransform::fromMatrix(L.worldFromCamera);
    for (int i = 0; i < 5; ++i) {
        const Vec3 c = wl.inverse().apply(world[i]);
        behind[i] = wl.apply(-c);
    }
    const StereoEye behindEye = triangulateFace(stereo, L, R, project(L, behind), project(R, behind));
    expect(!behindEye.valid && behindEye.reason == "negative_depth", "T10 negative depth rejected: " + behindEye.reason);
    // Calibration-level faults.
    StereoCalibration zero = stereo;
    zero.rightFromLeft.t = {0, 0, 0};
    expectThrows([&] { validateStereoCalibration(zero, L, R); }, "baseline", "T10 zero baseline rejected");
    StereoCalibration sameIds = stereo;
    sameIds.rightId = sameIds.leftId;
    expectThrows([&] { validateStereoCalibration(sameIds, L, R); }, "two different camera IDs", "T10 identical camera IDs rejected");
    const auto refocused = camera(R.worldFromCamera, -0.02, 905);
    expectThrows([&] { validateStereoCalibration(stereo, L, refocused); }, "intrinsics changed", "T10 changed intrinsics rejected");
    // Save and reload keep the exact transform.
    const auto dir = tempDir("stereo");
    saveStereoCalibration(stereo, (dir / "stereo.json").string());
    const StereoCalibration loaded = loadStereoCalibration((dir / "stereo.json").string());
    expect(loaded.leftId == stereo.leftId && loaded.rightIntrinsicsHash == stereo.rightIntrinsicsHash, "T10 reload ids and hashes");
    for (int i = 0; i < 9; ++i) nearly(loaded.rightFromLeft.r[i], stereo.rightFromLeft.r[i], 0, "T10 reload R");
    nearly(portal::length(loaded.rightFromLeft.t - stereo.rightFromLeft.t), 0, 0, "T10 reload t");
    nearly(portal::length(Vec3{worldFromRightCamera(stereo, L).m[12], worldFromRightCamera(stereo, L).m[13],
                               worldFromRightCamera(stereo, L).m[14]} - Vec3{0.12, 0.22, 0}),
           0, 1e-12, "T10 T_W_Cright = T_W_Cleft * inverse(T_Cright_Cleft)");
}

// Board views seen by both cameras: corners from the known rig (and images for the CLI).
struct BoardViews {
    std::vector<std::vector<cv::Point2f>> left, right;
    std::vector<std::pair<RigidTransform, RigidTransform>> poses; // camera-from-board, left and right
};

BoardViews boardViews(const portal::ChessboardSpec& board, const portal::TrackingCalibration& L,
                      const StereoCalibration& stereo) {
    BoardViews v;
    const auto object = portal::chessboardPoints(board);
    for (int i = 0; i < 8; ++i) {
        const double ax = (-12 + 3.5 * i) * kPi / 180, ay = 12 * std::sin(i * 0.9) * kPi / 180;
        cv::Matx33d rx(1, 0, 0, 0, std::cos(ax), -std::sin(ax), 0, std::sin(ax), std::cos(ax));
        cv::Matx33d ry(std::cos(ay), 0, std::sin(ay), 0, 1, 0, -std::sin(ay), 0, std::cos(ay));
        const cv::Matx33d r = ry * rx;
        RigidTransform leftFromBoard;
        for (int a = 0; a < 3; ++a)
            for (int b = 0; b < 3; ++b) leftFromBoard.r[a * 3 + b] = r(a, b);
        leftFromBoard.t = {0.02 - 0.12 + 0.01 * (i % 3), -0.075 + 0.012 * (i % 2), 0.55 + 0.03 * i};
        const RigidTransform rightFromBoard = stereo.rightFromLeft * leftFromBoard;
        auto corners = [&](const portal::TrackingCalibration& cam, const RigidTransform& t) {
            std::vector<cv::Point3d> points;
            for (const auto& p : object) {
                const Vec3 c = t.apply({p.x, p.y, p.z});
                points.emplace_back(c.x, c.y, c.z);
            }
            std::vector<cv::Point2d> pixels;
            cv::projectPoints(points, cv::Vec3d(0, 0, 0), cv::Vec3d(0, 0, 0), cv::Matx33d(cam.cameraMatrix.data()),
                              cv::Mat(cam.distortion), pixels);
            std::vector<cv::Point2f> out;
            for (const auto& p : pixels) out.emplace_back(static_cast<float>(p.x), static_cast<float>(p.y));
            return out;
        };
        v.left.push_back(corners(L, leftFromBoard));
        v.poses.push_back({leftFromBoard, rightFromBoard});
    }
    return v;
}

void t10StereoCalibration() {
    const auto L = leftCamera(), R = rightCamera();
    const StereoCalibration truth = rig(L, R);
    const portal::ChessboardSpec board{9, 6, 0.03};
    BoardViews views = boardViews(board, L, truth);
    const auto object = portal::chessboardPoints(board);
    for (const auto& p : views.poses) {
        std::vector<cv::Point3d> points;
        for (const auto& o : object) {
            const Vec3 c = p.second.apply({o.x, o.y, o.z});
            points.emplace_back(c.x, c.y, c.z);
        }
        std::vector<cv::Point2d> pixels;
        cv::projectPoints(points, cv::Vec3d(0, 0, 0), cv::Vec3d(0, 0, 0), cv::Matx33d(R.cameraMatrix.data()), cv::Mat(R.distortion), pixels);
        std::vector<cv::Point2f> out;
        for (const auto& q : pixels) out.emplace_back(static_cast<float>(q.x), static_cast<float>(q.y));
        views.right.push_back(out);
    }
    const StereoCalibration found = calibrateStereo(board, L, R, "cam_primary", "cam_secondary", views.left, views.right);
    for (int i = 0; i < 9; ++i) nearly(found.rightFromLeft.r[i], truth.rightFromLeft.r[i], 1e-5, "T10 stereoCalibrate R");
    nearly(portal::length(found.rightFromLeft.t - truth.rightFromLeft.t), 0, 1e-5, "T10 stereoCalibrate t");
    expect(found.rmsPx < 0.01, "T10 stereoCalibrate residual on exact corners");
    expectThrows([&] { calibrateStereo(board, L, R, "a", "b", {views.left[0]}, {views.right[0]}); }, "at least three",
                 "T10 too few stereo views rejected");
}

// The CLI on rendered board images (no distortion, so a homography renders the board exactly).
cv::Mat boardImage(const portal::ChessboardSpec& b, const portal::TrackingCalibration& cam, const RigidTransform& cameraFromBoard) {
    const int square = 80;
    cv::Mat texture((b.rows + 1) * square, (b.cols + 1) * square, CV_8U, cv::Scalar(255));
    for (int y = 0; y <= b.rows; ++y)
        for (int x = 0; x <= b.cols; ++x)
            if ((x + y) % 2 == 0) cv::rectangle(texture, {x * square, y * square, square, square}, cv::Scalar(0), cv::FILLED);
    const double s = b.squareM;
    std::vector<cv::Point3d> border;
    for (const Vec3& p : {Vec3{-s, -s, 0}, Vec3{b.cols * s, -s, 0}, Vec3{b.cols * s, b.rows * s, 0}, Vec3{-s, b.rows * s, 0}}) {
        const Vec3 c = cameraFromBoard.apply(p);
        border.emplace_back(c.x, c.y, c.z);
    }
    std::vector<cv::Point2d> projected;
    cv::projectPoints(border, cv::Vec3d(0, 0, 0), cv::Vec3d(0, 0, 0), cv::Matx33d(cam.cameraMatrix.data()), cv::Mat(cam.distortion), projected);
    const std::vector<cv::Point2f> source{{0, 0}, {float(texture.cols), 0}, {float(texture.cols), float(texture.rows)}, {0, float(texture.rows)}};
    std::vector<cv::Point2f> target;
    for (const auto& p : projected) target.emplace_back(float(p.x), float(p.y));
    cv::Mat out;
    cv::warpPerspective(texture, out, cv::getPerspectiveTransform(source, target), {cam.imageWidth, cam.imageHeight},
                        cv::INTER_LINEAR, cv::BORDER_CONSTANT, cv::Scalar(190));
    return out;
}

void writeTrackingCalibration(const portal::TrackingCalibration& c, const std::string& path) {
    std::ofstream out(path);
    out << std::setprecision(17) << "{\n  \"schema_version\": 1,\n  \"image_width_px\": " << c.imageWidth
        << ",\n  \"image_height_px\": " << c.imageHeight << ",\n  \"camera_matrix\": [";
    for (int i = 0; i < 9; ++i) out << (i ? ", " : "") << c.cameraMatrix[i];
    out << "],\n  \"distortion\": [";
    for (size_t i = 0; i < c.distortion.size(); ++i) out << (i ? ", " : "") << c.distortion[i];
    out << "],\n  \"T_W_C_column_major\": [";
    for (int i = 0; i < 16; ++i) out << (i ? ", " : "") << c.worldFromCamera.m[i];
    out << "],\n  \"face_points_head_m\": [";
    for (int i = 0; i < 5; ++i)
        out << (i ? ", " : "") << '[' << c.facePointsHeadM[i].x << ", " << c.facePointsHeadM[i].y << ", " << c.facePointsHeadM[i].z << ']';
    out << "],\n  \"eye_head_m\": [" << c.eyeHeadM.x << ", " << c.eyeHeadM.y << ", " << c.eyeHeadM.z
        << "],\n  \"face_scale\": 1,\n  \"approximate\": 0,\n  \"calibration_generation\": 1\n}\n";
}

void t10StereoCalibrationCommand() {
    const auto L = camera(pose({-1, 0, 0}, {0, -1, 0}, {0, 0, 1}, {0, 0.22, 0}), 0.0);
    const double t = 5 * kPi / 180;
    auto R = camera(pose({-std::cos(t), 0, -std::sin(t)}, {0, -1, 0}, {-std::sin(t), 0, std::cos(t)}, {0.12, 0.22, 0}), 0.0);
    R.distortion = {0, 0, 0, 0, 0};
    auto Lz = L;
    Lz.distortion = {0, 0, 0, 0, 0};
    const StereoCalibration truth = rig(Lz, R);
    const portal::ChessboardSpec board{9, 6, 0.03};
    const BoardViews views = boardViews(board, Lz, truth);
    const auto dir = tempDir("stereo-cli");
    writeTrackingCalibration(Lz, (dir / "left.json").string());
    writeTrackingCalibration(R, (dir / "right.json").string());
    std::string pairs;
    for (size_t i = 0; i < views.poses.size(); ++i) {
        const auto l = dir / ("left" + std::to_string(i) + ".png"), r = dir / ("right" + std::to_string(i) + ".png");
        expect(cv::imwrite(l.string(), boardImage(board, Lz, views.poses[i].first)) &&
                   cv::imwrite(r.string(), boardImage(board, R, views.poses[i].second)),
               "T10 synthetic stereo images written");
        pairs += " " + l.string() + " " + r.string();
    }
    const std::string output = (dir / "stereo.json").string();
    const std::string command = root + "/build/madoverse-calibrate stereo --left " + (dir / "left.json").string() +
                                " --right " + (dir / "right.json").string() +
                                " --left-id cam_primary --right-id cam_secondary --cols 9 --rows 6 --square-m 0.03 --output " +
                                output + " --pairs" + pairs + " > " + (dir / "cli.log").string() + " 2>&1";
    expect(std::system(command.c_str()) == 0, "T10 madoverse-calibrate stereo succeeds on rendered pairs");
    const StereoCalibration found = loadStereoCalibration(output);
    nearly(portal::length(found.rightFromLeft.t - truth.rightFromLeft.t), 0, 2e-3, "T10 CLI baseline vector within 2 mm");
    for (int i = 0; i < 9; ++i) nearly(found.rightFromLeft.r[i], truth.rightFromLeft.r[i], 2e-3, "T10 CLI rotation");
    expect(found.rmsPx < 0.5, "T10 CLI RMS below 0.5 px");
    const std::string tooFew = root + "/build/madoverse-calibrate stereo --left " + (dir / "left.json").string() + " --right " +
                               (dir / "right.json").string() + " --left-id a --right-id b --cols 9 --rows 6 --square-m 0.03 --output " +
                               (dir / "few.json").string() + " --pairs " + (dir / "left0.png").string() + " " +
                               (dir / "right0.png").string() + " > /dev/null 2>&1";
    expect(std::system(tooFew.c_str()) != 0 && !std::filesystem::exists(dir / "few.json"), "T10 CLI refuses fewer than 6 pairs");
}

// ---------------------------------------------------------------------------------------------
CameraFrame frame(const std::string& id, uint64_t sequence, int64_t receivedNs, int64_t latencyNs = 12 * kMs,
                  std::optional<Landmarks> landmarks = Landmarks{}, uint64_t epoch = 1) {
    CameraFrame f;
    f.cameraId = id;
    f.epoch = epoch;
    f.sequence = sequence;
    f.receivedNs = receivedNs;
    f.completedNs = receivedNs + latencyNs;
    f.landmarks = landmarks;
    return f;
}

void t11Pairing() {
    PairingConfig config; // 3 frames, 100 ms age, 5 ms wait, 20 ms difference
    {
        StereoPairer p(config, "L", "R");
        for (int i = 0; i < 5; ++i) p.push(frame("L", i + 1, (i + 1) * kMs));
        expect(p.pending(true) == 3 && p.stats().droppedCapacity == 2, "T11 queue capacity 3");
        p.push(frame("L", 5, 5 * kMs));
        expect(p.stats().duplicates == 1, "T11 the same (camera, epoch, sequence) is not taken twice");
    }
    {
        StereoPairer p(config, "L", "R");
        p.push(frame("L", 1, 0));
        expect(p.poll(150 * kMs).empty() && p.stats().droppedAge == 1, "T11 frames older than 100 ms are dropped");
    }
    {
        StereoPairer p(config, "L", "R");
        p.announce("R", 1, 0, -30 * kMs); // the right camera is alive
        p.push(frame("L", 1, 0, 10 * kMs));
        expect(p.poll(12 * kMs).empty(), "T11 waits while a partner can still be captured in the 20 ms window");
        p.push(frame("R", 1, 8 * kMs, 6 * kMs));
        const auto events = p.poll(14 * kMs);
        expect(events.size() == 1 && events[0].kind == PairEvent::Kind::pair && events[0].timeDifferenceNs == 8 * kMs &&
                   events[0].representativeNs == 0,
               "T11 pair within 20 ms; representative time is the oldest receipt");
        expect(!events[0].left.exposureKnown && !events[0].right.exposureKnown, "T11 receipt time is not labelled as exposure");
    }
    {
        StereoPairer p(config, "L", "R");
        p.announce("R", 1, 0, -30 * kMs);
        p.push(frame("L", 1, 0, 10 * kMs));
        expect(p.poll(24 * kMs).empty(), "T11 the window (20 ms) plus the 5 ms slack is not over yet");
        auto events = p.poll(25 * kMs);
        expect(events.size() == 1 && events[0].kind == PairEvent::Kind::leftOnly, "T11 no partner within 20 ms: left single at 25 ms");
        p.push(frame("R", 1, 26 * kMs, 10 * kMs));
        expect(p.poll(36 * kMs).empty(), "T11 the right frame waits for a left frame captured up to 46 ms");
        events = p.poll(51 * kMs);
        expect(events.size() == 1 && events[0].kind == PairEvent::Kind::rightOnly, "T11 right single when its window closes");
    }
    {
        // A camera that has delivered nothing within 100 ms is not waited for.
        StereoPairer p(config, "L", "R");
        p.push(frame("L", 1, 0, 10 * kMs));
        const auto events = p.poll(10 * kMs);
        expect(events.size() == 1 && events[0].kind == PairEvent::Kind::leftOnly, "T11 dead partner camera: no added wait");
    }
    {
        // Reconnect: a new epoch flushes frames of the old connection.
        StereoPairer p(config, "L", "R");
        p.push(frame("R", 1, 0));
        p.push(frame("R", 1, 1 * kMs, 12 * kMs, Landmarks{}, 2));
        expect(p.pending(false) == 1 && p.stats().staleEpoch == 1, "T11 epoch change flushes the old frames");
        p.push(frame("R", 2, 2 * kMs, 12 * kMs, Landmarks{}, 1));
        expect(p.stats().staleEpoch == 2, "T11 frames of an older epoch are ignored");
    }
    // Any phase between two free-running 30 Hz cameras pairs every frame within 20 ms, in time order,
    // and no frame is used twice.
    std::mt19937 random(11);
    for (int phaseMs = 0; phaseMs < 34; ++phaseMs) {
        StereoPairer p(config, "L", "R");
        std::set<std::tuple<std::string, uint64_t>> keys;
        int64_t last = INT64_MIN;
        uint64_t pairs = 0;
        const int frames = 90;
        std::vector<CameraFrame> all;
        for (int i = 0; i < frames; ++i) {
            const int64_t jitterL = int64_t(random() % 2000000), jitterR = int64_t(random() % 2000000);
            all.push_back(frame("L", i + 1, i * kFrameNs + jitterL, 10 * kMs + int64_t(random() % 6000000)));
            all.push_back(frame("R", i + 1, i * kFrameNs + phaseMs * kMs + jitterR, 10 * kMs + int64_t(random() % 6000000)));
        }
        // Capture threads announce at receipt; inference results arrive later (10-16 ms).
        std::vector<CameraFrame> byReceipt = all;
        std::sort(byReceipt.begin(), byReceipt.end(), [](const auto& a, const auto& b) { return a.receivedNs < b.receivedNs; });
        std::sort(all.begin(), all.end(), [](const auto& a, const auto& b) { return a.completedNs < b.completedNs; });
        size_t next = 0, announced = 0;
        for (int64_t now = 0; now < frames * kFrameNs + 200 * kMs; now += kMs) {
            while (announced < byReceipt.size() && byReceipt[announced].receivedNs <= now) {
                const auto& f = byReceipt[announced++];
                p.announce(f.cameraId, f.epoch, f.sequence, f.receivedNs);
            }
            while (next < all.size() && all[next].completedNs <= now) p.push(all[next++]);
            for (const auto& e : p.poll(now)) {
                expect(e.representativeNs > last, "T11 events in strictly increasing time");
                last = e.representativeNs;
                for (const CameraFrame* f : {&e.left, &e.right})
                    if (!f->cameraId.empty()) expect(keys.insert({f->cameraId, f->sequence}).second, "T11 no frame used twice");
                if (e.kind == PairEvent::Kind::pair) {
                    ++pairs;
                    expect(e.timeDifferenceNs <= 20 * kMs, "T11 pair time difference within 20 ms");
                }
            }
        }
        expect(pairs >= static_cast<uint64_t>(0.95 * frames), "T11 phase " + std::to_string(phaseMs) + " ms pairs at least 95 % (" +
                                                                   std::to_string(pairs) + ")");
    }
    {
        // Without an announced partner the 5 ms wait applies; with one, the slower result is awaited.
        StereoPairer p(config, "L", "R");
        p.announce("L", 1, 1, 0);
        p.push(frame("L", 1, 0, 10 * kMs));
        p.announce("R", 1, 1, 3 * kMs);
        expect(p.poll(20 * kMs).empty() && p.poll(26 * kMs).empty(), "T11 waits past the window for a captured partner still in inference");
        p.push(frame("R", 1, 3 * kMs, 18 * kMs));
        const auto events = p.poll(27 * kMs);
        expect(events.size() == 1 && events[0].kind == PairEvent::Kind::pair, "T11 slow partner still pairs");
    }
    // Optional interpolation: right landmarks at the left receipt time, never extrapolated.
    {
        PairingConfig interpolating = config;
        interpolating.interpolate = true;
        StereoPairer p(interpolating, "L", "R");
        Landmarks a{}, b{};
        for (int i = 0; i < 5; ++i) a[i] = {100.0 + i, 200.0}, b[i] = {110.0 + i, 220.0};
        p.push(frame("R", 1, 0, 5 * kMs, a));
        p.push(frame("L", 1, 10 * kMs, 5 * kMs, a));
        p.push(frame("R", 2, 20 * kMs, 5 * kMs, b));
        auto events = p.poll(26 * kMs);
        expect(events.size() == 1 && events[0].interpolated && events[0].timeDifferenceNs == 0 &&
                   events[0].representativeNs == 10 * kMs,
               "T11 interpolated pair at the left receipt time");
        nearly((*events[0].right.landmarks)[0][0], 105, 1e-12, "T11 interpolated landmark x");
        nearly((*events[0].right.landmarks)[0][1], 210, 1e-12, "T11 interpolated landmark y");
        p.push(frame("L", 2, 30 * kMs, 5 * kMs, a));
        expect(p.poll(36 * kMs).empty(), "T11 waits for a later right frame instead of extrapolating");
        events = p.poll(60 * kMs);
        expect(events.size() == 1 && !events[0].interpolated && events[0].kind == PairEvent::Kind::pair,
               "T11 after the wait: nearest partner, not extrapolated");
    }
}

// ---------------------------------------------------------------------------------------------
struct Scenario {
    bool leftConnected = true, rightConnected = true, leftFace = true, rightFace = true;
    uint64_t leftEpoch = 1, rightEpoch = 1;
};

void t12Fallback(bool monoFallback) {
    const auto L = leftCamera(), R = rightCamera();
    const StereoCalibration stereo = rig(L, R);
    StereoTracker tracker(stereo, L, R, PairingConfig{}, monoFallback);
    EyeProviderConfig providerConfig;
    EyeProvider provider(l2(), providerConfig);
    const std::string label = monoFallback ? "T12" : "T12 (no mono fallback)";
    // Phases of 1 s: stereo, right occluded, both, left disconnected, left reconnected (epoch 2),
    // both occluded for 0.5 s, then both back.
    auto phase = [](double t) {
        Scenario s;
        if (t >= 1 && t < 2) s.rightFace = false;
        if (t >= 3 && t < 4) s.leftConnected = false;
        if (t >= 4) s.leftEpoch = 2;
        if (t >= 5 && t < 5.5) s.leftFace = s.rightFace = false;
        return s;
    };
    std::map<int, std::set<EyeSource>> modes; // per phase index
    Vec3 previous{};
    bool havePrevious = false;
    double maxStep = 0;
    std::string maxStepAt;
    Vec3 held{};
    bool haveHeld = false;
    uint64_t sequence = 0;
    std::vector<std::pair<int64_t, CameraFrame>> pending;
    for (int i = 0; i < 6.5 * 30; ++i) {
        const double t = i / 30.0;
        const Scenario s = phase(t);
        const Vec3 eye{0.04 * std::sin(2 * kPi * 0.3 * t), 0.02, 0.8 + 0.05 * std::sin(2 * kPi * 0.2 * t)};
        const auto world = facePoints(L, eye, 8 * std::sin(t));
        const int64_t base = 1'000'000'000 + int64_t(t * 1e9);
        ++sequence;
        if (s.leftConnected)
            pending.push_back({base + 12 * kMs, frame("cam_primary", sequence, base, 12 * kMs,
                                                      s.leftFace ? std::optional<Landmarks>(project(L, world)) : std::nullopt, s.leftEpoch)});
        if (s.rightConnected)
            pending.push_back({base + 7 * kMs + 13 * kMs, frame("cam_secondary", sequence, base + 7 * kMs, 13 * kMs,
                                                                s.rightFace ? std::optional<Landmarks>(project(R, world)) : std::nullopt, s.rightEpoch)});
        // Render cycle every 1/30 s, 25 ms after the left capture.
        const int64_t now = base + 25 * kMs;
        std::sort(pending.begin(), pending.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
        while (!pending.empty() && pending.front().first <= now) {
            tracker.push(pending.front().second);
            pending.erase(pending.begin());
        }
        for (const auto& o : tracker.poll(now)) provider.observe(o);
        const RenderEye r = provider.frame(now);
        const int phaseIndex = t < 1 ? 0 : t < 2 ? 1 : t < 3 ? 2 : t < 4 ? 3 : t < 5 ? 4 : t < 5.5 ? 5 : 6;
        modes[phaseIndex].insert(tracker.status().mode);
        const double step = havePrevious ? portal::length(r.renderEyeWorldM - previous) : 0;
        if (r.state == "holding" || r.state == "waiting") {
            held = r.renderEyeWorldM;
            haveHeld = true;
        }
        if (r.state == "recovering" && haveHeld) {
            // Recovery joins the held eye to the new one over 0.25 s (about 7.5 cycles, SPEC 10.3):
            // each step is a fraction of the remaining gap plus the head's own motion.
            const double gap = portal::length(held - eye);
            expect(step <= 0.2 * gap + 0.005, label + " recovery blends gradually at t=" + std::to_string(t) + " (step " +
                                                  std::to_string(step) + " m, gap " + std::to_string(gap) + " m)");
        } else if (havePrevious && step > maxStep) {
            maxStep = step;
            std::ostringstream where;
            where << "t=" << t << " state=" << r.state << " source=" << toString(r.source) << " selection=" << r.selection
                  << " mode=" << toString(tracker.status().mode) << " reason=" << r.rejectionReason;
            maxStepAt = where.str();
        }
        previous = r.renderEyeWorldM;
        havePrevious = true;
        if (i > 10 && phaseIndex != 5 && phaseIndex != 6)
            expect(r.state == "tracking" || r.state == "recovering" || (!monoFallback && (r.state == "holding" || r.state == "waiting")),
                   label + " tracked state at " + std::to_string(t) + ": " + r.state);
        if (phaseIndex == 5 && t > 5.3) {
            expect(r.state == "waiting" || r.state == "holding", label + " both occluded: holding/waiting, not a new eye");
            expect(r.selection.find("last_accepted") != std::string::npos, label + " occlusion keeps the last accepted eye");
        }
        if (i > 15 && (r.state == "tracking") && !(monoFallback == false && phaseIndex == 1))
            nearly(portal::length(r.filteredWorldM - eye), 0, 0.02, label + " tracked eye near the truth (One Euro lag on a moving eye)");
    }
    // Source switches (stereo <-> mono primary/secondary), occlusion and reconnection keep one
    // continuous eye; only the designed recovery blend may move faster than the head itself.
    expect(maxStep < 0.01, label + " render eye never jumps by 1 cm or more between cycles outside recovery (max " +
                               std::to_string(maxStep) + " m at " + maxStepAt + ")");
    expect(modes[0].count(EyeSource::stereo), label + " phase 0 uses stereo");
    if (monoFallback) {
        expect(modes[1] == std::set<EyeSource>{EyeSource::monoPrimary}, label + " right occluded: mono primary only");
        expect(modes[2].count(EyeSource::stereo), label + " returns to stereo after consistent pairs");
        expect(modes[3].count(EyeSource::monoSecondary), label + " left disconnected: mono secondary");
        expect(modes[4].count(EyeSource::stereo), label + " left reconnected (epoch 2): stereo again");
        expect(tracker.pairer().stats().staleEpoch == 0, label + " no stale-epoch frames in this scenario");
    } else {
        expect(modes[1] == std::set<EyeSource>{EyeSource::none}, label + " right occluded without fallback: no source");
        expect(modes[4].count(EyeSource::stereo), label + " stereo after reconnect");
    }
    expect(modes[6].count(EyeSource::stereo), label + " both back: stereo");
}

void t12RecoveryNeedsThreePairs() {
    const auto L = leftCamera(), R = rightCamera();
    StereoTracker tracker(rig(L, R), L, R, PairingConfig{}, true);
    std::vector<EyeSource> sources;
    for (int i = 0; i < 12; ++i) {
        const auto world = facePoints(L, {0.01, 0.0, 0.8}, 0);
        const int64_t base = i * kFrameNs;
        const bool rightFace = !(i >= 2 && i < 5);
        tracker.push(frame("cam_primary", i + 1, base, 10 * kMs, project(L, world)));
        tracker.push(frame("cam_secondary", i + 1, base + 3 * kMs, 10 * kMs, rightFace ? std::optional<Landmarks>(project(R, world)) : std::nullopt));
        for (const auto& o : tracker.poll(base + 20 * kMs)) sources.push_back(o.source);
    }
    const std::vector<EyeSource> expected{EyeSource::stereo,      EyeSource::stereo,      EyeSource::monoPrimary, EyeSource::monoPrimary,
                                          EyeSource::monoPrimary, EyeSource::monoPrimary, EyeSource::monoPrimary, EyeSource::stereo,
                                          EyeSource::stereo,      EyeSource::stereo,      EyeSource::stereo,      EyeSource::stereo};
    expect(sources == expected, "T12 the third consistent pair returns to stereo (pairs 5 and 6 still mono)");
}

// ---------------------------------------------------------------------------------------------
void t09States() {
    const auto L = leftCamera();
    EyeProvider provider(l2(), EyeProviderConfig{});
    RenderEye r = provider.frame(0);
    expect(r.state == "unacquired" && r.selection == "unacquired_reference" && portal::length(r.renderEyeWorldM - Vec3{0, 0, 0.8}) == 0,
           "T09 unacquired uses the reference eye");
    int64_t t = 1'000'000'000;
    uint64_t seq = 0;
    auto feed = [&](const Vec3& eye, bool present, int64_t receivedNs, uint64_t sequence) {
        std::vector<LandmarkObservation> faces;
        if (present) faces.push_back(face("cam_primary", sequence, receivedNs, project(L, facePoints(L, eye, 0))));
        provider.observe(monoObservation(L, sequence, faces, receivedNs, receivedNs + 15 * kMs));
        return provider.frame(receivedNs + 25 * kMs);
    };
    for (int i = 0; i < 5; ++i) r = feed({0.02, 0.03, 0.8}, true, t += kFrameNs, ++seq);
    expect(r.state == "tracking" && r.source == EyeSource::monoPrimary && r.selection == "tracking_filtered", "T09 tracking from mono");
    const Vec3 held = r.renderEyeWorldM;
    // The same observation is never filtered twice.
    provider.observe(monoObservation(L, seq, {face("cam_primary", seq, t, project(L, facePoints(L, {0.1, 0.03, 0.8}, 0)))}, t, t + 15 * kMs));
    r = provider.frame(t + 30 * kMs);
    expect(portal::length(r.filteredWorldM - held) == 0, "T09 repeated sequence ignored");
    // Missing input: holding within 0.2 s, then waiting at the same eye.
    r = feed({}, false, t += kFrameNs, ++seq);
    expect(r.state == "holding" && portal::length(r.renderEyeWorldM - held) == 0 && r.selection == "holding_last_accepted", "T09 holding");
    t += 250 * kMs;
    r = provider.frame(t);
    expect(r.state == "waiting" && portal::length(r.renderEyeWorldM - held) == 0, "T09 waiting after 0.2 s, not extrapolated");
    // Recovery: three consistent observations, then the blend.
    std::vector<std::string> states;
    for (int i = 0; i < 12; ++i) states.push_back(feed({0.03, 0.03, 0.8}, true, t += kFrameNs, ++seq).state);
    expect(states[0] == "recovering" && states[1] == "recovering" && states[2] == "recovering" && states.back() == "tracking",
           "T09 recovering then tracking");
    // A timestamp regression is not adopted and resets the filter generation.
    const uint64_t resetBefore = provider.last().resetGeneration;
    r = feed({0.03, 0.03, 0.8}, true, t - 5 * kFrameNs, ++seq);
    expect(!r.accepted && r.rejectionReason == "timestamp_regression" && r.resetGeneration > resetBefore, "T09 time regression rejected");
    // Ambiguity: two faces 1 cm apart without an established target -> waiting, no switch.
    provider.resetTarget(t);
    std::vector<LandmarkObservation> two{face("cam_primary", ++seq, t += kFrameNs, project(L, facePoints(L, {0.0, 0.03, 0.8}, 0)), 0),
                                         face("cam_primary", seq, t, project(L, facePoints(L, {0.01, 0.03, 0.8}, 0)), 1)};
    provider.observe(monoObservation(L, seq, two, t, t + 15 * kMs));
    r = provider.frame(t + 25 * kMs);
    expect(r.state == "waiting" && r.rejectionReason == "ambiguous_candidates", "T09 ambiguous faces wait");
    // Outside the observation range: the last admitted eye is held for every surface.
    provider.resetTarget(t);
    for (int i = 0; i < 6; ++i) r = feed({0.1, 0.05, 0.9}, true, t += kFrameNs, ++seq);
    const Vec3 inside = r.renderEyeWorldM;
    expect(r.state == "tracking", "T09 tracking before leaving the range");
    for (int i = 0; i < 4; ++i) r = feed({0.3, 0.05, 0.9}, true, t += kFrameNs, ++seq);
    expect(r.state == "outside_eyebox" && portal::length(r.renderEyeWorldM - inside) < 0.06 &&
               r.selection.find("outside_eyebox_hold") == 0 && r.renderEyeWorldM.x <= 0.2,
           "T09 outside_eyebox holds an admitted eye inside the range");
    for (int i = 0; i < 20; ++i) r = feed({0.1, 0.05, 0.9}, true, t += kFrameNs, ++seq);
    expect(r.state == "tracking" && portal::length(r.renderEyeWorldM - Vec3{0.1, 0.05, 0.9}) < 0.005, "T09 back in range");
    // Manual eyes bypass the filter but not the range.
    provider.setManualEye({0.05, 0.0, 0.9}, EyeSource::mouse, t);
    r = provider.frame(t + kMs);
    expect(r.source == EyeSource::mouse && r.selection == "manual_input" && portal::length(r.renderEyeWorldM - Vec3{0.05, 0, 0.9}) == 0,
           "T09 mouse eye");
    provider.setManualEye({0.5, 0.0, 0.9}, EyeSource::mouse, t);
    r = provider.frame(t + 2 * kMs);
    expect(r.state == "outside_eyebox" && portal::length(r.renderEyeWorldM - Vec3{0.05, 0, 0.9}) == 0, "T09 mouse outside the range is held");
    expectThrows([&] { provider.observe(Observation{1, 0, 0, EyeSource::mouse, {}, 1}); }, "camera observations", "T09 observe takes camera sources only");
}

// ---------------------------------------------------------------------------------------------
void t28LegacyConfig() {
    const std::string legacy = root + "/config/sample/tracking-calibration.sample.json";
    const CamerasConfig c = loadCamerasConfig(legacy);
    expect(c.migratedFromLegacy && c.mode == "mono_pnp" && c.primaryId == "cam_primary" && c.cameras.size() == 1 &&
               c.stereoCalibration.empty(),
           "T28 legacy single-camera calibration reads as cam_primary, mono_pnp");
    const auto direct = portal::loadTrackingCalibration(legacy), viaConfig = portal::loadTrackingCalibration(c.cameras[0].trackingCalibration);
    expect(direct.cameraMatrix == viaConfig.cameraMatrix && direct.worldFromCamera.m == viaConfig.worldFromCamera.m &&
               direct.distortion == viaConfig.distortion && c.cameras[0].width == direct.imageWidth,
           "T28 same meaning as the direct legacy load");
    const CamerasConfig sample = loadCamerasConfig(root + "/config/sample/madoverse/cameras-mono.json");
    expect(sample.mode == "mono_pnp" && portal::loadTrackingCalibration(sample.cameras[0].trackingCalibration).cameraMatrix == direct.cameraMatrix,
           "T28 the mono cameras.json sample refers to the same calibration");
    const auto dir = tempDir("cameras");
    std::filesystem::copy_file(legacy, dir / "primary.json");
    auto write = [&](const std::string& name, const std::string& text) {
        std::ofstream(dir / name) << text;
        return (dir / name).string();
    };
    const std::string cameras = R"({"schema_version": 1, "mode": "mono_pnp", "primary": "cam_primary", "secondary": "cam_secondary",
  "stereo_calibration": "missing-stereo.json",
  "cameras": [{"id": "cam_primary", "device": "/dev/video0", "tracking_calibration": "primary.json", "width_px": 1280, "height_px": 720, "fps": 30, "enabled": true},
              {"id": "cam_secondary", "device": "/dev/video2", "tracking_calibration": "missing-secondary.json", "width_px": 1280, "height_px": 720, "fps": 30, "enabled": false}]})";
    const CamerasConfig mono = loadCamerasConfig(write("cameras.json", cameras));
    expect(mono.mode == "mono_pnp" && mono.cameras[0].trackingCalibration == (dir / "primary.json").string(),
           "T28 mono_pnp does not require the unused secondary or stereo files; paths resolve next to the file");
    std::string stereoText = cameras;
    stereoText.replace(stereoText.find("mono_pnp"), 8, "stereo_landmarks");
    expectThrows([&] { loadCamerasConfig(write("stereo.json", stereoText)); }, "enabled secondary", "T28 stereo needs an enabled secondary");
    std::string three = cameras;
    three.replace(three.find("\"enabled\": false"), 16, "\"enabled\": true");
    three.replace(three.rfind("]"), 1, R"(, {"id": "cam_third", "device": "/dev/video4", "tracking_calibration": "x.json", "width_px": 640, "height_px": 480, "fps": 30, "enabled": true}])");
    expectThrows([&] { loadCamerasConfig(write("three.json", three)); }, "at most two", "T28 at most two enabled cameras");
}

// ---------------------------------------------------------------------------------------------
void t29Replay() {
    const auto L = leftCamera();
    const auto dir = tempDir("replay");
    std::vector<RenderEye> live;
    std::vector<LandmarkObservation> faces;
    std::vector<int64_t> renderTimes;
    {
        EyeProvider provider(l2(), EyeProviderConfig{});
        LandmarkLog landmarks((dir / "landmarks.csv").string());
        RenderEyeLog render((dir / "render.csv").string());
        int64_t t = 1'000'000'000;
        for (int i = 0; i < 110; ++i) {
            t += kFrameNs;
            const double s = i / 30.0;
            const bool present = !(i >= 30 && i < 40); // a gap: holding then waiting
            // Leaves the range (z > 1.2 m) and returns at about 1 m/s, a plausible head speed: an
            // instantaneous jump would be rejected as implausible_speed instead.
            const double z = i < 60 ? 0.85 : i < 75 ? 0.85 + 0.035 * (i - 59) : i < 90 ? 1.375 - 0.035 * (i - 74) : 0.85;
            const Vec3 eye{0.05 * std::sin(s), 0.02, z};
            std::vector<LandmarkObservation> frameFaces;
            if (present) frameFaces.push_back(face("cam_primary", i + 1, t, project(L, facePoints(L, eye, 5 * std::sin(s)))));
            else {
                LandmarkObservation none;
                none.cameraId = "cam_primary";
                none.frameSequence = i + 1;
                none.receivedNs = t;
                none.completedNs = t + 15 * kMs;
                none.candidateIndex = -1;
                frameFaces.push_back(none);
            }
            for (const auto& f : frameFaces) {
                landmarks.write(f);
                faces.push_back(f);
            }
            provider.observe(monoObservation(L, i + 1, frameFaces, t, t + 15 * kMs));
            const RenderEye r = provider.frame(t + 25 * kMs);
            render.write(r);
            live.push_back(r);
            renderTimes.push_back(t + 25 * kMs);
        }
    }
    std::set<std::string> seen;
    for (const auto& r : live) seen.insert(r.state);
    std::string states;
    for (const auto& x : seen) states += " " + x;
    expect(seen.count("tracking") && seen.count("holding") && seen.count("waiting") && seen.count("recovering") &&
               seen.count("outside_eyebox"),
           "T29 the recording covers tracking, holding, waiting, recovering and outside_eyebox (seen:" + states + ")");
    // Logs read back exactly.
    const auto logged = readRenderEyeLog((dir / "render.csv").string());
    expect(logged.size() == live.size(), "T29 render log length");
    for (size_t i = 0; i < live.size(); ++i) {
        const auto& a = live[i];
        const auto& b = logged[i];
        expect(a.cycle == b.cycle && a.renderNs == b.renderNs && a.observationSequence == b.observationSequence && a.state == b.state &&
                   a.source == b.source && a.selection == b.selection && a.accepted == b.accepted && a.rejectionReason == b.rejectionReason &&
                   a.targetGeneration == b.targetGeneration && a.calibrationGeneration == b.calibrationGeneration &&
                   a.resetGeneration == b.resetGeneration && a.timeBaseGeneration == b.timeBaseGeneration,
               "T29 render log fields round trip");
        expect(portal::length(a.renderEyeWorldM - b.renderEyeWorldM) == 0 && portal::length(a.filteredWorldM - b.filteredWorldM) == 0 &&
                   portal::length(a.rawWorldM - b.rawWorldM) == 0,
               "T29 render eye written with full precision");
    }
    const auto loggedFaces = readLandmarkLog((dir / "landmarks.csv").string());
    expect(loggedFaces.size() == faces.size(), "T29 landmark log length");
    for (size_t i = 0; i < faces.size(); ++i)
        expect(loggedFaces[i].landmarksPx == faces[i].landmarksPx && loggedFaces[i].receivedNs == faces[i].receivedNs &&
                   loggedFaces[i].candidateIndex == faces[i].candidateIndex && !loggedFaces[i].exposureKnown,
               "T29 landmarks round trip exactly; receipt is not exposure");
    // Replaying the landmark log through a fresh pipeline reproduces every render eye.
    EyeProvider replay(l2(), EyeProviderConfig{});
    size_t k = 0;
    for (size_t i = 0; i < live.size(); ++i) {
        std::vector<LandmarkObservation> frameFaces;
        while (k < loggedFaces.size() && loggedFaces[k].frameSequence == i + 1) frameFaces.push_back(loggedFaces[k++]);
        replay.observe(monoObservation(L, i + 1, frameFaces, frameFaces.front().receivedNs, frameFaces.front().completedNs));
        const RenderEye r = replay.frame(renderTimes[i]);
        expect(portal::length(r.renderEyeWorldM - logged[i].renderEyeWorldM) == 0 && r.state == logged[i].state &&
                   r.selection == logged[i].selection && r.resetGeneration == logged[i].resetGeneration,
               "T29 landmark replay reproduces render eye " + std::to_string(i));
    }
    // A time-base change (seek) is an explicit generation change.
    replay.changeTimeBase();
    expect(replay.frame(renderTimes.back() + kFrameNs).timeBaseGeneration == 2, "T29 time base generation advances on seek");
}

} // namespace

int main() {
    try {
        t10StereoGeometry();
        t10StereoCalibration();
        t10StereoCalibrationCommand();
        t11Pairing();
        t12Fallback(true);
        t12Fallback(false);
        t12RecoveryNeedsThreePairs();
        t09States();
        t28LegacyConfig();
        t29Replay();
    } catch (const std::exception& e) {
        std::cerr << "FAIL after " << checks << " checks: " << e.what() << "\n";
        return 1;
    }
    std::cout << "madoverse tracking: " << checks << " checks passed (T09 T10 T11 T12 T28 T29-eye)\n";
    return 0;
}
