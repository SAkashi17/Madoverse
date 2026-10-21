#include "madoverse/playback.hpp"

#include "madoverse/http.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <iomanip>
#include <optional>
#include <sstream>
#include <stdexcept>
#include <thread>

namespace madoverse {
namespace {

std::string big(uint64_t v) { return '"' + std::to_string(v) + '"'; }
std::string bigSigned(int64_t v) { return '"' + std::to_string(v) + '"'; }

} // namespace

struct PlaybackSession::Impl {
    PlaybackOptions options;
    std::vector<std::pair<std::string, std::unique_ptr<VideoAsset>>> videos;
    std::shared_ptr<const AudioClip> clip;
    std::shared_ptr<const SoundScene> sound;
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
    std::vector<std::shared_ptr<const VideoFrame>> shown; // parallel to videos; all set or all empty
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
                seekTo(clock->at(now).contentTimeNs, now); // re-aligns the decoders' loop count
                break;
            }
            followAudio();
        }
    }

    void seekTo(int64_t t, int64_t now) {
        const uint64_t generation = clock->seek(std::clamp<int64_t>(t, 0, clock->durationNs() - 1), now);
        const auto pos = clock->at(now);
        for (auto& [id, v] : videos) v->seek(pos.loopIndex, pos.contentTimeNs, generation);
    }

    void endBuffering(int64_t now) {
        buffering = false;
        counters.bufferingNs += now - bufferingSince;
    }

    void fill(MediaSample& out) const {
        for (size_t i = 0; i < videos.size(); ++i) {
            out.frames.emplace_back(videos[i].first, shown.empty() ? nullptr : shown[i]);
            if (shown.empty() || !shown[i]) continue;
            const auto& info = videos[i].second->info();
            const auto& f = shown[i];
            out.assets.push_back({videos[i].first, f->pts, info.timeBaseNum, info.timeBaseDen, f->index, f->loopIndex, f->startNs, f->endNs});
        }
    }
};

PlaybackSession::PlaybackSession(PlaybackOptions options) : impl_(std::make_unique<Impl>()) {
    auto& p = *impl_;
    p.options = std::move(options);
    p.volumeDb = p.options.volumeDb;
    p.muted = p.options.muted;
    p.loop = p.options.loop;
    // Without media the session is the clock alone (SPEC F55: procedural motion of a pack without
    // video still needs content time); its timeline length must then be given.
    if (p.options.videos.empty() && p.options.audioPath.empty() && p.options.durationNs <= 0)
        throw std::invalid_argument("playback needs a video, an audio file or a timeline length");
    uint64_t audioBytes = 0;
    if (!p.options.audioPath.empty()) {
        p.clip = std::make_shared<AudioClip>(loadAudioClip(p.options.audioPath, 48000, p.options.maxMediaBytes / 2));
        audioBytes = p.clip->samples.size() * sizeof(float);
    }
    for (const auto& [id, path] : p.options.videos) {
        VideoOptions v;
        v.loop = true; // decoding always prefetches the next pass; the clock decides whether it is shown
        v.loopTrimLastFrame = p.options.loopTrimLastFrame;
        v.transferPolicy = p.options.transferPolicy;
        v.maxCandidates = p.options.maxCandidates;
        v.maxCandidateBytes = (p.options.maxMediaBytes - audioBytes) / p.options.videos.size();
        v.beforeDecode = p.options.beforeDecode;
        p.videos.emplace_back(id, std::make_unique<VideoAsset>(path, v));
    }
    int64_t duration = p.options.durationNs;
    if (duration <= 0 && p.videos.empty() && !p.clip) throw std::invalid_argument("a sound mix without media needs a timeline length");
    if (duration <= 0) duration = !p.videos.empty() ? p.videos.front().second->info().loopLengthNs : p.clip->durationNs();
    p.clock.emplace(duration, p.loop);
    p.sound = p.options.sound;
    if (p.clip && p.sound) throw std::invalid_argument("playback takes one audio file or a sound mix, not both");
    if (p.clip || p.sound) {
        if (p.options.audioBackend == "none") p.audioState = "disabled";
        else {
            p.renderer = p.sound ? std::make_shared<AudioRenderer>(std::static_pointer_cast<const AudioSignal>(p.sound), 48000)
                                 : std::make_shared<AudioRenderer>(p.clip, 48000);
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
    if (!p.videos.empty()) {
        const auto pos = p.clock->at(now);
        std::vector<std::shared_ptr<const VideoFrame>> fresh;
        for (auto& [id, v] : p.videos) {
            auto f = v->frameAt(pos.loopIndex, pos.contentTimeNs, p.clock->seekGeneration());
            if (!f) break;
            fresh.push_back(std::move(f));
        }
        if (fresh.size() == p.videos.size()) {
            if (p.buffering) {
                p.endBuffering(now);
                if (p.userPlaying) {
                    p.clock->play(now); // continue from the held time (SPEC 11.5)
                    p.followAudio();
                }
            }
            if (p.shown != fresh) {
                if (!p.shown.empty() && fresh.front()->seekGeneration != p.shown.front()->seekGeneration) {
                    ++p.contentEpoch; // the seek commits on this cycle, on every surface
                    ++p.counters.seekCommits;
                }
                p.shown = std::move(fresh);
                out.newFrame = true;
                ++p.counters.newFrames;
            }
        } else {
            bool stale = p.shown.empty();
            for (const auto& s : p.shown)
                stale = stale || s->seekGeneration != p.clock->seekGeneration() || s->loopIndex != pos.loopIndex ||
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
    }
    const auto pos = p.clock->at(now);
    out.contentTimeNs = pos.contentTimeNs;
    out.loopIndex = pos.loopIndex;
    out.ended = pos.ended;
    out.playing = p.userPlaying;
    out.buffering = out.buffering || p.buffering;
    out.contentEpoch = p.contentEpoch;
    out.seekGeneration = p.clock->seekGeneration();
    p.fill(out);
    p.last = out;
    p.last.frames.clear();
    return out;
}

void PlaybackSession::noteReplayed(const MediaSample& sample) {
    impl_->last = sample;
    impl_->last.frames.clear();
}

MediaSample PlaybackSession::replay(uint64_t loopIndex, int64_t contentTimeNs, int timeoutMs) {
    auto& p = *impl_;
    ++p.counters.samples;
    MediaSample out;
    out.active = true;
    out.contentTimeNs = contentTimeNs;
    out.loopIndex = loopIndex;
    out.contentEpoch = p.contentEpoch;
    if (!p.videos.empty()) {
        // Recorded times only move forward within a loop; anything else needs a seek.
        const bool backwards = !p.shown.empty() && (loopIndex < p.shown.front()->loopIndex ||
                                                    (loopIndex == p.shown.front()->loopIndex && contentTimeNs < p.shown.front()->startNs));
        const bool otherLoop = p.shown.empty() || p.shown.front()->loopIndex != loopIndex;
        auto fetch = [&] {
            std::vector<std::shared_ptr<const VideoFrame>> fresh;
            for (auto& [id, v] : p.videos) {
                auto f = v->waitFrameAt(loopIndex, contentTimeNs, p.replayGeneration, timeoutMs);
                if (!f) return std::vector<std::shared_ptr<const VideoFrame>>{};
                fresh.push_back(std::move(f));
            }
            return fresh;
        };
        auto seekAll = [&] {
            ++p.replayGeneration;
            for (auto& [id, v] : p.videos) v->seek(loopIndex, contentTimeNs, p.replayGeneration);
        };
        if (backwards) seekAll();
        auto fresh = fetch();
        if (fresh.empty() && otherLoop && !backwards) {
            seekAll();
            fresh = fetch();
        }
        const bool got = !fresh.empty();
        if (got && fresh != p.shown) {
            p.shown = std::move(fresh);
            out.newFrame = true;
            ++p.counters.newFrames;
        }
        out.buffering = !got;
    }
    p.fill(out);
    p.last = out;
    p.last.frames.clear();
    return out;
}

bool PlaybackSession::waitFirstFrames(int timeoutMs) {
    for (auto& [id, v] : impl_->videos)
        if (!v->waitFrameAt(0, 0, 0, timeoutMs)) return false;
    return true;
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
void PlaybackSession::setAudioTransition(double target, double rampMs) {
    if (impl_->renderer) impl_->renderer->setTransition(target, rampMs);
}

bool PlaybackSession::hasVideo() const { return !impl_->videos.empty(); }
bool PlaybackSession::hasAudio() const { return impl_->clip != nullptr || impl_->sound != nullptr; }
std::map<std::string, VideoInfo> PlaybackSession::videoInfos() const {
    std::map<std::string, VideoInfo> out;
    for (const auto& [id, v] : impl_->videos) out[id] = v->info();
    return out;
}
const VideoInfo* PlaybackSession::firstVideo() const { return impl_->videos.empty() ? nullptr : &impl_->videos.front().second->info(); }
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
    out << "{\"clock_only\":" << (p.videos.empty() && !p.clip && !p.sound ? "true" : "false") << ",\"playing\":" << (s.playing ? "true" : "false")
        << ",\"buffering\":" << (s.buffering ? "true" : "false")
        << ",\"ended\":" << (s.ended ? "true" : "false") << ",\"loop\":" << (loop() ? "true" : "false")
        << ",\"content_time_ns\":" << bigSigned(s.contentTimeNs) << ",\"duration_ns\":" << bigSigned(p.clock->durationNs())
        << ",\"loop_index\":" << big(s.loopIndex) << ",\"content_epoch\":" << big(s.contentEpoch) << ",\"seek_generation\":" << big(s.seekGeneration)
        << ",\"samples\":" << p.counters.samples << ",\"new_frames\":" << p.counters.newFrames << ",\"buffering_events\":" << p.counters.bufferingEvents
        << ",\"buffering_ms\":" << p.counters.bufferingNs / 1'000'000 << ",\"late_samples\":" << p.counters.lateSamples
        << ",\"seek_commits\":" << p.counters.seekCommits << ",\"live_decoders\":" << VideoAsset::liveDecoders() << ",\"videos\":{";
    bool first = true;
    for (const auto& [id, v] : p.videos) {
        const auto& i = v->info();
        const auto c = v->counters();
        out << (first ? "" : ",") << jsonQuote(id) << ":{\"path\":" << jsonQuote(i.path) << ",\"container\":" << jsonQuote(i.container)
            << ",\"codec\":" << jsonQuote(i.codec) << ",\"pixel_format\":" << jsonQuote(i.pixelFormat) << ",\"size\":[" << i.width << ','
            << i.height << "],\"sar\":\"" << i.sarNum << ':' << i.sarDen << "\",\"rotation_degrees\":" << i.rotationDegrees
            << ",\"display_aspect\":" << i.displayAspect << ",\"time_base\":\"" << i.timeBaseNum << '/' << i.timeBaseDen
            << "\",\"frames\":" << i.framePts.size() << ",\"average_fps\":" << i.averageFps
            << ",\"variable_frame_rate\":" << (i.variableFrameRate ? "true" : "false") << ",\"timestamp_rule\":" << jsonQuote(i.timestampRule)
            << ",\"last_frame_duration\":" << jsonQuote(i.lastFrameDuration) << ",\"loop_length_ns\":" << bigSigned(i.loopLengthNs)
            << ",\"matrix\":" << jsonQuote(i.matrix) << ",\"range\":" << jsonQuote(i.range) << ",\"primaries\":" << jsonQuote(i.primaries)
            << ",\"transfer\":" << jsonQuote(i.transfer) << ",\"matrix_used\":" << jsonQuote(i.matrixUsed) << ",\"range_used\":" << jsonQuote(i.rangeUsed)
            << ",\"transfer_used\":" << jsonQuote(i.transferUsed) << ",\"warnings\":[";
        for (size_t k = 0; k < i.warnings.size(); ++k) out << (k ? "," : "") << jsonQuote(i.warnings[k]);
        out << "],\"decoder\":{\"decoded\":" << c.decodedFrames << ",\"queued\":" << c.queuedFrames << ",\"discarded\":" << c.discardedFrames
            << ",\"preroll\":" << c.prerollFrames << ",\"missing\":" << c.missingFrames << ",\"early\":" << c.earlyFrames
            << ",\"unknown_pts\":" << c.unknownPtsFrames << ",\"best_effort\":" << c.bestEffortFrames << ",\"seeks\":" << c.seeks
            << ",\"loop_restarts\":" << c.loopRestarts << ",\"errors\":" << c.decodeErrors << ",\"candidates\":" << c.candidates
            << ",\"max_candidates\":" << p.options.maxCandidates << ",\"candidate_bytes\":" << c.candidateBytes << ",\"last_error\":" << jsonQuote(c.lastError)
            << "}}";
        first = false;
    }
    out << '}';
    if (p.clip || p.sound) {
        out << ",\"audio\":{";
        if (p.clip)
            out << "\"path\":" << jsonQuote(p.clip->path) << ",\"codec\":" << jsonQuote(p.clip->codec) << ",\"source_rate\":" << p.clip->sourceRate
                << ",\"source_channels\":" << p.clip->sourceChannels << ",\"duration_ns\":" << bigSigned(p.clip->durationNs()) << ',';
        else {
            // The mix (SPEC 6.8): beds with their gain now, and the point-source events of the last
            // 30 s and the next second at the motion time (loops included, as the sound uses).
            const double t = (double(s.loopIndex) * double(p.clock->durationNs()) + double(s.contentTimeNs)) * 1e-9;
            out << "\"mix\":{\"motion_time_s\":" << std::setprecision(12) << t << std::setprecision(6) << ",\"beds\":[";
            for (size_t b = 0; b < p.sound->spec().beds.size(); ++b) {
                const auto& bed = p.sound->spec().beds[b];
                out << (b ? "," : "") << "{\"id\":" << jsonQuote(bed.id) << ",\"enabled\":" << (bed.enabled ? "true" : "false")
                    << ",\"gain_db\":" << p.sound->bedGainDb(b, t) << '}';
            }
            out << "],\"events\":[";
            const auto events = p.sound->events(std::max(0.0, t - 30), t + 1);
            for (size_t k = 0; k < events.size(); ++k) {
                const auto& e = events[k];
                out << (k ? "," : "") << "{\"source\":" << jsonQuote(e.sourceId) << ",\"asset\":" << jsonQuote(e.assetId) << ",\"slot\":" << e.slot
                    << ",\"start_s\":" << std::setprecision(12) << e.startS << std::setprecision(6) << ",\"duration_s\":" << e.durationS
                    << ",\"azimuth_deg\":" << e.azimuthDeg << ",\"elevation_deg\":" << e.elevationDeg << ",\"distance_m\":" << e.distanceM
                    << ",\"gain_db\":" << e.gainDb << '}';
            }
            out << "]},";
        }
        out << "\"state\":" << jsonQuote(p.audioState) << ",\"error\":" << jsonQuote(p.audioError) << ",\"volume_db\":" << volumeDb()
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
