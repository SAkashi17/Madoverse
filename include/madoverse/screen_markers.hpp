#pragma once

// Markers shown on the screens themselves (the user's decision, 2026-10-26; SPEC 10.7): instead of (or
// besides) printing markers and sticking them around the box, the Window draws an ArUco 4x4 square by
// each of the four corners of every enabled surface (off the seams between screens when asked). Their
// places follow from the surfaces' corners and adjacency (screens JSON), so nothing is measured and the
// layout the pose uses (marker_pose.hpp) is made here.
// The phone finds them like printed ones and sends only their corners (SPEC 13.6).
#include "madoverse/geometry.hpp"
#include "madoverse/marker_pose.hpp"
#include "madoverse/runtime.hpp"

#include <opencv2/core.hpp>

#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace madoverse {

constexpr const char* kScreenMarkerDictionary = "aruco_4x4_50";
using ScreenMarkerSettings = RuntimeConfig::Phone::ScreenMarkers;

// The marker's 4x4 inner cells, row by row from the top, bit 15 first; 1 = white (OpenCV's
// DICT_4X4_50). ids 0..49.
uint16_t screenMarkerBits(int id);

// Where a surface's markers go: one per corner k (0 bottom-left, 1 bottom-right, 2 top-right, 3 top-left),
// its centre (u, v) in metres from the surface's bottom-left along its bottom and left edges, the black
// square insetM in from the corner's two lit edges. With seamGapM set (> 0), off the seams between screens
// (the screens' adjacency with another enabled surface): from a shared edge it keeps seamGapM instead, so a
// corner on one shared edge moves along its other edge, and one on two (where three screens meet) moves in
// from both. The default 0 keeps them in the corners (the user's decision, 2026-10-26: moved, they covered
// the island). Throws when the markers do not fit (their white borders apart).
struct ScreenMarkerSpot {
    int corner = 0;
    double u = 0, v = 0;
};
std::vector<ScreenMarkerSpot> screenMarkerSpots(const Screens& screens, const std::string& surfaceId, const ScreenMarkerSettings& settings);

// Every enabled surface in configuration order (surface n): a marker on each of its screenMarkerSpots,
// id firstId + 4n + corner, upright on the surface (its up and right are the surface's). Throws when they
// do not fit or the ids pass the dictionary.
std::vector<MarkerPlacement> screenMarkerPlacements(const Screens& screens, const ScreenMarkerSettings& settings);
// Which surface each screen marker id is drawn on (the same ids as screenMarkerPlacements).
std::map<int, std::string> screenMarkerSurfaces(const Screens& screens, const ScreenMarkerSettings& settings);

// The printed layout (none when markersPath is empty) and, when enabled, the screen markers: one
// dictionary (aruco_4x4_50), no id twice. Throws when there are no markers at all.
MarkerLayout markerLayoutWithScreens(const Screens& screens, const std::string& markersPath, const ScreenMarkerSettings& settings);

// What a surface shows on its spots (screenMarkerSpots), in its output pixels (x right, y down from the
// top-left): per marker the white border first, then the dark cells (the black frame and the 0 bits).
struct ScreenMarkerRect {
    double x0, y0, x1, y1;
    bool dark;
};
std::vector<ScreenMarkerRect> screenMarkerRects(const portal::Surface& surface, int surfaceIndex, const std::vector<ScreenMarkerSpot>& spots,
                                                const ScreenMarkerSettings& settings);

// Draws them into an 8-bit image of the surface's output size (grey or BGR, y down), as the Window does
// (tests, offline).
void drawScreenMarkers(cv::Mat& image, const portal::Surface& surface, int surfaceIndex, const std::vector<ScreenMarkerSpot>& spots,
                       const ScreenMarkerSettings& settings);

} // namespace madoverse
