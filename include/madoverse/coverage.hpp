#pragma once

// Coverage plan (SPEC 5.6, F39): which directions every enabled surface needs from anywhere in
// the eye volume, how much of that a source camera captured, and how far each layer's plate
// must reach at its depth. Computed in the source camera frame S (camera at the origin looking
// along -Z, +Y up), with T_W_S mapping S to W.
#include "madoverse/geometry.hpp"

#include <array>
#include <optional>
#include <string>
#include <vector>

namespace madoverse {

// A pinhole source camera in S: centre at the origin, optical axis -Z.
struct SourceCamera {
    int width = 1920, height = 1080;    // pixels of the (normalised) source
    double hfovDeg = 65;                // horizontal field of view
    double focalPx() const;             // width / (2 tan(hfov/2))
    // Pixel (u right, v down, centre of the image at (w/2, h/2)) of an S direction in front of
    // the camera; nullopt when the direction is not in front (z >= 0).
    std::optional<std::array<double, 2>> pixelOf(const Vec3& directionS) const;
    Vec3 directionOf(double u, double v) const; // unit S direction through pixel position (u, v)
};

struct AngleRange {
    double minDeg = 0, maxDeg = 0;      // azimuth: 0 straight ahead (-Z), positive to the right (+X); elevation: positive up
    bool empty = true;
};

struct SurfaceNeed {
    std::string surfaceId;
    AngleRange azimuth;                 // from the 8 corners of the eye volume to the 4 corners of the surface (32 rays)
    AngleRange elevation;               // the 32 rays and the edges between them (elevation can peak mid-edge)
};

struct LayerNeed {
    double depthM = 0;                  // layer distance along the optical axis
    // Pixel rectangle the plate must cover (may extend beyond the source frame):
    // u0, v0 (top-left) .. u1, v1. Rays that never reach the layer plane are reported separately.
    std::array<double, 4> rectPx{0, 0, 0, 0};
    bool reachable = true;              // false: some needed rays run parallel to or away from the plane
};

struct CoveragePlan {
    std::vector<SurfaceNeed> surfaces;
    AngleRange azimuth, elevation;      // union over surfaces (assumes a total azimuth width below 360)
    double capturedRatio = 0;           // needed sample directions inside the source frame
    std::vector<std::string> deficientSurfaces; // surfaces with needed directions outside the source frame
    std::vector<LayerNeed> layers;
};

// The S direction of a W point seen from a W eye (W -> S rotation of T_W_S).
Vec3 directionInSource(const std::array<double, 16>& tws, const Vec3& eyeW, const Vec3& pointW);
double azimuthDeg(const Vec3& directionS);   // atan2(x, -z)
double elevationDeg(const Vec3& directionS); // asin(y / |d|)

// The plan for the enabled surfaces of `screens` and an eye volume in W. capturedRatio samples
// each surface on a grid (samplesPerAxis^2 points) from the 8 corners and the centre of the volume.
CoveragePlan planCoverage(const Screens& screens, const EyeBox& volumeW, const std::array<double, 16>& tws, const SourceCamera& camera,
                          const std::vector<double>& layerDepthsM, int samplesPerAxis = 16);

// T_W_S for a source camera whose centre is the reference eye and whose optical axis is the
// opposite of the anchor surface's normal (SPEC 5.5 step 0), turned by yawDeg to the right.
std::array<double, 16> cameraAtReferenceEye(const Screens& screens, double yawDeg = 0);

} // namespace madoverse
