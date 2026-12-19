#pragma once

// Madoverse window geometry (SPEC chapter 8, 9.1, 6.3). Builds on portal/geometry.hpp,
// whose makeProjection stays unchanged for the frozen path tracer.
#include "portal/geometry.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <string>
#include <utility>
#include <vector>

namespace madoverse {

using portal::Mat4;
using portal::Projection;
using portal::Surface;
using portal::Vec3;

// The angle between two directions in radians: 0 when they agree, pi when they are opposite.
inline double angleBetween(const Vec3& a, const Vec3& b) {
    return std::acos(std::clamp(portal::dot(portal::normalized(a), portal::normalized(b)), -1.0, 1.0));
}

// ---- Rigid transforms (T01). p' = R p + t, R row-major, proper rotation only.
struct RigidTransform {
    std::array<double, 9> r{1, 0, 0, 0, 1, 0, 0, 0, 1};
    Vec3 t{};
    // Throws unless m is finite, its last row is [0 0 0 1] and its 3x3 block is a proper rotation
    // (orthonormal within 1e-9, determinant +1). Scale, shear and reflection are rejected.
    static RigidTransform fromMatrix(const Mat4& m);
    Mat4 matrix() const;
    RigidTransform inverse() const;
    RigidTransform operator*(const RigidTransform& other) const; // (this * other)(p) = this(other(p))
    Vec3 apply(const Vec3& p) const;
};

// ---- Surface frame: fixed axes taken from the three corners (SPEC 8.2), never from the eye.
struct SurfaceFrame {
    Vec3 origin, axisR, axisU, normal; // origin = bottom-left corner a
    double widthM = 0, heightM = 0;
};
SurfaceFrame surfaceFrame(const Surface& s); // throws on an invalid surface
Vec3 surfaceCorner(const Surface& s, double u, double v); // a + u (b - a) + v (c - a)

// ---- Window projection (SPEC 8.3): near plane on the screen plane, so nothing in front of the
// screen is drawn; far plane well beyond the scene. Head orientation never enters.
constexpr double kNearFraction = 1.0 - 1e-4;
constexpr double kDefaultFarM = 2000.0;
Projection makeWindowProjection(const Surface& s, const Vec3& eye, double minEyeDistanceM,
                                double farM = kDefaultFarM);

// ---- Pixel conventions (SPEC 8.3). Continuous coordinates: x in [0, width] from the left edge,
// y in [0, height] from the BOTTOM edge (OpenGL). Pixel (x, y) has its centre at (x + 0.5, y + 0.5).
struct PixelPoint {
    double x = 0, y = 0;   // continuous, y from the bottom
    double ndcZ = 0;       // OpenGL NDC depth; outside [-1, 1] is clipped
    bool inFront = false;  // clip-space w > 0
};
PixelPoint projectToPixel(const Projection& p, const Surface& s, const Vec3& world);
int rowFromTop(int yFromBottom, int height); // height - 1 - y; throws when out of range
Vec3 pixelCenterRay(const Surface& s, const Vec3& eye, int x, int yFromBottom); // unit direction

// ---- Observation volume (SPEC 6.3, T13).
struct EyeBox {
    Vec3 min, max;
};
bool isEmpty(const EyeBox& box);
EyeBox intersect(const EyeBox& a, const EyeBox& b); // may be empty
bool contains(const EyeBox& box, const Vec3& p);
Vec3 center(const EyeBox& box);

// ---- Screens configuration (SPEC 9.1, 16.1).
// The display that shows a surface on the Window's own screens (--present, macOS;
// docs/madoverse/stereo-displays.md): a surface's "display" is {"builtin": true}, {"uuid": "..."}
// (CGDisplayCreateUUIDFromDisplayID) or {"name": "..."} (NSScreen.localizedName).
struct DisplaySelector {
    std::string surfaceId;
    std::string kind;                       // builtin | uuid | name
    std::string value;                      // empty for builtin
};
struct Screens {
    portal::Layout layout;                  // surfaces, reference eye, minimum distance, adjacency
    std::string anchorSurfaceId;            // W origin: centre of this surface, +X right, +Y up, +Z viewer
    std::vector<std::string> requiredSurfaceIds;
    bool hasObservationVolume = false;      // intended viewing range of the installation
    EyeBox observationVolume{};
    double adjacencyToleranceM = 0.005;     // allowed |edge distance - gap_m|
    bool migratedFromLegacy = false;        // read from the pre-Madoverse layout format
    std::vector<DisplaySelector> displays;  // surfaces with a "display", in configuration order
};
// Reads the screens format, or the legacy portal layout (read-only migration: required = all
// enabled surfaces). Validates before returning.
Screens loadScreens(const std::string& path);
void validateScreens(const Screens& screens);
// The distance between an adjacency's two edges as the surfaces' corners put them (what its gap_m must match).
double measuredGapM(const Screens& screens, const portal::Adjacency& adjacency);
void saveScreens(const Screens& screens, const std::string& path); // always the screens format, atomic
const Surface* findSurface(const Screens& screens, const std::string& id);

// ---- Eye admission common to all surfaces (SPEC 6.3, 10.3).
struct EyeCheck {
    bool inside = false;
    std::string reason; // empty when inside
};
// Which eyes a configuration admits and which surfaces it draws (SPEC 6.9).
// window: every required surface is seen from its front (the window mode and the installations
// before it). stereo: the eye is outside the box the required surfaces enclose and sees at least
// one of them from its front; a surface it sees from behind is not drawn (docs/madoverse/stereo-island.md 1, 3).
enum class ViewRule { window, stereo };
// window: inside every given volume and strictly in front (distance > min_eye_distance_m) of every
// required surface. stereo: inside every given volume, outside the box of the required surfaces
// (widened by min_eye_distance_m) and strictly in front of at least one of them.
EyeCheck checkObservation(const Screens& screens, const std::vector<EyeBox>& volumes, const Vec3& eye, ViewRule rule = ViewRule::window);
// Whether p is inside the axis-aligned box of the required surfaces' corners widened by margin.
bool insideScreensBox(const Screens& screens, const Vec3& p, double margin);

// Holds one eye for all surfaces. Outside the observation range it keeps the last admitted eye
// (the reference eye before the first admission); it never produces a per-surface eye.
class EyeGate {
public:
    explicit EyeGate(Vec3 referenceEye);
    struct Result {
        Vec3 eye;
        bool outsideEyebox = false;
        std::string reason;
    };
    Result update(const Vec3& candidate, const EyeCheck& check);
    const Vec3& current() const { return current_; }
private:
    Vec3 current_;
};

// ---- Per-cycle view plan (T08 geometry part): every enabled surface, keyed by its stable ID.
struct SurfaceView {
    std::string id;
    Projection projection;
    bool required = false;
};
struct ViewPlan {
    Vec3 eye;
    std::vector<SurfaceView> targets;                           // renderable, in configuration order
    std::vector<std::pair<std::string, std::string>> excluded;  // (id, reason)
    bool requiredMissing = false;                               // a required surface is not renderable
};
// stereo: a surface the eye sees from behind is excluded ("seen from behind") without making a
// required surface missing; every other reason still does.
ViewPlan planViews(const Screens& screens, const Vec3& eye, ViewRule rule = ViewRule::window);
constexpr const char* kSeenFromBehind = "seen from behind";

// ---- Synthetic eyes (mouse and automatic trajectory, SPEC F05).
Vec3 mouseEye(const EyeBox& box, double u, double v);   // u, v in [0, 1] (clamped), at the box's mid depth
Vec3 trajectoryEye(const EyeBox& box, double seconds);  // deterministic, stays inside the box

} // namespace madoverse
