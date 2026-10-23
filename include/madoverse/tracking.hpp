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

// Where the eye came from. Kept separate from the tracking state (SPEC 10.3). phone: the stereo
// mode's phone camera (SPEC 10.7, phone_eye.hpp).
enum class EyeSource { none, monoPrimary, monoSecondary, stereo, mouse, trajectory, replay, reference, phone };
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
    // Schema 3 (SPEC 10.5): the real eye (after the z mode, extrapolation and the hold, before the
    // viewpoint gain), the gain, and the darkening of the screen edges towards where the eye left.
    Vec3 realWorldM{};
    std::array<double, 3> gain{1, 1, 1};
    Vec3 edgeDimDirection{};           // unit vector in W (zero: no direction)
    double edgeDimStrength = 0;        // 0..1, already faded in or out
};

// One observation for the engine: candidates from one camera frame or one stereo pair.
struct Observation {
    uint64_t sequence = 0;
    int64_t observedNs = 0, completedNs = 0;
    EyeSource source = EyeSource::monoPrimary;
    std::vector<portal::EyeCandidate> candidates;
    uint64_t calibrationGeneration = 1;
};

// A constant-velocity Kalman filter of one value (the distance of eye_z_mode smoothed with z_smoothing
// kalman): unlike the One Euro low-pass it does not lag a steady approach (SPEC 10.6).
struct ZKalman {
    double p = 0, v = 0, p00 = 0, p01 = 0, p11 = 0;
    int64_t ns = 0;
    bool have = false;
    // A gap longer than maxGapNs (or time going back) starts again at the sample.
    double filter(double z, int64_t observedNs, double noiseM, double accel, int64_t maxGapNs);
    void reset() { have = false; }
};

// The distance by its own speed (z_smoothing adaptive): a low-pass of the ZKalman position whose cutoff
// rises from minHz below slowMps to maxHz above fastMps of the ZKalman speed. A sideways move, where the
// five-point distance wavers by centimetres, stays calm; a move toward the screen is followed.
struct ZAdaptive {
    ZKalman kalman;
    double z = 0, cutoffHz = 0;
    int64_t ns = 0;
    bool have = false;
    double filter(double z, int64_t observedNs, double noiseM, double accel, int64_t maxGapNs, double minHz, double maxHz, double slowMps,
                  double fastMps);
    void reset() { have = false; kalman.reset(); }
};

struct EyeProviderConfig {
    portal::TrackingConfig tracking;
    double presentationSeconds = 0;    // 0 disables display interpolation (SPEC 10.3)
    std::vector<EyeBox> volumes;       // material, tracking and installation ranges (SPEC 6.3)
    ViewRule viewRule = ViewRule::window; // the stereo mode's screens admit eyes outside the box (geometry.hpp)
    // SPEC 10.6. eyeZRefM: the viewer's usual distance (viewer.json); unset: the reference eye's z.
    ZAxisMode zMode = ZAxisMode::tracked;
    std::optional<double> eyeZRefM;
    portal::OneEuroConfig zSmoothing{0.3, 0.0, 1.0};
    bool zSmoothingKalman = false;     // smoothed: the distance through ZKalman instead of zSmoothing
    bool zSmoothingAdaptive = false;   // ... or through ZAdaptive (min cutoff: zSmoothing.minCutoffHz)
    double zKalmanNoiseM = 0.06, zKalmanAccel = 1.0;
    double zAdaptiveMaxHz = 4.0, zAdaptiveSlowMps = 0.05, zAdaptiveFastMps = 0.2;
    double zSmoothedGain = 0.5;
    int64_t zTransitionNs = 500'000'000;
    // SPEC 10.4: the filtered eye is carried to the render time with its velocity, for at most
    // extrapolationCapNs and at most the filter's time constant (so it never passes a stop).
    // The weight rises from 0 at extrapolationRestMps to 1 at extrapolationFullMps so a resting
    // eye does not pick up velocity noise. 0 cap: off. Not combined with presentationSeconds.
    int64_t extrapolationCapNs = 0;
    double extrapolationRestMps = 0.04, extrapolationFullMps = 0.12;
    // Prediction to the display (SPEC 10.4, 2026-10-22): instead of stopping at the newest
    // measurement, carry the eye over the filter's lag plus capture -> render -> displayLatencyNs,
    // so a camera that delivers late (a MacBook's, 46-74 ms) is made up. Same cap and weight.
    bool predictToDisplay = false;
    int64_t displayLatencyNs = 0;
    // Display smoothing (SPEC 10.4, 2026-10-22): the shown eye follows the (predicted) tracked eye
    // like a critically damped spring with this time constant, also fed its velocity, so a new
    // observation's correction is spread over time instead of a step every camera frame, while a
    // steady movement is followed without lag. 0: off. Tracked eyes only (manual eyes are exact).
    int64_t displaySmoothingNs = 0;
    // Kalman estimator for the shown eye (SPEC 10.4, 2026-10-22): a constant-velocity Kalman filter
    // per axis on the accepted (z-mode) eyes instead of the One Euro output + velocity x tau. Its
    // position has no lag on a steady movement, so the prediction covers only capture -> display,
    // not the filter's own lag as well (less overshoot for the same smoothness).
    // kalmanNoiseM: measurement noise per axis (m); kalmanAccel: white acceleration noise (m/s^2/sqrt(Hz)).
    bool kalman = false;
    std::array<double, 3> kalmanNoiseM{0.003, 0.003, 0.010};
    double kalmanAccel = 2.0;
    // Outlier gate (2026-10-22): an observation whose innovation exceeds this many standard
    // deviations on any axis is left out of the Kalman estimate (three in a row restart it at the
    // observation: the viewer really moved). 0: off.
    double kalmanGateSigma = 0;
    // IMM (2026-10-22): two models mixed by how well each explains the observations (interacting
    // multiple models): "still" (the position drifts by immStillMps/sqrt(s), no velocity) and the
    // constant-velocity Kalman above. A resting or slow head follows the still model (no prediction
    // noise); a clear movement the constant-velocity one. immSwitchS: the mean time between switches.
    bool imm = false;
    double immStillMps = 0.01, immSwitchS = 0.3;
    // Distance outliers (2026-10-22): the z fed to the smoothed and fixed z rules moves at most this
    // far per observation (a one-frame jump of the estimated distance is limited). 0: off.
    double zStepLimitM = 0;
    int64_t velocityMaxGapNs = 250'000'000; // accepted observations further apart give no velocity
    // SPEC 10.5. When tracking is lost: a face last seen near the image edge goes on with its last
    // velocity for up to edgeExtrapolationNs after its last observation; then the eye moves over
    // boundaryApproachNs to the nearest point of the tracking range (if measured) and is held there.
    std::optional<EyeBox> trackingRange;
    int64_t edgeExtrapolationNs = 100'000'000;
    int64_t boundaryApproachNs = 200'000'000;
    // eye_virtual = eye_ref + gain * (eye_real - eye_ref) per axis (1: the real eye).
    std::array<double, 3> gain{1, 1, 1};
    // Darkening of the screen edges towards where the eye left (0: off), faded over edgeDimFadeNs.
    double edgeDim = 0;
    int64_t edgeDimFadeNs = 200'000'000;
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
    // Runtime settings (SPEC 16.2 viewpoint.gain, edge_dim); validated like the configuration.
    void setGain(const std::array<double, 3>& gain);
    void setEdgeDim(double strength);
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
    void finishObservation(const portal::EyeSample& sample, const Observation& o); // the velocity bookkeeping after an accepted observation
    void updateImm(const double z[3], double dt, bool restart);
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
    ZKalman zKalman_;
    ZAdaptive zAdaptive_;
    int64_t zManualNs_ = 0;            // time of the last manual z sample (a repeated time is not a new sample)
    double zManualSmoothed_ = 0;
    double smoothedZ_ = 0;             // latest smoothed z of accepted observations
    bool haveSmoothedZ_ = false;
    Vec3 rayOrigin_{}, measured_{};
    bool haveRayOrigin_ = false;
    // extrapolation
    Vec3 previousFiltered_{}, velocity_{}, offset_{};
    int64_t previousCaptureNs_ = 0;
    uint64_t previousReset_ = 0, previousTarget_ = 0;
    bool havePrevious_ = false, haveVelocity_ = false;
    double cutoffHz_ = 0;
    // loss and return (SPEC 10.5)
    bool lastNearEdge_ = false, lost_ = false, lostAtEdge_ = false, resuming_ = false;
    int64_t lostSinceNs_ = 0, lostEdgeEndNs_ = 0, resumeNs_ = 0, lastFrameNs_ = 0;
    Vec3 lostFrom_{}, lostVelocity_{}, resumeOffset_{}, lastReal_{}, lostBase_{};
    // Kalman estimator state per axis (position, velocity, covariance) at the last accepted observation.
    struct KalmanAxis {
        double p = 0, v = 0, p00 = 0, p01 = 0, p11 = 0;
    };
    std::array<KalmanAxis, 3> kalman_{};
    std::array<std::array<KalmanAxis, 3>, 2> immModel_{}; // [0] still, [1] constant velocity
    std::array<double, 2> immMu_{{0.5, 0.5}};
    bool haveKalman_ = false;
    int kalmanRejected_ = 0; // consecutive observations left out by the gate
    uint64_t kalmanGated_ = 0;
    int64_t kalmanNs_ = 0;
    uint64_t kalmanReset_ = 0, kalmanTarget_ = 0;
    // Display smoothing: the shown eye and its velocity (spring state) and the last frame time.
    Vec3 smoothEye_{}, smoothVelocity_{};
    bool haveSmooth_ = false;
    int64_t smoothNs_ = 0;
    double edgeDimLevel_ = 0;
    Vec3 edgeDimDirection_{};
};

// Render-eye log (versioned CSV, no images). Replay returns the logged render eyes unchanged.
// Writes schema 3; reads schemas 1 (M5), 2 (M7: z mode, extrapolation) and 3 (M8: real eye, gain, edge dim).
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
    // Landmark log schema 2 (SPEC 10.5): the points still seen (bit i: landmark i), and whether
    // the points were followed by optical flow instead of coming from the detector.
    uint8_t visibleMask = 0x1f;
    bool fromFlow = false;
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
// Writes schema 2; reads schemas 1 (all points seen, detector) and 2.
std::vector<LandmarkObservation> readLandmarkLog(const std::string& path);

// viewer.json (SPEC 9.1): the viewer's usual viewing distance eye_z_ref_m (W z, default 0.8 m when
// written by calibration) and the measured tracking range of each camera configuration (SPEC
// 10.5, W metres). The face model stays in the tracking calibration for now.
struct TrackingRange {
    std::string cameras;               // cameraConfigurationKey() of the configuration it was measured with
    EyeBox box{};
    uint64_t observations = 0;         // distinct accepted observations it was measured from
    double percentile = 1;             // per axis: [p, 100 - p] percent of the measured eyes
    std::string source;                // the recording's file name (no directories)
};
struct ViewerConfig {
    double eyeZRefM = 0.8;
    std::vector<TrackingRange> trackingRanges;
};
ViewerConfig loadViewerConfig(const std::string& path);
void saveViewerConfig(const ViewerConfig& viewer, const std::string& path); // atomic
const TrackingRange* findTrackingRange(const ViewerConfig& viewer, const std::string& cameras);
// The tracking range from a render-eye log recorded in camera mode while the viewer moved to the
// limits: the measured eyes (before the z mode) of distinct accepted observations, per axis between
// the given percentiles. Needs 300 observations and 5 cm on each axis.
TrackingRange measureTrackingRange(const std::vector<RenderEye>& log, const std::string& cameras, double percentile = 1);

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
    int decodeScale = 1;  // frames (and the tracking calibration) are width/scale x height/scale
    double fps = 30;
    bool enabled = true;
    // Capture conditions (SPEC 10.4); see portal::CameraTrackerOptions.
    std::string pixelFormat = "auto";      // auto | MJPG | YUYV
    std::string exposure = "unchanged";    // unchanged | auto | manual
    int exposureAbsolute = 0;              // manual: 100 us units
    bool keepFrameRate = true;             // exposure_auto_priority 0
    int detectInterval = 3;                // detector every n-th frame, optical flow in between
    double landmarkFusion = 0;             // 0..0.9: weight of the flow-carried points on detector frames (FaceLandmarker)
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
// "mono_pnp:cam_primary" or "stereo_landmarks:cam_primary+cam_secondary": the configuration a
// tracking range belongs to (SPEC 10.5: measured per camera configuration).
std::string cameraConfigurationKey(const CamerasConfig& cameras);
void validateCamerasConfig(const CamerasConfig&);

} // namespace madoverse
