// madoverse-window: entry point of the Madoverse display core (SPEC 19).
// So far it diagnoses the environment, validates screens and draws geometry diagnostics.
// It never opens a camera, a window, a browser or a network socket.
#include "madoverse/diagnostics.hpp"
#include "madoverse/geometry.hpp"
#include "madoverse/gl_probe.hpp"
#include "madoverse/json.hpp"
#include "portal/yunet_model.hpp"
#include "madoverse/display_map.hpp"
#include "madoverse/display_presenter.hpp"
#include "madoverse/preview.hpp"
#include "madoverse/trick_judge.hpp"
#include "madoverse/window_app.hpp"

#include <opencv2/core/utility.hpp>
#include <opencv2/core/version.hpp>
#include <opencv2/imgcodecs.hpp>

#include <chrono>
#include <cmath>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <map>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#include <fcntl.h>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>

extern char** environ;

namespace {

constexpr const char* kVersion = "0.6.0-m6";
#if defined(__APPLE__)
// macOS (docs/madoverse/macos-port.md): Homebrew's OpenCV; headers and runtime must agree, and
// the pinned models are checked by loading them (--doctor does not open them).
constexpr const char* kRequiredOpenCv = CV_VERSION;
constexpr const char* kPlatform = "macos";
#else
constexpr const char* kRequiredOpenCv = "4.6.0";
constexpr const char* kPlatform = "linux";
#endif

enum Exit { kOk = 0, kUsage = 1, kInvalidConfig = 2, kEnvironment = 3, kOutput = 4 };

const char* boolean(bool value) { return value ? "true" : "false"; }

void usage(std::ostream& out) {
    out << "madoverse-window " << kVersion << ": Madoverse display core (phase 1)\n"
           "  --version            print the version\n"
           "  --doctor             check OpenCV and a headless OpenGL 3.3 Core context (EGL / CGL); JSON on stdout\n"
           "  --check-config PATH  validate a screens JSON (or a legacy layout); JSON summary on stdout\n"
           "  --list-displays      the connected displays (macOS: name, UUID, size, refresh) as JSON, for a surface's\n"
           "                       \"display\" in the screens file; opens nothing (docs/madoverse/stereo-displays.md)\n"
           "  --diagnose-geometry PATH --output DIR [--eye X,Y,Z]\n"
           "                       draw the geometry diagnostics (5 cm ruler, room grid, seam bars, near/far posts)\n"
           "                       through every renderable surface: DIR/<id>.png and DIR/diagnostics.json.\n"
           "                       The default eye is the reference eye.\n"
           "  --run --screens PATH [--runtime PATH] [--mode fixed|mouse|trajectory|replay|camera]\n"
           "        [--eye X,Y,Z] [--replay RENDER_EYE_LOG] [--cameras PATH --model PATH --model-manifest PATH] [--viewer PATH]\n"
           "        [--face-mesh face_landmarks_detector.tflite --face-mesh-manifest PATH] (camera: dense landmarks, OpenCV 4.8+)\n"
           "        [--hand-models DIR] (camera: hand_detector.tflite, hand_landmarks_detector.tflite and hand-models.manifest;\n"
           "                       a pinch takes hold of the pack's grabbable node, OpenCV 4.8+)\n"
           "        [--tracking-config PATH]\n"
           "        [--serve] [--port N] [--frames N] [--output DIR] [--record DIR] [--web-root DIR]\n"
           "        [--pack DIR | --scene ID[@VERSION] | --video PATH [--audio PATH]] [--library DIR] [--output-png]\n"
           "        [--no-loop] [--paused] [--video-plane DISTANCE_M,FILL]\n"
           "        [--audio-backend default|null|none] [--media-replay MEDIA_LOG] [--game-replay GAME_LOG] [--test-hooks] [--present | --present-fake DISPLAYS_JSON]\n"
           "        [--timecode] (every surface shows the render cycle's code; with --record also timecode.csv)\n"
           "        [--debug-view] (camera mode, window mode: the processing view at the top left from the start; D toggles it)\n"
           "        [--experience window|stereo] (the experience mode at start; default runtime experience)\n"
           "        [--phone-dir DIR] (the stereo mode's phone listener: TLS key, certificate, phone-devices.json)\n"
           "                       run the display core: render foundation_lab through every surface and publish\n"
           "                       complete frame sets; --serve opens the loopback HTTP API and /view/<id> pages.\n"
           "                       --video shows a video on a plane behind the anchor surface (one decoder for all\n"
           "                       surfaces), --audio plays ambient sound on this host, both on one playback clock;\n"
           "                       POST /api/v1/playback controls them. --record also writes media.csv, which\n"
           "                       --mode replay --media-replay reproduces with the same --video.\n"
           "                       In the stereo mode --record also writes game.jsonl (the trick-art judge's views);\n"
           "                       --mode replay --game-replay clears the same figures at the same times.\n"
           "                       --present shows surfaces full screen on this Mac's displays (the screens file's\n"
           "                       \"display\" per surface, else the anchor surface on the built-in display); --present-fake\n"
           "                       does the same with a list of displays and opens nothing (tests).\n"
           "                       --pack shows a scene pack (manifest v2), --scene a pack of the library; without\n"
           "                       either, runtime startup_scene (default: the last one used). /control switches scenes.\n"
           "  --render-preview --screens PATH (--pack DIR | --scene ID[@VERSION] [--library DIR]) --output DIR\n"
           "        [--eye X,Y,Z | --points p7|p15|sweep] [--time-ms T | --time-ns T] [--cue ID@TIME_NS ...] [--cleared FIGURE[@TIME_NS] ...]\n"
           "        [--shot X,Y,Z@TIME_NS ...] [--runtime PATH]\n"
           "                       render the pack offline with the Window's renderer: DIR/<point>/<surface>.png;\n"
           "                       --cue starts a cued effect of motion.json at that motion time (a cleared figure)\n"
           "                       --cleared FIGURE[@TIME_NS] takes a trick-art figure as cleared (the island changes)\n"
           "                       --shot X,Y,Z@TIME_NS draws the light arrow shot from the eye at that point (a figure's centre: a hit)\n"
           "  --validate-pack DIR [--screens PATH] [--runtime PATH] [--output DIR]\n"
           "                       check a pack (files, timing, colour, geometry, provenance; with --screens also\n"
           "                       holes, layer edges and back faces from P15, and the trick-art figures' geometry).\n"
           "                       JSON on stdout; exit 0 pass, 2 fail.\n"
           "                       SIGHUP reloads the screens file at a cycle boundary; SIGINT/SIGTERM stop.\n"
           "  --help               show this help\n"
           "Exit codes: 0 ok, 1 usage, 2 invalid screens, 3 environment check failed, 4 output failed, 5 run failed.\n"
           "Only --run --mode camera opens a camera; only --serve opens a (loopback) socket.\n";
}

int doctor() {
    const std::string runtime = cv::getVersionString();
    const bool opencvMatch = runtime == kRequiredOpenCv && std::string(CV_VERSION) == kRequiredOpenCv;
    const madoverse::GlProbeResult gl = madoverse::probeGl();
    const bool ok = opencvMatch && gl.ok;
    std::cout << "{\n"
              << "  \"app\": \"madoverse-window\",\n"
              << "  \"version\": " << madoverse::jsonQuote(kVersion) << ",\n"
              << "  \"phase\": 1,\n"
              << "  \"platform\": " << madoverse::jsonQuote(kPlatform) << ",\n"
              << "  \"ok\": " << boolean(ok) << ",\n"
              << "  \"camera_opened\": false,\n"
              << "  \"opencv\": {\"headers\": " << madoverse::jsonQuote(CV_VERSION) << ", \"runtime\": " << madoverse::jsonQuote(runtime)
              << ", \"required\": " << madoverse::jsonQuote(kRequiredOpenCv) << ", \"match\": " << boolean(opencvMatch) << "},\n"
              << "  \"yunet\": {\"release\": " << madoverse::jsonQuote(portal::requiredYunetModel().release) << ", \"model\": "
              << madoverse::jsonQuote(portal::requiredYunetModel().filename) << ", \"manifest\": " << madoverse::jsonQuote(portal::requiredYunetModel().manifestName) << "},\n"
              << "  \"gl\": {\n"
              << "    \"ok\": " << boolean(gl.ok) << ",\n"
              << "    \"error\": " << madoverse::jsonQuote(gl.error) << ",\n"
              << "    \"context_api\": " << madoverse::jsonQuote(gl.contextApi) << ",\n"
              << "    \"egl_version\": " << madoverse::jsonQuote(gl.eglVersion) << ",\n"
              << "    \"vendor\": " << madoverse::jsonQuote(gl.vendor) << ",\n"
              << "    \"renderer\": " << madoverse::jsonQuote(gl.renderer) << ",\n"
              << "    \"version\": " << madoverse::jsonQuote(gl.version) << ",\n"
              << "    \"glsl\": " << madoverse::jsonQuote(gl.glsl) << ",\n"
              << "    \"context_version\": " << madoverse::jsonQuote(std::to_string(gl.major) + "." + std::to_string(gl.minor)) << ",\n"
              << "    \"core_profile\": " << boolean(gl.coreProfile) << ",\n"
              << "    \"software_renderer\": " << boolean(gl.softwareRenderer) << ",\n"
              << "    \"fbo_rgba8\": " << boolean(gl.fboRgba8) << ",\n"
              << "    \"readback_rgba8\": " << boolean(gl.readbackRgba8) << ",\n"
              << "    \"fbo_rgba16f\": " << boolean(gl.fboRgba16f) << ",\n"
              << "    \"pbo_readback_rgba16f\": " << boolean(gl.pboReadbackRgba16f) << "\n"
              << "  }\n"
              << "}\n";
    return ok ? kOk : kEnvironment;
}

void vec(std::ostream& out, const madoverse::Vec3& p) { out << '[' << p.x << ", " << p.y << ", " << p.z << ']'; }

void surfaceList(std::ostream& out, const madoverse::Screens& screens, const madoverse::Vec3& eye) {
    const madoverse::ViewPlan plan = madoverse::planViews(screens, eye);
    std::map<std::string, std::string> excluded(plan.excluded.begin(), plan.excluded.end());
    out << "  \"surfaces\": [";
    for (size_t i = 0; i < screens.layout.surfaces.size(); ++i) {
        const auto& s = screens.layout.surfaces[i];
        const auto reason = excluded.find(s.id);
        std::string display = "null";
        for (const auto& d : screens.displays)
            if (d.surfaceId == s.id) display = madoverse::selectorJson(d);
        out << (i ? ",\n" : "\n") << "    {\"id\": " << madoverse::jsonQuote(s.id) << ", \"enabled\": " << boolean(s.enabled)
            << ", \"output_px\": [" << s.outputWidth << ", " << s.outputHeight << "], \"display\": " << display
            << ", \"renderable\": " << boolean(reason == excluded.end())
            << ", \"reason\": " << madoverse::jsonQuote(reason == excluded.end() ? "" : reason->second) << "}";
    }
    out << "\n  ],\n  \"required_surface_missing\": " << boolean(plan.requiredMissing) << ",\n";
}

int checkConfig(const std::string& path) {
    try {
        const madoverse::Screens screens = madoverse::loadScreens(path);
        const portal::Layout& layout = screens.layout;
        std::ostringstream out;
        out << std::setprecision(10);
        out << "{\n  \"ok\": true,\n  \"path\": " << madoverse::jsonQuote(path) << ",\n"
            << "  \"format\": " << madoverse::jsonQuote(screens.migratedFromLegacy ? "legacy_layout" : "screens") << ",\n"
            << "  \"calibration_status\": " << madoverse::jsonQuote(layout.calibrationStatus) << ",\n"
            << "  \"world_anchor_surface_id\": " << madoverse::jsonQuote(screens.anchorSurfaceId) << ",\n"
            << "  \"required_surface_ids\": [";
        for (size_t i = 0; i < screens.requiredSurfaceIds.size(); ++i)
            out << (i ? ", " : "") << madoverse::jsonQuote(screens.requiredSurfaceIds[i]);
        out << "],\n  \"reference_eye_world_m\": ";
        vec(out, layout.referenceEye);
        out << ",\n";
        if (screens.hasObservationVolume) {
            out << "  \"observation_volume_m\": {\"min_m\": ";
            vec(out, screens.observationVolume.min);
            out << ", \"max_m\": ";
            vec(out, screens.observationVolume.max);
            out << "},\n";
        }
        out << "  \"at\": \"reference_eye\",\n";
        surfaceList(out, screens, layout.referenceEye);
        out << "  \"adjacency_count\": " << layout.adjacency.size() << "\n}\n";
        std::cout << out.str();
        return kOk;
    } catch (const std::exception& e) {
        std::cout << "{\n  \"ok\": false,\n  \"path\": " << madoverse::jsonQuote(path) << ",\n  \"error\": " << madoverse::jsonQuote(e.what())
                  << "\n}\n";
        return kInvalidConfig;
    }
}

bool parseEye(const std::string& text, madoverse::Vec3& eye) {
    std::istringstream in(text);
    char comma1 = 0, comma2 = 0;
    std::string rest;
    if (!(in >> eye.x >> comma1 >> eye.y >> comma2 >> eye.z) || comma1 != ',' || comma2 != ',' || (in >> rest))
        return false;
    return std::isfinite(eye.x) && std::isfinite(eye.y) && std::isfinite(eye.z);
}

int diagnoseGeometry(const std::string& path, const std::string& outputDir, const madoverse::Vec3* requestedEye) {
    madoverse::Screens screens;
    try {
        screens = madoverse::loadScreens(path);
    } catch (const std::exception& e) {
        std::cerr << "Invalid screens: " << e.what() << "\n";
        return kInvalidConfig;
    }
    const madoverse::Vec3 eye = requestedEye ? *requestedEye : screens.layout.referenceEye;
    try {
        std::filesystem::create_directories(outputDir);
        const auto scene = madoverse::diagnosticScene(screens);
        const madoverse::ViewPlan plan = madoverse::planViews(screens, eye);
        std::vector<std::string> written;
        for (const auto& target : plan.targets) {
            const madoverse::Surface* s = madoverse::findSurface(screens, target.id);
            const std::string file = (std::filesystem::path(outputDir) / (target.id + ".png")).string();
            if (!cv::imwrite(file, madoverse::drawDiagnostics(screens, *s, eye, scene)))
                throw std::runtime_error("Cannot write " + file);
            written.push_back(target.id + ".png");
        }
        std::vector<madoverse::EyeBox> volumes;
        if (screens.hasObservationVolume) volumes.push_back(screens.observationVolume);
        const madoverse::EyeCheck check = madoverse::checkObservation(screens, volumes, eye);
        std::ostringstream out;
        out << std::setprecision(10);
        out << "{\n  \"screens\": " << madoverse::jsonQuote(path) << ",\n  \"scene\": \"foundation_lab_lines\",\n"
            << "  \"eye_world_m\": ";
        vec(out, eye);
        out << ",\n  \"inside_observation_range\": " << boolean(check.inside) << ",\n  \"observation_reason\": "
            << madoverse::jsonQuote(check.reason) << ",\n  \"at\": \"eye_world_m\",\n";
        surfaceList(out, screens, eye);
        out << "  \"images\": [";
        for (size_t i = 0; i < written.size(); ++i) out << (i ? ", " : "") << madoverse::jsonQuote(written[i]);
        out << "]\n}\n";
        const std::string report = (std::filesystem::path(outputDir) / "diagnostics.json").string();
        std::ofstream file(report);
        file << out.str();
        if (!file) throw std::runtime_error("Cannot write " + report);
        std::cout << out.str();
        return plan.requiredMissing ? kInvalidConfig : kOk;
    } catch (const std::exception& e) {
        std::cerr << "Diagnostics failed: " << e.what() << "\n";
        return kOutput;
    }
}

} // namespace

// Madoverse.app (macOS, 2026-10-22): started from the Finder with no arguments, the Window takes its
// arguments from ~/Library/Application Support/Madoverse/app.json ({"schema_version": 1, "args": [...]},
// written by scripts/install-app.sh), writes its output to ~/Library/Logs/Madoverse/madoverse-window.log
// and shows failures in a message box.
bool gAppMode = false;
std::vector<std::string> gStudioCommand; // app.json "studio" (docs/madoverse/app-ui.md)

// The Studio started with the app (docs/madoverse/app-ui.md, 2026-10-23): app.json "studio" is its
// command, its output goes to ~/Library/Logs/Madoverse/madoverse-studio.log. It runs in its own
// process group, knows this process (MADOVERSE_PARENT_PID: it stops by itself when the app is
// gone) and is stopped with the app: SIGTERM, then SIGKILL after 5 s. The Window never waits for
// it; while it is down, display, switching and tracking go on (SPEC 14.4, 14.5).
class StudioChild {
public:
    ~StudioChild() { stop(); }
    void start(const std::vector<std::string>& command, const std::string& log) {
        if (command.empty() || pid_ > 0) return;
        std::vector<std::string> args = command;
        std::vector<char*> argv;
        for (auto& a : args) argv.push_back(a.data());
        argv.push_back(nullptr);
        std::vector<std::string> env;
        for (char** e = environ; e && *e; ++e)
            if (std::string(*e).rfind("MADOVERSE_PARENT_PID=", 0) != 0) env.push_back(*e);
        env.push_back("MADOVERSE_PARENT_PID=" + std::to_string(getpid()));
        std::vector<char*> envp;
        for (auto& e : env) envp.push_back(e.data());
        envp.push_back(nullptr);
        posix_spawn_file_actions_t files;
        posix_spawn_file_actions_init(&files);
        posix_spawn_file_actions_addopen(&files, 0, "/dev/null", O_RDONLY, 0);
        posix_spawn_file_actions_addopen(&files, 1, log.c_str(), O_WRONLY | O_CREAT | O_APPEND, 0644);
        posix_spawn_file_actions_adddup2(&files, 1, 2);
        posix_spawnattr_t attributes;
        posix_spawnattr_init(&attributes);
        posix_spawnattr_setflags(&attributes, POSIX_SPAWN_SETPGROUP);
        posix_spawnattr_setpgroup(&attributes, 0);
        const int failed = posix_spawn(&pid_, argv[0], &files, &attributes, argv.data(), envp.data());
        posix_spawn_file_actions_destroy(&files);
        posix_spawnattr_destroy(&attributes);
        if (failed) {
            pid_ = 0;
            std::cerr << "madoverse-window: the Studio did not start (" << args[0] << ": " << std::strerror(failed) << "); import is unavailable\n";
        } else
            std::cout << "madoverse-window: started the Studio (pid " << pid_ << ", log " << log << ")" << std::endl;
    }
    void stop() {
        if (pid_ <= 0) return;
        kill(-pid_, SIGTERM);
        int status = 0;
        bool done = false;
        for (int i = 0; i < 50 && !done; ++i) {
            done = waitpid(pid_, &status, WNOHANG) == pid_;
            if (!done) std::this_thread::sleep_for(std::chrono::milliseconds(100));
        }
        if (!done) {
            kill(-pid_, SIGKILL);
            waitpid(pid_, &status, 0);
        }
        std::cout << "madoverse-window: stopped the Studio" << (done ? "" : " (killed after 5 s)") << std::endl;
        pid_ = 0;
    }

private:
    pid_t pid_ = 0;
};

std::vector<std::string> appArguments(const std::string& executable) {
    const char* home = std::getenv("HOME");
    const std::filesystem::path config = std::filesystem::path(home ? home : "") / "Library/Application Support/Madoverse/app.json";
    const std::filesystem::path logs = std::filesystem::path(home ? home : "") / "Library/Logs/Madoverse";
    std::error_code error;
    std::filesystem::create_directories(logs, error);
    if (!error) {
        const std::string log = (logs / "madoverse-window.log").string();
        if (std::freopen(log.c_str(), "a", stdout)) std::freopen(log.c_str(), "a", stderr);
        std::cout << "---- Madoverse.app " << executable << "\n" << std::flush;
    }
    std::ifstream in(config);
    if (!in) throw std::runtime_error("設定ファイル " + config.string() + " がありません。リポジトリで make install-app を実行してください。");
    std::stringstream text;
    text << in.rdbuf();
    const madoverse::Json root = madoverse::Json::parse(text.str());
    const madoverse::Json* list = root.isObject() ? root.find("args") : nullptr;
    if (!list || !list->isArray()) throw std::runtime_error(config.string() + " に \"args\"（文字列の配列）がありません。");
    std::vector<std::string> out;
    for (const auto& a : list->items()) {
        if (!a.isString()) throw std::runtime_error(config.string() + " の \"args\" は文字列の配列にしてください。");
        out.push_back(a.string());
    }
    if (const madoverse::Json* studio = root.find("studio")) {
        if (!studio->isArray()) throw std::runtime_error(config.string() + " の \"studio\" は文字列の配列（Studioを起動するコマンド）にしてください。");
        for (const auto& a : studio->items()) {
            if (!a.isString()) throw std::runtime_error(config.string() + " の \"studio\" は文字列の配列にしてください。");
            gStudioCommand.push_back(a.string());
        }
    }
    return out;
}

int main(int argc, char** argv) {
    std::vector<std::string> args(argv + 1, argv + argc);
    // Launched from the Finder: no arguments (old macOS passed one -psn_...).
    const std::string executable = argc > 0 ? argv[0] : "";
    if ((args.empty() || (args.size() == 1 && args[0].rfind("-psn_", 0) == 0)) && executable.find(".app/Contents/MacOS/") != std::string::npos) {
        gAppMode = true;
        try {
            args = appArguments(executable);
        } catch (const std::exception& e) {
            madoverse::DisplayPresenter::alert("Madoverse を起動できませんでした", e.what());
            return kUsage;
        }
    }
    if (args.size() == 1 && args[0] == "--version") {
        std::cout << "madoverse-window " << kVersion << "\n";
        return kOk;
    }
    if (args.size() == 1 && args[0] == "--help") {
        usage(std::cout);
        return kOk;
    }
    if (args.size() == 1 && args[0] == "--doctor") return doctor();
    if (args.size() == 2 && args[0] == "--check-config") return checkConfig(args[1]);
    if (args.size() == 1 && args[0] == "--list-displays") {
        try {
            std::cout << madoverse::displayListJson(madoverse::DisplayPresenter::listDisplays());
            return kOk;
        } catch (const std::exception& e) {
            std::cerr << "madoverse-window: " << e.what() << "\n";
            return kEnvironment;
        }
    }
    if (!args.empty() && args[0] == "--run") {
        madoverse::WindowOptions o;
        bool present = false; // --present: the Window's own full-screen display (macOS)
        std::string fakeDisplays;  // --present-fake: the test presenter's displays
        bool valid = true;
        for (size_t i = 1; valid && i < args.size(); ++i) {
            const std::string& key = args[i];
            auto value = [&]() -> std::string {
                if (i + 1 >= args.size()) {
                    valid = false;
                    return {};
                }
                return args[++i];
            };
            try {
                if (key == "--screens") o.screensPath = value();
                else if (key == "--runtime") o.runtimePath = value();
                else if (key == "--mode") o.mode = value();
                else if (key == "--eye") {
                    madoverse::Vec3 eye;
                    valid = parseEye(value(), eye);
                    o.fixedEye = eye;
                } else if (key == "--replay") o.replayPath = value();
                else if (key == "--cameras") o.camerasPath = value();
                else if (key == "--viewer") o.viewerPath = value();
                else if (key == "--tracking-config") o.trackingConfigPath = value();
                else if (key == "--model") o.modelPath = value();
                else if (key == "--model-manifest") o.modelManifestPath = value();
                else if (key == "--face-mesh") o.faceMeshPath = value();
                else if (key == "--face-mesh-manifest") o.faceMeshManifestPath = value();
                else if (key == "--hand-models") o.handModelsDir = value();
                else if (key == "--serve") o.serve = true;
                else if (key == "--port") o.port = std::stoi(value());
                else if (key == "--frames") o.frames = std::stoi(value());
                else if (key == "--output") o.outputDir = value();
                else if (key == "--record") o.recordDir = value();
                else if (key == "--web-root") o.webRoot = value();
                else if (key == "--pack") o.packDir = value();
                else if (key == "--scene") o.scene = value();
                else if (key == "--library") o.libraryDir = value();
                else if (key == "--output-png") o.outputPng = true;
                else if (key == "--video") o.videoPath = value();
                else if (key == "--audio") o.audioPath = value();
                else if (key == "--no-loop") o.loop = false;
                else if (key == "--paused") o.startPaused = true;
                else if (key == "--video-plane") {
                    const std::string v = value();
                    const auto comma = v.find(',');
                    if (comma == std::string::npos) valid = false;
                    else {
                        o.videoPlaneDistanceM = std::stod(v.substr(0, comma));
                        o.videoPlaneFill = std::stod(v.substr(comma + 1));
                        valid = std::isfinite(o.videoPlaneDistanceM) && std::isfinite(o.videoPlaneFill) && o.videoPlaneDistanceM > 0 &&
                                o.videoPlaneFill > 0;
                    }
                } else if (key == "--audio-backend") {
                    o.audioBackend = value();
                    valid = o.audioBackend == "default" || o.audioBackend == "null" || o.audioBackend == "none";
                } else if (key == "--media-replay") o.mediaReplayPath = value();
                else if (key == "--game-replay") o.gameReplayPath = value();
                else if (key == "--test-hooks") o.testHooks = true;
                else if (key == "--debug-view") o.debugView = true;
                else if (key == "--experience") o.experience = value();
                else if (key == "--phone-dir") o.phoneDir = value();
                else if (key == "--present") present = true;
                else if (key == "--present-fake") fakeDisplays = value();
                else if (key == "--timecode") o.timecode = true;
                else valid = false;
            } catch (...) {
                valid = false;
            }
        }
        if (!valid || (present && !fakeDisplays.empty()) || o.screensPath.empty() || o.frames < 0 || o.port < -1 || o.port > 65535 || (!o.serve && o.frames == 0)) {
            usage(std::cerr);
            if (gAppMode) madoverse::DisplayPresenter::alert("Madoverse を起動できませんでした", "app.json の \"args\" が正しくありません（ログ：~/Library/Logs/Madoverse/）。");
            return kUsage;
        }
        std::signal(SIGINT, [](int) { madoverse::requestWindowStop(); });
        std::signal(SIGTERM, [](int) { madoverse::requestWindowStop(); });
        std::signal(SIGHUP, [](int) { madoverse::requestWindowReload(); });
        std::signal(SIGPIPE, SIG_IGN);
        try {
            if (present) {
                StudioChild studio;
                if (gAppMode && !gStudioCommand.empty()) {
                    const char* home = std::getenv("HOME");
                    studio.start(gStudioCommand, (std::filesystem::path(home ? home : "/tmp") / "Library/Logs/Madoverse/madoverse-studio.log").string());
                }
                // macOS: the application loop on this (main) thread, the Window on a worker.
                return madoverse::DisplayPresenter::run([&](madoverse::DisplayPresenter& presenter) {
                    o.presenter = &presenter;
                    try {
                        madoverse::WindowApp app(o);
                        return app.run();
                    } catch (const std::exception& e) {
                        std::cerr << "madoverse-window: " << e.what() << "\n";
                        if (gAppMode) madoverse::DisplayPresenter::alert("Madoverse を起動できませんでした", e.what());
                        return 5;
                    }
                });
            }
            std::unique_ptr<madoverse::FakePresenter> fake;
            if (!fakeDisplays.empty()) {
                std::ifstream in(fakeDisplays);
                if (!in) throw std::runtime_error("cannot read " + fakeDisplays);
                std::stringstream text;
                text << in.rdbuf();
                fake = std::make_unique<madoverse::FakePresenter>(madoverse::parseDisplayList(madoverse::Json::parse(text.str())));
                o.presenter = fake.get();
            }
            madoverse::WindowApp app(o);
            return app.run();
        } catch (const std::exception& e) {
            std::cerr << "madoverse-window: " << e.what() << "\n";
            return 5;
        }
    }
    if (!args.empty() && (args[0] == "--render-preview" || args[0] == "--validate-pack")) {
        madoverse::OfflineOptions o;
        const bool preview = args[0] == "--render-preview";
        bool valid = true;
        size_t i = 1;
        if (!preview) {
            if (args.size() < 2) valid = false;
            else o.packDir = args[i++];
        }
        for (; valid && i < args.size(); ++i) {
            const std::string& key = args[i];
            if (i + 1 >= args.size()) {
                valid = false;
                break;
            }
            const std::string& v = args[++i];
            try {
                if (key == "--screens") o.screensPath = v;
                else if (key == "--runtime") o.runtimePath = v;
                else if (key == "--output") o.outputDir = v;
                else if (preview && key == "--pack") o.packDir = v;
                else if (preview && key == "--scene") o.scene = v;
                else if (preview && key == "--library") o.libraryDir = v;
                else if (preview && key == "--points") {
                    o.points = v;
                    valid = v == "p7" || v == "p15" || v == "sweep";
                } else if (preview && key == "--time-ms") {
                    const double ms = std::stod(v);
                    valid = std::isfinite(ms) && ms >= 0;
                    o.timeNs = int64_t(std::llround(ms * 1e6));
                } else if (preview && key == "--time-ns") {
                    // Exact content time (a recorded cycle's media.csv value, for comparing procedural motion).
                    size_t used = 0;
                    o.timeNs = std::stoll(v, &used);
                    valid = used == v.size() && o.timeNs >= 0;
                } else if (preview && key == "--cue") {
                    // ID@TIME_NS: a cued effect started at that motion time (SPEC 6.7, 6.10).
                    const auto at = v.rfind('@');
                    size_t used = 0;
                    madoverse::EffectCue cue;
                    valid = at != std::string::npos && at > 0;
                    if (valid) {
                        cue.id = v.substr(0, at);
                        cue.startNs = std::stoll(v.substr(at + 1), &used);
                        valid = used == v.size() - at - 1 && cue.startNs >= 0;
                        o.cues.push_back(cue);
                    }
                } else if (preview && key == "--cleared") {
                    // FIGURE[@TIME_NS]: a trick-art figure taken as cleared (no time: found before), for the island changes.
                    const auto at = v.rfind('@');
                    if (at == std::string::npos) o.cleared[v] = madoverse::kTrickFoundBefore;
                    else {
                        size_t used = 0;
                        const int64_t t = std::stoll(v.substr(at + 1), &used);
                        valid = at > 0 && used == v.size() - at - 1 && t >= 0;
                        o.cleared[v.substr(0, at)] = t;
                    }
                } else if (preview && key == "--shot") {
                    // X,Y,Z@TIME_NS: the light arrow from the eye at this point, shot at this motion time.
                    const auto at = v.rfind('@');
                    madoverse::Vec3 point;
                    valid = at != std::string::npos && at > 0 && parseEye(v.substr(0, at), point);
                    if (valid) {
                        size_t used = 0;
                        const int64_t t = std::stoll(v.substr(at + 1), &used);
                        valid = used == v.size() - at - 1 && t >= 0;
                        o.shots.push_back({point, t});
                    }
                } else if (preview && key == "--eye") {
                    madoverse::Vec3 eye;
                    valid = parseEye(v, eye);
                    o.eyes.push_back({"eye" + std::to_string(o.eyes.size()), eye});
                } else valid = false;
            } catch (...) {
                valid = false;
            }
        }
        if (preview) valid = valid && !o.screensPath.empty() && !o.outputDir.empty() && (o.packDir.empty() != o.scene.empty());
        if (!valid) {
            usage(std::cerr);
            return kUsage;
        }
        return preview ? madoverse::renderPreview(o) : madoverse::validatePack(o);
    }
    if (!args.empty() && args[0] == "--diagnose-geometry") {
        std::string path, output;
        madoverse::Vec3 eye;
        bool haveEye = false, valid = args.size() >= 2;
        if (valid) path = args[1];
        for (size_t i = 2; valid && i < args.size(); i += 2) {
            if (i + 1 >= args.size()) valid = false;
            else if (args[i] == "--output" && output.empty()) output = args[i + 1];
            else if (args[i] == "--eye" && !haveEye) valid = haveEye = parseEye(args[i + 1], eye);
            else valid = false;
        }
        if (valid && !output.empty()) return diagnoseGeometry(path, output, haveEye ? &eye : nullptr);
    }
    usage(std::cerr);
    return kUsage;
}
