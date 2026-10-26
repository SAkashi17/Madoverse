// The stereo mode's placement calibration (placement_calibration.hpp, SPEC 10.7): a synthetic phone films the
// screen markers of a placement that differs from the screens file (B turned 3 degrees and moved about 8 mm; in
// the box of three, C too), with corner noise and the two markers at the top of the seam wrong in most of their
// frames (as if hidden behind the other lid, one on each lid). The calibrator must find each surface's true
// placement and leave those markers out.
// Also: the placement file's round trip and the screens it gives. Synthetic only, never a real phone (SPEC 0.5).
#include "madoverse/placement_calibration.hpp"

#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <iomanip>
#include <iostream>
#include <random>
#include <sstream>
#include <stdexcept>

using namespace madoverse;

namespace {

int checks = 0;
const std::string root = PORTAL_RESOURCE_ROOT;

void expect(bool condition, const std::string& message) {
    ++checks;
    if (!condition) throw std::runtime_error(message);
}

std::string fixed(double v, int digits) {
    std::ostringstream o;
    o << std::fixed << std::setprecision(digits) << v;
    return o.str();
}

Surface surface(const std::string& id, Vec3 a, Vec3 b, Vec3 c, int w, int h) {
    Surface s;
    s.id = id;
    s.a = a;
    s.b = b;
    s.c = c;
    s.outputWidth = w;
    s.outputHeight = h;
    return s;
}

// MacBook Pro 14 (A) and MacBook Air 13 (B) at its right, as in local/stereo-air (the trial of 2026-10-26).
Screens proAndAir() {
    Screens s;
    s.anchorSurfaceId = "A";
    s.layout.calibrationStatus = "approximate";
    s.layout.surfaces.push_back(surface("A", {-0.1512, -0.0982, 0}, {0.1512, -0.0982, 0}, {-0.1512, 0.0982, 0}, 1512, 982));
    s.layout.surfaces.push_back(surface("B", {0.161, -0.103, -0.025}, {0.161, -0.103, -0.3115}, {0.161, 0.076, -0.025}, 1440, 900));
    s.layout.adjacency.push_back({"A", "right", "B", "left", false, 0.025});
    return s;
}

RigidTransform turnAndMove(Vec3 axis, double deg, Vec3 move) {
    const double a = deg * M_PI / 180;
    const Vec3 k = portal::normalized(axis);
    const double c = std::cos(a), s = std::sin(a), t = 1 - c;
    RigidTransform r;
    r.r = {t * k.x * k.x + c,       t * k.x * k.y - s * k.z, t * k.x * k.z + s * k.y,
           t * k.x * k.y + s * k.z, t * k.y * k.y + c,       t * k.y * k.z - s * k.x,
           t * k.x * k.z - s * k.y, t * k.y * k.z + s * k.x, t * k.z * k.z + c};
    r.t = move;
    return r;
}

RigidTransform lookAt(const Vec3& eye, const Vec3& target) {
    const Vec3 z = portal::normalized(target - eye), x = portal::normalized(portal::cross(z, Vec3{0, 1, 0})), y = portal::cross(z, x);
    RigidTransform t;
    const Vec3 axes[3] = {x, y, z};
    for (int col = 0; col < 3; ++col) {
        t.r[size_t(0 * 3 + col)] = axes[col].x;
        t.r[size_t(1 * 3 + col)] = axes[col].y;
        t.r[size_t(2 * 3 + col)] = axes[col].z;
    }
    t.t = eye;
    return t;
}

CameraIntrinsics phone() {
    CameraIntrinsics k;
    k.width = 1920;
    k.height = 1440;
    k.fx = k.fy = 1357;
    k.cx = 958;
    k.cy = 725;
    return k;
}

// What the phone reports from the true layout: markers facing it, inside the image and 20 px or larger, with
// corner noise; with `seam`, the top of the seam is wrong: 37 (B's top left) by 7 px in 70% of its frames, 32
// (A's top right) by 6 px in 60%.
std::vector<MarkerDetection> film(const MarkerLayout& truth, const CameraIntrinsics& k, const RigidTransform& worldFromCamera, std::mt19937& rng,
                                  bool seam) {
    std::normal_distribution<double> noise(0, 0.7);
    std::uniform_real_distribution<double> unit(0, 1);
    const RigidTransform cfw = worldFromCamera.inverse();
    const Vec3 eye = worldFromCamera.t;
    std::vector<MarkerDetection> out;
    for (const auto& m : truth.markers) {
        const Vec3 toEye = eye - m.centre();
        if (portal::dot(m.normal(), toEye) <= std::cos(70 * M_PI / 180) * portal::length(toEye)) continue;
        MarkerDetection d;
        d.id = m.id;
        bool in = true;
        double shortest = 1e9;
        for (int j = 0; j < 4; ++j) {
            const Vec3 c = cfw.apply(m.corners[size_t(j)]);
            if (c.z < 0.05) in = false;
            d.corners[size_t(j)] = {k.fx * c.x / c.z + k.cx, k.fy * c.y / c.z + k.cy};
            in = in && d.corners[size_t(j)].x > 2 && d.corners[size_t(j)].y > 2 && d.corners[size_t(j)].x < k.width - 2 && d.corners[size_t(j)].y < k.height - 2;
        }
        if (!in) continue;
        for (int j = 0; j < 4; ++j) shortest = std::min(shortest, cv::norm(d.corners[size_t((j + 1) % 4)] - d.corners[size_t(j)]));
        if (shortest < 20) continue;
        for (auto& p : d.corners) p += cv::Point2d(noise(rng), noise(rng));
        if (seam && m.id == 37 && unit(rng) < 0.7)
            for (auto& p : d.corners) p.x += 7;
        if (seam && m.id == 32 && unit(rng) < 0.6)
            for (auto& p : d.corners) p.y -= 6;
        out.push_back(d);
    }
    return out;
}

// Films from around the box's corner until the calibrator is ready (or 3000 frames); returns the frames used.
int run(PlacementCalibrator& cal, const MarkerLayout& truth, const Vec3& corner, const Vec3& target, bool seam, unsigned seed) {
    std::mt19937 rng(seed);
    std::uniform_real_distribution<double> az(20, 70), el(10, 40), dist(0.35, 0.65), jit(-0.04, 0.04);
    int frames = 0;
    while (!cal.ready() && frames < 3000) {
        const double a = az(rng) * M_PI / 180, e = el(rng) * M_PI / 180, d = dist(rng);
        const Vec3 eye = corner + Vec3{std::sin(a) * std::cos(e), std::sin(e), std::cos(a) * std::cos(e)} * d;
        cal.add(film(truth, phone(), lookAt(eye, target + Vec3{jit(rng), jit(rng), jit(rng)}), rng, seam), phone());
        ++frames;
    }
    return frames;
}

void expectNear(const SurfaceCorrection& got, const RigidTransform& truth, const std::string& what) {
    const double deg = rotationDifferenceDeg(got.correction, truth);
    // Compare where the correction puts a point of the surface (the corrections' own origin is W's).
    const double mm = portal::length(got.correction.t - truth.t) * 1000;
    expect(deg < 0.15 && mm < 1.5, what + ": the true placement within 0.15 deg and 1.5 mm (" + fixed(deg, 3) + " deg, " + fixed(mm, 2) + " mm)");
}

void twoMacs() {
    const Screens nominal = proAndAir();
    ScreenMarkerSettings sm;
    sm.enabled = true;
    const RigidTransform truthB = turnAndMove({0.2, 1, 0.3}, 3.0, {-0.0057, 0.0041, -0.0031});
    SurfaceCorrection cb;
    cb.surfaceId = "B";
    cb.correction = truthB;
    const Screens real = applyPlacement(nominal, {cb});
    const MarkerLayout truth = markerLayoutWithScreens(real, "", sm), file = markerLayoutWithScreens(nominal, "", sm);
    const auto surfaceOf = screenMarkerSurfaces(nominal, sm);
    expect(surfaceOf.at(30) == "A" && surfaceOf.at(37) == "B", "marker ids to surfaces");
    PlacementCalibrator cal(nominal, file, sm);
    expect(cal.anchor() == "A" && cal.progress() == 0, "the anchor is A; nothing yet");
    cal.add({}, phone()); // the phone pointed elsewhere: an empty frame is not kept
    expect(cal.frames() == 0, "empty frames are not kept");
    const int frames = run(cal, truth, {0.16, -0.05, -0.01}, {0.06, -0.02, -0.08}, true, 7);
    expect(cal.ready(), "ready after " + std::to_string(frames) + " frames");
    const PlacementResult r = cal.solve();
    expect(r.ok && r.surfaces.size() == 1 && r.surfaces[0].surfaceId == "B", "B corrected");
    expectNear(r.surfaces[0], truthB, "B");
    expect(r.excludedMarkers == std::vector<int>{32, 37}, "the seam's hidden markers (32, 37) left out, only they (" + std::to_string(r.excludedMarkers.size()) + ")");
    expect(r.markers.at(37).excluded && r.markers.at(37).disagreed > r.markers.at(37).seen / 2 && !r.markers.at(36).excluded &&
               r.markers.at(36).disagreed < r.markers.at(36).seen / 5,
           "the marker check's counts");
    // The corrected screens put B's markers where they really are.
    const Screens placed = applyPlacement(nominal, r.surfaces);
    const MarkerLayout fixedLayout = markerLayoutWithScreens(placed, "", sm);
    double worst = 0;
    for (const auto& m : truth.markers) worst = std::max(worst, portal::length(fixedLayout.find(m.id)->centre() - m.centre()) * 1000);
    expect(worst < 2, "every marker within 2 mm of the truth on the corrected screens (" + fixed(worst, 2) + " mm)");
    std::cout << "  MacBook Pro + Air: B found after " << frames << " frames (" << fixed(r.surfaces[0].rotationDeg, 2) << " deg, "
              << fixed(r.surfaces[0].translationMm, 1) << " mm; true 3.00 deg), markers 32 and 37 left out\n";

    // Only the markers along the seam (A's right edge, B's left edge: what a phone close to the seam sees) leave
    // the turn about the seam open: such frames are no samples (2026-10-26, the real calibration turned B about the
    // seam from them and left out A's far markers instead).
    {
        PlacementCalibrator seam(nominal, file, sm);
        std::mt19937 rng(5);
        for (int i = 0; i < 400; ++i) {
            auto d = film(truth, phone(), lookAt({0.45, 0.25, 0.35}, {0.15, -0.01, -0.02}), rng, false);
            d.erase(std::remove_if(d.begin(), d.end(), [](const MarkerDetection& x) { return x.id != 31 && x.id != 32 && x.id != 34 && x.id != 37; }), d.end());
            seam.add(d, phone());
        }
        expect(seam.frames() > 300 && seam.progress() == 0 && seam.samples().at("B") == 0, "markers along the seam alone: kept, but no samples");
    }

    // Without a seam's hidden marker nothing is left out; too few frames: not ok.
    PlacementCalibrator clean(nominal, file, sm);
    run(clean, truth, {0.16, -0.05, -0.01}, {0.06, -0.02, -0.08}, false, 9);
    const PlacementResult rc = clean.solve();
    expect(rc.ok && rc.excludedMarkers.empty(), "no marker left out when all agree");
    expectNear(rc.surfaces[0], truthB, "B (clean)");
    PlacementCalibrator few(nominal, file, sm);
    std::mt19937 rng(3);
    few.add(film(truth, phone(), lookAt({0.45, 0.2, 0.3}, {0.06, 0, -0.08}), rng, false), phone());
    expect(!few.ready() && few.progress() > 0 && !few.solve().ok && few.solve().reason == "too_few_samples", "too few frames: not ok, the reason");

    // The placement file: round trip, and the screens it gives.
    SavedPlacement saved;
    saved.screensSha256 = std::string(64, 'a');
    saved.surfaces = r.surfaces;
    saved.excludedMarkers = r.excludedMarkers;
    saved.calibratedUnixS = 1793000000;
    const SavedPlacement back = parsePlacement(placementJson(saved));
    expect(back.screensSha256 == saved.screensSha256 && back.excludedMarkers == saved.excludedMarkers && back.surfaces.size() == 1 &&
               back.surfaces[0].correction.r == r.surfaces[0].correction.r &&
               portal::length(back.surfaces[0].correction.t - r.surfaces[0].correction.t) < 1e-12,
           "the placement file reads back exactly");
    const Screens again = applyPlacement(nominal, back.surfaces);
    expect(portal::length(again.layout.surfaces[1].c - placed.layout.surfaces[1].c) < 1e-12, "the same screens from the file");
    bool refused = false;
    try {
        parsePlacement("{\"schema_version\":1,\"screens_sha256\":\"" + std::string(64, 'a') + "\",\"surfaces\":[{\"id\":\"B\",\"r\":[2,0,0,0,1,0,0,0,1],\"t\":[0,0,0]}]}");
    } catch (const std::exception&) {
        refused = true;
    }
    expect(refused, "a correction that is not a rotation is refused");
    // Saved privately and read back; no file: nothing.
    const std::string dir = (std::filesystem::temp_directory_path() / ("madoverse-calibration-" + std::to_string(::getpid()))).string();
    savePlacement(dir + "/phone/placement.json", saved);
    const auto loaded = loadPlacement(dir + "/phone/placement.json");
    struct stat st{};
    ::stat((dir + "/phone/placement.json").c_str(), &st);
    expect(loaded && loaded->surfaces.size() == 1 && loaded->surfaces[0].correction.r == saved.surfaces[0].correction.r && (st.st_mode & 0777) == 0600 &&
               !loadPlacement(dir + "/phone/none.json"),
           "the placement saved 0600 and read back; no file: none");
    std::filesystem::remove_all(dir);
}

void boxOfThree() {
    const Screens nominal = loadScreens(root + "/config/sample/madoverse/screens-stereo.json");
    ScreenMarkerSettings sm;
    sm.enabled = true;
    const RigidTransform truthB = turnAndMove({0, 1, 0.1}, 2.0, {0.004, -0.003, 0.002});
    const RigidTransform truthC = turnAndMove({1, 0, 0.2}, -2.5, {-0.002, 0.005, -0.004});
    SurfaceCorrection cb, cc;
    cb.surfaceId = "B";
    cb.correction = truthB;
    cc.surfaceId = "C";
    cc.correction = truthC;
    const Screens real = applyPlacement(nominal, {cb, cc});
    PlacementCalibrator cal(nominal, markerLayoutWithScreens(nominal, "", sm), sm);
    const int frames = run(cal, markerLayoutWithScreens(real, "", sm), {0.16, 0.16, -0.01}, {0.02, 0.02, -0.13}, false, 11);
    const PlacementResult r = cal.solve();
    expect(cal.ready() && r.ok && r.surfaces.size() == 2, "the box: B and C corrected after " + std::to_string(frames) + " frames");
    for (const auto& s : r.surfaces) expectNear(s, s.surfaceId == "B" ? truthB : truthC, "the box's " + s.surfaceId);
    std::cout << "  the box of three: B and C found after " << frames << " frames\n";
}

} // namespace

int main() {
    try {
        std::cout << "madoverse placement calibration (synthetic; not a real phone, SPEC 0.5)\n";
        twoMacs();
        boxOfThree();
    } catch (const std::exception& e) {
        std::cerr << "FAIL after " << checks << " checks: " << e.what() << "\n";
        return 1;
    }
    std::cout << "madoverse placement calibration: " << checks << " checks passed\n";
    return 0;
}
