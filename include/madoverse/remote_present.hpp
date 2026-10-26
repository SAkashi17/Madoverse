#pragma once

// The remote renderer's one window (macOS, remote_surface.hpp): its surface fills a display, over the menu
// bar and the Dock, from the renderer's own double-buffered context; one swap per display refresh. Esc or
// Cmd-Q asks the renderer to stop. Elsewhere run() refuses.
#include "madoverse/raster.hpp"

#include <functional>
#include <memory>
#include <string>

namespace madoverse {

class RemotePresenter {
public:
    // Runs body on a background thread while the calling (main) thread runs the macOS application loop.
    static int run(const std::function<int(RemotePresenter&)>& body);
    ~RemotePresenter();
    RemotePresenter(const RemotePresenter&) = delete;
    RemotePresenter& operator=(const RemotePresenter&) = delete;
    // Opens the window on display `display` (0: the built-in or main one) and shows the renderer's context on
    // it. The renderer must be presentable. Returns the drawable's size in pixels.
    std::pair<int, int> show(RasterSceneRenderer& renderer, int display = 0);
    // Copies the surface (as last drawn) to the window and flushes; returns after the display's refresh.
    void present(RasterSceneRenderer& renderer, const std::string& surfaceId);
    bool stopRequested() const;
private:
    RemotePresenter();
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace madoverse
