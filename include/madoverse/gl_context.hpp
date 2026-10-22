#pragma once

#include <memory>
#include <string>

namespace madoverse {

// A headless OpenGL 3.3 Core (or newer) context that draws only into framebuffer objects:
// EGL surfaceless on Linux, a CGL context without a drawable on macOS (4.1 Core).
// Opens no window or display connection. Throws std::runtime_error when it cannot be created.
class OffscreenGlContext {
public:
    // presentable: also double-buffered, so a screen window can show its default framebuffer
    // (macOS: DisplayPresenter attaches the CGL context to a view). Offscreen use is unchanged.
    explicit OffscreenGlContext(bool presentable = false);
    ~OffscreenGlContext();
    OffscreenGlContext(const OffscreenGlContext&) = delete;
    OffscreenGlContext& operator=(const OffscreenGlContext&) = delete;

    // Makes the context current on the calling thread (no-op when it already is).
    void makeCurrent();
    // Releases the calling thread's current context.
    void release();
    // The context API and its version, e.g. "EGL 1.5" or "CGL".
    std::string api() const;
    // The platform context (macOS: CGLContextObj; Linux: EGLContext) for a presenter.
    void* nativeHandle() const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace madoverse
