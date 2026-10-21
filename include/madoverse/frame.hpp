#pragma once

// The immutable per-cycle snapshot shared by every target surface (SPEC 7.3 ViewFamily).
#include "madoverse/geometry.hpp"
#include "madoverse/media_time.hpp"
#include "madoverse/tracking.hpp"
#include "madoverse/video.hpp"

#include <array>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

namespace madoverse {

// Reuses readback buffers between the renderer and the JPEG encoders. Allocating a fresh
// multi-megabyte buffer every cycle costs page faults and zero-filling (about 2 ms per
// 960x640 surface on the display host), which showed up as publication jitter.
class PixelBufferPool {
public:
    explicit PixelBufferPool(size_t maxFree = 16) : maxFree_(maxFree) {}
    std::vector<uint8_t> acquire(size_t bytes) {
        std::lock_guard<std::mutex> lock(mutex_);
        for (auto it = free_.begin(); it != free_.end(); ++it)
            if (it->size() == bytes) {
                std::vector<uint8_t> out = std::move(*it);
                free_.erase(it);
                return out;
            }
        return std::vector<uint8_t>(bytes);
    }
    void release(std::vector<uint8_t>&& buffer) {
        std::lock_guard<std::mutex> lock(mutex_);
        if (free_.size() < maxFree_ && !buffer.empty()) free_.push_back(std::move(buffer));
    }
    size_t freeBuffers() const {
        std::lock_guard<std::mutex> lock(mutex_);
        return free_.size();
    }
private:
    size_t maxFree_;
    mutable std::mutex mutex_;
    std::vector<std::vector<uint8_t>> free_;
};

enum class RenderMode { colour, coverage };

struct ViewFamily {
    uint64_t frameSetNumber = 0;          // increases within one server epoch
    int64_t startedNs = 0;                // monotonic time the cycle was fixed
    RenderEye eye;                        // the one render eye of this cycle
    // Content: the foundation_lab pack, and from M4 an optional diagnostic video plane whose
    // picture is the same for every surface of the cycle (SceneMediaSample, SPEC 11.2).
    std::string packId = "foundation_lab";
    uint64_t packVersion = 1, contentEpoch = 1, loopIndex = 0;
    int64_t contentTimeNs = 0;            // the playback clock (requested time)
    bool mediaActive = false, playing = false, buffering = false;
    std::vector<AssetSample> assets;      // PTS vector actually shown
    std::vector<std::pair<std::string, std::shared_ptr<const VideoFrame>>> videoFrames; // by video asset id
    double fade = 1;                      // scene change transition: 1 visible, 0 black (the set code stays)
    // Procedural motion time (SPEC 6.7, 12.7): loop index x timeline + content time, so a loop has
    // no seam; it stops while playback is paused. Validation can force the largest displacement.
    int64_t motionTimeNs = 0;
    std::string notice;               // a short notice for the windows (SPEC 14.1), empty when none
    bool forceDisplacement = false;
    std::array<float, 2> forcedDirection{1, 0};
    bool motionOff = false;               // validation: the same picture without motion (cost measurement)
    RenderMode mode = RenderMode::colour; // coverage: flags for the pack check (T20)
    bool drawSetCode = true;              // previews leave the diagnostic set code out
    uint64_t layoutGeneration = 1, calibrationGeneration = 1, surfaceSetGeneration = 1;
    std::vector<SurfaceView> targets;     // projections from planViews(), configuration order
    std::vector<std::pair<std::string, std::string>> excluded;
    bool requiredMissing = false;
};

} // namespace madoverse
