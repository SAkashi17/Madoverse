#pragma once

// The stereo mode's placement calibration (SPEC 10.7; the user's decision of 2026-10-26): at the start of the
// stereo mode the phone films the screens' own markers for a few seconds, and the Window finds where every
// other surface really stands relative to the anchor surface (its 6-DOF correction of the screens file's
// placement) and which markers disagree most of the time (hidden behind the other lid at a seam, cut by a
// rounded corner), which the pose then leaves out for the session. The result is applied at once, sent to a
// remote renderer (remote_surface.hpp) and kept beside the screens file, so the next start begins from it.
//
// The start: per frame, the camera's pose from the anchor's markers alone and from each other surface's markers
// alone (markers on its left and right and on its bottom and top, not ambiguous) give that surface's correction C = T_anchor T_s^-1 (W of the file's
// placement to the true W), averaged robustly (medians, then the mean within 3 MAD). Then every frame's camera
// and every correction are solved together (bundle adjustment, the frames eliminated by the Schur complement),
// each marker weighted by Geman-McClure at a scale narrowing from 16 to 2 px, so that markers that disagree stop
// pulling. Each marker is then checked as the others of its frame put it (the camera solved again without it):
// one beyond markerResidualPx in more than markerOutlierShare of its frames (and three times the markers'
// typical share) is left out, the worst first, and everything is solved again without it.
#include "madoverse/geometry.hpp"
#include "madoverse/marker_pose.hpp"
#include "madoverse/screen_markers.hpp"

#include <algorithm>
#include <array>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace madoverse {

struct PlacementCalibrationConfig {
    int minSamples = 150;             // per corrected surface: frames with the anchor's and its own pose
    size_t maxFrames = 6000;          // frames kept (the joint solve uses at most 600 of them, evenly)
    double anchorMaxRmsPx = 2.0;      // poses from one surface's markers above this are not used
    double markerResidualPx = 5.0;    // a marker's worst corner beyond this, as the others put it: it disagrees
    double markerOutlierShare = 0.3;  // ... in more than this share of its frames: left out
    int markerMinFrames = 20;         // markers seen fewer times are kept as they are
};

struct SurfaceCorrection {
    std::string surfaceId;
    RigidTransform correction;        // W of the screens file's placement -> the true W
    int samples = 0;
    double rotationDeg = 0, translationMm = 0; // the correction's size
    double spreadDeg = 0, spreadMm = 0;        // the start's samples' scatter (1 sigma, kept samples)
};

struct MarkerCheck {
    int seen = 0, disagreed = 0;
    double medianResidualPx = 0;
    bool excluded = false;
};

struct PlacementResult {
    bool ok = false;
    std::string reason;               // too_few_samples: some surface did not get minSamples
    std::vector<SurfaceCorrection> surfaces;
    std::vector<int> excludedMarkers;
    std::map<int, MarkerCheck> markers;
    int frames = 0;
};

class PlacementCalibrator {
public:
    // screens: the screens file as read (the placement is corrected relative to it); the layout: its screen
    // markers (screenMarkerPlacements). anchor: the surface that keeps its placement (W's origin).
    PlacementCalibrator(const Screens& screens, const MarkerLayout& screenMarkers, const ScreenMarkerSettings& settings,
                        PlacementCalibrationConfig config = {});
    void add(const std::vector<MarkerDetection>& detections, const CameraIntrinsics& intrinsics);
    // 0..1: the fewest samples of a corrected surface over minSamples.
    double progress() const;
    bool ready() const { return progress() >= 1; }
    std::map<std::string, int> samples() const;
    size_t frames() const { return frames_.size(); } // frames kept (two markers or more)
    const std::string& anchor() const { return anchor_; }
    PlacementResult solve() const;

private:
    struct Frame {
        std::vector<MarkerDetection> detections;
        CameraIntrinsics intrinsics;
        std::optional<RigidTransform> anchor;             // the camera from the anchor's markers alone
        std::map<std::string, RigidTransform> samples;    // each other surface's correction from this frame
    };
    static bool isExcluded(const std::vector<int>& excluded, int id) {
        return std::find(excluded.begin(), excluded.end(), id) != excluded.end();
    }
    std::optional<RigidTransform> surfacePose(const std::vector<MarkerDetection>& d, const CameraIntrinsics& k, const std::string& surface) const;
    Screens screens_;
    MarkerLayout layout_;
    std::map<int, std::string> surfaceOf_;               // marker id -> surface id
    std::map<std::string, MarkerLayout> surfaceLayouts_; // each surface's own markers
    std::map<int, int> sidesOf_;                         // marker id -> 1 left | 2 right, 4 bottom | 8 top of its surface
    std::string anchor_;
    PlacementCalibrationConfig config_;
    std::vector<Frame> frames_;
    std::map<std::string, int> counts_;                  // samples per corrected surface, for progress
};

// The screens with each corrected surface's corners carried by its correction (the others as they are), and the
// gaps of the seams beside them as measured on the corrected corners.
Screens applyPlacement(const Screens& screens, const std::vector<SurfaceCorrection>& corrections);

// Kept in the stereo mode's private directory (placement.json, 0600 in a 0700 directory; personal calibration
// data, never committed): the screens file's SHA-256 it belongs to, each surface's correction and the markers
// left out.
struct SavedPlacement {
    std::string screensSha256;
    std::vector<SurfaceCorrection> surfaces;
    std::vector<int> excludedMarkers;
    int64_t calibratedUnixS = 0;
};
std::string placementJson(const SavedPlacement& placement);
SavedPlacement parsePlacement(const std::string& text);              // strict; throws
std::optional<SavedPlacement> loadPlacement(const std::string& path); // nullopt: no file; throws when it is wrong
void savePlacement(const std::string& path, const SavedPlacement& placement);

} // namespace madoverse
