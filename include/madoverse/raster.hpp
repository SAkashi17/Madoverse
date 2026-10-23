#pragma once

// RasterSceneRenderer (SPEC 7.1, 12.1, 12.3, 12.6, F12): draws the same W-fixed scene through every
// target surface with its own window projection, into per-surface sRGB FBOs (blending and
// filtering in linear light), and reads the images back asynchronously through PBOs and fences.
// A video picture is uploaded at most once per cycle, linearised once into a mipmapped texture,
// and drawn by every surface. All GL calls happen on the thread that created it.
#include "madoverse/frame.hpp"
#include "madoverse/runtime.hpp"
#include "madoverse/scene.hpp"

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

// A surface's picture as last drawn: an sRGB8 renderbuffer of the renderer's context, readable from
// a context that shares its objects (the presenter's other displays, macOS).
struct SurfaceImage {
    unsigned renderbuffer = 0;
    int width = 0, height = 0;
};

struct RenderedSet {
    uint64_t frameSetNumber = 0;
    uint64_t surfaceSetGeneration = 0;
    int64_t submittedNs = 0, completedNs = 0;
    std::vector<RenderedSurface> surfaces;
};

struct RendererCounters {
    uint64_t submittedCycles = 0, completedCycles = 0, discardedCycles = 0;
    uint64_t presentedOnlyCycles = 0; // drawn for the local display only (no readback, no FrameSet)
    size_t inflightCycles = 0, surfaces = 0, framebuffers = 0, pixelBuffers = 0;
    uint64_t ownedGpuBytes = 0;
    // Last completed cycle: submit to fence signalled (as observed by poll), and map + copy time.
    double lastGpuMs = 0, lastReadbackMs = 0, maxReadbackMs = 0;
    uint64_t videoUploads = 0;         // new pictures uploaded (at most one per video asset and cycle)
    double lastUploadMs = 0;
    uint64_t sceneGpuBytes = 0;        // the committed scene's textures and buffers
    // Glass drops (SPEC 12.8) of the last cycle, over its surfaces: drawn, left out over max_drops, and
    // the CPU time of working them out.
    uint64_t glassDrops = 0, glassDropsDropped = 0;
    double glassEvaluateMs = 0;
};

class RasterSceneRenderer {
public:
    // Creates a headless OpenGL 3.3 Core context on the calling thread (EGL surfaceless; CGL on macOS).
    // presentable: a double-buffered context that DisplayPresenter can show (macOS).
    explicit RasterSceneRenderer(const RuntimeConfig& runtime, bool presentable = false);
    ~RasterSceneRenderer();
    RasterSceneRenderer(const RasterSceneRenderer&) = delete;
    RasterSceneRenderer& operator=(const RasterSceneRenderer&) = delete;

    // Builds the scene and per-surface targets. Waits for in-flight cycles first (their results
    // are discarded) so no GPU resource is freed before its fence completes. Throws when the
    // estimated owned GPU memory exceeds the runtime budget; the previous configuration stays.
    void configure(const Screens& screens, uint64_t surfaceSetGeneration);
    // Scene changes (SPEC 11.4): begin building a prepared scene (nullptr: foundation_lab),
    // continue within a time budget per call until it returns true, then commit at a cycle
    // boundary. The GPU budget is checked at begin, for the current and the new scene together.
    void beginScene(std::shared_ptr<const PreparedScene> scene);
    bool buildScene(int64_t budgetNs);
    bool scenePending() const;
    void commitScene();
    void abortScene();
    std::string sceneId() const;       // committed scene: pack id or "foundation_lab"
    bool canSubmit() const;
    // Optional: readback buffers come from (and return to) this pool instead of fresh allocations.
    void setBufferPool(std::shared_ptr<PixelBufferPool> pool);
    // Uploads and linearises new pictures now (no-op for those already uploaded), so the next
    // submit only draws. The Window calls it in the idle half-period before a cycle.
    void uploadVideos(const std::vector<std::pair<std::string, std::shared_ptr<const VideoFrame>>>& frames);
    // Draws every target of the family; the same snapshot for all surfaces.
    void submit(const ViewFamily& family);
    // Completed cycles in submission order. wait=true blocks up to one second per cycle (offline use).
    std::vector<RenderedSet> poll(bool wait = false);

    // Copies the target of surfaceId (as last drawn) to the default framebuffer of the context,
    // scaled to drawableWidth x drawableHeight; the presenter then flushes it to the screen.
    void present(const std::string& surfaceId, int drawableWidth, int drawableHeight);
    void* nativeContext() const; // the platform context (macOS: CGLContextObj)
    std::optional<SurfaceImage> surfaceImage(const std::string& surfaceId) const;
    // The target of surfaceId as last drawn, read back now (blocking; tests and the test presenter).
    RenderedSurface readSurface(const std::string& surfaceId);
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
