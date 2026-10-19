#pragma once

// The Window process (SPEC 7.1): render loop, eye input, frame-set publication and the local
// HTTP API. M3 shows the static foundation_lab pack (contentTimeNs = 0).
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
    std::string recordDir;                  // render-eye log (and landmark log in camera mode)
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
