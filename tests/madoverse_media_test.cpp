// Media timing and decoding checks without a GPU or audio device (SPEC 11, 18.1):
// PlaybackClock and frame selection (independent arithmetic), T14 PTS/VFR/B-frames/start PTS/time
// bases against fixtures written with known timestamps, T16 decode stall (decoder side), T17 loop
// and seek generations, loop_trim_last_frame, bounded candidates and rejected timestamps.
#include "madoverse/media_time.hpp"
#include "madoverse/playback.hpp"
#include "madoverse/video.hpp"
#include "media_fixture.hpp"

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
}

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <filesystem>
#include <iostream>
#include <mutex>
#include <stdexcept>
#include <string>
#include <thread>

#include <unistd.h>

using namespace madoverse;
namespace fs = std::filesystem;

namespace {

int checks = 0;
fs::path workDir;

void expect(bool condition, const std::string& message) {
    ++checks;
    if (!condition) throw std::runtime_error(message);
}

template <class F>
bool throws(F f, const std::string& fragment = "") {
    try {
        f();
    } catch (const std::exception& e) {
        return fragment.empty() || std::string(e.what()).find(fragment) != std::string::npos;
    }
    return false;
}

constexpr int64_t ms = 1'000'000;

void clockRules() {
    expect(rescaleToNs(1, 1, 3) == 333'333'333, "1/3 s rounds to nearest ns");
    expect(rescaleToNs(2, 1, 3) == 666'666'667, "2/3 s rounds to nearest ns");
    expect(rescaleToNs(-1, 1, 3) == -333'333'333, "negative values round symmetrically");
    expect(rescaleToNs(90000LL * 3600 * 24 * 365, 1, 90000) == 31'536'000'000'000'000LL, "a year at 1/90000 without overflow");
    expect(rescaleToNs(1001, 1, 30000) == 33'366'667, "NTSC frame duration");
    expect(throws([] { rescaleToNs(1, 0, 1); }), "zero time base rejected");

    PlaybackClock clock(10'000 * ms, true);
    expect(!clock.at(0).playing && clock.at(5'000 * ms).contentTimeNs == 0, "a new clock is paused at 0");
    clock.play(1'000 * ms);
    expect(clock.at(1'500 * ms).contentTimeNs == 500 * ms, "content advances with the monotonic clock");
    clock.pause(3'000 * ms);
    expect(clock.at(9'000 * ms).contentTimeNs == 2'000 * ms, "pause holds content time");
    clock.play(9'000 * ms);
    expect(clock.at(9'250 * ms).contentTimeNs == 2'250 * ms, "resume continues from the held time without skipping the pause");
    const auto wrapped = clock.at(9'000 * ms + 8'500 * ms);
    expect(wrapped.loopIndex == 1 && wrapped.contentTimeNs == 500 * ms, "loop wraps at the timeline length and counts the loop");
    const uint64_t g = clock.seek(7'000 * ms, 20'000 * ms);
    const auto afterSeek = clock.at(20'100 * ms);
    expect(g == 1 && clock.seekGeneration() == 1, "a seek advances the seek generation");
    expect(afterSeek.contentTimeNs == 7'100 * ms && afterSeek.loopIndex == 1, "seek stays in the current loop");
    expect(throws([&] { clock.seek(10'000 * ms, 0); }) && throws([&] { clock.seek(-1, 0); }), "seek outside the timeline rejected");

    PlaybackClock once(1'000 * ms, false);
    once.play(0);
    const auto end = once.at(5'000 * ms);
    expect(end.ended && end.contentTimeNs == 1'000 * ms - 1 && end.loopIndex == 0, "a non-looping clock holds the last instant at the end");
    once.pause(5'000 * ms);
    once.play(6'000 * ms);
    expect(once.at(6'100 * ms).contentTimeNs == 100 * ms, "play after the end starts over");

    const std::vector<int64_t> starts{0, 40 * ms, 50 * ms, 100 * ms};
    expect(!selectFrame(starts, 140 * ms, -1) && !selectFrame(starts, 140 * ms, 140 * ms), "no frame outside [first, end)");
    expect(selectFrame(starts, 140 * ms, 0) == 0u && selectFrame(starts, 140 * ms, 40 * ms - 1) == 0u, "frame 0 valid until frame 1 starts");
    expect(selectFrame(starts, 140 * ms, 40 * ms) == 1u && selectFrame(starts, 140 * ms, 49 * ms) == 1u, "a short VFR frame keeps its interval");
    expect(selectFrame(starts, 140 * ms, 139 * ms) == 3u, "the last frame is valid until the end");
}

// Reads back every frame of a fixture through VideoAsset at times inside each interval.
void expectFrames(VideoAsset& asset, const fixture::WrittenVideo& w, const std::string& label) {
    const auto& info = asset.info();
    expect(info.startsNs.size() == w.startsNs.size(), label + ": frame count " + std::to_string(info.startsNs.size()));
    for (size_t i = 0; i < w.startsNs.size(); ++i)
        expect(info.startsNs[i] == w.startsNs[i], label + ": frame " + std::to_string(i) + " starts at its written time (" +
                                                      std::to_string(info.startsNs[i]) + " vs " + std::to_string(w.startsNs[i]) + ")");
    expect(info.endNs == w.endNs, label + ": timeline end " + std::to_string(info.endNs) + " vs " + std::to_string(w.endNs) +
                                      " (" + info.lastFrameDuration + ")");
    for (size_t i = 0; i < w.startsNs.size(); ++i) {
        const int64_t next = i + 1 < w.startsNs.size() ? w.startsNs[i + 1] : w.endNs;
        for (int64_t t : {w.startsNs[i], (w.startsNs[i] + next) / 2, next - 1}) {
            const auto f = asset.waitFrameAt(0, t, 0, 3000);
            expect(f != nullptr, label + ": frame decoded for t=" + std::to_string(t));
            const int code = fixture::readFrameCode(f->rgba.data(), f->width, f->height);
            expect(f->index == i && code == int(i), label + ": the picture valid at t=" + std::to_string(t) + " is frame " +
                                                        std::to_string(i) + " (got " + std::to_string(code) + ")");
            expect(f->startNs == w.startsNs[i] && f->endNs == next, label + ": valid interval of frame " + std::to_string(i));
        }
    }
}

void ptsAndVfr() {
    // Constant 24 fps with B-frames in Matroska (time base 1/1000).
    fixture::VideoSpec cfr;
    cfr.path = (workDir / "cfr24-bframes.mkv").string();
    cfr.frames = 30;
    const auto cfrWritten = fixture::writeVideo(cfr);
    VideoOptions once;
    once.loop = false;
    // A width that is not a multiple of 16 (portrait phones: 1080): swscale's vector stores run past
    // the row; the frame buffers carry a tail for it (heap corruption otherwise, found in M6).
    {
        fixture::VideoSpec narrow;
        narrow.path = (workDir / "narrow-344.mkv").string();
        narrow.width = 344;
        narrow.height = 200;
        narrow.frames = 12;
        const auto written = fixture::writeVideo(narrow);
        VideoAsset asset(narrow.path, once);
        expectFrames(asset, written, "344 px wide");
    }
    {
        VideoAsset asset(cfr.path, once);
        const auto& info = asset.info();
        expect(info.timestampRule == "packet_pts" && info.maxReorderTicks > 0, "T14 B-frames present (reorder delay) and PTS from packets");
        expect(!info.variableFrameRate && info.timeBaseDen == 1000, "constant frame rate in a 1/1000 time base");
        expectFrames(asset, cfrWritten, "T14 cfr24 B-frames mkv");
    }
    // Variable frame rate: 40/20/60/33 ms durations, non-zero first PTS.
    fixture::VideoSpec vfr;
    vfr.path = (workDir / "vfr.mkv").string();
    vfr.frames = 24;
    vfr.durationsMs = {40, 20, 60, 33};
    vfr.firstPtsMs = 1500;
    const auto vfrWritten = fixture::writeVideo(vfr);
    {
        VideoAsset asset(vfr.path, once);
        expect(asset.info().variableFrameRate && asset.info().firstPts == 1500, "T14 VFR detected; first PTS 1500 ms kept as the origin");
        expectFrames(asset, vfrWritten, "T14 VFR non-zero start mkv");
    }
    // MPEG-TS: 1/90000 time base and the muxer's own non-zero start; no packet durations needed.
    fixture::VideoSpec ts;
    ts.path = (workDir / "ts90k.ts").string();
    ts.frames = 20;
    ts.fpsNum = 25; // the encoder works in 1/1000; the TS muxer stores 1/90000
    const auto tsWritten = fixture::writeVideo(ts);
    {
        VideoAsset asset(ts.path, once);
        const auto& info = asset.info();
        expect(info.timeBaseDen == 90000 && info.firstPts > 0, "T14 MPEG-TS: 1/90000 time base and non-zero start PTS " + std::to_string(info.firstPts));
        expectFrames(asset, tsWritten, "T14 MPEG-TS 25 fps");
    }
    // MP4 with a 1/30000 time base and 1001-tick frames (29.97 fps).
    fixture::VideoSpec ntsc;
    ntsc.path = (workDir / "ntsc.mp4").string();
    ntsc.frames = 12;
    ntsc.fpsNum = 30000;
    ntsc.fpsDen = 1001;
    ntsc.timeBaseDen = 30000;
    ntsc.maxBFrames = 0;
    const auto ntscWritten = fixture::writeVideo(ntsc);
    {
        VideoAsset asset(ntsc.path, once);
        expect(asset.info().timeBaseDen % 30000 == 0, "T14 MP4 keeps a 1/30000-based time base (1/" + std::to_string(asset.info().timeBaseDen) + ")");
        expectFrames(asset, ntscWritten, "T14 29.97 fps mp4");
    }
}

void rejectedTimestamps() {
    // A copy of a valid file with one presentation timestamp duplicated (DTS kept increasing).
    fixture::VideoSpec base;
    base.path = (workDir / "dup-source.mkv").string();
    base.frames = 8;
    base.maxBFrames = 0;
    fixture::writeVideo(base);
    const std::string bad = (workDir / "dup-pts.mkv").string();
    AVFormatContext* in = nullptr;
    avformat_open_input(&in, base.path.c_str(), nullptr, nullptr);
    avformat_find_stream_info(in, nullptr);
    AVFormatContext* out = nullptr;
    avformat_alloc_output_context2(&out, nullptr, nullptr, bad.c_str());
    AVStream* st = avformat_new_stream(out, nullptr);
    avcodec_parameters_copy(st->codecpar, in->streams[0]->codecpar);
    st->time_base = in->streams[0]->time_base;
    avio_open(&out->pb, bad.c_str(), AVIO_FLAG_WRITE);
    if (avformat_write_header(out, nullptr) < 0) throw std::runtime_error("cannot write the duplicate-PTS fixture");
    AVPacket* p = av_packet_alloc();
    int64_t previousPts = 0;
    int n = 0;
    while (av_read_frame(in, p) >= 0) {
        if (n == 4) p->pts = p->dts = previousPts; // presented at the same time as frame 3
        previousPts = p->pts;
        av_packet_rescale_ts(p, in->streams[0]->time_base, st->time_base);
        p->stream_index = 0;
        if (av_interleaved_write_frame(out, p) < 0) throw std::runtime_error("the muxer refused packet " + std::to_string(n));
        ++n;
    }
    av_write_trailer(out);
    av_packet_free(&p);
    avio_closep(&out->pb);
    avformat_free_context(out);
    avformat_close_input(&in);
    expect(throws([&] { probeVideo(bad); }, "duplicate presentation timestamp"), "T14 a duplicated PTS is rejected, not silently fixed");
    expect(throws([&] { probeVideo((workDir / "missing.mkv").string()); }, "cannot open"), "a missing file is rejected");
    VideoOptions badPolicy;
    badPolicy.transferPolicy = "linear";
    expect(throws([&] { probeVideo(base.path, badPolicy); }), "unknown transfer policy rejected");
}

void loopSeekAndBounds() {
    fixture::VideoSpec spec;
    spec.path = (workDir / "loop.mkv").string();
    spec.frames = 12;
    spec.fpsNum = 24;
    const auto written = fixture::writeVideo(spec);
    const auto& starts = written.startsNs;
    {
        VideoAsset asset(spec.path); // loop on
        const auto& info = asset.info();
        expect(info.loopLengthNs == written.endNs, "loop length is the end of the last frame");
        // Bounded candidates: give the decoder time, then count.
        std::this_thread::sleep_for(std::chrono::milliseconds(200));
        const auto c = asset.counters();
        expect(c.candidates <= 3 && c.candidateBytes <= 3ull * 320 * 240 * 4, "T26 at most 3 decoded candidates are held (" + std::to_string(c.candidates) + ")");
        // Play through the end into the next loop: the first frame of loop 1 is prefetched.
        for (size_t i = 0; i < starts.size(); ++i) expect(asset.waitFrameAt(0, starts[i], 0, 3000) != nullptr, "loop 0 frame");
        const auto first = asset.waitFrameAt(1, 0, 0, 3000);
        expect(first && first->loopIndex == 1 && first->index == 0 && fixture::readFrameCode(first->rgba.data(), 320, 240) == 0,
               "T17 loop 1 starts at frame 0 with loopIndex 1");
        expect(asset.frameAt(0, starts[5], 0) == nullptr, "T17 frames of an older loop are never returned again");
        // Seek backwards within loop 1 to frame 7, generation 1.
        asset.seek(1, starts[7] + 1, 1);
        const auto sought = asset.waitFrameAt(1, starts[7] + 1, 1, 3000);
        expect(sought && sought->index == 7 && sought->seekGeneration == 1 && fixture::readFrameCode(sought->rgba.data(), 320, 240) == 7,
               "T17 seek decodes up to the target frame (generation 1)");
        expect(asset.frameAt(1, starts[7] + 1, 0) == nullptr, "T17 the old generation gets nothing after a seek");
        const auto c2 = asset.counters();
        expect(c2.seeks == 1 && c2.loopRestarts >= 1 && c2.unknownPtsFrames == 0 && c2.decodeErrors == 0, "seek and loop counters");
        // Seeks to every frame (B-frame references respected: the picture is the right one).
        for (size_t i = 0; i < starts.size(); ++i) {
            asset.seek(2, starts[i], 10 + i);
            const auto f = asset.waitFrameAt(2, starts[i], 10 + i, 3000);
            expect(f && f->index == i && fixture::readFrameCode(f->rgba.data(), 320, 240) == int(i),
                   "T17 seek to frame " + std::to_string(i) + " shows that frame");
        }
    }
    expect(VideoAsset::liveDecoders() == 0, "decoders are released with their asset");
    VideoOptions trim;
    trim.loopTrimLastFrame = true;
    {
        VideoAsset asset(spec.path, trim);
        expect(asset.info().loopLengthNs == starts.back() && asset.info().lastFrameDuration == "trimmed",
               "T17 loop_trim_last_frame: loop length ends where the last frame starts");
        for (size_t i = 0; i + 1 < starts.size(); ++i) asset.waitFrameAt(0, starts[i], 0, 3000);
        const auto last = asset.waitFrameAt(0, starts.back() - 1, 0, 3000);
        expect(last && last->index == starts.size() - 2, "T17 the frame before the trimmed one ends the loop");
        const auto wrap = asset.waitFrameAt(1, 0, 0, 3000);
        expect(wrap && wrap->index == 0 && wrap->loopIndex == 1, "T17 the trimmed last frame is never shown; loop 1 follows");
    }
}

void decodeStall() {
    fixture::VideoSpec spec;
    spec.path = (workDir / "stall.mkv").string();
    spec.frames = 24;
    const auto starts = fixture::writeVideo(spec).startsNs;
    std::mutex m;
    std::condition_variable cv;
    bool stalled = false;
    std::atomic<int> blockedCalls{0};
    VideoOptions options;
    options.beforeDecode = [&] {
        std::unique_lock<std::mutex> lock(m);
        if (stalled) ++blockedCalls;
        cv.wait(lock, [&] { return !stalled; });
    };
    VideoAsset asset(spec.path, options);
    expect(asset.waitFrameAt(0, starts[0], 0, 3000) != nullptr, "first frame before the stall");
    {
        std::lock_guard<std::mutex> lock(m);
        stalled = true;
    }
    // Consume what was decoded ahead; then the decoder is stuck.
    std::shared_ptr<const VideoFrame> lastSeen;
    for (size_t i = 0; i < starts.size(); ++i) {
        auto f = asset.waitFrameAt(0, starts[i], 0, 300);
        if (!f) break;
        lastSeen = f;
    }
    expect(lastSeen && lastSeen->index < 8 && blockedCalls.load() > 0, "T16 a stalled decoder delivers only what was queued (up to frame " +
                                                                          std::to_string(lastSeen ? lastSeen->index : 0) + ")");
    expect(asset.frameAt(0, starts[lastSeen->index + 1], 0) == nullptr, "T16 the next frame is not available during the stall");
    {
        std::lock_guard<std::mutex> lock(m);
        stalled = false;
    }
    cv.notify_all();
    const auto resumed = asset.waitFrameAt(0, starts[lastSeen->index + 1], 0, 3000);
    expect(resumed && resumed->index == lastSeen->index + 1, "T16 after the stall decoding continues with the next frame, none skipped");
}

// The session: the clock holds while the decoder stalls and continues from the held time; a seek
// keeps the old picture until the new one is decoded and commits a new content epoch; loops.
void session() {
    fixture::VideoSpec spec;
    spec.path = (workDir / "session.mkv").string();
    spec.frames = 24; // 1 s at 24 fps
    const auto w = fixture::writeVideo(spec);
    std::mutex m;
    std::condition_variable cv;
    bool stalled = false;
    PlaybackOptions o;
    o.videos = {{"video", spec.path}};
    o.audioBackend = "none";
    o.beforeDecode = [&] {
        std::unique_lock<std::mutex> lock(m);
        cv.wait(lock, [&] { return !stalled; });
    };
    PlaybackSession session(o);
    expect(session.hasVideo() && !session.hasAudio() && session.durationNs() == w.endNs, "session timeline is the video loop length");
    // Drive "cycles" at 30 Hz on a synthetic clock, waiting for the decoder like a real cycle would.
    int64_t now = 5'000 * ms;
    // The synthetic clock runs faster than the decoder thread, so each cycle waits (in wall time,
    // with the synthetic clock stopped) until the decoder has the frame, unless stalled on purpose.
    auto current = [](const MediaSample& x) {
        const auto f = x.firstFrame();
        return f && !x.buffering && f->loopIndex == x.loopIndex && f->startNs <= x.contentTimeNs && x.contentTimeNs < f->endNs;
    };
    auto cycle = [&](int64_t step = 33'333'333) {
        now += step;
        auto x = session.sample(now);
        for (int i = 0; i < 400 && !stalled && !current(x); ++i) {
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
            x = session.sample(now);
        }
        return x;
    };
    auto first = cycle(0);
    for (int i = 0; i < 100 && (first.buffering || !first.firstFrame()); ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
        first = session.sample(now);
    }
    expect(first.firstFrame() && first.firstFrame()->index == 0 && first.playing && first.assets.size() == 1, "first cycle shows frame 0, playing");
    MediaSample s;
    for (int i = 0; i < 6; ++i) s = cycle();
    expect(!s.buffering && s.firstFrame() && fixture::readFrameCode(s.firstFrame()->rgba.data(), 320, 240) == int(s.firstFrame()->index) &&
               s.firstFrame()->startNs <= s.contentTimeNs && s.contentTimeNs < s.firstFrame()->endNs,
           "the frame valid at the clock is shown");
    // T16: stall the decoder; the clock holds once the queued frames run out.
    const uint64_t eventsBefore = session.counters().bufferingEvents;
    {
        std::lock_guard<std::mutex> lock(m);
        stalled = true;
    }
    MediaSample held;
    for (int i = 0; i < 20; ++i) held = cycle();
    const int64_t heldTime = held.contentTimeNs;
    for (int i = 0; i < 10; ++i) s = cycle();
    expect(held.buffering && s.buffering && s.contentTimeNs == heldTime && s.firstFrame() == held.firstFrame(),
           "T16 a decode stall holds content time and the last picture (" + std::to_string(heldTime) + " ns)");
    expect(session.counters().bufferingEvents == eventsBefore + 1, "the stall is one buffering event");
    {
        std::lock_guard<std::mutex> lock(m);
        stalled = false;
    }
    cv.notify_all();
    s = cycle(0);
    for (int i = 0; i < 100 && s.buffering; ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
        s = session.sample(now);
    }
    const int64_t resumedAt = now;
    expect(!s.buffering && s.contentTimeNs == heldTime, "T16 recovery resumes at the held time");
    s = session.sample(resumedAt + 20 * ms);
    expect(s.contentTimeNs == heldTime + 20 * ms, "T16 no catch-up: content advances only from the recovery");
    // Pause / resume.
    session.pause();
    const auto paused = session.sample(resumedAt + 30 * ms);
    const auto stillPaused = session.sample(resumedAt + 900 * ms);
    expect(!paused.playing && stillPaused.contentTimeNs == paused.contentTimeNs && stillPaused.firstFrame() == paused.firstFrame(), "pause holds time and picture");
    session.play();
    const auto resumed = session.sample(resumedAt + 1000 * ms);
    const auto later = session.sample(resumedAt + 1010 * ms);
    expect(resumed.playing && later.contentTimeNs == paused.contentTimeNs + 10 * ms, "resume does not skip the paused interval");
    now = resumedAt + 1010 * ms;
    // T17: seek. The old picture stays until the decoder reaches the target; then a new epoch.
    const uint64_t epoch = later.contentEpoch;
    {
        std::lock_guard<std::mutex> lock(m);
        stalled = true; // keep the seek pending for a moment
    }
    session.seek(w.startsNs[3] + 1);
    const auto pending = cycle();
    expect(pending.firstFrame() == later.firstFrame() || (pending.firstFrame() && pending.firstFrame()->seekGeneration == later.firstFrame()->seekGeneration),
           "T17 the old picture is kept while the seek is pending");
    expect(pending.contentEpoch == epoch && pending.buffering, "T17 the epoch does not change before the seek commits");
    {
        std::lock_guard<std::mutex> lock(m);
        stalled = false;
    }
    cv.notify_all();
    s = cycle(0);
    for (int i = 0; i < 100 && s.buffering; ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
        s = session.sample(now);
    }
    expect(s.firstFrame() && s.firstFrame()->index == 3 && s.contentEpoch == epoch + 1 && s.seekGeneration == 1,
           "T17 the seek commits with frame 3 and content epoch +1");
    // Loop: play past the end; loop index 1 starts at frame 0.
    MediaSample wrap;
    for (int i = 0; i < 60; ++i) {
        wrap = cycle();
        if (wrap.loopIndex == 1) break;
    }
    for (int i = 0; i < 100 && wrap.buffering; ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
        wrap = session.sample(now);
    }
    expect(wrap.loopIndex == 1 && wrap.firstFrame() && wrap.firstFrame()->loopIndex == 1 && wrap.contentEpoch == epoch + 1,
           "T17 the loop continues into loopIndex 1 with the same content epoch");
    expect(session.counters().seekCommits == 1, "one seek commit");
}

} // namespace

int main() {
    try {
        workDir = fs::temp_directory_path() / ("madoverse-media-test-" + std::to_string(::getpid()));
        fs::create_directories(workDir);
        clockRules();
        ptsAndVfr();
        rejectedTimestamps();
        loopSeekAndBounds();
        decodeStall();
        session();
        fs::remove_all(workDir);
    } catch (const std::exception& e) {
        std::cerr << "FAIL after " << checks << " checks: " << e.what() << "\n";
        fs::remove_all(workDir);
        return 1;
    }
    std::cout << "madoverse media: " << checks << " checks passed (clock, T14, T16, T17, bounds, session)\n";
    return 0;
}
