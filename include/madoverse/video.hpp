#pragma once

// Video assets through FFmpeg (SPEC 11.1, 11.4, 11.5, 12.3, 12.6): a PTS-based frame table, one
// decoder thread per asset whose frames every surface shares, a bounded set of decoded candidates,
// loop prefetch and seek. Frames are converted to R'G'B'A8 with the stream's own YUV matrix and
// range; the transfer function is reported, not applied (the renderer linearises).
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace madoverse {

struct VideoInfo {
    std::string path, container, codec, pixelFormat;
    int width = 0, height = 0;               // coded size
    int sarNum = 1, sarDen = 1;              // sample aspect ratio (1:1 when unknown)
    int rotationDegrees = 0;                 // clockwise display rotation: 0, 90, 180, 270
    double displayAspect = 1;                // width / height as displayed (SAR and rotation applied)
    int timeBaseNum = 1, timeBaseDen = 1;    // stream time base
    int64_t firstPts = 0;                    // smallest presentation timestamp
    int64_t maxReorderTicks = 0;             // largest pts - dts (B-frame delay); seeks start this much earlier
    std::vector<int64_t> framePts;           // presentation order, stream time base
    std::vector<int64_t> startsNs;           // rescale(pts - firstPts): the asset timeline
    int64_t endNs = 0;                       // end of the last frame's valid interval
    int64_t loopLengthNs = 0;                // endNs, or the last frame's start with loop_trim_last_frame
    bool loopTrimLastFrame = false;
    std::string timestampRule;               // packet_pts | best_effort_timestamp
    std::string lastFrameDuration;           // packet_duration | container_duration | median_interval | trimmed
    double averageFps = 0;                   // frames / timeline
    bool variableFrameRate = false;
    std::string matrix, range, primaries, transfer; // as tagged in the stream ("unspecified" if absent)
    std::string matrixUsed, rangeUsed;       // what the conversion applies
    std::string transferUsed;                // bt1886 (display gamma 2.4) | srgb
    std::vector<std::string> warnings;       // assumptions and suspicious timing, never silent fixes
};

struct VideoOptions {
    bool loop = true;
    bool loopTrimLastFrame = false;
    std::string transferPolicy = "bt1886";   // bt1886 | as_srgb, for streams not tagged sRGB
    int maxCandidates = 3;                   // decoded frames waiting ahead (SPEC 11.5)
    int decoderThreads = 2;
    uint64_t maxCandidateBytes = 128ull << 20;
    // Test hook: called on the decoder thread before each packet is sent (stall injection).
    std::function<void()> beforeDecode;
};

// Reads the frame table without decoding pictures (a decode pass only when packets lack PTS).
// Throws on missing, duplicate or backwards timestamps, unsupported rotation or transfer.
VideoInfo probeVideo(const std::string& path, const VideoOptions& options = {});

struct VideoFrame {
    size_t index = 0;                        // presentation index in VideoInfo::framePts
    int64_t pts = 0, startNs = 0, endNs = 0; // valid interval on the asset timeline
    uint64_t loopIndex = 0, seekGeneration = 0;
    int width = 0, height = 0;               // coded size
    std::vector<uint8_t> rgba;               // R'G'B'A8, top row first, tightly packed
    bool bestEffortTimestamp = false;
};

struct VideoCounters {
    uint64_t decodedFrames = 0;              // pictures out of the decoder
    uint64_t queuedFrames = 0;               // converted into candidates
    uint64_t discardedFrames = 0;            // decoded but never returned (late, old loop or generation)
    uint64_t prerollFrames = 0;              // decoded before a seek target and dropped
    uint64_t missingFrames = 0;              // table entries the decoder never produced
    uint64_t earlyFrames = 0;                // returned before their start because the valid one was missing
    uint64_t unknownPtsFrames = 0;           // decoded PTS not in the table (not shown)
    uint64_t bestEffortFrames = 0;
    uint64_t seeks = 0, loopRestarts = 0, decodeErrors = 0;
    size_t candidates = 0;
    uint64_t candidateBytes = 0;
    bool endOfStream = false;
    std::string lastError;
};

class VideoAsset {
public:
    explicit VideoAsset(const std::string& path, VideoOptions options = {});
    ~VideoAsset();
    VideoAsset(const VideoAsset&) = delete;
    VideoAsset& operator=(const VideoAsset&) = delete;

    const VideoInfo& info() const;
    // The decoded frame valid at content time t of loop loopIndex for seek generation `generation`,
    // or nullptr when it is not decoded yet. Candidates before it (or of an older loop or
    // generation) are dropped; the returned frame stays a candidate while it is valid. When the
    // frame valid at t was never produced, the next decoded one is returned (counted early).
    std::shared_ptr<const VideoFrame> frameAt(uint64_t loopIndex, int64_t t, uint64_t generation);
    // As frameAt, waiting up to timeoutMs for the decoder (offline replay and tests).
    std::shared_ptr<const VideoFrame> waitFrameAt(uint64_t loopIndex, int64_t t, uint64_t generation, int timeoutMs);
    // Restarts decoding at the frame valid at t (loop loopIndex), tagging frames with generation.
    void seek(uint64_t loopIndex, int64_t t, uint64_t generation);
    VideoCounters counters() const;
    // Decoder instances alive in this process (T15: one per asset, not per surface).
    static int liveDecoders();

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace madoverse
