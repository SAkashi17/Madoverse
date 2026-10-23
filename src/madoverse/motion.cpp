#include "madoverse/motion.hpp"

#include "madoverse/json.hpp"
#include "madoverse/pack.hpp"

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <map>
#include <regex>
#include <set>
#include <sstream>
#include <stdexcept>

namespace madoverse {

namespace {

constexpr double kTwoPi = 6.283185307179586;

[[noreturn]] void bad(const std::string& where, const std::string& message) {
    throw std::runtime_error("motion.json " + where + ": " + message);
}

void allowKeys(const Json& o, const std::string& where, std::initializer_list<const char*> keys) {
    if (!o.isObject()) bad(where, "expected an object");
    for (const auto& [k, v] : o.members()) {
        (void)v;
        bool known = false;
        for (const char* key : keys) known = known || k == key;
        if (!known) bad(where, "unknown key \"" + k + "\"");
    }
}

// A pointer (never null) so callers keep no reference that a compiler could suspect of
// pointing into the temporary message argument.
const Json* needed(const Json& o, const char* key, const std::string& where) {
    const Json* v = o.find(key);
    if (!v) bad(where, std::string("missing \"") + key + "\"");
    return v;
}
const Json& need(const Json& o, const char* key, const std::string& where) { return *needed(o, key, where); }

double number(const Json& v, const std::string& where, double lo, double hi) {
    if (!v.isNumber()) bad(where, "expected a number");
    const double x = v.number();
    if (!(x >= lo && x <= hi)) {
        std::ostringstream out;
        out << "must be in [" << lo << ", " << hi << "], found " << x;
        bad(where, out.str());
    }
    return x;
}

std::string text(const Json& v, const std::string& where) {
    if (!v.isString()) bad(where, "expected a string");
    return v.string();
}

std::string identifier(const Json& v, const std::string& where) {
    const std::string s = text(v, where);
    if (!std::regex_match(s, std::regex("[A-Za-z0-9_][A-Za-z0-9_.-]{0,63}"))) bad(where, "invalid identifier \"" + s + "\"");
    return s;
}

std::string relativePath(const Json& v, const std::string& where) {
    const std::string s = text(v, where);
    const std::filesystem::path p(s);
    if (s.empty() || p.is_absolute()) bad(where, "path must be relative to the pack: " + s);
    for (const auto& part : p)
        if (part == "..") bad(where, "path must stay inside the pack: " + s);
    return s;
}

std::string oneOf(const Json& v, const std::string& where, std::initializer_list<const char*> values) {
    const std::string s = text(v, where);
    for (const char* x : values)
        if (s == x) return s;
    std::string list;
    for (const char* x : values) list += std::string(list.empty() ? "" : ", ") + x;
    bad(where, "\"" + s + "\" is not one of " + list);
}

const std::map<std::string, MotionType>& typeNames() {
    static const std::map<std::string, MotionType> names{
        {"sky_drift", MotionType::skyDrift},     {"cloud_shadow", MotionType::cloudShadow}, {"water_ripple", MotionType::waterRipple},
        {"foliage_sway", MotionType::foliageSway}, {"mist", MotionType::mist},              {"particles", MotionType::particles},
        {"light_drift", MotionType::lightDrift}, {"video_patch", MotionType::videoPatch}, {"glass_drops", MotionType::glassDrops},
        {"glow", MotionType::glow}};
    return names;
}

// Deterministic hashing (SplitMix64) for seeds and particle parameters.
uint64_t mix64(uint64_t x) {
    x += 0x9e3779b97f4a7c15ull;
    x = (x ^ (x >> 30)) * 0xbf58476d1ce4e5b9ull;
    x = (x ^ (x >> 27)) * 0x94d049bb133111ebull;
    return x ^ (x >> 31);
}
uint64_t hashText(const std::string& s) {
    uint64_t h = 1469598103934665603ull;
    for (unsigned char c : s) h = (h ^ c) * 1099511628211ull;
    return h;
}
double unit(uint64_t h) { return double(h >> 11) * (1.0 / 9007199254740992.0); } // [0, 1)

// 1D value noise in [0, 1] with smooth interpolation (gusts).
double noise1(double x, uint64_t seed) {
    const double f = std::floor(x);
    const double t = x - f;
    const int64_t i = int64_t(f);
    const double a = unit(mix64(seed ^ uint64_t(i))), b = unit(mix64(seed ^ uint64_t(i + 1)));
    const double s = t * t * (3 - 2 * t);
    return a + (b - a) * s;
}

double srgbToLinear(double c) { return c <= 0.04045 ? c / 12.92 : std::pow((c + 0.055) / 1.055, 2.4); }

double wrap(double x, double period) {
    const double r = std::fmod(x, period);
    return r < 0 ? r + period : r;
}

std::array<double, 2> imageDirection(double deg) {
    // Image direction of a W azimuth: across the window is the image x; into the window reads
    // as a little upwards (towards the horizon).
    const double a = deg * kTwoPi / 360;
    double x = std::sin(a), y = 0.25 * std::cos(a);
    const double n = std::hypot(x, y);
    if (n < 1e-9) return {1, 0};
    return {x / n, y / n};
}

} // namespace

const char* toString(MotionType t) {
    for (const auto& [name, type] : typeNames())
        if (type == t) return name.c_str();
    throw std::invalid_argument("unknown motion type");
}

double windGust(const MotionWind& wind, double timeS) {
    // Occasional, smooth gusts, the same for every effect and sound (SPEC 5.6: one wind).
    const double raw = noise1(timeS * 0.12, mix64(wind.seed) ^ 0x6a5d39eae1163b2bull);
    const double shape = std::clamp((raw - 0.55) / 0.35, 0.0, 1.0);
    return wind.gustStrength * shape * shape * (3 - 2 * shape);
}

const EffectCue* latestCue(const std::vector<EffectCue>& cues, const std::string& id, int64_t timeNs) {
    const EffectCue* best = nullptr;
    for (const auto& c : cues)
        if (c.id == id && c.startNs <= timeNs && (!best || c.startNs >= best->startNs)) best = &c;
    return best;
}

double cueEnvelope(const CueTiming& timing, double s) {
    if (!(s >= 0) || s >= timing.durationS) return 0;
    auto smooth = [](double x) { return x * x * (3 - 2 * x); };
    double k = 1;
    if (timing.fadeInS > 0 && s < timing.fadeInS) k = smooth(s / timing.fadeInS);
    const double left = timing.durationS - s;
    if (timing.fadeOutS > 0 && left < timing.fadeOutS) k = std::min(k, smooth(left / timing.fadeOutS));
    return k;
}

std::array<float, 3> MotionFrame::glowOf(const std::string& node) const {
    std::array<float, 3> sum{0, 0, 0};
    for (const auto& g : glows)
        if (g.node == node)
            for (size_t k = 0; k < 3; ++k) sum[k] += g.add[k];
    return sum;
}

const MotionEffect* MotionSpec::find(const std::string& id) const {
    for (const auto& e : effects)
        if (e.id == id) return &e;
    return nullptr;
}

const MotionEffect* MotionSpec::glassDrops() const {
    for (const auto& e : effects)
        if (e.type == MotionType::glassDrops) return &e;
    return nullptr;
}

double userIntensity(const MotionEffect& g, double userScale) { return std::clamp(g.intensity * std::clamp(userScale, 0.0, kMaxRainScale), 0.0, 1.0); }

double rainStrength(const MotionEffect& g, const MotionWind& wind, double timeS, double userScale) {
    // A smooth swell over about a minute and a half, from the wind's seed: no state, any time.
    const double swell = noise1(timeS / 80.0, mix64(wind.seed) ^ 0x2545f4914f6cdd1dull);
    return userIntensity(g, userScale) * (0.55 + 0.45 * swell);
}

double rainLinkScale(const MotionSpec& m, const std::string& id, double timeS, double userScale) {
    const MotionEffect* g = m.glassDrops();
    if (!g || g->intensity <= 0 || std::find(g->rainLink.begin(), g->rainLink.end(), id) == g->rainLink.end()) return 1;
    return rainStrength(*g, m.wind, timeS, userScale) / g->intensity;
}

MotionSpec parseMotion(const std::string& jsonText) {
    const Json root = Json::parse(jsonText);
    allowKeys(root, "root", {"schema_version", "wind", "effects"});
    if (!need(root, "schema_version", "root").isNumber() || need(root, "schema_version", "root").numberText() != "1")
        bad("schema_version", "must be 1");
    MotionSpec m;
    if (const Json* w = root.find("wind")) {
        allowKeys(*w, "wind", {"direction_deg", "speed", "gust_strength", "seed"});
        if (const Json* v = w->find("direction_deg")) m.wind.directionDeg = number(*v, "wind.direction_deg", -360, 720);
        if (const Json* v = w->find("speed")) m.wind.speed = number(*v, "wind.speed", 0, 1);
        if (const Json* v = w->find("gust_strength")) m.wind.gustStrength = number(*v, "wind.gust_strength", 0, 1);
        if (const Json* v = w->find("seed")) {
            if (!v->isNumber() || !std::regex_match(v->numberText(), std::regex("0|[1-9][0-9]{0,14}"))) bad("wind.seed", "expected a non-negative integer below 10^15");
            m.wind.seed = std::stoull(v->numberText());
        }
    }
    const Json& effects = *needed(root, "effects", "root");
    if (!effects.isArray()) bad("effects", "expected an array");
    std::set<std::string> ids;
    for (size_t i = 0; i < effects.items().size(); ++i) {
        const std::string where = "effects[" + std::to_string(i) + "]";
        const Json& e = effects.items()[i];
        if (!e.isObject()) bad(where, "expected an object");
        MotionEffect x;
        x.id = identifier(need(e, "id", where), where + ".id");
        if (!ids.insert(x.id).second) bad(where + ".id", "duplicate effect id " + x.id);
        const std::string type = text(need(e, "type", where), where + ".type");
        const auto t = typeNames().find(type);
        if (t == typeNames().end()) bad(where + ".type", "unknown type \"" + type + "\" (an unknown motion is an error, never ignored)");
        x.type = t->second;
        auto flag = [&](const char* key, bool& out) {
            if (const Json* v = e.find(key)) {
                if (!v->isBool()) bad(where + "." + key, "expected true or false");
                out = v->boolean();
            }
        };
        auto num = [&](const char* key, double& out, double lo, double hi) {
            if (const Json* v = e.find(key)) out = number(*v, where + "." + key, lo, hi);
        };
        auto nodeKey = [&]() { x.node = identifier(need(e, "node", where), where + ".node"); };
        auto maskKey = [&](bool required) {
            if (const Json* v = e.find("mask")) x.mask = relativePath(*v, where + ".mask");
            else if (required) bad(where, "missing \"mask\"");
        };
        flag("enabled", x.enabled);
        if (e.find("cue") && x.type != MotionType::glow) bad(where + ".cue", "only a glow takes a cue in this version (SPEC 6.7)");
        switch (x.type) {
        case MotionType::skyDrift:
            allowKeys(e, where, {"id", "type", "enabled", "node", "mask", "speed_deg_per_min", "amplitude_px"});
            nodeKey();
            maskKey(true);
            num("speed_deg_per_min", x.speedDegPerMin, 0, 30);
            num("amplitude_px", x.amplitudePx, 0, 16);
            break;
        case MotionType::cloudShadow:
            allowKeys(e, where, {"id", "type", "enabled", "node", "mask", "strength"});
            nodeKey();
            maskKey(false);
            num("strength", x.strength, 0, 0.5);
            break;
        case MotionType::waterRipple:
            allowKeys(e, where, {"id", "type", "enabled", "node", "mask", "amplitude_px", "wavelength_px", "glint", "flow_deg"});
            nodeKey();
            maskKey(true);
            x.amplitudePx = 1.5;
            num("amplitude_px", x.amplitudePx, 0, 8);
            num("wavelength_px", x.wavelengthPx, 4, 256);
            num("glint", x.glint, 0, 1);
            if (const Json* v = e.find("flow_deg")) x.flowDeg = number(*v, where + ".flow_deg", -360, 720);
            break;
        case MotionType::foliageSway:
            allowKeys(e, where, {"id", "type", "enabled", "node", "mask", "amplitude_px", "frequency_hz"});
            nodeKey();
            maskKey(true);
            x.amplitudePx = 3;
            num("amplitude_px", x.amplitudePx, 0, 12);
            num("frequency_hz", x.frequencyHz, 0.05, 3);
            break;
        case MotionType::mist: {
            allowKeys(e, where, {"id", "type", "enabled", "between", "density"});
            const Json& b = *needed(e, "between", where);
            if (!b.isArray() || b.items().size() != 2) bad(where + ".between", "expected [farther layer, nearer layer]");
            x.between = {identifier(b.items()[0], where + ".between[0]"), identifier(b.items()[1], where + ".between[1]")};
            if (x.between[0] == x.between[1]) bad(where + ".between", "two different layers");
            num("density", x.density, 0, 0.5);
            break;
        }
        case MotionType::particles: {
            allowKeys(e, where, {"id", "type", "enabled", "kind", "count", "depth_m", "path"});
            x.kind = oneOf(need(e, "kind", where), where + ".kind", {"birds", "snow", "rain", "petals", "fireflies"});
            const std::map<std::string, std::string> defaultPath{
                {"birds", "soaring"}, {"snow", "falling"}, {"rain", "falling"}, {"petals", "falling"}, {"fireflies", "drifting"}};
            x.path = defaultPath.at(x.kind);
            if (const Json* v = e.find("path")) x.path = oneOf(*v, where + ".path", {"soaring", "gliding", "falling", "drifting"});
            if ((x.kind == "birds") != (x.path == "soaring" || x.path == "gliding")) bad(where + ".path", x.path + " does not suit " + x.kind);
            double count = x.count;
            num("count", count, 1, kMaxParticles);
            if (std::floor(count) != count) bad(where + ".count", "expected an integer");
            x.count = int(count);
            const Json& d = *needed(e, "depth_m", where);
            if (!d.isArray() || d.items().size() != 2) bad(where + ".depth_m", "expected [near, far]");
            x.depthM = {number(d.items()[0], where + ".depth_m[0]", 0.5, 1000), number(d.items()[1], where + ".depth_m[1]", 0.5, 1000)};
            if (!(x.depthM[0] < x.depthM[1])) bad(where + ".depth_m", "near must be below far");
            break;
        }
        case MotionType::lightDrift:
            allowKeys(e, where, {"id", "type", "enabled", "period_min", "amplitude"});
            num("period_min", x.periodMin, 1, 240);
            num("amplitude", x.amplitude, 0, 0.2);
            break;
        case MotionType::glassDrops: {
            allowKeys(e, where, {"id", "type", "enabled", "intensity", "size_mm", "max_drops", "flow", "rain_link"});
            num("intensity", x.intensity, 0, 1);
            if (const Json* v = e.find("size_mm")) {
                if (!v->isArray() || v->items().size() != 2) bad(where + ".size_mm", "expected [smallest, largest] diameter in mm");
                x.sizeMm = {number(v->items()[0], where + ".size_mm[0]", 0.2, 10), number(v->items()[1], where + ".size_mm[1]", 0.2, 10)};
                if (!(x.sizeMm[0] <= x.sizeMm[1])) bad(where + ".size_mm", "the smallest must not exceed the largest");
            }
            double drops = x.maxDrops;
            num("max_drops", drops, 1, 2000);
            if (std::floor(drops) != drops) bad(where + ".max_drops", "expected an integer");
            x.maxDrops = int(drops);
            flag("flow", x.flow);
            if (const Json* v = e.find("rain_link")) {
                if (!v->isArray()) bad(where + ".rain_link", "expected an array of effect and sound ids");
                std::set<std::string> seen;
                for (size_t k = 0; k < v->items().size(); ++k) {
                    const std::string id = identifier(v->items()[k], where + ".rain_link[" + std::to_string(k) + "]");
                    if (!seen.insert(id).second) bad(where + ".rain_link", "\"" + id + "\" twice");
                    x.rainLink.push_back(id);
                }
            }
            break;
        }
        case MotionType::glow: {
            allowKeys(e, where, {"id", "type", "enabled", "nodes", "colour", "strength", "pulse_hz", "cue"});
            const Json& nodes = *needed(e, "nodes", where);
            if (!nodes.isArray() || nodes.items().empty() || nodes.items().size() > 64) bad(where + ".nodes", "expected 1 to 64 node ids");
            std::set<std::string> seen;
            for (size_t k = 0; k < nodes.items().size(); ++k) {
                const std::string id = identifier(nodes.items()[k], where + ".nodes[" + std::to_string(k) + "]");
                if (!seen.insert(id).second) bad(where + ".nodes", "\"" + id + "\" twice");
                x.nodes.push_back(id);
            }
            if (const Json* v = e.find("colour")) {
                if (!v->isArray() || v->items().size() != 3) bad(where + ".colour", "expected [r, g, b], sRGB-coded 0..1");
                for (size_t k = 0; k < 3; ++k) x.colour[k] = number(v->items()[k], where + ".colour[" + std::to_string(k) + "]", 0, 1);
            }
            num("strength", x.glowStrength, 0, 1);
            num("pulse_hz", x.pulseHz, 0, 4);
            if (const Json* c = e.find("cue")) {
                // Runs after each of its cues (a cleared trick-art figure, SPEC 6.10) instead of always.
                allowKeys(*c, where + ".cue", {"duration_s", "fade_in_s", "fade_out_s"});
                CueTiming timing;
                timing.durationS = number(need(*c, "duration_s", where + ".cue"), where + ".cue.duration_s", 0.1, 60);
                if (const Json* v = c->find("fade_in_s")) timing.fadeInS = number(*v, where + ".cue.fade_in_s", 0, 10);
                if (const Json* v = c->find("fade_out_s")) timing.fadeOutS = number(*v, where + ".cue.fade_out_s", 0, 30);
                if (timing.fadeInS + timing.fadeOutS > timing.durationS) bad(where + ".cue", "fade_in_s + fade_out_s exceed duration_s");
                x.cue = timing;
            }
            break;
        }
        case MotionType::videoPatch: {
            allowKeys(e, where, {"id", "type", "enabled", "node", "mask", "asset_id", "rect_px"});
            nodeKey();
            maskKey(true);
            x.assetId = identifier(need(e, "asset_id", where), where + ".asset_id");
            const Json& r = *needed(e, "rect_px", where);
            if (!r.isArray() || r.items().size() != 4) bad(where + ".rect_px", "expected [x0, y0, x1, y1] in plate pixels");
            for (int k = 0; k < 4; ++k) x.rectPx[size_t(k)] = number(r.items()[size_t(k)], where + ".rect_px", 0, 65536);
            if (!(x.rectPx[2] > x.rectPx[0] && x.rectPx[3] > x.rectPx[1])) bad(where + ".rect_px", "empty rectangle");
            break;
        }
        }
        if (x.type == MotionType::glassDrops && m.glassDrops()) bad(where, "one glass_drops per scene");
        m.effects.push_back(x);
    }
    return m;
}

MotionSpec loadMotion(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) throw std::runtime_error("cannot read " + path);
    std::ostringstream all;
    all << in.rdbuf();
    if (all.str().size() > (1u << 20)) throw std::runtime_error("motion.json larger than 1 MiB: " + path);
    return parseMotion(all.str());
}

void checkMotionReferences(const MotionSpec& m, const PackManifest& pack) {
    std::map<std::string, int> perNode;
    int lights = 0, particles = 0;
    auto nodeOf = [&](const std::string& id, const std::string& effect) -> const PackNode& {
        for (const auto& n : pack.nodes)
            if (n.id == id) return n;
        bad("effect " + effect, "unknown node " + id);
    };
    for (const auto& e : m.effects) {
        const std::string where = "effect " + e.id;
        switch (e.type) {
        case MotionType::skyDrift:
        case MotionType::cloudShadow:
        case MotionType::waterRipple:
        case MotionType::foliageSway: {
            const PackNode& n = nodeOf(e.node, e.id);
            const bool background = n.geometry == "infinite_direction_background";
            if (background && e.type != MotionType::skyDrift) bad(where, std::string(toString(e.type)) + " needs a finite layer");
            const PackAsset* main = n.assetId.empty() ? nullptr : pack.asset(n.assetId);
            if (!main || main->kind != "image") bad(where, "moves the image of a layer; node " + n.id + " has no image");
            if (!n.dynamicAssetId.empty()) bad(where, "node " + n.id + " already mixes a video");
            if (!background && ++perNode[n.id] > kMaxEffectsPerNode)
                bad(where, "more than " + std::to_string(kMaxEffectsPerNode) + " effects on node " + n.id);
            break;
        }
        case MotionType::videoPatch: {
            const PackNode& n = nodeOf(e.node, e.id);
            if (n.geometry == "infinite_direction_background") bad(where, "a partial video goes on a finite layer");
            const PackAsset* main = n.assetId.empty() ? nullptr : pack.asset(n.assetId);
            if (!main || main->kind != "image") bad(where, "node " + n.id + " needs an image plate");
            if (!n.dynamicAssetId.empty() || n.uvSpace != "unit") bad(where, "node " + n.id + " already mixes a video");
            const PackAsset* video = pack.asset(e.assetId);
            if (!video || video->kind != "video") bad(where, "asset_id must be a video");
            if (++perNode["video:" + n.id] > 1) bad(where, "one partial video per node");
            break;
        }
        case MotionType::mist:
            for (const auto& id : e.between)
                if (nodeOf(id, e.id).geometry == "infinite_direction_background") bad(where, "mist goes between finite layers");
            break;
        case MotionType::particles: particles += e.count; break;
        case MotionType::lightDrift:
            if (++lights > 1) bad(where, "one light_drift per scene");
            break;
        case MotionType::glow:
            for (const auto& id : e.nodes)
                if (nodeOf(id, e.id).geometry == "infinite_direction_background") bad(where, "a glow lights meshes and layers, not the direction background");
            break;
        case MotionType::glassDrops:
            // rain_link: rain particles here; any other id must be a sound of sound.json (checkSoundReferences).
            for (const auto& id : e.rainLink) {
                const MotionEffect* linked = m.find(id);
                if (linked && (linked->type != MotionType::particles || linked->kind != "rain"))
                    bad(where, "rain_link " + id + " is not a rain particles effect");
                if (!linked && pack.soundFile.empty()) bad(where, "rain_link " + id + " is neither in motion.json nor in sound.json");
            }
            break;
        }
    }
    if (particles > kMaxParticles) bad("effects", "more than " + std::to_string(kMaxParticles) + " particles in all");
}

double maxDisplacementPx(const MotionEffect& e) {
    switch (e.type) {
    case MotionType::skyDrift:
    case MotionType::waterRipple:
    case MotionType::foliageSway: return e.amplitudePx; // the shader clamps the displacement to this length
    default: return 0;
    }
}

MotionFrame evaluateMotion(const MotionSpec& m, int64_t timeNs, const Vec3& eye, const std::string& backgroundNodeId, bool includeDisabled,
                           const std::vector<EffectCue>* cues, double rainScale) {
    MotionFrame f;
    const double t = double(timeNs) * 1e-9;
    f.timeS = t;
    const uint64_t seed = mix64(m.wind.seed);
    f.gust = windGust(m.wind, t);
    const auto dir = imageDirection(m.wind.directionDeg);
    const double seedX = double(mix64(seed ^ 1) % 256), seedY = double(mix64(seed ^ 2) % 256);
    auto offset = [&](double rate, const std::string& id) {
        // Noise lattice offset drifting with the wind, wrapped to the 256-unit period.
        const double extra = double(mix64(seed ^ hashText(id)) % 256);
        const double s = rate * (0.2 + m.wind.speed) * t;
        return std::array<float, 2>{float(wrap(seedX + extra + dir[0] * s, 256)), float(wrap(seedY + extra + dir[1] * s, 256))};
    };
    for (const auto& e : m.effects) {
        if (!e.enabled && !includeDisabled) continue;
        EffectUniform u;
        switch (e.type) {
        case MotionType::waterRipple: {
            std::array<double, 2> k = dir;
            if (e.flowDeg) k = {std::cos(*e.flowDeg * kTwoPi / 360), std::sin(*e.flowDeg * kTwoPi / 360)};
            const auto o = offset(0.08, e.id);
            const double waveHz = 0.25 + 0.5 * m.wind.speed;
            u.type = 1;
            u.a = {float(k[0]), float(k[1]), float(e.amplitudePx), float(e.wavelengthPx)};
            u.b = {float(wrap(waveHz * t, 1)), o[0], o[1], float(e.glint)};
            f.nodeEffects.push_back({e.id, e.node, u});
            break;
        }
        case MotionType::foliageSway: {
            const auto o = offset(0.05, e.id);
            u.type = 2;
            u.a = {float(dir[0]), float(dir[1]), float(e.amplitudePx), 0};
            u.b = {float(wrap(e.frequencyHz * t, 1)), float(f.gust), o[0], o[1]};
            f.nodeEffects.push_back({e.id, e.node, u});
            break;
        }
        case MotionType::skyDrift: {
            const auto o = offset(0.02, e.id);
            u.type = 3;
            u.a = {float(dir[0]), float(dir[1]), float(e.amplitudePx), 0};
            u.b = {o[0], o[1], 0, 0};
            if (e.node != backgroundNodeId) {
                f.nodeEffects.push_back({e.id, e.node, u});
                break;
            }
            // A direction background drifts in longitude with the wind's cross component.
            const double sign = std::sin(m.wind.directionDeg * kTwoPi / 360) >= 0 ? 1.0 : -1.0;
            f.background.active = true;
            f.background.lonOffset = float(wrap(sign * e.speedDegPerMin * (0.5 + m.wind.speed) * t / 60.0, 360.0) / 360.0);
            f.background.warp = {0.0015f, o[0], o[1], 0};
            break;
        }
        case MotionType::cloudShadow: {
            const auto o = offset(0.03, e.id);
            u.type = 4;
            u.a = {float(e.strength), 400, 0, 0};
            u.b = {o[0], o[1], 0, 0};
            f.nodeEffects.push_back({e.id, e.node, u});
            break;
        }
        case MotionType::mist: {
            const auto o = offset(0.04, e.id);
            u.type = 5;
            u.a = {float(e.density), 0, 0, 0};
            u.b = {o[0], o[1], 0, 0};
            f.nodeEffects.push_back({e.id, "mist:" + e.id, u});
            break;
        }
        case MotionType::lightDrift: {
            const double s = std::sin(kTwoPi * wrap(t / (e.periodMin * 60), 1));
            f.lightScale = {float(1 + e.amplitude * s), float(1 + 0.8 * e.amplitude * s), float(1 + 0.5 * e.amplitude * s)};
            break;
        }
        case MotionType::particles: {
            const uint64_t base = mix64(seed ^ hashText(e.id));
            // Rain linked to the glass drops (rain_link) thins out as the rain eases (SPEC 12.8).
            const double share = rainLinkScale(m, e.id, t, rainScale);
            for (int i = 0; i < e.count; ++i) {
                auto h = [&](int k) { return unit(mix64(base ^ (uint64_t(i) << 8) ^ uint64_t(k))); };
                if (share < 1 && h(11) >= share) continue;
                const double az = (h(1) - 0.5) * (kTwoPi * 100 / 360), d = e.depthM[0] + (e.depthM[1] - e.depthM[0]) * h(2);
                Particle p;
                if (e.kind == "birds") {
                    const double el = (5 + 20 * h(3)) * kTwoPi / 360, r = d * 0.06, omega = kTwoPi / (18 + 20 * h(4));
                    const double a = wrap(omega * t + kTwoPi * h(5), kTwoPi) * (e.path == "gliding" ? 0.5 : 1.0);
                    const Vec3 c{eye.x + d * std::sin(az) * std::cos(el), eye.y + d * std::sin(el), eye.z - d * std::cos(az) * std::cos(el)};
                    p.positionW = {c.x + r * std::cos(a), c.y + 0.15 * r * std::sin(2 * a), c.z + r * std::sin(a)};
                    p.size = float(0.012 * d);
                    p.colour = {0.12f, 0.12f, 0.14f, 0.95f};
                } else if (e.kind == "fireflies") {
                    const Vec3 c{eye.x + d * std::sin(az), eye.y - 0.8 + 1.6 * h(3), eye.z - d * std::cos(az)};
                    const double s1 = wrap(0.31 * t + kTwoPi * h(4), kTwoPi), s2 = wrap(0.23 * t + kTwoPi * h(5), kTwoPi),
                                 s3 = wrap(0.17 * t + kTwoPi * h(6), kTwoPi), blink = wrap(1.7 * t + kTwoPi * h(7), kTwoPi);
                    p.positionW = {c.x + 0.5 * std::sin(s1), c.y + 0.3 * std::sin(s2), c.z + 0.5 * std::sin(s3)};
                    p.size = float(0.01 * d + 0.01);
                    p.colour = {1.0f, 0.95f, 0.55f, float(0.35 + 0.65 * (0.5 + 0.5 * std::sin(blink)))};
                } else {
                    // Falling: a band from 1.5 m below to 4 m above the eye, wrapped (the wrap is outside the view).
                    const double speed = e.kind == "rain" ? 6.0 : e.kind == "snow" ? 0.6 : 0.4, band = 5.5;
                    const double y = eye.y + 4 - wrap(speed * t + band * h(3), band);
                    const double sway = e.kind == "rain" ? 0 : 0.3 * std::sin(wrap(0.5 * t + kTwoPi * h(4), kTwoPi));
                    p.positionW = {eye.x + d * std::sin(az) + sway, y, eye.z - d * std::cos(az)};
                    p.size = float(e.kind == "rain" ? 0.004 * d + 0.004 : 0.006 * d + 0.01);
                    p.stretch = e.kind == "rain" ? 8.0f : 1.0f;
                    p.colour = e.kind == "rain" ? std::array<float, 4>{0.75f, 0.78f, 0.82f, 0.55f}
                               : e.kind == "snow" ? std::array<float, 4>{0.97f, 0.97f, 1.0f, 0.9f}
                                                  : std::array<float, 4>{0.96f, 0.76f, 0.82f, 0.9f};
                }
                f.particles.push_back(p);
            }
            break;
        }
        case MotionType::glow: {
            // Steady, or after its latest cue for the cue's duration (SPEC 6.7, 6.10): a function of the
            // time since the cue only, so every surface, a replay and a preview light it alike.
            double since = t, envelope = 1;
            if (e.cue) {
                const EffectCue* c = cues ? latestCue(*cues, e.id, timeNs) : nullptr;
                if (!c) break;
                since = double(timeNs - c->startNs) * 1e-9;
                envelope = cueEnvelope(*e.cue, since);
                if (envelope <= 0) break;
            }
            const double pulse = e.pulseHz > 0 ? 0.875 + 0.125 * std::cos(kTwoPi * wrap(e.pulseHz * since, 1)) : 1; // 0.75 .. 1
            const double k = e.glowStrength * envelope * pulse;
            NodeGlow g;
            g.source = e.id;
            for (size_t c = 0; c < 3; ++c) g.add[c] = float(srgbToLinear(e.colour[c]) * k);
            for (const auto& node : e.nodes) {
                g.node = node;
                f.glows.push_back(g);
            }
            break;
        }
        case MotionType::videoPatch: break; // a dynamic region of its node (prepared with the scene)
        case MotionType::glassDrops: break; // drawn per surface after the scene (glass_drops.hpp)
        }
    }
    return f;
}

} // namespace madoverse
