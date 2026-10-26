#pragma once

// Experience modes (SPEC 0.1, 2.4, 6.9; docs/madoverse/modes.md, the user's decision of 2026-10-23):
// only two, built into the Window. The window mode shows CG landscapes on one screen for the
// tracked face; the stereo mode shows a floating island in a box of three screens (front, side,
// top) for the phone camera's optical centre, with the trick-art game. A pack names its mode
// (manifest v4 "experience"); packs of schema_version 2 and 3 are window-mode packs.
#include "madoverse/json.hpp"

#include <string>
#include <vector>

namespace madoverse {

struct ExperienceMode {
    std::string id, title;            // window | stereo
    int requiredSurfaces = 1;         // the least: window 1, stereo 2 (front and side; the full box adds the top)
    std::string eyeSource;            // face (the camera, SPEC 10.1-10.6) | phone (the phone camera, SPEC 10.7)
    std::string viewpointProfile;     // runtime viewpoint_profiles key: the mode's id
    bool game = false;                // the trick-art game (trick.json, SPEC 6.10)
    std::string titleEn, description; // the app's mode screen (ui-design-brief.md 4.5), in SPEC 0.1's words
};

// window, stereo (in that order).
const std::vector<ExperienceMode>& builtinExperienceModes();
const ExperienceMode* findExperienceMode(const std::string& id);
bool isExperienceMode(const std::string& id);
const std::vector<std::string>& experienceModeIds();

// What a pack is shown as. source: pack (manifest v4) | schema (v2 and v3: always window).
struct PackExperience {
    std::string mode = "window";
    std::string source = "schema";
    std::string gameFile;             // stereo: trick.json (relative to the pack; empty: an exhibit without the game)
    const ExperienceMode& definition() const { return *findExperienceMode(mode); }
};

// The manifest's "experience" object: {"mode": "window"} or {"mode": "stereo", "game_file": "trick.json"}.
// Throws "experience...: problem" on anything else, the 2026-10-23 prototype's values (door, peek,
// surround, trick and "overrides") included.
PackExperience parsePackExperience(const Json& experience);

// The built-in modes for /api/v1/status and the app's menus and mode screen: id, title, title_en,
// description, surfaces_required, eye_source, viewpoint_profile, game (no availability: the Window adds it).
std::string experienceModeJson(const ExperienceMode&);

} // namespace madoverse
