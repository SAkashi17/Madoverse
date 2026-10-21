#pragma once

// runtime.json (SPEC 9.1, 16.2): the Window's rendering, streaming and logging limits.
// Only the keys implemented so far are accepted; unknown keys are rejected rather than ignored.
#include <array>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace madoverse {

struct RuntimeConfig {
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
    // Studio (SPEC 7.2): the loopback port the /studio/api/v1 relay forwards to; 0: no Studio.
    int studioPort = 8766;
    // Viewpoint (SPEC 10.4-10.6, 16.2). eye_z_mode auto follows the scene pack (or its geometry).
    std::string eyeZMode = "auto";              // auto | fixed | smoothed | tracked
    double renderTimeExtrapolationMs = 100;     // cap of the render-time extrapolation; 0: off
    std::array<double, 3> viewpointGain{1, 1, 1}; // per-axis viewpoint gain (SPEC 10.5)
    double edgeDim = 0.15;                      // darkening of the edges towards where the eye left (SPEC 10.5)
    // Procedural motion (SPEC 12.7): the most the motion may add to a cycle's drawing (all surfaces).
    double motionMaxCostMs = 4;
    int64_t renderPeriodNs() const;
    int64_t frameSetDeadlineNs() const;
};

// Defaults when path is empty. Relative paths in the file (none yet) resolve against it.
RuntimeConfig loadRuntimeConfig(const std::string& path);
void validateRuntimeConfig(const RuntimeConfig&);
// Writes every setting (the format loadRuntimeConfig reads) atomically: volume and mute are
// normal operations saved here (SPEC 11.3).
void saveRuntimeConfig(const RuntimeConfig&, const std::string& path);
std::string runtimeConfigJson(const RuntimeConfig&);
// "~/" at the start becomes $HOME.
std::string expandHome(const std::string& path);
// Parses "0-3,6" style lists; throws on malformed input.
std::vector<int> parseCpuList(const std::string& text);
// The CPUs chosen for the encoders and a short reason; empty means no affinity is set.
std::pair<std::vector<int>, std::string> resolveEncoderCpus(const std::string& setting);

} // namespace madoverse
