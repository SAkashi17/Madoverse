#pragma once

// Raindrops on the glass (SPEC 6.7 glass_drops, 12.8, F58; the window mode). The drops sit on each
// surface's glass: fixed to the surface (no parallax), the same for every eye. Where they are, how
// large and how they run is a pure function of the content time, the seed and the rain's strength
// (motion.hpp rainStrength): time is cut into 0.5 s slots, and each slot's drops (position, size,
// lifetime, whether and how a large one runs down) come from a hash of the seed, the surface and the
// slot. A running drop follows gravity (W -Y projected on the glass; a level surface has none),
// takes in the drops on its way and leaves small ones behind. No state: every surface, a replay and
// a preview at the same time show the same drops.
#include "madoverse/geometry.hpp"
#include "madoverse/motion.hpp"

#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace madoverse {

// One surface's glass, in mm from its bottom-left corner a: x along b - a, y along c - a.
struct GlassSurface {
    double widthMm = 0, heightMm = 0;
    std::array<double, 2> gravity{0, -1}; // W -Y on the glass (x, y); its length is the slope (0 level .. 1 upright)
    uint64_t key = 0;                     // the surface's own drops: a hash of its id
};
GlassSurface glassSurfaceOf(const portal::Surface& surface);

struct GlassDrop {
    double xMm = 0, yMm = 0;          // centre on the glass
    double radiusMm = 0;              // across the flow
    double stretch = 1;               // along the flow (a running drop is longer)
    std::array<double, 2> flow{0, -1}; // the direction it runs (or would run) on the glass, unit
    double alpha = 1;                 // 0 .. 1: the impact and the drying at the end
    int kind = 0;                     // 0 resting, 1 running, 2 left behind by a running drop
    uint64_t id = 0;                  // the same drop at another time has the same id
};

struct GlassDropsFrame {
    std::vector<GlassDrop> drops;     // at most max_drops: the running ones first, then the largest
    int dropped = 0;                  // more were on the glass than max_drops (SPEC 12.8: shown in the status)
    double strength = 0;              // the rain's strength at that time (rainStrength)
};

// The drops on one surface at a motion time (loop index x timeline + content time, SPEC 6.7).
// userScale: the user's rain (SPEC 2.4; motion.hpp rainStrength): fewer or more drops fall.
GlassDropsFrame evaluateGlassDrops(const MotionEffect& glassDrops, const MotionWind& wind, int64_t timeNs, const GlassSurface& surface,
                                   double userScale = 1);

// The lens of a drop (SPEC 12.8): a water cap whose edge meets the glass at 60 degrees, looked at
// straight on. For a point at (rx, ry) of the drop's normalised radius (|r| <= 1, in the drop's own
// axes), the direction the refracted view leaves the glass towards the scene, as its tangent (dx, dy):
// the drop shows the scene at (point + tangent x virtual depth), upside down and small. The shader
// computes the same in single precision.
std::array<double, 2> glassDropRefraction(double rx, double ry);
constexpr double kGlassDropVirtualDepthMm = 40; // how far behind the glass the drawn picture is taken to be

} // namespace madoverse
