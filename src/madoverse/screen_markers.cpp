#include "madoverse/screen_markers.hpp"

#include <opencv2/imgproc.hpp>

#include <algorithm>
#include <cmath>
#include <set>
#include <stdexcept>
#include <string>

namespace madoverse {
namespace {

// DICT_4X4_50, generated once from OpenCV's dictionary (arucoCells, 2026-10-26) and fixed here so the
// Window draws the markers without OpenCV's ArUco (Ubuntu's OpenCV 4.6 keeps it in contrib).
constexpr uint16_t kBits[50] = {
    0xb532, 0x0f9a, 0x332d, 0x9946, 0x549e, 0x79cd, 0x9e2e, 0xc4f2, 0xfeda, 0xcf56,
    0xf991, 0x11a7, 0x0eb7, 0x2a0f, 0x24b1, 0x263e, 0x4665, 0x6600, 0x6c5e, 0x76af,
    0x868b, 0xb02b, 0xccd5, 0xdd82, 0xfe47, 0x9471, 0xace4, 0xa554, 0x2123, 0x346f,
    0x4415, 0x57b2, 0x9ecf, 0xf0cb, 0x08ae, 0x0929, 0x1875, 0x04ff, 0x0df6, 0x1c5a,
    0x1718, 0x2a28, 0x328c, 0x38b2, 0x24e8, 0x2eeb, 0x2d3f, 0x4b64, 0x502e, 0x5013,
};

struct SurfaceAxes {
    Vec3 origin, right, up; // bottom-left, unit along the bottom edge, unit along the left edge
    double width = 0, height = 0;
};

SurfaceAxes axesOf(const portal::Surface& s) {
    SurfaceAxes a;
    a.origin = s.a;
    a.width = portal::length(s.b - s.a);
    a.height = portal::length(s.c - s.a);
    if (!(a.width > 0 && a.height > 0)) throw std::runtime_error("surface " + s.id + ": no size");
    a.right = (s.b - s.a) / a.width;
    a.up = (s.c - s.a) / a.height;
    return a;
}

} // namespace

uint16_t screenMarkerBits(int id) {
    if (id < 0 || id >= 50) throw std::runtime_error("aruco_4x4_50 has ids 0..49");
    return kBits[id];
}

std::vector<ScreenMarkerSpot> screenMarkerSpots(const Screens& screens, const std::string& surfaceId, const ScreenMarkerSettings& m) {
    const Surface* surface = findSurface(screens, surfaceId);
    if (!surface) throw std::runtime_error("screen markers: no surface " + surfaceId);
    const SurfaceAxes a = axesOf(*surface);
    auto enabled = [&](const std::string& id) {
        const Surface* s = findSurface(screens, id);
        return s && s->enabled;
    };
    std::set<std::string> shared; // its edges beside another screen
    for (const auto& j : screens.layout.adjacency) {
        if (!enabled(j.surfaceA) || !enabled(j.surfaceB)) continue; // no screen beside it now
        if (j.surfaceA == surfaceId) shared.insert(j.edgeA);
        if (j.surfaceB == surfaceId) shared.insert(j.edgeB);
    }
    // From an edge to the marker's centre: by the lit edge, or seamGapM off a seam when set (off both where three
    // screens meet: those markers are the nearest to a viewer at the box's corner; left out, the pose suffers beyond 50 cm).
    auto from = [&](const char* edge) { return (shared.count(edge) && m.seamGapM > 0 ? m.seamGapM : m.insetM) + m.sizeM / 2; };
    std::vector<ScreenMarkerSpot> spots;
    for (int k = 0; k < 4; ++k) {
        const char* side = k == 0 || k == 3 ? "left" : "right";
        const char* end = k < 2 ? "bottom" : "top";
        const double du = from(side), dv = from(end);
        spots.push_back({k, k == 0 || k == 3 ? du : a.width - du, k < 2 ? dv : a.height - dv});
    }
    // Inside the lit area and the white borders (size / 6 around each black square) apart.
    const double half = m.sizeM / 2, apart = m.sizeM * 4 / 3;
    for (size_t i = 0; i < spots.size(); ++i) {
        bool fits = spots[i].u - half >= m.insetM - 1e-9 && spots[i].u + half <= a.width - m.insetM + 1e-9 && spots[i].v - half >= m.insetM - 1e-9 &&
                    spots[i].v + half <= a.height - m.insetM + 1e-9;
        for (size_t j = 0; j < i; ++j)
            fits = fits && (std::abs(spots[i].u - spots[j].u) >= apart - 1e-9 || std::abs(spots[i].v - spots[j].v) >= apart - 1e-9);
        if (!fits)
            throw std::runtime_error("surface " + surfaceId + " is too small for screen markers of " + std::to_string(m.sizeM) + " m (inset " +
                                     std::to_string(m.insetM) + " m, seam gap " + std::to_string(m.seamGapM) + " m)");
    }
    return spots;
}

std::vector<MarkerPlacement> screenMarkerPlacements(const Screens& screens, const ScreenMarkerSettings& settings) {
    std::vector<MarkerPlacement> out;
    int n = 0;
    static const char* corner[4] = {"bottom-left", "bottom-right", "top-right", "top-left"};
    for (const auto& s : screens.layout.surfaces) {
        if (!s.enabled) continue;
        const SurfaceAxes a = axesOf(s);
        for (const ScreenMarkerSpot& spot : screenMarkerSpots(screens, s.id, settings)) {
            const int id = settings.firstId + 4 * n + spot.corner;
            if (id >= 50) throw std::runtime_error("screen markers: id " + std::to_string(id) + " is past aruco_4x4_50 (first_id or fewer surfaces)");
            const Vec3 c = a.origin + a.right * spot.u + a.up * spot.v;
            const double h = settings.sizeM / 2;
            MarkerPlacement p;
            p.id = id;
            p.label = "screen " + s.id + " " + corner[spot.corner];
            // ArUco's order: top-left, top-right, bottom-right, bottom-left of the upright marker.
            p.corners = {c - a.right * h + a.up * h, c + a.right * h + a.up * h, c + a.right * h - a.up * h, c - a.right * h - a.up * h};
            out.push_back(p);
        }
        ++n;
    }
    return out;
}

std::map<int, std::string> screenMarkerSurfaces(const Screens& screens, const ScreenMarkerSettings& settings) {
    std::map<int, std::string> out;
    int n = 0;
    for (const auto& s : screens.layout.surfaces) {
        if (!s.enabled) continue;
        for (const ScreenMarkerSpot& spot : screenMarkerSpots(screens, s.id, settings)) out[settings.firstId + 4 * n + spot.corner] = s.id;
        ++n;
    }
    return out;
}

MarkerLayout markerLayoutWithScreens(const Screens& screens, const std::string& markersPath, const ScreenMarkerSettings& settings) {
    MarkerLayout layout;
    if (!markersPath.empty()) layout = loadMarkerLayout(markersPath);
    if (settings.enabled) {
        if (layout.markers.empty()) {
            layout.schemaVersion = 1;
            layout.dictionary = kScreenMarkerDictionary;
            // As good as the screens' corners they come from.
            const std::string& status = screens.layout.calibrationStatus;
            layout.calibrationStatus = status == "measured" || status == "calibrated" ? "measured" : "sample";
        } else if (layout.dictionary != kScreenMarkerDictionary) {
            throw std::runtime_error(std::string("the screen markers are ") + kScreenMarkerDictionary + " but the printed layout is " + layout.dictionary);
        }
        for (auto& m : screenMarkerPlacements(screens, settings)) {
            if (layout.find(m.id)) throw std::runtime_error("screen marker id " + std::to_string(m.id) + " is also a printed marker (phone.screen_markers.first_id)");
            layout.markers.push_back(std::move(m));
        }
    }
    if (layout.markers.empty()) throw std::runtime_error("no markers: phone.markers names no layout and phone.screen_markers is off");
    return layout;
}

std::vector<ScreenMarkerRect> screenMarkerRects(const portal::Surface& surface, int surfaceIndex, const std::vector<ScreenMarkerSpot>& spots,
                                                const ScreenMarkerSettings& settings) {
    const SurfaceAxes a = axesOf(surface);
    const double sx = surface.outputWidth / a.width, sy = surface.outputHeight / a.height; // pixels per metre
    const double cell = settings.sizeM / 6;                                                 // 4 bits and a black frame
    std::vector<ScreenMarkerRect> out;
    for (const ScreenMarkerSpot& spot : spots) {
        const uint16_t bits = screenMarkerBits(settings.firstId + 4 * surfaceIndex + spot.corner);
        const double left = spot.u - settings.sizeM / 2;                // metres from the left edge
        const double top = a.height - (spot.v + settings.sizeM / 2);    // metres from the top edge
        auto rect = [&](double x0, double y0, double x1, double y1, bool dark) { out.push_back({x0 * sx, y0 * sy, x1 * sx, y1 * sy, dark}); };
        rect(left - cell, top - cell, left + settings.sizeM + cell, top + settings.sizeM + cell, false); // the white border
        for (int r = 0; r < 6; ++r)
            for (int c = 0; c < 6; ++c) {
                const bool frame = r == 0 || c == 0 || r == 5 || c == 5;
                const bool white = !frame && ((bits >> (15 - ((r - 1) * 4 + (c - 1)))) & 1u);
                if (!white) rect(left + c * cell, top + r * cell, left + (c + 1) * cell, top + (r + 1) * cell, true);
            }
    }
    return out;
}

void drawScreenMarkers(cv::Mat& image, const portal::Surface& surface, int surfaceIndex, const std::vector<ScreenMarkerSpot>& spots,
                       const ScreenMarkerSettings& settings) {
    if (image.cols != surface.outputWidth || image.rows != surface.outputHeight)
        throw std::runtime_error("drawScreenMarkers: the image is not the surface's output size");
    for (const auto& r : screenMarkerRects(surface, surfaceIndex, spots, settings)) {
        // The same pixels the GPU fills: centres inside the rectangle (top-left rule).
        const int x0 = int(std::ceil(r.x0 - 0.5)), x1 = int(std::ceil(r.x1 - 0.5)), y0 = int(std::ceil(r.y0 - 0.5)), y1 = int(std::ceil(r.y1 - 0.5));
        const cv::Rect box = cv::Rect(x0, y0, x1 - x0, y1 - y0) & cv::Rect(0, 0, image.cols, image.rows);
        image(box).setTo(cv::Scalar::all(r.dark ? 0 : 255));
    }
}

} // namespace madoverse
