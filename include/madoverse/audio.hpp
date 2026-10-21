#pragma once

// Ambient audio (SPEC 11.3, 11.4, 12.6): a clip decoded once to float stereo at the output rate,
// an AudioRenderer that follows the PlaybackClock on the device thread (drift measured every
// second, resampling-rate trim above 20 ms, re-cue with a crossfade above 80 ms, 10 ms loop
// crossfade, fades at pause/resume, volume ramps), and the miniaudio playback device. Instead of
// one clip the renderer can play an AudioSignal, a pure function of content time (the
// multi-source mix of sound.json, SPEC 6.8, F56) with the same following, fades and ramps.
#include "madoverse/media_time.hpp"

#include <cstdint>
#include <deque>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

namespace madoverse {

struct AudioClip {
    int sampleRate = 48000;
    std::vector<float> samples;        // interleaved stereo
    std::string path, codec;
    int sourceRate = 0, sourceChannels = 0;
    int64_t frames() const { return int64_t(samples.size() / 2); }
    int64_t durationNs() const { return frames() * 1'000'000'000 / sampleRate; }
};

// Decodes the first audio stream to stereo float at sampleRate. Throws when the decoded clip would
// exceed maxBytes (clips are held in memory; long recordings need a streaming decoder, not done).
AudioClip loadAudioClip(const std::string& path, int sampleRate, uint64_t maxBytes);

// Sound as a function of absolute content position (loops of the timeline included, so loops
// have no seam): the same positions always give the same samples, whatever was rendered before.
class AudioSignal {
public:
    virtual ~AudioSignal() = default;
    virtual int sampleRate() const = 0;
    // Interleaved stereo frames at positions start + i * step (frames at sampleRate()).
    virtual void render(double start, double step, uint32_t frames, float* out) const = 0;
};

struct AudioSyncSettings {
    int64_t measureIntervalNs = 1'000'000'000; // drift evaluated once per second
    double trimThresholdMs = 20;                // above: trim the resampling rate
    double trimStopMs = 2;                      // trimming ends inside this
    double trimTimeConstantS = 2;               // trim = -drift / this, limited to maxRateTrim
    double maxRateTrim = 0.005;                 // +-0.5 %
    double recueThresholdMs = 80;               // above: re-cue with a crossfade
    double crossfadeMs = 10;                    // loop point, re-cue and seek
    double fadeMs = 20;                         // start, pause, resume, buffering
};

struct AudioStats {
    uint64_t callbacks = 0, framesRendered = 0, measurements = 0;
    uint64_t rateTrims = 0, recues = 0, seekCrossfades = 0, loopCrossfades = 0;
    double lastDriftMs = 0, driftAbsP50Ms = 0, driftAbsP95Ms = 0, driftAbsMaxMs = 0; // last 10 minutes
    double rateTrim = 0;                        // current relative trim
    bool playing = false;                       // the followed clock plays
    double envelope = 0;                        // fade state 0..1
    double gainDb = 0;
    bool muted = false;
    int64_t outputLatencyNs = 0;
};

class AudioRenderer {
public:
    AudioRenderer(std::shared_ptr<const AudioClip> clip, int outputRate, AudioSyncSettings settings = {});
    AudioRenderer(std::shared_ptr<const AudioSignal> signal, int outputRate, AudioSyncSettings settings = {});
    // Time from a callback to the moment its first frame is heard (from the device's buffering).
    void setOutputLatency(int64_t ns);
    // The clock after any play, pause, seek, buffering or loop change (control thread).
    void follow(const PlaybackClock& clock);
    void setGain(double db, bool muted);
    // An extra gain for scene changes (SPEC 11.4): ramps linearly to `target` (0..1) over rampMs.
    void setTransition(double target, double rampMs);
    // Device thread: writes frames stereo floats. callbackNs is steady_clock when called.
    void render(float* out, uint32_t frames, int64_t callbackNs);
    AudioStats stats() const;

private:
    void sampleAt(double absolute, float& left, float& right);
    void clipAt(double frame, float& left, float& right) const;
    double absoluteFrames(int64_t steadyNs) const;
    void startCrossfade(double target);

    std::shared_ptr<const AudioClip> clip_;
    std::shared_ptr<const AudioSignal> signal_;
    int rate_ = 48000;              // the clip's or the signal's rate
    std::vector<float> blockA_, blockB_; // signal blocks (device thread)
    int outputRate_;
    AudioSyncSettings settings_;
    mutable std::mutex mutex_;
    std::optional<PlaybackClock> pending_, clock_;
    int64_t latencyNs_ = 0;
    double gainTarget_ = 1, gain_ = 0, envelope_ = 0, envelopeTarget_ = 0;
    double transition_ = 1, transitionTarget_ = 1, transitionStep_ = 1;
    double gainDb_ = 0;
    bool muted_ = false, haveGain_ = false;
    double position_ = 0;           // absolute content position in clip frames (loops included)
    double fadeFrom_ = 0;           // position being crossfaded out
    int64_t fadeRemaining_ = 0, fadeLength_ = 0;
    double trim_ = 0;
    bool recueRequested_ = false;
    double driftSumMs_ = 0;
    int64_t driftCount_ = 0, lastMeasureNs_ = 0;
    int64_t lastLoopSeen_ = 0;
    std::deque<double> driftHistory_;
    AudioStats stats_;
};

// The playback device. backend "default" lets miniaudio choose (PulseAudio, ALSA, ...); "null"
// is miniaudio's silent timer-driven device for tests. Throws when no device can be opened.
class AudioOutput {
public:
    AudioOutput(std::shared_ptr<AudioRenderer> renderer, const std::string& backend, int sampleRate = 48000);
    ~AudioOutput();
    AudioOutput(const AudioOutput&) = delete;
    AudioOutput& operator=(const AudioOutput&) = delete;
    std::string backendName() const;
    std::string deviceName() const;
    int64_t latencyNs() const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace madoverse
