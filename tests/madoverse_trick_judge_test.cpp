// M15 checks of the trick-art game's judge, its cues and its pack check (SPEC 6.7, 6.8, 6.10, F61; T63).
// - The judge: synthetic phone trajectories at 60 Hz clear a figure only after its conditions have held
//   for hold_s, and never while any one of direction, distance, roll, aim, framing or tracking is off;
//   a replay of the same cycles (written as text and read back) clears at the same times; the hint, the
//   order, the phone's screen rotation and the shown part of its image; the progress file.
// - The cues: a glow of motion.json with a cue and a cue sound of sound.json start at the cue's motion
//   time and are pure functions of the time and the cues (the same on every surface, in a replay and a preview).
// - The pack check: a synthetic stereo pack on disk (GLBs, trick.json, motion.json, sound.json) passes,
//   and a missing piece, an unreachable viewpoint, a figure cut by the box's edge, a figure that still forms
//   off its viewpoint, overlapping ranges and effects a clear cannot start each fail it.
// No window, camera, network or audio device; files only under a private temporary directory.
#include "madoverse/json.hpp"
#include "madoverse/motion.hpp"
#include "madoverse/sound.hpp"
#include "madoverse/trick_judge.hpp"
#include "madoverse/trick_pack.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <map>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

#include <unistd.h>

using namespace madoverse;
namespace fs = std::filesystem;

namespace {

int checks = 0;
const std::string root = PORTAL_RESOURCE_ROOT;
constexpr double kPi = 3.14159265358979323846;
constexpr int64_t kFrameNs = 16'666'667; // 60 Hz cycles

void expect(bool condition, const std::string& message) {
    ++checks;
    if (!condition) throw std::runtime_error(message);
}

void nearly(double actual, double expected, double tolerance, const std::string& message) {
    ++checks;
    if (!(std::abs(actual - expected) <= tolerance)) {
        std::ostringstream out;
        out << message << ": actual " << actual << ", expected " << expected;
        throw std::runtime_error(out.str());
    }
}

template <class F> void expectThrows(F&& f, const std::string& message) {
    ++checks;
    try {
        f();
    } catch (const std::exception&) {
        return;
    }
    throw std::runtime_error("accepted: " + message);
}

void writeText(const fs::path& path, const std::string& text) {
    fs::create_directories(path.parent_path());
    std::ofstream(path, std::ios::binary) << text;
}

// ---- The hand-made figure of madoverse_trick_test.cpp (independent of madoverse-make-island) ---------

MeshData hexahedron(const std::vector<Vec3>& front, const std::vector<Vec3>& back) {
    MeshData m;
    Vec3 inside;
    for (const auto& p : front) inside = inside + p;
    for (const auto& p : back) inside = inside + p;
    inside = inside / 8.0;
    auto tri = [&](Vec3 a, Vec3 b, Vec3 c) {
        if (portal::dot(portal::cross(b - a, c - a), (a + b + c) / 3.0 - inside) < 0) std::swap(b, c);
        for (const Vec3* p : {&a, &b, &c}) {
            m.positions.insert(m.positions.end(), {float(p->x), float(p->y), float(p->z)});
            m.colours.insert(m.colours.end(), {0.5f, 0.45f, 0.4f, 1.0f});
            m.indices.push_back(uint32_t(m.indices.size()));
        }
    };
    auto quad = [&](const Vec3& a, const Vec3& b, const Vec3& c, const Vec3& d) {
        tri(a, b, c);
        tri(a, c, d);
    };
    quad(front[0], front[1], front[2], front[3]);
    quad(back[0], back[1], back[2], back[3]);
    for (int k = 0; k < 4; ++k) quad(front[size_t(k)], front[size_t((k + 1) % 4)], back[size_t((k + 1) % 4)], back[size_t(k)]);
    return m;
}

MeshData cube(const Vec3& c, double half) {
    return hexahedron({c + Vec3{-half, -half, half}, c + Vec3{half, -half, half}, c + Vec3{half, half, half}, c + Vec3{-half, half, half}},
                      {c + Vec3{-half, -half, -half}, c + Vec3{half, -half, -half}, c + Vec3{half, half, -half}, c + Vec3{-half, half, -half}});
}

// Seen from `eye` towards `aim` through surface A of screens-stereo.json: a 3 x 3 grid of rocks in a
// near and a far layer like a checkerboard.
struct HandFigure {
    Vec3 eye{0.30, 0.30, 0.55}, aim{0.0, 0.0, -0.10};
    Vec3 axis, up, right;
    double tanHalf = std::tan(5.0 * kPi / 180);
    std::vector<MeshData> rocks;
    std::vector<std::string> ids;
    TrickFigure figure;

    Vec3 at(double px, double py, double depth) const { return eye + (axis + (right * px + up * py) * tanHalf) * depth; }

    HandFigure(const std::string& id, double nearDepth, double farDepth) {
        axis = portal::normalized(aim - eye);
        up = portal::normalized(Vec3{0, 1, 0} - axis * axis.y);
        right = portal::cross(axis, up);
        const double edges[4] = {-0.7, -0.23, 0.23, 0.7}, gap = 0.02;
        for (int i = 0; i < 3; ++i)
            for (int j = 0; j < 3; ++j) {
                const double x0 = edges[i] + gap, x1 = edges[i + 1] - gap, y0 = edges[j] + gap, y1 = edges[j + 1] - gap;
                const double depth = (i + j) % 2 == 0 ? nearDepth : farDepth;
                std::vector<Vec3> front, back;
                for (const auto& [px, py] : std::vector<std::pair<double, double>>{{x0, y0}, {x1, y0}, {x1, y1}, {x0, y1}}) {
                    front.push_back(at(px, py, depth));
                    back.push_back(at(px, py, depth + 0.012));
                }
                rocks.push_back(hexahedron(front, back));
                ids.push_back(id + "_" + std::to_string(i * 3 + j));
            }
        const double centre = 2 / (1 / nearDepth + 1 / farDepth);
        figure.id = id;
        figure.title = "格子";
        figure.pieces = ids;
        figure.centre = eye + axis * centre;
        figure.viewDirection = -axis;
        figure.distanceMin = centre * 0.85;
        figure.distanceMax = centre * 1.15;
        figure.toleranceDeg = 4;
        figure.up = up;
    }
    std::map<std::string, const MeshData*> nodes() const {
        std::map<std::string, const MeshData*> out;
        for (size_t k = 0; k < rocks.size(); ++k) out[ids[k]] = &rocks[k];
        return out;
    }
};

// ---- Synthetic phone cameras -----------------------------------------------------------------------

CameraIntrinsics iphone(double focal = 1450) {
    CameraIntrinsics k;
    k.width = 1920;
    k.height = 1440;
    k.fx = k.fy = focal;
    k.cx = 960;
    k.cy = 720;
    return k;
}

// A camera at eye looking at target; the top of its sensor image along `up`, then turned by rollDeg
// about the line of sight (and turned sideways by yawDeg about its own up, to aim off the target).
TrickView viewAt(const Vec3& eye, const Vec3& target, const Vec3& up, int64_t timeNs, double rollDeg = 0, double yawDeg = 0) {
    Vec3 forward = portal::normalized(target - eye);
    Vec3 right = portal::normalized(portal::cross(forward, up));
    Vec3 down = portal::cross(forward, right);
    const double a = rollDeg * kPi / 180;
    const Vec3 r2 = right * std::cos(a) + down * std::sin(a), d2 = down * std::cos(a) - right * std::sin(a);
    right = r2;
    down = d2;
    const double y = yawDeg * kPi / 180;
    const Vec3 f2 = forward * std::cos(y) + right * std::sin(y);
    right = right * std::cos(y) - forward * std::sin(y);
    forward = f2;
    TrickView v;
    v.timeNs = timeNs;
    v.motionTimeNs = 1'000'000'000 + timeNs; // a motion time apart from the cycle time
    v.tracking = true;
    v.worldFromCamera.r = {right.x, down.x, forward.x, right.y, down.y, forward.y, right.z, down.z, forward.z};
    v.worldFromCamera.t = eye;
    v.intrinsics = iphone();
    return v;
}

struct Rig {
    HandFigure hand{"grid", 0.73, 1.0};
    double radius = 0;
    double middle() const { return (hand.figure.distanceMin + hand.figure.distanceMax) / 2; }
    Rig() { radius = trickBoundingRadii(TrickGame{1, "free", "soft", {hand.figure}}, hand.nodes()).at("grid"); }
    // The camera in the figure's range: angleDeg off the view direction (towards azimuth), at distance.
    TrickView at(int64_t t, double angleDeg = 0, double distance = 0, double rollDeg = 0, double yawDeg = 0) const {
        const TrickFigure& f = hand.figure;
        const Vec3 eye = f.centre + tiltedDirection(f.viewDirection, f.up, angleDeg, 90) * (distance > 0 ? distance : middle());
        return viewAt(eye, f.centre, f.up, t, rollDeg, yawDeg);
    }
};

std::string conditionsText(const TrickConditions& c) {
    std::ostringstream o;
    o << "direction " << c.direction << " (" << c.angleDeg << " deg), distance " << c.distance << " (" << c.distanceM << " m), roll " << c.roll << " ("
      << c.rollDeg << " deg), aim " << c.aim << " (" << c.aimRatio << "), framing " << c.framing << " (size " << c.sizeRatio << ", fits " << c.fits
      << "), tracking " << c.tracking;
    return o.str();
}

// Runs views through a judge; the clears and every cycle's hint.
struct Run {
    std::vector<TrickClear> clears;
    std::vector<double> hints;
};
Run play(TrickJudge& judge, const std::vector<TrickView>& views) {
    Run r;
    for (const auto& v : views) {
        const TrickCycle c = judge.update(v);
        r.clears.insert(r.clears.end(), c.cleared.begin(), c.cleared.end());
        r.hints.push_back(c.hint);
    }
    return r;
}

// ---- The judge (T63) --------------------------------------------------------------------------------

void conditions(const Rig& rig) {
    const TrickFigure& f = rig.hand.figure;
    const TrickConditions ok = evaluateTrickConditions(f, rig.radius, rig.at(0));
    expect(ok.all(), "every condition holds at the centre of the range: " + conditionsText(ok));
    nearly(ok.angleDeg, 0, 1e-6, "on the view direction");
    nearly(ok.rollDeg, 0, 1e-6, "no roll");
    nearly(ok.aimRatio, 0, 1e-9, "aimed at the centre");
    expect(ok.sizeRatio > f.minSizeRatio && ok.fits, "framed");
    // One condition off at a time, the others still holding.
    struct Off {
        std::string name;
        TrickView view;
        double radius;
        bool TrickConditions::*flag;
    };
    TrickView wide = rig.at(0), tele = rig.at(0), lost = rig.at(0);
    wide.intrinsics = iphone(600);
    tele.intrinsics = iphone(4000);
    lost.tracking = false;
    const double aimYaw = std::atan(0.12 * 1440 / 1450) * 180 / kPi; // the centre 0.12 of the short side off the aim point
    const std::vector<Off> offs{
        {"direction", rig.at(0, 1.5 * f.toleranceDeg), rig.radius, &TrickConditions::direction},
        {"distance (far)", rig.at(0, 0, 1.3 * f.distanceMax), rig.radius, &TrickConditions::distance},
        {"distance (near)", rig.at(0, 0, 0.75 * f.distanceMin), rig.radius, &TrickConditions::distance},
        {"roll", rig.at(0, 0, 0, 40), rig.radius, &TrickConditions::roll},
        {"roll (other way)", rig.at(0, 0, 0, -40), rig.radius, &TrickConditions::roll},
        {"aim", rig.at(0, 0, 0, 0, aimYaw), rig.radius, &TrickConditions::aim},
        {"framing (too small)", wide, rig.radius, &TrickConditions::framing},
        {"framing (does not fit)", tele, rig.radius, &TrickConditions::framing},
        {"tracking", lost, rig.radius, &TrickConditions::tracking},
    };
    for (const auto& o : offs) {
        const TrickConditions c = evaluateTrickConditions(f, o.radius, o.view);
        expect(!(c.*o.flag), o.name + " is off: " + conditionsText(c));
        TrickConditions others = c;
        others.*o.flag = true;
        expect(others.all(), o.name + " is the only condition off: " + conditionsText(c));
    }
    // Inside the tolerances the conditions still hold.
    for (const TrickView& v : {rig.at(0, 0.9 * f.toleranceDeg), rig.at(0, 0, 0.98 * f.distanceMax), rig.at(0, 0, 1.02 * f.distanceMin), rig.at(0, 0, 0, 25),
                               rig.at(0, 0, 0, 0, std::atan(0.06 * 1440 / 1450) * 180 / kPi)}) {
        const TrickConditions c = evaluateTrickConditions(f, rig.radius, v);
        expect(c.all(), "inside the tolerances: " + conditionsText(c));
    }
    // The camera turned 25 degrees clockwise (its x towards its y) shows the figure turned 25 degrees the other way.
    nearly(evaluateTrickConditions(f, rig.radius, rig.at(0, 0, 0, 25)).rollDeg, -25, 1e-6, "the roll is measured in the image");
    nearly(std::abs(evaluateTrickConditions(f, rig.radius, rig.at(0, 0, 0, 0, aimYaw)).aimRatio), 0.12, 1e-6, "the aim is measured over the short side");
    // The figure behind the phone: nothing but direction, distance and tracking can hold.
    const TrickConditions behind = evaluateTrickConditions(f, rig.radius, rig.at(0, 0, 0, 0, 180));
    expect(!behind.aim && !behind.roll && !behind.framing, "the figure behind the phone");
}

void screenRotationAndShownPart(const Rig& rig) {
    const TrickFigure& f = rig.hand.figure;
    // Portrait: the sensor's left edge (-x) towards the figure's up; the phone shows its image turned 90
    // degrees clockwise, so the left edge is the top of its screen.
    const Vec3 eye = f.centre + f.viewDirection * rig.middle();
    const Vec3 forward = portal::normalized(f.centre - eye);
    const Vec3 right = -f.up, down = portal::cross(forward, right);
    TrickView v = viewAt(eye, f.centre, f.up, 0);
    v.worldFromCamera.r = {right.x, down.x, forward.x, right.y, down.y, forward.y, right.z, down.z, forward.z};
    // The phone may be held upright, sideways or upside down (it shows the camera like a window): the roll is
    // against the nearest edge of its screen, so the figure upright in the image holds with every turn of it.
    for (int rotation : {0, 90, 180, 270}) {
        v.displayRotationDeg = rotation;
        const TrickConditions c = evaluateTrickConditions(f, rig.radius, v);
        expect(c.roll && std::abs(c.rollDeg) < 1e-6, "the roll holds held any way round (" + std::to_string(rotation) + "): " + conditionsText(c));
    }
    {
        // Turned 45 degrees: no edge of the screen near the figure's up. Turned 115: 25 off the nearest edge.
        TrickView turned = viewAt(eye, f.centre, f.up, 0);
        const auto rollBy = [&](double deg) {
            const double a = deg * kPi / 180;
            const Vec3 r2 = right * std::cos(a) + down * std::sin(a), d2 = portal::cross(forward, r2);
            turned.worldFromCamera.r = {r2.x, d2.x, forward.x, r2.y, d2.y, forward.y, r2.z, d2.z, forward.z};
            turned.displayRotationDeg = 90;
            return evaluateTrickConditions(f, rig.radius, turned);
        };
        expect(!rollBy(45).roll, "turned 45 degrees: the roll is off: " + conditionsText(rollBy(45)));
        nearly(std::abs(rollBy(115).rollDeg), 25, 1e-6, "turned 115 degrees: 25 off the nearest edge");
    }
    v.displayRotationDeg = 90;
    // Aspect fill on a 9:19.5 screen: 886 of the sensor's 1440 rows, about its middle.
    v.shown = cv::Rect2d(0, (1440 - 886) / 2.0, 1920, 886);
    TrickConditions c = evaluateTrickConditions(f, rig.radius, v);
    expect(c.all(), "the portrait crop still frames the figure: " + conditionsText(c));
    nearly(c.sizeRatio, evaluateTrickConditions(f, rig.radius, rig.at(0)).sizeRatio * 1440 / 886, 1e-9, "the size is over the shown short side");
    v.shown = cv::Rect2d(0, 470, 1920, 500); // too narrow for the figure
    c = evaluateTrickConditions(f, rig.radius, v);
    expect(!c.fits && !c.framing && c.aim, "a narrow crop does not frame it: " + conditionsText(c));
    v.shown = cv::Rect2d(0, 0, 1920, 886); // the crop off the middle: the aim point moves
    c = evaluateTrickConditions(f, rig.radius, v);
    expect(!c.aim, "the aim point is the middle of the shown part: " + conditionsText(c));
}

std::vector<TrickView> holdAt(const Rig& rig, int64_t& t, int frames, double angleDeg = 0) {
    std::vector<TrickView> out;
    for (int i = 0; i < frames; ++i, t += kFrameNs) out.push_back(rig.at(t, angleDeg));
    return out;
}

void hold(const Rig& rig) {
    const TrickFigure& f = rig.hand.figure;
    const TrickGame game{1, "free", "soft", {f}};
    // Approach from 10 degrees off, then stay: cleared at the first cycle 0.5 s after the conditions began.
    {
        TrickJudge judge(game, {{"grid", rig.radius}});
        int64_t t = 5'000'000'000;
        std::vector<TrickView> views = holdAt(rig, t, 20, 10);
        const int64_t start = t;
        auto in = holdAt(rig, t, 60);
        views.insert(views.end(), in.begin(), in.end());
        const Run r = play(judge, views);
        expect(r.clears.size() == 1 && r.clears[0].figureId == "grid", "held: cleared once");
        expect(r.clears[0].timeNs == start + 30 * kFrameNs, "cleared at the first cycle hold_s after the start");
        expect(r.clears[0].motionTimeNs == views[50].motionTimeNs, "the clear carries its cycle's motion time");
        expect(judge.complete() && !judge.inPlay("grid") && judge.holdingSince().empty(), "a cleared figure leaves play");
    }
    // Held for 0.4 s only, then away for longer than the grace: never cleared; again for 0.5 s: cleared.
    {
        TrickJudge judge(game, {{"grid", rig.radius}});
        int64_t t = 0;
        std::vector<TrickView> views = holdAt(rig, t, 24);
        auto away = holdAt(rig, t, 25, 6); // 0.42 s
        views.insert(views.end(), away.begin(), away.end());
        expect(play(judge, views).clears.empty(), "0.4 s is not enough");
        const int64_t again = t;
        const Run r = play(judge, holdAt(rig, t, 40));
        expect(r.clears.size() == 1 && r.clears[0].timeNs == again + 30 * kFrameNs, "the hold starts again on return");
    }
    // Away for a moment (0.17 s, within the grace): the hold goes on and clears at the first cycle back after 0.5 s.
    {
        TrickJudge judge(game, {{"grid", rig.radius}});
        int64_t t = 0;
        std::vector<TrickView> views = holdAt(rig, t, 24);
        auto away = holdAt(rig, t, 10, 6);
        views.insert(views.end(), away.begin(), away.end());
        const int64_t back = t;
        auto more = holdAt(rig, t, 10);
        views.insert(views.end(), more.begin(), more.end());
        const Run r = play(judge, views);
        expect(r.clears.size() == 1 && r.clears[0].timeNs == back, "a moment away does not start the hold again");
    }
    // Any one condition off for a whole second never clears.
    {
        const double aimYaw = std::atan(0.12 * 1440 / 1450) * 180 / kPi;
        struct Case {
            std::string name;
            std::function<TrickView(int64_t)> view;
        };
        const std::vector<Case> cases{
            {"direction", [&](int64_t t) { return rig.at(t, 1.5 * f.toleranceDeg); }},
            {"distance", [&](int64_t t) { return rig.at(t, 0, 1.3 * f.distanceMax); }},
            {"roll", [&](int64_t t) { return rig.at(t, 0, 0, 40); }},
            {"aim", [&](int64_t t) { return rig.at(t, 0, 0, 0, aimYaw); }},
            {"framing", [&](int64_t t) {
                 TrickView v = rig.at(t);
                 v.intrinsics = iphone(600);
                 return v;
             }},
            {"tracking", [&](int64_t t) {
                 TrickView v = rig.at(t);
                 v.tracking = false;
                 return v;
             }},
        };
        for (const auto& c : cases) {
            TrickJudge judge(game, {{"grid", rig.radius}});
            std::vector<TrickView> views;
            for (int i = 0; i < 60; ++i) views.push_back(c.view(i * kFrameNs));
            expect(play(judge, views).clears.empty(), c.name + " off for 1 s: not cleared");
        }
    }
    // The phone's pose stopping for 0.1 s (the Wi-Fi's stops) in the middle of a hold: it goes on; for 0.35 s:
    // the hold starts again.
    for (const int gapFrames : {6, 21}) {
        TrickJudge judge(game, {{"grid", rig.radius}});
        int64_t t = 0;
        std::vector<TrickView> views = holdAt(rig, t, 20);
        for (int i = 0; i < gapFrames; ++i, t += kFrameNs) {
            TrickView gap = rig.at(t);
            gap.tracking = false;
            views.push_back(gap);
        }
        const int64_t restart = t;
        auto more = holdAt(rig, t, 40);
        views.insert(views.end(), more.begin(), more.end());
        const Run r = play(judge, views);
        if (gapFrames == 6)
            expect(r.clears.size() == 1 && r.clears[0].timeNs == 30 * kFrameNs, "a 0.1 s tracking gap does not restart the hold (cleared 0.5 s after it began)");
        else
            expect(r.clears.size() == 1 && r.clears[0].timeNs == restart + 30 * kFrameNs, "a 0.35 s tracking gap restarts the hold");
    }
    // Time going back (a seek in a replay) starts the hold from the earlier time.
    {
        TrickJudge judge(game, {{"grid", rig.radius}});
        int64_t t = 10'000'000'000;
        play(judge, holdAt(rig, t, 20));
        int64_t back = 2'000'000'000;
        const Run r = play(judge, holdAt(rig, back, 40));
        expect(r.clears.size() == 1 && r.clears[0].timeNs == 2'000'000'000 + 30 * kFrameNs, "a seek back restarts the hold");
    }
    // hold_s 0: cleared on the first cycle the conditions hold.
    {
        TrickGame zero = game;
        zero.figures[0].holdS = 0;
        TrickJudge judge(zero, {{"grid", rig.radius}});
        int64_t t = 0;
        const Run r = play(judge, holdAt(rig, t, 1));
        expect(r.clears.size() == 1 && r.clears[0].timeNs == 0, "hold_s 0 clears at once");
    }
}

// The eye log of a replay keeps the cycle's numbers as text (SPEC 17.1): 17 significant digits read back exactly.
std::string viewsText(const std::vector<TrickView>& views) {
    std::ostringstream o;
    o.precision(17);
    for (const auto& v : views) {
        o << v.timeNs << ' ' << v.motionTimeNs << ' ' << v.tracking << ' ' << v.displayRotationDeg;
        for (double x : v.worldFromCamera.r) o << ' ' << x;
        o << ' ' << v.worldFromCamera.t.x << ' ' << v.worldFromCamera.t.y << ' ' << v.worldFromCamera.t.z << ' ' << v.intrinsics.width << ' ' << v.intrinsics.height
          << ' ' << v.intrinsics.fx << ' ' << v.intrinsics.fy << ' ' << v.intrinsics.cx << ' ' << v.intrinsics.cy << '\n';
    }
    return o.str();
}
std::vector<TrickView> readViews(const std::string& text) {
    std::istringstream in(text);
    std::vector<TrickView> out;
    TrickView v;
    while (in >> v.timeNs >> v.motionTimeNs >> v.tracking >> v.displayRotationDeg) {
        for (double& x : v.worldFromCamera.r) in >> x;
        in >> v.worldFromCamera.t.x >> v.worldFromCamera.t.y >> v.worldFromCamera.t.z >> v.intrinsics.width >> v.intrinsics.height >> v.intrinsics.fx >>
            v.intrinsics.fy >> v.intrinsics.cx >> v.intrinsics.cy;
        out.push_back(v);
    }
    return out;
}

void replay(const Rig& rig) {
    const TrickFigure& f = rig.hand.figure;
    TrickFigure second = f;
    second.id = "turned";
    second.viewDirection = tiltedDirection(f.viewDirection, f.up, 20, 90);
    const TrickGame game{1, "free", "soft", {f, second}};
    const std::map<std::string, double> radii{{"grid", rig.radius}, {"turned", rig.radius}};
    // A wandering trajectory: approaches, a near miss, a jitter around the viewpoint, a clear, the second figure.
    std::vector<TrickView> views;
    int64_t t = 3'000'000'000;
    for (int i = 0; i < 240; ++i, t += kFrameNs) {
        const double s = i / 60.0;
        const double angle = std::max(0.0, 12 - 6 * s) + 0.8 * std::sin(7.3 * s);
        TrickView v = rig.at(t, angle, rig.middle() * (1 + 0.05 * std::sin(3.1 * s)), 6 * std::sin(1.7 * s));
        v.tracking = i % 97 != 50;
        views.push_back(v);
    }
    for (int i = 0; i < 60; ++i, t += kFrameNs) {
        const Vec3 eye = second.centre + second.viewDirection * rig.middle();
        views.push_back(viewAt(eye, second.centre, second.up, t));
    }
    TrickJudge live(game, radii);
    const Run recorded = play(live, views);
    expect(recorded.clears.size() == 2, "the trajectory clears both figures");
    const std::vector<TrickView> back = readViews(viewsText(views));
    expect(back.size() == views.size(), "every cycle read back");
    TrickJudge replayed(game, radii);
    const Run again = play(replayed, back);
    expect(again.clears.size() == recorded.clears.size(), "the replay clears as many figures");
    for (size_t i = 0; i < again.clears.size(); ++i)
        expect(again.clears[i].figureId == recorded.clears[i].figureId && again.clears[i].timeNs == recorded.clears[i].timeNs &&
                   again.clears[i].motionTimeNs == recorded.clears[i].motionTimeNs,
               "the replay clears " + recorded.clears[i].figureId + " at the same time");
    expect(again.hints == recorded.hints, "the replay gives the same hint every cycle");
}

void hintAndOrder(const Rig& rig) {
    const TrickFigure& f = rig.hand.figure;
    for (const auto& [angle, expected] : std::vector<std::pair<double, double>>{{0, 1}, {4, 1}, {8, 2.0 / 3}, {12, 1.0 / 3}, {16, 0}, {25, 0}})
        nearly(trickHintStrength(f, rig.at(0, angle)), expected, 1e-6, "hint at " + std::to_string(angle) + " degrees");
    expect(trickHintStrength(f, rig.at(0, 6)) > trickHintStrength(f, rig.at(0, 10)), "nearer is stronger");
    TrickView lost = rig.at(0, 2);
    lost.tracking = false;
    expect(trickHintStrength(f, lost) == 0, "no hint without tracking");
    {
        TrickJudge soft(TrickGame{1, "free", "soft", {f}}, {{"grid", rig.radius}});
        const TrickCycle c = soft.update(rig.at(0, 8));
        expect(c.hintFigure == "grid" && std::abs(c.hint - 2.0 / 3) < 1e-6, "the judge reports the hint");
        TrickJudge none(TrickGame{1, "free", "none", {f}}, {{"grid", rig.radius}});
        expect(none.update(rig.at(0, 8)).hint == 0, "hint none: no hint");
    }
    const auto glows = trickHintGlows(f, 1.0);
    expect(glows.size() == f.pieces.size() && glows[0].source == "hint", "the hint lights every piece");
    expect(glows[0].add[0] > 0 && glows[0].add[0] <= kTrickHintGlow + 1e-6 && glows[0].add[2] < glows[0].add[0], "a faint pale gold");
    expect(trickHintGlows(f, 0.0).empty(), "no light without a hint");

    TrickFigure second = f;
    second.id = "turned";
    second.viewDirection = tiltedDirection(f.viewDirection, f.up, 20, 90);
    const std::map<std::string, double> radii{{"grid", rig.radius}, {"turned", rig.radius}};
    auto secondView = [&](int64_t t) { return viewAt(second.centre + second.viewDirection * rig.middle(), second.centre, second.up, t); };
    // sequential: the second figure is not judged until the first is found.
    {
        TrickJudge judge(TrickGame{1, "sequential", "soft", {f, second}}, radii);
        expect(judge.inPlay("grid") && !judge.inPlay("turned"), "sequential: the first figure only");
        std::vector<TrickView> views;
        for (int i = 0; i < 60; ++i) views.push_back(secondView(i * kFrameNs));
        const Run r = play(judge, views);
        expect(r.clears.empty(), "sequential: the second figure's view does nothing first");
        expect(std::all_of(r.hints.begin(), r.hints.end(), [](double h) { return h == 0; }), "sequential: no hint for a figure not in play");
        int64_t t = 2'000'000'000;
        expect(play(judge, holdAt(rig, t, 31)).clears.size() == 1, "sequential: the first figure");
        expect(judge.inPlay("turned"), "then the second is in play");
        views.clear();
        for (int i = 0; i < 31; ++i) views.push_back(secondView(t + i * kFrameNs));
        const Run r2 = play(judge, views);
        expect(r2.clears.size() == 1 && r2.clears[0].figureId == "turned" && judge.complete(), "sequential: the second figure after it");
    }
    // free: any order.
    {
        TrickJudge judge(TrickGame{1, "free", "soft", {f, second}}, radii);
        std::vector<TrickView> views;
        for (int i = 0; i < 31; ++i) views.push_back(secondView(i * kFrameNs));
        const Run r = play(judge, views);
        expect(r.clears.size() == 1 && r.clears[0].figureId == "turned" && judge.inPlay("grid"), "free: the second figure first");
        judge.reset();
        expect(judge.cleared().empty() && judge.inPlay("turned"), "reset: play again");
    }
    // Starting from the progress: found figures are out of play; unknown ids are forgotten.
    {
        TrickJudge judge(TrickGame{1, "free", "soft", {f, second}}, radii, {"grid", "old_figure"});
        expect(!judge.inPlay("grid") && judge.inPlay("turned") && judge.cleared().size() == 1, "found figures stay found");
        const TrickCycle c = judge.update(rig.at(0));
        const Json status = Json::parse(trickGameJson(judge, c));
        expect(status.find("found")->numberText() == "1" && status.find("total")->numberText() == "2" && !status.find("complete")->boolean(),
               "experience.game: found and total");
        expect(status.find("figures")->items().size() == 2 && status.find("figures")->items()[0].find("found")->boolean(), "experience.game: figures");
        expect(status.find("holding")->isNull() && status.find("hint")->isObject(), "experience.game: hint and holding");
    }
    // The cues of a clear.
    {
        TrickFigure g = f;
        g.effectMotionIds = {"grid_glow"};
        g.effectSoundIds = {"chime"};
        const TrickCues cues = trickClearCues(g, TrickClear{"grid", 7, 123'456'789});
        expect(cues.motion == std::vector<EffectCue>{{"grid_glow", 123'456'789}} && cues.sound == std::vector<EffectCue>{{"chime", 123'456'789}},
               "a clear starts its effects at its motion time");
    }
}

void progress(const fs::path& dir) {
    const std::string path = (dir / "state" / "madoverse" / "trick-progress.json").string();
    {
        TrickProgressStore store(path);
        expect(store.found("stereo_island", 1).empty(), "nothing found at first");
        store.markFound("stereo_island", 1, "drop");
        store.markFound("stereo_island", 1, "star");
        store.markFound("stereo_island", 2, "key");
        store.markFound("other", 1, "drop");
    }
    {
        TrickProgressStore store(path);
        expect(store.found("stereo_island", 1) == std::set<std::string>{"drop", "star"}, "found figures are kept (pack and version)");
        expect(store.found("stereo_island", 2) == std::set<std::string>{"key"} && store.found("other", 1).size() == 1, "versions and packs apart");
        store.reset("stereo_island", 1);
    }
    {
        TrickProgressStore store(path);
        expect(store.found("stereo_island", 1).empty() && store.found("stereo_island", 2).size() == 1, "reset forgets one version only");
    }
    for (const std::string& broken : {std::string("{"), std::string(R"({"schema_version":2,"packs":{}})"), std::string(R"({"schema_version":1,"packs":{"a":{"x":{"found":[]}}}})"),
                                      std::string(R"({"schema_version":1,"packs":{"a":{"1":{"found":["a b"]}}}})"), std::string(R"({"schema_version":1,"packs":{},"x":1})")}) {
        const std::string p = (dir / "broken.json").string();
        writeText(p, broken);
        expectThrows([&] { TrickProgressStore s(p); }, "a malformed progress file: " + broken);
    }
    setenv("XDG_STATE_HOME", (dir / "xdg").c_str(), 1);
    expect(defaultTrickProgressPath() == (dir / "xdg" / "madoverse" / "trick-progress.json").string(), "the progress file beside window-state.json");
}

// ---- Cues of motion.json and sound.json --------------------------------------------------------------

const char* kMotion = R"({"schema_version":1,"effects":[
 {"id":"grid_glow","type":"glow","nodes":["grid_0","grid_4"],"colour":[1.0,0.8,0.4],"strength":0.8,"cue":{"duration_s":3,"fade_in_s":0.2,"fade_out_s":1}},
 {"id":"tree_glow","type":"glow","nodes":["grid_8"],"strength":0.1,"pulse_hz":0.5},
 {"id":"plain","type":"light_drift"}]})";

void motionCues() {
    const MotionSpec m = parseMotion(kMotion);
    const MotionEffect* g = m.find("grid_glow");
    expect(g && g->type == MotionType::glow && g->cue && g->nodes.size() == 2 && std::string(toString(g->type)) == "glow", "a glow with a cue is read");
    nearly(g->cue->durationS, 3, 0, "cue duration");
    expect(m.find("tree_glow") && !m.find("tree_glow")->cue, "a glow without a cue is steady");
    const std::string head = R"({"schema_version":1,"effects":[)";
    for (const auto& [text, why] : std::vector<std::pair<std::string, std::string>>{
             {R"({"id":"w","type":"water_ripple","node":"far","mask":"m.png","cue":{"duration_s":1}})", "a cue on another type"},
             {R"({"id":"g","type":"glow","nodes":[]})", "a glow without nodes"},
             {R"({"id":"g","type":"glow","nodes":["a","a"]})", "a node twice"},
             {R"({"id":"g","type":"glow","nodes":["a"],"colour":[1.2,0,0]})", "a colour above 1"},
             {R"({"id":"g","type":"glow","nodes":["a"],"cue":{"duration_s":1,"fade_in_s":0.6,"fade_out_s":0.6}})", "fades longer than the cue"},
             {R"({"id":"g","type":"glow","nodes":["a"],"cue":{}})", "a cue without its duration"},
             {R"({"id":"g","type":"glow","nodes":["a"],"cue":{"duration_s":1,"loop":true}})", "an unknown key in the cue"},
             {R"({"id":"g","type":"glow","node":"a"})", "node instead of nodes"}})
        expectThrows([&, &text = text] { parseMotion(head + text + "]}"); }, why);

    const auto lin = [](double c) { return c <= 0.04045 ? c / 12.92 : std::pow((c + 0.055) / 1.055, 2.4); };
    const Vec3 origin{0, 0, 0};
    const std::vector<EffectCue> cues{{"grid_glow", 2'000'000'000}};
    auto glowAt = [&](int64_t t, const std::vector<EffectCue>* c) { return evaluateMotion(m, t, origin, "", false, c).glowOf("grid_0"); };
    expect(glowAt(2'500'000'000, nullptr)[0] == 0, "no cue: a cued glow does nothing");
    expect(glowAt(1'999'999'999, &cues)[0] == 0, "before its cue: nothing");
    nearly(glowAt(3'000'000'000, &cues)[0], 0.8 * lin(1.0), 1e-6, "held at its strength");
    nearly(glowAt(3'000'000'000, &cues)[2], 0.8 * lin(0.4), 1e-6, "in its colour");
    expect(glowAt(2'100'000'000, &cues)[0] > 0 && glowAt(2'100'000'000, &cues)[0] < glowAt(2'200'000'000, &cues)[0], "fades in");
    expect(glowAt(4'700'000'000, &cues)[0] > glowAt(4'900'000'000, &cues)[0], "fades out");
    expect(glowAt(5'000'000'000, &cues)[0] == 0, "over after duration_s");
    expect(evaluateMotion(m, 3'000'000'000, origin, "", false, &cues).glowOf("grid_4") == glowAt(3'000'000'000, &cues), "every node of the glow alike");
    // A pure function: the same time and cues give the same frame, whatever was evaluated before and in
    // whatever order the cues are listed; a later cue restarts it; a cue after the time is not yet started.
    const std::vector<EffectCue> two{{"grid_glow", 9'000'000'000}, {"grid_glow", 2'000'000'000}, {"other", 1}};
    for (int64_t t : {2'600'000'000LL, 3'300'000'000LL, 9'400'000'000LL}) {
        const auto a = evaluateMotion(m, t, origin, "", false, &two).glowOf("grid_0");
        evaluateMotion(m, t + 777, origin, "", false, &cues);
        const auto b = evaluateMotion(m, t, origin, "", false, &two).glowOf("grid_0");
        expect(a == b, "the same time and cues give the same light");
    }
    expect(evaluateMotion(m, 3'300'000'000, origin, "", false, &two).glowOf("grid_0") == glowAt(3'300'000'000, &cues), "a later cue is not started yet");
    expect(evaluateMotion(m, 9'400'000'000, origin, "", false, &two).glowOf("grid_0") == glowAt(2'400'000'000, &cues), "a later cue restarts the glow");
    // The steady glow pulses from its top at time 0, between 0.75 and 1 of its strength.
    nearly(evaluateMotion(m, 0, origin).glowOf("grid_8")[0], 0.1, 1e-6, "steady glow at its top");
    nearly(evaluateMotion(m, 1'000'000'000, origin).glowOf("grid_8")[0], 0.075, 1e-6, "half a period later at 0.75");
    nearly(cueEnvelope(CueTiming{2, 0.5, 0.5}, 1.0), 1, 1e-12, "the envelope holds");
    nearly(cueEnvelope(CueTiming{2, 0.5, 0.5}, 0.25), 0.5, 1e-12, "half way through the fade in");
    expect(cueEnvelope(CueTiming{2, 0.5, 0.5}, -0.1) == 0 && cueEnvelope(CueTiming{2, 0.5, 0.5}, 2) == 0, "nothing outside the cue");
    const EffectCue* latest = latestCue(two, "grid_glow", 9'500'000'000);
    expect(latest && latest->startNs == 9'000'000'000 && !latestCue(two, "grid_glow", 1), "latestCue");
}

std::shared_ptr<const AudioClip> tone(double seconds, double hz) {
    auto c = std::make_shared<AudioClip>();
    const int n = int(seconds * 48000);
    for (int i = 0; i < n; ++i) {
        const float v = float(0.5 * std::sin(2 * kPi * hz * i / 48000.0));
        c->samples.push_back(v);
        c->samples.push_back(v);
    }
    return c;
}

void soundCues() {
    const SoundSpec spec = parseSound(R"({"schema_version":1,"seed":7,"cues":[
      {"id":"chime","asset_ids":["chime_a","chime_b"],"azimuth_deg":20,"gain_db":-6,"delay_s":0.1},
      {"id":"off","asset_ids":["chime_a"],"enabled":false}]})");
    expect(spec.cues.size() == 2 && spec.cue("chime") && spec.cue("chime")->delayS == 0.1 && !spec.cue("off")->enabled, "cue sounds are read");
    for (const auto& [text, why] : std::vector<std::pair<std::string, std::string>>{
             {R"({"schema_version":1,"cues":[{"id":"c","asset_ids":["a"],"interval_s":[1,2]}]})", "a schedule on a cue sound"},
             {R"({"schema_version":1,"cues":[{"id":"c","asset_ids":[]}]})", "no asset"},
             {R"({"schema_version":1,"cues":[{"id":"c","asset_ids":["a"],"delay_s":11}]})", "a delay above 10 s"},
             {R"({"schema_version":1,"point_sources":[{"id":"c","asset_ids":["a"],"azimuth_deg":0}],"cues":[{"id":"c","asset_ids":["a"]}]})", "an id twice"}})
        expectThrows([&text = text] { parseSound(text); }, why);

    const std::map<std::string, std::shared_ptr<const AudioClip>> clips{{"chime_a", tone(0.5, 880)}, {"chime_b", tone(0.4, 1320)}};
    SoundScene scene(spec, clips, nullptr, {0, 0, 0}, SoundView{});
    const uint32_t frames = 48000 * 4;
    std::vector<float> silent(size_t(frames) * 2), cued(size_t(frames) * 2), blocks(size_t(frames) * 2);
    scene.render(0, 1, frames, silent.data());
    expect(std::all_of(silent.begin(), silent.end(), [](float v) { return v == 0; }), "no cue: silence");
    scene.setCues({{"chime", 2'000'000'000}, {"off", 1'000'000'000}, {"unknown", 1'500'000'000}});
    scene.render(0, 1, frames, cued.data());
    size_t first = cued.size();
    for (size_t i = 0; i < cued.size(); ++i)
        if (cued[i] != 0) {
            first = i / 2;
            break;
        }
    expect(first >= size_t(2.1 * 48000) && first <= size_t(2.1 * 48000) + 2, "the chime starts delay_s after its cue: frame " + std::to_string(first));
    // The same samples however the time is cut into blocks (the audio callback's sizes vary).
    for (uint32_t at = 0; at < frames;) {
        const uint32_t n = std::min<uint32_t>(frames - at, 997 + (at / 997) % 211);
        scene.render(double(at), 1, n, blocks.data() + size_t(at) * 2);
        at += n;
    }
    expect(blocks == cued, "the same cue sound in any blocks");
    const auto events = scene.events(0, 10);
    expect(events.size() == 1 && events[0].sourceId == "chime" && std::abs(events[0].startS - 2.1) < 1e-12, "one event at the cue plus its delay");
    expect(events[0].assetId == scene.events(0, 10)[0].assetId, "the asset is chosen by the seed, the id and the cue");
    // Panned like a point source: 20 degrees right is louder on the right.
    double left = 0, right = 0;
    for (size_t i = 0; i < cued.size(); i += 2) left += std::abs(cued[i]), right += std::abs(cued[i + 1]);
    expect(right > left * 1.2, "panned to its azimuth");
    // A second cue plays it again; a fresh scene with the same cues renders the same samples.
    scene.setCues({{"chime", 2'000'000'000}, {"chime", 3'000'000'000}});
    expect(scene.events(0, 10).size() == 2 && scene.cues().size() == 2, "each cue plays once");
    SoundScene other(spec, clips, nullptr, {0, 0, 0}, SoundView{});
    other.setCues({{"chime", 2'000'000'000}, {"off", 1'000'000'000}, {"unknown", 1'500'000'000}});
    std::vector<float> fresh(size_t(frames) * 2);
    other.render(0, 1, frames, fresh.data());
    expect(fresh == cued, "the same cues give the same sound (a replay)");
}

// ---- The pack check -------------------------------------------------------------------------------------

struct PackDir {
    fs::path dir;
    Vec3 offset;   // T_W_S translation: the pack's S is W minus this
};

// Writes a stereo pack of the hand figure (plus extra nodes) with T_W_S a translation by offset.
PackDir writePack(const fs::path& dir, const std::vector<TrickFigure>& figures, const std::map<std::string, MeshData>& meshes, const Vec3& offset,
                  const std::string& motion = kMotion, const std::string& sound = R"({"schema_version":1,"cues":[{"id":"chime","asset_ids":["chime"]}]})") {
    fs::remove_all(dir);
    fs::create_directories(dir / "meshes");
    std::ostringstream m;
    m << R"({"schema_version":4,"id":"trick_lab","version":1,"title":"trick lab","representation":"world_scene","depth_level":"D3","origin":"authored",)"
      << R"("world_units":"meters","experience":{"mode":"stereo","game_file":"trick.json"},"turn_with_lid":false,)"
      << "\"T_W_S\":[[1,0,0," << offset.x << "],[0,1,0," << offset.y << "],[0,0,1," << offset.z << "],[0,0,0,1]],"
      << R"("supported_eye_volume":{"min_m":[-0.45,-0.15,-0.6],"max_m":[0.85,0.75,0.85]},"assets":[],"nodes":[)";
    bool first = true;
    for (const auto& [id, mesh] : meshes) {
        MeshData s = mesh;
        for (size_t i = 0; i + 2 < s.positions.size(); i += 3) {
            s.positions[i] -= float(offset.x);
            s.positions[i + 1] -= float(offset.y);
            s.positions[i + 2] -= float(offset.z);
        }
        writeGlb((dir / "meshes" / (id + ".glb")).string(), s, {0, 0, 0});
        m << (first ? "" : ",") << "{\"id\":\"" << id << "\",\"geometry\":\"mesh\",\"mesh\":\"meshes/" << id << ".glb\"}";
        first = false;
    }
    m << R"(],"motion_file":"motion.json","sound_file":"sound.json"})";
    writeText(dir / "manifest.json", m.str());
    TrickGame game;
    for (TrickFigure f : figures) {
        f.centre = f.centre - offset;
        game.figures.push_back(f);
    }
    writeText(dir / "trick.json", trickJson(game));
    writeText(dir / "motion.json", motion);
    writeText(dir / "sound.json", sound);
    return {dir, offset};
}

bool hasError(const TrickPackCheck& c, const std::string& text) {
    for (const auto& i : c.issues)
        if (i.severity == "error" && i.message.find(text) != std::string::npos) return true;
    return false;
}
std::string issuesText(const TrickPackCheck& c) {
    std::string out;
    for (const auto& i : c.issues) out += i.severity + " " + i.where + ": " + i.message + "; ";
    return out;
}

void packCheck(const fs::path& dir) {
    const Screens screens = loadScreens(root + "/config/sample/madoverse/screens-stereo.json");
    const HandFigure grid("grid", 0.73, 1.0);
    std::map<std::string, MeshData> meshes;
    for (size_t k = 0; k < grid.rocks.size(); ++k) meshes[grid.ids[k]] = grid.rocks[k];
    TrickFigure good = grid.figure;
    good.effectMotionIds = {"grid_glow"};
    good.effectSoundIds = {"chime"};
    const Vec3 offset{0.05, -0.02, 0.03};

    // A good pack passes, read through T_W_S (S is W minus the offset).
    {
        const PackDir p = writePack(dir / "good", {good}, meshes, offset);
        const PackManifest pack = loadPackManifest(p.dir.string());
        const TrickPackCheck c = checkTrickPack(pack, &screens);
        expect(c.hasGame && c.geometryChecked && c.ok() && c.figures.size() == 1 && c.figures[0].pass(), "the good pack passes: " + issuesText(c));
        expect(c.figures[0].surface == "A", "seen through surface A");
        const TrickPack tp = loadTrickPack(pack);
        nearly(portal::length(tp.game.figures[0].centre - grid.figure.centre), 0, 1e-9, "trick.json's centre turned into W");
        nearly(tp.boundingRadii.at("grid"), Rig().radius, 1e-6, "the bounding radius from the GLBs in W");
        expect(tp.meshes.size() == meshes.size(), "every mesh node in W");
        const Json report = Json::parse(trickPackCheckJson(c));
        expect(report.find("pass")->boolean() && report.find("geometry")->string() == "checked" && report.find("figures")->items().size() == 1,
               "the game object of --validate-pack");
        const TrickPackCheck noScreens = checkTrickPack(pack, nullptr);
        expect(noScreens.ok() && !noScreens.geometryChecked && !noScreens.issues.empty(), "without screens the geometry is not_run (a warning)");
    }
    // A pack without a game: nothing to check.
    {
        PackManifest window;
        expect(!checkTrickPack(window, &screens).hasGame, "a window pack has no game");
    }
    // Each fault fails the check.
    {
        TrickFigure f = good;
        f.pieces.push_back("missing_rock");
        const TrickPackCheck c = checkTrickPack(loadPackManifest(writePack(dir / "missing", {f}, meshes, offset).dir.string()), &screens);
        expect(!c.ok() && hasError(c, "(a) piece missing_rock"), "(a) a piece that is not a node fails: " + issuesText(c));
    }
    {
        Screens narrow = screens;
        narrow.observationVolume.min.z = 0.6;
        const TrickPackCheck c = checkTrickPack(loadPackManifest((dir / "good").string()), &narrow);
        expect(!c.ok() && hasError(c, "(c)"), "(c) a viewpoint the phone cannot reach fails: " + issuesText(c));
    }
    {
        std::map<std::string, MeshData> more = meshes;
        more["side_rock"] = cube({0.12, 0.0, -0.25}, 0.006);
        TrickFigure f = good;
        f.pieces.push_back("side_rock");
        const TrickPackCheck c = checkTrickPack(loadPackManifest(writePack(dir / "seam", {f}, more, offset).dir.string()), &screens);
        expect(!c.ok() && hasError(c, "(b)"), "(b) a figure cut by the box's edge fails: " + issuesText(c));
    }
    {
        const HandFigure flat("flat", 0.85, 0.85);
        std::map<std::string, MeshData> flatMeshes;
        for (size_t k = 0; k < flat.rocks.size(); ++k) flatMeshes[flat.ids[k]] = flat.rocks[k];
        const TrickPackCheck c = checkTrickPack(loadPackManifest(writePack(dir / "flat", {flat.figure}, flatMeshes, offset).dir.string()), &screens);
        expect(!c.ok() && hasError(c, "(d)"), "(d) a figure that forms off its viewpoint fails: " + issuesText(c));
    }
    {
        TrickFigure twin = good;
        twin.id = "twin";
        const TrickPackCheck c = checkTrickPack(loadPackManifest(writePack(dir / "twin", {good, twin}, meshes, offset).dir.string()), &screens);
        expect(!c.ok() && hasError(c, "(e)"), "(e) overlapping ranges fail: " + issuesText(c));
    }
    // Effects a clear cannot start.
    {
        TrickFigure f = good;
        f.effectMotionIds = {"tree_glow"}; // a glow without a cue
        TrickPackCheck c = checkTrickPack(loadPackManifest(writePack(dir / "uncued", {f}, meshes, offset).dir.string()), &screens);
        expect(!c.ok() && hasError(c, "must be a glow with a cue"), "a motion effect without a cue fails: " + issuesText(c));
        f.effectMotionIds = {"nothing"};
        c = checkTrickPack(loadPackManifest(writePack(dir / "unknown_motion", {f}, meshes, offset).dir.string()), &screens);
        expect(!c.ok() && hasError(c, "is not an effect of motion.json"), "an unknown motion id fails");
        f = good;
        f.effectSoundIds = {"bell"};
        c = checkTrickPack(loadPackManifest(writePack(dir / "unknown_sound", {f}, meshes, offset).dir.string()), &screens);
        expect(!c.ok() && hasError(c, "is not a cue of sound.json"), "an unknown sound id fails");
    }
    // A broken trick.json.
    {
        writePack(dir / "broken", {good}, meshes, offset);
        writeText(dir / "broken" / "trick.json", R"({"schema_version":1,"figures":[]})");
        const TrickPackCheck c = checkTrickPack(loadPackManifest((dir / "broken").string()), &screens);
        expect(!c.ok() && c.hasGame && !c.geometryChecked, "a broken trick.json fails");
    }
}

} // namespace

// The island changes (2026-10-26): a hidden figure waits for the others; what clears reveal and
// conceal, and the hidden figure's pieces, scale as functions of the clear times only.
void islandChanges() {
    TrickGame game;
    auto figure = [](const std::string& id, std::vector<std::string> pieces) {
        TrickFigure f;
        f.id = id;
        f.pieces = std::move(pieces);
        f.centre = {0, 0, -0.1};
        f.viewDirection = {0, 0, 1};
        f.distanceMin = 0.3, f.distanceMax = 0.5;
        return f;
    };
    game.figures = {figure("a", {"a_1"}), figure("b", {"b_1"}), figure("h", {"h_1", "h_2"})};
    game.figures[0].effectReveal = {"water"};
    game.figures[1].effectReveal = {"flowers"};
    game.figures[1].effectConceal = {"rubble"};
    game.figures[2].after = {"a", "b"};
    const std::map<std::string, double> radii{{"a", 0.05}, {"b", 0.05}, {"h", 0.05}};
    {
        const TrickJudge start(game, radii);
        expect(start.inPlay("a") && start.inPlay("b"), "the open figures are in play from the start");
        expect(!start.available("h") && !start.inPlay("h"), "the hidden figure waits");
        expect(trickGameJson(start, {}).find("\"id\":\"h\",\"title\":\"\",\"found\":false,\"in_play\":false,\"hidden\":true") != std::string::npos,
               "the game says the figure is hidden");
        const TrickJudge half(game, radii, {"a"});
        expect(!half.inPlay("h"), "one of two found: still hidden");
        const TrickJudge both(game, radii, {"a", "b"});
        expect(both.available("h") && both.inPlay("h"), "both found: the hidden figure comes out");
        expect(!both.complete(), "not complete before the hidden figure");
    }
    const int64_t s = 1'000'000'000;
    auto at = [&](const std::map<std::string, int64_t>& cleared, int64_t t) { return trickNodeScales(game, cleared, t); };
    {
        const auto none = at({}, 50 * s);
        expect(none.at("water") == 0 && none.at("flowers") == 0, "revealed nodes are hidden before their clear");
        expect(none.at("rubble") == 1, "a concealed node is there before its clear");
        expect(none.at("h_1") == 0 && none.at("h_2") == 0, "the hidden figure's pieces are hidden");
        expect(!none.count("a_1"), "an open figure's pieces are left alone");
    }
    {
        const std::map<std::string, int64_t> cleared{{"a", 10 * s}};
        expect(at(cleared, 10 * s).at("water") == 0, "the reveal starts at the clear");
        const double middle = at(cleared, 10 * s + int64_t(0.5 * kTrickRevealS * 1e9)).at("water");
        expect(middle > 0.3 && middle < 1.05, "half way it has grown");
        double top = 0;
        for (int k = 0; k <= 100; ++k) top = std::max(top, at(cleared, 10 * s + int64_t(k * 0.01 * kTrickRevealS * 1e9)).at("water"));
        expect(top > 1.0 && top < 1.15, "a small overshoot (a pop)");
        expect(at(cleared, 10 * s + int64_t(kTrickRevealS * 1e9) + 1).at("water") == 1, "grown after kTrickRevealS");
        expect(at(cleared, 20 * s).at("h_1") == 0, "the hidden figure still waits for b");
    }
    {
        const std::map<std::string, int64_t> cleared{{"a", 10 * s}, {"b", 12 * s}};
        const double mid = at(cleared, 12 * s + int64_t(0.5 * kTrickConcealS * 1e9)).at("rubble");
        expect(mid > 0 && mid < 1, "the concealed node shrinks");
        expect(at(cleared, 12 * s + int64_t(kTrickConcealS * 1e9) + 1).at("rubble") == 0, "and is gone after kTrickConcealS");
        expect(at(cleared, 12 * s).at("h_1") == 0 && at(cleared, 12 * s + int64_t(kTrickRevealS * 1e9) + 1).at("h_1") == 1,
               "the hidden figure grows in from the last clear it waits for");
        expect(at(cleared, 11 * s).at("h_2") == 0, "not at the first");
    }
    {
        const std::map<std::string, int64_t> before{{"a", kTrickFoundBefore}, {"b", kTrickFoundBefore}};
        const auto now = at(before, 3 * s);
        expect(now.at("water") == 1 && now.at("flowers") == 1 && now.at("rubble") == 0 && now.at("h_1") == 1,
               "figures found before this play: their changes are complete at once");
    }
    expect(at({{"a", 10 * s}}, 10 * s + 700'000'000) == at({{"a", 10 * s}}, 10 * s + 700'000'000), "a pure function of the clear times");
}

// The light arrow (clear: shoot; the user's "射抜く", 2026-10-26): holding does not clear, a shot while the
// figure forms hits it and clears it when the arrow arrives, a shot off it misses; the arrow's light.
void shooting(const Rig& rig) {
    TrickGame game{1, "free", "soft", {rig.hand.figure}};
    game.clear = "shoot";
    const std::map<std::string, double> radii{{"grid", rig.radius}};
    const int64_t flight = int64_t(std::llround(kTrickArrowS * 1e9));
    {
        TrickJudge judge(game, radii);
        int64_t t = 2'000'000'000;
        expect(play(judge, holdAt(rig, t, 90)).clears.empty(), "with clear shoot, 1.5 s in the sight does not clear");
        const TrickView v = rig.at(t);
        const TrickCycle c = judge.update(v);
        expect(c.holding == "grid" && c.cleared.empty(), "the figure a shot would hit is reported as holding");
        const TrickShotResult off = judge.shoot(rig.at(t, 12));
        expect(off.judged && off.figureId.empty() && judge.cleared().empty(), "a shot 12 degrees off misses");
        const TrickShotResult hit = judge.shoot(v);
        expect(hit.judged && hit.figureId == "grid", "a shot while the figure forms hits it");
        expect(hit.clear.figureId == "grid" && hit.clear.timeNs == v.timeNs + flight && hit.clear.motionTimeNs == v.motionTimeNs + flight,
               "it clears when the arrow arrives (kTrickArrowS later, render and motion time)");
        expect(judge.complete() && judge.holdingSince().empty(), "the figure is found at once");
        expect(judge.shoot(v).figureId.empty(), "a found figure is not hit twice");
        expect(trickGameJson(judge, {}).find("\"clear\":\"shoot\"") != std::string::npos, "the game says how it clears");
    }
    {
        TrickJudge judge(game, radii);
        TrickView v = rig.at(0);
        v.tracking = false;
        expect(judge.shoot(v).figureId.empty(), "without tracking a shot misses");
        TrickJudge holding(TrickGame{1, "free", "soft", {rig.hand.figure}}, radii);
        expect(!holding.shoot(rig.at(0)).judged && holding.cleared().empty(), "with clear hold a shot is not judged");
    }
    {
        // A hidden figure (after) cannot be hit before the figures it waits for.
        TrickGame two = game;
        TrickFigure late = rig.hand.figure;
        late.id = "late";
        late.after = {"grid"};
        two.figures.push_back(late);
        TrickJudge judge(two, {{"grid", rig.radius}, {"late", rig.radius}});
        expect(judge.shoot(rig.at(0)).figureId == "grid", "the open figure first");
        expect(judge.shoot(rig.at(kFrameNs)).figureId == "late", "then the hidden one, now out");
    }
    // The arrow's light: from where it is first seen to where it stops, then a burst, then nothing.
    {
        const int64_t s0 = 10'000'000'000;
        TrickShot s;
        s.figureId = "grid";
        s.motionTimeNs = s0;
        s.eyeW = {0.1, 0.1, 0.5};
        s.fromW = {0.0, -0.02, -0.01};
        s.toW = {0.0, 0.0, -0.12};
        s.stops = s.visible = true;
        auto head = [&](int64_t t) { return trickArrowParticles(s, t).front().positionW; };
        expect(trickArrowParticles(s, s0 - 1).empty(), "nothing before the shot");
        expect(portal::length(head(s0) - s.fromW) < 1e-9, "the head starts where the arrow is first seen");
        const Vec3 mid = head(s0 + flight / 2);
        const double along = portal::dot(mid - s.fromW, s.toW - s.fromW) / portal::dot(s.toW - s.fromW, s.toW - s.fromW);
        expect(along > 0.6 && along < 1, "fast at first: past half way at half the flight");
        expect(portal::length(head(s0 + flight) - s.toW) < 1e-9, "at the target when it arrives");
        const auto burst = trickArrowParticles(s, s0 + flight + 100'000'000);
        expect(burst.size() > 10, "a hit bursts");
        bool near = true, facing = true;
        for (const auto& q : burst) {
            near = near && portal::length(q.positionW - s.toW) < 0.035;
            facing = facing && q.faceW && portal::length(*q.faceW - s.eyeW) < 1e-12;
            expect(q.colour[0] >= 0.2f && q.colour[3] > 0 && q.colour[3] <= 1, "a light, not a bird");
        }
        expect(near && facing, "around where it stopped, facing the phone");
        const int64_t over = s0 + flight + int64_t(kTrickBurstS * 1e9) + 1'000'000;
        expect(trickArrowParticles(s, over).empty() && trickShotOver(s, over), "over after the burst");
        expect(!trickShotOver(s, s0 + flight), "not over while it bursts");
        TrickShot missed = s;
        missed.figureId.clear();
        missed.stops = false;
        expect(trickArrowParticles(missed, s0 + flight + 1).empty(), "a miss into the air fades out without a burst");
        TrickShot unseen = s;
        unseen.visible = false;
        expect(trickArrowParticles(unseen, s0 + flight / 2).empty(), "an arrow through no screen is not drawn");
        const auto a = trickArrowParticles(s, s0 + 123'456'789), b = trickArrowParticles(s, s0 + 123'456'789);
        bool same = a.size() == b.size();
        for (size_t i = 0; same && i < a.size(); ++i) same = portal::length(a[i].positionW - b[i].positionW) == 0 && a[i].colour == b[i].colour;
        expect(same, "a function of the shot and the time alone");
    }
    // The aim of a view goes through the centre of the shown image: at the figure's centre from its viewpoint.
    {
        Vec3 aim, up;
        const TrickView v = rig.at(0);
        trickViewAim(v, aim, up);
        const Vec3 toCentre = portal::normalized(rig.hand.figure.centre - v.worldFromCamera.t);
        expect(portal::dot(aim, toCentre) > std::cos(0.5 * kPi / 180), "the aim points at the figure from its viewpoint");
        expect(std::abs(portal::dot(up, aim)) < 1e-9 && portal::dot(up, rig.hand.figure.up) > 0.9, "the screen's top is the figure's up");
    }
}

int main() {
    const fs::path dir = fs::temp_directory_path() / ("madoverse-trick-judge-" + std::to_string(::getpid()));
    int status = 0;
    try {
        fs::create_directories(dir);
        const Rig rig;
        conditions(rig);
        screenRotationAndShownPart(rig);
        hold(rig);
        replay(rig);
        hintAndOrder(rig);
        progress(dir);
        motionCues();
        soundCues();
        packCheck(dir / "packs");
        islandChanges();
        shooting(rig);
    } catch (const std::exception& e) {
        std::cerr << "FAIL after " << checks << " checks: " << e.what() << "\n";
        status = 1;
    }
    std::error_code ignored;
    fs::remove_all(dir, ignored);
    if (status == 0)
        std::cout << "madoverse trick judge: " << checks << " checks passed (T63 judge, replay, hint, order, progress; glow and sound cues; pack check; island changes; the light arrow)\n";
    return status;
}
