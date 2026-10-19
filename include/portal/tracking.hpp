#pragma once

#include "portal/geometry.hpp"
#include <array>
#include <functional>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace portal {

enum class TrackingState { unacquired, tracking, holding, waiting, recovering };
const char* toString(TrackingState);
TrackingState trackingStateFromString(const std::string&);
int64_t monotonicNowNs();

struct EyeSample {
    uint64_t sequence=0;
    int64_t captureReceivedNs=0,estimateCompletedNs=0;
    Vec3 eyeRawWorldM{},eyeFilteredWorldM{};
    TrackingState state=TrackingState::unacquired;
    float detectionConfidence=0,reprojectionRmsPx=0;
    uint64_t targetGeneration=0,calibrationGeneration=0;
    // Changes on discontinuities only; renderers compare generations, never reset every frame.
    uint64_t resetGeneration=0;
    bool accepted=false;
    std::string rejectionReason="unacquired";
};

// Render-only interpolation toward observed eyes. Never predicts a future eye,
// changes tracking acceptance, or re-filters an observation with One Euro.
class EyePresentation {
public:
    explicit EyePresentation(double transitionSeconds=0.05);
    Vec3 update(const EyeSample&,int64_t nowNs);
private:
    int64_t durationNs_=0,startedNs_=0,lastNowNs_=0;
    uint64_t sequence_=0,reset_=0,target_=0,calibration_=0;
    Vec3 eye_{},from_{},to_{};
    bool initialized_=false,moving_=false;
};

struct OneEuroConfig { double minCutoffHz=1.0,beta=4.0,derivativeCutoffHz=1.0; };
class OneEuroFilter {
public:
    explicit OneEuroFilter(OneEuroConfig config={});
    Vec3 filter(Vec3 sample,int64_t observedNs);
    void reset();
private:
    OneEuroConfig config_;
    bool initialized_=false;
    int64_t time_=0;
    Vec3 raw_{},filtered_{},derivative_{};
};

struct TrackingConfig {
    OneEuroConfig filter;
    double holdSeconds=0.20,recoverSeconds=0.25,longLossSeconds=0.75;
    int recoveryObservations=3;
    double minConfidence=0.85,maxReprojectionRmsPx=5.0,maxSpeedMps=3.0;
    double maxAbsYawDegrees=75.0,maxAssociationDistanceM=0.30;
    double ambiguityDistanceM=0.03;
};
TrackingConfig loadTrackingConfig(const std::string& path);
struct EyeCandidate {
    Vec3 eyeWorldM;
    double confidence=1.0,reprojectionRmsPx=0,cameraDepthM=1.0,yawDegrees=0;
    // Association also uses image rectangle/landmarks when present (pixel coordinates).
    std::array<double,4> rectanglePx{};
    std::array<std::array<double,2>,5> landmarksPx{};
    bool hasImageGeometry=false;
    std::string rejectionReason; // detector/PnP failure retained in observation logs
};
class TrackingEngine {
public:
    explicit TrackingEngine(Vec3 referenceEye,TrackingConfig config={});
    EyeSample process(uint64_t sequence,int64_t captureNs,int64_t completedNs,
                      const std::vector<EyeCandidate>& candidates,uint64_t calibrationGeneration=1);
    EyeSample advance(int64_t nowNs); // aging only; never filters a repeated observation
    const EyeSample& latest() const { return sample_; }
    void resetTarget(int64_t notBeforeCaptureNs=0); // explicit target change; excludes in-flight older captures
private:
    TrackingConfig config_;
    OneEuroFilter filter_;
    EyeSample sample_;
    Vec3 reference_,lastRaw_{},recoveryStartEye_{};
    EyeCandidate lastCandidate_{};
    int64_t lastInputNs_=-1,lastAcceptedNs_=-1,recoveryStartNs_=-1;
    int64_t notBeforeCaptureNs_=0;
    int recoveryCount_=0;
    bool targetSet_=false,longLossReset_=false,lastAcceptedWasTracking_=false;
    void lose(int64_t now,const std::string& reason,bool ambiguous=false);
};

struct TrackingCalibration {
    int schemaVersion=1,imageWidth=0,imageHeight=0;
    std::array<double,9> cameraMatrix{};
    std::vector<double> distortion;
    Mat4 worldFromCamera=Mat4::identity();
    // YuNet ordering: subject right eye, left eye, nose, right mouth, left mouth.
    // Head axes match OpenCV camera at neutral pose: x right, y down, z forward.
    std::array<Vec3,5> facePointsHeadM{{{-0.0315,-0.025,-0.015},{0.0315,-0.025,-0.015},
                                      {0,0,-0.035},{-0.025,0.030,-0.010},{0.025,0.030,-0.010}}};
    Vec3 eyeHeadM{0,-0.025,-0.015};
    double faceScale=1.0;
    bool approximate=true;
    uint64_t generation=1;
};
TrackingCalibration loadTrackingCalibration(const std::string& path);
void validateTrackingCalibration(const TrackingCalibration&);
struct PoseEstimate {
    bool valid=false;
    Vec3 eyeWorldM;
    double reprojectionRmsPx=0,cameraDepthM=0,yawDegrees=0;
    std::array<double,3> rotationVector{},translationM{};
    std::string reason;
};
PoseEstimate estimateFacePose(const TrackingCalibration&,
                             const std::array<std::array<double,2>,5>& landmarksPx);

// Schema 1 CSV; all timestamps are monotonic nanoseconds, coordinates world metres.
// Logs contain no camera image. Replay consumes the logged filtered sample without re-filtering.
class EyeLog {
public:
    explicit EyeLog(const std::string& path);
    ~EyeLog();
    EyeLog(const EyeLog&)=delete;
    EyeLog& operator=(const EyeLog&)=delete;
    void write(const EyeSample&);
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
class EyeReplay {
public:
    explicit EyeReplay(const std::string& path);
    EyeSample at(int64_t elapsedNs) const; // latest record <= first estimate completion + elapsed; no interpolation
    int64_t durationNs() const;
    const std::vector<EyeSample>& samples() const { return samples_; }
private:
    std::vector<EyeSample> samples_;
};

struct CameraTrackerOptions {
    // Optional: every inference result (all face candidates of one frame, after PnP) before the
    // internal engine. Madoverse feeds these to its own eye provider; called on the inference thread.
    std::function<void(uint64_t sequence,int64_t receivedNs,int64_t completedNs,const std::vector<EyeCandidate>&)> onObservation;
    std::string device="/dev/video0",modelPath,modelManifestPath,calibrationPath,observationLogPath;
    int width=1280,height=720;
    int detectorWidth=640; // 0: full capture; resizing does not alter calibration K
    double requestedFps=30;
    Vec3 referenceEye{0,0,0.8};
    TrackingConfig tracking;
};
struct TrackingMetrics {
    uint64_t captured=0,inferred=0,accepted=0,captureOverwrites=0;
    double elapsedSeconds=0,captureHz=0,inferenceHz=0,acceptedHz=0;
    int64_t newestCaptureNs=0;
    std::string pixelFormat,diagnostic;
    // Preserve the actual inference decision: render-time aging may change engine.latest().
    EyeSample lastObservation;
    uint64_t faceCandidates=0,poseCandidates=0;
    double minPoseReprojectionRmsPx=0,maxPoseReprojectionRmsPx=0;
    int detectorWidth=0,detectorHeight=0;
};
class CameraTracker {
public:
    explicit CameraTracker(CameraTrackerOptions);
    ~CameraTracker();
    CameraTracker(const CameraTracker&)=delete;
    CameraTracker& operator=(const CameraTracker&)=delete;
    // Verifies local model SHA-256 + pinned provenance and calibration before opening camera.
    // No model download. Throws with actionable diagnostic; call only in explicit camera mode.
    void start();
    void stop();
    EyeSample latest(int64_t nowNs=monotonicNowNs());
    TrackingMetrics metrics() const;
    void resetTarget(); // explicit user action; keeps the camera and calibration running
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace portal
