#include "madoverse/globe.hpp"

#include "madoverse/json.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <stdexcept>

namespace madoverse {

namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr double kDeg = kPi / 180;
constexpr double kFront = 1e-9; // in front of the globe (a point on its very edge is not)

double clampTo(double v, double lo, double hi) { return std::max(lo, std::min(hi, v)); }

} // namespace

double wrapLongitude(double lon) {
    if (!std::isfinite(lon)) return 0;
    double w = std::fmod(lon + 180, 360);
    if (w < 0) w += 360;
    return w - 180;
}

// The orthographic projection (Snyder, Map Projections, 20), y up.
DiscPoint globeProject(const LatLon& p, const GlobeView& v) {
    const double phi = p.lat * kDeg, lam = (p.lon - v.lon0) * kDeg, phi0 = v.lat0 * kDeg;
    return {std::cos(phi) * std::sin(lam), std::cos(phi0) * std::sin(phi) - std::sin(phi0) * std::cos(phi) * std::cos(lam),
            std::sin(phi0) * std::sin(phi) + std::cos(phi0) * std::cos(phi) * std::cos(lam)};
}

std::optional<LatLon> globeUnproject(double x, double y, const GlobeView& v) {
    const double rho = std::hypot(x, y);
    if (!(rho <= 1)) return std::nullopt;
    if (rho < 1e-12) return LatLon{v.lat0, wrapLongitude(v.lon0)};
    const double c = std::asin(rho), phi0 = v.lat0 * kDeg;
    const double lat = std::asin(clampTo(std::cos(c) * std::sin(phi0) + y * std::sin(c) * std::cos(phi0) / rho, -1, 1));
    const double lon = v.lon0 * kDeg + std::atan2(x * std::sin(c), rho * std::cos(c) * std::cos(phi0) - y * std::sin(c) * std::sin(phi0));
    return LatLon{lat / kDeg, wrapLongitude(lon / kDeg)};
}

DiscPath globeRing(const std::vector<double>& lonLat, const GlobeView& v) {
    DiscPath out;
    bool front = false;
    std::array<double, 2> last{1, 0};
    for (size_t i = 0; i + 1 < lonLat.size(); i += 2) {
        const DiscPoint d = globeProject({lonLat[i + 1], lonLat[i]}, v);
        if (d.z > kFront) {
            front = true;
            out.push_back({d.x, d.y});
            last = {d.x, d.y};
            continue;
        }
        const double r = std::hypot(d.x, d.y);
        if (r > 1e-9) last = {d.x / r, d.y / r}; // onto the edge, in its own direction
        out.push_back(last);
    }
    if (!front) out.clear();
    return out;
}

std::vector<DiscPath> globePolyline(const std::vector<LatLon>& points, const GlobeView& v) {
    std::vector<DiscPath> out;
    DiscPath run;
    auto finish = [&] {
        if (run.size() >= 2) out.push_back(run);
        run.clear();
    };
    for (const auto& p : points) {
        const DiscPoint d = globeProject(p, v);
        if (d.z > kFront) run.push_back({d.x, d.y});
        else finish();
    }
    finish();
    return out;
}

std::vector<DiscPath> globeGraticule(const GlobeView& v) {
    std::vector<DiscPath> out;
    for (int lon = -180; lon < 180; lon += 20) {
        std::vector<LatLon> m;
        for (int lat = -84; lat <= 84; lat += 4) m.push_back({double(lat), double(lon)});
        for (auto& run : globePolyline(m, v)) out.push_back(std::move(run));
    }
    for (int lat = -60; lat <= 60; lat += 20) {
        if (lat == 0) continue;
        std::vector<LatLon> p;
        for (int lon = -180; lon <= 180; lon += 4) p.push_back({double(lat), double(lon)});
        for (auto& run : globePolyline(p, v)) out.push_back(std::move(run));
    }
    return out;
}

std::vector<DiscPath> globeEquator(const GlobeView& v) {
    std::vector<LatLon> e;
    for (int lon = -180; lon <= 180; lon += 4) e.push_back({0, double(lon)});
    return globePolyline(e, v); // runs apart: never a line across the disc between them
}

int globeHit(const std::vector<LatLon>& places, const GlobeView& v, double x, double y, double radius) {
    int best = -1;
    double bestD = radius * radius;
    for (size_t i = 0; i < places.size(); ++i) {
        const DiscPoint d = globeProject(places[i], v);
        if (d.z <= 0.02) continue; // the design draws a pin only well on the front
        const double dd = (d.x - x) * (d.x - x) + (d.y - y) * (d.y - y);
        if (dd <= bestD) {
            bestD = dd;
            best = int(i);
        }
    }
    return best;
}

GlobeView globeFocus(const LatLon& p) { return {clampTo(p.lat * 0.8, -10, 55), wrapLongitude(p.lon)}; }

GlobeView globeStep(const GlobeView& from, const GlobeView& target, double rate) {
    rate = clampTo(rate, 0, 1);
    return {from.lat0 + (target.lat0 - from.lat0) * rate, wrapLongitude(from.lon0 + wrapLongitude(target.lon0 - from.lon0) * rate)};
}

GlobeView globeDrag(const GlobeView& start, double dxPoints, double dyPoints, double radiusPoints, double latMin, double latMax) {
    const double r = radiusPoints > 1 ? radiusPoints : 1;
    return {clampTo(start.lat0 + dyPoints * 82.5 / r, latMin, latMax), wrapLongitude(start.lon0 - dxPoints * 99 / r)};
}

std::string placeProblem(double lat, double lon) {
    if (!std::isfinite(lat) || !std::isfinite(lon)) return "the place must be two numbers";
    if (lat < -90 || lat > 90) return "the latitude must be within -90..90";
    if (lon < -180 || lon > 180) return "the longitude must be within -180..180";
    return "";
}

LatLon roundPlace(const LatLon& p) { return {std::round(p.lat * 100) / 100, std::round(p.lon * 100) / 100}; }

std::string placeText(const LatLon& p) {
    const LatLon r = roundPlace(p);
    char text[64];
    std::snprintf(text, sizeof text, "%.2f°%s %.2f°%s", std::abs(r.lat), r.lat < 0 ? "S" : "N", std::abs(r.lon), r.lon < 0 ? "W" : "E");
    return text;
}

size_t Land::points() const {
    size_t n = 0;
    for (const auto& r : rings) n += r.size() / 2;
    return n;
}

Land parseLand(const std::string& json) {
    constexpr size_t kMaxBytes = 4u << 20, kMaxRings = 4000, kMaxPoints = 200000;
    if (json.size() > kMaxBytes) throw std::runtime_error("the land file is larger than 4 MiB");
    const Json root = Json::parse(json, 8);
    if (!root.isObject()) throw std::runtime_error("the land file is not an object");
    const Json* schema = root.find("schema_version");
    if (!schema || !schema->isNumber() || schema->number() != 1) throw std::runtime_error("the land file's schema_version must be 1");
    Land land;
    for (auto [key, out] : {std::pair<const char*, std::string*>{"name", &land.name}, {"version", &land.version}, {"license", &land.license}})
        if (const Json* v = root.find(key); v && v->isString()) *out = v->string();
    const Json* rings = root.find("rings");
    if (!rings || !rings->isArray()) throw std::runtime_error("the land file has no rings");
    if (rings->items().size() > kMaxRings) throw std::runtime_error("the land file has too many rings");
    size_t points = 0;
    for (const auto& ring : rings->items()) {
        if (!ring.isArray() || ring.items().size() % 2 != 0 || ring.items().size() < 6)
            throw std::runtime_error("a ring of the land must be at least three longitude, latitude pairs");
        std::vector<double> flat;
        flat.reserve(ring.items().size());
        for (size_t i = 0; i < ring.items().size(); ++i) {
            const Json& n = ring.items()[i];
            if (!n.isNumber()) throw std::runtime_error("a ring of the land holds something that is not a number");
            const double value = n.number();
            const double limit = i % 2 == 0 ? 180 : 90;
            if (!(value >= -limit && value <= limit)) throw std::runtime_error("a point of the land is out of range");
            flat.push_back(value);
        }
        points += flat.size() / 2;
        if (points > kMaxPoints) throw std::runtime_error("the land file has too many points");
        land.rings.push_back(std::move(flat));
    }
    return land;
}

} // namespace madoverse
