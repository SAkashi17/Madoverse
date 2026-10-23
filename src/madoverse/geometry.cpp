#include "madoverse/geometry.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <set>
#include <stdexcept>

namespace madoverse {
namespace {

constexpr double kPi = 3.14159265358979323846;

void require(bool condition, const std::string& reason) {
    if (!condition) throw std::runtime_error(reason);
}

double element(const Mat4& m, int row, int col) { return m.m[col * 4 + row]; }

} // namespace

RigidTransform RigidTransform::fromMatrix(const Mat4& m) {
    for (double v : m.m) require(std::isfinite(v), "Transform must be finite");
    require(std::abs(element(m, 3, 0)) <= 1e-12 && std::abs(element(m, 3, 1)) <= 1e-12 &&
                std::abs(element(m, 3, 2)) <= 1e-12 && std::abs(element(m, 3, 3) - 1.0) <= 1e-12,
            "Transform last row must be [0 0 0 1]");
    RigidTransform t;
    for (int row = 0; row < 3; ++row)
        for (int col = 0; col < 3; ++col) t.r[row * 3 + col] = element(m, row, col);
    t.t = {element(m, 0, 3), element(m, 1, 3), element(m, 2, 3)};
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j) {
            double sum = 0;
            for (int k = 0; k < 3; ++k) sum += t.r[k * 3 + i] * t.r[k * 3 + j];
            require(std::abs(sum - (i == j ? 1.0 : 0.0)) <= 1e-9, "Transform rotation must be orthonormal (no scale or shear)");
        }
    const auto& r = t.r;
    const double det = r[0] * (r[4] * r[8] - r[5] * r[7]) - r[1] * (r[3] * r[8] - r[5] * r[6]) +
                       r[2] * (r[3] * r[7] - r[4] * r[6]);
    require(std::abs(det - 1.0) <= 1e-9, "Transform must be a proper rotation (determinant +1, no reflection)");
    return t;
}

Mat4 RigidTransform::matrix() const {
    Mat4 m = Mat4::identity();
    for (int row = 0; row < 3; ++row)
        for (int col = 0; col < 3; ++col) m.m[col * 4 + row] = r[row * 3 + col];
    m.m[12] = t.x;
    m.m[13] = t.y;
    m.m[14] = t.z;
    return m;
}

RigidTransform RigidTransform::inverse() const {
    RigidTransform out;
    for (int row = 0; row < 3; ++row)
        for (int col = 0; col < 3; ++col) out.r[row * 3 + col] = r[col * 3 + row];
    out.t = -out.apply(t); // out.t is still zero here, so apply gives R^T t
    return out;
}

RigidTransform RigidTransform::operator*(const RigidTransform& o) const {
    RigidTransform out;
    for (int row = 0; row < 3; ++row)
        for (int col = 0; col < 3; ++col) {
            double sum = 0;
            for (int k = 0; k < 3; ++k) sum += r[row * 3 + k] * o.r[k * 3 + col];
            out.r[row * 3 + col] = sum;
        }
    out.t = apply(o.t);
    return out;
}

Vec3 RigidTransform::apply(const Vec3& p) const {
    return {r[0] * p.x + r[1] * p.y + r[2] * p.z + t.x, r[3] * p.x + r[4] * p.y + r[5] * p.z + t.y,
            r[6] * p.x + r[7] * p.y + r[8] * p.z + t.z};
}

SurfaceFrame surfaceFrame(const Surface& s) {
    portal::validateSurface(s);
    SurfaceFrame f;
    f.origin = s.a;
    f.widthM = portal::length(s.b - s.a);
    f.heightM = portal::length(s.c - s.a);
    f.axisR = portal::normalized(s.b - s.a);
    f.axisU = portal::normalized(s.c - s.a);
    f.normal = portal::normalized(portal::cross(f.axisR, f.axisU));
    return f;
}

Vec3 surfaceCorner(const Surface& s, double u, double v) { return s.a + (s.b - s.a) * u + (s.c - s.a) * v; }

Projection makeWindowProjection(const Surface& s, const Vec3& eye, double minEyeDistanceM, double farM) {
    Projection out;
    try {
        require(portal::finite(eye), "Eye must be finite");
        const SurfaceFrame f = surfaceFrame(s);
        const double distance = portal::dot(eye - f.origin, f.normal);
        if (!(distance > minEyeDistanceM)) {
            out.distance = distance;
            out.reason = "Eye is behind or too close to this surface";
            return out;
        }
        return portal::makeProjection(s, eye, minEyeDistanceM, distance * kNearFraction, farM);
    } catch (const std::runtime_error& e) {
        out.reason = e.what();
    }
    return out;
}

PixelPoint projectToPixel(const Projection& p, const Surface& s, const Vec3& world) {
    PixelPoint out;
    const auto clip = p.vp.apply({world.x, world.y, world.z, 1.0});
    out.inFront = clip[3] > 0;
    if (!out.inFront) {
        out.x = out.y = out.ndcZ = std::numeric_limits<double>::quiet_NaN();
        return out;
    }
    out.x = (clip[0] / clip[3] + 1.0) * 0.5 * s.outputWidth;
    out.y = (clip[1] / clip[3] + 1.0) * 0.5 * s.outputHeight;
    out.ndcZ = clip[2] / clip[3];
    return out;
}

int rowFromTop(int yFromBottom, int height) {
    require(height > 0 && yFromBottom >= 0 && yFromBottom < height, "Pixel row outside the image");
    return height - 1 - yFromBottom;
}

Vec3 pixelCenterRay(const Surface& s, const Vec3& eye, int x, int yFromBottom) {
    require(x >= 0 && x < s.outputWidth && yFromBottom >= 0 && yFromBottom < s.outputHeight, "Pixel outside the surface");
    const double u = (x + 0.5) / s.outputWidth, v = (yFromBottom + 0.5) / s.outputHeight;
    return portal::normalized(surfaceCorner(s, u, v) - eye);
}

bool isEmpty(const EyeBox& b) {
    return !(portal::finite(b.min) && portal::finite(b.max) && b.min.x <= b.max.x && b.min.y <= b.max.y &&
             b.min.z <= b.max.z);
}

EyeBox intersect(const EyeBox& a, const EyeBox& b) {
    return {{std::max(a.min.x, b.min.x), std::max(a.min.y, b.min.y), std::max(a.min.z, b.min.z)},
            {std::min(a.max.x, b.max.x), std::min(a.max.y, b.max.y), std::min(a.max.z, b.max.z)}};
}

bool contains(const EyeBox& b, const Vec3& p) {
    return !isEmpty(b) && portal::finite(p) && p.x >= b.min.x && p.x <= b.max.x && p.y >= b.min.y &&
           p.y <= b.max.y && p.z >= b.min.z && p.z <= b.max.z;
}

Vec3 center(const EyeBox& b) { return (b.min + b.max) * 0.5; }

const Surface* findSurface(const Screens& screens, const std::string& id) {
    for (const auto& s : screens.layout.surfaces)
        if (s.id == id) return &s;
    return nullptr;
}

bool insideScreensBox(const Screens& screens, const Vec3& p, double margin) {
    Vec3 lo{1e30, 1e30, 1e30}, hi{-1e30, -1e30, -1e30};
    bool any = false;
    for (const auto& id : screens.requiredSurfaceIds)
        if (const Surface* s = findSurface(screens, id)) {
            any = true;
            for (const Vec3& q : {s->a, s->b, s->c, s->b + (s->c - s->a)}) {
                lo = {std::min(lo.x, q.x), std::min(lo.y, q.y), std::min(lo.z, q.z)};
                hi = {std::max(hi.x, q.x), std::max(hi.y, q.y), std::max(hi.z, q.z)};
            }
        }
    return any && p.x > lo.x - margin && p.y > lo.y - margin && p.z > lo.z - margin && p.x < hi.x + margin && p.y < hi.y + margin &&
           p.z < hi.z + margin;
}

EyeCheck checkObservation(const Screens& screens, const std::vector<EyeBox>& volumes, const Vec3& eye, ViewRule rule) {
    EyeCheck out;
    if (!portal::finite(eye)) {
        out.reason = "eye is not finite";
        return out;
    }
    for (const auto& v : volumes) {
        if (isEmpty(v)) {
            out.reason = "observation volume is empty";
            return out;
        }
        if (!contains(v, eye)) {
            out.reason = "outside the observation volume";
            return out;
        }
    }
    if (rule == ViewRule::stereo && insideScreensBox(screens, eye, screens.layout.minEyeDistance)) {
        out.reason = "inside the box of the screens";
        return out;
    }
    bool anyInFront = false;
    for (const auto& id : screens.requiredSurfaceIds) {
        const Surface* s = findSurface(screens, id);
        if (!s) {
            out.reason = "required surface " + id + " is not configured";
            return out;
        }
        const SurfaceFrame f = surfaceFrame(*s);
        const bool inFront = portal::dot(eye - f.origin, f.normal) > screens.layout.minEyeDistance;
        anyInFront = anyInFront || inFront;
        if (!inFront && rule == ViewRule::window) {
            out.reason = "behind or too close to required surface " + id;
            return out;
        }
    }
    if (!anyInFront && !screens.requiredSurfaceIds.empty()) {
        out.reason = "no required surface seen from the front";
        return out;
    }
    out.inside = true;
    return out;
}

EyeGate::EyeGate(Vec3 referenceEye) : current_(referenceEye) {}

EyeGate::Result EyeGate::update(const Vec3& candidate, const EyeCheck& check) {
    if (check.inside && portal::finite(candidate)) {
        current_ = candidate;
        return {current_, false, ""};
    }
    return {current_, true, check.reason.empty() ? "outside the observation range" : check.reason};
}

ViewPlan planViews(const Screens& screens, const Vec3& eye, ViewRule rule) {
    ViewPlan plan;
    plan.eye = eye;
    const std::set<std::string> required(screens.requiredSurfaceIds.begin(), screens.requiredSurfaceIds.end());
    for (const auto& s : screens.layout.surfaces) {
        const bool isRequired = required.count(s.id) > 0;
        if (!s.enabled) {
            plan.excluded.emplace_back(s.id, "disabled");
            plan.requiredMissing = plan.requiredMissing || isRequired;
            continue;
        }
        Projection p = makeWindowProjection(s, eye, screens.layout.minEyeDistance);
        if (!p.valid) {
            // The stereo mode looks into a box: the surfaces facing away are simply not seen.
            bool behind = false;
            if (rule == ViewRule::stereo && portal::finite(eye)) try {
                    const SurfaceFrame f = surfaceFrame(s);
                    behind = portal::dot(eye - f.origin, f.normal) <= 0;
                } catch (const std::runtime_error&) {
                }
            plan.excluded.emplace_back(s.id, behind ? kSeenFromBehind : p.reason);
            plan.requiredMissing = plan.requiredMissing || (isRequired && !behind);
            continue;
        }
        plan.targets.push_back({s.id, p, isRequired});
    }
    return plan;
}

Vec3 mouseEye(const EyeBox& box, double u, double v) {
    require(!isEmpty(box), "Mouse eye needs a non-empty observation volume");
    const double cu = std::clamp(std::isfinite(u) ? u : 0.5, 0.0, 1.0);
    const double cv = std::clamp(std::isfinite(v) ? v : 0.5, 0.0, 1.0);
    return {box.min.x + cu * (box.max.x - box.min.x), box.min.y + cv * (box.max.y - box.min.y),
            0.5 * (box.min.z + box.max.z)};
}

Vec3 trajectoryEye(const EyeBox& box, double seconds) {
    require(!isEmpty(box) && std::isfinite(seconds), "Trajectory needs a non-empty volume and finite time");
    const Vec3 c = center(box), half = (box.max - box.min) * 0.5;
    // Incommensurate frequencies cover the volume without leaving it (amplitude 90 % of the half size).
    return {c.x + 0.9 * half.x * std::sin(2 * kPi * 0.13 * seconds),
            c.y + 0.9 * half.y * std::sin(2 * kPi * 0.17 * seconds + 0.7),
            c.z + 0.9 * half.z * std::sin(2 * kPi * 0.07 * seconds + 1.3)};
}

} // namespace madoverse
