#pragma once

#include "portal/geometry.hpp"
#include <array>
#include <functional>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace cv { class Mat; }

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
    // One Euro cutoff of the last accepted sample. 1/(2*pi*cutoff)
    // is the filter's time constant, the lag a render-time extrapolation may make up.
    double filterCutoffHz=0;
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
    double cutoffHz() const { return cutoff_; } // of the last step (min cutoff before the second sample)
private:
    OneEuroConfig config_;
    bool initialized_=false;
    int64_t time_=0;
    Vec3 raw_{},filtered_{},derivative_{};
    double cutoff_=0;
};

struct TrackingConfig {
    OneEuroConfig filter;
    double holdSeconds=0.20,recoverSeconds=0.25,longLossSeconds=0.75;
    int recoveryObservations=3;
    double minConfidence=0.85,maxReprojectionRmsPx=5.0,maxSpeedMps=3.0;
    // Optional: the reprojection limit on the face (millimetres at the eye's depth) instead of pixels,
    // so a near face, whose model misfit is larger in pixels, is not rejected (0: the pixel limit).
    double maxReprojectionRmsMm=0;
    double maxAbsYawDegrees=75.0,maxAssociationDistanceM=0.30;
    double ambiguityDistanceM=0.03;
};
TrackingConfig loadTrackingConfig(const std::string& path);
struct EyeCandidate {
    Vec3 eyeWorldM;
    double confidence=1.0,reprojectionRmsPx=0,cameraDepthM=1.0,yawDegrees=0;
    double reprojectionRmsM=0; // the same error on the face (rms x depth / focal length; 0: unknown)
    // Association also uses image rectangle/landmarks when present (pixel coordinates).
    std::array<double,4> rectanglePx{};
    std::array<std::array<double,2>,5> landmarksPx{};
    bool hasImageGeometry=false;
    std::string rejectionReason; // detector/PnP failure retained in observation logs
    // Centre of the camera that observed this eye (W). The z-axis modes (Madoverse SPEC 10.6)
    // move the eye along the ray from here; without it the eye moves along W z.
    Vec3 rayOriginWorldM{};
    bool hasRayOrigin=false;
    // Madoverse SPEC 10.5: landmarks still seen (a face cut by the image edge keeps >= 3), and
    // whether the face is within half a face width of the image edge (about to leave the view).
    std::array<bool,5> landmarkVisible{{true,true,true,true,true}};
    bool nearImageEdge=false;
    bool landmarksFromFlow=false;      // followed by optical flow, not from the detector
};
// Within fraction x face width (rectangle width) of the image border, or partly outside it.
bool faceNearImageEdge(const std::array<double,4>& rectanglePx,int imageWidth,int imageHeight,double fraction=0.5);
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
    // Re-acquisition after a long loss: one face seen this many times in a row near reacquireEye_.
    int reacquireCount_=0;
    Vec3 reacquireEye_{};
    int64_t reacquireNs_=-1;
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
    double reprojectionRmsM=0; // reprojectionRmsPx at the eye's depth: rms x depth / focal length
    std::array<double,3> rotationVector{},translationM{};
    bool warmStarted=false; // the kept solution came from the previous pose
    int landmarksUsed=0;
    std::string reason;
};
using LandmarkVisibility=std::array<bool,5>;
// initial: a previous pose of the same face used as the starting point of the iterative solve
// (Madoverse SPEC 10.4). The cold solution (EPNP, then ITERATIVE) is computed as well and the
// warm one is kept unless it reprojects worse by more than 0.05 px, so a warm start can only
// choose between near-equal solutions (continuity), never accept a worse fit.
// visible: landmarks to use (all when null). With fewer than five (a face cut by the image edge,
// Madoverse SPEC 10.5) only the warm solve runs: at least three points and a previous pose.
PoseEstimate estimateFacePose(const TrackingCalibration&,
                             const std::array<std::array<double,2>,5>& landmarksPx,
                             const PoseEstimate* initial=nullptr,const LandmarkVisibility* visible=nullptr);

// PnP over a sequence of frames with the previous frame's pose as the initial guess. Stateful:
// a replay must feed the same frames in the same order to get the same poses.
struct FacePoseSolverConfig {
    bool warmStart=true;
    int64_t maxAgeNs=200'000'000;          // older poses are not used as a start
    double maxLandmarkShiftFraction=0.25;  // of the face width; larger jumps start cold
};
class FacePoseSolver {
public:
    explicit FacePoseSolver(TrackingCalibration calibration,FacePoseSolverConfig config={});
    // All faces of one frame. Only the face nearest to the previous one may start warm.
    std::vector<PoseEstimate> solve(const std::vector<std::array<std::array<double,2>,5>>& faces,int64_t captureNs);
    // visibility[i] for faces[i] (same length).
    std::vector<PoseEstimate> solve(const std::vector<std::array<std::array<double,2>,5>>& faces,
                                    const std::vector<LandmarkVisibility>& visibility,int64_t captureNs);
    void reset();
    uint64_t warmStarts() const { return warm_; }
    const TrackingCalibration& calibration() const { return calibration_; }
private:
    TrackingCalibration calibration_;
    FacePoseSolverConfig config_;
    bool have_=false;
    PoseEstimate last_;
    std::array<std::array<double,2>,5> lastLandmarks_{};
    int64_t lastNs_=0;
    bool haveWhole_=false;        // whole (five-point) faces: the reference of partial faces
    PoseEstimate whole_;          // the last one
    double wholeDepthScale_=0;    // its eye distance from five points over that from its two eyes
    uint64_t warm_=0;
};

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

// One hand seen by the camera (2026-10-22): its 21 points in the image, how far apart the thumb and
// index finger tips are, and where the pinch (between those tips) and the palm are in W (from the
// model's metric hand points posed against the image points with the camera's calibration).
struct HandPose {
    std::array<std::array<double,2>,21> imagePx{};
    double presence=0,rightHanded=0,pinchM=0;
    bool posed=false,tracked=false;
    Vec3 pinchWorldM{},palmWorldM{};
};

struct CameraTrackerOptions {
    // Optional: every inference result (all face candidates of one frame, after PnP) before the
    // internal engine. Madoverse feeds these to its own eye provider; called on the inference thread.
    // receivedNs: the frame's time, its capture time stamp where the camera gives one
    // (captureTimeKnown, macOS), else its receipt (SPEC 10.3).
    std::function<void(uint64_t sequence,int64_t receivedNs,int64_t completedNs,const std::vector<EyeCandidate>&,
                       bool captureTimeKnown)> onObservation;
    // Optional: every processed frame (BGR, the decoded size) on the inference thread, for a live view
    // that is shown and never saved (the start-up alignment, 2026-10-22). Keep it short.
    std::function<void(const cv::Mat&)> onPreview;
    // Optional hands (portal::HandTracker, OpenCV 4.8+): the two models and their manifest, and the
    // hands of every processed frame (after its face observation, so the face is not delayed).
    std::string handDetectorPath,handLandmarksPath,handManifestPath;
    std::function<void(uint64_t sequence,int64_t receivedNs,int64_t completedNs,const std::vector<HandPose>& hands)> onHands;
    std::string device="/dev/video0",modelPath,modelManifestPath,calibrationPath,observationLogPath;
    int width=1280,height=720; // the capture mode requested from the camera
    // 1, 2, 4 or 8: frames are decoded (MJPEG, in the DCT domain) or resized (YUYV) to width/scale x
    // height/scale. A full-sensor mode can then cost no more than a cropped one. The tracking
    // calibration is of that decoded size.
    int decodeScale=1;
    int detectorWidth=640; // 0: full capture; resizing does not alter calibration K
    double requestedFps=30;
    // Capture conditions (Madoverse SPEC 10.4). pixelFormat: auto (MJPEG, then YUYV) | MJPG | YUYV.
    std::string pixelFormat="auto";
    std::string exposureMode="unchanged";  // unchanged | auto | manual
    int exposureAbsolute=0;                // manual: V4L2 exposure_time_absolute (100 us units)
    bool keepFrameRate=false;              // auto exposure may not lower the frame rate (exposure_auto_priority 0)
    // Landmarks: the detector runs on every detectInterval-th frame; frames in between follow the
    // landmarks with optical flow (1: detect every frame). The pose solver starts from the last pose.
    int detectInterval=1;
    // On detector frames, the weight of the previous points carried by optical flow (0..0.9,
    // FaceLandmarker): lowers the detector's frame-to-frame noise without lag. 0: off.
    double landmarkFusion=0;
    // Optional dense mesh after the detector (portal::FaceMesh, OpenCV 4.8+): its model and manifest.
    std::string faceMeshPath,faceMeshManifestPath;
    bool warmStartPose=false;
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
    uint64_t detectedFrames=0,flowFrames=0,flowLost=0,warmStarts=0;
    uint64_t detectionMisses=0,partialFaces=0; // detector found nothing while flow kept the face; faces with < 5 points
    std::string captureControls;           // what the camera accepted (exposure, priority)
    std::string captureTiming;             // the camera's own lag (macOS: capture time stamp to delivery)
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
    // The capture or inference stopped on an error (a disconnected camera): the caller may start a
    // new tracker (Madoverse SPEC 14.5).
    bool failed() const;
    void resetTarget(); // explicit user action; keeps the camera and calibration running
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace portal
