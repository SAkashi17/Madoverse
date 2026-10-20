#pragma once

// RasterSceneRenderer (SPEC 7.1, 12.1, 12.3, 12.6, F12): draws the same W-fixed scene through every
// target surface with its own window projection, into per-surface sRGB FBOs (blending and
// filtering in linear light), and reads the images back asynchronously through PBOs and fences.
// A video picture is uploaded at most once per cycle, linearised once into a mipmapped texture,
// and drawn by every surface. All GL calls happen on the thread that created it.
#include "madoverse/frame.hpp"
#include "madoverse/runtime.hpp"

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace madoverse {

struct RenderedSurface {
    std::string id;
    int width = 0, height = 0;
    std::vector<uint8_t> rgba; // RGBA8, bottom row first (OpenGL order)
};

struct RenderedSet {
    uint64_t frameSetNumber = 0;
    uint64_t surfaceSetGeneration = 0;
    int64_t submittedNs = 0, completedNs = 0;
    std::vector<RenderedSurface> surfaces;
};

// A W-fixed rectangle showing the video (the M4 diagnostic plane; packs place layers from M5).
struct VideoPlane {
    Vec3 center{0, 0, -0.6};
    Vec3 right{1, 0, 0}, up{0, 1, 0}; // unit, orthogonal: the displayed picture's +x and +y
    double width = 1.0, height = 0.5625;
};
// Parallel to the anchor surface, distanceM behind it, `fill` times as wide as the anchor seen
// from the reference eye, and as high as the displayed aspect gives.
VideoPlane defaultVideoPlane(const Screens& screens, double displayAspect, double distanceM = 0.6, double fill = 1.3);

struct VideoLayer {
    int width = 0, height = 0;         // coded size of the frames
    int rotationDegrees = 0;           // clockwise display rotation
    std::string transfer = "bt1886";   // bt1886 (display gamma 2.4) | srgb
    VideoPlane plane;
};

struct RendererCounters {
    uint64_t submittedCycles = 0, completedCycles = 0, discardedCycles = 0;
    size_t inflightCycles = 0, surfaces = 0, framebuffers = 0, pixelBuffers = 0;
    uint64_t ownedGpuBytes = 0;
    // Last completed cycle: submit to fence signalled (as observed by poll), and map + copy time.
    double lastGpuMs = 0, lastReadbackMs = 0, maxReadbackMs = 0;
    uint64_t videoUploads = 0;         // new pictures uploaded (at most one per cycle)
    double lastUploadMs = 0;
    uint64_t videoTextureBytes = 0;
};

class RasterSceneRenderer {
public:
    // Creates an EGL surfaceless OpenGL 3.3 Core context on the calling thread.
    explicit RasterSceneRenderer(const RuntimeConfig& runtime);
    ~RasterSceneRenderer();
    RasterSceneRenderer(const RasterSceneRenderer&) = delete;
    RasterSceneRenderer& operator=(const RasterSceneRenderer&) = delete;

    // Builds the scene and per-surface targets. Waits for in-flight cycles first (their results
    // are discarded) so no GPU resource is freed before its fence completes. Throws when the
    // estimated owned GPU memory exceeds the runtime budget; the previous configuration stays.
    void configure(const Screens& screens, uint64_t surfaceSetGeneration);
    // Shows (or with nullopt removes) the video layer. Throws when its textures would exceed the
    // GPU budget together with the surfaces.
    void setVideo(const std::optional<VideoLayer>& layer);
    bool canSubmit() const;
    // Optional: readback buffers come from (and return to) this pool instead of fresh allocations.
    void setBufferPool(std::shared_ptr<PixelBufferPool> pool);
    // Uploads and linearises a new picture now (no-op for the one already uploaded), so the next
    // submit only draws. The Window calls it in the idle half-period before a cycle.
    void uploadVideo(const std::shared_ptr<const VideoFrame>& frame);
    // Draws every target of the family; the same snapshot for all surfaces.
    void submit(const ViewFamily& family);
    // Completed cycles in submission order. wait=true blocks up to one second per cycle (offline use).
    std::vector<RenderedSet> poll(bool wait = false);

    std::string glVendor() const;
    std::string glRenderer() const;
    std::string glVersion() const;
    bool softwareRenderer() const;
    RendererCounters counters() const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace madoverse
