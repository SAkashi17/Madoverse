#pragma once

// runtime.json (SPEC 9.1, 16.2): the Window's rendering, streaming and logging limits.
// Only the keys implemented so far are accepted; unknown keys are rejected rather than ignored.
#include <array>
#include <cstdint>
#include <map>
#include <string>
#include <utility>
#include <vector>

namespace madoverse {

// Viewpoint (SPEC 10.4-10.6, 16.2): the settings of "viewpoint", which an experience mode's profile
// in "viewpoint_profiles" overrides key by key (SPEC 6.9, 10.6).
struct ViewpointSettings {
    // eye_z_mode auto follows the scene pack (or its geometry).
    std::string eyeZMode = "auto";              // auto | fixed | smoothed | tracked
    double renderTimeExtrapolationMs = 100;     // cap of the render-time extrapolation; 0: off
    // measurement: carry the eye at most to the newest measurement (the filter's lag only);
    // display: to the time the picture is seen, beyond the measurement (SPEC 10.4, 2026-10-22).
    std::string prediction = "measurement";
    double displayLatencyMs = 0;                // render to photons, for prediction "display"
    double displaySmoothingMs = 0;              // time constant of the shown eye's spring (0: off)
    std::string estimator = "one_euro";         // one_euro | kalman | imm (SPEC 10.4)
    double immStillMps = 0.01, immSwitchS = 0.3;
    // eye_z_mode smoothed (SPEC 10.6): z = eye_z_ref + gain x (smoothed z - eye_z_ref), the smoothing's min_cutoff,
    // and its speed coefficient (One Euro beta, Hz per m/s of the distance's speed; 0: fixed cutoff).
    double zSmoothedGain = 0.5, zSmoothingHz = 0.3, zSmoothingBeta = 0;
    // ... or a constant-velocity Kalman filter of the distance (z_smoothing kalman: no lag on a steady approach).
    std::string zSmoothing = "one_euro"; // one_euro | kalman | adaptive (the cutoff by the distance's own speed)
    double zKalmanNoiseMm = 60, zKalmanAccel = 1;
    double zSmoothingMaxHz = 8, zSpeedSlowMps = 0.1, zSpeedFastMps = 0.3; // adaptive: z_smoothing_hz below slow, max above fast
    double kalmanGateSigma = 0;                 // outlier gate of the Kalman estimator (0: off)
    double zStepLimitMm = 0;                    // largest one-observation step of z for smoothed/fixed (0: off)
    double edgeExtrapolationMs = 100;           // a face lost at the image edge goes on this long (SPEC 10.5; 0: stop)
    double predictionRestMps = 0.04, predictionFullMps = 0.12; // the prediction's speed weight: 0 below rest, 1 above full
    std::array<double, 3> kalmanNoiseMm{3, 3, 10};
    double kalmanAccel = 2.0;
    std::array<double, 3> viewpointGain{1, 1, 1}; // per-axis viewpoint gain (SPEC 10.5)
    double edgeDim = 0.15;                      // darkening of the edges towards where the eye left (SPEC 10.5)
};

struct RuntimeConfig : ViewpointSettings {
    std::string listenHost = "127.0.0.1";
    int port = 8765;
    double renderTargetHz = 30;
    int jpegQuality = 80;
    int maxInflightRenderCycles = 1;
    int pboSlotsPerSurface = 3;
    int maxBuildingFrameSets = 2;
    double frameSetDeadlineRenderPeriods = 2;
    int maxRetainedFrameSets = 4;
    int encoderWorkers = 4;
    // CPUs for the JPEG encoders: "auto" (on a hybrid CPU, the efficiency cores with the highest
    // maximum frequency, so every image takes a similar time), "all", or a list such as "4-11".
    std::string encoderCpus = "auto";
    uint64_t maxOwnedGpuBytes = 512ull << 20;
    uint64_t maxRetainedJpegBytes = 64ull << 20;
    int maxHttpConnections = 16;
    int httpSendTimeoutMs = 500;
    // Media (SPEC 11, 16.2).
    int maxDecodedCandidateFramesPerAsset = 3;
    uint64_t maxMediaCpuBytes = 512ull << 20;
    std::string videoTransferPolicy = "bt1886"; // bt1886 | as_srgb (streams not tagged sRGB)
    bool audioEnabled = true;
    double audioVolumeDb = -6;
    bool audioMuted = false;
    std::string audioBackend = "default";       // default | null
    double duckDuringVoiceDb = -18;             // phase 2 (kept, not used yet)
    double duckAutoReleaseS = 30;               // phase 2 (kept, not used yet)
    // Scenes (SPEC 7.2, 11.4, 16.2).
    std::string libraryDir = "~/.local/share/madoverse/library";
    std::string startupScene = "last_used";     // last_used | none | <pack id>
    std::string sceneTransition = "fade_black_500ms"; // fade_black_500ms | none
    // How far back the anchor screen leans (2026-10-22): "pack" (as the scene was made, no turn),
    // "lid_sensor" (the MacBook's hinge angle - 90, followed live) or "fixed" (screenTiltFixedDeg).
    // The scene turns by the difference to its manifest's screen_tilt_deg.
    std::string screenTilt = "pack";
    double screenTiltFixedDeg = 0;
    // Camera mode, at start (2026-10-22): draw from the home eye (the reference eye at eye_z_ref) with
    // the camera's view and two guide circles until the viewer's eyes sit on them for 1 s (or Space),
    // then move to the tracked eye over 0.8 s. R starts it again.
    bool startupAlignment = false;
    // "on_request" (the app, 2026-10-23: Home first, the alignment when a mode starts): the alignment
    // is used (startupAlignment true) but starts only when asked (POST /api/v1/alignment restart, R).
    bool startupAlignmentOnRequest = false;
    // Studio (SPEC 7.2): the loopback port the /studio/api/v1 relay forwards to; 0: no Studio.
    int studioPort = 8766;
    // Procedural motion (SPEC 12.7): the most the motion may add to a cycle's drawing (all surfaces).
    double motionMaxCostMs = 4;
    // The user's rain (SPEC 2.4: on top of each scene's own, the user turns the drops on the glass on or
    // off and sets how strong): glass_drops.enabled and glass_drops.scale (0 no rain .. 2, times each
    // scene's glass_drops intensity; the linked rain particles and sound follow). Normal operations,
    // saved here like the volume (SPEC 11.3).
    bool glassDropsEnabled = true;
    double rainScale = 1;
    // Experience modes (SPEC 2.4, 6.9, 16.2): the mode at start (window | stereo) and each mode's
    // screens file (relative paths resolve against the runtime file's directory; see
    // runtimeRelativePath). A mode without one uses the Window's --screens (window) or is not
    // available (stereo).
    std::string experience = "window";
    std::map<std::string, std::string> experienceScreens;
    // The stereo mode's phone connection (SPEC 13.6, 16.2; the listener and the eye are M14).
    struct Phone {
        bool enabled = false;           // true: opens while the stereo mode runs (and an interface is set)
        std::string interface;          // the LAN interface to bind (for example en0); empty: never opens
        int port = 8767;
        double pairingCodeTtlS = 300;
        double staleMs = 150, lostS = 2;
        // The markers around the box (SPEC 10.7, markers-stereo.json; relative to the runtime file,
        // see runtimeRelativePath) and the pose's limits (marker_pose.hpp: a marker with a corner
        // farther than poseInlierPx is not used; a pose whose corners' RMS exceeds poseMaxRmsPx is not used).
        // "" : no printed markers (the screen markers alone).
        std::string markers = "markers-stereo.json";
        double poseInlierPx = 4, poseMaxRmsPx = 2;
        // Markers shown on the screens themselves (the user's decision, 2026-10-26; screen_markers.hpp):
        // ArUco 4x4 squares by the four corners of every enabled surface (seamGapM > 0: off the seams), placed
        // from the screens' corners and added to the printed layout (or used alone when markers is "").
        struct ScreenMarkers {
            bool enabled = false;
            // The black square's side. 20 mm: in blurred, low-contrast synthetic photographs (1920 x 1440, fx 1450)
            // found and within 5 mm up to 65 cm from the box; 15 mm only to 50 cm (2026-10-26).
            double sizeM = 0.02;
            double insetM = 0.004; // from the lit edge to the black square (holds the white border, size / 6)
            double seamGapM = 0;    // from an edge beside another screen (the screens' adjacency) to the black square; 0: as any edge (insetM)
            int firstId = 30;      // enabled surface n (configuration order): firstId + 4n + corner (bottom-left, bottom-right, top-right, top-left)
        } screenMarkers;
        // The placement calibration at every start of the stereo mode (the user's decision, 2026-10-26;
        // placement_calibration.hpp): the screen markers filmed for a few seconds give each other surface's true
        // placement and the markers to leave out. It needs the screen markers and two surfaces or more.
        struct Calibration {
            bool enabled = true;
            int minSamples = 150;      // frames with the anchor's and each other surface's pose (5 s at 30 fps)
            double maxS = 20;          // from the first frame with two markers or more: not ready by then, the last placement stays
        } calibration;
        bool configured() const { return enabled && !interface.empty(); }
    } phone;
    // Stereo-mode surfaces another Mac draws (remote_surface.hpp; the user's decision, 2026-10-26): the
    // second listener off the loopback interface, on the cable to that Mac (Thunderbolt Bridge, bridge0).
    struct RemoteSurfaces {
        bool enabled = false;           // true: opens while the stereo mode runs (and an interface is set)
        std::string interface;          // the interface to bind (bridge0); empty: never opens
        int port = 8768;
        double budgetMs = 10;           // T_N = the cycle's start + budget: every surface shows the cycle then
        double pairingCodeTtlS = 300;
        std::vector<std::string> surfaces; // the surfaces the other Mac draws (the host still draws them for its frame sets)
        bool configured() const { return enabled && !interface.empty() && !surfaces.empty(); }
    } remoteSurfaces;
    // Per experience mode (window | stereo): "viewpoint" with the profile's keys over it. A
    // profile's eye_z_mode is the mode's default: the pack's eye_z_mode wins over it, and a
    // non-auto eye_z_mode in "viewpoint" (the user's override) wins over both. The stereo mode
    // uses neither eye_z_mode nor gain (SPEC 10.7): its profile may not set them otherwise.
    std::map<std::string, ViewpointSettings> viewpointProfiles;
    // The keys each profile set (written back by saveRuntimeConfig).
    std::map<std::string, std::vector<std::string>> viewpointProfileKeys;
    // "viewpoint" with the profile over it (no profile, or an unknown one: "viewpoint" itself).
    ViewpointSettings viewpointFor(const std::string& profile) const;
    int64_t renderPeriodNs() const;
    int64_t frameSetDeadlineNs() const;
};

// Defaults when path is empty. Relative paths in the file (none yet) resolve against it.
// Whether the start-up alignment starts in this cycle: when asked (R, POST /api/v1/alignment
// restart), or on the first cycle unless it waits to be asked (startup_alignment "on_request").
inline bool alignmentStartsNow(bool onRequest, bool startedBefore, bool restartAsked) { return restartAsked || (!startedBefore && !onRequest); }

RuntimeConfig loadRuntimeConfig(const std::string& path);
void validateRuntimeConfig(const RuntimeConfig&);
// Writes every setting (the format loadRuntimeConfig reads) atomically: volume and mute are
// normal operations saved here (SPEC 11.3).
void saveRuntimeConfig(const RuntimeConfig&, const std::string& path);
std::string runtimeConfigJson(const RuntimeConfig&);
// "~/" at the start becomes $HOME.
std::string expandHome(const std::string& path);
// A path written in the runtime file: "~/" expanded, a relative path against the file's directory.
std::string runtimeRelativePath(const std::string& runtimePath, const std::string& value);
// Parses "0-3,6" style lists; throws on malformed input.
std::vector<int> parseCpuList(const std::string& text);
// The CPUs chosen for the encoders and a short reason; empty means no affinity is set.
std::pair<std::vector<int>, std::string> resolveEncoderCpus(const std::string& setting);

} // namespace madoverse
