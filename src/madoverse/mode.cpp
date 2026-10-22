#include "madoverse/mode.hpp"

#include <algorithm>
#include <cmath>
#include <set>
#include <sstream>
#include <stdexcept>

namespace madoverse {
namespace {

[[noreturn]] void bad(const std::string& where, const std::string& what) { throw std::runtime_error(where + ": " + what); }

const std::vector<std::string> kFrames{"window", "box"};
const std::vector<std::string> kDepths{"far", "near", "mixed"};
const std::vector<std::string> kScales{"life", "miniature"};
const std::vector<std::string> kOrientations{"upright", "gravity"};
const std::vector<std::string> kInputs{"head", "hand", "face"};
const std::vector<std::string> kProfiles{"far", "near", "exact"};

std::string oneOf(const Json& v, const std::string& where, const std::vector<std::string>& values) {
    if (!v.isString()) bad(where, std::string("expected a string, found ") + jsonTypeName(v.type()));
    if (std::find(values.begin(), values.end(), v.string()) == values.end()) {
        std::string list;
        for (const auto& s : values) list += (list.empty() ? "" : ", ") + s;
        bad(where, "must be one of " + list);
    }
    return v.string();
}

int surfaceCount(const Json& v, const std::string& where) {
    if (!v.isNumber() || std::floor(v.number()) != v.number() || v.number() < 1 || v.number() > 4) bad(where, "must be an integer 1..4");
    return int(v.number());
}

// Identifiers, axis values and the built-in titles never need escaping.
std::string q(const std::string& s) { return '"' + s + '"'; }

} // namespace

const std::vector<ExperienceMode>& builtinExperienceModes() {
    static const std::vector<ExperienceMode> modes{
        // Far landscapes through an upright window; only near things (a railing) show parallax.
        {"door", "どこでもドア", {"window", "mixed", "life", "upright", {"head"}, 1, 1, "far"}},
        // A miniature in a box a few cm to 30 cm behind the glass, level for the lid, parts to grab.
        {"peek", "ミニチュア", {"box", "near", "miniature", "gravity", {"head", "hand"}, 1, 1, "near"}},
        // An object seen around through two or more surfaces (motion parallax, not binocular stereo).
        {"surround", "まわり込み", {"box", "near", "miniature", "gravity", {"head"}, 2, 2, "near"}},
        // A miniature turned by hand until a figure that holds from one angle only appears.
        {"trick", "トリックアート", {"box", "near", "miniature", "gravity", {"head", "hand"}, 1, 1, "near"}},
    };
    return modes;
}

const ExperienceMode* findExperienceMode(const std::string& id) {
    for (const auto& m : builtinExperienceModes())
        if (m.id == id) return &m;
    return nullptr;
}

bool isViewpointProfile(const std::string& name) { return std::find(kProfiles.begin(), kProfiles.end(), name) != kProfiles.end(); }
const std::vector<std::string>& viewpointProfileNames() { return kProfiles; }

bool PackExperience::hasInput(const std::string& input) const {
    return std::find(axes.inputs.begin(), axes.inputs.end(), input) != axes.inputs.end();
}

PackExperience parsePackExperience(const Json& e) {
    const std::string where = "experience";
    if (!e.isObject()) bad(where, "expected an object");
    for (const auto& [k, v] : e.members())
        if (k != "mode" && k != "overrides") bad(where, "unknown key \"" + k + "\"");
    const Json* modeId = e.find("mode");
    if (!modeId) bad(where, "missing \"mode\"");
    std::vector<std::string> ids;
    for (const auto& m : builtinExperienceModes()) ids.push_back(m.id);
    const ExperienceMode* mode = findExperienceMode(oneOf(*modeId, where + ".mode", ids));
    PackExperience p;
    p.mode = mode->id;
    p.source = "pack";
    p.axes = mode->axes;
    const Json* o = e.find("overrides");
    if (!o) return p;
    const std::string ow = where + ".overrides";
    if (!o->isObject()) bad(ow, "expected an object");
    for (const auto& [k, v] : o->members()) {
        const std::string at = ow + "." + k;
        if (k == "frame") p.axes.frame = oneOf(v, at, kFrames);
        else if (k == "depth") p.axes.depth = oneOf(v, at, kDepths);
        else if (k == "scale") p.axes.scale = oneOf(v, at, kScales);
        else if (k == "orientation") p.axes.orientation = oneOf(v, at, kOrientations);
        else if (k == "viewpoint_profile") p.axes.viewpointProfile = oneOf(v, at, kProfiles);
        else if (k == "inputs") {
            if (!v.isArray()) bad(at, "expected an array");
            std::vector<std::string> inputs;
            std::set<std::string> seen;
            for (size_t i = 0; i < v.items().size(); ++i) {
                const std::string in = oneOf(v.items()[i], at + "[" + std::to_string(i) + "]", kInputs);
                if (!seen.insert(in).second) bad(at, "\"" + in + "\" twice");
                inputs.push_back(in);
            }
            if (!seen.count("head")) bad(at, "must include \"head\" (the eye is always followed)");
            p.axes.inputs = inputs;
        } else if (k == "surfaces") {
            if (!v.isObject()) bad(at, "expected an object");
            for (const auto& [sk, sv] : v.members()) {
                if (sk == "min") p.axes.minSurfaces = surfaceCount(sv, at + ".min");
                else if (sk == "recommended") p.axes.recommendedSurfaces = surfaceCount(sv, at + ".recommended");
                else bad(at, "unknown key \"" + sk + "\"");
            }
            if (p.axes.recommendedSurfaces < p.axes.minSurfaces) {
                if (v.find("recommended")) bad(at, "recommended must not be below min");
                p.axes.recommendedSurfaces = p.axes.minSurfaces;
            }
        } else bad(ow, "unknown axis \"" + k + "\"");
    }
    return p;
}

PackExperience inferPackExperience(bool turnWithLid, bool screenClippedBox, bool grabbablePart) {
    PackExperience p;
    p.mode = turnWithLid && (screenClippedBox || grabbablePart) ? "peek" : "door";
    p.source = "inferred";
    p.axes = findExperienceMode(p.mode)->axes;
    return p;
}

std::string experienceAxesJson(const ExperienceAxes& a) {
    std::ostringstream out;
    out << "{\"frame\":" << q(a.frame) << ",\"depth\":" << q(a.depth) << ",\"scale\":" << q(a.scale) << ",\"orientation\":" << q(a.orientation)
        << ",\"inputs\":[";
    for (size_t i = 0; i < a.inputs.size(); ++i) out << (i ? "," : "") << q(a.inputs[i]);
    out << "],\"surfaces\":{\"min\":" << a.minSurfaces << ",\"recommended\":" << a.recommendedSurfaces << "},\"viewpoint_profile\":"
        << q(a.viewpointProfile) << '}';
    return out.str();
}

std::string experienceModesJson() {
    std::ostringstream out;
    out << '[';
    const auto& modes = builtinExperienceModes();
    for (size_t i = 0; i < modes.size(); ++i)
        out << (i ? "," : "") << "{\"id\":" << q(modes[i].id) << ",\"title\":" << q(modes[i].title) << ",\"axes\":" << experienceAxesJson(modes[i].axes) << '}';
    out << ']';
    return out.str();
}

} // namespace madoverse
