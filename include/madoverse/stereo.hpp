#pragma once

// Two-camera tracking (SPEC 10.2, F06): stereo calibration, triangulation of the five YuNet
// landmarks, fixed-scale rigid head fit, time pairing with bounded queues, and mono fallback.
// Hardware stereo is optional; this software path is required and tested with synthetic input.
#include "madoverse/geometry.hpp"
#include "madoverse/tracking.hpp"
#include "portal/calibration.hpp"
#include "portal/tracking.hpp"

#include <array>
#include <cstdint>
#include <deque>
#include <optional>
#include <set>
#include <string>
#include <tuple>
#include <vector>

namespace madoverse {

using Landmarks = std::array<std::array<double, 2>, 5>;

// Intrinsics identity of a camera calibration (K, distortion, image size), FNV-1a 64 in hex.
std::string intrinsicsHash(const portal::TrackingCalibration& calibration);

// p_Cright = R * p_Cleft + t (OpenCV stereoCalibrate convention, SPEC 9.2).
struct StereoCalibration {
    std::string leftId, rightId, leftIntrinsicsHash, rightIntrinsicsHash;
    RigidTransform rightFromLeft;
    portal::ChessboardSpec board{};
    double rmsPx = 0;
    bool approximate = false;
    uint64_t generation = 1;
    double baselineM() const { return portal::length(rightFromLeft.t); }
};
// Checks IDs, a proper rotation, a baseline of at least 1 cm, and that both intrinsics hashes
// match the cameras' current calibrations.
void validateStereoCalibration(const StereoCalibration& stereo, const portal::TrackingCalibration& left,
                               const portal::TrackingCalibration& right);
StereoCalibration loadStereoCalibration(const std::string& path);
void saveStereoCalibration(const StereoCalibration& stereo, const std::string& path);
// T_W_Cright = T_W_Cleft * inverse(T_Cright_Cleft).
Mat4 worldFromRightCamera(const StereoCalibration& stereo, const portal::TrackingCalibration& left);

// Stereo calibration from chessboard corners seen by both cameras, intrinsics fixed.
StereoCalibration calibrateStereo(const portal::ChessboardSpec& board, const portal::TrackingCalibration& left,
                                  const portal::TrackingCalibration& right, const std::string& leftId,
                                  const std::string& rightId,
                                  const std::vector<std::vector<cv::Point2f>>& leftCorners,
                                  const std::vector<std::vector<cv::Point2f>>& rightCorners);

struct StereoLimits {
    double maxReprojectionRmsPx = 3.0;   // SPEC 10.2 starting value
    double minIntersectionDegrees = 2.0; // SPEC 10.2 starting value
    double maxShapeError = 0.25;         // relative error of landmark distances vs the scaled face model
    double maxFitRmsM = 0.015;           // rigid fit residual
};

struct StereoEye {
    bool valid = false;
    std::string reason;
    Vec3 eyeWorldM{};
    std::array<Vec3, 5> pointsLeftM{};   // triangulated landmarks in the left camera frame
    double reprojectionRmsPx = 0, minIntersectionDegrees = 0, maxShapeError = 0, fitRmsM = 0;
    double cameraDepthM = 0, yawDegrees = 0;
};
// `left` supplies the face model, eye_H, personal scale and T_W_Cleft; `right` its intrinsics.
StereoEye triangulateFace(const StereoCalibration& stereo, const portal::TrackingCalibration& left,
                          const portal::TrackingCalibration& right, const Landmarks& leftPx,
                          const Landmarks& rightPx, const StereoLimits& limits = {});

// ---- Time pairing (SPEC 10.2).
struct CameraFrame {
    std::string cameraId;
    uint64_t epoch = 1, sequence = 0;
    int64_t receivedNs = 0, completedNs = 0;
    std::optional<Landmarks> landmarks;  // none: no usable face in this frame
    double confidence = 1.0;
    bool exposureKnown = false;          // webcams: software_approx, receipt time is not exposure
};
struct PairEvent {
    enum class Kind { pair, leftOnly, rightOnly } kind = Kind::pair;
    CameraFrame left, right;             // only the relevant side is set for single events
    bool interpolated = false;           // right landmarks interpolated to the left receipt time
    int64_t timeDifferenceNs = 0;        // |left - right| receipt; 0 when interpolated
    int64_t representativeNs = 0;        // oldest receipt time of the inputs used (SPEC 10.3)
};
struct PairingStats {
    uint64_t pairs = 0, interpolatedPairs = 0, leftOnly = 0, rightOnly = 0;
    uint64_t droppedCapacity = 0, droppedAge = 0, duplicates = 0, staleEpoch = 0;
};
// Events come out in strictly increasing representative time. A frame is used for at most one new
// output (as the key of a pair or a single); with interpolation, partner frames may feed several
// interpolated pairs but never become a key twice.
//
// Waiting: the capture thread announces each frame at receipt; push() delivers it after inference.
//  - the other camera has shown no frame within max_age (disconnected): no wait, single at once;
//  - a partner within max_time_difference is announced (captured, still in inference): wait for it
//    (bounded by max_age);
//  - otherwise wait until no partner can still be captured inside the pairing window, i.e. until
//    receipt + max_time_difference + max_wait, where max_wait is the slack for the announcement.
// So a slower partner pipeline does not turn pairs into singles, and no wait is added for a dead camera.
class StereoPairer {
public:
    StereoPairer(PairingConfig config, std::string leftId, std::string rightId);
    void announce(const std::string& cameraId, uint64_t epoch, uint64_t sequence, int64_t receivedNs);
    void push(const CameraFrame& frame);
    std::vector<PairEvent> poll(int64_t nowNs);
    const PairingStats& stats() const { return stats_; }
    size_t pending(bool left) const { return left ? left_.size() : right_.size(); }
private:
    struct Slot {
        CameraFrame frame;
        bool usedAsPartner = false;
    };
    PairingConfig config_;
    std::string leftId_, rightId_;
    std::deque<Slot> left_, right_;
    std::deque<std::pair<uint64_t, int64_t>> leftInFlight_, rightInFlight_; // (sequence, receipt)
    int64_t leftLastSeenNs_ = INT64_MIN, rightLastSeenNs_ = INT64_MIN;     // newest receipt announced or pushed
    uint64_t leftEpoch_ = 0, rightEpoch_ = 0;
    std::set<std::tuple<std::string, uint64_t, uint64_t>> seen_;
    std::deque<std::tuple<std::string, uint64_t, uint64_t>> seenOrder_;
    PairingStats stats_;
    int64_t lastEmittedNs_ = INT64_MIN;
    bool remember(const CameraFrame& f);
};

// ---- Observation source selection with mono fallback (SPEC 10.2).
struct StereoTrackerStatus {
    EyeSource mode = EyeSource::none;
    std::string lastStereoReason;
    int recoveryCount = 0;
};
class StereoTracker {
public:
    StereoTracker(StereoCalibration stereo, portal::TrackingCalibration left, portal::TrackingCalibration right,
                  PairingConfig pairing, bool monoFallback, StereoLimits limits = {});
    void announce(const std::string& cameraId, uint64_t epoch, uint64_t sequence, int64_t receivedNs);
    void push(const CameraFrame& frame);
    // Observations for EyeProvider::observe, in time order, each with its own sequence.
    std::vector<Observation> poll(int64_t nowNs);
    const StereoTrackerStatus& status() const { return status_; }
    const StereoPairer& pairer() const { return pairer_; }
private:
    StereoCalibration stereo_;
    portal::TrackingCalibration left_, right_; // right_.worldFromCamera derived from the stereo calibration
    StereoPairer pairer_;
    bool monoFallback_;
    StereoLimits limits_;
    StereoTrackerStatus status_;
    uint64_t sequence_ = 0;
    std::optional<portal::EyeCandidate> mono(const CameraFrame& frame, bool leftCamera) const;
};

constexpr int kStereoRecoveryPairs = 3;          // consistent new pairs before returning to stereo
constexpr double kStereoContinuityM = 0.03;      // stereo vs mono agreement required to return

} // namespace madoverse
