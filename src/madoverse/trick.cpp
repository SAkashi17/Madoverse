// The trick-art game of the stereo mode (SPEC 6.10): trick.json and the geometric checks (a)-(e).
#include "madoverse/trick.hpp"

#include "madoverse/http.hpp"
#include "madoverse/json.hpp"

#include <opencv2/imgproc.hpp>

#include <algorithm>
#include <cmath>
#include <limits>
#include <iomanip>
#include <map>
#include <regex>
#include <set>
#include <sstream>
#include <stdexcept>
#include <tuple>

namespace madoverse {
namespace {

constexpr double kPi = 3.14159265358979323846;
double radians(double deg) { return deg * kPi / 180; }
double degrees(double rad) { return rad * 180 / kPi; }
double angleBetween(const Vec3& a, const Vec3& b) { return std::acos(std::clamp(portal::dot(portal::normalized(a), portal::normalized(b)), -1.0, 1.0)); }

std::string vec(const Vec3& v) {
    std::ostringstream o;
    o << std::setprecision(10) << '[' << v.x << ", " << v.y << ", " << v.z << ']';
    return o.str();
}
std::string ids(const std::vector<std::string>& list) {
    std::string out = "[";
    for (size_t i = 0; i < list.size(); ++i) out += (i ? ", " : "") + jsonQuote(list[i]);
    return out + "]";
}

[[noreturn]] void fail(const std::string& where, const std::string& message) { throw std::runtime_error("trick.json " + where + ": " + message); }

void onlyKeys(const Json& object, const std::string& where, const std::set<std::string>& allowed) {
    if (!object.isObject()) fail(where, "must be an object");
    for (const auto& [key, value] : object.members())
        if (!allowed.count(key)) fail(where + "." + key, "unknown key");
}
const Json& need(const Json& object, const std::string& where, const std::string& key) {
    const Json* v = object.find(key);
    if (!v) fail(where + "." + key, "missing");
    return *v;
}
double number(const Json& v, const std::string& where, double lo, double hi, bool openLow = false) {
    if (!v.isNumber()) fail(where, "must be a number");
    const double x = v.number();
    if (x > hi || (openLow ? x <= lo : x < lo)) {
        std::ostringstream o;
        o << "must be in " << (openLow ? "(" : "[") << lo << ", " << hi << "]";
        fail(where, o.str());
    }
    return x;
}
Vec3 vector3(const Json& v, const std::string& where) {
    if (!v.isArray() || v.items().size() != 3) fail(where, "must be three numbers");
    Vec3 out;
    out.x = number(v.items()[0], where + "[0]", -100, 100);
    out.y = number(v.items()[1], where + "[1]", -100, 100);
    out.z = number(v.items()[2], where + "[2]", -100, 100);
    return out;
}
Vec3 unit(const Json& v, const std::string& where) {
    const Vec3 u = vector3(v, where);
    if (std::abs(portal::length(u) - 1) > 1e-3) fail(where, "must be a unit vector");
    return portal::normalized(u);
}
const std::regex& identifier() {
    static const std::regex re("[A-Za-z0-9_][A-Za-z0-9_.-]{0,63}");
    return re;
}
std::vector<std::string> idList(const Json& v, const std::string& where, size_t lo, size_t hi) {
    if (!v.isArray() || v.items().size() < lo || v.items().size() > hi) fail(where, "must be an array of " + std::to_string(lo) + " to " + std::to_string(hi) + " ids");
    std::vector<std::string> out;
    std::set<std::string> seen;
    for (const auto& item : v.items()) {
        if (!item.isString() || !std::regex_match(item.string(), identifier())) fail(where, "ids are [A-Za-z0-9_][A-Za-z0-9_.-]{0,63}");
        if (!seen.insert(item.string()).second) fail(where, "id " + item.string() + " twice");
        out.push_back(item.string());
    }
    return out;
}

// The pieces' corners and a bounding sphere for each mesh (for culling segment tests).
struct Sphere {
    Vec3 centre;
    double radius = 0;
};
Sphere boundingSphere(const MeshData& m) {
    Vec3 lo{1e30, 1e30, 1e30}, hi{-1e30, -1e30, -1e30};
    for (size_t i = 0; i + 2 < m.positions.size(); i += 3) {
        lo = {std::min(lo.x, double(m.positions[i])), std::min(lo.y, double(m.positions[i + 1])), std::min(lo.z, double(m.positions[i + 2]))};
        hi = {std::max(hi.x, double(m.positions[i])), std::max(hi.y, double(m.positions[i + 1])), std::max(hi.z, double(m.positions[i + 2]))};
    }
    Sphere s{(lo + hi) / 2.0, 0};
    for (size_t i = 0; i + 2 < m.positions.size(); i += 3)
        s.radius = std::max(s.radius, portal::length(Vec3{m.positions[i], m.positions[i + 1], m.positions[i + 2]} - s.centre));
    return s;
}
bool segmentNearSphere(const Vec3& a, const Vec3& b, const Sphere& s) {
    const Vec3 ab = b - a;
    const double len2 = portal::dot(ab, ab);
    const double t = len2 > 0 ? std::clamp(portal::dot(s.centre - a, ab) / len2, 0.0, 1.0) : 0.0;
    return portal::length(a + ab * t - s.centre) <= s.radius + 1e-6;
}
std::vector<Vec3> uniqueVertices(const MeshData& m) {
    std::set<std::tuple<float, float, float>> seen;
    std::vector<Vec3> out;
    for (size_t i = 0; i + 2 < m.positions.size(); i += 3)
        if (seen.insert({m.positions[i], m.positions[i + 1], m.positions[i + 2]}).second) out.push_back({m.positions[i], m.positions[i + 1], m.positions[i + 2]});
    return out;
}

} // namespace

bool insideBox(const Screens& screens, const Vec3& p, double margin) {
    Vec3 lo{1e30, 1e30, 1e30}, hi{-1e30, -1e30, -1e30};
    bool any = false;
    for (const auto& id : screens.requiredSurfaceIds)
        if (const Surface* s = findSurface(screens, id)) {
            any = true;
            for (const Vec3& q : {s->a, s->b, s->c, s->b + (s->c - s->a)}) {
                lo = {std::min(lo.x, q.x), std::min(lo.y, q.y), std::min(lo.z, q.z)};
                hi = {std::max(hi.x, q.x), std::max(hi.y, q.y), std::max(hi.z, q.z)};
            }
        }
    return any && p.x > lo.x - margin && p.y > lo.y - margin && p.z > lo.z - margin && p.x < hi.x + margin && p.y < hi.y + margin && p.z < hi.z + margin;
}

namespace {

// Whether eye is inside the viewpoint range of the figure.
bool inRange(const TrickFigure& f, const Vec3& eye) {
    const Vec3 d = eye - f.centre;
    const double distance = portal::length(d);
    return distance >= f.distanceMin && distance <= f.distanceMax && degrees(angleBetween(d, f.viewDirection)) <= f.toleranceDeg;
}
// Eyes spread over the range: the axis and two rings of 12, at the nearest, middle and farthest distance.
std::vector<Vec3> rangeSamples(const TrickFigure& f) {
    std::vector<Vec3> out;
    for (double distance : {f.distanceMin, (f.distanceMin + f.distanceMax) / 2, f.distanceMax}) {
        out.push_back(f.centre + f.viewDirection * distance);
        for (double ring : {0.5, 1.0})
            for (int k = 0; k < 12; ++k) out.push_back(f.centre + tiltedDirection(f.viewDirection, f.up, ring * f.toleranceDeg, 30.0 * k) * distance);
    }
    return out;
}

} // namespace

// ---- trick.json -------------------------------------------------------------------------------

std::string trickJson(const TrickGame& game) {
    std::ostringstream o;
    o << std::setprecision(10) << "{\n  \"schema_version\": " << game.schemaVersion << ",\n  \"order\": " << jsonQuote(game.order)
      << ",\n  \"hint\": " << jsonQuote(game.hint);
    if (game.clear != "hold") o << ",\n  \"clear\": " << jsonQuote(game.clear);
    if (game.stageNumber > 0) {
        o << ",\n  \"stage\": {\"number\": " << game.stageNumber << ", \"count\": " << game.stageCount;
        if (!game.stageNext.empty()) o << ", \"next\": " << jsonQuote(game.stageNext);
        o << "}";
    }
    o << ",\n  \"figures\": [";
    for (size_t i = 0; i < game.figures.size(); ++i) {
        const TrickFigure& f = game.figures[i];
        o << (i ? "," : "") << "\n    {\n      \"id\": " << jsonQuote(f.id) << ",\n";
        if (!f.title.empty()) o << "      \"title\": " << jsonQuote(f.title) << ",\n";
        o << "      \"pieces\": " << ids(f.pieces) << ",\n      \"center_m\": " << vec(f.centre) << ",\n      \"view_direction\": " << vec(f.viewDirection)
          << ",\n      \"distance_m\": [" << f.distanceMin << ", " << f.distanceMax << "],\n      \"tolerance_deg\": " << f.toleranceDeg
          << ",\n      \"up\": " << vec(f.up) << ",\n      \"roll_tolerance_deg\": " << f.rollToleranceDeg << ",\n      \"aim_tolerance_ratio\": " << f.aimToleranceRatio
          << ",\n      \"framing\": {\"min_size_ratio\": " << f.minSizeRatio << ", \"margin_ratio\": " << f.marginRatio << "},\n      \"hold_s\": " << f.holdS;
        if (!f.after.empty()) o << ",\n      \"after\": " << ids(f.after);
        if (!f.effectMotionIds.empty() || !f.effectSoundIds.empty() || !f.effectReveal.empty() || !f.effectConceal.empty()) {
            o << ",\n      \"effect\": {\"motion_ids\": " << ids(f.effectMotionIds) << ", \"sound_ids\": " << ids(f.effectSoundIds);
            if (!f.effectReveal.empty()) o << ", \"reveal\": " << ids(f.effectReveal);
            if (!f.effectConceal.empty()) o << ", \"conceal\": " << ids(f.effectConceal);
            o << "}";
        }
        o << "\n    }";
    }
    o << "\n  ]\n}\n";
    return o.str();
}

TrickGame parseTrickJson(const std::string& text) {
    Json root;
    try {
        root = Json::parse(text);
    } catch (const JsonError& e) {
        fail("", e.what());
    }
    onlyKeys(root, "$", {"schema_version", "order", "hint", "clear", "stage", "figures"});
    TrickGame game;
    const Json& version = need(root, "$", "schema_version");
    if (!version.isNumber() || version.numberText() != "1") fail("$.schema_version", "must be 1");
    if (const Json* v = root.find("order")) {
        if (!v->isString() || (v->string() != "free" && v->string() != "sequential")) fail("$.order", "must be free or sequential");
        game.order = v->string();
    }
    if (const Json* v = root.find("hint")) {
        if (!v->isString() || (v->string() != "none" && v->string() != "soft")) fail("$.hint", "must be none or soft");
        game.hint = v->string();
    }
    if (const Json* v = root.find("clear")) {
        if (!v->isString() || (v->string() != "hold" && v->string() != "shoot")) fail("$.clear", "must be hold or shoot");
        game.clear = v->string();
    }
    if (const Json* v = root.find("stage")) {
        if (!v->isObject()) fail("$.stage", "must be an object");
        onlyKeys(*v, "$.stage", {"number", "count", "next"});
        auto whole = [&](const char* key) {
            const Json& n = need(*v, "$.stage", key);
            if (!n.isNumber() || n.number() != std::floor(n.number()) || n.number() < 1 || n.number() > 99) fail(std::string("$.stage.") + key, "must be an integer 1..99");
            return int(n.number());
        };
        game.stageNumber = whole("number");
        game.stageCount = whole("count");
        if (game.stageNumber > game.stageCount) fail("$.stage.number", "must be at most count");
        if (const Json* n = v->find("next")) {
            if (!n->isString() || n->string().empty() || n->string().size() > 64) fail("$.stage.next", "must be a pack id of 1..64 characters");
            game.stageNext = n->string();
        }
        if (game.stageNumber == game.stageCount && !game.stageNext.empty()) fail("$.stage.next", "the last stage has no next");
    }
    const Json& figures = need(root, "$", "figures");
    if (!figures.isArray() || figures.items().empty() || figures.items().size() > 16) fail("$.figures", "must be an array of 1 to 16 figures");
    std::set<std::string> figureIds;
    for (size_t i = 0; i < figures.items().size(); ++i) {
        const Json& n = figures.items()[i];
        const std::string where = "$.figures[" + std::to_string(i) + "]";
        onlyKeys(n, where,
                 {"id", "title", "pieces", "center_m", "view_direction", "distance_m", "tolerance_deg", "up", "roll_tolerance_deg", "aim_tolerance_ratio", "framing",
                  "hold_s", "effect", "after"});
        TrickFigure f;
        const Json& id = need(n, where, "id");
        if (!id.isString() || !std::regex_match(id.string(), identifier())) fail(where + ".id", "must be an id");
        f.id = id.string();
        if (!figureIds.insert(f.id).second) fail(where + ".id", "figure " + f.id + " twice");
        if (const Json* v = n.find("title")) {
            if (!v->isString() || v->string().size() > 200) fail(where + ".title", "must be a string of at most 200 bytes");
            f.title = v->string();
        }
        f.pieces = idList(need(n, where, "pieces"), where + ".pieces", 1, 64);
        f.centre = vector3(need(n, where, "center_m"), where + ".center_m");
        f.viewDirection = unit(need(n, where, "view_direction"), where + ".view_direction");
        const Json& distance = need(n, where, "distance_m");
        if (!distance.isArray() || distance.items().size() != 2) fail(where + ".distance_m", "must be [nearest, farthest]");
        f.distanceMin = number(distance.items()[0], where + ".distance_m[0]", 0, 10, true);
        f.distanceMax = number(distance.items()[1], where + ".distance_m[1]", 0, 10, true);
        if (!(f.distanceMin < f.distanceMax)) fail(where + ".distance_m", "nearest must be below farthest");
        f.toleranceDeg = number(need(n, where, "tolerance_deg"), where + ".tolerance_deg", 0, 30, true);
        if (const Json* v = n.find("up")) f.up = unit(*v, where + ".up");
        if (std::abs(portal::dot(f.up, f.viewDirection)) > 0.99) fail(where + ".up", "must not be along view_direction");
        if (const Json* v = n.find("roll_tolerance_deg")) f.rollToleranceDeg = number(*v, where + ".roll_tolerance_deg", 0, 180, true);
        if (const Json* v = n.find("aim_tolerance_ratio")) f.aimToleranceRatio = number(*v, where + ".aim_tolerance_ratio", 0, 0.5, true);
        if (const Json* v = n.find("framing")) {
            onlyKeys(*v, where + ".framing", {"min_size_ratio", "margin_ratio"});
            if (const Json* k = v->find("min_size_ratio")) f.minSizeRatio = number(*k, where + ".framing.min_size_ratio", 0, 1);
            if (const Json* k = v->find("margin_ratio")) f.marginRatio = number(*k, where + ".framing.margin_ratio", 0, 0.25);
        }
        if (const Json* v = n.find("hold_s")) f.holdS = number(*v, where + ".hold_s", 0, 10);
        if (const Json* v = n.find("effect")) {
            onlyKeys(*v, where + ".effect", {"motion_ids", "sound_ids", "reveal", "conceal"});
            if (const Json* k = v->find("motion_ids")) f.effectMotionIds = idList(*k, where + ".effect.motion_ids", 0, 16);
            if (const Json* k = v->find("sound_ids")) f.effectSoundIds = idList(*k, where + ".effect.sound_ids", 0, 16);
            if (const Json* k = v->find("reveal")) f.effectReveal = idList(*k, where + ".effect.reveal", 0, 32);
            if (const Json* k = v->find("conceal")) f.effectConceal = idList(*k, where + ".effect.conceal", 0, 32);
        }
        if (const Json* v = n.find("after")) f.after = idList(*v, where + ".after", 1, 15);
        game.figures.push_back(f);
    }
    // Across the figures: hidden figures wait for others (no cycle, one figure at least in play from the
    // start). Pieces may be shared by open figures; a node revealed or concealed by a clear, or a piece of
    // a hidden figure (hidden until it comes out), belongs to that alone: no other piece, reveal or conceal.
    std::map<std::string, std::string> role; // node -> what it is
    std::map<std::string, std::string> shared; // pieces of open figures -> the first figure
    auto claim = [&](const std::string& node, const std::string& what, const std::string& where) {
        const auto [it, fresh] = role.emplace(node, what);
        if (!fresh || shared.count(node)) fail(where, "node " + node + " is " + (fresh ? "a piece of " + shared.at(node) : it->second) + " and " + what);
    };
    for (const auto& f : game.figures)
        if (f.after.empty())
            for (const auto& p : f.pieces) shared.emplace(p, f.id);
    for (size_t i = 0; i < game.figures.size(); ++i) {
        const TrickFigure& f = game.figures[i];
        const std::string where = "$.figures[" + std::to_string(i) + "]";
        if (!f.after.empty())
            for (const auto& p : f.pieces) claim(p, "a piece of the hidden figure " + f.id, where + ".pieces");
        for (const auto& r : f.effectReveal) claim(r, "revealed by " + f.id, where + ".effect.reveal");
        for (const auto& c : f.effectConceal) claim(c, "concealed by " + f.id, where + ".effect.conceal");
        for (const auto& a : f.after) {
            if (a == f.id) fail(where + ".after", "a figure cannot wait for itself");
            if (!figureIds.count(a)) fail(where + ".after", "no figure " + a);
        }
    }
    // Every figure must come into play: follow the waits until each reaches a figure with none.
    std::set<std::string> open;
    for (bool grew = true; grew;) {
        grew = false;
        for (const auto& f : game.figures) {
            if (open.count(f.id)) continue;
            bool ready = true;
            for (const auto& a : f.after) ready = ready && open.count(a);
            if (ready) open.insert(f.id), grew = true;
        }
    }
    if (open.size() != game.figures.size()) fail("$.figures", "the figures' after lists wait in a circle");
    return game;
}

// ---- Geometry ---------------------------------------------------------------------------------

TrickCamera TrickCamera::lookAt(const Vec3& eye, const Vec3& target, const Vec3& up, double hfovDeg, int width, int height) {
    TrickCamera c;
    c.eye = eye;
    c.forward = portal::normalized(target - eye);
    c.right = portal::normalized(portal::cross(c.forward, up));
    c.up = portal::cross(c.right, c.forward);
    c.width = width;
    c.height = height;
    c.tanHalfX = std::tan(radians(hfovDeg) / 2);
    c.tanHalfY = c.tanHalfX * double(height) / double(width);
    return c;
}

bool TrickCamera::project(const Vec3& p, cv::Point2d& pixel) const {
    const Vec3 d = p - eye;
    const double z = portal::dot(d, forward);
    if (z <= 1e-9) return false;
    const double x = portal::dot(d, right) / z / tanHalfX, y = portal::dot(d, up) / z / tanHalfY;
    pixel = {(x + 1) * 0.5 * width, (1 - y) * 0.5 * height};
    return true;
}

cv::Mat silhouetteMask(const std::vector<const MeshData*>& meshes, const TrickCamera& camera) {
    cv::Mat mask(camera.height, camera.width, CV_8UC1, cv::Scalar(0));
    constexpr int shift = 4;
    for (const MeshData* m : meshes)
        for (size_t i = 0; i + 2 < m->indices.size(); i += 3) {
            cv::Point corners[3];
            bool ok = true;
            for (int k = 0; k < 3 && ok; ++k) {
                const size_t v = m->indices[i + size_t(k)];
                cv::Point2d p;
                ok = camera.project({m->positions[3 * v], m->positions[3 * v + 1], m->positions[3 * v + 2]}, p);
                corners[k] = {int(std::lround(p.x * (1 << shift))), int(std::lround(p.y * (1 << shift)))};
            }
            if (ok) cv::fillConvexPoly(mask, corners, 3, cv::Scalar(255), cv::LINE_8, shift);
        }
    return mask;
}

double overlapRatio(const cv::Mat& a, const cv::Mat& b) {
    if (a.size() != b.size() || a.type() != CV_8UC1 || b.type() != CV_8UC1) throw std::runtime_error("overlapRatio: masks of one size and type");
    cv::Mat both, either;
    cv::bitwise_and(a, b, both);
    cv::bitwise_or(a, b, either);
    const double u = cv::countNonZero(either);
    return u > 0 ? cv::countNonZero(both) / u : 0.0;
}

bool segmentHitsMesh(const Vec3& from, const Vec3& to, const MeshData& m, double endGap) {
    const Vec3 d = to - from;
    const double length = portal::length(d);
    if (length <= 2 * endGap) return false;
    const Vec3 dir = d / length;
    for (size_t i = 0; i + 2 < m.indices.size(); i += 3) {
        const size_t i0 = m.indices[i], i1 = m.indices[i + 1], i2 = m.indices[i + 2];
        const Vec3 a{m.positions[3 * i0], m.positions[3 * i0 + 1], m.positions[3 * i0 + 2]};
        const Vec3 e1 = Vec3{m.positions[3 * i1], m.positions[3 * i1 + 1], m.positions[3 * i1 + 2]} - a;
        const Vec3 e2 = Vec3{m.positions[3 * i2], m.positions[3 * i2 + 1], m.positions[3 * i2 + 2]} - a;
        const Vec3 p = portal::cross(dir, e2);
        const double det = portal::dot(e1, p);
        if (std::abs(det) < 1e-14) continue;
        const Vec3 s = from - a;
        const double u = portal::dot(s, p) / det;
        if (u < 0 || u > 1) continue;
        const Vec3 q = portal::cross(s, e1);
        const double v = portal::dot(dir, q) / det;
        if (v < 0 || u + v > 1) continue;
        const double t = portal::dot(e2, q) / det;
        if (t > endGap && t < length - endGap) return true;
    }
    return false;
}

double segmentMeshDistance(const Vec3& from, const Vec3& to, const MeshData& m) {
    double best = std::numeric_limits<double>::infinity();
    const Vec3 d = to - from;
    const double length = portal::length(d);
    if (length <= 0) return best;
    const Vec3 dir = d / length;
    for (size_t i = 0; i + 2 < m.indices.size(); i += 3) {
        const size_t i0 = m.indices[i], i1 = m.indices[i + 1], i2 = m.indices[i + 2];
        const Vec3 a{m.positions[3 * i0], m.positions[3 * i0 + 1], m.positions[3 * i0 + 2]};
        const Vec3 e1 = Vec3{m.positions[3 * i1], m.positions[3 * i1 + 1], m.positions[3 * i1 + 2]} - a;
        const Vec3 e2 = Vec3{m.positions[3 * i2], m.positions[3 * i2 + 1], m.positions[3 * i2 + 2]} - a;
        const Vec3 p = portal::cross(dir, e2);
        const double det = portal::dot(e1, p);
        if (std::abs(det) < 1e-14) continue;
        const Vec3 s = from - a;
        const double u = portal::dot(s, p) / det;
        if (u < 0 || u > 1) continue;
        const Vec3 q = portal::cross(s, e1);
        const double v = portal::dot(dir, q) / det;
        if (v < 0 || u + v > 1) continue;
        const double t = portal::dot(e2, q) / det;
        if (t >= 0 && t <= length) best = std::min(best, t);
    }
    return best;
}

Vec3 tiltedDirection(const Vec3& v, const Vec3& up, double angleDeg, double azimuthDeg) {
    const Vec3 u = portal::normalized(up - v * portal::dot(up, v));
    const Vec3 r = portal::cross(v, u);
    const Vec3 side = u * std::cos(radians(azimuthDeg)) + r * std::sin(radians(azimuthDeg));
    return portal::normalized(v * std::cos(radians(angleDeg)) + side * std::sin(radians(angleDeg)));
}

bool trickRangesOverlap(const TrickFigure& a, const TrickFigure& b) {
    for (const Vec3& e : rangeSamples(a))
        if (inRange(b, e)) return true;
    for (const Vec3& e : rangeSamples(b))
        if (inRange(a, e)) return true;
    return false;
}

std::vector<TrickFigureCheck> checkTrickGeometry(const TrickGame& game, const Screens& screens, const std::map<std::string, const MeshData*>& nodes,
                                                 const TrickCheckOptions& options) {
    std::map<std::string, Sphere> spheres;
    for (const auto& [id, mesh] : nodes)
        if (mesh && !mesh->indices.empty()) spheres[id] = boundingSphere(*mesh);
    std::vector<const Surface*> required;
    for (const auto& id : screens.requiredSurfaceIds)
        if (const Surface* s = findSurface(screens, id)) required.push_back(s);
    std::vector<TrickFigureCheck> out;
    for (const TrickFigure& f : game.figures) {
        TrickFigureCheck c;
        c.id = f.id;
        auto problem = [&](const std::string& text) { c.problems.push_back(text); };
        // (a) The pieces exist.
        std::vector<const MeshData*> pieces;
        c.piecesExist = !f.pieces.empty();
        for (const auto& id : f.pieces) {
            const auto found = nodes.find(id);
            if (found == nodes.end() || !found->second || found->second->indices.empty()) {
                c.piecesExist = false;
                problem("(a) piece " + id + " is not a mesh node of the pack");
            } else pieces.push_back(found->second);
        }
        const Vec3 eye = f.eye();
        const double middle = (f.distanceMin + f.distanceMax) / 2;
        // (c) The centre of the range can be reached (SPEC 6.10, 10.7): inside the observation range and outside
        // the box. That it is in front of the surface the figure is seen through is part of (b). A surface the
        // phone sees from behind is simply not seen; the Window's general rule (every required surface in front,
        // checkObservation, SPEC 6.3) is stricter and M14 has to allow this for the stereo mode.
        c.reachable = true;
        if (screens.hasObservationVolume && !contains(screens.observationVolume, eye)) {
            c.reachable = false;
            problem("(c) the centre of the range " + vec(eye) + " is outside the observation range");
        }
        if (insideBox(screens, eye, screens.layout.minEyeDistance)) {
            c.reachable = false;
            problem("(c) the centre of the range " + vec(eye) + " is inside the box of the screens");
        }
        if (!c.piecesExist) {
            out.push_back(c);
            continue;
        }
        // (b) Every piece is seen through one and the same surface, inside its edges, behind every
        // required surface, and nothing else is in front of it.
        c.visible = !required.empty();
        c.screenMarginM = 1e9;
        std::set<std::string> through;
        for (size_t k = 0; k < pieces.size(); ++k)
            for (const Vec3& p : uniqueVertices(*pieces[k])) {
                std::string hit;
                double margin = -1e9;
                for (const Surface* s : required) {
                    const SurfaceFrame fr = surfaceFrame(*s);
                    const double de = portal::dot(eye - fr.origin, fr.normal), dp = portal::dot(p - fr.origin, fr.normal);
                    if (dp >= -1e-4) {
                        c.visible = false;
                        problem("(b) piece " + f.pieces[k] + " reaches in front of surface " + s->id);
                        break;
                    }
                    if (de <= screens.layout.minEyeDistance) continue;
                    const Vec3 crossing = eye + (p - eye) * (de / (de - dp));
                    const double u = portal::dot(crossing - fr.origin, fr.axisR), v = portal::dot(crossing - fr.origin, fr.axisU);
                    const double m = std::min({u, fr.widthM - u, v, fr.heightM - v});
                    if (m > margin) margin = m, hit = s->id;
                }
                if (hit.empty() || margin < 0) {
                    c.visible = false;
                    problem("(b) piece " + f.pieces[k] + " is not seen through any surface");
                    continue;
                }
                through.insert(hit);
                c.screenMarginM = std::min(c.screenMarginM, margin);
            }
        if (through.size() > 1) {
            c.visible = false;
            std::string list;
            for (const auto& s : through) list += (list.empty() ? "" : ", ") + s;
            problem("(b) the figure is cut by a seam: seen through " + list);
        }
        if (through.size() == 1) c.surface = *through.begin();
        if (c.screenMarginM < options.edgeMarginM) {
            c.visible = false;
            std::ostringstream o;
            o << "(b) a piece comes within " << c.screenMarginM << " m of the edge of surface " << c.surface;
            problem(o.str());
        }
        for (size_t k = 0; k < pieces.size(); ++k) {
            bool hidden = false;
            // Rays to the corners and to the middle of every triangle of the piece.
            std::vector<Vec3> samples = uniqueVertices(*pieces[k]);
            const MeshData& pm = *pieces[k];
            for (size_t i = 0; i + 2 < pm.indices.size(); i += 3) {
                Vec3 c;
                for (int j = 0; j < 3; ++j) {
                    const size_t v = pm.indices[i + size_t(j)];
                    c = c + Vec3{pm.positions[3 * v], pm.positions[3 * v + 1], pm.positions[3 * v + 2]};
                }
                samples.push_back(c / 3.0);
            }
            for (const Vec3& p : samples) {
                for (const auto& [id, mesh] : nodes) {
                    if (id == f.pieces[k] || !mesh || !spheres.count(id) || !segmentNearSphere(eye, p, spheres.at(id))) continue;
                    if (segmentHitsMesh(eye, p, *mesh, 5e-4)) {
                        hidden = true;
                        problem("(b) piece " + f.pieces[k] + " is hidden by " + id);
                        break;
                    }
                }
                if (hidden) break;
            }
            if (hidden) c.visible = false;
        }
        // The camera frames of (d): the reference from the centre of the range, aimed at the centre.
        double halfAngle = 0;
        for (const MeshData* m : pieces)
            for (const Vec3& p : uniqueVertices(*m)) halfAngle = std::max(halfAngle, angleBetween(p - eye, f.centre - eye));
        const double hfov = std::min(170.0, degrees(2 * std::atan(std::tan(halfAngle) * 1.3)));
        // widen: the field of view grows by this factor (a nearer camera, the figure at the same size in the mask).
        auto view = [&](const Vec3& from, double widen) {
            const double h = degrees(2 * std::atan(std::tan(radians(hfov) / 2) * widen));
            return silhouetteMask(pieces, TrickCamera::lookAt(from, f.centre, f.up, h, options.maskSize, options.maskSize));
        };
        const cv::Mat reference = view(eye, 1.0);
        // (d) Off directions do not form the figure.
        c.scatteredOff = true;
        for (int k = 0; k < 8; ++k) {
            const Vec3 off = f.centre + tiltedDirection(f.viewDirection, f.up, options.offFactor * f.toleranceDeg, 45.0 * k) * middle;
            const double overlap = overlapRatio(reference, view(off, 1.0));
            c.offOverlaps.push_back(overlap);
            if (overlap >= options.overlapThreshold) {
                c.scatteredOff = false;
                std::ostringstream o;
                o << "(d) " << options.offFactor * f.toleranceDeg << " degrees off at azimuth " << 45 * k << ": overlap " << overlap;
                problem(o.str());
            }
        }
        // Near the middle of the range the figure still matches: at half the tolerance and at both ends of
        // the distance range (the field of view widened for a nearer camera). At the full tolerance the near
        // and far rocks have slid apart a little; that overlap is reported.
        c.insideOverlap = 1;
        c.edgeOverlap = 1;
        for (int k = 0; k < 8; ++k) {
            c.insideOverlap = std::min(c.insideOverlap, overlapRatio(reference, view(f.centre + tiltedDirection(f.viewDirection, f.up, f.toleranceDeg / 2, 45.0 * k) * middle, 1.0)));
            c.edgeOverlap = std::min(c.edgeOverlap, overlapRatio(reference, view(f.centre + tiltedDirection(f.viewDirection, f.up, f.toleranceDeg, 45.0 * k) * middle, 1.0)));
        }
        for (double distance : {f.distanceMin, f.distanceMax})
            c.insideOverlap = std::min(c.insideOverlap, overlapRatio(reference, view(f.centre + f.viewDirection * distance, middle / distance)));
        c.holdsInside = c.insideOverlap >= options.insideOverlapMin;
        if (!c.holdsInside) {
            std::ostringstream o;
            o << "at half the tolerance or the ends of the distance range the overlap falls to " << c.insideOverlap;
            problem(o.str());
        }
        // The phone can frame it: the bounding sphere about the centre against the short side of the image.
        for (const MeshData* m : pieces)
            for (const Vec3& p : uniqueVertices(*m)) c.boundingRadiusM = std::max(c.boundingRadiusM, portal::length(p - f.centre));
        const double tanShort = std::tan(radians(options.phoneHfovDeg) / 2) / options.phoneAspect;
        auto ratio = [&](double distance) { return std::tan(std::asin(std::min(0.999, c.boundingRadiusM / distance))) / tanShort; };
        c.sizeRatioNear = ratio(f.distanceMin);
        c.sizeRatioFar = ratio(f.distanceMax);
        c.framable = c.sizeRatioNear <= 1 - 2 * f.marginRatio && c.sizeRatioFar >= f.minSizeRatio;
        if (!c.framable) {
            std::ostringstream o;
            o << "the phone cannot frame the figure: size ratio " << c.sizeRatioNear << " at the nearest, " << c.sizeRatioFar << " at the farthest";
            problem(o.str());
        }
        // (e) No other figure's range overlaps this one.
        c.apart = true;
        for (const TrickFigure& g : game.figures) {
            if (&g == &f) continue;
            if (trickRangesOverlap(f, g)) {
                c.apart = false;
                problem("(e) the viewpoint range overlaps figure " + g.id);
            }
        }
        out.push_back(c);
    }
    return out;
}

} // namespace madoverse
