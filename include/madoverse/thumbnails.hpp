#pragma once

// Scene thumbnails for the app's library window (docs/madoverse/app-ui.md, 2026-10-23): a small
// JPEG of a library pack, rendered once by the Window's own offline preview (this executable with
// --render-preview, as a child process at low priority, so a pack that fails cannot stop the
// Window) from the screens' reference eye, and kept in the cache directory, keyed by the pack id,
// its version and the time of its manifest. One pack is rendered at a time; nothing is rendered
// until a thumbnail is asked for (GET /api/v1/scenes/thumbnail).
#include "madoverse/geometry.hpp"

#include <condition_variable>
#include <cstdint>
#include <deque>
#include <map>
#include <mutex>
#include <set>
#include <string>
#include <thread>

namespace madoverse {

// $XDG_CACHE_HOME/madoverse/thumbnails; else ~/Library/Caches/Madoverse/thumbnails (macOS) or
// ~/.cache/madoverse/thumbnails.
std::string thumbnailCacheDir();
// The running executable's absolute path (empty when unknown).
std::string currentExecutable();

class Thumbnailer {
public:
    struct Result {
        enum State { ready, pending, failed } state = pending;
        std::string jpeg;  // ready
        std::string error; // failed
    };
    static constexpr int kWidth = 480;

    Thumbnailer(std::string executable, std::string screensPath, std::string runtimePath, Vec3 eye, std::string anchorSurfaceId,
                std::string cacheDir);
    ~Thumbnailer(); // stops the worker; a preview still running is killed
    Thumbnailer(const Thumbnailer&) = delete;
    Thumbnailer& operator=(const Thumbnailer&) = delete;

    // Any thread. The cached thumbnail, or pending (queued now), or the reason it failed.
    Result get(const std::string& packId, uint64_t version, const std::string& packDir);

private:
    struct Job {
        std::string key, packDir;
    };
    void work();
    std::string render(const Job& job); // "" or the failure

    std::string executable_, screensPath_, runtimePath_, anchor_, cacheDir_;
    Vec3 eye_;
    std::mutex mutex_;
    std::condition_variable wake_;
    std::deque<Job> queue_;
    std::set<std::string> queued_;
    std::map<std::string, std::string> failed_;
    bool stop_ = false;
    std::thread worker_;
};

} // namespace madoverse
