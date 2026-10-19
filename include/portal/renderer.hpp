#pragma once
#include "portal/geometry.hpp"
#include <cstdint>
#include <memory>
#include <string>
#include <vector>
namespace portal {
struct RenderSnapshot {
    Vec3 eye;
    uint64_t frameId=0;
    uint64_t eyeSequence=0,renderStartedNs=0;
    double sceneTime=0;
    uint64_t sceneRevision=1;
    bool resetHistory=false;
};
struct CpuFrame {
    std::string surfaceId;
    uint64_t frameId=0;
    uint64_t eyeSequence=0,renderStartedNs=0;
    double sceneTime=0;
    int width=0,height=0;
    // Top row first, RGBA8 encoded sRGB. Encoder must convert RGBA to BGR explicitly.
    std::vector<uint8_t> rgba;
};
struct RendererOptions {
    std::string resourceRoot=".",scene="portal_showcase",mode="pt_realtime";
    uint32_t seed=1;
    double minEyeDistance=0.05;
    double sceneDepthOffsetM=0; // Positive translates the entire scene along world -Z.
    int samplesPerFrame=1,maxInteractions=5,maxInflightCycles=2;
    bool temporal=true,spatial=true;
    bool forceFourMrt=false; // Exercise the OpenGL 3.3 minimum four-target fallback.
    std::string diagnostics="none";
};
class Renderer {
public:
    explicit Renderer(const RendererOptions& options);
    ~Renderer();
    Renderer(const Renderer&)=delete;
    Renderer& operator=(const Renderer&)=delete;
    void configure(const std::vector<Surface>& surfaces);
    // One immutable eye/time/scene snapshot for all surfaces. False means GPU backpressure.
    bool render(const RenderSnapshot& snapshot);
    void invalidateSurface(const std::string& surfaceId);
    void setMinEyeDistance(double minimumMetres);
    std::vector<CpuFrame> poll();
    bool pending() const;
    // Explicit synchronous diagnostics/reference export only; never used by realtime loop.
    std::vector<float> captureHdr(const std::string& surfaceId);
    std::vector<float> captureHistory(const std::string& surfaceId);
    std::vector<float> captureMoments(const std::string& surfaceId);
    std::vector<float> capturePositions(const std::string& surfaceId);
    std::vector<uint32_t> captureIds(const std::string& surfaceId);
    void saveHdr(const std::string& surfaceId,const std::string& path);
    std::string metrics() const;
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
}
