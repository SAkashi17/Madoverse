#pragma once

// PlaybackSession (SPEC 11.2, 11.4, 11.5): the Window's one content clock with its video asset
// and ambient audio. The render thread calls sample() once per cycle; commands from other threads
// are applied there, at a cycle boundary. When the frame for the clock is not decoded in time the
// clock holds (buffering) and the last consistent picture stays; on recovery playback continues
// from the held time instead of running through past frames to catch up.
#include "madoverse/audio.hpp"
#include "madoverse/media_time.hpp"
#include "madoverse/video.hpp"

#include <cstdint>
#include <deque>
#include <fstream>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace madoverse {

struct PlaybackOptions {
    std::string videoPath, audioPath;
    bool loop = true;
    bool loopTrimLastFrame = false;
    bool startPlaying = true;
    std::string transferPolicy = "bt1886";   // video_transfer_policy
    std::string audioBackend = "default";    // default | null | none
    double volumeDb = -6;
    bool muted = false;
    int maxCandidates = 3;                    // max_decoded_candidate_frames_per_asset
    uint64_t maxMediaBytes = 512ull << 20;    // max_media_cpu_bytes: decoded candidates + audio clip
    int64_t bufferingGraceNs = 33'333'333;    // a frame this late is shown late rather than waited for
    std::function<void()> beforeDecode;       // test hook on the decoder thread
};

struct MediaSample {
    bool active = false;                      // a media timeline exists
    int64_t contentTimeNs = 0;                // the clock at this cycle (the requested time)
    uint64_t loopIndex = 0, contentEpoch = 1, seekGeneration = 0;
    bool playing = false, buffering = false, ended = false;
    std::shared_ptr<const VideoFrame> frame;  // the picture shown (older than the clock while buffering)
    bool newFrame = false;                    // differs from the previous cycle's: upload once
    std::vector<AssetSample> assets;          // the PTS vector of this cycle
};

struct PlaybackCounters {
    uint64_t samples = 0, newFrames = 0, bufferingEvents = 0, lateSamples = 0, seekCommits = 0;
    int64_t bufferingNs = 0;
};

class PlaybackSession {
public:
    explicit PlaybackSession(PlaybackOptions options);
    ~PlaybackSession();
    PlaybackSession(const PlaybackSession&) = delete;
    PlaybackSession& operator=(const PlaybackSession&) = delete;

    MediaSample sample(int64_t nowNs);
    // Replay of a recorded cycle: the frame valid at (loopIndex, contentTimeNs), waiting for the
    // decoder so the replay shows the recorded pictures regardless of decode speed.
    MediaSample replay(uint64_t loopIndex, int64_t contentTimeNs, int timeoutMs);

    void play();
    void pause();
    void seek(int64_t contentTimeNs);
    void setLoop(bool loop);
    void setVolume(double db);
    void setMuted(bool muted);

    bool hasVideo() const;
    bool hasAudio() const;
    const VideoInfo* videoInfo() const;
    int64_t durationNs() const;
    double volumeDb() const;
    bool muted() const;
    bool loop() const;
    std::string audioState() const;           // running | unavailable | disabled | none
    std::string statusJson(int64_t nowNs) const;
    PlaybackCounters counters() const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

// media.csv (SPEC 17.1, 17.3): per render cycle, the clock and the picture actually shown, so a
// replay reproduces the material time of every frame set together with the render-eye log.
struct MediaRecord {
    uint64_t cycle = 0, frameSetId = 0;     // frame_set_id 0: the cycle was not submitted
    int64_t renderNs = 0;
    bool playing = false, buffering = false;
    int64_t contentTimeNs = 0;
    uint64_t loopIndex = 0, contentEpoch = 1, seekGeneration = 0;
    int64_t frameIndex = -1, pts = 0;       // -1: no picture
    uint64_t frameLoopIndex = 0;
    int64_t frameStartNs = 0, frameEndNs = 0;
};

class MediaLog {
public:
    explicit MediaLog(const std::string& path);
    void write(const MediaRecord&);
private:
    std::ofstream out_;
};
std::vector<MediaRecord> readMediaLog(const std::string& path);

} // namespace madoverse
