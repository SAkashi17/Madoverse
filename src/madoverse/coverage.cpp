#include "madoverse/coverage.hpp"

#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace madoverse {
namespace {

constexpr double kPi = 3.14159265358979323846;

void extend(AngleRange& r, double v) {
    if (r.empty) {
        r.minDeg = r.maxDeg = v;
        r.empty = false;
    } else {
        r.minDeg = std::min(r.minDeg, v);
        r.maxDeg = std::max(r.maxDeg, v);
    }
}

std::array<Vec3, 8> corners(const EyeBox& b) {
    std::array<Vec3, 8> out;
    for (int i = 0; i < 8; ++i) out[size_t(i)] = {i & 1 ? b.max.x : b.min.x, i & 2 ? b.max.y : b.min.y, i & 4 ? b.max.z : b.min.z};
    return out;
}

} // namespace

double SourceCamera::focalPx() const {
    if (!(hfovDeg > 1 && hfovDeg < 179) || width <= 0 || height <= 0) throw std::invalid_argument("invalid source camera");
    return width / (2 * std::tan(hfovDeg * kPi / 360));
}

std::optional<std::array<double, 2>> SourceCamera::pixelOf(const Vec3& d) const {
    if (d.z >= -1e-12) return std::nullopt;
    const double f = focalPx();
    return std::array<double, 2>{width / 2.0 + f * d.x / -d.z, height / 2.0 - f * d.y / -d.z};
}

Vec3 SourceCamera::directionOf(double u, double v) const {
    const double f = focalPx();
    return portal::normalized({(u - width / 2.0) / f, -(v - height / 2.0) / f, -1});
}

Vec3 directionInSource(const std::array<double, 16>& m, const Vec3& eye, const Vec3& p) {
    const Vec3 w = p - eye; // W direction; S = R^T w (scale ignored for directions)
    return portal::normalized({m[0] * w.x + m[4] * w.y + m[8] * w.z, m[1] * w.x + m[5] * w.y + m[9] * w.z, m[2] * w.x + m[6] * w.y + m[10] * w.z});
}

double azimuthDeg(const Vec3& d) { return std::atan2(d.x, -d.z) * 180 / kPi; }
double elevationDeg(const Vec3& d) { return std::asin(std::clamp(d.y / portal::length(d), -1.0, 1.0)) * 180 / kPi; }

std::array<double, 16> cameraAtReferenceEye(const Screens& screens, double yawDeg) {
    const Surface* anchor = findSurface(screens, screens.anchorSurfaceId);
    if (!anchor) throw std::runtime_error("no anchor surface for the source camera");
    const SurfaceFrame f = surfaceFrame(*anchor);
    // S axes in W: -Z_S along -normal (into the scene), +Y_S along the anchor's up, +X_S = Y x Z.
    const double yaw = yawDeg * kPi / 180;
    const Vec3 forward0 = f.normal * -1.0, up = f.axisU;
    const Vec3 right0 = portal::cross(forward0, up);
    const Vec3 forward = forward0 * std::cos(yaw) + right0 * std::sin(yaw);
    const Vec3 zS = forward * -1.0, yS = up, xS = portal::cross(yS, zS);
    const Vec3 e = screens.layout.referenceEye;
    return {xS.x, yS.x, zS.x, e.x, xS.y, yS.y, zS.y, e.y, xS.z, yS.z, zS.z, e.z, 0, 0, 0, 1};
}

CoveragePlan planCoverage(const Screens& screens, const EyeBox& volume, const std::array<double, 16>& tws, const SourceCamera& camera,
                          const std::vector<double>& layerDepths, int samples) {
    if (isEmpty(volume)) throw std::invalid_argument("empty eye volume");
    if (samples < 2) throw std::invalid_argument("at least 2 samples per axis");
    CoveragePlan plan;
    const auto eyes = corners(volume);
    // The eye in S: S = R^T (W - t).
    auto toS = [&](const Vec3& w) {
        const Vec3 d = w - Vec3{tws[3], tws[7], tws[11]};
        return Vec3{tws[0] * d.x + tws[4] * d.y + tws[8] * d.z, tws[1] * d.x + tws[5] * d.y + tws[9] * d.z, tws[2] * d.x + tws[6] * d.y + tws[10] * d.z};
    };
    for (const auto& s : screens.layout.surfaces) {
        if (!s.enabled) continue;
        SurfaceNeed need;
        need.surfaceId = s.id;
        const Vec3 quad[4] = {s.a, s.b, s.c, s.b + (s.c - s.a)};
        // The 32 rays: q = corner - eye spans the polytope Q = quad - box. Azimuth (x / -z) is
        // linear-fractional, so its extremes are at these vertices (SPEC 5.6).
        std::vector<Vec3> q;
        for (const Vec3& eye : eyes)
            for (const Vec3& corner : quad) {
                const Vec3 d = directionInSource(tws, eye, corner);
                q.push_back(d * portal::length(corner - eye));
                extend(need.azimuth, azimuthDeg(d));
                extend(need.elevation, elevationDeg(d));
            }
        // Elevation (y over the horizontal distance) is not: it can peak inside an edge of Q (the
        // eye passing a surface edge). It has no interior critical point on a face unless the
        // face's plane contains the eye, so the edges suffice: every pair of vertices is searched.
        for (size_t i = 0; i < q.size(); ++i)
            for (size_t j = i + 1; j < q.size(); ++j) {
                auto elevationAt = [&](double t) { return elevationDeg(q[i] + (q[j] - q[i]) * t); };
                for (int sign : {1, -1}) {
                    double best = 0, bestValue = -1e9;
                    for (int k = 0; k <= 32; ++k) {
                        const double v = sign * elevationAt(k / 32.0);
                        if (v > bestValue) {
                            bestValue = v;
                            best = k / 32.0;
                        }
                    }
                    // Golden-section refinement around the best sample.
                    double lo = std::max(0.0, best - 1 / 32.0), hi = std::min(1.0, best + 1 / 32.0);
                    for (int k = 0; k < 40; ++k) {
                        const double m1 = lo + (hi - lo) * 0.381966, m2 = lo + (hi - lo) * 0.618034;
                        if (sign * elevationAt(m1) < sign * elevationAt(m2)) lo = m1;
                        else hi = m2;
                    }
                    extend(need.elevation, elevationAt(0.5 * (lo + hi)));
                }
            }
        // A surface straight above or below some eye: the vertical through the eye meets Q.
        {
            bool positive = false, negative = false;
            // Origin inside the horizontal projection of Q (monotone-chain convex hull).
            std::vector<std::array<double, 2>> pts;
            for (const auto& v : q) {
                pts.push_back({v.x, v.z});
                positive = positive || v.y > 0;
                negative = negative || v.y < 0;
            }
            std::vector<std::array<double, 2>> hull;
            std::sort(pts.begin(), pts.end());
            auto cross = [](const std::array<double, 2>& o, const std::array<double, 2>& a, const std::array<double, 2>& b) {
                return (a[0] - o[0]) * (b[1] - o[1]) - (a[1] - o[1]) * (b[0] - o[0]);
            };
            for (int pass = 0; pass < 2; ++pass) {
                const size_t start = hull.size();
                for (size_t k = 0; k < pts.size(); ++k) {
                    const auto& p = pass == 0 ? pts[k] : pts[pts.size() - 1 - k];
                    while (hull.size() >= start + 2 && cross(hull[hull.size() - 2], hull.back(), p) <= 0) hull.pop_back();
                    hull.push_back(p);
                }
                hull.pop_back();
            }
            bool inside = hull.size() >= 3;
            for (size_t k = 0; k < hull.size() && inside; ++k) inside = cross(hull[k], hull[(k + 1) % hull.size()], {0, 0}) > 0;
            // Conservative: the whole vertical extent of Q is taken as reachable.
            if (inside && positive) extend(need.elevation, 90);
            if (inside && negative) extend(need.elevation, -90);
        }
        extend(plan.azimuth, need.azimuth.minDeg);
        extend(plan.azimuth, need.azimuth.maxDeg);
        extend(plan.elevation, need.elevation.minDeg);
        extend(plan.elevation, need.elevation.maxDeg);
        plan.surfaces.push_back(need);
    }
    // Captured ratio over a grid of screen points seen from the corners and the centre.
    std::vector<Vec3> sampleEyes(eyes.begin(), eyes.end());
    sampleEyes.push_back(center(volume));
    size_t total = 0, captured = 0;
    for (const auto& s : screens.layout.surfaces) {
        if (!s.enabled) continue;
        size_t surfaceTotal = 0, surfaceCaptured = 0;
        for (int i = 0; i < samples; ++i)
            for (int j = 0; j < samples; ++j) {
                const Vec3 p = s.a + (s.b - s.a) * (i / double(samples - 1)) + (s.c - s.a) * (j / double(samples - 1));
                for (const Vec3& eye : sampleEyes) {
                    const auto px = camera.pixelOf(directionInSource(tws, eye, p));
                    const bool inside = px && (*px)[0] >= 0 && (*px)[0] <= camera.width && (*px)[1] >= 0 && (*px)[1] <= camera.height;
                    ++surfaceTotal;
                    surfaceCaptured += inside ? 1 : 0;
                }
            }
        total += surfaceTotal;
        captured += surfaceCaptured;
        if (surfaceCaptured < surfaceTotal) plan.deficientSurfaces.push_back(s.id);
    }
    plan.capturedRatio = total ? double(captured) / double(total) : 0;
    // Layer planes z_S = -depth: where the 32 rays per surface meet them, in source pixels.
    for (double depth : layerDepths) {
        LayerNeed layer;
        layer.depthM = depth;
        bool first = true;
        for (const auto& s : screens.layout.surfaces) {
            if (!s.enabled) continue;
            const Vec3 quad[4] = {s.a, s.b, s.c, s.b + (s.c - s.a)};
            for (const Vec3& eyeW : eyes) {
                const Vec3 eyeS = toS(eyeW);
                for (const Vec3& corner : quad) {
                    const Vec3 d = directionInSource(tws, eyeW, corner);
                    if (d.z >= -1e-9 || eyeS.z <= -depth) {
                        layer.reachable = false; // runs parallel to or away from the layer, or starts behind it
                        continue;
                    }
                    const double t = (-depth - eyeS.z) / d.z;
                    const Vec3 hit = eyeS + d * t;
                    const auto px = camera.pixelOf(hit);
                    if (!px) continue;
                    if (first) {
                        layer.rectPx = {(*px)[0], (*px)[1], (*px)[0], (*px)[1]};
                        first = false;
                    } else {
                        layer.rectPx[0] = std::min(layer.rectPx[0], (*px)[0]);
                        layer.rectPx[1] = std::min(layer.rectPx[1], (*px)[1]);
                        layer.rectPx[2] = std::max(layer.rectPx[2], (*px)[0]);
                        layer.rectPx[3] = std::max(layer.rectPx[3], (*px)[1]);
                    }
                }
            }
        }
        plan.layers.push_back(layer);
    }
    return plan;
}

} // namespace madoverse
