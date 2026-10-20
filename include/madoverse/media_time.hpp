#pragma once

// Content time for media (SPEC 11.1, 11.2, 11.4): PTS to nanoseconds, the shared playback clock,
// and frame selection by valid interval. No FFmpeg dependency, so the rules are unit-testable.
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace madoverse {

// value * num / den seconds in nanoseconds, rounded to nearest (exact 128-bit arithmetic).
int64_t rescaleToNs(int64_t value, int num, int den);

// The one content clock of the Window. Content time advances with the monotonic clock while
// playing; pause holds it, and resume continues from the held time without skipping the pause.
// With loop, content time wraps at the timeline length and loopIndex counts the wraps.
class PlaybackClock {
public:
    PlaybackClock(int64_t durationNs, bool loop);
    struct Position {
        int64_t contentTimeNs = 0;
        uint64_t loopIndex = 0;
        bool playing = false;
        bool ended = false; // non-looping timeline reached its end (time held at the last instant)
    };
    void play(int64_t nowNs);
    void pause(int64_t nowNs);
    // Moves to contentTimeNs (0 <= t < duration) in the current loop and returns the new seek
    // generation; a seek is a content discontinuity (SPEC 11.4).
    uint64_t seek(int64_t contentTimeNs, int64_t nowNs);
    // Turns looping on or off without moving content time; the loop count restarts at 0, so
    // decoders must be re-aligned with a seek (PlaybackSession does).
    void setLoop(bool loop, int64_t nowNs);
    Position at(int64_t nowNs) const;
    bool playing() const { return playing_; }
    uint64_t seekGeneration() const { return seekGeneration_; }
    int64_t durationNs() const { return duration_; }
    bool loop() const { return loop_; }

private:
    int64_t duration_;
    bool loop_;
    bool playing_ = false;
    int64_t base_ = 0;      // absolute content position (loops included) at referenceNs_
    int64_t referenceNs_ = 0;
    uint64_t seekGeneration_ = 0;
    int64_t absolute(int64_t nowNs) const;
};

// One asset's frame in a cycle's PTS vector (SPEC 11.2): what was shown, not what was asked for.
struct AssetSample {
    std::string id;
    int64_t pts = 0;
    int timeBaseNum = 1, timeBaseDen = 1;
    uint64_t frameIndex = 0, loopIndex = 0;
    int64_t startNs = 0, endNs = 0;
};

// Frame starts in content time (ascending). A frame is valid from its start to the next start;
// the last frame is valid until endNs. Returns the frame valid at t, or none outside [first, end).
std::optional<size_t> selectFrame(const std::vector<int64_t>& startsNs, int64_t endNs, int64_t t);

} // namespace madoverse
