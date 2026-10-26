// The game of a stereo pack (SPEC 6.9, 6.10; M15): reading it in W and the game part of the pack check.
#include "madoverse/trick_pack.hpp"

#include "madoverse/http.hpp"
#include "madoverse/motion.hpp"
#include "madoverse/sound.hpp"
#include "madoverse/trick_judge.hpp"

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <limits>
#include <optional>
#include <sstream>
#include <stdexcept>

namespace madoverse {
namespace fs = std::filesystem;
namespace {

std::string inPack(const PackManifest& p, const std::string& rel) { return p.directory.empty() ? rel : (fs::path(p.directory) / rel).string(); }

std::string readText(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) throw std::runtime_error("cannot read " + path);
    std::ostringstream all;
    all << in.rdbuf();
    if (all.str().size() > (1u << 20)) throw std::runtime_error("larger than 1 MiB: " + path);
    return all.str();
}

std::string number(double v) {
    std::ostringstream o;
    o << std::setprecision(6) << v;
    return o.str();
}

} // namespace

std::map<std::string, const MeshData*> TrickPack::nodes() const {
    std::map<std::string, const MeshData*> out;
    for (const auto& [id, mesh] : meshes) out[id] = &mesh;
    return out;
}

TrickGame trickGameToWorld(const TrickGame& game, const PackManifest& pack) {
    TrickGame w = game;
    for (auto& f : w.figures) {
        f.centre = pack.toWorld(f.centre);
        f.viewDirection = pack.directionToWorld(f.viewDirection);
        f.up = pack.directionToWorld(f.up);
        f.distanceMin *= pack.scale;
        f.distanceMax *= pack.scale;
    }
    return w;
}

TrickShot planTrickShot(const TrickPack& pack, const Screens& screens, const Vec3& eyeW, const Vec3& aimW, const Vec3& upW,
                        const std::string& figureId, const std::map<std::string, double>& nodeScales) {
    TrickShot s;
    s.figureId = figureId;
    s.eyeW = eyeW;
    const Vec3 aim = portal::normalized(aimW);
    // The screen the aim enters from its front, nearest first.
    double enter = std::numeric_limits<double>::infinity();
    Vec3 normal{}, corner{};
    for (const auto& id : screens.requiredSurfaceIds) {
        const Surface* f = findSurface(screens, id);
        if (!f) continue;
        const Vec3 r = f->b - f->a, u = f->c - f->a, n = portal::normalized(portal::cross(r, u));
        const double facing = portal::dot(aim, n);
        if (facing >= -1e-9) continue;
        const double t = portal::dot(f->a - eyeW, n) / facing;
        if (!(t > 0) || t >= enter) continue;
        const Vec3 p = eyeW + aim * t - f->a;
        const double x = portal::dot(p, r) / portal::dot(r, r), y = portal::dot(p, u) / portal::dot(u, u);
        if (x < 0 || x > 1 || y < 0 || y > 1) continue;
        enter = t;
        normal = n;
        corner = f->a;
    }
    if (!std::isfinite(enter)) return s;
    s.visible = true;
    Vec3 down = upW - aim * portal::dot(upW, aim);
    down = portal::length(down) > 1e-9 ? portal::normalized(down) * -1.0 : Vec3{0, 0, 0};
    Vec3 start = portal::normalized(aim + down * 0.18);
    if (portal::dot(start, normal) >= -1e-9) start = aim;
    s.fromW = eyeW + start * (portal::dot(corner - eyeW, normal) / portal::dot(start, normal)) - normal * 0.01;
    // Where it ends: the first mesh it meets (nodes shrunk away by the island changes are not there).
    auto firstHit = [&](const Vec3& from, const Vec3& to) {
        double best = std::numeric_limits<double>::infinity();
        for (const auto& [id, mesh] : pack.meshes) {
            const auto scale = nodeScales.find(id);
            if (scale != nodeScales.end() && scale->second < 0.5) continue;
            best = std::min(best, segmentMeshDistance(from, to, mesh));
        }
        return best;
    };
    const TrickFigure* hit = nullptr;
    for (const auto& f : pack.game.figures)
        if (f.id == figureId) hit = &f;
    if (hit) {
        const Vec3 dir = portal::normalized(hit->centre - eyeW);
        const double facing = portal::dot(dir, normal);
        const Vec3 from = facing < -1e-9 ? eyeW + dir * (portal::dot(corner - eyeW, normal) / facing) : eyeW;
        const double t = firstHit(from, hit->centre);
        s.toW = std::isfinite(t) ? from + dir * std::max(0.0, t - 0.004) : hit->centre;
        s.stops = true;
        return s;
    }
    const Vec3 from = eyeW + aim * enter, far = eyeW + aim * (enter + 0.8);
    const double t = firstHit(from, far);
    s.stops = std::isfinite(t);
    s.toW = s.stops ? from + aim * std::max(0.0, t - 0.004) : far;
    return s;
}

TrickPack loadTrickPack(const PackManifest& p) {
    if (p.experience.gameFile.empty()) throw std::runtime_error("pack " + p.id + " has no game (experience.game_file)");
    TrickPack out;
    out.game = trickGameToWorld(parseTrickJson(readText(inPack(p, p.experience.gameFile))), p);
    for (const auto& n : p.nodes) {
        if (n.geometry == "mesh") {
            MeshData m = fs::path(n.mesh).extension() == ".glb" ? loadGlb(inPack(p, n.mesh)) : loadMeshFile(inPack(p, n.mesh));
            for (size_t i = 0; i + 2 < m.positions.size(); i += 3) {
                const Vec3 w = p.toWorld({m.positions[i], m.positions[i + 1], m.positions[i + 2]});
                m.positions[i] = float(w.x), m.positions[i + 1] = float(w.y), m.positions[i + 2] = float(w.z);
            }
            out.meshes[n.id] = std::move(m);
        } else if (n.geometry == "plane") {
            // A layer hides what is behind it too: two triangles over its corners.
            MeshData m;
            const Vec3 a = p.toWorld(n.corners[0]), b = p.toWorld(n.corners[1]), c = p.toWorld(n.corners[2]);
            for (const Vec3& v : {a, b, c, b + (c - a)}) m.positions.insert(m.positions.end(), {float(v.x), float(v.y), float(v.z)});
            m.indices = {0, 1, 2, 1, 3, 2};
            out.meshes[n.id] = std::move(m);
        }
    }
    out.boundingRadii = trickBoundingRadii(out.game, out.nodes());
    for (const auto& [id, m] : out.meshes) {
        Vec3 lo{1e30, 1e30, 1e30}, hi{-1e30, -1e30, -1e30};
        for (size_t i = 0; i + 2 < m.positions.size(); i += 3) {
            lo = {std::min(lo.x, double(m.positions[i])), std::min(lo.y, double(m.positions[i + 1])), std::min(lo.z, double(m.positions[i + 2]))};
            hi = {std::max(hi.x, double(m.positions[i])), std::max(hi.y, double(m.positions[i + 1])), std::max(hi.z, double(m.positions[i + 2]))};
        }
        if (lo.x <= hi.x) out.nodeCentres[id] = (lo + hi) / 2.0;
    }
    return out;
}

bool TrickPackCheck::ok() const {
    return std::none_of(issues.begin(), issues.end(), [](const PackIssue& i) { return i.severity == "error"; });
}

TrickPackCheck checkTrickPack(const PackManifest& p, const Screens* screens, const TrickCheckOptions& options) {
    TrickPackCheck r;
    auto error = [&](const std::string& where, const std::string& what) { r.issues.push_back({"error", where, what}); };
    auto warn = [&](const std::string& where, const std::string& what) { r.issues.push_back({"warning", where, what}); };
    if (p.experience.gameFile.empty()) {
        if (p.experience.mode == "stereo") warn("experience", "a stereo pack without game_file: an exhibit without the trick-art game");
        return r;
    }
    r.hasGame = true;
    TrickGame game;
    try {
        game = parseTrickJson(readText(inPack(p, p.experience.gameFile)));
    } catch (const std::exception& e) {
        error("game_file", e.what());
        return r;
    }
    // (a) without the geometry: every piece is a mesh or a layer of the manifest.
    for (const auto& f : game.figures)
        for (const auto& id : f.pieces) {
            const auto n = std::find_if(p.nodes.begin(), p.nodes.end(), [&](const PackNode& x) { return x.id == id; });
            if (n == p.nodes.end()) error("figure " + f.id, "(a) piece " + id + " is not a node of the manifest");
            else if (n->geometry == "infinite_direction_background") error("figure " + f.id, "(a) piece " + id + " is the direction background");
        }
    // The island changes: what a clear reveals or conceals is a mesh node (scaled about its centre).
    for (const auto& f : game.figures)
        for (const auto* list : {&f.effectReveal, &f.effectConceal})
            for (const auto& id : *list) {
                const auto n = std::find_if(p.nodes.begin(), p.nodes.end(), [&](const PackNode& x) { return x.id == id; });
                if (n == p.nodes.end()) error("figure " + f.id, "effect: " + id + " is not a node of the manifest");
                else if (n->geometry != "mesh") error("figure " + f.id, "effect: " + id + " must be a mesh node (it grows in or shrinks away)");
            }
    // The effects a clear starts (SPEC 6.10): glow effects with a cue in motion.json, cues in sound.json.
    std::optional<MotionSpec> motion;
    std::optional<SoundSpec> sound;
    try {
        if (!p.motionFile.empty()) motion = loadMotion(inPack(p, p.motionFile));
        if (!p.soundFile.empty()) sound = loadSound(inPack(p, p.soundFile));
    } catch (const std::exception& e) {
        error("game effects", std::string("motion.json or sound.json unreadable: ") + e.what());
    }
    for (const auto& f : game.figures) {
        for (const auto& id : f.effectMotionIds) {
            const MotionEffect* e = motion ? motion->find(id) : nullptr;
            if (!e) error("figure " + f.id, "effect.motion_ids: " + id + " is not an effect of motion.json");
            else if (e->type != MotionType::glow || !e->cue) error("figure " + f.id, "effect.motion_ids: " + id + " must be a glow with a cue (a clear starts it)");
        }
        for (const auto& id : f.effectSoundIds)
            if (!sound || !sound->cue(id)) error("figure " + f.id, "effect.sound_ids: " + id + " is not a cue of sound.json");
    }
    if (!screens) {
        warn("game", "the geometry (b)-(e) needs --screens: not checked");
        return r;
    }
    if (p.experience.mode == "stereo" && screens->requiredSurfaceIds.size() != 3)
        warn("game", "the stereo mode has three required surfaces (SPEC 6.9); these screens have " + std::to_string(screens->requiredSurfaceIds.size()));
    try {
        const TrickPack pack = loadTrickPack(p);
        r.figures = checkTrickGeometry(pack.game, *screens, pack.nodes(), options);
        r.geometryChecked = true;
        for (const auto& c : r.figures)
            for (const auto& problem : c.problems) error("figure " + c.id, problem);
    } catch (const std::exception& e) {
        error("game", std::string("cannot check the geometry: ") + e.what());
    }
    return r;
}

std::string trickPackCheckJson(const TrickPackCheck& c) {
    std::ostringstream o;
    o << "{\"has_game\":" << (c.hasGame ? "true" : "false") << ",\"geometry\":"
      << jsonQuote(c.geometryChecked ? "checked" : c.hasGame ? "not_run" : "no game") << ",\"pass\":" << (c.ok() ? "true" : "false") << ",\"issues\":[";
    for (size_t i = 0; i < c.issues.size(); ++i)
        o << (i ? "," : "") << "{\"severity\":" << jsonQuote(c.issues[i].severity) << ",\"where\":" << jsonQuote(c.issues[i].where)
          << ",\"message\":" << jsonQuote(c.issues[i].message) << '}';
    o << "],\"figures\":[";
    for (size_t i = 0; i < c.figures.size(); ++i) {
        const TrickFigureCheck& f = c.figures[i];
        auto flag = [](bool b) { return b ? "true" : "false"; };
        double offMax = 0;
        for (double v : f.offOverlaps) offMax = std::max(offMax, v);
        o << (i ? "," : "") << "{\"id\":" << jsonQuote(f.id) << ",\"pass\":" << flag(f.pass()) << ",\"surface\":" << jsonQuote(f.surface)
          << ",\"pieces_exist\":" << flag(f.piecesExist) << ",\"visible\":" << flag(f.visible) << ",\"reachable\":" << flag(f.reachable)
          << ",\"scattered_off\":" << flag(f.scatteredOff) << ",\"apart\":" << flag(f.apart) << ",\"holds_inside\":" << flag(f.holdsInside)
          << ",\"framable\":" << flag(f.framable) << ",\"screen_margin_m\":" << number(f.screenMarginM) << ",\"off_overlap_max\":" << number(offMax)
          << ",\"inside_overlap\":" << number(f.insideOverlap) << ",\"edge_overlap\":" << number(f.edgeOverlap)
          << ",\"bounding_radius_m\":" << number(f.boundingRadiusM) << ",\"size_ratio_near\":" << number(f.sizeRatioNear)
          << ",\"size_ratio_far\":" << number(f.sizeRatioFar) << '}';
    }
    o << "]}";
    return o.str();
}

} // namespace madoverse
