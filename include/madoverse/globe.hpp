#pragma once
// The library's globe (Madoverse.app, ui-design-brief.md 6 C, IdeaGlobe.dc.html): an orthographic view
// of the earth, the land it draws (Natural Earth 1:110m, third_party/natural-earth/) and the places of
// the scenes. Pure functions without a window (tested by madoverse-globe-test); the app draws with them.
// A place is personal: nothing here logs one.
#include <array>
#include <optional>
#include <string>
#include <vector>

namespace madoverse {

struct LatLon {
    double lat = 0, lon = 0; // degrees: latitude -90..90 (north +), longitude -180..180 (east +)
};
// The face of the globe shown: the place at the middle of the disc.
struct GlobeView {
    double lat0 = 24, lon0 = 120;
};
// A place on the disc of radius 1: x to the right, y up; on the front when z > 0.
struct DiscPoint {
    double x = 0, y = 0, z = 0;
};

double wrapLongitude(double lon); // into -180..180
DiscPoint globeProject(const LatLon& p, const GlobeView& v);
// The place under a point of the disc, none outside it.
std::optional<LatLon> globeUnproject(double x, double y, const GlobeView& v);

using DiscPath = std::vector<std::array<double, 2>>;
// A ring of land (flat longitude, latitude pairs, closed implicitly) on the disc: clipped to the
// hemisphere in front, each run that goes behind replaced by the disc's edge between where it leaves
// and where it comes back, the shorter way round (2026-10-27: carrying hidden points to the edge along
// their own direction made North America wind once round the edge from (24N, 120E) and fill the whole
// disc, so the even-odd fill turned land into sea). Empty when all of it is behind.
DiscPath globeRing(const std::vector<double>& lonLat, const GlobeView& v);
// A line (a meridian, a parallel) on the disc: the runs on the front, pen up behind.
std::vector<DiscPath> globePolyline(const std::vector<LatLon>& points, const GlobeView& v);
// The graticule of IdeaGlobe.dc.html: meridians every 20 degrees, parallels every 20 degrees to 60
// without the equator (drawn on its own, brighter).
std::vector<DiscPath> globeGraticule(const GlobeView& v);
std::vector<DiscPath> globeEquator(const GlobeView& v);

// The nearest place on the front within radius (disc units) of (x, y); -1 when none.
int globeHit(const std::vector<LatLon>& places, const GlobeView& v, double x, double y, double radius);
// The view that brings a place to the front, a little above it (the design's lat x 0.8 within -10..55).
GlobeView globeFocus(const LatLon& p);
// One eased step towards a target view, the shorter way round in longitude (rate 0..1 per step).
GlobeView globeStep(const GlobeView& from, const GlobeView& target, double rate);
// A drag from a start view: dx to the right and dy downwards, in points, on a globe of radiusPoints
// (the design's 0.3 and 0.25 degrees per point at a radius of 330); the latitude stays within
// latMin..latMax (the library's globe -30..70, the place picker all but the poles).
GlobeView globeDrag(const GlobeView& start, double dxPoints, double dyPoints, double radiusPoints, double latMin = -30, double latMax = 70);
constexpr double kGlobeSpinDegPerS = 1.2; // the idle spin (the design's 0.04 degree per 33 ms); none with reduced motion

// Places as the user sets them: "" when the place is valid, else why not (finite, within range).
std::string placeProblem(double lat, double lon);
LatLon roundPlace(const LatLon& p); // to 0.01 degree (about 1 km): no more is kept
std::string placeText(const LatLon& p); // "35.40°N 138.70°E"

// The land: third_party/natural-earth/ne_110m_land.json (scripts/fetch-natural-earth-land.sh). The file
// is checked as untrusted: schema 1, rings of at least three points, numbers within range, bounded sizes.
struct Land {
    std::string name, version, license;
    std::vector<std::vector<double>> rings; // flat longitude, latitude pairs
    size_t points() const;
};
Land parseLand(const std::string& json); // throws std::runtime_error with the reason

} // namespace madoverse
