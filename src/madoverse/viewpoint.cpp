#include "madoverse/viewpoint.hpp"

#include <algorithm>
#include <cmath>

namespace madoverse {

namespace {

struct Window {
    Vec3 a, u, v, n;                  // corner, edges, unit normal towards the viewer
    double uu = 0, vv = 0;
};

// 27 points of the box: corners, edge and face centres, centre.
std::vector<Vec3> eyeSamples(const EyeBox& box) {
    std::vector<Vec3> out;
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j)
            for (int k = 0; k < 3; ++k)
                out.push_back({box.min.x + (box.max.x - box.min.x) * i / 2.0, box.min.y + (box.max.y - box.min.y) * j / 2.0,
                               box.min.z + (box.max.z - box.min.z) * k / 2.0});
    return out;
}

} // namespace

WindowDistance nearestVisibleGeometry(const PreparedScene& scene, const Screens& screens, const EyeBox& eyes) {
    WindowDistance result;
    std::vector<Window> windows;
    for (const auto& id : screens.requiredSurfaceIds)
        for (const auto& s : screens.layout.surfaces)
            if (s.id == id && s.enabled) {
                Window w;
                w.a = s.a;
                w.u = s.b - s.a;
                w.v = s.c - s.a;
                w.n = portal::normalized(portal::cross(w.u, w.v));
                w.uu = portal::dot(w.u, w.u);
                w.vv = portal::dot(w.v, w.v);
                windows.push_back(w);
            }
    const std::vector<Vec3> sampleEyes = eyeSamples(eyes);
    auto visibleAt = [&](const Vec3& p) {
        // Depth behind the nearest window through which some eye sees p; infinity: none.
        double best = std::numeric_limits<double>::infinity();
        for (const auto& w : windows) {
            const double depth = portal::dot(w.a - p, w.n);
            if (!(depth > 0) || depth >= best || depth >= result.distanceM) continue;
            for (const auto& e : sampleEyes) {
                const double front = portal::dot(w.a - e, w.n); // < 0: the eye is in front of the window
                if (front >= 0) continue;
                const Vec3 x = e + (p - e) * (-front / (depth - front));
                const double su = portal::dot(x - w.a, w.u) / w.uu, sv = portal::dot(x - w.a, w.v) / w.vv;
                if (su >= 0 && su <= 1 && sv >= 0 && sv <= 1) {
                    best = depth;
                    break;
                }
            }
        }
        return best;
    };
    // Points at most 2 cm apart on every triangle (up to 160 per edge): d is found to within
    // that spacing, never smaller than the true value.
    constexpr double kSpacingM = 0.02;
    for (const auto& node : scene.nodes) {
        if (node.background) continue;
        const auto& v = node.vertices;
        auto at = [&](uint32_t i) { return Vec3{v[size_t(i) * 9], v[size_t(i) * 9 + 1], v[size_t(i) * 9 + 2]}; };
        for (size_t t = 0; t + 2 < node.indices.size(); t += 3) {
            const Vec3 a = at(node.indices[t]), b = at(node.indices[t + 1]), c = at(node.indices[t + 2]);
            const double longest = std::max({portal::length(b - a), portal::length(c - b), portal::length(a - c)});
            const int steps = std::clamp(int(std::ceil(longest / kSpacingM)), 1, 160);
            for (int i = 0; i <= steps; ++i)
                for (int j = 0; i + j <= steps; ++j) {
                    const Vec3 p = a + (b - a) * (double(i) / steps) + (c - a) * (double(j) / steps);
                    ++result.pointsTested;
                    const double d = visibleAt(p);
                    if (std::isfinite(d)) {
                        result.hasGeometry = true;
                        result.distanceM = std::min(result.distanceM, d);
                    }
                }
        }
    }
    return result;
}

ZAxisMode zModeForDistance(double distanceM) {
    if (!(distanceM < 1.5)) return ZAxisMode::fixed; // also infinity (nothing visible)
    if (distanceM >= 0.5) return ZAxisMode::smoothed;
    return ZAxisMode::tracked;
}

ZModeChoice chooseZMode(const PackManifest* pack, const PreparedScene* scene, const Screens& screens, std::optional<ZAxisMode> modeDefault) {
    ZModeChoice c;
    if (pack && pack->eyeZMode) {
        c.mode = zAxisModeFromString(*pack->eyeZMode);
        c.source = "pack";
        return c;
    }
    if (pack && modeDefault) {
        c.mode = *modeDefault;
        c.source = "mode";
        return c;
    }
    if (!scene) {
        c.mode = ZAxisMode::tracked;
        c.source = "builtin";
        return c;
    }
    EyeBox eyes = screens.hasObservationVolume
                      ? screens.observationVolume
                      : EyeBox{screens.layout.referenceEye - Vec3{0.2, 0.15, 0.3}, screens.layout.referenceEye + Vec3{0.2, 0.15, 0.3}};
    if (pack && !isEmpty(pack->supportedEyeVolume)) {
        const EyeBox both = intersect(eyes, pack->supportedEyeVolume);
        eyes = isEmpty(both) ? pack->supportedEyeVolume : both;
    }
    const WindowDistance d = nearestVisibleGeometry(*scene, screens, eyes);
    c.mode = zModeForDistance(d.distanceM);
    c.source = "geometry";
    c.distanceM = d.distanceM;
    return c;
}

} // namespace madoverse
