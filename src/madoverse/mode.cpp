#include "madoverse/mode.hpp"

#include <algorithm>
#include <filesystem>
#include <sstream>
#include <stdexcept>

namespace madoverse {
namespace {

[[noreturn]] void bad(const std::string& where, const std::string& what) { throw std::runtime_error(where + ": " + what); }

// Identifiers and the built-in titles never need escaping.
std::string q(const std::string& s) { return '"' + s + '"'; }

} // namespace

const std::vector<ExperienceMode>& builtinExperienceModes() {
    static const std::vector<ExperienceMode> modes{
        // One screen, CG landscapes with motion, sound and raindrops on the glass, drawn for the tracked face.
        {"window", "窓モード", 1, "face", "window", false, "Window",
         "1つの画面で、CGで作った写実的な風景を眺める。雲・水・木・光が少し動き、音が鳴り、ガラスに雨粒が付くこともある。顔の動きに合わせて、窓の向こうが見えてくる。"},
        // Front, side and top screens around a box with a floating island, drawn for the phone camera.
        // At least two (front and side, the user's trial of 2026-10-25); three is the full box.
        {"stereo", "立体視モード", 2, "phone", "stereo", true, "Stereo",
         "前・横・上の画面で囲んだ箱の中に、浮島が浮かぶ。スマートフォンを動かして島をいろいろな角度から見て、岩が重なって図形に見える方向を探す。"},
    };
    return modes;
}

const ExperienceMode* findExperienceMode(const std::string& id) {
    for (const auto& m : builtinExperienceModes())
        if (m.id == id) return &m;
    return nullptr;
}

bool isExperienceMode(const std::string& id) { return findExperienceMode(id) != nullptr; }

const std::vector<std::string>& experienceModeIds() {
    static const std::vector<std::string> ids{"window", "stereo"};
    return ids;
}

PackExperience parsePackExperience(const Json& e) {
    const std::string where = "experience";
    if (!e.isObject()) bad(where, "expected an object");
    for (const auto& [k, v] : e.members()) {
        (void)v;
        if (k == "overrides") bad(where, "\"overrides\" belonged to the 2026-10-23 prototype; a mode has no axes to override (SPEC 6.9)");
        if (k != "mode" && k != "game_file") bad(where, "unknown key \"" + k + "\"");
    }
    const Json* mode = e.find("mode");
    if (!mode) bad(where, "missing \"mode\"");
    if (!mode->isString()) bad(where + ".mode", std::string("expected a string, found ") + jsonTypeName(mode->type()));
    const std::string id = mode->string();
    if (id == "door" || id == "peek" || id == "surround" || id == "trick")
        bad(where + ".mode", "\"" + id + "\" was a mode of the 2026-10-23 prototype; the modes are window and stereo (SPEC 6.9): make the pack again");
    if (!isExperienceMode(id)) bad(where + ".mode", "must be window or stereo");
    PackExperience p;
    p.mode = id;
    p.source = "pack";
    if (const Json* g = e.find("game_file")) {
        if (id != "stereo") bad(where + ".game_file", "only the stereo mode has the game");
        if (!g->isString() || g->string().empty()) bad(where + ".game_file", "expected a path relative to the pack");
        const std::filesystem::path path(g->string());
        if (path.is_absolute()) bad(where + ".game_file", "path must be relative to the pack: " + g->string());
        for (const auto& part : path)
            if (part == "..") bad(where + ".game_file", "path must stay inside the pack: " + g->string());
        p.gameFile = g->string();
    }
    return p;
}

std::string experienceModeJson(const ExperienceMode& m) {
    std::ostringstream out;
    out << "{\"id\":" << q(m.id) << ",\"title\":" << q(m.title) << ",\"title_en\":" << q(m.titleEn) << ",\"description\":" << q(m.description)
        << ",\"surfaces_required\":" << m.requiredSurfaces << ",\"eye_source\":"
        << q(m.eyeSource) << ",\"viewpoint_profile\":" << q(m.viewpointProfile) << ",\"game\":" << (m.game ? "true" : "false") << '}';
    return out.str();
}

} // namespace madoverse
