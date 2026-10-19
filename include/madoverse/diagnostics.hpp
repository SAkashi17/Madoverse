#pragma once

// Geometry diagnostics (SPEC F08, 12.5 foundation_lab): line geometry fixed in W and a CPU
// reference drawing through one surface. Independent of the GPU renderer, so it can later be
// compared with the raster output.
#include "madoverse/geometry.hpp"

#include <opencv2/core.hpp>

#include <string>
#include <vector>

namespace madoverse {

enum class SegmentKind { ruler, room, seamBar, nearPost, farPost };

struct Segment {
    Vec3 p0, p1;
    SegmentKind kind = SegmentKind::room;
    std::string surfaceId; // non-empty: drawn only through this surface (rulers lie on it)
};

// Per surface: a 5 cm ruler along the bottom and left edges, the active-area outline and a centre
// cross, all on the screen plane. Shared: a 0.25 m grid room around the installation, a post and a
// cross bar 0.35 m behind every adjacency seam (along the reference eye's line of sight), and a near
// (0.05 m) and a far (1.9 m) post behind the anchor.
std::vector<Segment> diagnosticScene(const Screens& screens);

// Draws the scene through `surface` from `eye` (BGR, top row first, output size of the surface).
// Only the parts behind the screen plane are drawn (SPEC 6.2). Throws if the surface is not
// renderable from the eye.
cv::Mat drawDiagnostics(const Screens& screens, const Surface& surface, const Vec3& eye,
                        const std::vector<Segment>& scene);

} // namespace madoverse
