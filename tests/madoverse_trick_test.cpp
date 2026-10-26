// M15 checks of the trick-art game (SPEC 6.10, F61; T63, the pack-check part): trick.json is written
// and read strictly, and the geometric checks (a)-(e) accept a figure built by hand and refuse each
// fault on its own: a missing piece, a piece through another screen (a seam), a piece hidden by
// another node, a piece near a screen's edge, a viewpoint outside the observation range, a flat
// figure that still forms off its viewpoint, and two figures with overlapping viewpoint ranges.
// The figure here is built independently of madoverse-make-island: box-shaped rocks on the rays
// from the eye through a 3 x 3 grid of cells, in a near and a far layer like a checkerboard.
#include "madoverse/trick.hpp"

#include <opencv2/imgproc.hpp>

#include <cmath>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

using namespace madoverse;

namespace {

int checks = 0;
const std::string root = PORTAL_RESOURCE_ROOT;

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

void expectThrows(const std::string& text, const std::string& message) {
    ++checks;
    try {
        parseTrickJson(text);
    } catch (const std::exception&) {
        return;
    }
    throw std::runtime_error("accepted: " + message);
}

double degreesBetween(const Vec3& a, const Vec3& b) {
    return std::acos(std::max(-1.0, std::min(1.0, portal::dot(portal::normalized(a), portal::normalized(b))))) * 180 / 3.14159265358979323846;
}

// A closed six-sided solid from a front quad and a back quad (each counter-clockwise from the front).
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

// The hand-made figure: seen from `eye` towards `aim` through surface A of screens-stereo.json.
struct HandFigure {
    Vec3 eye{0.30, 0.30, 0.55}, aim{0.0, 0.0, -0.10};
    Vec3 axis, up, right;
    double tanHalf = std::tan(5.0 * 3.14159265358979323846 / 180);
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
    void addTo(std::map<std::string, const MeshData*>& nodes) const {
        for (size_t k = 0; k < rocks.size(); ++k) nodes[ids[k]] = &rocks[k];
    }
};

TrickFigureCheck checkOne(const TrickFigure& figure, const Screens& screens, const std::map<std::string, const MeshData*>& nodes, const TrickCheckOptions& options = {}) {
    TrickGame game;
    game.figures = {figure};
    return checkTrickGeometry(game, screens, nodes, options).front();
}

void trickJsonRoundTrip() {
    HandFigure hand("grid", 0.73, 1.0);
    TrickGame game;
    game.order = "sequential";
    game.hint = "none";
    game.figures = {hand.figure};
    game.figures[0].effectMotionIds = {"glow"};
    game.figures[0].effectSoundIds = {"chime"};
    const TrickGame back = parseTrickJson(trickJson(game));
    expect(back.order == "sequential" && back.hint == "none" && back.figures.size() == 1, "round trip: game");
    const TrickFigure& f = back.figures[0];
    expect(f.id == "grid" && f.title == "格子" && f.pieces == hand.ids, "round trip: ids and pieces");
    nearly(portal::length(f.centre - hand.figure.centre), 0, 1e-9, "round trip: centre");
    nearly(portal::length(f.viewDirection - hand.figure.viewDirection), 0, 1e-9, "round trip: view direction");
    nearly(f.distanceMin, hand.figure.distanceMin, 1e-9, "round trip: distance");
    expect(f.effectMotionIds == std::vector<std::string>{"glow"} && f.effectSoundIds == std::vector<std::string>{"chime"}, "round trip: effect");

    // Defaults of the optional keys.
    const TrickGame minimal = parseTrickJson(R"({"schema_version":1,"figures":[{"id":"a","pieces":["p"],"center_m":[0,0,0],"view_direction":[0,0,1],"distance_m":[0.3,0.6],"tolerance_deg":4}]})");
    const TrickFigure& m = minimal.figures[0];
    expect(minimal.order == "free" && minimal.hint == "soft", "defaults: order free, hint soft");
    expect(m.up.y == 1 && m.rollToleranceDeg == 30 && m.aimToleranceRatio == 0.08 && m.minSizeRatio == 0.2 && m.marginRatio == 0.03 && m.holdS == 0.5,
           "defaults of a figure (SPEC 6.10)");

    const std::string good = R"("id":"a","pieces":["p"],"center_m":[0,0,0],"view_direction":[0,0,1],"distance_m":[0.3,0.6],"tolerance_deg":4)";
    auto with = [&](const std::string& figure) { return R"({"schema_version":1,"figures":[{)" + figure + "}]}"; };
    expectThrows(R"({"schema_version":2,"figures":[{)" + good + "}]}", "schema_version 2");
    expectThrows(R"({"schema_version":1,"figures":[{)" + good + R"(}],"extra":1})", "an unknown key at the top");
    expectThrows(with(good + R"(,"colour":"red")"), "an unknown key in a figure");
    expectThrows(R"({"schema_version":1,"order":"random","figures":[{)" + good + "}]}", "order random");
    expectThrows(R"({"schema_version":1,"figures":[]})", "no figures");
    expectThrows(R"({"schema_version":1,"figures":[{)" + good + "},{" + good + "}]}", "the same figure id twice");
    expectThrows(with(R"("id":"a","pieces":["p","p"],"center_m":[0,0,0],"view_direction":[0,0,1],"distance_m":[0.3,0.6],"tolerance_deg":4)"), "a piece twice");
    expectThrows(with(R"("id":"a b","pieces":["p"],"center_m":[0,0,0],"view_direction":[0,0,1],"distance_m":[0.3,0.6],"tolerance_deg":4)"), "an id with a space");
    expectThrows(with(R"("id":"a","pieces":["p"],"center_m":[0,0,0],"view_direction":[0,0,2],"distance_m":[0.3,0.6],"tolerance_deg":4)"), "a view direction that is not a unit vector");
    expectThrows(with(good + R"(,"up":[0,0,1])"), "up along the view direction");
    expectThrows(with(R"("id":"a","pieces":["p"],"center_m":[0,0,0],"view_direction":[0,0,1],"distance_m":[0.6,0.3],"tolerance_deg":4)"), "nearest beyond farthest");
    expectThrows(with(R"("id":"a","pieces":["p"],"center_m":[0,0,0],"view_direction":[0,0,1],"distance_m":[0.3,0.6],"tolerance_deg":0)"), "tolerance 0");
    expectThrows(with(R"("id":"a","pieces":["p"],"center_m":[0,0],"view_direction":[0,0,1],"distance_m":[0.3,0.6],"tolerance_deg":4)"), "a centre of two numbers");
    expectThrows(with(good + R"(,"effect":{"lights":["x"]})"), "an unknown key in the effect");
    expectThrows(with(good + R"(,"framing":{"min_size_ratio":2})"), "a size ratio above 1");
    expectThrows(with(R"("id":"a","center_m":[0,0,0],"view_direction":[0,0,1],"distance_m":[0.3,0.6],"tolerance_deg":4)"), "no pieces");

    // The island changes (2026-10-26): after, effect.reveal and effect.conceal round trip and are refused
    // when they wait for themselves, a missing or circular figure, or name a node twice.
    {
        TrickGame g;
        g.figures = {hand.figure, hand.figure};
        g.figures[1].id = "hidden";
        g.figures[1].pieces = {"h_1"};
        g.figures[1].after = {"grid"};
        g.figures[0].effectReveal = {"water", "falls"};
        g.figures[0].effectConceal = {"rubble"};
        const TrickGame back = parseTrickJson(trickJson(g));
        expect(back.figures[1].after == std::vector<std::string>{"grid"}, "after round trip");
        expect(back.figures[0].effectReveal == std::vector<std::string>{"water", "falls"} && back.figures[0].effectConceal == std::vector<std::string>{"rubble"},
               "reveal and conceal round trip");
    }
    const std::string two = R"({"schema_version":1,"figures":[{"id":"a","pieces":["p"],"center_m":[0,0,0],"view_direction":[0,0,1],"distance_m":[0.3,0.6],"tolerance_deg":4%A},{"id":"b","pieces":["q"],"center_m":[0,0,0],"view_direction":[0,0,1],"distance_m":[0.3,0.6],"tolerance_deg":4%B}]})";
    auto pair = [&](const std::string& a, const std::string& b) {
        std::string t = two;
        t.replace(t.find("%A"), 2, a);
        t.replace(t.find("%B"), 2, b);
        return t;
    };
    parseTrickJson(pair("", R"(,"after":["a"],"effect":{"reveal":["water"],"conceal":["rubble"]})"));
    ++checks;
    expectThrows(pair(R"(,"after":["a"])", ""), "a figure waiting for itself");
    expectThrows(pair("", R"(,"after":["c"])"), "waiting for a missing figure");
    expectThrows(pair(R"(,"after":["b"])", R"(,"after":["a"])"), "a circle of waits");
    expectThrows(pair(R"(,"effect":{"reveal":["q"]})", ""), "revealing another figure's piece");
    expectThrows(pair(R"(,"effect":{"reveal":["w"]})", R"(,"effect":{"reveal":["w"]})"), "a node revealed by two figures");
    expectThrows(pair(R"(,"effect":{"reveal":["w"],"conceal":["w"]})", ""), "a node revealed and concealed");
    expectThrows(pair(R"(,"effect":{"show":["w"]})", ""), "an unknown key in the effect (show)");
    // How a figure clears (2026-10-26, the light arrow): hold by default and not written, shoot round trips.
    {
        TrickGame g;
        g.figures = {hand.figure};
        expect(trickJson(g).find("\"clear\"") == std::string::npos && parseTrickJson(trickJson(g)).clear == "hold", "clear hold is the default");
        g.clear = "shoot";
        expect(parseTrickJson(trickJson(g)).clear == "shoot", "clear shoot round trips");
        std::string bad = trickJson(g);
        bad.replace(bad.find("\"shoot\""), 7, "\"aim\"");
        expectThrows(bad, "clear is hold or shoot");
    }
    // The stage in a run of islands (2026-10-26): not written when not set; number, count and next round trip;
    // the last stage has no next; numbers in range.
    {
        TrickGame g;
        g.figures = {hand.figure};
        expect(trickJson(g).find("\"stage\"") == std::string::npos && parseTrickJson(trickJson(g)).stageNumber == 0, "no stage unless set");
        g.stageNumber = 2;
        g.stageCount = 5;
        g.stageNext = "stereo_island_snow";
        const TrickGame back = parseTrickJson(trickJson(g));
        expect(back.stageNumber == 2 && back.stageCount == 5 && back.stageNext == "stereo_island_snow", "the stage round trips");
        g.stageNumber = 5;
        g.stageNext.clear();
        expect(parseTrickJson(trickJson(g)).stageNext.empty(), "the last stage, without next");
        std::string bad = trickJson(g);
        bad.replace(bad.find("\"count\": 5"), 11, "\"count\": 5, \"next\": \"x\"");
        expectThrows(bad, "the last stage has no next");
        bad = trickJson(g);
        bad.replace(bad.find("\"number\": 5"), 12, "\"number\": 6");
        expectThrows(bad, "number at most count");
        bad = trickJson(g);
        bad.replace(bad.find("\"number\": 5"), 12, "\"number\": 1, \"level\": 2");
        expectThrows(bad, "an unknown key in the stage");
    }
}

void helpers() {
    const Vec3 v = portal::normalized(Vec3{0.3, 0.5, 0.8}), up{0, 1, 0};
    for (int k = 0; k < 8; ++k) nearly(degreesBetween(v, tiltedDirection(v, up, 12, 45.0 * k)), 12, 1e-9, "tiltedDirection turns by the angle");
    const Vec3 upOnPlane = portal::normalized(up - v * portal::dot(up, v));
    expect(portal::dot(tiltedDirection(v, up, 10, 0) - v, upOnPlane) > 0, "azimuth 0 turns towards up");
    cv::Mat a(64, 64, CV_8UC1, cv::Scalar(0)), b = a.clone();
    cv::rectangle(a, cv::Rect(0, 0, 32, 64), cv::Scalar(255), cv::FILLED);
    cv::rectangle(b, cv::Rect(16, 0, 32, 64), cv::Scalar(255), cv::FILLED);
    nearly(overlapRatio(a, a), 1, 1e-12, "overlap of a mask with itself");
    nearly(overlapRatio(a, b), 16.0 / 48.0, 1e-12, "overlap of two shifted halves");
    nearly(overlapRatio(a, cv::Mat(64, 64, CV_8UC1, cv::Scalar(0))), 0, 1e-12, "overlap with nothing");
    const MeshData box = cube({0, 0, 0}, 0.1);
    expect(segmentHitsMesh({0, 0, 1}, {0, 0, -1}, box), "a segment through a cube hits it");
    expect(!segmentHitsMesh({0, 0, 1}, {0, 0, 0.2}, box), "a segment that stops short does not");
    expect(!segmentHitsMesh({0.3, 0, 1}, {0.3, 0, -1}, box), "a segment beside it does not");
    // The camera: the target projects to the centre, up to the upper half.
    const TrickCamera camera = TrickCamera::lookAt({0, 0, 1}, {0, 0, 0}, {0, 1, 0}, 60, 200, 100);
    cv::Point2d p;
    expect(camera.project({0, 0, 0}, p), "the target is in front of the camera");
    nearly(p.x, 100, 1e-9, "the target at the centre (x)");
    nearly(p.y, 50, 1e-9, "the target at the centre (y)");
    expect(camera.project({0, 0.1, 0}, p) && p.y < 50, "up is the top of the picture");
    expect(!camera.project({0, 0, 2}, p), "behind the camera");
}

void geometryChecks() {
    const Screens screens = loadScreens(root + "/config/sample/madoverse/screens-stereo.json");
    const HandFigure grid("grid", 0.73, 1.0);
    std::map<std::string, const MeshData*> nodes;
    grid.addTo(nodes);
    nearly(portal::length(grid.figure.eye() - grid.eye), 0, 1e-12, "the centre of the range is the eye it was built from");

    // A good figure passes everything.
    const TrickFigureCheck ok = checkOne(grid.figure, screens, nodes);
    std::string problems;
    for (const auto& p : ok.problems) problems += p + "; ";
    expect(ok.piecesExist && ok.visible && ok.reachable && ok.scatteredOff && ok.apart && ok.holdsInside && ok.framable, "the hand-made figure passes: " + problems);
    expect(ok.pass() && ok.surface == "A", "seen through surface A");
    expect(ok.offOverlaps.size() == 8, "eight off directions");
    for (double o : ok.offOverlaps) expect(o < 0.5, "an off view does not form the figure");
    expect(ok.insideOverlap >= 0.6 && ok.edgeOverlap <= ok.insideOverlap, "the figure holds near the middle of its range and slides a little at the edge");

    // (a) A piece that is not a node.
    {
        TrickFigure f = grid.figure;
        f.pieces.push_back("missing_rock");
        const auto c = checkOne(f, screens, nodes);
        expect(!c.piecesExist && !c.pass(), "(a) a missing piece fails");
    }
    // (b) A piece seen through another screen: the figure would be cut by a seam.
    {
        std::map<std::string, const MeshData*> more = nodes;
        const MeshData side = cube({0.12, 0.0, -0.25}, 0.006);
        more["side_rock"] = &side;
        TrickFigure f = grid.figure;
        f.pieces.push_back("side_rock");
        const auto c = checkOne(f, screens, more);
        expect(c.piecesExist && !c.visible && !c.pass(), "(b) a piece through surface B fails");
    }
    // (b) Another node in front of a piece.
    {
        std::map<std::string, const MeshData*> more = nodes;
        const MeshData blocker = cube(grid.at(0, 0, 0.70), 0.01);
        more["blocker"] = &blocker;
        const auto c = checkOne(grid.figure, screens, more);
        expect(!c.visible && !c.pass(), "(b) a hidden piece fails");
    }
    // (b) Pieces too near the screen's edge.
    {
        TrickCheckOptions strict;
        strict.edgeMarginM = 0.2;
        expect(!checkOne(grid.figure, screens, nodes, strict).visible, "(b) a piece within the edge margin fails");
    }
    // (c) The centre of the range outside the observation range.
    {
        Screens narrow = screens;
        narrow.observationVolume.min.z = 0.6;
        const auto c = checkOne(grid.figure, narrow, nodes);
        expect(!c.reachable && !c.pass(), "(c) an unreachable viewpoint fails");
    }
    // (d) A flat figure (every rock at one depth) still forms off its viewpoint.
    {
        const HandFigure flat("flat", 0.85, 0.85);
        std::map<std::string, const MeshData*> flatNodes;
        flat.addTo(flatNodes);
        const auto c = checkOne(flat.figure, screens, flatNodes);
        expect(c.piecesExist && c.visible && c.reachable, "the flat figure is otherwise fine");
        expect(!c.scatteredOff && !c.pass(), "(d) a flat figure fails");
        for (double o : c.offOverlaps) expect(o >= 0.5, "(d) every off view of a flat figure forms it");
    }
    // (e) Two figures whose viewpoint ranges overlap.
    {
        TrickGame game;
        TrickFigure twin = grid.figure;
        twin.id = "twin";
        game.figures = {grid.figure, twin};
        const auto both = checkTrickGeometry(game, screens, nodes);
        expect(both.size() == 2 && !both[0].apart && !both[1].apart, "(e) overlapping ranges fail both figures");
        expect(trickRangesOverlap(grid.figure, twin), "trickRangesOverlap sees the overlap");
        TrickFigure turned = grid.figure;
        turned.id = "turned";
        turned.viewDirection = tiltedDirection(grid.figure.viewDirection, grid.figure.up, 20, 90);
        expect(!trickRangesOverlap(grid.figure, turned), "ranges 20 degrees apart do not overlap");
    }
}

} // namespace

int main() {
    try {
        trickJsonRoundTrip();
        helpers();
        geometryChecks();
    } catch (const std::exception& e) {
        std::cerr << "FAIL after " << checks << " checks: " << e.what() << "\n";
        return 1;
    }
    std::cout << "madoverse trick: " << checks << " checks passed (trick.json, SPEC 6.10 (a)-(e), T63 pack-check part)\n";
    return 0;
}
