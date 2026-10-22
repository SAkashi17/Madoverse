#pragma once

// Experience modes (docs/madoverse/modes.md, 2026-10-23): a mode is a preset of how a scene is
// shown - its frame, depth, scale, orientation, inputs, surfaces and viewpoint profile. The
// presets are built into the Window; a pack names one (manifest v4 "experience") and may override
// some axes. Packs of schema_version 2 and 3 have none: the mode is inferred from their shape.
#include "madoverse/json.hpp"

#include <string>
#include <vector>

namespace madoverse {

struct ExperienceAxes {
    std::string frame;            // window | box
    std::string depth;            // far | near | mixed
    std::string scale;            // life | miniature
    std::string orientation;      // upright (turn_with_lid false) | gravity (level for the lid)
    std::vector<std::string> inputs; // head (always), hand, face
    int minSurfaces = 1, recommendedSurfaces = 1;
    std::string viewpointProfile; // far | near | exact (runtime viewpoint_profiles)
};

struct ExperienceMode {
    std::string id, title;
    ExperienceAxes axes;
};

// door, peek, surround, trick (in that order).
const std::vector<ExperienceMode>& builtinExperienceModes();
const ExperienceMode* findExperienceMode(const std::string& id);
bool isViewpointProfile(const std::string& name);
const std::vector<std::string>& viewpointProfileNames();

// What a pack is shown as. source: pack (manifest v4) | inferred (v2, v3).
struct PackExperience {
    std::string mode = "door";
    std::string source = "inferred";
    ExperienceAxes axes;
    bool hasInput(const std::string& input) const;
};

// The manifest's "experience" object: {"mode": ID, "overrides": {AXIS: VALUE, ...}}. Throws
// "manifest.experience...: problem" on an unknown mode, axis or value.
PackExperience parsePackExperience(const Json& experience);
// v2/v3: turn_with_lid false -> door; a screen-clipped box or a grabbable part -> peek; else door.
PackExperience inferPackExperience(bool turnWithLid, bool screenClippedBox, bool grabbablePart);

std::string experienceAxesJson(const ExperienceAxes&);
// GET-style list of the built-in modes, for /api/v1/status and the app's menus.
std::string experienceModesJson();

} // namespace madoverse
