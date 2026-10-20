#pragma once

// The Window process (SPEC 7.1): render loop, eye input, frame-set publication and the local
// HTTP API. It shows the foundation_lab pack and, from M4, an optional video on a W-fixed
// diagnostic plane with ambient audio, both driven by one playback clock.
#include "madoverse/geometry.hpp"

#include <memory>
#include <optional>
#include <string>

namespace madoverse {

struct WindowOptions {
    std::string screensPath, runtimePath;
    std::string mode = "trajectory";        // fixed | mouse | trajectory | replay | camera
    std::optional<Vec3> fixedEye;           // mode fixed
    std::string replayPath;                 // mode replay: a render-eye log
    std::string camerasPath, modelPath, modelManifestPath; // mode camera
    bool serve = false;
    int port = -1;                          // -1: runtime setting, 0: any free port
    std::string webRoot;                    // default: <resource root>/web
    int frames = 0;                         // stop after this many render cycles (0: until stopped)
    std::string outputDir;                  // manifests.jsonl and the last set's JPEGs
    std::string recordDir;                  // render-eye log, media log (and landmark log in camera mode)
    // M4 media.
    std::string videoPath, audioPath;
    bool loop = true, startPaused = false;
    double videoPlaneDistanceM = 0.6, videoPlaneFill = 1.3;
    std::string audioBackend;               // default | null | none; empty: runtime audio settings
    std::string mediaReplayPath;            // mode replay: the media log recorded with the eye log
    bool testHooks = false;                 // POST /api/v1/debug/decode-stall (tests only)
};

class WindowApp {
public:
    explicit WindowApp(WindowOptions options);
    ~WindowApp();
    WindowApp(const WindowApp&) = delete;
    WindowApp& operator=(const WindowApp&) = delete;
    // Runs on the calling thread (which owns the OpenGL context) until stopped; returns an exit code.
    int run();
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

// Async-signal-safe requests from signal handlers (SIGINT/SIGTERM stop, SIGHUP reload).
void requestWindowStop();
void requestWindowReload();

} // namespace madoverse
