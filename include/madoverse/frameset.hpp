#pragma once

// FrameSetPublisher (SPEC 13.1, F21, F23): publishes the images of all target surfaces of one
// cycle as one complete set, atomically, or not at all. Bounded building sets, a deadline,
// retention by count and bytes, and generation checks; never moves the latest set backwards.
#include "madoverse/frame.hpp"
#include "madoverse/raster.hpp"

#include <condition_variable>
#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace madoverse {

struct FrameSetHeader {
    uint64_t number = 0;
    int64_t startedNs = 0;
    RenderEye eye;
    std::string packId;
    uint64_t packVersion = 0, contentEpoch = 0, loopIndex = 0;
    int64_t contentTimeNs = 0;
    int64_t motionTimeNs = 0;             // procedural motion time (SPEC 6.7): runs on across loops
    std::string notice;                   // a short notice for the windows (SPEC 14.1), empty when none
    bool mediaActive = false, playing = false, buffering = false;
    std::vector<AssetSample> assets;
    uint64_t layoutGeneration = 0, calibrationGeneration = 0, surfaceSetGeneration = 0;
    std::vector<std::string> targets;
    std::vector<std::pair<std::string, std::string>> excluded;
    bool requiredMissing = false;
};
FrameSetHeader headerOf(const ViewFamily& family);

struct PublishedImage {
    std::string surfaceId;
    int width = 0, height = 0;
    std::vector<uint8_t> jpeg;
    int64_t encodeNs = 0;
};

struct PublishedSet {
    FrameSetHeader header;
    std::map<std::string, std::shared_ptr<const PublishedImage>> images;
    int64_t completedNs = 0, publishedNs = 0;
    size_t bytes = 0;
};

struct PublisherLimits {
    int jpegQuality = 80;
    int workers = 2;
    int maxBuilding = 2;
    int maxRetained = 4;
    int64_t deadlineNs = 66'666'667;
    uint64_t maxRetainedBytes = 64ull << 20;
    uint64_t maxJpegBytes = 16ull << 20;
    std::vector<int> encoderCpus;    // empty: no affinity
};

struct PublisherStats {
    uint64_t begun = 0, published = 0, emptySkipped = 0, rejectedOrder = 0;
    uint64_t droppedBuilding = 0, expired = 0, encodeFailures = 0, staleGeneration = 0, discardedLate = 0;
    uint64_t imagesEncoded = 0, retainedEvictedByBytes = 0;
    size_t building = 0, retained = 0, queuedJobs = 0;
    // Intervals between consecutive publications in the last 10 s, measured at publication.
    double intervalP50Ms = 0, intervalP95Ms = 0, intervalMaxMs = 0, publishedHz = 0;
    // Cycle start to publication, and single-image JPEG encoding, over the last 512 sets/images.
    double latencyP50Ms = 0, latencyP95Ms = 0, latencyMaxMs = 0, encodeP50Ms = 0, encodeP95Ms = 0, encodeMaxMs = 0;
    uint64_t retainedBytes = 0, queuedBytes = 0, maxBuildingSeen = 0, maxRetainedBytesSeen = 0;
};

struct ImageLookup {
    int status = 404;                // 200, 404 (unknown set or surface), 410 (expired or old epoch)
    std::shared_ptr<const PublishedImage> image;
    std::shared_ptr<const PublishedSet> set;
};

class FrameSetPublisher {
public:
    // Encodes one bottom-up RGBA surface to JPEG. Tests inject delays and failures.
    using Encoder = std::function<bool(const RenderedSurface&, int quality, std::vector<uint8_t>& jpeg)>;
    explicit FrameSetPublisher(PublisherLimits limits, Encoder encoder = {}, std::shared_ptr<PixelBufferPool> pool = {});
    ~FrameSetPublisher();
    FrameSetPublisher(const FrameSetPublisher&) = delete;
    FrameSetPublisher& operator=(const FrameSetPublisher&) = delete;

    const std::string& epoch() const { return epoch_; }
    // Building sets of any other generation are abandoned and can never be published.
    void setCurrentGeneration(uint64_t surfaceSetGeneration);
    // Registers a building set. False for an empty target list (the last set stays latest) or a
    // number that does not advance.
    bool begin(FrameSetHeader header);
    void submit(uint64_t number, RenderedSurface surface);
    void abandon(uint64_t number);
    void expire(int64_t nowNs);

    std::shared_ptr<const PublishedSet> latest() const;
    // The latest set when the epoch differs or it is newer than `after`; otherwise waits up to
    // waitMs (at most 1000) and returns nullptr when nothing newer appeared.
    std::shared_ptr<const PublishedSet> waitNewer(uint64_t after, const std::string& epoch, int waitMs) const;
    ImageLookup image(const std::string& epoch, uint64_t number, const std::string& surfaceId) const;
    std::string manifestJson(const PublishedSet& set) const;
    PublisherStats stats() const;
    std::string metricsJson() const;

private:
    struct Building {
        FrameSetHeader header;
        int64_t begunNs = 0;
        std::map<std::string, std::shared_ptr<const PublishedImage>> images;
    };
    struct Job {
        uint64_t number = 0;
        RenderedSurface surface;
    };
    PublisherLimits limits_;
    Encoder encoder_;
    std::shared_ptr<PixelBufferPool> pool_;
    std::string epoch_;
    mutable std::mutex mutex_;
    mutable std::condition_variable changed_;
    std::condition_variable work_;
    std::map<uint64_t, Building> building_;
    std::deque<Job> jobs_;
    std::deque<std::shared_ptr<const PublishedSet>> retained_;
    std::shared_ptr<const PublishedSet> latest_;
    std::deque<int64_t> publishTimes_;
    std::deque<double> latenciesMs_, encodesMs_;
    uint64_t currentGeneration_ = 0, highestBegun_ = 0;
    PublisherStats stats_;
    bool stopping_ = false;
    std::vector<std::thread> workers_;
    void run();
    void dropBuilding(uint64_t number);
    void publishLocked(Building&& set);
};

} // namespace madoverse
