// madoverse-window: entry point of the Madoverse display core (SPEC 19, M0).
// This milestone only diagnoses the environment and validates layouts. It never opens a
// camera, a window, a browser or a network socket.
#include "madoverse/gl_probe.hpp"
#include "portal/geometry.hpp"

#include <opencv2/core/utility.hpp>
#include <opencv2/core/version.hpp>

#include <exception>
#include <iomanip>
#include <iostream>
#include <sstream>
#include <string>

namespace {

constexpr const char* kVersion = "0.1.0-m0";
constexpr const char* kRequiredOpenCv = "4.6.0";

enum Exit { kOk = 0, kUsage = 1, kInvalidConfig = 2, kEnvironment = 3 };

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
    out << "madoverse-window " << kVersion << ": Madoverse display core (phase 1, M0 entry point)\n"
           "  --version            print the version\n"
           "  --doctor             check OpenCV and an EGL surfaceless OpenGL 3.3 Core context; JSON on stdout\n"
           "  --check-config PATH  validate a surface layout JSON; JSON summary on stdout\n"
           "  --help               show this help\n"
           "Exit codes: 0 ok, 1 usage, 2 invalid layout, 3 environment check failed.\n"
           "Opens no camera, window, browser or network socket.\n";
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

int checkConfig(const std::string& path) {
    try {
        portal::Layout layout = portal::loadLayout(path);
        const portal::ResourceEstimate estimate = portal::resolveQuality(layout);
        std::ostringstream out;
        out << std::setprecision(10);
        out << "{\n  \"ok\": true,\n  \"path\": " << quote(path) << ",\n"
            << "  \"schema_version\": " << layout.schemaVersion << ",\n"
            << "  \"calibration_status\": " << quote(layout.calibrationStatus) << ",\n"
            << "  \"reference_eye_world_m\": [" << layout.referenceEye.x << ", " << layout.referenceEye.y << ", "
            << layout.referenceEye.z << "],\n"
            << "  \"output_pixels\": " << estimate.outputPixels << ",\n"
            << "  \"surfaces\": [";
        for (size_t i = 0; i < layout.surfaces.size(); ++i) {
            const portal::Surface& s = layout.surfaces[i];
            // Per-surface decision at the reference eye; a surface may legitimately be behind it.
            const portal::Projection p = portal::makeProjection(s, layout.referenceEye, layout.minEyeDistance);
            out << (i ? ",\n" : "\n") << "    {\"id\": " << quote(s.id) << ", \"enabled\": " << boolean(s.enabled)
                << ", \"output_px\": [" << s.outputWidth << ", " << s.outputHeight << "]"
                << ", \"renderable_at_reference_eye\": " << boolean(p.valid)
                << ", \"reason\": " << quote(p.valid ? "" : p.reason) << "}";
        }
        out << "\n  ]\n}\n";
        std::cout << out.str();
        return kOk;
    } catch (const std::exception& e) {
        std::cout << "{\n  \"ok\": false,\n  \"path\": " << quote(path) << ",\n  \"error\": " << quote(e.what())
                  << "\n}\n";
        return kInvalidConfig;
    }
}

} // namespace

int main(int argc, char** argv) {
    if (argc == 2 && std::string(argv[1]) == "--version") {
        std::cout << "madoverse-window " << kVersion << "\n";
        return kOk;
    }
    if (argc == 2 && std::string(argv[1]) == "--help") {
        usage(std::cout);
        return kOk;
    }
    if (argc == 2 && std::string(argv[1]) == "--doctor") return doctor();
    if (argc == 3 && std::string(argv[1]) == "--check-config") return checkConfig(argv[2]);
    usage(std::cerr);
    return kUsage;
}
