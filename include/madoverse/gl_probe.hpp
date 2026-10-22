#pragma once

#include <string>

namespace madoverse {

// Result of a one-shot OpenGL capability check. Values are what the driver reported;
// a software renderer is reported as such and never counted as the hardware GPU.
struct GlProbeResult {
    bool ok = false;         // Context created and all required checks passed.
    std::string error;       // First failure, empty when ok.
    std::string contextApi;  // "EGL 1.5" (Linux, surfaceless) or "CGL" (macOS)
    std::string eglVersion, vendor, renderer, version, glsl;
    int major = 0, minor = 0;
    bool coreProfile = false, softwareRenderer = false;
    bool fboRgba8 = false, fboRgba16f = false; // Framebuffer completeness.
    bool readbackRgba8 = false, pboReadbackRgba16f = false; // Known clear colour read back.
};

// Creates a headless OpenGL 3.3 Core context (EGL surfaceless; CGL on macOS), checks it, and destroys it.
// Opens no window, display connection or camera. Diagnostic only: the PBO check waits
// on a fence synchronously, which the realtime render loop must never do.
GlProbeResult probeGl();

} // namespace madoverse
