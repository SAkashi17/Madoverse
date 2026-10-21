#pragma once

// PlaybackSession (SPEC 11.2, 11.4, 11.5): the Window's one content clock with the video assets
// and the ambient audio of the active scene. The render thread calls sample() once per cycle;
// commands from other threads are applied there, at a cycle boundary. The pictures of all
// videos change together: a cycle shows either a new picture of every video (frames valid at
// the same content time, so an RGB video and its matte always match) or the previous set. When
// the new set is not decoded in time the clock holds (buffering) and the last consistent set
// stays; on recovery playback continues from the held time instead of catching up.
#include "madoverse/audio.hpp"
#include "madoverse/media_time.hpp"
#include "madoverse/sound.hpp"
#include "madoverse/video.hpp"

#include <cstdint>
#include <deque>
#include <fstream>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

namespace madoverse {

struct PlaybackOptions {
    std::vector<std::pair<std::string, std::string>> videos; // asset id, path
    std::string audioPath;
    std::shared_ptr<const SoundScene> sound;  // sound.json's mix (SPEC 6.8) instead of one audio file
    int64_t durationNs = 0;                   // timeline length; 0: the first video's loop length (required without media)
    bool loop = true;
    bool loopTrimLastFrame = false;
    bool startPlaying = true;
    std::string transferPolicy = "bt1886";   // video_transfer_policy
    std::string audioBackend = "default";    // default | null | none
    double volumeDb = -6;
    bool muted = false;
    int maxCandidates = 3;                    // max_decoded_candidate_frames_per_asset
    uint64_t maxMediaBytes = 512ull << 20;    // max_media_cpu_bytes: decoded candidates + audio clip
    int64_t bufferingGraceNs = 33'333'333;    // a set this late is shown late rather than waited for
    std::function<void()> beforeDecode;       // test hook on the decoder threads
};

struct MediaSample {
    bool active = false;                      // a media timeline exists
    int64_t contentTimeNs = 0;                // the clock at this cycle (the requested time)
    uint64_t loopIndex = 0, contentEpoch = 1, seekGeneration = 0;
    bool playing = false, buffering = false, ended = false;
    // The pictures shown, by video asset id (older than the clock while buffering).
    std::vector<std::pair<std::string, std::shared_ptr<const VideoFrame>>> frames;
    bool newFrame = false;                    // the set differs from the previous cycle's
    std::vector<AssetSample> assets;          // the PTS vector of this cycle
    std::shared_ptr<const VideoFrame> firstFrame() const { return frames.empty() ? nullptr : frames.front().second; }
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
    // Replay of a recorded cycle: the pictures valid at (loopIndex, contentTimeNs), waiting for
    // the decoders so the replay shows the recorded pictures regardless of decode speed.
    MediaSample replay(uint64_t loopIndex, int64_t contentTimeNs, int timeoutMs);
    // A replayed cycle's clock as the status reports it (the Window sets the logged clock after
    // replay(), and also for packs without video, which have nothing to replay()).
    void noteReplayed(const MediaSample& sample);
    // Waits until every video has its first picture (scene preparation, previews).
    bool waitFirstFrames(int timeoutMs);

    void play();
    void pause();
    void seek(int64_t contentTimeNs);
    void setLoop(bool loop);
    void setVolume(double db);
    void setMuted(bool muted);
    // Scene changes: the ambient sound follows the picture's fade (0..1 over rampMs).
    void setAudioTransition(double target, double rampMs);

    bool hasVideo() const;
    bool hasAudio() const;
    std::map<std::string, VideoInfo> videoInfos() const;
    const VideoInfo* firstVideo() const;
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

// media.csv (SPEC 17.1, 17.3): per render cycle, the clock and the picture actually shown (of
// the first video; all videos share the frame intervals), so a replay reproduces the material
// time of every frame set together with the render-eye log.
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
