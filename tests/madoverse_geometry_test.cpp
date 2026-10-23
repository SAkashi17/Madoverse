// M1 geometry tests (SPEC 18.1): T01, T02, T03, T04, T05a, T06a, T08 (geometry part), T13.
// Expected values come from independent constructions: explicit ray/plane intersection, known
// rotations and hand-computed configurations, not from the projection matrices under test.
#include "madoverse/diagnostics.hpp"
#include "madoverse/geometry.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <random>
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

Surface surface(const std::string& id, Vec3 a, Vec3 b, Vec3 c, int w = 960, int h = 640) {
    Surface s;
    s.id = id;
    s.a = a;
    s.b = b;
    s.c = c;
    s.outputWidth = s.internalWidth = w;
    s.outputHeight = s.internalHeight = h;
    return s;
}

Screens sample(const std::string& name) { return loadScreens(root + "/config/sample/madoverse/" + name); }

// Independent reference: intersect the line eye -> p with the surface plane and express the hit in
// continuous pixel coordinates (x from the left, y from the bottom). No projection matrix involved.
bool referencePixel(const Surface& s, const Vec3& eye, const Vec3& p, double& x, double& y) {
    const Vec3 r = s.b - s.a, u = s.c - s.a;
    const Vec3 n = portal::cross(r, u);
    const double denominator = portal::dot(p - eye, n);
    if (std::abs(denominator) < 1e-15) return false;
    const double t = portal::dot(s.a - eye, n) / denominator;
    if (!(t > 0)) return false;
    const Vec3 hit = eye + (p - eye) * t;
    x = portal::dot(hit - s.a, r) / portal::dot(r, r) * s.outputWidth;
    y = portal::dot(hit - s.a, u) / portal::dot(u, u) * s.outputHeight;
    return true;
}

double angleBetween(const Vec3& a, const Vec3& b) {
    return std::acos(std::clamp(portal::dot(portal::normalized(a), portal::normalized(b)), -1.0, 1.0));
}

std::vector<Vec3> eyesIn(const EyeBox& box) {
    std::vector<Vec3> eyes{center(box)};
    for (int i = 0; i < 8; ++i)
        eyes.push_back({(i & 1) ? box.max.x : box.min.x, (i & 2) ? box.max.y : box.min.y, (i & 4) ? box.max.z : box.min.z});
    return eyes;
}

std::string writeTemp(const std::string& name, const std::string& text) {
    const auto path = std::filesystem::temp_directory_path() / ("madoverse-geometry-" + name);
    std::ofstream(path) << text;
    return path.string();
}

// ---------------------------------------------------------------------------------------------
void t01UnitsAndCoordinates() {
    // Known rotation: +90 degrees about +Y maps +X to -Z (right-handed), then translate by (1, 2, 3).
    Mat4 m = Mat4::identity();
    m.m[0] = 0;  m.m[2] = -1; // column 0: R * x
    m.m[8] = 1;  m.m[10] = 0; // column 2: R * z
    m.m[12] = 1; m.m[13] = 2; m.m[14] = 3;
    const RigidTransform t = RigidTransform::fromMatrix(m);
    const Vec3 p = t.apply({1, 0, 0});
    nearly(p.x, 1, 1e-15, "T01 rotate x"); nearly(p.y, 2, 1e-15, "T01 rotate y"); nearly(p.z, 2, 1e-15, "T01 rotate z");
    const Vec3 back = t.inverse().apply(p);
    nearly(back.x, 1, 1e-12, "T01 inverse x"); nearly(back.y, 0, 1e-12, "T01 inverse y"); nearly(back.z, 0, 1e-12, "T01 inverse z");
    const RigidTransform identity = t * t.inverse();
    for (int i = 0; i < 9; ++i) nearly(identity.r[i], (i % 4 == 0) ? 1 : 0, 1e-12, "T01 compose with inverse");
    const Mat4 roundTrip = RigidTransform::fromMatrix(t.matrix()).matrix();
    for (int i = 0; i < 16; ++i) nearly(roundTrip.m[i], m.m[i], 1e-15, "T01 matrix round trip");

    // SPEC 9.2 step 3: T_W_C = T_W_B * inverse(T_C_B) maps a board point seen by the camera to W.
    Mat4 wb = Mat4::identity();
    wb.m[12] = 0.1; wb.m[13] = 0.25; wb.m[14] = -0.02;
    Mat4 cb = m;
    cb.m[12] = -0.05; cb.m[13] = 0.03; cb.m[14] = 0.7;
    const RigidTransform tWB = RigidTransform::fromMatrix(wb), tCB = RigidTransform::fromMatrix(cb);
    const RigidTransform tWC = tWB * tCB.inverse();
    const Vec3 board{0.04, 0.02, 0}, inCamera = tCB.apply(board), inWorld = tWB.apply(board), viaCamera = tWC.apply(inCamera);
    nearly(portal::length(viaCamera - inWorld), 0, 1e-12, "T01 T_W_C chain");

    // Invalid matrices are rejected, not normalized.
    Mat4 scaled = Mat4::identity(); scaled.m[0] = 2;
    Mat4 mirrored = Mat4::identity(); mirrored.m[0] = -1;
    Mat4 sheared = Mat4::identity(); sheared.m[4] = 0.1;
    Mat4 projective = Mat4::identity(); projective.m[3] = 0.5;
    Mat4 nonfinite = Mat4::identity(); nonfinite.m[13] = std::nan("");
    expectThrows([&] { RigidTransform::fromMatrix(scaled); }, "orthonormal", "T01 scale rejected");
    expectThrows([&] { RigidTransform::fromMatrix(mirrored); }, "proper rotation", "T01 reflection rejected");
    expectThrows([&] { RigidTransform::fromMatrix(sheared); }, "orthonormal", "T01 shear rejected");
    expectThrows([&] { RigidTransform::fromMatrix(projective); }, "last row", "T01 projective row rejected");
    expectThrows([&] { RigidTransform::fromMatrix(nonfinite); }, "finite", "T01 nonfinite rejected");

    // Right-handed W: the anchor's normal is cross(+X, +Y) = +Z, towards the viewer.
    const Screens l2 = sample("screens-l2.json");
    const SurfaceFrame a = surfaceFrame(*findSurface(l2, "A"));
    nearly(a.normal.z, 1, 1e-15, "T01 anchor normal +Z");
    nearly(a.widthM, 0.6, 1e-15, "T01 metres: width"); nearly(a.heightM, 0.4, 1e-15, "T01 metres: height");

    // Image rows: y counts from the bottom; image rows from the top.
    expect(rowFromTop(0, 640) == 639 && rowFromTop(639, 640) == 0, "T01 row conversion");
    expectThrows([] { rowFromTop(640, 640); }, "outside", "T01 row out of range");
    const Surface& sa = *findSurface(l2, "A");
    const Projection pa = makeWindowProjection(sa, l2.layout.referenceEye, l2.layout.minEyeDistance);
    const PixelPoint top = projectToPixel(pa, sa, surfaceCorner(sa, 0.25, 0.9));
    nearly(top.y, 0.9 * 640, 1e-9, "T01 upper point has a large y (from the bottom)");
    // The drawn ruler's long 10 cm tick sits at the bottom of the image, not the top.
    const cv::Mat image = drawDiagnostics(l2, sa, l2.layout.referenceEye, diagnosticScene(l2));
    // The 50 cm tick lies on the pixel boundary x = 800 (clear of the label at the top left), so
    // anti-aliasing splits it over columns 799 and 800.
    auto whiteness = [&](int row) {
        int best = 0;
        for (int column = 798; column <= 801; ++column) {
            const cv::Vec3b c = image.at<cv::Vec3b>(row, column);
            best = std::max(best, static_cast<int>(std::min({c[0], c[1], c[2]})));
        }
        return best; // white ruler >= ~137 at half coverage; grey room lines stay <= 110
    };
    expect(whiteness(639 - 15) >= 120, "T01 ruler tick drawn at the image bottom");
    expect(whiteness(15) < 120, "T01 no ruler tick at the image top");

    // Screens files: units, anchor definition and required surfaces are validated.
    std::string text;
    {
        std::ifstream in(root + "/config/sample/madoverse/screens-l2.json");
        std::stringstream buffer;
        buffer << in.rdbuf();
        text = buffer.str();
    }
    auto replaced = [&](const std::string& from, const std::string& to) {
        std::string s = text;
        const auto at = s.find(from);
        if (at == std::string::npos) throw std::runtime_error("fixture text not found: " + from);
        return s.replace(at, from.size(), to);
    };
    expectThrows([&] { loadScreens(writeTemp("mm.json", replaced("\"world_units\": \"meters\"", "\"world_units\": \"millimeters\""))); },
                 "meters", "T01 non-metre units rejected");
    expectThrows([&] { loadScreens(writeTemp("anchor.json", replaced("\"world_anchor_surface_id\": \"A\"", "\"world_anchor_surface_id\": \"B\""))); },
                 "centred at the W origin", "T01 anchor must define W");
    expectThrows([&] { loadScreens(writeTemp("required.json", replaced("\"required_surface_ids\": [\n    \"A\",\n    \"B\"\n  ]", "\"required_surface_ids\": [\"A\", \"Z\"]"))); },
                 "Required surface is not configured", "T01 unknown required surface rejected");
    expectThrows([&] { loadScreens(writeTemp("gap.json", replaced("\"gap_m\": 0.01", "\"gap_m\": 0.05"))); },
                 "does not match gap", "T01 adjacency gap must match the corners");
    expectThrows([&] { loadScreens(writeTemp("rect.json", replaced("\"top_left_m\": [\n        -0.3,\n        0.2,\n        0.0\n      ]", "\"top_left_m\": [-0.25, 0.2, 0.0]"))); },
                 "perpendicular", "T01 non-rectangular surface rejected");
}

// ---------------------------------------------------------------------------------------------
void t02Corners(const std::vector<Surface>& surfaces, const std::vector<Vec3>& eyes, const std::string& label) {
    for (const auto& s : surfaces)
        for (const auto& eye : eyes) {
            const Projection p = makeWindowProjection(s, eye, 0.05);
            expect(p.valid, label + " " + s.id + " renderable: " + p.reason);
            const std::array<std::array<double, 4>, 4> corners{{{0, 0, 0, 0}, {1, 0, 1, 0}, {0, 1, 0, 1}, {1, 1, 1, 1}}};
            for (const auto& c : corners) {
                const PixelPoint q = projectToPixel(p, s, surfaceCorner(s, c[0], c[1]));
                nearly(q.x, c[2] * s.outputWidth, 0.5, label + " corner x " + s.id);
                nearly(q.y, c[3] * s.outputHeight, 0.5, label + " corner y " + s.id);
                nearly(q.x, c[2] * s.outputWidth, 1e-6, label + " corner x (numerical) " + s.id);
                nearly(q.y, c[3] * s.outputHeight, 1e-6, label + " corner y (numerical) " + s.id);
            }
        }
}

void t03RoundTrip(const std::vector<Surface>& surfaces, const std::vector<Vec3>& eyes, const std::string& label) {
    std::mt19937 random(7);
    for (const auto& s : surfaces)
        for (const auto& eye : eyes) {
            const Projection p = makeWindowProjection(s, eye, 0.05);
            std::vector<std::pair<int, int>> pixels{{0, 0}, {s.outputWidth - 1, 0}, {0, s.outputHeight - 1},
                                                    {s.outputWidth - 1, s.outputHeight - 1}};
            for (int i = 0; i < 40; ++i)
                pixels.push_back({static_cast<int>(random() % s.outputWidth), static_cast<int>(random() % s.outputHeight)});
            for (const auto& [x, y] : pixels) {
                const Vec3 direction = pixelCenterRay(s, eye, x, y);
                const SurfaceFrame f = surfaceFrame(s);
                const double toScreen = portal::dot(f.origin - eye, f.normal) / portal::dot(direction, f.normal);
                for (double factor : {1.0, 1.7, 40.0}) {
                    const PixelPoint q = projectToPixel(p, s, eye + direction * (toScreen * factor));
                    nearly(q.x, x + 0.5, 1e-6, label + " round trip x " + s.id);
                    nearly(q.y, y + 0.5, 1e-6, label + " round trip y " + s.id);
                    double rx = 0, ry = 0;
                    expect(referencePixel(s, eye, eye + direction * (toScreen * factor), rx, ry), label + " reference hit");
                    nearly(rx, x + 0.5, 1e-6, label + " independent ray x " + s.id);
                    nearly(ry, y + 0.5, 1e-6, label + " independent ray y " + s.id);
                }
            }
        }
}

void t04AnglesAndFixedAxes() {
    const Surface a = surface("A", {-0.3, -0.2, 0}, {0.3, -0.2, 0}, {-0.3, 0.2, 0});
    std::vector<Surface> surfaces{a};
    constexpr double kPi = 3.14159265358979323846;
    for (double degrees : {70.0, 90.0, 110.0}) {
        // Side surface hinged at A's right edge; `degrees` is the inside angle between the faces.
        const double theta = degrees * kPi / 180.0;
        const Vec3 along{-std::cos(theta), 0, std::sin(theta)};
        const Vec3 start{0.31, -0.2, 0};
        surfaces.push_back(surface("B" + std::to_string(static_cast<int>(degrees)), start, start + along * 0.6, start + Vec3{0, 0.4, 0}));
    }
    surfaces.push_back(surface("D", {-0.3, -0.21, 0.6}, {0.3, -0.21, 0.6}, {-0.3, -0.21, 0}, 960, 960)); // floor
    const double tilt = 20 * kPi / 180;
    const Vec3 up{0, std::cos(tilt), -std::sin(tilt)}; // leaning back by 20 degrees
    surfaces.push_back(surface("T", {-0.3, -0.2, 0}, {0.3, -0.2, 0}, Vec3{-0.3, -0.2, 0} + up * 0.4));
    // A 70 degree side surface leans in front of the viewer, so these eyes stay closer to A
    // (every surface is at least 0.07 m in front of them).
    const std::vector<Vec3> eyes{{0, 0, 0.5}, {-0.15, 0.1, 0.45}, {0.05, -0.12, 0.5}};
    t02Corners(surfaces, eyes, "T04/T02");
    t03RoundTrip(surfaces, eyes, "T04/T03");
    for (const auto& s : surfaces) {
        const SurfaceFrame f = surfaceFrame(s);
        for (const auto& eye : eyes) {
            const Projection p = makeWindowProjection(s, eye, 0.05);
            // View rows are the fixed surface axes, whatever the eye position.
            nearly(p.view.m[0], f.axisR.x, 1e-15, "T04 view row R " + s.id);
            nearly(p.view.m[4], f.axisR.y, 1e-15, "T04 view row R " + s.id);
            nearly(p.view.m[8], f.axisR.z, 1e-15, "T04 view row R " + s.id);
            nearly(p.view.m[1], f.axisU.x, 1e-15, "T04 view row U " + s.id);
            nearly(p.view.m[5], f.axisU.y, 1e-15, "T04 view row U " + s.id);
            nearly(p.view.m[9], f.axisU.z, 1e-15, "T04 view row U " + s.id);
            nearly(p.view.m[2], f.normal.x, 1e-15, "T04 view row N " + s.id);
            nearly(p.view.m[6], f.normal.y, 1e-15, "T04 view row N " + s.id);
            nearly(p.view.m[10], f.normal.z, 1e-15, "T04 view row N " + s.id);
        }
    }
}

// ---------------------------------------------------------------------------------------------
void t05aNearFar() {
    const Screens l2 = sample("screens-l2.json");
    const Surface& a = *findSurface(l2, "A");
    const Vec3 e0 = l2.layout.referenceEye, e1 = e0 + Vec3{0.1, 0, 0};
    const Vec3 nearPoint{-0.1, 0, -0.05}, farPoint{-0.1, 0, -1.9};
    // Motion parallax in the viewer's frame: the near point's viewing direction turns more.
    expect(angleBetween(nearPoint - e0, nearPoint - e1) > angleBetween(farPoint - e0, farPoint - e1),
           "T05a near point has the larger angular parallax");
    // On the window itself the far point follows the head more (it is seen through the window).
    const Projection p0 = makeWindowProjection(a, e0, 0.05), p1 = makeWindowProjection(a, e1, 0.05);
    const double nearShift = projectToPixel(p1, a, nearPoint).x - projectToPixel(p0, a, nearPoint).x;
    const double farShift = projectToPixel(p1, a, farPoint).x - projectToPixel(p0, a, farPoint).x;
    expect(farShift > nearShift && nearShift > 0, "T05a screen shift: far > near > 0 for a rightward head move");
    double rx = 0, ry = 0;
    referencePixel(a, e1, farPoint, rx, ry);
    nearly(projectToPixel(p1, a, farPoint).x, rx, 1e-6, "T05a far point matches the independent ray");
    // Returning to the original eye reproduces the original projection exactly.
    const Projection again = makeWindowProjection(a, e0, 0.05);
    for (int i = 0; i < 16; ++i) nearly(again.vp.m[i], p0.vp.m[i], 0, "T05a return to the original eye");
    // Window rule (SPEC 6.2, 8.3): in front of the screen plane is clipped, on or behind is kept.
    expect(projectToPixel(p0, a, {0, 0, 0.01}).ndcZ < -1, "T05a in front of the screen is clipped by near");
    const double onPlane = projectToPixel(p0, a, {0, 0, 0}).ndcZ;
    expect(onPlane >= -1 && onPlane < -0.99, "T05a the screen plane is just inside near");
    expect(projectToPixel(p0, a, {0, 0, -1900}).ndcZ < 1, "T05a 1900 m is inside far");
    expect(projectToPixel(p0, a, {0, 0, -2100}).ndcZ > 1, "T05a 2100 m is beyond far");
}

// ---------------------------------------------------------------------------------------------
bool nearEdge(const std::string& edge, double x, double y, const Surface& s, double tolerance) {
    if (edge == "right") return x >= s.outputWidth - tolerance;
    if (edge == "left") return x <= tolerance;
    if (edge == "bottom") return y <= tolerance;
    return y >= s.outputHeight - tolerance;
}

void t06aSeams(const Screens& screens, const std::string& label) {
    const auto scene = diagnosticScene(screens);
    std::vector<Segment> bars;
    for (const auto& s : scene)
        if (s.kind == SegmentKind::seamBar) bars.push_back(s);
    expect(bars.size() == 2 * screens.layout.adjacency.size(), label + " one post and one cross bar per seam");
    std::vector<Vec3> eyes = eyesIn(screens.observationVolume);
    eyes.insert(eyes.begin(), screens.layout.referenceEye);
    std::vector<int> crossings(screens.layout.adjacency.size(), 0);
    for (const auto& eye : eyes) {
        const bool reference = portal::length(eye - screens.layout.referenceEye) == 0;
        for (size_t k = 0; k < screens.layout.adjacency.size(); ++k) {
            const auto& adjacency = screens.layout.adjacency[k];
            const Segment& bar = bars[2 * k + 1];
            const Surface& sa = *findSurface(screens, adjacency.surfaceA);
            const Surface& sb = *findSurface(screens, adjacency.surfaceB);
            const Projection pa = makeWindowProjection(sa, eye, 0.05), pb = makeWindowProjection(sb, eye, 0.05);
            std::vector<char> labels;
            char firstWindow = 0;
            double lastFirstX = 0, lastFirstY = 0, firstSecondX = 0, firstSecondY = 0;
            bool enteredSecond = false;
            const int samples = 4000;
            for (int i = 0; i <= samples; ++i) {
                const Vec3 p = bar.p0 + (bar.p1 - bar.p0) * (static_cast<double>(i) / samples);
                char seen = '-';
                for (const auto* s : {&sa, &sb}) {
                    double x = 0, y = 0;
                    if (!referencePixel(*s, eye, p, x, y) || x < 0 || x > s->outputWidth || y < 0 || y > s->outputHeight) continue;
                    const SurfaceFrame f = surfaceFrame(*s);
                    if (portal::dot(p - f.origin, f.normal) > 1e-12) continue; // in front of that window
                    // The matrices agree with the independent ray where the bar is visible.
                    const PixelPoint q = projectToPixel(s == &sa ? pa : pb, *s, p);
                    nearly(q.x, x, 1e-6, label + " seam bar x matches the reference");
                    nearly(q.y, y, 1e-6, label + " seam bar y matches the reference");
                    seen = s == &sa ? 'A' : 'B';
                    if (!firstWindow) firstWindow = seen;
                    if (seen == firstWindow) {
                        lastFirstX = x;
                        lastFirstY = y;
                    } else if (!enteredSecond) {
                        enteredSecond = true;
                        firstSecondX = x;
                        firstSecondY = y;
                    }
                }
                if (labels.empty() || labels.back() != seen) labels.push_back(seen);
            }
            std::string sequence(labels.begin(), labels.end());
            // The bar's far ends may lie outside both windows from this eye; trim those parts.
            sequence.erase(0, sequence.find_first_not_of('-'));
            sequence.erase(sequence.find_last_not_of('-') + 1);
            // Seen through one window, then (possibly) the physical gap, then the other window. From some
            // eyes in the range the bar is visible through one window only, or not at all; it must never
            // reappear in a window it has left.
            const bool both = sequence == "AB" || sequence == "A-B" || sequence == "BA" || sequence == "B-A";
            const bool ordered = both || sequence.empty() || sequence == "A" || sequence == "B";
            const std::string seam = adjacency.surfaceA + "-" + adjacency.surfaceB;
            expect(ordered, label + " seam " + seam + " crossing order " + sequence);
            expect(!reference || both, label + " seam " + seam + " crosses both windows from the reference eye");
            if (!both) continue;
            ++crossings[k];
            const bool aFirst = firstWindow == 'A';
            const Surface& first = aFirst ? sa : sb;
            const Surface& second = aFirst ? sb : sa;
            const std::string& firstEdge = aFirst ? adjacency.edgeA : adjacency.edgeB;
            const std::string& secondEdge = aFirst ? adjacency.edgeB : adjacency.edgeA;
            expect(nearEdge(firstEdge, lastFirstX, lastFirstY, first, 2.0) &&
                       nearEdge(secondEdge, firstSecondX, firstSecondY, second, 2.0),
                   label + " bar leaves " + first.id + " and enters " + second.id + " at the shared edges");
        }
    }
    for (size_t k = 0; k < crossings.size(); ++k)
        expect(crossings[k] >= 1, label + " seam crossing observed for adjacency " + std::to_string(k));
}

// ---------------------------------------------------------------------------------------------
void t08SurfaceSets() {
    const std::map<std::string, std::vector<std::string>> expected{
        {"screens-one.json", {"A"}}, {"screens-l2.json", {"A", "B"}},
        {"screens-flr.json", {"A", "B", "C"}}, {"screens-flrf.json", {"A", "B", "C", "D"}}};
    std::map<std::string, Screens> sets;
    for (const auto& [name, ids] : expected) {
        sets[name] = sample(name);
        const ViewPlan plan = planViews(sets[name], sets[name].layout.referenceEye);
        std::vector<std::string> got;
        for (const auto& t : plan.targets) got.push_back(t.id);
        expect(got == ids && plan.excluded.empty() && !plan.requiredMissing, "T08 sample " + name + " targets");
    }
    // 2 -> 3 -> 4 -> 2 through the registry: unchanged surfaces keep revision and projection.
    const Vec3 eye{0.05, -0.04, 0.9};
    portal::SurfaceRegistry registry(sets["screens-l2.json"].layout);
    std::map<std::string, uint64_t> revisions;
    std::map<std::string, std::array<double, 16>> matrices;
    auto snapshot = [&](const portal::Layout& l) {
        for (const auto& s : l.surfaces) {
            revisions[s.id] = s.revision;
            matrices[s.id] = makeWindowProjection(s, eye, 0.05).vp.m;
        }
    };
    snapshot(registry.current());
    for (const char* name : {"screens-flr.json", "screens-flrf.json", "screens-l2.json"}) {
        portal::Layout next = sets[name].layout;
        registry.replace(next);
        for (const auto& s : registry.current().surfaces) {
            if (revisions.count(s.id)) {
                expect(s.revision == revisions[s.id], std::string("T08 ") + name + " keeps revision of " + s.id);
                expect(makeWindowProjection(s, eye, 0.05).vp.m == matrices[s.id],
                       std::string("T08 ") + name + " keeps projection of " + s.id);
            }
        }
        snapshot(registry.current());
    }
    // Reordering the configuration does not change any surface's projection.
    Screens reordered = sets["screens-flrf.json"];
    std::reverse(reordered.layout.surfaces.begin(), reordered.layout.surfaces.end());
    const ViewPlan original = planViews(sets["screens-flrf.json"], eye), reversed = planViews(reordered, eye);
    for (const auto& t : original.targets) {
        bool found = false;
        for (const auto& r : reversed.targets)
            if (r.id == t.id) found = r.projection.vp.m == t.projection.vp.m;
        expect(found, "T08 reorder keeps projection of " + t.id);
    }
    // An eye behind the side window excludes that surface with a reason; the others stay.
    const ViewPlan behind = planViews(sets["screens-l2.json"], {0.35, 0, 0.8});
    expect(behind.targets.size() == 1 && behind.targets[0].id == "A", "T08 back-facing B is not a target");
    expect(behind.excluded.size() == 1 && behind.excluded[0].first == "B" &&
               behind.excluded[0].second.find("behind") != std::string::npos,
           "T08 back-facing B has a reason");
    expect(behind.requiredMissing, "T08 a required surface missing is reported, not hidden");
    Screens disabled = sets["screens-flr.json"];
    disabled.layout.surfaces[2].enabled = false;
    const ViewPlan withDisabled = planViews(disabled, eye);
    expect(withDisabled.targets.size() == 2 && withDisabled.excluded[0] == std::make_pair(std::string("C"), std::string("disabled")),
           "T08 disabled surface excluded");
    // Saving and reloading keeps the configuration; the legacy layouts migrate read-only.
    const auto saved = (std::filesystem::temp_directory_path() / "madoverse-geometry-saved.json").string();
    saveScreens(sets["screens-flrf.json"], saved);
    const Screens reloaded = loadScreens(saved);
    expect(reloaded.layout.surfaces.size() == 4 && reloaded.requiredSurfaceIds == sets["screens-flrf.json"].requiredSurfaceIds &&
               reloaded.layout.adjacency.size() == 5 && reloaded.hasObservationVolume,
           "T08 save and reload");
    for (size_t i = 0; i < 4; ++i)
        expect(reloaded.layout.surfaces[i].id == sets["screens-flrf.json"].layout.surfaces[i].id &&
                   portal::length(reloaded.layout.surfaces[i].b - sets["screens-flrf.json"].layout.surfaces[i].b) == 0,
               "T08 reload keeps exact corners");
    for (const char* legacy : {"one_screen.json", "l_two.json", "front_left_right.json", "front_left_right_floor.json"}) {
        const Screens migrated = loadScreens(root + "/config/sample/" + legacy);
        expect(migrated.migratedFromLegacy && migrated.anchorSurfaceId == "A" &&
                   migrated.requiredSurfaceIds.size() == migrated.layout.surfaces.size(),
               std::string("T08 legacy layout migrates: ") + legacy);
    }
}

// ---------------------------------------------------------------------------------------------
void t13ObservationRange() {
    const Screens l2 = sample("screens-l2.json");
    const EyeBox installation = l2.observationVolume;
    const EyeBox material{{-0.15, -0.2, 0.5}, {0.25, 0.1, 1.0}}, tracking{{-0.3, -0.3, 0.55}, {0.3, 0.3, 1.4}};
    const EyeBox effective = intersect(intersect(installation, material), tracking);
    nearly(effective.min.x, -0.15, 0, "T13 intersection min x"); nearly(effective.max.x, 0.2, 0, "T13 intersection max x");
    nearly(effective.min.y, -0.15, 0, "T13 intersection min y"); nearly(effective.max.y, 0.1, 0, "T13 intersection max y");
    nearly(effective.min.z, 0.6, 0, "T13 intersection min z"); nearly(effective.max.z, 1.0, 0, "T13 intersection max z");
    expect(isEmpty(intersect(material, EyeBox{{0.5, 0, 0}, {0.6, 1, 1}})), "T13 disjoint ranges give an empty volume");
    const std::vector<EyeBox> volumes{installation, material, tracking};
    expect(checkObservation(l2, volumes, center(effective)).inside, "T13 centre is inside");
    const EyeCheck outside = checkObservation(l2, volumes, {0.0, 0.12, 0.8});
    expect(!outside.inside && outside.reason.find("observation volume") != std::string::npos, "T13 above the material range");
    const EyeCheck behindB = checkObservation(l2, {EyeBox{{-1, -1, 0}, {1, 1, 2}}}, {0.34, 0, 0.8});
    expect(!behindB.inside && behindB.reason.find("required surface B") != std::string::npos, "T13 behind a required surface");
    expect(!checkObservation(l2, {EyeBox{{1, 1, 1}, {0, 0, 0}}}, {0, 0, 0.8}).inside, "T13 empty volume admits nothing");

    // One common eye: outside the range the gate holds the last admitted eye for every surface.
    EyeGate gate(l2.layout.referenceEye);
    const Vec3 e1{0.05, 0.02, 0.9}, e2{0.0, 0.14, 0.8}, e3{-0.1, -0.1, 0.7};
    expect(!gate.update(e1, checkObservation(l2, volumes, e1)).outsideEyebox, "T13 admit e1");
    const auto held = gate.update(e2, checkObservation(l2, volumes, e2));
    expect(held.outsideEyebox && portal::length(held.eye - e1) == 0 && !held.reason.empty(), "T13 hold e1 while outside");
    const ViewPlan plan = planViews(l2, held.eye);
    for (const auto& t : plan.targets)
        expect(makeWindowProjection(*findSurface(l2, t.id), e1, 0.05).vp.m == t.projection.vp.m, "T13 every surface uses the held eye");
    const auto back = gate.update(e3, checkObservation(l2, volumes, e3));
    expect(!back.outsideEyebox && portal::length(back.eye - e3) == 0, "T13 recover inside");
    EyeGate fresh(l2.layout.referenceEye);
    expect(portal::length(fresh.update(e2, checkObservation(l2, volumes, e2)).eye - l2.layout.referenceEye) == 0,
           "T13 before any admission the reference eye is used");

    // Synthetic eyes stay inside the installation range.
    for (int i = 0; i <= 200; ++i) {
        expect(contains(installation, trajectoryEye(installation, i * 0.37)), "T13 trajectory stays inside");
        expect(contains(installation, mouseEye(installation, i / 200.0, 1 - i / 200.0)), "T13 mouse stays inside");
    }
    const Vec3 corner = mouseEye(installation, 0, 1);
    nearly(corner.x, -0.2, 1e-15, "T13 mouse left"); nearly(corner.y, 0.15, 1e-15, "T13 mouse top");
    nearly(corner.z, 0.9, 1e-15, "T13 mouse mid depth");
}

// The stereo mode's rule (M14, docs/madoverse/stereo-island.md 1, 3): outside the box and in front of
// at least one required surface; the surfaces seen from behind are not drawn and are not missing.
void t13StereoRule() {
    const Screens box = sample("screens-stereo.json");
    const std::vector<EyeBox> none;
    const Vec3 corner = box.layout.referenceEye;            // in front of all three
    const Vec3 side{0.45, 0.0, -0.16};                      // in front of B only (behind A and C)
    const Vec3 front{0.0, 0.0, 0.30}, above{0.0, 0.45, -0.16};
    const Vec3 inside{0.0, 0.0, -0.16}, nearB{0.18, 0.0, -0.16}, behindAll{-0.3, 0.0, -0.45};
    expect(checkObservation(box, none, corner).inside && checkObservation(box, none, corner, ViewRule::stereo).inside,
           "T13 stereo: the corner eye passes both rules");
    for (const Vec3& e : {side, front, above}) {
        expect(!checkObservation(box, none, e).inside, "T13 stereo: the window rule needs every surface in front");
        expect(checkObservation(box, none, e, ViewRule::stereo).inside, "T13 stereo: one surface from the front is enough");
    }
    const EyeCheck in = checkObservation(box, none, inside, ViewRule::stereo);
    expect(!in.inside && in.reason == "inside the box of the screens", "T13 stereo: inside the box is out of range");
    expect(!checkObservation(box, none, nearB, ViewRule::stereo).inside, "T13 stereo: closer than min_eye_distance to the box");
    const EyeCheck back = checkObservation(box, none, behindAll, ViewRule::stereo);
    expect(!back.inside && back.reason == "no required surface seen from the front", "T13 stereo: no surface seen from the front");
    expect(!checkObservation(box, {box.observationVolume}, {1.0, 0.3, 0.3}, ViewRule::stereo).inside, "T13 stereo: the observation volume still applies");
    // Views: from the side only B is drawn; A and C are seen from behind and not missing.
    const ViewPlan stereo = planViews(box, side, ViewRule::stereo), window = planViews(box, side);
    expect(stereo.targets.size() == 1 && stereo.targets[0].id == "B" && !stereo.requiredMissing, "T13 stereo: only B from the side");
    expect(stereo.excluded.size() == 2 && stereo.excluded[0].second == kSeenFromBehind && stereo.excluded[1].second == kSeenFromBehind,
           "T13 stereo: A and C are seen from behind");
    expect(window.targets.size() == 1 && window.requiredMissing, "T13 stereo: the window rule calls them missing");
    expect(stereo.targets[0].projection.vp.m == window.targets[0].projection.vp.m, "T13 stereo: the same projection of B");
    // Too close in front of a surface is still missing (not "behind").
    Screens disabled = box;
    disabled.layout.surfaces[1].enabled = false;
    expect(planViews(disabled, side, ViewRule::stereo).requiredMissing, "T13 stereo: a disabled required surface is missing");
    expect(planViews(box, corner, ViewRule::stereo).targets.size() == 3, "T13 stereo: all three from the corner");
}

} // namespace

int main() {
    try {
        t01UnitsAndCoordinates();
        const Screens flrf = sample("screens-flrf.json");
        t02Corners(flrf.layout.surfaces, eyesIn(flrf.observationVolume), "T02");
        t03RoundTrip(flrf.layout.surfaces, eyesIn(flrf.observationVolume), "T03");
        t04AnglesAndFixedAxes();
        t05aNearFar();
        t06aSeams(sample("screens-l2.json"), "T06a L2");
        t06aSeams(flrf, "T06a FLRF");
        t08SurfaceSets();
        t13ObservationRange();
        t13StereoRule();
    } catch (const std::exception& e) {
        std::cerr << "FAIL after " << checks << " checks: " << e.what() << "\n";
        return 1;
    }
    std::cout << "madoverse geometry: " << checks << " checks passed (T01 T02 T03 T04 T05a T06a T08-geometry T13 T13-stereo)\n";
    return 0;
}
