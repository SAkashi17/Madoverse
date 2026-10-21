// madoverse-window: entry point of the Madoverse display core (SPEC 19).
// So far it diagnoses the environment, validates screens and draws geometry diagnostics.
// It never opens a camera, a window, a browser or a network socket.
#include "madoverse/diagnostics.hpp"
#include "madoverse/geometry.hpp"
#include "madoverse/gl_probe.hpp"
#include "madoverse/preview.hpp"
#include "madoverse/window_app.hpp"

#include <opencv2/core/utility.hpp>
#include <opencv2/core/version.hpp>
#include <opencv2/imgcodecs.hpp>

#include <cmath>
#include <csignal>
#include <exception>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <map>
#include <sstream>
#include <string>
#include <vector>

namespace {

constexpr const char* kVersion = "0.6.0-m6";
constexpr const char* kRequiredOpenCv = "4.6.0";

enum Exit { kOk = 0, kUsage = 1, kInvalidConfig = 2, kEnvironment = 3, kOutput = 4 };

std::string quote(const std::string& s) {
    std::ostringstream out;
    out << '"';
    for (unsigned char c : s) {
        if (c == '"' || c == '\\') out << '\\' << c;
        else if (c == '\n') out << "\\n";
        else if (c < 32) out << '?';
        else out << c;
    }
    out << '"';
    return out.str();
}

const char* boolean(bool value) { return value ? "true" : "false"; }

void usage(std::ostream& out) {
    out << "madoverse-window " << kVersion << ": Madoverse display core (phase 1)\n"
           "  --version            print the version\n"
           "  --doctor             check OpenCV and an EGL surfaceless OpenGL 3.3 Core context; JSON on stdout\n"
           "  --check-config PATH  validate a screens JSON (or a legacy layout); JSON summary on stdout\n"
           "  --diagnose-geometry PATH --output DIR [--eye X,Y,Z]\n"
           "                       draw the geometry diagnostics (5 cm ruler, room grid, seam bars, near/far posts)\n"
           "                       through every renderable surface: DIR/<id>.png and DIR/diagnostics.json.\n"
           "                       The default eye is the reference eye.\n"
           "  --run --screens PATH [--runtime PATH] [--mode fixed|mouse|trajectory|replay|camera]\n"
           "        [--eye X,Y,Z] [--replay RENDER_EYE_LOG] [--cameras PATH --model PATH --model-manifest PATH] [--viewer PATH]\n"
           "        [--tracking-config PATH]\n"
           "        [--serve] [--port N] [--frames N] [--output DIR] [--record DIR] [--web-root DIR]\n"
           "        [--pack DIR | --scene ID[@VERSION] | --video PATH [--audio PATH]] [--library DIR] [--output-png]\n"
           "        [--no-loop] [--paused] [--video-plane DISTANCE_M,FILL]\n"
           "        [--audio-backend default|null|none] [--media-replay MEDIA_LOG] [--test-hooks]\n"
           "                       run the display core: render foundation_lab through every surface and publish\n"
           "                       complete frame sets; --serve opens the loopback HTTP API and /view/<id> pages.\n"
           "                       --video shows a video on a plane behind the anchor surface (one decoder for all\n"
           "                       surfaces), --audio plays ambient sound on this host, both on one playback clock;\n"
           "                       POST /api/v1/playback controls them. --record also writes media.csv, which\n"
           "                       --mode replay --media-replay reproduces with the same --video.\n"
           "                       --pack shows a scene pack (manifest v2), --scene a pack of the library; without\n"
           "                       either, runtime startup_scene (default: the last one used). /control switches scenes.\n"
           "  --render-preview --screens PATH (--pack DIR | --scene ID[@VERSION] [--library DIR]) --output DIR\n"
           "        [--eye X,Y,Z | --points p7|p15|sweep] [--time-ms T | --time-ns T] [--runtime PATH]\n"
           "                       render the pack offline with the Window's renderer: DIR/<point>/<surface>.png\n"
           "  --validate-pack DIR [--screens PATH] [--runtime PATH] [--output DIR]\n"
           "                       check a pack (files, timing, colour, geometry, provenance; with --screens also\n"
           "                       holes, layer edges and back faces from P15). JSON on stdout; exit 0 pass, 2 fail.\n"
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
              << "  \"version\": " << quote(kVersion) << ",\n"
              << "  \"phase\": 1,\n"
              << "  \"ok\": " << boolean(ok) << ",\n"
              << "  \"camera_opened\": false,\n"
              << "  \"opencv\": {\"headers\": " << quote(CV_VERSION) << ", \"runtime\": " << quote(runtime)
              << ", \"required\": " << quote(kRequiredOpenCv) << ", \"match\": " << boolean(opencvMatch) << "},\n"
              << "  \"gl\": {\n"
              << "    \"ok\": " << boolean(gl.ok) << ",\n"
              << "    \"error\": " << quote(gl.error) << ",\n"
              << "    \"egl_version\": " << quote(gl.eglVersion) << ",\n"
              << "    \"vendor\": " << quote(gl.vendor) << ",\n"
              << "    \"renderer\": " << quote(gl.renderer) << ",\n"
              << "    \"version\": " << quote(gl.version) << ",\n"
              << "    \"glsl\": " << quote(gl.glsl) << ",\n"
              << "    \"context_version\": " << quote(std::to_string(gl.major) + "." + std::to_string(gl.minor)) << ",\n"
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
        out << (i ? ",\n" : "\n") << "    {\"id\": " << quote(s.id) << ", \"enabled\": " << boolean(s.enabled)
            << ", \"output_px\": [" << s.outputWidth << ", " << s.outputHeight << "]"
            << ", \"renderable\": " << boolean(reason == excluded.end())
            << ", \"reason\": " << quote(reason == excluded.end() ? "" : reason->second) << "}";
    }
    out << "\n  ],\n  \"required_surface_missing\": " << boolean(plan.requiredMissing) << ",\n";
}

int checkConfig(const std::string& path) {
    try {
        const madoverse::Screens screens = madoverse::loadScreens(path);
        const portal::Layout& layout = screens.layout;
        std::ostringstream out;
        out << std::setprecision(10);
        out << "{\n  \"ok\": true,\n  \"path\": " << quote(path) << ",\n"
            << "  \"format\": " << quote(screens.migratedFromLegacy ? "legacy_layout" : "screens") << ",\n"
            << "  \"calibration_status\": " << quote(layout.calibrationStatus) << ",\n"
            << "  \"world_anchor_surface_id\": " << quote(screens.anchorSurfaceId) << ",\n"
            << "  \"required_surface_ids\": [";
        for (size_t i = 0; i < screens.requiredSurfaceIds.size(); ++i)
            out << (i ? ", " : "") << quote(screens.requiredSurfaceIds[i]);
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
        std::cout << "{\n  \"ok\": false,\n  \"path\": " << quote(path) << ",\n  \"error\": " << quote(e.what())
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
        out << "{\n  \"screens\": " << quote(path) << ",\n  \"scene\": \"foundation_lab_lines\",\n"
            << "  \"eye_world_m\": ";
        vec(out, eye);
        out << ",\n  \"inside_observation_range\": " << boolean(check.inside) << ",\n  \"observation_reason\": "
            << quote(check.reason) << ",\n  \"at\": \"eye_world_m\",\n";
        surfaceList(out, screens, eye);
        out << "  \"images\": [";
        for (size_t i = 0; i < written.size(); ++i) out << (i ? ", " : "") << quote(written[i]);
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

int main(int argc, char** argv) {
    const std::vector<std::string> args(argv + 1, argv + argc);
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
    if (!args.empty() && args[0] == "--run") {
        madoverse::WindowOptions o;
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
                else if (key == "--test-hooks") o.testHooks = true;
                else valid = false;
            } catch (...) {
                valid = false;
            }
        }
        if (!valid || o.screensPath.empty() || o.frames < 0 || o.port < -1 || o.port > 65535 || (!o.serve && o.frames == 0)) {
            usage(std::cerr);
            return kUsage;
        }
        std::signal(SIGINT, [](int) { madoverse::requestWindowStop(); });
        std::signal(SIGTERM, [](int) { madoverse::requestWindowStop(); });
        std::signal(SIGHUP, [](int) { madoverse::requestWindowReload(); });
        std::signal(SIGPIPE, SIG_IGN);
        try {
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
