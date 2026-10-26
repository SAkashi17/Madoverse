#pragma once

// The stereo mode's eye: the phone camera's optical centre (SPEC 10.7, M14).
// The phone sends, for every camera frame, the ids and image corners of the printed markers it
// found, its camera's intrinsics and the capture time (SPEC 13.6). PhoneEye solves the camera's
// pose in W from them (estimateMarkerPose, marker_pose.hpp), filters the optical centre per axis
// with a constant-velocity Kalman filter fed at the capture times, carries it to the time the
// picture is seen (at most 100 ms), and holds the last eye when no usable pose is fresh:
// phone_stale after 150 ms (no_markers: messages arrive but no marker pose is usable;
// no_messages: nothing arrives), phone_lost after 2 s, phone_disconnected without a connection.
// Only the position is the eye; the orientation is kept separately for the game (SPEC 6.10).
// Neither the depth-axis mode (10.6) nor the viewpoint gain (10.5) applies.
//
// Deterministic: the same events in the same order with the same frame times give the same eyes,
// so a recording of the events (PhoneLog) replays the render eyes exactly (SPEC 17.3, T29).
#include "madoverse/geometry.hpp"
#include "madoverse/marker_pose.hpp"
#include "madoverse/tracking.hpp"

#include <cstdint>
#include <deque>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace madoverse {

// One "markers" message as the Window received it (SPEC 13.6).
struct PhoneMarkersFrame {
    uint64_t seq = 0;
    int64_t capturePhoneNs = 0;     // t_capture_ns, the phone's clock
    CameraIntrinsics intrinsics;    // of the image the corners were measured in
    int orientationDeg = 0;         // how the phone shows the sensor image: 0, 90, 180 or 270 (clockwise)
    std::vector<MarkerDetection> markers;
};

// ---- Clock (SPEC 13.6): ping/pong every second; the offset of the shortest round trip of the last ten.
// t1: the phone sends ping (phone clock), t2: the Window receives it, t3: the Window sends pong
// (Window clock), t4: the phone receives the pong (phone clock; it reports t4 with its next ping).
struct ClockExchange {
    int64_t t1 = 0, t2 = 0, t3 = 0, t4 = 0;
    int64_t rttNs() const { return (t4 - t1) - (t3 - t2); }
    int64_t offsetNs() const { return ((t2 - t1) + (t3 - t4)) / 2; } // Window - phone
};
// A phone that does not report t4 (no last_pong) still gives the one-way estimate: the smallest
// arrival - send (t2 - t1) of the recent pings, which is the offset plus the fastest one-way delay
// (a few ms on Wi-Fi: the capture times come out that much late). The round trip wins once present.
class PhoneClock {
public:
    static constexpr size_t kWindow = 10;
    // Inconsistent exchanges (negative round trip, t3 before t2, a round trip over 2 s) are ignored.
    bool add(const ClockExchange& exchange);
    void addOneWay(int64_t t1, int64_t t2);
    bool synced() const { return !recent_.empty() || !oneWay_.empty(); }
    bool roundTrip() const { return !recent_.empty(); }
    int64_t offsetNs() const;  // of the shortest round trip among the recent ones (0 when not synced)
    int64_t rttNs() const;     // that round trip (0 for the one-way estimate)
    uint64_t exchanges() const { return accepted_; }
    void reset();
private:
    std::deque<ClockExchange> recent_;
    std::deque<int64_t> oneWay_; // t2 - t1
    uint64_t accepted_ = 0;
};

// The capture time in the Window's clock: the phone's time plus the offset once synced, else the
// arrival. Never later than the arrival (a capture cannot follow its delivery; such an offset error
// is clamped and counted).
struct CaptureTime {
    int64_t ns = 0;
    std::string source;             // clock | arrival
    bool clamped = false;
};
CaptureTime windowCaptureTime(const PhoneClock& clock, int64_t capturePhoneNs, int64_t receivedNs);

// ---- What reaches the eye, in order.
struct PhoneEvent {
    enum class Kind { connected, disconnected, markers, shoot }; // shoot: the light arrow (the game's, not the eye's)
    Kind kind = Kind::markers;
    int64_t ns = 0;                 // when it happened (markers: the arrival), Window clock
    std::string device;             // connected: the device id
    PhoneMarkersFrame frame;        // markers
    int64_t captureNs = 0;          // markers: the capture time in the Window's clock
    std::string timeSource;         // markers: clock | arrival
    uint64_t seq = 0;               // shoot: the phone's shot number (captureNs: when it was shot, Window clock)
};
const char* toString(PhoneEvent::Kind);
// Messages delivered together are applied in the order of their capture times (SPEC 10.7: the
// arrival's Wi-Fi jitter is removed by the capture time): each run of markers events is sorted by
// captureNs (stable); connection events keep their place.
void orderPhoneEvents(std::vector<PhoneEvent>& events);

struct PhoneEyeConfig {
    MarkerPoseOptions pose;                     // phone.pose_inlier_px, phone.pose_max_rms_px
    int64_t staleNs = 150'000'000;              // phone.stale_ms
    int64_t lostNs = 2'000'000'000;             // phone.lost_s
    // Prediction to the display (SPEC 10.4, 10.7): the Kalman eye at its capture time is carried with
    // its velocity to the render time plus displayLatencyNs, at most predictionCapNs (<= 100 ms). The
    // weight rises from 0 at restMps to 1 at fullMps (a resting phone does not pick up velocity noise).
    int64_t predictionCapNs = 100'000'000;
    int64_t displayLatencyNs = 0;
    double restMps = 0.04, fullMps = 0.12;
    // The measurement noise: max(noiseScale x the pose's 1 sigma, noiseFloorM). The pose's sigma comes from
    // its corner residuals and is about a quarter of its real error (phone-markers.md 7), hence the scale.
    // Synthetic (0.5 px, 0.65 m, 60 Hz): scale 5 and accel 1 keep a still phone's velocity below the
    // prediction's rest speed (37 mm/s) and follow 0.3 m/s delivered 50 ms late within 2.3 mm. Starting
    // values: to be set from the real phone's recordings.
    double noiseScale = 5, noiseFloorM = 0.001;
    double accel = 1.0;                         // white acceleration noise [m/s^2/sqrt(Hz)]
    double gateSigma = 4;                       // innovations beyond this many sigma are left out (0: no gate)
    int64_t maxGapNs = 250'000'000;             // poses further apart start the filter again
    int64_t resumeNs = 300'000'000;             // from the held eye back to the tracked eye
    int64_t previousPoseMaxAgeNs = 500'000'000; // the previous pose helps the solver (ambiguity) when this recent
    int64_t maxMessageAgeNs = 1'000'000'000;    // a capture older than this at its arrival is not used
    double orientationTimeConstantS = 0.05;     // smoothing of the orientation (the game only)
    std::vector<EyeBox> volumes;                // material ranges; the screens' observation volume is added
};

// The last pose and the counters, for the status, the phone (pose_status) and the log.
struct PhoneEyeStatus {
    std::string state = "phone_disconnected";   // tracking | phone_stale | phone_lost | phone_disconnected | outside_eyebox
    std::string reason;                         // no_markers | no_messages | (out of range: the gate's reason) | ""
    bool connected = false;
    std::string device;
    uint64_t messages = 0, poses = 0, failures = 0, gated = 0, outOfOrder = 0, tooOld = 0, clamped = 0;
    std::map<std::string, uint64_t> failureReasons; // estimateMarkerPose's reasons
    // The last markers message's pose.
    uint64_t lastSeq = 0;
    bool lastOk = false;
    std::string lastReason;                     // estimateMarkerPose's reason, gated, out_of_order, too_old
    int markersSeen = 0, markersUsed = 0;
    double rmsPx = 0, maxPx = 0, positionSigmaMm = 0, rotationSigmaDeg = 0;
    bool planar = false;
    std::string timeSource;
    int64_t lastMessageNs = 0, lastPoseCaptureNs = 0; // arrival of the last message; capture of the last usable pose
    double poseAgeMs = -1;                      // at the last frame; -1 before any pose
};

// The camera at the render time (the game, SPEC 6.10): the render eye with the smoothed orientation.
struct PhoneView {
    bool valid = false;
    RigidTransform worldFromCamera;             // OpenCV camera axes (x right, y down, z forward) to W
    CameraIntrinsics intrinsics;
    int orientationDeg = 0;
    int64_t captureNs = 0;                      // of the last usable pose
};

class PhoneEye {
public:
    PhoneEye(Screens screens, MarkerLayout layout, PhoneEyeConfig config);
    // Events in order (orderPhoneEvents); a markers event is solved here.
    void apply(const PhoneEvent& event);
    // Once per render cycle: the eye for every surface (source phone).
    RenderEye frame(int64_t nowNs);
    // The scene's supported eye volume (SPEC 6.3); the screens' observation volume stays.
    void setMaterialVolumes(std::vector<EyeBox> volumes);
    const PhoneEyeStatus& status() const { return status_; }
    PhoneView view() const { return view_; }
    const MarkerLayout& layout() const { return layout_; }
private:
    void markers(const PhoneEvent& event);
    Screens screens_;
    MarkerLayout layout_;
    PhoneEyeConfig config_;
    EyeGate gate_;
    PhoneEyeStatus status_;
    PhoneView view_;
    uint64_t cycle_ = 0, connection_ = 0;
    int64_t connectedNs_ = 0, lastFedNs_ = 0;
    bool havePose_ = false;                     // a usable pose in this connection
    MarkerPose previous_;                       // the last pose the solver returned ok
    int64_t previousNs_ = 0;
    bool havePrevious_ = false;
    Vec3 rawEye_{};
    uint64_t poseSeq_ = 0;
    int64_t poseArrivalNs_ = 0;
    // Kalman per axis (position, velocity, covariance) at kalmanNs_.
    struct Axis {
        double p = 0, v = 0, p00 = 0, p01 = 0, p11 = 0;
    };
    std::array<Axis, 3> kalman_{};
    bool haveKalman_ = false;
    int64_t kalmanNs_ = 0;
    int gatedRun_ = 0;
    // Orientation (quaternion w, x, y, z) smoothed over the usable poses.
    std::array<double, 4> orientation_{1, 0, 0, 0};
    bool haveOrientation_ = false;
    int64_t orientationNs_ = 0;
    CameraIntrinsics intrinsics_;
    int orientationDeg_ = 0;
    // The shown eye (before the gate): held while no pose is fresh, then joined again over resumeNs.
    Vec3 shown_{};
    bool holding_ = true, resuming_ = false;
    Vec3 resumeFrom_{};
    int64_t resumeStartNs_ = 0;
};

// ---- Recording (SPEC 10.7, 17.1): every applied event (with the markers' ids, corners and the
// intrinsics; never images) and every frame time, as versioned JSON lines. Replaying the lines through
// a new PhoneEye gives the same render eyes (replayPhoneLog).
struct PhoneLogEntry {
    bool frame = false;                         // a frame call (nowNs) or an event
    int64_t frameNs = 0;
    PhoneEvent event;
};
class PhoneLog {
public:
    explicit PhoneLog(const std::string& path);
    ~PhoneLog();
    PhoneLog(const PhoneLog&) = delete;
    PhoneLog& operator=(const PhoneLog&) = delete;
    void event(const PhoneEvent& event, const PhoneEyeStatus& after);
    void frame(int64_t nowNs, const RenderEye& eye);
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
std::vector<PhoneLogEntry> readPhoneLog(const std::string& path);
// The render eyes of the logged frames, solved again from the logged markers.
std::vector<RenderEye> replayPhoneLog(const Screens& screens, const MarkerLayout& layout, const PhoneEyeConfig& config,
                                      const std::vector<PhoneLogEntry>& entries);

} // namespace madoverse
