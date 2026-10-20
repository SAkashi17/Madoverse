#include "madoverse/media_time.hpp"

#include <algorithm>
#include <stdexcept>

namespace madoverse {
namespace {
__extension__ typedef __int128 Int128; // exact products of 64-bit timestamps and time bases
} // namespace

int64_t rescaleToNs(int64_t value, int num, int den) {
    if (num <= 0 || den <= 0) throw std::invalid_argument("time base must be positive");
    const Int128 scaled = static_cast<Int128>(value) * num * 1'000'000'000;
    const Int128 half = den / 2;
    const Int128 rounded = scaled >= 0 ? (scaled + half) / den : -((-scaled + half) / den);
    if (rounded > INT64_MAX || rounded < INT64_MIN) throw std::overflow_error("timestamp out of range");
    return static_cast<int64_t>(rounded);
}

PlaybackClock::PlaybackClock(int64_t durationNs, bool loop) : duration_(durationNs), loop_(loop) {
    if (durationNs <= 0) throw std::invalid_argument("playback duration must be positive");
}

int64_t PlaybackClock::absolute(int64_t nowNs) const {
    return playing_ ? base_ + std::max<int64_t>(0, nowNs - referenceNs_) : base_;
}

void PlaybackClock::play(int64_t nowNs) {
    if (playing_) return;
    if (!loop_ && base_ >= duration_) base_ = 0; // a finished timeline starts over
    referenceNs_ = nowNs;                         // the paused interval is not skipped
    playing_ = true;
}

void PlaybackClock::pause(int64_t nowNs) {
    if (!playing_) return;
    base_ = absolute(nowNs);
    if (!loop_) base_ = std::min(base_, duration_);
    playing_ = false;
}

uint64_t PlaybackClock::seek(int64_t contentTimeNs, int64_t nowNs) {
    if (contentTimeNs < 0 || contentTimeNs >= duration_) throw std::invalid_argument("seek outside the timeline");
    const Position p = at(nowNs);
    base_ = int64_t(p.loopIndex) * duration_ + contentTimeNs;
    referenceNs_ = nowNs;
    return ++seekGeneration_;
}

void PlaybackClock::setLoop(bool loop, int64_t nowNs) {
    if (loop == loop_) return;
    base_ = at(nowNs).contentTimeNs; // same content time, loop count from 0
    referenceNs_ = nowNs;
    loop_ = loop;
}

PlaybackClock::Position PlaybackClock::at(int64_t nowNs) const {
    Position p;
    p.playing = playing_;
    const int64_t a = absolute(nowNs);
    if (loop_) {
        p.loopIndex = uint64_t(a / duration_);
        p.contentTimeNs = a % duration_;
    } else if (a >= duration_) {
        p.ended = true;
        p.contentTimeNs = duration_ - 1;
    } else p.contentTimeNs = a;
    return p;
}

std::optional<size_t> selectFrame(const std::vector<int64_t>& starts, int64_t endNs, int64_t t) {
    if (starts.empty() || t < starts.front() || t >= endNs) return std::nullopt;
    const auto it = std::upper_bound(starts.begin(), starts.end(), t);
    return size_t(it - starts.begin()) - 1;
}

} // namespace madoverse
