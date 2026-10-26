#pragma once

// The Window process (SPEC 7.1): render loop, eye input, frame-set publication and the local
// HTTP API with the control page. It shows one scene at a time: the built-in foundation_lab, a
// pack from the library or a directory (manifest v2), or a single video as a planar (D0) pack;
// scene changes are prepared in the background and committed at a cycle boundary.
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
    std::string faceMeshPath, faceMeshManifestPath;        // mode camera, optional: dense landmarks (portal::FaceMesh)
    std::string handModelsDir;                             // mode camera, optional: hands (portal::HandTracker) to grab nodes
    std::string viewerPath;                 // viewer.json: eye_z_ref_m (SPEC 10.6); default: reference eye z
    std::string trackingConfigPath;         // tracking states and One Euro (config/sample/tracking-runtime.json format)
    bool serve = false;
    int port = -1;                          // -1: runtime setting, 0: any free port
    std::string webRoot;                    // default: <resource root>/web
    int frames = 0;                         // stop after this many render cycles (0: until stopped)
    std::string outputDir;                  // manifests.jsonl and the last set's JPEGs
    bool outputPng = false;                 // also the last set's images before JPEG, as PNG (preview comparison)
    std::string recordDir;                  // render-eye log, media log (and landmark log in camera mode)
    // Scenes (M5). At most one of: videoPath/audioPath, packDir, scene; else runtime startup_scene.
    std::string packDir;                    // a pack directory outside the library
    std::string scene;                      // library pack: id or id@version
    std::string libraryDir;                 // overrides runtime library_dir
    // M4 media: a single video as a planar_video (D0) pack, and/or ambient audio.
    std::string videoPath, audioPath;
    bool loop = true, startPaused = false;
    double videoPlaneDistanceM = 0.6, videoPlaneFill = 1.3;
    std::string audioBackend;               // default | null | none; empty: runtime audio settings
    std::string mediaReplayPath;            // mode replay: the media log recorded with the eye log
    std::string gameReplayPath;             // mode replay: the trick-art game's log (game.jsonl) recorded with it
    bool testHooks = false;                 // POST /api/v1/debug/decode-stall (tests only)
    bool debugView = false;                 // the processing view at the top left from the start (--debug-view; D toggles it)
    // The experience mode at start (SPEC 2.4, 6.9): window | stereo; empty: runtime experience. The
    // mode's screens come from runtime experience_screens (the window mode falls back to screensPath).
    std::string experience;
    // The stereo mode's phone (SPEC 13.6): the private directory of the listener's TLS key and
    // certificate and phone-devices.json. Empty: ~/Library/Application Support/Madoverse/phone on
    // macOS, <repository>/local/phone elsewhere. Tests pass their own.
    std::string phoneDir;
    // macOS (--present): the Window shows surfaces on its own full-screen windows every display
    // refresh (the screens file's displays, else the anchor surface on the built-in display; FakePresenter
    // in tests); FrameSets are still published at render_target_hz for the pages and records.
    class Presenter* presenter = nullptr;
    // --timecode: every surface shows the render cycle's code (timecode.hpp); with --record, timecode.csv
    // gives each code's render and display times (docs/madoverse/stereo-displays.md, chapter 5).
    bool timecode = false;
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
// The start-up alignment (runtime startup_alignment): skip it now (Space, Return), or start it again (R).
void requestAlignmentSkip();
void requestAlignmentRestart();
// The macOS app shows the alignment's words beside the camera's picture (ui-design-brief.md 4.3b):
// while true, the picture keeps only the circles, the eyes and the bar (false: the words on it, as before).
void setAlignmentWordsByApp(bool byApp);
// The processing view (the window mode's camera, face, eye and view at the top left): on, off (D on the display).
void requestDebugViewToggle();
// The next (+1) or previous (-1) scene of the library, in its order (N / P, arrow keys on the display).
void requestSceneStep(int step);

} // namespace madoverse
