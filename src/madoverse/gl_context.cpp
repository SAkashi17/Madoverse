#include "madoverse/gl_context.hpp"

#include <cstdlib>
#include <cstring>
#include <mutex>
#include <stdexcept>
#include <vector>

#if defined(__APPLE__)
#define GL_SILENCE_DEPRECATION 1
#include <OpenGL/OpenGL.h>
#else
#include <EGL/egl.h>
#include <EGL/eglext.h>
#endif

namespace madoverse {
namespace {

void require(bool ok, const char* message) {
    if (!ok) throw std::runtime_error(message);
}

} // namespace

#if defined(__APPLE__)

struct OffscreenGlContext::Impl {
    CGLContextObj context = nullptr;

    explicit Impl(bool presentable) {
        // kCGLOGLPVersion_3_2_Core gives the newest Core profile (4.1 on Apple Silicon).
        // LIBGL_ALWAYS_SOFTWARE (Mesa's switch, set by the tests) selects Apple's software renderer,
        // so software results stay marked as such (SPEC 0.5).
        const char* software = std::getenv("LIBGL_ALWAYS_SOFTWARE");
        const bool useSoftware = software && (std::strcmp(software, "1") == 0 || std::strcmp(software, "true") == 0);
        std::vector<CGLPixelFormatAttribute> attributes{
            kCGLPFAOpenGLProfile, static_cast<CGLPixelFormatAttribute>(kCGLOGLPVersion_3_2_Core),
            kCGLPFAColorSize, static_cast<CGLPixelFormatAttribute>(24),
            kCGLPFAAlphaSize, static_cast<CGLPixelFormatAttribute>(8)};
        if (presentable) attributes.push_back(kCGLPFADoubleBuffer);
        if (useSoftware) {
            attributes.push_back(kCGLPFARendererID);
            attributes.push_back(static_cast<CGLPixelFormatAttribute>(kCGLRendererGenericFloatID));
        } else {
            attributes.push_back(kCGLPFAAccelerated);
        }
        attributes.push_back(static_cast<CGLPixelFormatAttribute>(0));
        CGLPixelFormatObj format = nullptr;
        GLint count = 0;
        require(CGLChoosePixelFormat(attributes.data(), &format, &count) == kCGLNoError && format != nullptr,
                useSoftware ? "CGL software renderer pixel format unavailable" : "CGL OpenGL Core pixel format unavailable");
        const CGLError error = CGLCreateContext(format, nullptr, &context);
        CGLDestroyPixelFormat(format);
        require(error == kCGLNoError && context != nullptr, "CGL OpenGL Core context failed");
        require(CGLSetCurrentContext(context) == kCGLNoError, "cannot make the CGL context current");
    }
    ~Impl() {
        if (CGLGetCurrentContext() == context) CGLSetCurrentContext(nullptr);
        CGLReleaseContext(context);
    }
    void makeCurrent() {
        if (CGLGetCurrentContext() != context)
            require(CGLSetCurrentContext(context) == kCGLNoError, "cannot make the CGL context current");
    }
    void release() { CGLSetCurrentContext(nullptr); }
    std::string api() const { return "CGL"; }
    void* native() const { return context; }
};

#else

namespace {
// The surfaceless display is shared by every context of the process; terminating it would
// invalidate the others, so only the last one does.
std::mutex& displayMutex() {
    static std::mutex m;
    return m;
}
int& liveContexts() {
    static int n = 0;
    return n;
}
} // namespace

struct OffscreenGlContext::Impl {
    EGLDisplay display = EGL_NO_DISPLAY;
    EGLSurface surface = EGL_NO_SURFACE;
    EGLContext context = EGL_NO_CONTEXT;
    EGLint major = 0, minor = 0;
    bool counted = false;

    explicit Impl(bool /*presentable: no Linux presenter yet*/) {
        try {
            create();
        } catch (...) {
            destroy();
            throw;
        }
    }
    ~Impl() { destroy(); }

    void create() {
        auto getPlatformDisplay =
            reinterpret_cast<PFNEGLGETPLATFORMDISPLAYEXTPROC>(eglGetProcAddress("eglGetPlatformDisplayEXT"));
        require(getPlatformDisplay != nullptr, "EGL surfaceless platform unavailable");
        display = getPlatformDisplay(EGL_PLATFORM_SURFACELESS_MESA, EGL_DEFAULT_DISPLAY, nullptr);
        {
            std::lock_guard<std::mutex> lock(displayMutex());
            require(display != EGL_NO_DISPLAY && eglInitialize(display, &major, &minor), "surfaceless EGL initialize failed");
            ++liveContexts();
            counted = true;
        }
        require(eglBindAPI(EGL_OPENGL_API), "EGL OpenGL API unavailable");
        const EGLint configAttributes[] = {EGL_SURFACE_TYPE, EGL_PBUFFER_BIT, EGL_RENDERABLE_TYPE, EGL_OPENGL_BIT,
                                           EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8, EGL_NONE};
        EGLConfig config = nullptr;
        EGLint count = 0;
        require(eglChooseConfig(display, configAttributes, &config, 1, &count) && count == 1,
                "EGL OpenGL pbuffer configuration unavailable");
        const EGLint pbuffer[] = {EGL_WIDTH, 1, EGL_HEIGHT, 1, EGL_NONE};
        const EGLint contextAttributes[] = {EGL_CONTEXT_MAJOR_VERSION, 3, EGL_CONTEXT_MINOR_VERSION, 3,
                                            EGL_CONTEXT_OPENGL_PROFILE_MASK, EGL_CONTEXT_OPENGL_CORE_PROFILE_BIT, EGL_NONE};
        surface = eglCreatePbufferSurface(display, config, pbuffer);
        context = eglCreateContext(display, config, EGL_NO_CONTEXT, contextAttributes);
        require(surface != EGL_NO_SURFACE && context != EGL_NO_CONTEXT && eglMakeCurrent(display, surface, surface, context),
                "EGL OpenGL 3.3 Core context failed");
    }
    void destroy() {
        if (context != EGL_NO_CONTEXT) {
            eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
            eglDestroyContext(display, context);
            context = EGL_NO_CONTEXT;
        }
        if (surface != EGL_NO_SURFACE) eglDestroySurface(display, surface);
        surface = EGL_NO_SURFACE;
        if (counted) {
            std::lock_guard<std::mutex> lock(displayMutex());
            if (--liveContexts() == 0) eglTerminate(display);
            counted = false;
        }
    }
    void makeCurrent() {
        if (eglGetCurrentContext() != context)
            require(eglMakeCurrent(display, surface, surface, context), "cannot make the EGL context current");
    }
    void release() { eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT); }
    std::string api() const { return "EGL " + std::to_string(major) + "." + std::to_string(minor); }
    void* native() const { return context; }
};

#endif

OffscreenGlContext::OffscreenGlContext(bool presentable) : impl_(std::make_unique<Impl>(presentable)) {}
OffscreenGlContext::~OffscreenGlContext() = default;
void OffscreenGlContext::makeCurrent() { impl_->makeCurrent(); }
void OffscreenGlContext::release() { impl_->release(); }
std::string OffscreenGlContext::api() const { return impl_->api(); }
void* OffscreenGlContext::nativeHandle() const { return impl_->native(); }

} // namespace madoverse
