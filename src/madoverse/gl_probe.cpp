#include "madoverse/gl_probe.hpp"

#include <EGL/egl.h>
#include <EGL/eglext.h>
#define GL_GLEXT_PROTOTYPES 1
#include <GL/glcorearb.h>

#include <array>
#include <cmath>
#include <cstring>
#include <stdexcept>

namespace madoverse {
namespace {

constexpr int kSize = 4;
constexpr std::array<float, 4> kClear{0.25f, 0.5f, 0.75f, 1.0f};

struct EglSession {
    EGLDisplay display = EGL_NO_DISPLAY;
    EGLSurface surface = EGL_NO_SURFACE;
    EGLContext context = EGL_NO_CONTEXT;
    ~EglSession() {
        if (context != EGL_NO_CONTEXT) {
            eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
            eglDestroyContext(display, context);
        }
        if (surface != EGL_NO_SURFACE) eglDestroySurface(display, surface);
        if (display != EGL_NO_DISPLAY) eglTerminate(display);
    }
};

void require(bool ok, const char* message) {
    if (!ok) throw std::runtime_error(message);
}

std::string glString(GLenum name) {
    const auto* s = reinterpret_cast<const char*>(glGetString(name));
    return s ? s : "";
}

bool isSoftware(const std::string& renderer) {
    for (const char* name : {"llvmpipe", "softpipe", "swrast", "Software"})
        if (renderer.find(name) != std::string::npos) return true;
    return false;
}

bool matchesClear(const std::array<float, kSize * kSize * 4>& pixels, float tolerance) {
    for (int i = 0; i < kSize * kSize; ++i)
        for (int c = 0; c < 4; ++c)
            if (!(std::fabs(pixels[i * 4 + c] - kClear[c]) <= tolerance)) return false;
    return true;
}

struct TargetCheck {
    bool complete = false, readback = false;
};

// Clears a small colour target and reads it back, either directly or through a PBO + fence.
TargetCheck checkTarget(GLenum internalFormat, GLenum type, float tolerance, bool viaPbo) {
    TargetCheck result;
    GLuint texture = 0, framebuffer = 0, pbo = 0;
    glGenTextures(1, &texture);
    glBindTexture(GL_TEXTURE_2D, texture);
    glTexImage2D(GL_TEXTURE_2D, 0, static_cast<GLint>(internalFormat), kSize, kSize, 0, GL_RGBA, type, nullptr);
    glGenFramebuffers(1, &framebuffer);
    glBindFramebuffer(GL_FRAMEBUFFER, framebuffer);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, texture, 0);
    result.complete = glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
    if (result.complete) {
        glViewport(0, 0, kSize, kSize);
        glClearColor(kClear[0], kClear[1], kClear[2], kClear[3]);
        glClear(GL_COLOR_BUFFER_BIT);
        std::array<float, kSize * kSize * 4> pixels{};
        bool read = false;
        if (viaPbo) {
            glGenBuffers(1, &pbo);
            glBindBuffer(GL_PIXEL_PACK_BUFFER, pbo);
            glBufferData(GL_PIXEL_PACK_BUFFER, sizeof(pixels), nullptr, GL_STREAM_READ);
            glReadPixels(0, 0, kSize, kSize, GL_RGBA, GL_FLOAT, nullptr);
            GLsync fence = glFenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE, 0);
            const GLenum wait = glClientWaitSync(fence, GL_SYNC_FLUSH_COMMANDS_BIT, 1000000000ull);
            glDeleteSync(fence);
            if (wait == GL_ALREADY_SIGNALED || wait == GL_CONDITION_SATISFIED) {
                if (const void* mapped = glMapBufferRange(GL_PIXEL_PACK_BUFFER, 0, sizeof(pixels), GL_MAP_READ_BIT)) {
                    std::memcpy(pixels.data(), mapped, sizeof(pixels));
                    read = glUnmapBuffer(GL_PIXEL_PACK_BUFFER) == GL_TRUE;
                }
            }
            glBindBuffer(GL_PIXEL_PACK_BUFFER, 0);
        } else {
            glReadPixels(0, 0, kSize, kSize, GL_RGBA, GL_FLOAT, pixels.data());
            read = true;
        }
        result.readback = read && glGetError() == GL_NO_ERROR && matchesClear(pixels, tolerance);
    }
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    if (pbo) glDeleteBuffers(1, &pbo);
    glDeleteFramebuffers(1, &framebuffer);
    glDeleteTextures(1, &texture);
    return result;
}

} // namespace

GlProbeResult probeGl() {
    GlProbeResult r;
    EglSession egl;
    try {
        auto getPlatformDisplay = reinterpret_cast<PFNEGLGETPLATFORMDISPLAYEXTPROC>(
            eglGetProcAddress("eglGetPlatformDisplayEXT"));
        require(getPlatformDisplay != nullptr, "EGL surfaceless platform unavailable");
        egl.display = getPlatformDisplay(EGL_PLATFORM_SURFACELESS_MESA, EGL_DEFAULT_DISPLAY, nullptr);
        EGLint eglMajor = 0, eglMinor = 0;
        require(egl.display != EGL_NO_DISPLAY && eglInitialize(egl.display, &eglMajor, &eglMinor),
                "surfaceless EGL initialize failed");
        r.eglVersion = std::to_string(eglMajor) + "." + std::to_string(eglMinor);
        require(eglBindAPI(EGL_OPENGL_API), "EGL OpenGL API unavailable");
        const EGLint configAttributes[] = {EGL_SURFACE_TYPE, EGL_PBUFFER_BIT, EGL_RENDERABLE_TYPE, EGL_OPENGL_BIT,
                                           EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8, EGL_NONE};
        EGLConfig config = nullptr;
        EGLint count = 0;
        require(eglChooseConfig(egl.display, configAttributes, &config, 1, &count) && count == 1,
                "EGL OpenGL pbuffer configuration unavailable");
        const EGLint pbuffer[] = {EGL_WIDTH, 1, EGL_HEIGHT, 1, EGL_NONE};
        const EGLint contextAttributes[] = {EGL_CONTEXT_MAJOR_VERSION, 3, EGL_CONTEXT_MINOR_VERSION, 3,
                                            EGL_CONTEXT_OPENGL_PROFILE_MASK, EGL_CONTEXT_OPENGL_CORE_PROFILE_BIT,
                                            EGL_NONE};
        egl.surface = eglCreatePbufferSurface(egl.display, config, pbuffer);
        egl.context = eglCreateContext(egl.display, config, EGL_NO_CONTEXT, contextAttributes);
        require(egl.surface != EGL_NO_SURFACE && egl.context != EGL_NO_CONTEXT &&
                    eglMakeCurrent(egl.display, egl.surface, egl.surface, egl.context),
                "EGL OpenGL 3.3 Core context failed");

        r.vendor = glString(GL_VENDOR);
        r.renderer = glString(GL_RENDERER);
        r.version = glString(GL_VERSION);
        r.glsl = glString(GL_SHADING_LANGUAGE_VERSION);
        r.softwareRenderer = isSoftware(r.renderer);
        GLint profile = 0;
        glGetIntegerv(GL_MAJOR_VERSION, &r.major);
        glGetIntegerv(GL_MINOR_VERSION, &r.minor);
        glGetIntegerv(GL_CONTEXT_PROFILE_MASK, &profile);
        r.coreProfile = (profile & GL_CONTEXT_CORE_PROFILE_BIT) != 0;
        require(r.major > 3 || (r.major == 3 && r.minor >= 3), "OpenGL 3.3 or newer required");
        require(r.coreProfile, "OpenGL Core profile required");

        // RGBA8 quantises the clear colour to n/255: allow one code value.
        const TargetCheck rgba8 = checkTarget(GL_RGBA8, GL_UNSIGNED_BYTE, 1.5f / 255.0f, false);
        const TargetCheck rgba16f = checkTarget(GL_RGBA16F, GL_FLOAT, 1e-3f, true);
        r.fboRgba8 = rgba8.complete;
        r.readbackRgba8 = rgba8.readback;
        r.fboRgba16f = rgba16f.complete;
        r.pboReadbackRgba16f = rgba16f.readback;
        require(r.fboRgba8 && r.readbackRgba8, "RGBA8 framebuffer clear/readback failed");
        require(r.fboRgba16f && r.pboReadbackRgba16f, "RGBA16F framebuffer PBO readback failed");
        r.ok = true;
    } catch (const std::exception& e) {
        r.error = e.what();
    }
    return r;
}

} // namespace madoverse
