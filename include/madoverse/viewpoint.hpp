#pragma once

// Depth-axis mode from the content (SPEC 10.6): a pack names its eye_z_mode, or the mode follows
// from how far behind the window the nearest visible geometry is.
#include "madoverse/geometry.hpp"
#include "madoverse/pack.hpp"
#include "madoverse/scene.hpp"
#include "madoverse/tracking.hpp"

#include <limits>
#include <optional>
#include <string>

namespace madoverse {

// d: the shortest distance behind any required surface's plane to geometry (directional
// backgrounds excluded) that some eye of the observation range sees through that surface.
// Occlusion between pieces of geometry is not considered: the nearest point counts even if
// something else hides it, which can only make d smaller (a more cautious mode).
struct WindowDistance {
    bool hasGeometry = false;
    double distanceM = std::numeric_limits<double>::infinity();
    uint64_t pointsTested = 0;
};
WindowDistance nearestVisibleGeometry(const PreparedScene& scene, const Screens& screens, const EyeBox& eyes);

// d >= 1.5 m: fixed, 0.5 m <= d < 1.5 m: smoothed, d < 0.5 m: tracked (thresholds to be tuned).
// No visible geometry (a panorama alone) is infinitely far: fixed.
ZAxisMode zModeForDistance(double distanceM);

struct ZModeChoice {
    ZAxisMode mode = ZAxisMode::tracked;
    std::string source;               // pack | mode | geometry | builtin
    double distanceM = std::numeric_limits<double>::quiet_NaN(); // geometry only
};
// pack and scene null: the built-in foundation lab (geometry checks need the estimated z).
// modeDefault: the eye_z_mode of the window mode's viewpoint profile (runtime viewpoint_profiles.window,
// SPEC 10.6), used when the pack names none, before the geometry.
ZModeChoice chooseZMode(const PackManifest* pack, const PreparedScene* scene, const Screens& screens,
                        std::optional<ZAxisMode> modeDefault = std::nullopt);

} // namespace madoverse
