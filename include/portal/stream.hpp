#pragma once
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace portal {
struct StreamSurface {
    std::string id;
    int width = 0, height = 0;
    bool enabled = true;
    std::string geometryJson = "{}";
};
struct EncodedFrame {
    std::string surfaceId, epoch;
    std::uint64_t frameId = 0, renderStartedNs = 0, eyeSequence = 0;
    int width = 0, height = 0;
    std::vector<unsigned char> jpeg;
};
struct FrameResult {
    bool registered = false;
    std::string epoch;
    std::shared_ptr<const EncodedFrame> frame;
};

// One active encoding job and one replaceable pending CPU frame per surface.
// RGBA inputs are owned here; GL readback and fences remain in the renderer.
class FramePublisher {
public:
    explicit FramePublisher(std::vector<StreamSurface> surfaces, int jpegQuality = 80,
                            std::size_t maxFrameBytes = 64 * 1024 * 1024,
                            std::size_t maxJpegBytes = 16 * 1024 * 1024,
                            std::size_t maxSurfaces = 8);
    ~FramePublisher();
    FramePublisher(const FramePublisher&) = delete;
    FramePublisher& operator=(const FramePublisher&) = delete;
    void configure(std::vector<StreamSurface> surfaces);
    void restartEpochs();
    bool invalidateSurface(const std::string& id);
    bool submit(const std::string& id, std::uint64_t frameId,
                std::uint64_t renderStartedNs, std::uint64_t eyeSequence,
                int width, int height, std::vector<unsigned char> rgba,
                bool bottomUp = true);
    FrameResult latest(const std::string& id, std::uint64_t after = 0,
                       const std::string& epoch = "", unsigned waitMs = 0) const;
    std::string surfacesJson() const;
    std::string metricsJson() const;
    // HTTP instrumentation, independent of GL/render-thread ownership.
    bool openConnection(const std::string& id);
    void closeConnection(const std::string& id);
    void recordSend(const std::string& id, double milliseconds);
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

// Always binds 127.0.0.1. Fixed connection limit, bounded reads, absolute write
// deadlines, and independent client threads keep slow clients off the renderer.
class HttpServer {
public:
    HttpServer(FramePublisher& publisher, std::string webRoot,
               std::string statusJson = "{}", unsigned maxConnections = 16,
               unsigned sendTimeoutMs = 500);
    ~HttpServer();
    void start(std::uint16_t port = 8080);
    void stop();
    std::uint16_t port() const;
    void setStatusJson(std::string json);
    void setEyeHandler(std::function<void(double, double)> handler);
    void setViewportHandler(std::function<void(const std::string&, double, double, double)> handler);
    void setTrackingResetHandler(std::function<void()> handler);
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
} // namespace portal
