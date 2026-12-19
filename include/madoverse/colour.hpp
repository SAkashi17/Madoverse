#pragma once

// The sRGB transfer function (IEC 61966-2-1), shared by the pack checks, the motion effects, the
// procedural meshes and the trick judge. Values are in [0, 1].
#include <cmath>

namespace madoverse {

inline double srgbToLinear(double c) { return c <= 0.04045 ? c / 12.92 : std::pow((c + 0.055) / 1.055, 2.4); }
inline double linearToSrgb(double c) { return c <= 0.0031308 ? 12.92 * c : 1.055 * std::pow(c, 1 / 2.4) - 0.055; }

} // namespace madoverse
