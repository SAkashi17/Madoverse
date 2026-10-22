#pragma once

// The Window's own screen on macOS (docs/madoverse/macos-port.md, step 2): a full-screen window on
// the built-in display shows surface A straight from the renderer's OpenGL context, every display
// refresh, without JPEG, HTTP or a browser in between. The renderer keeps drawing on its own
// thread; the presenter only attaches that context to the window and swaps it.
#include <functional>
#include <string>
#include <memory>

namespace madoverse {

class DisplayPresenter {
public:
    struct Info {
        int drawableWidth = 0, drawableHeight = 0; // pixels of the window's framebuffer
        double pointWidth = 0, pointHeight = 0;    // the window in points (below the notch)
        double refreshHz = 60;                     // the display's highest refresh rate
    };
    // Runs body on a background thread while the calling (main) thread runs the macOS application
    // loop; returns body's result. Esc or Cmd-Q in the window asks the Window to stop.
    static int run(const std::function<int(DisplayPresenter&)>& body);
    // A message box (macOS; elsewhere stderr), from any thread; returns when it is closed. For the
    // app (Madoverse.app), whose output nobody sees.
    static void alert(const std::string& title, const std::string& message);
    ~DisplayPresenter();
    DisplayPresenter(const DisplayPresenter&) = delete;
    DisplayPresenter& operator=(const DisplayPresenter&) = delete;

    // Render thread: show the default framebuffer of this context (macOS: a double-buffered
    // CGLContextObj) full screen on the built-in display, synchronised to the display refresh:
    // the whole panel (with the notch band) or the part below the notch, whichever is nearer in
    // shape to surfaceAspect (the anchor surface's width / height; 0: the whole panel). Throws when
    // there is no built-in display.
    Info attach(void* nativeContext, double surfaceAspect = 0);
    // Render thread: put what was drawn on the screen (waits for the display refresh).
    void flush();
    // Any thread, once the Window's API listens: the app's own controls (menu bar item, library
    // and import window, control strip; docs/madoverse/app-ui.md) call that loopback API on this
    // port with this session token (SPEC 7.2). The token stays inside this process.
    void setControl(int port, const std::string& sessionToken);

private:
    DisplayPresenter();
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace madoverse
