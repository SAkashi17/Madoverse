#pragma once

// The Window's own screens (docs/madoverse/macos-port.md step 2, docs/madoverse/stereo-displays.md):
// full-screen windows on macOS displays show surfaces straight from the renderer's OpenGL context,
// every display refresh, without JPEG, HTTP or a browser in between. Which surface goes to which
// display comes from the screens file (display_map.hpp); without one, the anchor surface goes to the
// built-in display as before. The renderer keeps drawing on its own thread; the presenter shows its
// targets: the display that paces the loop (the built-in one when it shows a surface) through the
// renderer's own context, the others through contexts that share its objects. All of a cycle's
// displays show the same cycle (SPEC 7.3).
#include "madoverse/display_map.hpp"

#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace madoverse {

class RasterSceneRenderer;

// What one render cycle shows.
struct PresentCycle {
    uint64_t cycle = 0;                // the Window's render cycle
    uint64_t eyeSequence = 0;          // the cycle's one eye
    uint64_t surfaceSetGeneration = 0;
    int64_t timecode = -1;             // drawn into every surface this cycle (-1: none)
    std::vector<std::string> drawn;    // surfaces drawn this cycle; the others keep their last picture
};

struct PresentTiming {
    int shown = 0;                     // displays updated this cycle
    int64_t othersDoneNs = 0;          // the other displays' pictures handed over (0: none)
    int64_t primaryDoneNs = 0;         // the pacing display's flush returned (0: none)
    double primaryFlushMs = 0;         // waiting for the pacing display's refresh
};

// The Window's local displays (--present). Render thread unless noted.
class Presenter {
public:
    virtual ~Presenter() = default;
    // Any thread: the displays connected now.
    virtual std::vector<DisplayInfo> displays() const = 0;
    // Shows each surface of the plan on its display, opening, moving and closing windows: one status
    // per plan entry (a display that is not connected leaves its surface "missing"; nothing moves to
    // another display). The renderer must have this plan's surfaces configured.
    virtual std::vector<OutputStatus> configure(RasterSceneRenderer& renderer, const std::vector<DisplaySelector>& plan) = 0;
    // True once after the connected displays changed (Sidecar or AirPlay connected or gone, arrangement).
    virtual bool displaysChanged() = 0;
    // Shows this cycle's drawn surfaces; returns after the pacing display's refresh.
    virtual PresentTiming present(RasterSceneRenderer& renderer, const PresentCycle& cycle) = 0;
    // A double-buffered context for the renderer (macOS: its own context is shown on a window).
    virtual bool presentable() const { return true; }
    // Any thread, once the Window's API listens: the app's own controls (menu bar item, library and
    // import window, control strip; docs/madoverse/app-ui.md) call that loopback API on this port with
    // this session token (SPEC 7.2). The token stays inside this process.
    virtual void setControl(int port, const std::string& sessionToken) {
        (void)port;
        (void)sessionToken;
    }
    // Test presenter only: replace the displays (POST /api/v1/debug/displays). False elsewhere.
    virtual bool replaceDisplays(const std::vector<DisplayInfo>& displays) {
        (void)displays;
        return false;
    }
    // Test presenter only: what it checked, as a JSON object ("" elsewhere).
    virtual std::string checksJson() const { return ""; }
};

// macOS: AppKit windows and CGL contexts. Elsewhere run() and the constructor refuse.
class DisplayPresenter : public Presenter {
public:
    // Runs body on a background thread while the calling (main) thread runs the macOS application
    // loop; returns body's result. Esc or Cmd-Q in a display window asks the Window to stop.
    static int run(const std::function<int(DisplayPresenter&)>& body);
    // A message box (macOS; elsewhere stderr), from any thread; returns when it is closed. For the
    // app (Madoverse.app), whose output nobody sees.
    static void alert(const std::string& title, const std::string& message);
    // The displays connected now, without opening anything (--list-displays). Throws off macOS.
    static std::vector<DisplayInfo> listDisplays();
    ~DisplayPresenter() override;
    DisplayPresenter(const DisplayPresenter&) = delete;
    DisplayPresenter& operator=(const DisplayPresenter&) = delete;

    std::vector<DisplayInfo> displays() const override;
    // A surface fills its display's whole screen, except on a built-in display with a notch: the whole
    // panel or the part below the notch, whichever is nearer in shape to the surface.
    std::vector<OutputStatus> configure(RasterSceneRenderer& renderer, const std::vector<DisplaySelector>& plan) override;
    bool displaysChanged() override;
    PresentTiming present(RasterSceneRenderer& renderer, const PresentCycle& cycle) override;
    void setControl(int port, const std::string& sessionToken) override;

private:
    DisplayPresenter();
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

// Tests (madoverse-window --present-fake DISPLAYS_JSON): the displays come from a list, nothing is
// opened, and "showing" a surface reads its target back and checks that it is the cycle's picture
// (the timecode, when drawn). Any platform.
class FakePresenter : public Presenter {
public:
    explicit FakePresenter(std::vector<DisplayInfo> displays);
    ~FakePresenter() override;
    std::vector<DisplayInfo> displays() const override;
    std::vector<OutputStatus> configure(RasterSceneRenderer& renderer, const std::vector<DisplaySelector>& plan) override;
    bool displaysChanged() override;
    PresentTiming present(RasterSceneRenderer& renderer, const PresentCycle& cycle) override;
    bool presentable() const override { return false; }
    bool replaceDisplays(const std::vector<DisplayInfo>& displays) override;
    std::string checksJson() const override;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace madoverse
