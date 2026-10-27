// The pure parts of the library's globe (include/madoverse/globe.hpp, ui-design-brief.md 6 C): the
// orthographic projection and its back side, rings and lines on the disc, the hit test, the views,
// the places and the land file (the committed Natural Earth data too). No window, no AppKit.
//   madoverse-globe-test LAND_JSON
#include "madoverse/globe.hpp"

#include <cmath>
#include <fstream>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

using namespace madoverse;

namespace {

int checks = 0;

void expect(bool condition, const std::string& message) {
    ++checks;
    if (!condition) throw std::runtime_error(message);
}
bool near(double a, double b, double eps = 1e-9) { return std::abs(a - b) <= eps; }

void testProjection() {
    const GlobeView v{0, 0};
    DiscPoint d = globeProject({0, 0}, v);
    expect(near(d.x, 0) && near(d.y, 0) && near(d.z, 1), "the view's centre is the middle of the disc, in front");
    d = globeProject({0, 90}, v);
    expect(near(d.x, 1) && near(d.y, 0) && near(d.z, 0), "90 degrees east is the right edge");
    d = globeProject({90, 0}, v);
    expect(near(d.x, 0) && near(d.y, 1), "the north pole is the top edge (y up)");
    expect(globeProject({0, 180}, v).z < -0.99, "the far side is behind");
    expect(globeProject({35.4, 138.7}, {35.4, 138.7}).z > 0.9999, "a place in its own view is in front");
    // Back and forth: every front point comes back to its place.
    const GlobeView tilted{35, 140};
    for (double lat = -80; lat <= 80; lat += 10)
        for (double lon = -170; lon <= 180; lon += 10) {
            const DiscPoint p = globeProject({lat, lon}, tilted);
            if (p.z <= 0.05) continue;
            const auto back = globeUnproject(p.x, p.y, tilted);
            expect(back && near(back->lat, lat, 1e-7) && near(wrapLongitude(back->lon - lon), 0, 1e-7), "unproject undoes project");
        }
    expect(!globeUnproject(0.8, 0.8, tilted), "outside the disc is no place");
    const auto middle = globeUnproject(0, 0, tilted);
    expect(middle && near(middle->lat, 35) && near(middle->lon, 140), "the middle of the disc is the view's centre");
    expect(near(wrapLongitude(190), -170) && near(wrapLongitude(-190), 170) && near(wrapLongitude(540), -180) && near(wrapLongitude(45), 45),
           "longitudes wrap into -180..180");
}

void testRingsAndLines() {
    const GlobeView v{0, 0};
    // A square around the centre: all in front, unchanged.
    const std::vector<double> square = {-10, -10, 10, -10, 10, 10, -10, 10};
    DiscPath r = globeRing(square, v);
    expect(r.size() == 4 && r[0][0] < 0 && r[2][0] > 0, "a ring in front keeps its points");
    // A ring on the far side: nothing to draw.
    const std::vector<double> far = {170, -10, -170, -10, -170, 10, 170, 10};
    expect(globeRing(far, v).empty(), "a ring all behind is not drawn");
    // A ring across the edge: the part in front, closed along the edge where it goes behind.
    const std::vector<double> across = {60, -20, 130, -20, 130, 20, 60, 20};
    r = globeRing(across, v);
    expect(r.size() > 4, "a ring across the edge: its front points, where it crosses, the edge between");
    int onEdge = 0;
    for (const auto& p : r) {
        const double rad = std::hypot(p[0], p[1]);
        expect(rad <= 1 + 1e-9, "a ring's points stay inside the disc");
        if (near(rad, 1, 1e-9)) ++onEdge;
    }
    expect(onEdge >= 2, "where the ring crosses the edge lies on it");
    // A line goes behind and comes back: two runs, pen up behind.
    std::vector<LatLon> equator;
    for (int lon = -180; lon <= 180; lon += 10) equator.push_back({0, double(lon)});
    const auto runs = globePolyline(equator, {0, 0});
    expect(runs.size() == 1 && runs[0].size() == 17, "the equator's front half is one run (-80..80)");
    expect(globePolyline(equator, {0, 180}).size() == 2, "seen from 180 the front half wraps round: two runs");
    expect(globeGraticule({24, 120}).size() > 10 && !globeEquator({24, 120}).empty(), "the graticule and the equator have lines");
    // Seen from 180 the equator's front is two runs at the two ends of -180..180: kept apart, so no
    // line is drawn across the disc between them.
    const auto halves = globeEquator({0, 180});
    expect(halves.size() == 2 && halves[0].back()[0] > 0.9 && halves[1].front()[0] < -0.9, "the equator's runs stay apart");
    for (const auto& run : globeGraticule({24, 120}))
        for (const auto& p : run) expect(std::hypot(p[0], p[1]) <= 1 + 1e-9, "graticule points lie on the disc");
}

void testHitsAndViews() {
    const std::vector<LatLon> places = {{35.4, 138.7}, {34.68, 135.19}, {36.39, 25.46}};
    const GlobeView v = globeFocus(places[0]);
    const DiscPoint fuji = globeProject(places[0], v), kobe = globeProject(places[1], v);
    expect(globeHit(places, v, fuji.x, fuji.y, 0.02) == 0, "a pin is hit where it is");
    expect(globeHit(places, v, kobe.x + 0.005, kobe.y, 0.02) == 1, "the nearest pin within the radius");
    expect(globeHit(places, v, 0.9, -0.9, 0.02) == -1, "nothing where there is no pin");
    const DiscPoint santorini = globeProject(places[2], v);
    expect(santorini.z <= 0.02 && globeHit(places, v, santorini.x, santorini.y, 0.5) != 2, "a pin behind the globe is never hit");
    expect(near(v.lat0, 35.4 * 0.8) && near(v.lon0, 138.7), "the focus is a little above the place");
    expect(near(globeFocus({80, 10}).lat0, 55) && near(globeFocus({-60, 10}).lat0, -10), "the focus's latitude stays within -10..55");
    // Easing across the date line goes the short way.
    GlobeView s = globeStep({0, 170}, {0, -170}, 0.5);
    expect(near(s.lon0, -180) || near(s.lon0, 180), "half way from 170 to -170 is 180, not 0");
    GlobeView e{10, 0};
    for (int i = 0; i < 200; ++i) e = globeStep(e, {40, 100}, 0.12);
    expect(near(e.lat0, 40, 1e-6) && near(e.lon0, 100, 1e-6), "the steps arrive");
    expect(near(globeStep({0, 0}, {50, 50}, 2).lat0, 50), "a rate above 1 is one whole step");
    // Dragging: to the right turns the globe east, down shows the north; the latitude is bounded.
    const GlobeView d = globeDrag({20, 120}, 330, 0, 330);
    expect(near(d.lon0, 21) && near(d.lat0, 20), "a drag of one radius to the right is 99 degrees");
    expect(near(globeDrag({20, 120}, 0, 132, 330).lat0, 53) && near(globeDrag({20, 120}, 0, 10000, 330).lat0, 70) &&
               near(globeDrag({20, 120}, 0, -10000, 330).lat0, -30),
           "a drag downwards shows the north, within -30..70");
    expect(near(globeDrag({0, 0}, 330, 0, 165).lon0, 162), "a smaller globe turns more per point");
    expect(near(globeDrag({20, 120}, 0, 10000, 330, -89, 89).lat0, 89) && near(globeDrag({20, 120}, 0, -10000, 330, -89, 89).lat0, -89),
           "the place picker reaches all but the poles");
}

void testPlaces() {
    expect(placeProblem(35.4, 138.7).empty() && placeProblem(-90, -180).empty() && placeProblem(90, 180).empty(), "places within range");
    expect(!placeProblem(90.01, 0).empty() && !placeProblem(-91, 0).empty() && !placeProblem(0, 180.5).empty() && !placeProblem(0, -181).empty(),
           "out of range is refused");
    expect(!placeProblem(NAN, 0).empty() && !placeProblem(0, INFINITY).empty(), "not a number is refused");
    const LatLon r = roundPlace({35.40987, 138.72612});
    expect(near(r.lat, 35.41) && near(r.lon, 138.73), "places are kept to 0.01 degree");
    expect(placeText({35.4, 138.7}) == "35.40°N 138.70°E", "the text " + placeText({35.4, 138.7}));
    expect(placeText({-33.87, -151.21}) == "33.87°S 151.21°W" && placeText({-0.001, 0}) == "0.00°N 0.00°E", "south, west, no -0.00");
}

void testLand(const std::string& path) {
    const Land small = parseLand(R"({"schema_version":1,"name":"t","version":"1","license":"public domain","rings":[[0,0,10,0,10,10],[-170,-80,170,-80,0,-89.5]]})");
    expect(small.rings.size() == 2 && small.points() == 6 && small.name == "t", "a small land file");
    for (const char* bad : {R"({"schema_version":2,"rings":[]})", R"({"rings":[]})", R"([1,2])", R"({"schema_version":1})",
                            R"({"schema_version":1,"rings":[[0,0,10,0]]})", R"({"schema_version":1,"rings":[[0,0,10,0,10]]})",
                            R"({"schema_version":1,"rings":[[0,0,10,0,181,0]]})", R"({"schema_version":1,"rings":[[0,0,10,0,10,91]]})",
                            R"({"schema_version":1,"rings":[[0,0,10,0,"10",10]]})", R"({"schema_version":1,"rings":[[0,0,10,0,10,10]],)", "not json"}) {
        bool refused = false;
        try {
            parseLand(bad);
        } catch (const std::exception&) {
            refused = true;
        }
        expect(refused, std::string("a bad land file is refused: ") + bad);
    }
    std::string huge = R"({"schema_version":1,"rings":[)";
    for (int i = 0; i < 4001; ++i) huge += std::string(i ? "," : "") + "[0,0,1,0,1,1]";
    huge += "]}";
    bool refused = false;
    try {
        parseLand(huge);
    } catch (const std::exception&) {
        refused = true;
    }
    expect(refused, "too many rings are refused");
    // The committed Natural Earth land (scripts/fetch-natural-earth-land.sh).
    std::ifstream in(path, std::ios::binary);
    std::stringstream all;
    all << in.rdbuf();
    const Land land = parseLand(all.str());
    expect(land.name == "ne_110m_land" && land.version == "5.1.2" && land.rings.size() == 128 && land.points() == 5001,
           "the committed land: 128 rings, 5001 points of Natural Earth 5.1.2 (" + std::to_string(land.rings.size()) + ", " + std::to_string(land.points()) + ")");
    // Land stays land (2026-10-27): seen from anywhere the library's globe turns to, no ring covers most of the disc and
    // all the land together covers less than three quarters of it (land is about 29% of the earth). Carrying hidden
    // points to the edge made North America wind once round the edge from (24N, 120E) and fill the whole disc.
    auto area = [](const DiscPath& p) {
        double a = 0;
        for (size_t i = 0; i < p.size(); ++i) {
            const auto& q = p[(i + 1) % p.size()];
            a += p[i][0] * q[1] - q[0] * p[i][1];
        }
        return std::abs(a) / 2;
    };
    for (double lat0 = -30; lat0 <= 70; lat0 += 25)
        for (double lon0 = -180; lon0 < 180; lon0 += 30) {
            double total = 0;
            bool small = true;
            for (const auto& ring : land.rings) {
                const DiscPath p = globeRing(ring, {lat0, lon0});
                if (p.size() < 3) continue;
                small = small && area(p) < 0.8 * M_PI;
                total += area(p);
            }
            expect(small && total < 0.75 * M_PI, "the land does not cover the disc from (" + std::to_string(lat0) + ", " + std::to_string(lon0) + ")");
        }
    // Japan's main island is land seen from the focus on Mount Fuji: some ring is drawn there.
    const GlobeView v = globeFocus({35.36, 138.73});
    int drawn = 0;
    for (const auto& ring : land.rings)
        if (!globeRing(ring, v).empty()) ++drawn;
    expect(drawn > 20 && drawn < 128, "from Japan a part of the land is in front (" + std::to_string(drawn) + " rings)");
}

} // namespace

int main(int argc, char** argv) {
    try {
        if (argc != 2) throw std::runtime_error("usage: madoverse-globe-test LAND_JSON");
        testProjection();
        testRingsAndLines();
        testHitsAndViews();
        testPlaces();
        testLand(argv[1]);
    } catch (const std::exception& e) {
        std::cerr << "madoverse-globe-test: FAIL: " << e.what() << std::endl;
        return 1;
    }
    std::cout << "madoverse-globe-test: " << checks << " checks passed" << std::endl;
    return 0;
}
