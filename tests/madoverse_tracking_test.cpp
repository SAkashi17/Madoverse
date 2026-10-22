// M2 tracking tests (SPEC 18.1): T09, T10, T11, T12, T28, T29 (eye/landmark/render-eye part);
// M7: T53 (depth-axis modes) and T54 (smoothness), and T29 again with the M7 settings; M8: T55.
// Synthetic, noise-free input: the five face-model points are placed at a known world eye and
// projected into known cameras with distortion; expected values come from that construction.
#include "madoverse/stereo.hpp"
#include "madoverse/tracking.hpp"
#include "madoverse/viewpoint.hpp"
#include "portal/landmark_flow.hpp"

#include <opencv2/calib3d.hpp>
#include <opencv2/imgcodecs.hpp>
#include <opencv2/imgproc.hpp>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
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

// ---------------------------------------------------------------------------------------------
// M7 (SPEC 10.4, 10.6): depth-axis modes, render-time extrapolation, optical flow, warm-started PnP.

// The intersection of the ray from origin through p with the plane z, written independently of
// the provider.
Vec3 rayPlane(const Vec3& origin, const Vec3& p, double z) {
    const double t = (z - origin.z) / (p.z - origin.z);
    return {origin.x + t * (p.x - origin.x), origin.y + t * (p.y - origin.y), z};
}

LandmarkObservation noFace(uint64_t sequence, int64_t receivedNs) {
    LandmarkObservation none;
    none.cameraId = "cam_primary";
    none.frameSequence = sequence;
    none.receivedNs = receivedNs;
    none.completedNs = receivedNs + 15 * kMs;
    none.candidateIndex = -1;
    return none;
}

void t53ZModes() {
    const auto L = leftCamera();
    const Vec3 origin{0, 0.22, 0}; // the left camera's centre in W
    auto eyeAt = [](int i) {
        const double s = i * 0.05;
        return Vec3{0.06 * std::sin(s), 0.02 + 0.02 * std::cos(1.3 * s), 0.85 + 0.15 * std::sin(0.7 * s)};
    };
    for (ZAxisMode mode : {ZAxisMode::fixed, ZAxisMode::smoothed, ZAxisMode::tracked}) {
        EyeProviderConfig config;
        config.zMode = mode;
        config.eyeZRefM = 0.8;
        EyeProvider provider(l2(), config);
        portal::OneEuroFilter zFilter({0.3, 0.0, 1.0});
        int64_t t = 1'000'000'000;
        int trackingFrames = 0;
        for (int i = 0; i < 150; ++i) {
            t += kFrameNs;
            const Observation o = monoObservation(L, i + 1, {face("cam_primary", i + 1, t, project(L, facePoints(L, eyeAt(i), 0)))}, t, t + 15 * kMs);
            expect(o.candidates.size() == 1 && o.candidates[0].hasRayOrigin && portal::length(o.candidates[0].rayOriginWorldM - origin) == 0,
                   "T53 mono candidates carry the camera centre as ray origin");
            const Vec3 measured = o.candidates[0].eyeWorldM;
            const double zs = zFilter.filter({0, 0, measured.z}, t).z;
            provider.observe(o);
            const RenderEye r = provider.frame(t + 25 * kMs);
            expect(r.zMode == mode && r.zBlend == 1, "T53 mode and blend recorded");
            expect(portal::length(r.measuredWorldM - measured) == 0, "T53 the estimate before the z mode is kept (measured)");
            const Vec3 expected = mode == ZAxisMode::fixed      ? rayPlane(origin, measured, 0.8)
                                  : mode == ZAxisMode::smoothed ? rayPlane(origin, measured, 0.8 + 0.5 * (zs - 0.8))
                                                                : measured;
            nearly(portal::length(r.rawWorldM - expected), 0, 1e-9, std::string("T53 ") + toString(mode) + " input = ray/plane intersection");
            if (r.state != "tracking") continue;
            ++trackingFrames;
            if (mode == ZAxisMode::fixed) nearly(r.renderEyeWorldM.z, 0.8, 1e-12, "T53 fixed: render z = eye_z_ref_m");
            if (mode == ZAxisMode::smoothed) nearly(r.renderEyeWorldM.z, 0.8 + 0.5 * (zs - 0.8), 1e-12, "T53 smoothed: z = ref + 0.5 (z_smoothed - ref)");
            if (mode == ZAxisMode::tracked)
                expect(portal::length(r.renderEyeWorldM - r.filteredWorldM) == 0, "T53 tracked: the filtered eye unchanged");
            // Fixed and smoothed keep the render eye on the ray from the camera through the filtered eye.
            if (mode != ZAxisMode::tracked)
                nearly(portal::length(r.renderEyeWorldM - rayPlane(origin, r.filteredWorldM, r.renderEyeWorldM.z)), 0, 1e-9,
                       "T53 render eye on the camera ray");
            // One eye for every surface.
            const ViewPlan plan = planViews(l2(), r.renderEyeWorldM);
            expect(portal::length(plan.eye - r.renderEyeWorldM) == 0 && plan.targets.size() == 2, "T53 all surfaces use the one render eye");
        }
        expect(trackingFrames > 100, "T53 the trajectory is tracked");
    }
    // Without a ray origin (manual input) x and y stay; exact eyes bypass the rule.
    {
        EyeProviderConfig config;
        config.zMode = ZAxisMode::fixed;
        config.eyeZRefM = 0.8;
        EyeProvider provider(l2(), config);
        provider.setManualEye({0.05, 0.02, 0.65}, EyeSource::mouse, 0);
        RenderEye r = provider.frame(kMs);
        expect(portal::length(r.renderEyeWorldM - Vec3{0.05, 0.02, 0.8}) == 0 && r.selection == "manual_input" &&
                   portal::length(r.measuredWorldM - Vec3{0.05, 0.02, 0.65}) == 0,
               "T53 mouse: x, y kept, z fixed");
        provider.setManualEye({0.05, 0.02, 0.65}, EyeSource::mouse, 0, true);
        r = provider.frame(2 * kMs);
        expect(portal::length(r.renderEyeWorldM - Vec3{0.05, 0.02, 0.65}) == 0 && r.selection == "manual_exact", "T53 exact eye bypasses the mode");
        provider.setManualEye({0.0, 0.0, 0.8}, EyeSource::reference, 0, true);
        expect(portal::length(provider.frame(3 * kMs).renderEyeWorldM - Vec3{0, 0, 0.8}) == 0, "T53 tracking off: the reference eye");
        // eye_z_ref_m defaults to the reference eye's z.
        EyeProvider defaults(l2(), EyeProviderConfig{});
        nearly(defaults.eyeZRefM(), 0.8, 0, "T53 eye_z_ref_m defaults to the reference eye z");
        // Smoothed manual z: the input moves, a repeated render time does not restart the smoothing.
        EyeProviderConfig smoothed;
        smoothed.zMode = ZAxisMode::smoothed;
        smoothed.eyeZRefM = 0.8;
        EyeProvider s(l2(), smoothed);
        portal::OneEuroFilter reference({0.3, 0.0, 1.0});
        double z = 0;
        for (int i = 1; i <= 40; ++i) {
            const double input = i < 20 ? 0.7 : 1.0;
            s.setManualEye({0.0, 0.0, input}, EyeSource::mouse, 0);
            z = s.frame(i * kFrameNs).renderEyeWorldM.z;
            nearly(z, 0.8 + 0.5 * (reference.filter({0, 0, input}, i * kFrameNs).z - 0.8), 1e-12, "T53 smoothed mouse z");
        }
        nearly(s.frame(40 * kFrameNs).renderEyeWorldM.z, z, 0, "T53 a repeated render time keeps the smoothed z");
        // z_smoothing_beta: the cutoff rises with the distance's speed, so a step is followed sooner.
        EyeProviderConfig fast = smoothed;
        fast.zSmoothing.beta = 20;
        EyeProvider f(l2(), fast);
        portal::OneEuroFilter fastReference({0.3, 20.0, 1.0});
        double zFast = 0;
        for (int i = 1; i <= 40; ++i) {
            const double input = i < 20 ? 0.7 : 1.0;
            f.setManualEye({0.0, 0.0, input}, EyeSource::mouse, 0);
            zFast = f.frame(i * kFrameNs).renderEyeWorldM.z;
            nearly(zFast, 0.8 + 0.5 * (fastReference.filter({0, 0, input}, i * kFrameNs).z - 0.8), 1e-12, "T53 smoothed z with beta");
        }
        expect(zFast > z + 0.01, "T53 beta follows a step of the distance sooner");
        // z_smoothing kalman: a steady approach is followed without the low-pass lag; a gap starts again.
        ZKalman zk;
        portal::OneEuroFilter low({0.5, 0.0, 1.0});
        double zk1 = 0, lo = 0, truth = 0;
        for (int i = 0; i <= 46; ++i) { // 2 s at 23 Hz, 0.2 m/s
            const int64_t t = int64_t(i) * 43'478'261;
            truth = 0.8 - 0.2 * double(t) * 1e-9;
            zk1 = zk.filter(truth, t, 0.06, 1.0, 250'000'000);
            lo = low.filter({0, 0, truth}, t).z;
        }
        expect(std::abs(zk1 - truth) < 0.01 && lo - truth > 0.04, "T53 Kalman z follows a 0.2 m/s approach (" + std::to_string((zk1 - truth) * 1e3) +
                                                                     " mm) where 0.5 Hz lags (" + std::to_string((lo - truth) * 1e3) + " mm)");
        nearly(zk.filter(0.5, 3'000'000'000, 0.06, 1.0, 250'000'000), 0.5, 0, "T53 Kalman z restarts after a gap");
        // z_smoothing adaptive: +-2 cm of wavering at rest stays within a few mm; a 0.3 m/s approach is followed.
        ZAdaptive calm, approach;
        double calmMin = 1, calmMax = 0, za = 0;
        for (int i = 0; i <= 92; ++i) {
            const int64_t t = int64_t(i) * 43'478'261;
            const double wavering = 0.6 + 0.02 * std::sin(double(i) * 0.9);
            const double c = calm.filter(wavering, t, 0.03, 1.0, 250'000'000, 0.5, 8, 0.1, 0.3);
            if (i > 23) calmMin = std::min(calmMin, c), calmMax = std::max(calmMax, c);
            truth = 0.8 - 0.3 * double(t) * 1e-9;
            za = approach.filter(truth, t, 0.03, 1.0, 250'000'000, 0.5, 8, 0.1, 0.3);
        }
        expect(calmMax - calmMin < 0.008, "T53 adaptive z: 4 cm of wavering moves the distance " + std::to_string((calmMax - calmMin) * 1e3) + " mm");
        expect(std::abs(za - truth) < 0.02 && approach.cutoffHz > 7.9,
               "T53 adaptive z: a 0.3 m/s approach is followed (" + std::to_string((za - truth) * 1e3) + " mm, cutoff " + std::to_string(approach.cutoffHz) + " Hz)");
    }
    // Switching: immediate during a fade, otherwise z moves over 0.5 s; a switch during a switch is continuous.
    {
        EyeProviderConfig config;
        config.eyeZRefM = 0.8;
        EyeProvider provider(l2(), config);
        const int64_t t = 10'000'000'000;
        provider.setManualEye({0.05, 0.02, 0.65}, EyeSource::mouse, t);
        nearly(provider.frame(t).renderEyeWorldM.z, 0.65, 0, "T53 tracked mouse z");
        provider.setZMode(ZAxisMode::fixed, t, false);
        RenderEye r = provider.frame(t + 250 * kMs);
        nearly(r.renderEyeWorldM.z, 0.725, 1e-12, "T53 halfway after 0.25 s");
        nearly(r.zBlend, 0.5, 1e-12, "T53 blend recorded");
        nearly(provider.frame(t + 500 * kMs).renderEyeWorldM.z, 0.8, 0, "T53 the new mode after 0.5 s");
        provider.setZMode(ZAxisMode::tracked, t + 600 * kMs, true);
        nearly(provider.frame(t + 600 * kMs).renderEyeWorldM.z, 0.65, 0, "T53 immediate switch (scene fade)");
        provider.setManualEye({0.05, 0.02, 1.0}, EyeSource::mouse, t);
        nearly(provider.frame(t + 700 * kMs).renderEyeWorldM.z, 1.0, 0, "T53 tracked follows the input");
        provider.setZMode(ZAxisMode::fixed, t + 700 * kMs, false);
        const double before = provider.frame(t + 950 * kMs).renderEyeWorldM.z;
        provider.setZMode(ZAxisMode::smoothed, t + 950 * kMs, false);
        const double after = provider.frame(t + 950 * kMs).renderEyeWorldM.z;
        nearly(after, before, 1e-12, "T53 a switch during a switch starts from the blend");
        r = provider.frame(t + 1450 * kMs);
        expect(r.zMode == ZAxisMode::smoothed && r.zBlend == 1, "T53 second switch completes after 0.5 s");
    }
    // Mode from the content: pack value, else the distance of the nearest visible geometry.
    {
        const Screens screens = l2();
        auto quad = [](double xMin, double xMax, double y0, double y1, double z0, double z1) {
            PreparedNode n;
            n.id = "quad";
            const std::array<Vec3, 4> c{Vec3{xMin, y0, z0}, Vec3{xMax, y0, z0}, Vec3{xMin, y1, z1}, Vec3{xMax, y1, z1}};
            for (const auto& p : c) n.vertices.insert(n.vertices.end(), {float(p.x), float(p.y), float(p.z), 0, 0, 1, 1, 1, 1});
            n.indices = {0, 1, 3, 0, 3, 2};
            return n;
        };
        auto wall = [&](double depth) {
            PreparedScene s;
            s.nodes.push_back(quad(-0.3, 0.3, -0.4, 0.4, -depth, -depth)); // behind A only (B is the plane x = 0.31)
            return s;
        };
        PackManifest pack;
        pack.supportedEyeVolume = screens.observationVolume;
        const std::vector<std::pair<double, ZAxisMode>> cases{
            {0.49, ZAxisMode::tracked}, {0.51, ZAxisMode::smoothed}, {1.49, ZAxisMode::smoothed}, {1.51, ZAxisMode::fixed}};
        for (const auto& [depth, expected] : cases) {
            const PreparedScene s = wall(depth);
            const ZModeChoice c = chooseZMode(&pack, &s, screens);
            expect(c.mode == expected && c.source == "geometry", "T53 a wall " + std::to_string(depth) + " m behind the window");
            nearly(c.distanceM, depth, 1e-6, "T53 window distance of the wall");
        }
        // A floor seen through the bottom edge: the nearest visible point decides, not the nearest point.
        PreparedScene floor;
        floor.nodes.push_back(quad(-0.3, 0.3, -0.5, -0.5, -0.3, -3.0)); // starts 0.3 m behind, below the window
        const ZModeChoice f = chooseZMode(&pack, &floor, screens);
        // From the highest, nearest eye (y 0.15, z 0.6) over the window's lower edge (y -0.2, z 0):
        // the line reaches y = -0.5 at 0.3 / (0.35 / 0.6) = 0.514 m behind the window.
        nearly(f.distanceM, 0.3 / (0.35 / 0.6) + 0.0125, 0.0125, "T53 floor: nearest point seen through the window (2 cm sampling)");
        expect(f.mode == ZAxisMode::smoothed, "T53 floor mode");
        // Geometry nobody sees through a required surface does not count; a panorama alone is fixed.
        PreparedScene hidden = wall(2.0);
        hidden.nodes.push_back(quad(3, 4, -0.2, 0.2, -0.2, -0.2));
        nearly(chooseZMode(&pack, &hidden, screens).distanceM, 2.0, 1e-6, "T53 geometry outside every view is ignored");
        PreparedScene panorama;
        PreparedNode background;
        background.background = true;
        panorama.nodes.push_back(background);
        const ZModeChoice p = chooseZMode(&pack, &panorama, screens);
        expect(p.mode == ZAxisMode::fixed && !std::isfinite(p.distanceM), "T53 a panorama alone: fixed");
        // The window mode's viewpoint profile (viewpoint_profiles.window, SPEC 10.6) names a mode: it comes before the geometry.
        const ZModeChoice byMode = chooseZMode(&pack, &panorama, screens, ZAxisMode::smoothed);
        expect(byMode.mode == ZAxisMode::smoothed && byMode.source == "mode", "modes: the profile's eye_z_mode before the geometry");
        pack.eyeZMode = "tracked";
        const PreparedScene far = wall(5);
        expect(chooseZMode(&pack, &far, screens).mode == ZAxisMode::tracked && chooseZMode(&pack, &far, screens).source == "pack",
               "T53 the pack's eye_z_mode wins");
        expect(chooseZMode(&pack, &far, screens, ZAxisMode::fixed).source == "pack", "modes: the pack's eye_z_mode wins over the profile's");
        expect(chooseZMode(nullptr, nullptr, screens, ZAxisMode::fixed).source == "builtin", "modes: no profile for the built-in lab");
        const ZModeChoice builtin = chooseZMode(nullptr, nullptr, screens);
        expect(builtin.mode == ZAxisMode::tracked && builtin.source == "builtin", "T53 foundation_lab: tracked");
        expect(zModeForDistance(1.5) == ZAxisMode::fixed && zModeForDistance(0.5) == ZAxisMode::smoothed, "T53 thresholds inclusive");
    }
    // Logs: schema 2 keeps both z values and the extrapolation; schema 1 still reads.
    {
        const auto dir = tempDir("t53");
        EyeProviderConfig config;
        config.zMode = ZAxisMode::smoothed;
        config.extrapolationCapNs = 100 * kMs;
        EyeProvider provider(l2(), config);
        std::vector<RenderEye> live;
        {
            RenderEyeLog log((dir / "render.csv").string());
            int64_t t = 1'000'000'000;
            for (int i = 0; i < 60; ++i) {
                t += kFrameNs;
                const Vec3 eye{-0.15 + 0.01 * i, 0.02, 0.9};
                provider.observe(monoObservation(L, i + 1, {face("cam_primary", i + 1, t, project(L, facePoints(L, eye, 0)))}, t, t + 15 * kMs));
                for (int64_t at : {t + 20 * kMs, t + 30 * kMs}) {
                    live.push_back(provider.frame(at));
                    log.write(live.back());
                }
            }
        }
        const auto logged = readRenderEyeLog((dir / "render.csv").string());
        expect(logged.size() == live.size(), "T53 log length");
        bool extrapolated = false;
        for (size_t i = 0; i < live.size(); ++i) {
            const auto& a = live[i];
            const auto& b = logged[i];
            expect(a.zMode == b.zMode && a.zBlend == b.zBlend && portal::length(a.measuredWorldM - b.measuredWorldM) == 0 &&
                       portal::length(a.velocityWorldMps - b.velocityWorldMps) == 0 && a.extrapolationNs == b.extrapolationNs &&
                       a.extrapolationWeight == b.extrapolationWeight && portal::length(a.renderEyeWorldM - b.renderEyeWorldM) == 0,
                   "T53 schema 2 round trip");
            extrapolated = extrapolated || (b.extrapolationNs > 0 && b.extrapolationWeight > 0);
            expect(a.measuredWorldM.z != a.renderEyeWorldM.z || a.state != "tracking" || i < 4, "T53 estimated and rendered z both kept");
        }
        expect(extrapolated, "T53 the recording contains extrapolated cycles");
        std::ofstream v1(dir / "v1.csv");
        v1 << "schema_version,cycle,render_ns,observation_sequence,observed_ns,completed_ns,source,state,"
              "raw_x_m,raw_y_m,raw_z_m,filtered_x_m,filtered_y_m,filtered_z_m,render_x_m,render_y_m,render_z_m,"
              "selection,accepted,rejection_reason,target_generation,calibration_generation,reset_generation,time_base_generation\n"
           << "1,1,5,0,0,0,mouse,tracking,0.1,0,0.8,0.1,0,0.8,0.1,0,0.8,manual_input,1,,0,1,0,1\n";
        v1.close();
        const auto old = readRenderEyeLog((dir / "v1.csv").string());
        expect(old.size() == 1 && old[0].zMode == ZAxisMode::tracked && portal::length(old[0].measuredWorldM - Vec3{0.1, 0, 0.8}) == 0,
               "T53 schema 1 logs still read (no z mode: tracked)");
        std::filesystem::remove_all(dir);
    }
    // Configuration files: viewer.json and the camera conditions in cameras.json.
    {
        const auto dir = tempDir("t53-config");
        std::ofstream(dir / "viewer.json") << "{\"schema_version\": 1, \"eye_z_ref_m\": 0.75}\n";
        nearly(loadViewerConfig((dir / "viewer.json").string()).eyeZRefM, 0.75, 0, "T53 viewer eye_z_ref_m");
        std::ofstream(dir / "bad-viewer.json") << "{\"schema_version\": 1, \"eye_z_ref_m\": 0.05}\n";
        expectThrows([&] { loadViewerConfig((dir / "bad-viewer.json").string()); }, "eye_z_ref_m", "T53 implausible viewing distance rejected");
        auto cameras = [&](const std::string& extra) {
            std::ofstream(dir / "cameras.json")
                << "{\"schema_version\": 1, \"mode\": \"mono_pnp\", \"primary\": \"cam_primary\", \"cameras\": [{\"id\": \"cam_primary\", "
                   "\"device\": \"/dev/video0\", \"tracking_calibration\": \"cal.yml\", \"width_px\": 640, \"height_px\": 480, \"fps\": 30, "
                   "\"enabled\": true"
                << extra << "}]}\n";
            return loadCamerasConfig((dir / "cameras.json").string());
        };
        const auto plain = cameras("");
        expect(plain.cameras[0].detectInterval == 3 && plain.cameras[0].warmStartPose && plain.cameras[0].keepFrameRate &&
                   plain.cameras[0].pixelFormat == "auto" && plain.cameras[0].exposure == "unchanged",
               "T54 capture defaults (detect every 3rd frame, warm start, keep the frame rate)");
        const auto set = cameras(", \"pixel_format\": \"MJPG\", \"exposure\": \"manual\", \"exposure_absolute\": 156, \"detect_interval\": 1, "
                                 "\"keep_frame_rate\": false, \"warm_start_pose\": false");
        expect(set.cameras[0].pixelFormat == "MJPG" && set.cameras[0].exposure == "manual" && set.cameras[0].exposureAbsolute == 156 &&
                   set.cameras[0].detectInterval == 1 && !set.cameras[0].keepFrameRate && !set.cameras[0].warmStartPose,
               "T54 capture conditions read from cameras.json");
        expectThrows([&] { cameras(", \"exposure\": \"manual\""); }, "exposure_absolute", "T54 manual exposure needs a value");
        expectThrows([&] { cameras(", \"pixel_format\": \"H264\""); }, "pixel_format", "T54 unknown pixel format");
        expectThrows([&] { cameras(", \"detect_interval\": 0"); }, "detect_interval", "T54 detect interval range");
        // A full-sensor mode decoded at a reduced size (M12): the calibration is of the decoded size.
        expect(plain.cameras[0].decodeScale == 1 && cameras(", \"decode_scale\": 2").cameras[0].decodeScale == 2,
               "decode_scale defaults to 1 and is read from cameras.json");
        expectThrows([&] { cameras(", \"decode_scale\": 3"); }, "decode_scale", "decode_scale must be 1, 2, 4 or 8");
        auto odd = plain;
        odd.cameras[0].width = 642;
        odd.cameras[0].decodeScale = 4;
        expectThrows([&] { validateCamerasConfig(odd); }, "divisible", "the capture size must divide by decode_scale");
        std::filesystem::remove_all(dir);
    }
}

// Synthetic observations of a moving eye: the camera delivers at `hz`, the estimate completes
// 15 ms after receipt, rendering runs at 60 Hz. Returns the render eyes and the true x at each.
struct Run {
    std::vector<RenderEye> eyes;
    std::vector<double> truthX;
};
Run runMotion(const EyeProviderConfig& config, double hz, const std::function<double(double)>& x, double seconds, double noisePx = 0,
              unsigned seed = 7) {
    const auto L = leftCamera();
    EyeProvider provider(l2(), config);
    std::mt19937 rng(seed);
    std::normal_distribution<double> noise(0, noisePx);
    const int64_t start = 1'000'000'000, framePeriod = int64_t(1e9 / hz), renderPeriod = 16'666'667;
    std::vector<Observation> pending;
    Run run;
    int64_t nextCapture = start;
    uint64_t sequence = 0;
    for (int64_t now = start; now < start + int64_t(seconds * 1e9); now += renderPeriod) {
        while (nextCapture <= now) {
            const double s = double(nextCapture - start) * 1e-9;
            Landmarks l = project(L, facePoints(L, {x(s), 0.02, 0.85}, 0));
            if (noisePx > 0)
                for (auto& p : l) p = {p[0] + noise(rng), p[1] + noise(rng)};
            ++sequence;
            pending.push_back(monoObservation(L, sequence, {face("cam_primary", sequence, nextCapture, l)}, nextCapture, nextCapture + 15 * kMs));
            nextCapture += framePeriod;
        }
        while (!pending.empty() && pending.front().completedNs <= now) {
            provider.observe(pending.front());
            pending.erase(pending.begin());
        }
        run.eyes.push_back(provider.frame(now));
        run.truthX.push_back(x(double(now - start) * 1e-9));
    }
    return run;
}

double stddev(const std::vector<double>& v) {
    double mean = 0, sq = 0;
    for (double x : v) mean += x;
    mean /= double(v.size());
    for (double x : v) sq += (x - mean) * (x - mean);
    return std::sqrt(sq / double(v.size()));
}

// SPEC 10.4 (2026-10-22): prediction to the display. At constant speed the render eye is where the
// eye will be when the picture is seen (render time + display latency), beyond the newest
// observation; the measurement mode is unchanged.
void t54PredictionToDisplay() {
    auto motion = [](double s) { return s < 0.5 ? -0.15 : s < 1.5 ? -0.15 + 0.3 * (s - 0.5) : 0.15; };
    for (double hz : {15.0, 30.0}) {
        EyeProviderConfig on;
        on.extrapolationCapNs = 200 * kMs;
        on.predictToDisplay = true;
        on.displayLatencyNs = 30 * kMs;
        const Run b = runMotion(on, hz, motion, 2.5);
        double lead = 0, overshoot = 0;
        int moving = 0;
        bool beyond = false;
        for (size_t i = 0; i < b.eyes.size(); ++i) {
            const RenderEye& r = b.eyes[i];
            const double s = double(r.renderNs - 1'000'000'000) * 1e-9;
            expect(r.extrapolationNs <= 200 * kMs, "T54 prediction within the cap");
            if (r.extrapolationNs > r.renderNs - r.observedNs) beyond = true;
            if (s > 0.9 && s < 1.45) {
                lead += (r.renderEyeWorldM.x - b.truthX[i]) / 0.3;
                ++moving;
            }
            if (s >= 1.5) overshoot = std::max(overshoot, r.renderEyeWorldM.x - 0.15);
        }
        lead /= moving;
        std::cout << "T54 prediction to the display, " << hz << " Hz, 0.3 m/s, 30 ms display latency: the render eye leads by "
                  << lead * 1e3 << " ms; largest overshoot after the stop " << overshoot * 1e3 << " mm (synthetic, noise-free)\n";
        expect(beyond, "T54 the prediction goes beyond the newest observation");
        nearly(lead, 0.030, 0.005, "T54 at constant speed the render eye is where the eye is when the picture is seen");
        expect(overshoot > 0 && overshoot <= 0.3 * 0.2 + 1e-6, "T54 the overshoot after a stop stays within speed x cap");
    }
    // Display smoothing (the shown eye's spring): at constant speed it still leads by the display
    // latency (velocity feed-forward); the steps a new observation brings become far smaller.
    {
        EyeProviderConfig sharp, smooth;
        sharp.extrapolationCapNs = smooth.extrapolationCapNs = 200 * kMs;
        sharp.predictToDisplay = smooth.predictToDisplay = true;
        sharp.displayLatencyNs = smooth.displayLatencyNs = 30 * kMs;
        smooth.displaySmoothingNs = 40 * kMs;
        auto wobble = [](double s) { return 0.12 * std::sin(2 * M_PI * 0.8 * s); }; // a fast side to side movement
        const Run a = runMotion(sharp, 23, wobble, 4, 0.3), b = runMotion(smooth, 23, wobble, 4, 0.3);
        auto jerk = [](const Run& r) {
            double sum = 0;
            int n = 0;
            for (size_t i = 60; i < r.eyes.size(); ++i) {
                const double d2 = r.eyes[i].renderEyeWorldM.x - 2 * r.eyes[i - 1].renderEyeWorldM.x + r.eyes[i - 2].renderEyeWorldM.x;
                sum += d2 * d2;
                ++n;
            }
            return std::sqrt(sum / n) * 1e3;
        };
        const double ja = jerk(a), jb = jerk(b);
        std::cout << "T54 display smoothing 40 ms, 23 Hz camera, 0.8 Hz +-12 cm movement: judder (rms second difference) " << ja << " -> " << jb
                  << " mm per render cycle\n";
        expect(jb < ja / 3, "T54 display smoothing removes most of the per-observation steps");
        const Run c = runMotion(smooth, 30, [](double s) { return s < 0.5 ? -0.15 : s < 1.5 ? -0.15 + 0.3 * (s - 0.5) : 0.15; }, 2.5);
        double lead = 0;
        int moving = 0;
        for (size_t i = 0; i < c.eyes.size(); ++i) {
            const double s = double(c.eyes[i].renderNs - 1'000'000'000) * 1e-9;
            if (s > 1.1 && s < 1.45) {
                lead += (c.eyes[i].renderEyeWorldM.x - c.truthX[i]) / 0.3;
                ++moving;
            }
        }
        lead /= moving;
        nearly(lead, 0.030, 0.006, "T54 with display smoothing a steady movement still leads by the display latency");
    }
    // Kalman estimator: at constant speed the shown eye leads by the display latency only (no filter
    // lag to make up), so the prediction is shorter than the One Euro one; a stop is passed by less.
    {
        EyeProviderConfig oneEuro, kalman;
        oneEuro.extrapolationCapNs = kalman.extrapolationCapNs = 200 * kMs;
        oneEuro.predictToDisplay = kalman.predictToDisplay = true;
        oneEuro.displayLatencyNs = kalman.displayLatencyNs = 30 * kMs;
        kalman.kalman = true;
        kalman.kalmanAccel = 1.0;
        auto ramp = [](double s) { return s < 0.5 ? -0.15 : s < 1.5 ? -0.15 + 0.3 * (s - 0.5) : 0.15; };
        const Run a = runMotion(oneEuro, 23, ramp, 2.5), b = runMotion(kalman, 23, ramp, 2.5);
        double lead = 0, horizonA = 0, horizonB = 0, overshootA = 0, overshootB = 0;
        int moving = 0;
        for (size_t i = 0; i < b.eyes.size(); ++i) {
            const double s = double(b.eyes[i].renderNs - 1'000'000'000) * 1e-9;
            if (s > 1.1 && s < 1.45) {
                lead += (b.eyes[i].renderEyeWorldM.x - b.truthX[i]) / 0.3;
                horizonA += double(a.eyes[i].extrapolationNs) * 1e-9;
                horizonB += double(b.eyes[i].extrapolationNs) * 1e-9;
                ++moving;
            }
            if (s >= 1.5) {
                overshootA = std::max(overshootA, a.eyes[i].renderEyeWorldM.x - 0.15);
                overshootB = std::max(overshootB, b.eyes[i].renderEyeWorldM.x - 0.15);
            }
            if (s > 0.6) expect(b.eyes[i].selection.rfind("tracking_kalman", 0) == 0 || b.eyes[i].state != "tracking", "T54 the Kalman eye is used while tracking");
        }
        lead /= moving;
        horizonA /= moving;
        horizonB /= moving;
        std::cout << "T54 Kalman estimator, 23 Hz, 0.3 m/s: leads by " << lead * 1e3 << " ms; prediction " << horizonA * 1e3 << " -> " << horizonB * 1e3
                  << " ms; overshoot after the stop " << overshootA * 1e3 << " -> " << overshootB * 1e3 << " mm (One Euro -> Kalman, synthetic)\n";
        nearly(lead, 0.030, 0.008, "T54 with the Kalman estimator a steady movement leads by the display latency");
        expect(horizonB < horizonA * 0.75, "T54 the Kalman prediction is shorter (no filter lag to make up)");
        expect(overshootB < overshootA, "T54 the Kalman eye passes a stop by less");
        // The outlier gate: a single wrong observation (5 cm aside) barely moves the gated eye.
        {
            EyeProviderConfig open = kalman, gated = kalman;
            gated.kalmanGateSigma = 4;
            auto still = [](double s) { return std::abs(s - 1.0) < 0.02 ? 0.07 : 0.02; }; // one observation 5 cm aside at 1 s
            const Run a = runMotion(open, 23, still, 2), g = runMotion(gated, 23, still, 2);
            double worstA = 0, worstG = 0;
            for (size_t i = 0; i < a.eyes.size(); ++i) {
                const double s = double(a.eyes[i].renderNs - 1'000'000'000) * 1e-9;
                if (s < 0.8) continue;
                worstA = std::max(worstA, std::abs(a.eyes[i].renderEyeWorldM.x - 0.02));
                worstG = std::max(worstG, std::abs(g.eyes[i].renderEyeWorldM.x - 0.02));
            }
            std::cout << "T54 Kalman gate 4 sigma, one observation 5 cm aside: the eye moves " << worstA * 1e3 << " -> " << worstG * 1e3 << " mm\n";
            expect(worstG < 0.005 && worstG < worstA / 3, "T54 the Kalman gate leaves a single outlier out");
        }
        EyeProviderConfig bad = kalman;
        bad.kalmanAccel = 0;
        expectThrows([&] { EyeProvider p(l2(), bad); }, "kalman", "T54 Kalman settings are checked");
    }
    {
        EyeProviderConfig bad;
        bad.displayLatencyNs = 150 * kMs;
        expectThrows([&] { EyeProvider p(l2(), bad); }, "display latency", "T54 display latency is 0..100 ms");
    }
}

void t54Smoothness() {
    // Constant speed (0.3 m/s), then a stop: the extrapolation shortens the lag, never passes
    // the stop and never extends past the cap or the latest observation.
    auto motion = [](double s) { return s < 0.5 ? -0.15 : s < 1.5 ? -0.15 + 0.3 * (s - 0.5) : 0.15; };
    for (double hz : {15.0, 30.0}) {
        EyeProviderConfig off, on;
        on.extrapolationCapNs = 100 * kMs;
        const Run a = runMotion(off, hz, motion, 2.5), b = runMotion(on, hz, motion, 2.5);
        double lagA = 0, lagB = 0, applied = 0;
        int moving = 0, extrapolated = 0;
        double overshoot = 0;
        for (size_t i = 0; i < b.eyes.size(); ++i) {
            const RenderEye& r = b.eyes[i];
            const double s = double(r.renderNs - 1'000'000'000) * 1e-9;
            expect(r.extrapolationNs <= 100 * kMs && (r.extrapolationNs == 0 || r.extrapolationNs <= r.renderNs - r.observedNs),
                   "T54 extrapolation within the cap and from the latest observation");
            if (r.extrapolationNs > 0 && r.extrapolationWeight > 0) ++extrapolated;
            if (s > 0.9 && s < 1.45) {
                lagA += (a.truthX[i] - a.eyes[i].renderEyeWorldM.x) / 0.3;
                lagB += (b.truthX[i] - r.renderEyeWorldM.x) / 0.3;
                applied += double(r.extrapolationNs) * 1e-9 * r.extrapolationWeight;
                ++moving;
            }
            if (s >= 1.5) overshoot = std::max(overshoot, r.renderEyeWorldM.x - 0.15);
            if (s >= 1.5) expect(a.eyes[i].renderEyeWorldM.x <= 0.15 + 1e-6, "T54 no overshoot without extrapolation");
        }
        lagA /= moving;
        lagB /= moving;
        applied /= moving;
        std::cout << "T54 " << hz << " Hz, 0.3 m/s: lag without extrapolation " << lagA * 1e3 << " ms, with " << lagB * 1e3
                  << " ms (mean extrapolation " << applied * 1e3 << " ms; the rest is the One Euro lag); largest overshoot after the stop "
                  << overshoot * 1e3 << " mm (synthetic, noise-free)\n";
        expect(extrapolated > 20 && applied > 0.015, "T54 extrapolation active while moving");
        nearly(lagA - lagB, applied, 0.005, "T54 the lag shrinks by the extrapolated time (observation age)");
        expect(overshoot <= 1e-6, "T54 no overshoot past the stop");
    }
    // A pause in the observations: the extrapolation stays capped, then the held eye returns to the filtered one.
    {
        EyeProviderConfig on;
        on.extrapolationCapNs = 100 * kMs;
        const auto L = leftCamera();
        EyeProvider provider(l2(), on);
        int64_t t = 1'000'000'000;
        uint64_t seq = 0;
        RenderEye r;
        for (int i = 0; i < 30; ++i) {
            t += kFrameNs;
            ++seq;
            provider.observe(monoObservation(L, seq, {face("cam_primary", seq, t, project(L, facePoints(L, {-0.15 + 0.01 * i, 0.12, 0.85}, 0)))}, t,
                                             t + 15 * kMs));
            r = provider.frame(t + 20 * kMs);
        }
        expect(r.state == "tracking" && r.extrapolationNs > 0, "T54 moving and extrapolating");
        const int64_t last = t;
        r = provider.frame(last + 150 * kMs);
        expect(r.state == "tracking" && r.extrapolationNs <= 100 * kMs, "T54 no observation for 150 ms: still at most 100 ms");
        r = provider.frame(last + 300 * kMs);
        expect((r.state == "holding" || r.state == "waiting") && r.extrapolationNs == 0, "T54 lost (" + r.state + "): no extrapolation");
        r = provider.frame(last + 900 * kMs);
        nearly(portal::length(r.renderEyeWorldM - r.filteredWorldM), 0, 1e-12, "T54 the held eye returns to the filtered eye (face not at the image edge)");
    }
    // At rest with landmark noise the extrapolation adds (almost) no jitter; jitter and lag are both reported.
    {
        EyeProviderConfig off, on;
        on.extrapolationCapNs = 100 * kMs;
        on.zMode = off.zMode = ZAxisMode::fixed;
        auto still = [](double) { return 0.02; };
        const Run a = runMotion(off, 30, still, 10, 0.3), b = runMotion(on, 30, still, 10, 0.3);
        std::vector<double> ax, bx, ay, by;
        for (size_t i = 60; i < a.eyes.size(); ++i) {
            ax.push_back(a.eyes[i].renderEyeWorldM.x);
            bx.push_back(b.eyes[i].renderEyeWorldM.x);
            ay.push_back(a.eyes[i].renderEyeWorldM.y);
            by.push_back(b.eyes[i].renderEyeWorldM.y);
        }
        std::cout << "T54 at rest, 0.3 px landmark noise, fixed z: jitter x " << stddev(ax) * 1e3 << " -> " << stddev(bx) * 1e3
                  << " mm, y " << stddev(ay) * 1e3 << " -> " << stddev(by) * 1e3 << " mm (without -> with extrapolation)\n";
        expect(stddev(bx) <= 1.1 * stddev(ax) && stddev(by) <= 1.1 * stddev(ay), "T54 extrapolation adds at most 10% jitter at rest");
        // The depth-axis mode against the same noise: tracked z carries the depth noise of the
        // monocular estimate into the render eye, fixed removes it (SPEC 10.6).
        EyeProviderConfig tracked;
        tracked.extrapolationCapNs = 100 * kMs;
        const Run c = runMotion(tracked, 30, still, 10, 0.3);
        std::vector<double> cx, cy, cz, bz;
        for (size_t i = 60; i < c.eyes.size(); ++i) {
            cx.push_back(c.eyes[i].renderEyeWorldM.x);
            cy.push_back(c.eyes[i].renderEyeWorldM.y);
            cz.push_back(c.eyes[i].renderEyeWorldM.z);
            bz.push_back(b.eyes[i].renderEyeWorldM.z);
        }
        std::cout << "T54 at rest, same noise, tracked z: jitter x " << stddev(cx) * 1e3 << " y " << stddev(cy) * 1e3 << " z " << stddev(cz) * 1e3
                  << " mm; fixed z: x " << stddev(bx) * 1e3 << " y " << stddev(by) * 1e3 << " z " << stddev(bz) * 1e3 << " mm\n";
        expect(stddev(bz) < 1e-12 && stddev(cz) > stddev(bz), "T54 fixed z removes the depth jitter");
    }
    // Optical flow between detections: a textured image moving 1.5 px per frame.
    {
        cv::Mat texture(600, 800, CV_8UC1);
        cv::RNG rng(5);
        rng.fill(texture, cv::RNG::UNIFORM, 0, 255);
        cv::GaussianBlur(texture, texture, cv::Size(0, 0), 2.0);
        auto frameAt = [&](double dx, double dy) {
            cv::Mat out;
            const cv::Matx23d shift(1, 0, dx - 80, 0, 1, dy - 60);
            cv::warpAffine(texture, out, shift, cv::Size(640, 480), cv::INTER_CUBIC);
            return out;
        };
        portal::FlowFace f;
        f.landmarksPx = {{{280, 200}, {360, 200}, {320, 240}, {290, 280}, {350, 280}}};
        f.rectanglePx = {250, 150, 140, 170};
        f.confidence = 0.9;
        portal::LandmarkFlow flow(3);
        expect(flow.detectNext(), "T54 the first frame is a detection");
        flow.seed(frameAt(0, 0), {f});
        std::string cadence = "D";
        double worst = 0;
        for (int k = 1; k <= 7; ++k) {
            const cv::Mat frame = frameAt(1.5 * k, 0.75 * k);
            if (flow.detectNext()) {
                cadence += "D";
                portal::FlowFace moved = f;
                for (auto& p : moved.landmarksPx) p = {p[0] + 1.5 * k, p[1] + 0.75 * k};
                flow.seed(frame, {moved});
                continue;
            }
            cadence += "F";
            const auto followed = flow.track(frame);
            expect(followed.size() == 1 && followed[0].tracked, "T54 flow follows the face");
            for (int i = 0; i < 5; ++i)
                worst = std::max(worst, std::hypot(followed[0].landmarksPx[i][0] - (f.landmarksPx[i][0] + 1.5 * k),
                                                   followed[0].landmarksPx[i][1] - (f.landmarksPx[i][1] + 0.75 * k)));
        }
        expect(cadence == "DFFDFFDF", "T54 detection every third frame, flow in between (" + cadence + ")");
        expect(worst < 0.1, "T54 flow landmarks within 0.1 px (" + std::to_string(worst) + ")");
        cv::Mat other(480, 640, CV_8UC1);
        rng.fill(other, cv::RNG::UNIFORM, 0, 255);
        flow.seed(frameAt(0, 0), {f});
        expect(flow.track(other).empty() && flow.detectNext() && flow.lostFaces() == 1, "T54 a lost face goes back to the detector");
        expectThrows([] { portal::LandmarkFlow bad(0); }, "detect interval", "T54 detect interval validated");
    }
    // Warm-started PnP: same fit quality, continuous over a sequence, deterministic for replay.
    {
        const auto L = leftCamera();
        std::mt19937 rng(11);
        std::normal_distribution<double> noise(0, 0.5);
        std::vector<Landmarks> frames;
        for (int i = 0; i < 120; ++i) {
            const double s = i * 0.04;
            Landmarks l = project(L, facePoints(L, {0.08 * std::sin(s), 0.02, 0.9 + 0.1 * std::sin(0.5 * s)}, 20 * std::sin(0.8 * s)));
            for (auto& p : l) p = {p[0] + noise(rng), p[1] + noise(rng)};
            frames.push_back(l);
        }
        auto run = [&](bool warm) {
            portal::FacePoseSolver solver(L, portal::FacePoseSolverConfig{warm});
            std::vector<portal::PoseEstimate> poses;
            for (size_t i = 0; i < frames.size(); ++i) poses.push_back(solver.solve({frames[i]}, int64_t(i) * kFrameNs)[0]);
            return std::make_pair(poses, solver.warmStarts());
        };
        const auto [warm, warmCount] = run(true);
        const auto [cold, coldCount] = run(false);
        expect(coldCount == 0 && warmCount > 100, "T54 warm starts used from the second frame");
        double jumpWarm = 0, jumpCold = 0;
        for (size_t i = 0; i < frames.size(); ++i) {
            expect(warm[i].valid && cold[i].valid, "T54 poses valid");
            expect(warm[i].reprojectionRmsPx <= cold[i].reprojectionRmsPx + 0.05 + 1e-12, "T54 a warm pose never fits worse than 0.05 px");
            if (i) {
                jumpWarm = std::max(jumpWarm, std::abs(warm[i].yawDegrees - warm[i - 1].yawDegrees));
                jumpCold = std::max(jumpCold, std::abs(cold[i].yawDegrees - cold[i - 1].yawDegrees));
            }
        }
        std::cout << "T54 PnP, 0.5 px noise: largest yaw step between frames " << jumpCold << " deg cold, " << jumpWarm << " deg warm\n";
        expect(jumpWarm <= jumpCold + 1e-9, "T54 the warm start does not make the pose less continuous");
        const auto [again, againCount] = run(true);
        for (size_t i = 0; i < frames.size(); ++i)
            expect(again[i].eyeWorldM.x == warm[i].eyeWorldM.x && again[i].eyeWorldM.z == warm[i].eyeWorldM.z && again[i].warmStarted == warm[i].warmStarted,
                   "T54 the warm-started sequence repeats exactly (replay)");
        expect(againCount == warmCount, "T54 same warm starts");
        // Old or jumping faces start cold.
        portal::FacePoseSolver solver(L);
        solver.solve({frames[0]}, 0);
        expect(!solver.solve({frames[1]}, 300 * kMs)[0].warmStarted, "T54 a pose older than 200 ms is not a start");
        solver.solve({frames[2]}, 330 * kMs);
        Landmarks far = frames[3];
        for (auto& p : far) p[0] += 200;
        expect(!solver.solve({far}, 360 * kMs)[0].warmStarted, "T54 a face that jumped starts cold");
        // The builder (landmark replay) equals the solver used by the live camera path.
        MonoObservationBuilder builder(L, true);
        portal::FacePoseSolver live(L);
        for (size_t i = 0; i < 20; ++i) {
            const int64_t t = int64_t(i) * kFrameNs;
            const Observation o = builder.build(i + 1, {face("cam_primary", i + 1, t, frames[i])}, t, t + 15 * kMs);
            const portal::PoseEstimate p = live.solve({frames[i]}, t)[0];
            expect(o.candidates.size() == 1 && o.candidates[0].eyeWorldM.x == p.eyeWorldM.x && o.candidates[0].eyeWorldM.y == p.eyeWorldM.y &&
                       o.candidates[0].eyeWorldM.z == p.eyeWorldM.z && o.candidates[0].hasRayOrigin,
                   "T54 landmark replay builds the live observation");
        }
    }
}

// T29 again with the M7 settings: fixed z, extrapolation, warm-started PnP; replaying the
// landmark log reproduces every render eye exactly.
void t29ReplayWithModes() {
    const auto L = leftCamera();
    const auto dir = tempDir("t29-m7");
    EyeProviderConfig config;
    config.zMode = ZAxisMode::fixed;
    config.eyeZRefM = 0.85;
    config.extrapolationCapNs = 100 * kMs;
    std::vector<RenderEye> live;
    std::vector<int64_t> renderTimes;
    std::vector<LandmarkObservation> faces;
    {
        EyeProvider provider(l2(), config);
        MonoObservationBuilder builder(L, true);
        LandmarkLog landmarks((dir / "landmarks.csv").string());
        std::mt19937 rng(3);
        std::normal_distribution<double> noise(0, 0.3);
        int64_t t = 1'000'000'000;
        for (int i = 0; i < 150; ++i) {
            t += kFrameNs;
            const double s = i * 0.06;
            const bool present = !(i >= 70 && i < 80);
            std::vector<LandmarkObservation> frameFaces;
            if (present) {
                Landmarks l = project(L, facePoints(L, {0.1 * std::sin(s), 0.02, 0.85 + 0.1 * std::sin(0.4 * s)}, 8 * std::sin(s)));
                for (auto& p : l) p = {p[0] + noise(rng), p[1] + noise(rng)};
                frameFaces.push_back(face("cam_primary", i + 1, t, l));
            } else frameFaces.push_back(noFace(i + 1, t));
            for (const auto& f : frameFaces) {
                landmarks.write(f);
                faces.push_back(f);
            }
            provider.observe(builder.build(i + 1, frameFaces, t, t + 15 * kMs));
            for (int64_t at : {t + 18 * kMs, t + 34 * kMs}) {
                live.push_back(provider.frame(at));
                renderTimes.push_back(at);
            }
        }
    }
    const auto logged = readLandmarkLog((dir / "landmarks.csv").string());
    EyeProvider replay(l2(), config);
    MonoObservationBuilder builder(L, true);
    size_t k = 0, extrapolated = 0;
    for (size_t frame = 0; frame < live.size() / 2; ++frame) {
        std::vector<LandmarkObservation> frameFaces;
        while (k < logged.size() && logged[k].frameSequence == frame + 1) frameFaces.push_back(logged[k++]);
        replay.observe(builder.build(frame + 1, frameFaces, frameFaces.front().receivedNs, frameFaces.front().completedNs));
        for (size_t j = 0; j < 2; ++j) {
            const RenderEye r = replay.frame(renderTimes[2 * frame + j]);
            const RenderEye& a = live[2 * frame + j];
            expect(portal::length(r.renderEyeWorldM - a.renderEyeWorldM) == 0 && r.state == a.state && r.extrapolationNs == a.extrapolationNs &&
                       portal::length(r.measuredWorldM - a.measuredWorldM) == 0,
                   "T29 (M7 settings) landmark replay reproduces render eye " + std::to_string(2 * frame + j));
            if (r.extrapolationNs > 0 && r.extrapolationWeight > 0) ++extrapolated;
            if (r.state == "tracking") nearly(r.renderEyeWorldM.z, 0.85, 1e-12, "T29 (M7 settings) fixed z");
        }
    }
    expect(extrapolated > 10, "T29 (M7 settings) the replay covers extrapolated cycles");
    std::filesystem::remove_all(dir);
}

// ---------------------------------------------------------------------------------------------
// M8 (SPEC 10.5): a face cut by the image edge, the loss at the edge, the move to the tracking
// range's boundary, edge darkening, viewpoint gain, and the measured tracking range.

Observation observationAt(uint64_t sequence, int64_t t, const Vec3& eye, bool nearEdge) {
    Observation o;
    o.sequence = sequence;
    o.observedNs = t;
    o.completedNs = t + 15 * kMs;
    o.source = EyeSource::monoPrimary;
    portal::EyeCandidate c;
    c.eyeWorldM = eye;
    c.confidence = 0.95;
    c.reprojectionRmsPx = 0.5;
    c.cameraDepthM = eye.z;
    c.rayOriginWorldM = {0, 0.22, 0};
    c.hasRayOrigin = true;
    c.nearImageEdge = nearEdge;
    o.candidates.push_back(c);
    return o;
}

Observation emptyObservation(uint64_t sequence, int64_t t) {
    Observation o;
    o.sequence = sequence;
    o.observedNs = t;
    o.completedNs = t + 15 * kMs;
    o.source = EyeSource::monoPrimary;
    return o;
}

void t55PeekingRange() {
    const auto L = leftCamera();
    // Three or four landmarks with the previous pose: the pose goes on; without it or with two, no pose.
    {
        const Vec3 eye{0.05, 0.03, 0.85};
        const Landmarks l = project(L, facePoints(L, eye, 10));
        const portal::PoseEstimate full = portal::estimateFacePose(L, l);
        expect(full.valid && full.landmarksUsed == 5, "T55 five points");
        const Landmarks moved = project(L, facePoints(L, eye + Vec3{0.01, 0, 0}, 12));
        for (const auto& visible : {portal::LandmarkVisibility{{true, true, true, false, false}}, portal::LandmarkVisibility{{false, true, true, true, true}}}) {
            const portal::PoseEstimate partial = portal::estimateFacePose(L, moved, &full, &visible);
            int n = 0;
            for (bool v : visible) n += v;
            expect(partial.valid && partial.warmStarted && partial.landmarksUsed == n, "T55 a partial face from the previous pose (" + std::to_string(n) + " points)");
            nearly(portal::length(partial.eyeWorldM - (eye + Vec3{0.01, 0, 0})), 0, 2e-3, "T55 partial face: the eye within 2 mm");
            expect(!portal::estimateFacePose(L, moved, nullptr, &visible).valid &&
                       portal::estimateFacePose(L, moved, nullptr, &visible).reason == "partial_face_without_previous_pose",
                   "T55 a partial face needs the previous pose");
        }
        const portal::LandmarkVisibility two{{true, true, false, false, false}};
        expect(portal::estimateFacePose(L, moved, &full, &two).reason == "too_few_landmarks", "T55 two points are not enough");
        // The builder (replay) keeps going on a partial face with the same warm start.
        MonoObservationBuilder builder(L, true);
        LandmarkObservation first = face("cam_primary", 1, 0, l);
        LandmarkObservation cut = face("cam_primary", 2, kFrameNs, moved);
        cut.visibleMask = 0b00111;
        cut.fromFlow = true;
        expect(builder.build(1, {first}, 0, 15 * kMs).candidates[0].rejectionReason.empty(), "T55 builder first frame");
        const Observation o = builder.build(2, {cut}, kFrameNs, kFrameNs + 15 * kMs);
        expect(o.candidates[0].rejectionReason.empty() && o.candidates[0].nearImageEdge && o.candidates[0].landmarksFromFlow &&
                   !o.candidates[0].landmarkVisible[3],
               "T55 builder: a partial face is a candidate near the edge");
        expect(!monoObservation(L, 2, {cut}, kFrameNs, kFrameNs + 15 * kMs).candidates[0].rejectionReason.empty(),
               "T55 without the previous pose (cold replay) a partial face is rejected");
        // After a fast move (no warm start from the previous landmarks) and long after the last whole face,
        // a partial face is solved from the last whole face: its orientation and the eyes' spacing.
        portal::FacePoseSolver solver(L);
        const portal::LandmarkVisibility all{{true, true, true, true, true}}, mouthCut{{true, true, true, false, false}};
        expect(solver.solve({l}, {all}, 0)[0].valid, "T55 solver: the whole face");
        const Vec3 far = eye + Vec3{0.06, -0.02, -0.25};
        const auto jumped = solver.solve({project(L, facePoints(L, far, 10))}, {mouthCut}, 5'000'000'000);
        expect(jumped[0].valid && jumped[0].warmStarted, "T55 solver: a partial face 25 cm nearer, 5 s later");
        nearly(portal::length(jumped[0].eyeWorldM - far), 0, 3e-3, "T55 solver: partial face eye within 3 mm");
        portal::FacePoseSolver cold(L);
        expect(cold.solve({project(L, facePoints(L, far, 10))}, {mouthCut}, 0)[0].reason == "partial_face_without_previous_pose",
               "T55 solver: no whole face yet, no partial face");
        const portal::PoseEstimate whole = portal::estimateFacePose(L, l);
        nearly(whole.reprojectionRmsM, whole.reprojectionRmsPx * whole.cameraDepthM / (0.5 * (L.cameraMatrix[0] + L.cameraMatrix[4])), 1e-12,
               "T55 reprojection error on the face = px x depth / focal length");
    }
    // Near the image edge: within half a face width of the border, or partly outside.
    expect(portal::faceNearImageEdge({40, 300, 100, 120}, 1280, 720) && !portal::faceNearImageEdge({60, 300, 100, 120}, 1280, 720) &&
               portal::faceNearImageEdge({1150, 300, 100, 120}, 1280, 720) && portal::faceNearImageEdge({500, -20, 100, 120}, 1280, 720),
           "T55 near-edge rule (0.5 face width)");
    // Optical flow: points leaving the image stop being seen; three keep the face; a detector miss falls back to flow.
    {
        cv::Mat texture(600, 900, CV_8UC1);
        cv::RNG rng(9);
        rng.fill(texture, cv::RNG::UNIFORM, 0, 255);
        cv::GaussianBlur(texture, texture, cv::Size(0, 0), 2.0);
        auto frameAt = [&](double dx) {
            cv::Mat out;
            cv::warpAffine(texture, out, cv::Matx23d(1, 0, dx - 100, 0, 1, -60), cv::Size(640, 480), cv::INTER_CUBIC);
            return out;
        };
        portal::FlowFace f;
        // Eyes at x 560/600, nose 580, mouth 565/595: moving right by 12 px per frame they leave in turn.
        f.landmarksPx = {{{560, 200}, {600, 200}, {580, 230}, {565, 260}, {595, 260}}};
        f.rectanglePx = {540, 170, 80, 110};
        f.confidence = 0.9;
        portal::LandmarkFlow flow(1);
        flow.seed(frameAt(0), {f});
        std::vector<int> counts;
        for (int k = 1; k <= 6; ++k) {
            const auto followed = flow.track(frameAt(12.0 * k), true);
            counts.push_back(followed.empty() ? 0 : followed[0].visibleCount());
            if (!followed.empty())
                for (int i = 0; i < 5; ++i)
                    if (followed[0].visible[size_t(i)])
                        expect(std::abs(followed[0].landmarksPx[size_t(i)][0] - (f.landmarksPx[size_t(i)][0] + 12.0 * k)) < 0.2,
                               "T55 a seen point follows the image (k " + std::to_string(k) + " point " + std::to_string(i) + " x " +
                                   std::to_string(followed[0].landmarksPx[size_t(i)][0]) + " expected " +
                                   std::to_string(f.landmarksPx[size_t(i)][0] + 12.0 * k) + ")");
        }
        // A point stops being seen past x 629 (10 px, half the flow window, from the border): the right
        // eye (600) and right mouth (595) at k = 3, the nose (580) at k = 5, which leaves two: lost.
        std::string seen;
        for (int c : counts) seen += std::to_string(c);
        expect(seen == "553300", "T55 points leave one by one; below three the face is lost (" + seen + ")");
        expect(flow.detectionMisses() >= 4 && flow.detectNext(), "T55 detector misses counted; the detector is asked again");
        portal::LandmarkFlow limited(1, 1.0, 21, 3);
        limited.seed(frameAt(0), {f});
        for (int k = 1; k <= 3; ++k) expect(!limited.track(frameAt(0.5 * k), true).empty(), "T55 flow without detection, frame " + std::to_string(k));
        expect(limited.track(frameAt(2.0), true).empty(), "T55 at most maxFlowFrames without a detection");
    }
    // Lost at the image edge: the velocity goes on for 100 ms after the last observation, then the
    // eye moves to the tracking range's boundary over 0.2 s and stays; the edges towards +x darken.
    {
        EyeProviderConfig config;
        config.extrapolationCapNs = 100 * kMs;
        config.trackingRange = EyeBox{{-0.15, -0.12, 0.6}, {0.15, 0.12, 1.1}};
        config.edgeDim = 0.15;
        EyeProvider provider(l2(), config);
        int64_t t = 1'000'000'000;
        uint64_t seq = 0;
        RenderEye r;
        for (int i = 0; i <= 30; ++i) {
            t += kFrameNs;
            const Vec3 eye{-0.15 + 0.01 * i, 0.02, 0.85}; // 0.3 m/s to the right, x 0.15 at the end
            provider.observe(observationAt(++seq, t, eye, eye.x > 0.1));
            r = provider.frame(t + 20 * kMs);
        }
        expect(r.state == "tracking" && r.edgeDimStrength == 0, "T55 tracking at the edge: no darkening yet");
        const int64_t last = t;
        std::vector<RenderEye> lost;
        for (int k = 1; k <= 24; ++k) {
            const int64_t now = last + 20 * kMs + k * 16'666'667; // after the last tracked frame
            if (now >= t + kFrameNs) {
                t += kFrameNs;
                provider.observe(emptyObservation(++seq, t));
            }
            lost.push_back(provider.frame(now));
        }
        // Extrapolated while within 100 ms of the last observation, moving to +x.
        double previousX = r.realWorldM.x;
        bool sawEdgeExtrapolation = false;
        for (const auto& e : lost) {
            if (e.renderNs - last <= 100 * kMs) {
                // Before the empty frame arrives the state is still tracking (render-time extrapolation).
                expect(e.selection.find("extrapolated") != std::string::npos && e.realWorldM.x >= previousX - 1e-12,
                       "T55 edge: goes on with the last velocity (" + e.selection + ")");
                sawEdgeExtrapolation = sawEdgeExtrapolation || e.selection.find("edge_extrapolated") != std::string::npos;
            }
            previousX = e.realWorldM.x;
        }
        expect(sawEdgeExtrapolation, "T55 the loss at the edge is extrapolated");
        const RenderEye& end = lost.back(); // 420 ms after the last observation
        nearly(end.realWorldM.x, 0.15, 1e-12, "T55 held on the tracking range's boundary");
        expect(end.selection.find("last_accepted") != std::string::npos, "T55 then held (" + end.selection + ")");
        // At most 100 ms of extrapolation: the furthest point is the last place plus velocity * 0.1 s.
        double furthest = 0;
        for (const auto& e : lost) furthest = std::max(furthest, e.realWorldM.x);
        expect(furthest <= r.realWorldM.x + 0.3 * 0.1 + 1e-9 && furthest > 0.15, "T55 extrapolated no more than 100 ms at the edge");
        // The boundary is reached 0.2 s after the extrapolation ends (smoothstep).
        for (const auto& e : lost)
            if (e.renderNs - last >= 100 * kMs + 200 * kMs + 1) nearly(e.realWorldM.x, 0.15, 1e-12, "T55 boundary after 0.2 s");
        nearly(end.edgeDimStrength, 0.15, 1e-12, "T55 edges darkened at full strength after 0.2 s");
        expect(end.edgeDimDirection.x > 0.99 && std::abs(end.edgeDimDirection.y) < 0.1, "T55 darkening towards +x, where the eye left");
        // Back: the eye returns without a jump, the darkening fades.
        double largestStep = 0;
        Vec3 before = end.renderEyeWorldM;
        for (int i = 0; i < 30; ++i) {
            t += kFrameNs;
            provider.observe(observationAt(++seq, t, {0.12, 0.02, 0.85}, true));
            const RenderEye e = provider.frame(t + 20 * kMs);
            largestStep = std::max(largestStep, portal::length(e.renderEyeWorldM - before));
            before = e.renderEyeWorldM;
            r = e;
        }
        expect(largestStep < 0.012, "T55 back from the loss without a jump (largest step " + std::to_string(largestStep) + " m)");
        expect(r.state == "tracking" && r.edgeDimStrength == 0 && std::abs(r.realWorldM.x - 0.12) < 0.002, "T55 tracked again, no darkening");
    }
    // Lost away from the edge, inside the range: held where it was, no darkening.
    {
        EyeProviderConfig config;
        config.trackingRange = EyeBox{{-0.15, -0.12, 0.6}, {0.15, 0.12, 1.1}};
        config.edgeDim = 0.15;
        EyeProvider provider(l2(), config);
        int64_t t = 1'000'000'000;
        RenderEye r;
        for (int i = 1; i <= 20; ++i) {
            t += kFrameNs;
            provider.observe(observationAt(uint64_t(i), t, {0.02, 0.02, 0.85}, false));
            r = provider.frame(t + 20 * kMs);
        }
        const Vec3 held = r.renderEyeWorldM;
        for (int i = 21; i <= 40; ++i) {
            t += kFrameNs;
            provider.observe(emptyObservation(uint64_t(i), t));
            r = provider.frame(t + 20 * kMs);
            expect(portal::length(r.renderEyeWorldM - held) == 0 && r.edgeDimStrength == 0, "T55 lost inside the range: held, no darkening");
        }
    }
    // Viewpoint gain: the same virtual eye for every surface; gain 1 is the eye itself.
    {
        EyeProviderConfig plain, gained;
        gained.gain = {1.4, 1.2, 1.0};
        EyeProvider a(l2(), plain), b(l2(), gained);
        const Vec3 ref{0, 0, 0.8};
        for (int i = 0; i < 20; ++i) {
            const Vec3 eye{-0.1 + 0.01 * i, 0.05, 0.9};
            a.setManualEye(eye, EyeSource::mouse, 0);
            b.setManualEye(eye, EyeSource::mouse, 0);
            const RenderEye ra = a.frame((i + 1) * kFrameNs), rb = b.frame((i + 1) * kFrameNs);
            expect(portal::length(ra.renderEyeWorldM - eye) == 0 && ra.gain == std::array<double, 3>{1, 1, 1}, "T55 gain 1: the eye itself");
            const Vec3 expected{ref.x + 1.4 * (eye.x - ref.x), ref.y + 1.2 * (eye.y - ref.y), eye.z};
            if (rb.state == "outside_eyebox") continue;
            nearly(portal::length(rb.renderEyeWorldM - expected), 0, 1e-15, "T55 eye_virtual = eye_ref + gain (eye_real - eye_ref)");
            expect(portal::length(rb.realWorldM - eye) == 0, "T55 the real eye is recorded");
            const ViewPlan plan = planViews(l2(), rb.renderEyeWorldM);
            expect(portal::length(plan.eye - rb.renderEyeWorldM) == 0, "T55 every surface uses the virtual eye");
        }
        b.setManualEye({0.17, 0.0, 0.9}, EyeSource::mouse, 0);
        expect(b.frame(30 * kFrameNs).state == "outside_eyebox", "T55 a virtual eye outside the range is held like any eye");
        b.setManualEye({0.17, 0.0, 0.9}, EyeSource::mouse, 0, true);
        expect(portal::length(b.frame(31 * kFrameNs).renderEyeWorldM - Vec3{0.17, 0, 0.9}) == 0, "T55 the exact eye has no gain");
        // The provider with gain 1 renders exactly what M7 rendered (the T29 replay with M7 settings re-runs below).
        expectThrows([] { EyeProviderConfig c; c.gain = {4, 1, 1}; EyeProvider p(l2(), c); }, "gain", "T55 gain range");
    }
    // The tracking range measured from a recording, saved and read back by camera configuration.
    {
        std::vector<RenderEye> log;
        uint64_t sequence = 0;
        for (int i = 0; i < 400; ++i) {
            RenderEye e;
            e.cycle = uint64_t(2 * i + 1);
            e.observationSequence = ++sequence;
            e.accepted = true;
            e.source = EyeSource::monoPrimary;
            e.state = "tracking";
            e.measuredWorldM = {-0.2 + 0.4 * double(i % 20) / 19, -0.1 + 0.2 * double((i / 20) % 20) / 19, 0.6 + 0.5 * double(i % 7) / 6};
            log.push_back(e);
            e.cycle += 1; // the same observation in the next render cycle counts once
            log.push_back(e);
            RenderEye mouse = e;
            mouse.source = EyeSource::mouse;
            mouse.observationSequence = 0;
            mouse.measuredWorldM = {5, 5, 5};
            log.push_back(mouse); // not a camera observation
        }
        const TrackingRange range = measureTrackingRange(log, "mono_pnp:cam_primary", 0);
        expect(range.observations == 400, "T55 distinct camera observations only");
        nearly(range.box.min.x, -0.2, 1e-12, "T55 range min x");
        nearly(range.box.max.y, 0.1, 1e-12, "T55 range max y");
        nearly(range.box.max.z, 1.1, 1e-12, "T55 range max z");
        const TrackingRange trimmed = measureTrackingRange(log, "mono_pnp:cam_primary", 5);
        expect(trimmed.box.min.x > -0.2 && trimmed.box.max.x < 0.2, "T55 percentiles trim the extremes");
        expectThrows([&] { measureTrackingRange(std::vector<RenderEye>(log.begin(), log.begin() + 300), "k", 1); }, "at least 300",
                     "T55 too few observations");
        const auto dir = tempDir("t55");
        ViewerConfig viewer;
        viewer.eyeZRefM = 0.82;
        TrackingRange named = range;
        named.source = "render-eye.csv";
        viewer.trackingRanges.push_back(named);
        TrackingRange stereoRange = range;
        stereoRange.cameras = "stereo_landmarks:cam_primary+cam_secondary";
        viewer.trackingRanges.push_back(stereoRange);
        saveViewerConfig(viewer, (dir / "viewer.json").string());
        const ViewerConfig back = loadViewerConfig((dir / "viewer.json").string());
        expect(back.eyeZRefM == 0.82 && back.trackingRanges.size() == 2, "T55 viewer.json round trip");
        const TrackingRange* found = findTrackingRange(back, "mono_pnp:cam_primary");
        expect(found && found->observations == 400 && found->source == "render-eye.csv" && portal::length(found->box.max - range.box.max) == 0,
               "T55 the range of this camera configuration");
        expect(findTrackingRange(back, "mono_pnp:cam_secondary") == nullptr, "T55 another configuration has none");
        CamerasConfig cameras;
        cameras.primaryId = "cam_primary";
        expect(cameraConfigurationKey(cameras) == "mono_pnp:cam_primary", "T55 mono key");
        cameras.mode = "stereo_landmarks";
        cameras.secondaryId = "cam_secondary";
        expect(cameraConfigurationKey(cameras) == "stereo_landmarks:cam_primary+cam_secondary", "T55 stereo key");
        std::filesystem::remove_all(dir);
    }
    // Logs: render-eye schema 3 keeps the real eye, the gain and the darkening; landmark schema 2 the seen points.
    {
        const auto dir = tempDir("t55-logs");
        RenderEye e;
        e.cycle = 1;
        e.source = EyeSource::mouse;
        e.realWorldM = {0.1, 0.02, 0.9};
        e.renderEyeWorldM = {0.14, 0.024, 0.9};
        e.gain = {1.4, 1.2, 1};
        e.edgeDimDirection = {1, 0, 0};
        e.edgeDimStrength = 0.075;
        {
            RenderEyeLog log((dir / "render.csv").string());
            log.write(e);
        }
        const auto back = readRenderEyeLog((dir / "render.csv").string());
        expect(back.size() == 1 && portal::length(back[0].realWorldM - e.realWorldM) == 0 && back[0].gain == e.gain &&
                   portal::length(back[0].edgeDimDirection - e.edgeDimDirection) == 0 && back[0].edgeDimStrength == 0.075,
               "T55 render-eye schema 3 round trip");
        LandmarkObservation l = face("cam_primary", 3, 5, project(L, facePoints(L, {0, 0.02, 0.8}, 0)));
        l.visibleMask = 0b10110;
        l.fromFlow = true;
        {
            LandmarkLog log((dir / "landmarks.csv").string());
            log.write(l);
        }
        const auto faces = readLandmarkLog((dir / "landmarks.csv").string());
        expect(faces.size() == 1 && faces[0].visibleMask == 0b10110 && faces[0].fromFlow, "T55 landmark schema 2 keeps the seen points and the source");
        std::filesystem::remove_all(dir);
    }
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
        t53ZModes();
        t54Smoothness();
        t54PredictionToDisplay();
        t29ReplayWithModes();
        t55PeekingRange();
    } catch (const std::exception& e) {
        std::cerr << "FAIL after " << checks << " checks: " << e.what() << "\n";
        return 1;
    }
    std::cout << "madoverse tracking: " << checks << " checks passed (T09 T10 T11 T12 T28 T29-eye T53 T54 T55)\n";
    return 0;
}
