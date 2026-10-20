#pragma once

// Madoverse eye pipeline (SPEC chapter 10, F05, F07, F10). Wraps the existing portal tracking
// engine (states, One Euro, association) and adds the observation source, the observation-range
// gate and the render eye actually used by every surface, plus logs that replay it.
#include "madoverse/geometry.hpp"
#include "portal/tracking.hpp"

#include <array>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace madoverse {

// Where the eye came from. Kept separate from the tracking state (SPEC 10.3).
enum class EyeSource { none, monoPrimary, monoSecondary, stereo, mouse, trajectory, replay, reference };
const char* toString(EyeSource);
EyeSource eyeSourceFromString(const std::string&);

// Depth-axis handling (SPEC 10.6). fixed: z = eye_z_ref_m; smoothed: z strongly smoothed and
// halved around eye_z_ref_m; tracked: z as estimated. In fixed and smoothed the eye moves along the
// ray from the observing camera to the estimated eye until it meets the plane of that z.
enum class ZAxisMode { fixed, smoothed, tracked };
const char* toString(ZAxisMode);
ZAxisMode zAxisModeFromString(const std::string&);

// The single eye all surfaces use in one render cycle (SPEC 7.3 renderEyeWorldM).
struct RenderEye {
    uint64_t cycle = 0;                // render cycle counter of the provider
    int64_t renderNs = 0;              // monotonic time the render eye was chosen
    uint64_t observationSequence = 0;  // last observation fed to the engine (0: none)
    int64_t observedNs = 0;            // representative capture time of that observation (oldest receipt)
    int64_t completedNs = 0;           // estimate completion of that observation
    EyeSource source = EyeSource::none;
    std::string state = "unacquired";  // portal tracking state, or "outside_eyebox"
    Vec3 rawWorldM{}, filteredWorldM{}, renderEyeWorldM{};
    std::string selection;             // why renderEyeWorldM is this value
    bool accepted = false;             // the last observation was accepted
    std::string rejectionReason;
    uint64_t targetGeneration = 0, calibrationGeneration = 0, resetGeneration = 0, timeBaseGeneration = 1;
    // Render-eye log schema 2 (SPEC 10.4, 10.6). rawWorldM is the engine input after the z mode;
    // measuredWorldM is the estimate before it (manual inputs: the input eye).
    ZAxisMode zMode = ZAxisMode::tracked;
    double zBlend = 1;                 // weight of zMode; < 1 while a switch is interpolated
    Vec3 measuredWorldM{};
    Vec3 velocityWorldMps{};           // of the filtered eye between accepted observations
    int64_t extrapolationNs = 0;       // render-time extrapolation applied (before the speed weight)
    double extrapolationWeight = 0;    // 0..1 from the eye speed (0: at rest, no extrapolation)
};

// One observation for the engine: candidates from one camera frame or one stereo pair.
struct Observation {
    uint64_t sequence = 0;
    int64_t observedNs = 0, completedNs = 0;
    EyeSource source = EyeSource::monoPrimary;
    std::vector<portal::EyeCandidate> candidates;
    uint64_t calibrationGeneration = 1;
};

struct EyeProviderConfig {
    portal::TrackingConfig tracking;
    double presentationSeconds = 0;    // 0 disables display interpolation (SPEC 10.3)
    std::vector<EyeBox> volumes;       // material, tracking and installation ranges (SPEC 6.3)
    // SPEC 10.6. eyeZRefM: the viewer's usual distance (viewer.json); unset: the reference eye's z.
    ZAxisMode zMode = ZAxisMode::tracked;
    std::optional<double> eyeZRefM;
    portal::OneEuroConfig zSmoothing{0.3, 0.0, 1.0};
    double zSmoothedGain = 0.5;
    int64_t zTransitionNs = 500'000'000;
    // SPEC 10.4: the filtered eye is carried to the render time with its velocity, for at most
    // extrapolationCapNs and at most the filter's time constant (so it never passes a stop).
    // The weight rises from 0 at extrapolationRestMps to 1 at extrapolationFullMps so a resting
    // eye does not pick up velocity noise. 0 cap: off. Not combined with presentationSeconds.
    int64_t extrapolationCapNs = 0;
    double extrapolationRestMps = 0.04, extrapolationFullMps = 0.12;
    int64_t velocityMaxGapNs = 250'000'000; // accepted observations further apart give no velocity
};

// Single owner of the eye state. Not thread-safe: the frame coordinator calls it. The screens
// configuration is copied; a new configuration means a new provider (or resetTarget).
class EyeProvider {
public:
    EyeProvider(Screens screens, EyeProviderConfig config);
    // Tracked input: filtered exactly once by the engine, never re-filtered on later frames.
    void observe(const Observation& observation);
    // Mouse / trajectory: bypasses the engine and the filter, still passes the observation range.
    // The z mode applies to them with x and y kept; exact (diagnostic fixed eye, tracking off,
    // replay) bypasses it.
    void setManualEye(const Vec3& eye, EyeSource source, int64_t nowNs, bool exact = false);
    void clearManualEye();
    // Explicit discontinuities: target change by the user, or a new time base (e.g. log seek).
    void resetTarget(int64_t notBeforeCaptureNs);
    void changeTimeBase();
    // The material's supported eye volume changes with the scene (SPEC 6.3); the screens' volume
    // stays. The tracking state is kept: a scene change does not restart tracking (SPEC 14.4).
    void setMaterialVolumes(std::vector<EyeBox> volumes);
    // Depth-axis mode for every surface. immediate: during a scene fade; otherwise z moves to the
    // new mode's value over zTransitionNs. A switch during a switch starts from the blend.
    void setZMode(ZAxisMode mode, int64_t nowNs, bool immediate);
    ZAxisMode zMode() const { return zMode_; }
    double eyeZRefM() const { return zRef_; }
    // Once per render cycle: ages the tracking state and chooses the render eye.
    RenderEye frame(int64_t nowNs);
    const RenderEye& last() const { return last_; }
private:
    using ZWeights = std::array<double, 3>; // fixed, smoothed, tracked
    ZWeights zWeightsAt(int64_t ns) const;
    double planeZ(const ZWeights& w, double measuredZ, double smoothedZ) const;
    void forgetMotion();
    Screens screens_;
    EyeProviderConfig config_;
    portal::TrackingEngine engine_;
    std::unique_ptr<portal::EyePresentation> presentation_;
    EyeGate gate_;
    RenderEye last_;
    EyeSource trackedSource_ = EyeSource::none;
    std::optional<std::pair<Vec3, EyeSource>> manual_;
    bool manualExact_ = false;
    uint64_t cycle_ = 0, timeBase_ = 1;
    int64_t lastObservedNs_ = 0, lastCompletedNs_ = 0;
    // z mode
    ZAxisMode zMode_ = ZAxisMode::tracked;
    double zRef_ = 0;
    ZWeights zFrom_{0, 0, 1};
    int64_t zSwitchNs_ = 0;
    bool zSwitching_ = false;
    portal::OneEuroFilter zTracked_, zManual_;
    int64_t zManualNs_ = 0;            // time of the last manual z sample (a repeated time is not a new sample)
    double zManualSmoothed_ = 0;
    double smoothedZ_ = 0;             // latest smoothed z of accepted observations
    bool haveSmoothedZ_ = false;
    Vec3 rayOrigin_{}, measured_{};
    bool haveRayOrigin_ = false;
    // extrapolation
    Vec3 previousFiltered_{}, velocity_{}, offset_{};
    int64_t previousCaptureNs_ = 0, offsetNs_ = 0;
    uint64_t previousReset_ = 0, previousTarget_ = 0;
    bool havePrevious_ = false, haveVelocity_ = false;
    double cutoffHz_ = 0;
};

// Render-eye log (versioned CSV, no images). Replay returns the logged render eyes unchanged.
// Writes schema 2; reads schemas 1 (M5, without the z-mode and extrapolation columns) and 2.
class RenderEyeLog {
public:
    explicit RenderEyeLog(const std::string& path);
    ~RenderEyeLog();
    RenderEyeLog(const RenderEyeLog&) = delete;
    RenderEyeLog& operator=(const RenderEyeLog&) = delete;
    void write(const RenderEye&);
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
std::vector<RenderEye> readRenderEyeLog(const std::string& path);

// Time-stamped 2D landmarks of one face candidate in one camera frame (SPEC 17.3). Used to
// replay pairing, stereo geometry and tracking states; re-evaluating the detector needs images.
struct LandmarkObservation {
    std::string cameraId;
    uint64_t cameraEpoch = 1, frameSequence = 0;
    int64_t receivedNs = 0, completedNs = 0;
    bool exposureKnown = false;        // ordinary webcams: false (receipt time is not exposure)
    int candidateIndex = 0;            // -1: frame without any face
    double confidence = 0;
    std::array<double, 4> rectanglePx{};
    std::array<std::array<double, 2>, 5> landmarksPx{};
};
class LandmarkLog {
public:
    explicit LandmarkLog(const std::string& path);
    ~LandmarkLog();
    LandmarkLog(const LandmarkLog&) = delete;
    LandmarkLog& operator=(const LandmarkLog&) = delete;
    void write(const LandmarkObservation&);
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
std::vector<LandmarkObservation> readLandmarkLog(const std::string& path);

// viewer.json (SPEC 9.1): the viewer's usual viewing distance eye_z_ref_m (W z, default 0.8 m when
// written by calibration). The face model stays in the tracking calibration for now.
struct ViewerConfig {
    double eyeZRefM = 0.8;
};
ViewerConfig loadViewerConfig(const std::string& path);

// Builds the mono observation of one camera frame: every face candidate of the frame (entries with
// candidateIndex >= 0) goes through PnP with the camera's tracking calibration (cold start: no
// previous pose). Candidates carry the camera centre as their ray origin (SPEC 10.6).
Observation monoObservation(const portal::TrackingCalibration& calibration, uint64_t sequence,
                            const std::vector<LandmarkObservation>& frameFaces, int64_t receivedNs,
                            int64_t completedNs, EyeSource source = EyeSource::monoPrimary);

// Builds mono observations over a sequence of frames with warm-started PnP (SPEC 10.4): each
// frame's pose starts from the previous one. Live camera and landmark-log replay feed the same
// frames in the same order and therefore get identical observations.
class MonoObservationBuilder {
public:
    MonoObservationBuilder(portal::TrackingCalibration calibration, bool warmStart);
    Observation build(uint64_t sequence, const std::vector<LandmarkObservation>& frameFaces, int64_t receivedNs,
                      int64_t completedNs, EyeSource source = EyeSource::monoPrimary);
private:
    portal::FacePoseSolver solver_;
    uint64_t generation_;
};

// cameras.json (SPEC 9.1). Each camera refers to a combined tracking calibration written by
// `portal-calibrate combine` (intrinsics + T_W_C + viewer face model).
struct PairingConfig {
    size_t maxQueue = 3;
    int64_t maxAgeNs = 100'000'000, maxWaitNs = 5'000'000, maxTimeDifferenceNs = 20'000'000;
    bool interpolate = false;          // linear landmark interpolation of the partner camera
};
struct CameraEntry {
    std::string id, device, trackingCalibration;
    int width = 1280, height = 720;
    double fps = 30;
    bool enabled = true;
    // Capture conditions (SPEC 10.4); see portal::CameraTrackerOptions.
    std::string pixelFormat = "auto";      // auto | MJPG | YUYV
    std::string exposure = "unchanged";    // unchanged | auto | manual
    int exposureAbsolute = 0;              // manual: 100 us units
    bool keepFrameRate = true;             // exposure_auto_priority 0
    int detectInterval = 3;                // detector every n-th frame, optical flow in between
    bool warmStartPose = true;
};
struct CamerasConfig {
    std::string mode = "mono_pnp";     // mono_pnp | stereo_landmarks
    std::string primaryId = "cam_primary", secondaryId, stereoCalibration;
    std::vector<CameraEntry> cameras;
    PairingConfig pairing;
    bool monoFallback = true;
    bool migratedFromLegacy = false;   // built from a single legacy tracking calibration
};
// Reads cameras.json, or a legacy single-camera tracking calibration (as cam_primary, mono_pnp).
// Relative paths resolve against the file's directory. mono_pnp never requires stereo files.
CamerasConfig loadCamerasConfig(const std::string& path);
void validateCamerasConfig(const CamerasConfig&);

} // namespace madoverse
