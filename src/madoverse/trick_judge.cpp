// The judge of the trick-art game (SPEC 6.10, F61; M15): the conditions, the hold, the hint, the
// status and the progress file.
#include "madoverse/trick_judge.hpp"

#include "madoverse/http.hpp"
#include "madoverse/json.hpp"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <limits>
#include <optional>
#include <regex>
#include <sstream>
#include <stdexcept>

namespace madoverse {
namespace {

constexpr double kPi = 3.14159265358979323846;
double degrees(double rad) { return rad * 180 / kPi; }
double angleBetween(const Vec3& a, const Vec3& b) { return std::acos(std::clamp(portal::dot(portal::normalized(a), portal::normalized(b)), -1.0, 1.0)); }

// p in the camera's axes (x right, y down, z forward): R^T (p - t) for the row-major R.
Vec3 inCamera(const RigidTransform& c, const Vec3& p) {
    const Vec3 d = p - c.t;
    return {c.r[0] * d.x + c.r[3] * d.y + c.r[6] * d.z, c.r[1] * d.x + c.r[4] * d.y + c.r[7] * d.z, c.r[2] * d.x + c.r[5] * d.y + c.r[8] * d.z};
}
bool toPixel(const CameraIntrinsics& k, const Vec3& c, cv::Point2d& px) {
    if (c.z <= 1e-9) return false;
    px = {k.fx * c.x / c.z + k.cx, k.fy * c.y / c.z + k.cy};
    return true;
}
// The top of the phone's screen as a direction in the sensor image (x right, y down) when the sensor
// image is shown turned clockwise by `rotation`: 90 brings its left edge to the top.
cv::Point2d screenUp(int rotation) {
    switch (((rotation % 360) + 360) % 360) {
    case 90: return {-1, 0};
    case 180: return {0, 1};
    case 270: return {1, 0};
    default: return {0, -1};
    }
}
cv::Rect2d shownPart(const TrickView& v) {
    if (v.shown.width > 0 && v.shown.height > 0) return v.shown;
    return {0, 0, double(v.intrinsics.width), double(v.intrinsics.height)};
}
int64_t holdNs(const TrickFigure& f) { return int64_t(std::llround(f.holdS * 1e9)); }

std::string number(double v) {
    std::ostringstream o;
    o << std::setprecision(6) << v;
    return o.str();
}

double srgbToLinear(double c) { return c <= 0.04045 ? c / 12.92 : std::pow((c + 0.055) / 1.055, 2.4); }

} // namespace

TrickConditions evaluateTrickConditions(const TrickFigure& f, double radius, const TrickView& view) {
    TrickConditions c;
    c.tracking = view.tracking;
    const RigidTransform& camera = view.worldFromCamera;
    const Vec3 d = camera.t - f.centre;
    c.distanceM = portal::length(d);
    if (c.distanceM > 0) c.angleDeg = degrees(angleBetween(d, f.viewDirection));
    // (1) Direction and distance from the figure's centre.
    c.direction = c.angleDeg <= f.toleranceDeg;
    c.distance = c.distanceM >= f.distanceMin && c.distanceM <= f.distanceMax;
    const CameraIntrinsics& k = view.intrinsics;
    const cv::Rect2d shown = shownPart(view);
    const double shortSide = std::min(shown.width, shown.height);
    if (!(k.fx > 0) || !(k.fy > 0) || !(shortSide > 0)) return c;
    const Vec3 centre = inCamera(camera, f.centre);
    cv::Point2d centrePx;
    if (!toPixel(k, centre, centrePx)) return c; // the figure is behind the phone: nothing else holds
    // (3) Aim: the centre's image near the middle of what the phone shows.
    const cv::Point2d aim(shown.x + shown.width / 2, shown.y + shown.height / 2);
    c.aimRatio = std::hypot(centrePx.x - aim.x, centrePx.y - aim.y) / shortSide;
    c.aim = c.aimRatio <= f.aimToleranceRatio;
    // (2) Roll: the figure's up as drawn at its centre against the nearest edge of the phone's screen. The app
    // shows the camera like a window, so it may be held upright, sideways or upside down (2026-10-26: the real
    // player held it sideways and the figures looked upright, 90 degrees off the app's top).
    cv::Point2d tipPx;
    if (toPixel(k, inCamera(camera, f.centre + f.up * (0.01 * std::max(c.distanceM, 0.05))), tipPx)) {
        const cv::Point2d a = tipPx - centrePx, b = screenUp(view.displayRotationDeg);
        if (std::hypot(a.x, a.y) > 1e-9) {
            const double againstTop = degrees(std::atan2(b.x * a.y - b.y * a.x, b.x * a.x + b.y * a.y)); // y down: + is clockwise
            c.rollDeg = againstTop - 90 * std::round(againstTop / 90);
            c.roll = std::abs(c.rollDeg) <= f.rollToleranceDeg;
        }
    }
    // (4) Framing: the bounding sphere inside the shown part with the margin (the planes through the
    // optical centre and the inner edges: inside when the sphere's centre is at least its radius inside
    // each, exact for a pinhole), and its image at least min_size_ratio of the short side.
    if (radius > 0 && c.distanceM > radius) {
        const double m = f.marginRatio * shortSide;
        const double x0 = (shown.x + m - k.cx) / k.fx, x1 = (shown.x + shown.width - m - k.cx) / k.fx;
        const double y0 = (shown.y + m - k.cy) / k.fy, y1 = (shown.y + shown.height - m - k.cy) / k.fy;
        auto inside = [&](const Vec3& n) { return portal::dot(portal::normalized(n), centre) >= radius; };
        c.fits = x1 > x0 && y1 > y0 && centre.z > radius && inside({1, 0, -x0}) && inside({-1, 0, x1}) && inside({0, 1, -y0}) && inside({0, -1, y1});
        const double focal = shown.width <= shown.height ? k.fx : k.fy;
        c.sizeRatio = 2 * focal * std::tan(std::asin(radius / c.distanceM)) / shortSide;
    }
    c.framing = c.fits && c.sizeRatio >= f.minSizeRatio;
    return c;
}

double trickHintStrength(const TrickFigure& f, const TrickView& view) {
    if (!view.tracking) return 0;
    const Vec3 d = view.worldFromCamera.t - f.centre;
    if (portal::length(d) <= 0) return 0;
    const double angle = degrees(angleBetween(d, f.viewDirection));
    return std::clamp((4 * f.toleranceDeg - angle) / (3 * f.toleranceDeg), 0.0, 1.0);
}

std::map<std::string, double> trickBoundingRadii(const TrickGame& game, const std::map<std::string, const MeshData*>& nodes) {
    std::map<std::string, double> out;
    for (const auto& f : game.figures) {
        double r = 0;
        for (const auto& id : f.pieces) {
            const auto found = nodes.find(id);
            if (found == nodes.end() || !found->second) continue;
            const auto& p = found->second->positions;
            for (size_t i = 0; i + 2 < p.size(); i += 3) r = std::max(r, portal::length(Vec3{p[i], p[i + 1], p[i + 2]} - f.centre));
        }
        out[f.id] = r;
    }
    return out;
}

// ---- TrickJudge -------------------------------------------------------------------------------

TrickJudge::TrickJudge(TrickGame game, std::map<std::string, double> boundingRadii, std::set<std::string> cleared)
    : game_(std::move(game)), radii_(std::move(boundingRadii)) {
    for (const auto& id : cleared)
        if (figure(id)) cleared_.insert(id); // figures of an older version of the game are forgotten
}

const TrickFigure* TrickJudge::figure(const std::string& id) const {
    for (const auto& f : game_.figures)
        if (f.id == id) return &f;
    return nullptr;
}

double TrickJudge::boundingRadius(const std::string& id) const {
    const auto found = radii_.find(id);
    return found == radii_.end() ? 0 : found->second;
}

bool TrickJudge::available(const std::string& id) const {
    const TrickFigure* f = figure(id);
    if (!f) return false;
    for (const auto& a : f->after)
        if (!cleared_.count(a)) return false;
    return true;
}

bool TrickJudge::inPlay(const std::string& id) const {
    if (!figure(id) || cleared_.count(id) || !available(id)) return false;
    if (game_.order != "sequential") return true;
    for (const auto& f : game_.figures)
        if (!cleared_.count(f.id)) return f.id == id;
    return false;
}

void TrickJudge::reset() {
    since_.clear();
    lastHeld_.clear();
    cleared_.clear();
}

TrickCycle TrickJudge::update(const TrickView& view) {
    TrickCycle out;
    for (const auto& f : game_.figures) {
        if (!inPlay(f.id)) {
            since_.erase(f.id);
            continue;
        }
        const TrickConditions c = evaluateTrickConditions(f, boundingRadius(f.id), view);
        out.conditions[f.id] = c;
        if (!c.all()) {
            // A hold survives a moment out (kTrickHoldGraceNs): the phone's pose stops for about 0.1 s every half
            // second over this Mac's Wi-Fi (phone-markers.md 10.5), and a held phone's pose wavers at the edges.
            const auto last = lastHeld_.find(f.id);
            if (last == lastHeld_.end() || view.timeNs < last->second || view.timeNs - last->second > kTrickHoldGraceNs) {
                since_.erase(f.id);
                lastHeld_.erase(f.id);
            } else if (out.holding.empty()) {
                out.holding = f.id;
                out.heldS = double(view.timeNs - since_.at(f.id)) * 1e-9;
            }
            continue;
        }
        auto [held, fresh] = since_.emplace(f.id, view.timeNs);
        if (!fresh && view.timeNs < held->second) held->second = view.timeNs; // time went back (a seek in a replay): start again
        lastHeld_[f.id] = view.timeNs;
        const int64_t elapsed = view.timeNs - held->second;
        if (game_.clear == "hold" && elapsed >= holdNs(f)) out.cleared.push_back({f.id, view.timeNs, view.motionTimeNs});
        else if (out.holding.empty()) {
            out.holding = f.id;
            out.heldS = double(elapsed) * 1e-9;
        }
    }
    for (const auto& c : out.cleared) {
        cleared_.insert(c.figureId);
        since_.erase(c.figureId);
        lastHeld_.erase(c.figureId);
    }
    // The hint among the figures still in play after this cycle's clears.
    if (game_.hint == "soft")
        for (const auto& f : game_.figures) {
            if (!inPlay(f.id)) continue;
            const double h = trickHintStrength(f, view);
            if (h > out.hint) {
                out.hint = h;
                out.hintFigure = f.id;
            }
        }
    return out;
}

TrickShotResult TrickJudge::shoot(const TrickView& view) {
    TrickShotResult out;
    if (game_.clear != "shoot") return out;
    out.judged = true;
    double best = std::numeric_limits<double>::infinity();
    for (const auto& f : game_.figures) {
        if (!inPlay(f.id)) continue;
        const TrickConditions c = evaluateTrickConditions(f, boundingRadius(f.id), view);
        if (c.all() && c.aimRatio < best) {
            best = c.aimRatio;
            out.figureId = f.id;
        }
    }
    if (out.figureId.empty()) return out;
    const auto flight = int64_t(std::llround(kTrickArrowS * 1e9));
    out.clear = {out.figureId, view.timeNs + flight, view.motionTimeNs + flight};
    cleared_.insert(out.figureId);
    since_.erase(out.figureId);
    return out;
}

namespace {
// The arrow's progress along its path: fast at first, slowing into the target.
double arrowCurve(double t) {
    t = std::clamp(t, 0.0, 1.0);
    return 1 - (1 - t) * (1 - t) * (1 - t);
}
Particle arrowLight(const TrickShot& s, const Vec3& p, double sizeM, double r, double g, double b, double alpha) {
    Particle q;
    q.positionW = p;
    q.size = float(sizeM);
    q.colour = {float(r), float(g), float(b), float(std::clamp(alpha, 0.0, 1.0))};
    q.faceW = s.eyeW;
    return q;
}
} // namespace

void trickViewAim(const TrickView& view, Vec3& aimW, Vec3& upW) {
    const cv::Rect2d shown = shownPart(view);
    const CameraIntrinsics& k = view.intrinsics;
    const double* r = view.worldFromCamera.r.data();
    auto toWorld = [&](const Vec3& c) { return Vec3{r[0] * c.x + r[1] * c.y + r[2] * c.z, r[3] * c.x + r[4] * c.y + r[5] * c.z, r[6] * c.x + r[7] * c.y + r[8] * c.z}; };
    const double u = shown.x + shown.width / 2, v = shown.y + shown.height / 2;
    aimW = portal::normalized(toWorld({k.fx > 0 ? (u - k.cx) / k.fx : 0, k.fy > 0 ? (v - k.cy) / k.fy : 0, 1}));
    const cv::Point2d up = screenUp(view.displayRotationDeg);
    upW = portal::normalized(toWorld({up.x, up.y, 0}));
}

bool trickShotOver(const TrickShot& s, int64_t motionTimeNs) {
    return double(motionTimeNs - s.motionTimeNs) * 1e-9 > kTrickArrowS + kTrickBurstS;
}

std::vector<Particle> trickArrowParticles(const TrickShot& s, int64_t motionTimeNs) {
    std::vector<Particle> out;
    const double t = double(motionTimeNs - s.motionTimeNs) * 1e-9;
    if (!s.visible || t < 0 || trickShotOver(s, motionTimeNs)) return out;
    const Vec3 path = s.toW - s.fromW;
    // The streak: the head and a tail of lights behind it, each a little later on the same curve.
    if (t <= kTrickArrowS) {
        const double fade = s.stops ? 1.0 : 1.0 - 0.7 * arrowCurve(t / kTrickArrowS); // a miss into the air fades as it goes
        for (int k = 0; k < 12; ++k) {
            const double u = arrowCurve((t - 0.012 * k) / kTrickArrowS);
            if (t - 0.012 * k < 0) break;
            const double w = 1.0 - k / 12.0;
            out.push_back(arrowLight(s, s.fromW + path * u, 0.002 + 0.005 * w, 1.0, 0.96, 0.78, 0.95 * w * fade));
        }
        out.push_back(arrowLight(s, s.fromW + path * arrowCurve(t / kTrickArrowS), 0.016, 1.0, 0.85, 0.45, 0.30 * fade)); // the head's halo
        return out;
    }
    if (!s.stops) return out;
    // The burst: a flash and a ring of sparks spreading in the plane across the arrow (bigger on a hit).
    const double b = (t - kTrickArrowS) / kTrickBurstS, fade = 1 - b;
    const double radius = (s.figureId.empty() ? 0.012 : 0.03) * (1 - (1 - b) * (1 - b));
    out.push_back(arrowLight(s, s.toW, (s.figureId.empty() ? 0.012 : 0.03) * (0.6 + 0.4 * fade), 1.0, 0.92, 0.65, 0.8 * fade * fade));
    Vec3 along = portal::normalized(path);
    Vec3 side = portal::cross(along, Vec3{0, 1, 0});
    if (portal::length(side) < 1e-6) side = portal::cross(along, Vec3{1, 0, 0});
    side = portal::normalized(side);
    const Vec3 up = portal::cross(side, along);
    const int sparks = s.figureId.empty() ? 6 : 14;
    for (int k = 0; k < sparks; ++k) {
        const double a = 2 * kPi * (k + 0.5) / sparks;
        const Vec3 p = s.toW + side * (radius * std::cos(a)) + up * (radius * std::sin(a));
        out.push_back(arrowLight(s, p, 0.004, 1.0, 0.88, 0.5, 0.9 * fade));
    }
    return out;
}

TrickCues trickClearCues(const TrickFigure& f, const TrickClear& clear) {
    TrickCues out;
    for (const auto& id : f.effectMotionIds) out.motion.push_back({id, clear.motionTimeNs});
    for (const auto& id : f.effectSoundIds) out.sound.push_back({id, clear.motionTimeNs});
    return out;
}

std::vector<NodeGlow> trickHintGlows(const TrickFigure& f, double strength) {
    std::vector<NodeGlow> out;
    if (!(strength >= 0.01)) return out;
    const double k = kTrickHintGlow * std::min(strength, 1.0);
    NodeGlow g;
    g.source = "hint";
    const double colour[3] = {1.0, 0.93, 0.72}; // pale gold, sRGB-coded
    for (size_t c = 0; c < 3; ++c) g.add[c] = float(srgbToLinear(colour[c]) * k);
    for (const auto& piece : f.pieces) {
        g.node = piece;
        out.push_back(g);
    }
    return out;
}

std::string trickGameJson(const TrickJudge& judge, const TrickCycle& cycle) {
    const TrickGame& game = judge.game();
    std::ostringstream o;
    o << "{\"order\":" << jsonQuote(game.order) << ",\"hint_mode\":" << jsonQuote(game.hint) << ",\"clear\":" << jsonQuote(game.clear)
      << ",\"found\":" << judge.cleared().size()
      << ",\"total\":" << game.figures.size() << ",\"complete\":" << (judge.complete() ? "true" : "false") << ",\"figures\":[";
    for (size_t i = 0; i < game.figures.size(); ++i) {
        const TrickFigure& f = game.figures[i];
        o << (i ? "," : "") << "{\"id\":" << jsonQuote(f.id) << ",\"title\":" << jsonQuote(f.title) << ",\"found\":" << (judge.cleared().count(f.id) ? "true" : "false")
          << ",\"in_play\":" << (judge.inPlay(f.id) ? "true" : "false") << ",\"hidden\":" << (judge.available(f.id) ? "false" : "true") << '}';
    }
    o << "],\"hint\":{\"figure\":" << (cycle.hintFigure.empty() ? "null" : jsonQuote(cycle.hintFigure)) << ",\"strength\":" << number(cycle.hint) << '}';
    if (cycle.holding.empty()) o << ",\"holding\":null";
    else {
        const TrickFigure* f = judge.figure(cycle.holding);
        o << ",\"holding\":{\"figure\":" << jsonQuote(cycle.holding) << ",\"held_s\":" << number(cycle.heldS) << ",\"hold_s\":" << number(f ? f->holdS : 0) << '}';
    }
    o << ",\"cleared_now\":[";
    for (size_t i = 0; i < cycle.cleared.size(); ++i) o << (i ? "," : "") << jsonQuote(cycle.cleared[i].figureId);
    o << "]}";
    return o.str();
}

// ---- The island changes ------------------------------------------------------------------------

namespace {
// 0 .. 1 with a small overshoot near the end (a pop): the reveal's growth.
double growCurve(double t) {
    if (t <= 0) return 0;
    if (t >= 1) return 1;
    const double c1 = 1.4, c3 = c1 + 1, u = t - 1;
    return std::max(0.0, 1 + c3 * u * u * u + c1 * u * u);
}
double shrinkCurve(double t) {
    if (t <= 0) return 1;
    if (t >= 1) return 0;
    return 1 - t * t * (3 - 2 * t);
}
} // namespace

std::map<std::string, double> trickNodeScales(const TrickGame& game, const std::map<std::string, int64_t>& clearMotionNs, int64_t motionTimeNs) {
    std::map<std::string, double> scale;
    auto clearedAt = [&](const std::string& id) -> std::optional<int64_t> {
        const auto it = clearMotionNs.find(id);
        if (it == clearMotionNs.end()) return std::nullopt;
        return it->second;
    };
    auto since = [&](int64_t at) { return double(motionTimeNs - at) * 1e-9; };
    for (const TrickFigure& f : game.figures) {
        const auto at = clearedAt(f.id);
        for (const auto& node : f.effectReveal) scale[node] = at ? growCurve(since(*at) / kTrickRevealS) : 0.0;
        for (const auto& node : f.effectConceal) scale[node] = at ? shrinkCurve(since(*at) / kTrickConcealS) : 1.0;
        if (f.after.empty()) continue;
        // A hidden figure's pieces grow in at the last clear it waits for.
        std::optional<int64_t> open = std::numeric_limits<int64_t>::min();
        for (const auto& a : f.after) {
            const auto t = clearedAt(a);
            if (!t) {
                open.reset();
                break;
            }
            open = std::max(*open, *t);
        }
        for (const auto& piece : f.pieces) scale[piece] = open ? growCurve(since(*open) / kTrickRevealS) : 0.0;
    }
    return scale;
}

// ---- Progress ---------------------------------------------------------------------------------

std::string defaultTrickProgressPath() {
    const char* state = std::getenv("XDG_STATE_HOME");
    const char* home = std::getenv("HOME");
    const std::filesystem::path base = state && *state ? std::filesystem::path(state) : std::filesystem::path(home ? home : ".") / ".local" / "state";
    return (base / "madoverse" / "trick-progress.json").string();
}

TrickProgressStore::TrickProgressStore(std::string path) : path_(std::move(path)) {
    std::ifstream in(path_, std::ios::binary);
    if (!in) return; // nothing found yet
    std::ostringstream all;
    all << in.rdbuf();
    auto bad = [&](const std::string& message) { throw std::runtime_error(path_ + ": " + message); };
    Json root;
    try {
        root = Json::parse(all.str());
    } catch (const JsonError& e) {
        bad(e.what());
    }
    if (!root.isObject()) bad("expected an object");
    for (const auto& [key, value] : root.members())
        if (key != "schema_version" && key != "packs") bad("unknown key " + key);
    const Json* version = root.find("schema_version");
    if (!version || !version->isNumber() || version->numberText() != "1") bad("schema_version must be 1");
    const Json* packs = root.find("packs");
    if (!packs || !packs->isObject()) bad("packs must be an object");
    const std::regex id("[A-Za-z0-9_][A-Za-z0-9_.-]{0,63}"), digits("[1-9][0-9]{0,17}");
    for (const auto& [packId, versions] : packs->members()) {
        if (!std::regex_match(packId, id) || !versions.isObject()) bad("packs." + packId + " must be versions by number");
        for (const auto& [v, entry] : versions.members()) {
            if (!std::regex_match(v, digits) || !entry.isObject()) bad("packs." + packId + "." + v + " must be an object under a version number");
            for (const auto& [key, value] : entry.members())
                if (key != "found") bad("packs." + packId + "." + v + ": unknown key " + key);
            const Json* found = entry.find("found");
            if (!found || !found->isArray()) bad("packs." + packId + "." + v + ".found must be an array");
            auto& set = found_[packId][std::stoull(v)];
            for (const auto& f : found->items()) {
                if (!f.isString() || !std::regex_match(f.string(), id)) bad("packs." + packId + "." + v + ".found holds figure ids");
                set.insert(f.string());
            }
        }
    }
}

std::set<std::string> TrickProgressStore::found(const std::string& packId, uint64_t version) const {
    const auto p = found_.find(packId);
    if (p == found_.end()) return {};
    const auto v = p->second.find(version);
    return v == p->second.end() ? std::set<std::string>{} : v->second;
}

void TrickProgressStore::markFound(const std::string& packId, uint64_t version, const std::string& figureId) {
    if (found_[packId][version].insert(figureId).second) save();
}

void TrickProgressStore::reset(const std::string& packId, uint64_t version) {
    const auto p = found_.find(packId);
    if (p == found_.end() || !p->second.erase(version)) return;
    if (p->second.empty()) found_.erase(p);
    save();
}

void TrickProgressStore::save() const {
    std::ostringstream o;
    o << "{\"schema_version\":1,\"packs\":{";
    bool firstPack = true;
    for (const auto& [packId, versions] : found_) {
        o << (firstPack ? "" : ",") << jsonQuote(packId) << ":{";
        firstPack = false;
        bool firstVersion = true;
        for (const auto& [version, figures] : versions) {
            o << (firstVersion ? "" : ",") << '"' << version << "\":{\"found\":[";
            firstVersion = false;
            bool first = true;
            for (const auto& f : figures) {
                o << (first ? "" : ",") << jsonQuote(f);
                first = false;
            }
            o << "]}";
        }
        o << '}';
    }
    o << "}}\n";
    const std::filesystem::path p(path_);
    if (p.has_parent_path()) std::filesystem::create_directories(p.parent_path());
    portal::writeFileAtomically(path_, o.str());
}

} // namespace madoverse
