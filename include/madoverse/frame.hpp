#pragma once

// The immutable per-cycle snapshot shared by every target surface (SPEC 7.3 ViewFamily).
#include "madoverse/geometry.hpp"
#include "madoverse/media_time.hpp"
#include "madoverse/motion.hpp"
#include "madoverse/runtime.hpp"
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

// A picture laid over one surface after the scene (the camera view with the guides of the start-up
// alignment, 2026-10-22): sRGB RGBA rows from the top, shown, never saved.
struct ScreenInset {
    int width = 0, height = 0;
    std::vector<uint8_t> rgba;
    uint64_t serial = 0; // a new picture has a new serial
};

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
    // The scene turned about the line through sceneTurnPivot parallel to W x (radians; positive: its
    // up leans toward the viewer, as when the lid leans back further than the scene was made for).
    // One value for every surface of the cycle (runtime screen_tilt, 2026-10-22).
    double sceneTurnRad = 0;
    Vec3 sceneTurnPivot{};
    // The inset on surface insetSurface: its rectangle as fractions of the surface (x, y from the
    // bottom left, width, height) and its opacity.
    // Nodes moved this cycle (the hand interaction): the node's vertices (W) through this transform
    // before the scene turn and the view. One set for every surface of the cycle.
    std::vector<std::pair<std::string, portal::Mat4>> nodeTransforms;
    std::shared_ptr<const ScreenInset> inset;
    std::string insetSurface;
    std::array<double, 4> insetRect{0.3, 0.05, 0.4, 0.4};
    double insetAlpha = 1;
    // Procedural motion time (SPEC 6.7, 12.7): loop index x timeline + content time, so a loop has
    // no seam; it stops while playback is paused. Validation can force the largest displacement.
    int64_t motionTimeNs = 0;
    // Cues so far (SPEC 6.7, 6.10; e.g. trick-art figures cleared): cued effects run after their cue.
    // Light the game adds this cycle (the hint, SPEC 6.10). Both the same for every surface of the cycle.
    std::vector<EffectCue> cues;
    std::vector<NodeGlow> glows;
    std::vector<Particle> particles;  // the game's light arrows (trick_judge.hpp trickArrowParticles), the same for every surface
    // The user's rain (SPEC 2.4; runtime glass_drops): the drops on the glass on or off, and the scale of
    // the scene's rain (0 none .. 2; the drops and the linked rain particles follow it).
    bool glassDropsOn = true;
    double rainScale = 1;
    std::string notice;               // a short notice for the windows (SPEC 14.1), empty when none
    bool forceDisplacement = false;
    std::array<float, 2> forcedDirection{1, 0};
    bool motionOff = false;               // validation: the same picture without motion (cost measurement)
    RenderMode mode = RenderMode::colour; // coverage: flags for the pack check (T20)
    bool drawSetCode = true;              // previews leave the diagnostic set code out
    // The display timecode (timecode.hpp, madoverse-window --timecode): this code in a panel on every
    // surface of the cycle; -1: none.
    int64_t timecode = -1;
    // The stereo mode's markers on the screens (screen_markers.hpp, runtime phone.screen_markers): ArUco
    // squares by the corners of every surface, off the seams, over everything (the set code is left out,
    // it would sit by the top-right one); not enabled: none.
    RuntimeConfig::Phone::ScreenMarkers screenMarkers;
    // false: draw the targets without reading them back (a cycle only shown on the local display,
    // DisplayPresenter, not published as a FrameSet).
    bool readback = true;
    uint64_t layoutGeneration = 1, calibrationGeneration = 1, surfaceSetGeneration = 1;
    std::vector<SurfaceView> targets;     // projections from planViews(), configuration order
    std::vector<std::pair<std::string, std::string>> excluded;
    bool requiredMissing = false;
};

} // namespace madoverse
