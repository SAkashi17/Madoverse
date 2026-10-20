#include "madoverse/playback.hpp"

#include "madoverse/http.hpp"

#include <cmath>
#include <iomanip>
#include <optional>
#include <sstream>
#include <stdexcept>

namespace madoverse {
namespace {

std::string big(uint64_t v) { return '"' + std::to_string(v) + '"'; }
std::string bigSigned(int64_t v) { return '"' + std::to_string(v) + '"'; }

} // namespace

struct PlaybackSession::Impl {
    PlaybackOptions options;
    std::unique_ptr<VideoAsset> video;
    std::shared_ptr<const AudioClip> clip;
    std::shared_ptr<AudioRenderer> renderer;
    std::unique_ptr<AudioOutput> output;
    std::string audioState = "none", audioError;
    std::optional<PlaybackClock> clock;

    mutable std::mutex mutex; // commands and settings shared with other threads
    struct Command {
        enum Kind { play, pause, seek, loop } kind;
        int64_t value = 0;
    };
    std::deque<Command> commands;
    double volumeDb = -6;
    bool muted = false, loop = true;

    // Render-thread state.
    bool userPlaying = false, buffering = false;
    int64_t bufferingSince = 0;
    uint64_t contentEpoch = 1;
    std::shared_ptr<const VideoFrame> shown;
    uint64_t replayGeneration = 0;
    PlaybackCounters counters;
    MediaSample last; // for status

    void followAudio() {
        if (renderer && clock) renderer->follow(*clock);
    }

    void apply(int64_t now) {
        std::deque<Command> pending;
        {
            std::lock_guard<std::mutex> lock(mutex);
            pending.swap(commands);
        }
        for (const auto& c : pending) {
            switch (c.kind) {
            case Command::play:
                userPlaying = true;
                if (!buffering) clock->play(now);
                break;
            case Command::pause:
                userPlaying = false;
                clock->pause(now);
                if (buffering) endBuffering(now);
                break;
            case Command::seek: seekTo(c.value, now); break;
            case Command::loop:
                clock->setLoop(c.value != 0, now);
                seekTo(clock->at(now).contentTimeNs, now); // re-aligns the decoder's loop count
                break;
            }
            followAudio();
        }
    }

    void seekTo(int64_t t, int64_t now) {
        const uint64_t generation = clock->seek(std::clamp<int64_t>(t, 0, clock->durationNs() - 1), now);
        if (video) video->seek(clock->at(now).loopIndex, clock->at(now).contentTimeNs, generation);
    }

    void endBuffering(int64_t now) {
        buffering = false;
        counters.bufferingNs += now - bufferingSince;
    }
};

PlaybackSession::PlaybackSession(PlaybackOptions options) : impl_(std::make_unique<Impl>()) {
    auto& p = *impl_;
    p.options = std::move(options);
    p.volumeDb = p.options.volumeDb;
    p.muted = p.options.muted;
    p.loop = p.options.loop;
    if (p.options.videoPath.empty() && p.options.audioPath.empty()) throw std::invalid_argument("playback needs a video or an audio file");
    uint64_t audioBytes = 0;
    if (!p.options.audioPath.empty()) {
        p.clip = std::make_shared<AudioClip>(loadAudioClip(p.options.audioPath, 48000, p.options.maxMediaBytes / 2));
        audioBytes = p.clip->samples.size() * sizeof(float);
    }
    if (!p.options.videoPath.empty()) {
        VideoOptions v;
        v.loop = true; // decoding always prefetches the next pass; the clock decides whether it is shown
        v.loopTrimLastFrame = p.options.loopTrimLastFrame;
        v.transferPolicy = p.options.transferPolicy;
        v.maxCandidates = p.options.maxCandidates;
        v.maxCandidateBytes = p.options.maxMediaBytes - audioBytes;
        v.beforeDecode = p.options.beforeDecode;
        p.video = std::make_unique<VideoAsset>(p.options.videoPath, v);
    }
    const int64_t duration = p.video ? p.video->info().loopLengthNs : p.clip->durationNs();
    p.clock.emplace(duration, p.loop);
    if (p.clip) {
        if (p.options.audioBackend == "none") p.audioState = "disabled";
        else {
            p.renderer = std::make_shared<AudioRenderer>(p.clip, 48000);
            p.renderer->setGain(p.volumeDb, p.muted);
            try {
                p.output = std::make_unique<AudioOutput>(p.renderer, p.options.audioBackend);
                p.audioState = "running";
            } catch (const std::exception& e) {
                p.audioState = "unavailable"; // video keeps playing; the reason is in the status
                p.audioError = e.what();
                p.renderer.reset();
            }
        }
    }
    p.userPlaying = p.options.startPlaying;
}

PlaybackSession::~PlaybackSession() {
    impl_->output.reset(); // stop the device before the renderer and clip go
}

MediaSample PlaybackSession::sample(int64_t now) {
    auto& p = *impl_;
    if (p.counters.samples == 0 && p.userPlaying) {
        p.clock->play(now);
        p.followAudio();
    }
    ++p.counters.samples;
    p.apply(now);
    MediaSample out;
    out.active = true;
    if (p.video) {
        auto pos = p.clock->at(now);
        auto f = p.video->frameAt(pos.loopIndex, pos.contentTimeNs, p.clock->seekGeneration());
        if (f) {
            if (p.buffering) {
                p.endBuffering(now);
                if (p.userPlaying) {
                    p.clock->play(now); // continue from the held time (SPEC 11.5)
                    p.followAudio();
                }
            }
            if (f != p.shown) {
                if (p.shown && f->seekGeneration != p.shown->seekGeneration) {
                    ++p.contentEpoch; // the seek commits on this cycle, on every surface
                    ++p.counters.seekCommits;
                }
                p.shown = f;
                out.newFrame = true;
                ++p.counters.newFrames;
            }
        } else {
            const auto& s = p.shown;
            const bool stale = !s || s->seekGeneration != p.clock->seekGeneration() || s->loopIndex != pos.loopIndex ||
                               s->endNs + p.options.bufferingGraceNs <= pos.contentTimeNs;
            if (stale) {
                out.buffering = true;
                if (!p.buffering && p.clock->playing()) {
                    p.buffering = true;
                    p.bufferingSince = now;
                    ++p.counters.bufferingEvents;
                    p.clock->pause(now); // hold the content time; the eye keeps updating
                    p.followAudio();
                }
            } else ++p.counters.lateSamples;
        }
        out.frame = p.shown;
    }
    const auto pos = p.clock->at(now);
    out.contentTimeNs = pos.contentTimeNs;
    out.loopIndex = pos.loopIndex;
    out.ended = pos.ended;
    out.playing = p.userPlaying;
    out.buffering = out.buffering || p.buffering;
    out.contentEpoch = p.contentEpoch;
    out.seekGeneration = p.clock->seekGeneration();
    if (out.frame) {
        const auto& info = p.video->info();
        out.assets.push_back({"video", out.frame->pts, info.timeBaseNum, info.timeBaseDen, out.frame->index, out.frame->loopIndex,
                              out.frame->startNs, out.frame->endNs});
    }
    p.last = out;
    p.last.frame.reset();
    return out;
}

MediaSample PlaybackSession::replay(uint64_t loopIndex, int64_t contentTimeNs, int timeoutMs) {
    auto& p = *impl_;
    ++p.counters.samples;
    MediaSample out;
    out.active = true;
    out.contentTimeNs = contentTimeNs;
    out.loopIndex = loopIndex;
    out.contentEpoch = p.contentEpoch;
    if (p.video) {
        // Recorded times only move forward within a loop; anything else needs a seek.
        const auto& s = p.shown;
        if (s && (loopIndex < s->loopIndex || (loopIndex == s->loopIndex && contentTimeNs < s->startNs)))
            p.video->seek(loopIndex, contentTimeNs, ++p.replayGeneration);
        auto f = p.video->waitFrameAt(loopIndex, contentTimeNs, p.replayGeneration, timeoutMs);
        if (!f && (!s || s->loopIndex != loopIndex)) {
            p.video->seek(loopIndex, contentTimeNs, ++p.replayGeneration);
            f = p.video->waitFrameAt(loopIndex, contentTimeNs, p.replayGeneration, timeoutMs);
        }
        if (f && f != p.shown) {
            p.shown = f;
            out.newFrame = true;
            ++p.counters.newFrames;
        }
        out.buffering = !f;
        out.frame = p.shown;
        if (out.frame) {
            const auto& info = p.video->info();
            out.assets.push_back({"video", out.frame->pts, info.timeBaseNum, info.timeBaseDen, out.frame->index, out.frame->loopIndex,
                                  out.frame->startNs, out.frame->endNs});
        }
    }
    p.last = out;
    p.last.frame.reset();
    return out;
}

void PlaybackSession::play() {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    impl_->commands.push_back({Impl::Command::play, 0});
}
void PlaybackSession::pause() {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    impl_->commands.push_back({Impl::Command::pause, 0});
}
void PlaybackSession::seek(int64_t t) {
    if (t < 0 || t >= durationNs()) throw std::invalid_argument("seek outside the timeline");
    std::lock_guard<std::mutex> lock(impl_->mutex);
    impl_->commands.push_back({Impl::Command::seek, t});
}
void PlaybackSession::setLoop(bool loop) {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    if (impl_->loop == loop) return;
    impl_->loop = loop;
    impl_->commands.push_back({Impl::Command::loop, loop ? 1 : 0});
}
void PlaybackSession::setVolume(double db) {
    if (!std::isfinite(db) || db < -60 || db > 0) throw std::invalid_argument("volume_db must be -60..0");
    std::lock_guard<std::mutex> lock(impl_->mutex);
    impl_->volumeDb = db;
    if (impl_->renderer) impl_->renderer->setGain(db, impl_->muted);
}
void PlaybackSession::setMuted(bool muted) {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    impl_->muted = muted;
    if (impl_->renderer) impl_->renderer->setGain(impl_->volumeDb, muted);
}

bool PlaybackSession::hasVideo() const { return impl_->video != nullptr; }
bool PlaybackSession::hasAudio() const { return impl_->clip != nullptr; }
const VideoInfo* PlaybackSession::videoInfo() const { return impl_->video ? &impl_->video->info() : nullptr; }
int64_t PlaybackSession::durationNs() const { return impl_->clock->durationNs(); }
double PlaybackSession::volumeDb() const {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    return impl_->volumeDb;
}
bool PlaybackSession::muted() const {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    return impl_->muted;
}
bool PlaybackSession::loop() const {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    return impl_->loop;
}
std::string PlaybackSession::audioState() const { return impl_->audioState; }
PlaybackCounters PlaybackSession::counters() const { return impl_->counters; }

// Called on the render thread (status snapshots are built there).
std::string PlaybackSession::statusJson(int64_t) const {
    const auto& p = *impl_;
    std::ostringstream out;
    out << std::setprecision(6);
    const auto& s = p.last;
    out << "{\"playing\":" << (s.playing ? "true" : "false") << ",\"buffering\":" << (s.buffering ? "true" : "false")
        << ",\"ended\":" << (s.ended ? "true" : "false") << ",\"loop\":" << (loop() ? "true" : "false")
        << ",\"content_time_ns\":" << bigSigned(s.contentTimeNs) << ",\"duration_ns\":" << bigSigned(p.clock->durationNs())
        << ",\"loop_index\":" << big(s.loopIndex) << ",\"content_epoch\":" << big(s.contentEpoch) << ",\"seek_generation\":" << big(s.seekGeneration)
        << ",\"samples\":" << p.counters.samples << ",\"new_frames\":" << p.counters.newFrames << ",\"buffering_events\":" << p.counters.bufferingEvents
        << ",\"buffering_ms\":" << p.counters.bufferingNs / 1'000'000 << ",\"late_samples\":" << p.counters.lateSamples
        << ",\"seek_commits\":" << p.counters.seekCommits;
    if (p.video) {
        const auto& i = p.video->info();
        const auto c = p.video->counters();
        out << ",\"video\":{\"path\":" << jsonQuote(i.path) << ",\"container\":" << jsonQuote(i.container) << ",\"codec\":" << jsonQuote(i.codec)
            << ",\"pixel_format\":" << jsonQuote(i.pixelFormat) << ",\"size\":[" << i.width << ',' << i.height << "],\"sar\":\"" << i.sarNum << ':'
            << i.sarDen << "\",\"rotation_degrees\":" << i.rotationDegrees << ",\"display_aspect\":" << i.displayAspect << ",\"time_base\":\""
            << i.timeBaseNum << '/' << i.timeBaseDen << "\",\"frames\":" << i.framePts.size() << ",\"average_fps\":" << i.averageFps
            << ",\"variable_frame_rate\":" << (i.variableFrameRate ? "true" : "false") << ",\"timestamp_rule\":" << jsonQuote(i.timestampRule)
            << ",\"last_frame_duration\":" << jsonQuote(i.lastFrameDuration) << ",\"loop_length_ns\":" << bigSigned(i.loopLengthNs)
            << ",\"matrix\":" << jsonQuote(i.matrix) << ",\"range\":" << jsonQuote(i.range) << ",\"primaries\":" << jsonQuote(i.primaries)
            << ",\"transfer\":" << jsonQuote(i.transfer) << ",\"matrix_used\":" << jsonQuote(i.matrixUsed) << ",\"range_used\":" << jsonQuote(i.rangeUsed)
            << ",\"transfer_used\":" << jsonQuote(i.transferUsed) << ",\"warnings\":[";
        for (size_t k = 0; k < i.warnings.size(); ++k) out << (k ? "," : "") << jsonQuote(i.warnings[k]);
        out << "],\"decoder\":{\"live_decoders\":" << VideoAsset::liveDecoders() << ",\"decoded\":" << c.decodedFrames << ",\"queued\":" << c.queuedFrames
            << ",\"discarded\":" << c.discardedFrames << ",\"preroll\":" << c.prerollFrames << ",\"missing\":" << c.missingFrames
            << ",\"early\":" << c.earlyFrames << ",\"unknown_pts\":" << c.unknownPtsFrames << ",\"best_effort\":" << c.bestEffortFrames
            << ",\"seeks\":" << c.seeks << ",\"loop_restarts\":" << c.loopRestarts << ",\"errors\":" << c.decodeErrors
            << ",\"candidates\":" << c.candidates << ",\"max_candidates\":" << p.options.maxCandidates << ",\"candidate_bytes\":" << c.candidateBytes
            << ",\"last_error\":" << jsonQuote(c.lastError) << "}}";
    }
    if (p.clip) {
        out << ",\"audio\":{\"path\":" << jsonQuote(p.clip->path) << ",\"codec\":" << jsonQuote(p.clip->codec) << ",\"source_rate\":" << p.clip->sourceRate
            << ",\"source_channels\":" << p.clip->sourceChannels << ",\"duration_ns\":" << bigSigned(p.clip->durationNs())
            << ",\"state\":" << jsonQuote(p.audioState) << ",\"error\":" << jsonQuote(p.audioError) << ",\"volume_db\":" << volumeDb()
            << ",\"muted\":" << (muted() ? "true" : "false");
        if (p.output) {
            const AudioStats a = p.renderer->stats();
            out << ",\"backend\":" << jsonQuote(p.output->backendName()) << ",\"device\":" << jsonQuote(p.output->deviceName())
                << ",\"latency_ms\":" << p.output->latencyNs() / 1e6 << ",\"callbacks\":" << a.callbacks << ",\"frames\":" << a.framesRendered
                << ",\"drift_ms\":" << a.lastDriftMs << ",\"drift_abs_p50_ms\":" << a.driftAbsP50Ms << ",\"drift_abs_p95_ms\":" << a.driftAbsP95Ms
                << ",\"drift_abs_max_ms\":" << a.driftAbsMaxMs << ",\"rate_trim\":" << a.rateTrim << ",\"rate_trims\":" << a.rateTrims
                << ",\"recues\":" << a.recues << ",\"seek_crossfades\":" << a.seekCrossfades << ",\"loop_crossfades\":" << a.loopCrossfades
                << ",\"envelope\":" << a.envelope;
        }
        out << '}';
    }
    out << '}';
    return out.str();
}

namespace {
const char* kMediaHeader = "schema_version,cycle,render_ns,frame_set_id,playing,buffering,content_time_ns,loop_index,content_epoch,"
                           "seek_generation,video_frame_index,video_pts,video_loop_index,video_start_ns,video_end_ns";

int64_t field(const std::string& text, const std::string& path, size_t line) {
    size_t used = 0;
    int64_t v = 0;
    try {
        v = std::stoll(text, &used);
    } catch (...) {
        used = 0;
    }
    if (used == 0 || used != text.size()) throw std::runtime_error(path + " line " + std::to_string(line) + ": invalid number " + text);
    return v;
}
} // namespace

MediaLog::MediaLog(const std::string& path) : out_(path, std::ios::out | std::ios::trunc) {
    if (!out_) throw std::runtime_error("cannot create log: " + path);
    out_ << kMediaHeader << '\n';
}

void MediaLog::write(const MediaRecord& r) {
    out_ << 1 << ',' << r.cycle << ',' << r.renderNs << ',' << r.frameSetId << ',' << (r.playing ? 1 : 0) << ',' << (r.buffering ? 1 : 0) << ','
         << r.contentTimeNs << ',' << r.loopIndex << ',' << r.contentEpoch << ',' << r.seekGeneration << ',' << r.frameIndex << ',' << r.pts << ','
         << r.frameLoopIndex << ',' << r.frameStartNs << ',' << r.frameEndNs << '\n';
}

std::vector<MediaRecord> readMediaLog(const std::string& path) {
    std::ifstream in(path);
    if (!in) throw std::runtime_error("cannot read log: " + path);
    std::string line;
    if (!std::getline(in, line) || line != kMediaHeader) throw std::runtime_error("unsupported media log header in " + path);
    std::vector<MediaRecord> out;
    size_t number = 1;
    while (std::getline(in, line)) {
        ++number;
        if (line.empty()) continue;
        std::vector<int64_t> f;
        std::stringstream fields(line);
        std::string item;
        while (std::getline(fields, item, ',')) f.push_back(field(item, path, number));
        if (f.size() != 15 || f[0] != 1) throw std::runtime_error(path + " line " + std::to_string(number) + ": schema or field count");
        MediaRecord r;
        r.cycle = uint64_t(f[1]);
        r.renderNs = f[2];
        r.frameSetId = uint64_t(f[3]);
        r.playing = f[4] != 0;
        r.buffering = f[5] != 0;
        r.contentTimeNs = f[6];
        r.loopIndex = uint64_t(f[7]);
        r.contentEpoch = uint64_t(f[8]);
        r.seekGeneration = uint64_t(f[9]);
        r.frameIndex = f[10];
        r.pts = f[11];
        r.frameLoopIndex = uint64_t(f[12]);
        r.frameStartNs = f[13];
        r.frameEndNs = f[14];
        out.push_back(r);
    }
    return out;
}

} // namespace madoverse
