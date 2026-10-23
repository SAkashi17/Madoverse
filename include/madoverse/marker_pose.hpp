#pragma once

// The phone's camera pose from printed markers (stereo mode, M14; docs/madoverse/phone-markers.md).
// The phone finds the markers around the box and sends only each marker's id and the image
// coordinates of its four corners, with the camera's intrinsics and the capture time (no images).
// The Window knows where every marker is in W (markers-stereo.json) and solves the pose of the
// camera with OpenCV: the optical centre is the eye of the stereo mode (SPEC 10.7).
#include "madoverse/geometry.hpp"

#include <opencv2/core.hpp>

#include <array>
#include <map>
#include <string>
#include <vector>

namespace madoverse {

// ---- Marker layout (markers-stereo.json, schema_version 1) ---------------------------------------
// The corners are in W, in the order of the printed marker seen from its front: top-left,
// top-right, bottom-right, bottom-left (OpenCV's ArUco order). The front faces the camera:
// normal = (top-right - top-left) x (top-left - bottom-left).
struct MarkerPlacement {
    int id = 0;
    std::string label;               // where it is stuck ("A left 1", "desk front-right"); free text
    std::array<Vec3, 4> corners{};
    Vec3 centre() const;
    Vec3 normal() const;             // unit, towards the front of the print
    double side() const;             // mean edge length [m]
};

struct MarkerLayout {
    int schemaVersion = 1;
    std::string dictionary;          // aruco_4x4_50, aruco_4x4_100, aruco_5x5_100, aruco_6x6_250, apriltag_36h11
    std::string calibrationStatus;   // sample | measured
    std::vector<MarkerPlacement> markers;
    const MarkerPlacement* find(int id) const;
};

// Number of ids of a supported dictionary (ids are 0 .. count-1); 0 when the name is unknown.
int markerDictionarySize(const std::string& dictionary);

// Strict parser: unknown keys, wrong types, duplicate ids, ids outside the dictionary, corners that
// are not a flat square (1 mm, 2 %, 1 degree), and markers smaller than 5 mm are errors. Each marker
// is either "corners_m" (4 points) or "center_m" + "right" + "up" (unit, orthogonal) + "size_m".
MarkerLayout parseMarkerLayout(const std::string& text);
MarkerLayout loadMarkerLayout(const std::string& path);
std::string markerLayoutJson(const MarkerLayout& layout); // always the corners form

// ---- One frame from the phone -------------------------------------------------------------------
// Pixel coordinates of the image the corners were measured in (the camera's sensor orientation):
// x to the right, y down, origin at the top-left of the image, in the same convention as cx, cy
// (Apple's and OpenCV's differ by half a pixel: 0.02 degrees at fx 1450, below the accuracy here).
struct CameraIntrinsics {
    int width = 0, height = 0;
    double fx = 0, fy = 0, cx = 0, cy = 0;
    std::vector<double> distortion;  // OpenCV order (0, 4, 5, 8, 12 or 14 values); empty: none
    cv::Matx33d matrix() const;
};
void validateIntrinsics(const CameraIntrinsics& k); // throws

struct MarkerDetection {
    int id = 0;
    std::array<cv::Point2d, 4> corners{}; // same order as MarkerPlacement::corners
};

struct MarkerPoseOptions {
    double inlierThresholdPx = 4.0;   // a marker counts when every corner reprojects within this
    double coarseFactor = 6.0;        // the first selection of inliers uses inlierThresholdPx x this
    int leaveOneOutMinMarkers = 4;    // with this many inliers, the worst one must be predicted by the others
    double minSidePx = 12.0;          // shorter detected edges are ignored
    double maxRmsPx = 2.0;            // the final residual above this is a failure
    double minDistanceM = 0.03;       // the camera closer than this to a used marker is a failure
    double maxDistanceM = 5.0;
    double sigmaFloorPx = 0.25;       // corner noise assumed at least this for the uncertainty
    // Planar geometry has a second pose (the camera mirrored about the line of sight) that fits
    // almost as well when perspective is weak. It is "ambiguous" when its residual is below
    // ambiguityRatio x best + ambiguityMarginPx.
    double ambiguityRatio = 1.5;
    double ambiguityMarginPx = 0.5;
    double previousAgreementDeg = 10; // a previous pose decides an ambiguity within this angle
    bool rejectAmbiguous = true;      // ambiguous and not decided by the previous pose: not ok
};

struct MarkerPose {
    bool ok = false;
    std::string reason;               // empty when ok: no_markers, too_few_inliers, residual, distance, ambiguous
    RigidTransform worldFromCamera;   // OpenCV camera axes (x right, y down, z forward) to W
    Vec3 position() const { return worldFromCamera.t; } // the optical centre: the eye
    Vec3 forward() const;             // camera +z in W
    Vec3 imageUp() const;             // camera -y in W (the top of the image)
    std::vector<int> usedIds;         // inliers
    std::vector<int> outlierIds;      // known markers whose corners disagree with the pose
    std::map<std::string, int> ignored; // reason -> count: unknown_id, duplicate_id, nonfinite, outside_image, not_convex, mirrored, too_small
    int cornersUsed = 0;
    double rmsPx = 0, maxPx = 0;      // over the used corners
    bool planar = false;              // every used corner on one plane (1 mm)
    bool ambiguous = false;
    double alternativeRmsPx = 0;      // the mirrored pose's residual when planar
    double positionSigmaM = 0;        // 1 sigma, the largest axis, from max(rms, sigmaFloorPx)
    double rotationSigmaDeg = 0;
    std::string method;               // marker_hypothesis | previous
};

// Solves the camera pose in W. Robust to wrong markers: every known marker proposes the two IPPE
// poses of its own square, every proposal (and the previous pose, when given) is scored by how many
// markers it explains, the best is refined with Levenberg-Marquardt on all inlier corners, the
// inliers are chosen again with the strict threshold, and the worst-fitting marker is dropped while
// the others, solved without it, do not predict it. Corners outside the image, mirrored or
// non-convex quads, unknown and duplicated ids are ignored and counted.
MarkerPose estimateMarkerPose(const MarkerLayout& layout, const std::vector<MarkerDetection>& detections,
                              const CameraIntrinsics& intrinsics, const MarkerPoseOptions& options = {},
                              const MarkerPose* previous = nullptr);

// Angle between two rotations [deg].
double rotationDifferenceDeg(const RigidTransform& a, const RigidTransform& b);

} // namespace madoverse
