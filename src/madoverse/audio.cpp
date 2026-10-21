#include "madoverse/audio.hpp"

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/channel_layout.h>
#include <libswresample/swresample.h>
}

#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace madoverse {
namespace {

void check(int code, const std::string& what) {
    if (code < 0) {
        char text[256];
        av_strerror(code, text, sizeof(text));
        throw std::runtime_error(what + ": " + text);
    }
}

double percentile(std::vector<double> v, double q) {
    if (v.empty()) return 0;
    std::sort(v.begin(), v.end());
    return v[std::min(v.size() - 1, size_t(std::ceil(q * double(v.size()))) - (q > 0 ? 1 : 0))];
}

} // namespace

AudioClip loadAudioClip(const std::string& path, int sampleRate, uint64_t maxBytes) {
    AVFormatContext* format = nullptr;
    check(avformat_open_input(&format, path.c_str(), nullptr, nullptr), "cannot open audio " + path);
    struct Closer {
        AVFormatContext** f;
        AVCodecContext* c = nullptr;
        SwrContext* swr = nullptr;
        AVPacket* p = nullptr;
        AVFrame* fr = nullptr;
        ~Closer() {
            av_frame_free(&fr);
            av_packet_free(&p);
            swr_free(&swr);
            avcodec_free_context(&c);
            avformat_close_input(f);
        }
    } closer{&format};
    check(avformat_find_stream_info(format, nullptr), "cannot read stream information of " + path);
    const AVCodec* codec = nullptr;
    const int stream = av_find_best_stream(format, AVMEDIA_TYPE_AUDIO, -1, -1, &codec, 0);
    check(stream, "no audio stream in " + path);
    if (!codec) throw std::runtime_error("no decoder for the audio of " + path);
    closer.c = avcodec_alloc_context3(codec);
    check(avcodec_parameters_to_context(closer.c, format->streams[stream]->codecpar), "audio decoder parameters");
    check(avcodec_open2(closer.c, codec, nullptr), "cannot open the audio decoder");
    AudioClip clip;
    clip.path = path;
    clip.sampleRate = sampleRate;
    clip.codec = avcodec_get_name(codec->id);
    clip.sourceRate = closer.c->sample_rate;
    clip.sourceChannels = closer.c->ch_layout.nb_channels;
    AVChannelLayout stereo = AV_CHANNEL_LAYOUT_STEREO;
    AVChannelLayout source;
    if (closer.c->ch_layout.order == AV_CHANNEL_ORDER_UNSPEC) av_channel_layout_default(&source, closer.c->ch_layout.nb_channels);
    else check(av_channel_layout_copy(&source, &closer.c->ch_layout), "channel layout");
    check(swr_alloc_set_opts2(&closer.swr, &stereo, AV_SAMPLE_FMT_FLT, sampleRate, &source, closer.c->sample_fmt, closer.c->sample_rate, 0, nullptr),
          "resampler");
    // A mono source plays at its own level in both channels (swresample's default is -3 dB each).
    if (source.nb_channels == 1) {
        const double unity[2] = {1.0, 1.0};
        check(swr_set_matrix(closer.swr, unity, 1), "mono to stereo matrix");
    }
    av_channel_layout_uninit(&source);
    check(swr_init(closer.swr), "resampler init");
    closer.p = av_packet_alloc();
    closer.fr = av_frame_alloc();
    std::vector<float> chunk;
    auto append = [&](const uint8_t** data, int count) {
        const int capacity = swr_get_out_samples(closer.swr, count);
        if (capacity <= 0) return;
        chunk.resize(size_t(capacity) * 2);
        uint8_t* out[1] = {reinterpret_cast<uint8_t*>(chunk.data())};
        const int got = swr_convert(closer.swr, out, capacity, data, count);
        check(got, "resample");
        if ((clip.samples.size() + size_t(got) * 2) * sizeof(float) > maxBytes)
            throw std::runtime_error("decoded audio exceeds the media byte budget (" + std::to_string(maxBytes) + " bytes): " + path);
        clip.samples.insert(clip.samples.end(), chunk.begin(), chunk.begin() + got * 2);
    };
    auto drain = [&] {
        while (avcodec_receive_frame(closer.c, closer.fr) >= 0) {
            append(const_cast<const uint8_t**>(closer.fr->extended_data), closer.fr->nb_samples);
            av_frame_unref(closer.fr);
        }
    };
    while (av_read_frame(format, closer.p) >= 0) {
        if (closer.p->stream_index == stream && avcodec_send_packet(closer.c, closer.p) >= 0) drain();
        av_packet_unref(closer.p);
    }
    avcodec_send_packet(closer.c, nullptr);
    drain();
    append(nullptr, 0); // flush the resampler
    if (clip.samples.empty()) throw std::runtime_error("audio decoded to nothing: " + path);
    return clip;
}

AudioRenderer::AudioRenderer(std::shared_ptr<const AudioClip> clip, int outputRate, AudioSyncSettings settings)
    : clip_(std::move(clip)), outputRate_(outputRate), settings_(settings) {
    if (!clip_ || clip_->frames() < 2) throw std::invalid_argument("audio clip is empty");
    if (outputRate_ <= 0) throw std::invalid_argument("output rate must be positive");
    rate_ = clip_->sampleRate;
}

AudioRenderer::AudioRenderer(std::shared_ptr<const AudioSignal> signal, int outputRate, AudioSyncSettings settings)
    : signal_(std::move(signal)), outputRate_(outputRate), settings_(settings) {
    if (!signal_ || signal_->sampleRate() <= 0) throw std::invalid_argument("audio signal missing");
    if (outputRate_ <= 0) throw std::invalid_argument("output rate must be positive");
    rate_ = signal_->sampleRate();
}

void AudioRenderer::setOutputLatency(int64_t ns) {
    std::lock_guard<std::mutex> lock(mutex_);
    latencyNs_ = std::max<int64_t>(0, ns);
}

void AudioRenderer::follow(const PlaybackClock& clock) {
    std::lock_guard<std::mutex> lock(mutex_);
    pending_ = clock;
}

void AudioRenderer::setGain(double db, bool muted) {
    std::lock_guard<std::mutex> lock(mutex_);
    gainDb_ = db;
    muted_ = muted;
    gainTarget_ = muted ? 0.0 : std::pow(10.0, db / 20.0);
    if (!haveGain_) gain_ = gainTarget_; // no ramp before the first sound
    haveGain_ = true;
}

void AudioRenderer::setTransition(double target, double rampMs) {
    std::lock_guard<std::mutex> lock(mutex_);
    transitionTarget_ = std::clamp(target, 0.0, 1.0);
    if (rampMs <= 0) transition_ = transitionTarget_;
    transitionStep_ = rampMs <= 0 ? 1.0 : 1000.0 / (rampMs * outputRate_);
}

AudioStats AudioRenderer::stats() const {
    std::lock_guard<std::mutex> lock(mutex_);
    AudioStats s = stats_;
    std::vector<double> history(driftHistory_.begin(), driftHistory_.end());
    for (double& d : history) d = std::abs(d);
    s.driftAbsP50Ms = percentile(history, 0.5);
    s.driftAbsP95Ms = percentile(history, 0.95);
    s.driftAbsMaxMs = history.empty() ? 0 : *std::max_element(history.begin(), history.end());
    s.rateTrim = trim_;
    s.playing = clock_ && clock_->playing();
    s.envelope = envelope_;
    s.gainDb = gainDb_;
    s.muted = muted_;
    s.outputLatencyNs = latencyNs_;
    return s;
}

// Absolute content position (loops included) the clock gives for a steady time, in clip frames.
double AudioRenderer::absoluteFrames(int64_t steadyNs) const {
    const auto p = clock_->at(steadyNs);
    const double ns = clock_->loop() ? double(p.loopIndex) * double(clock_->durationNs()) + double(p.contentTimeNs) : double(p.contentTimeNs);
    return ns * rate_ / 1e9;
}

// Linear interpolation inside the clip; past its last sample the clip continues as its point
// reflection about that sample (same value and slope), so a loop point never meets a step or a
// corner. Callers fade such continuations out.
void AudioRenderer::clipAt(double frame, float& left, float& right) const {
    left = right = 0;
    const int64_t n = clip_->frames();
    const double last = double(n - 1);
    const float* s = clip_->samples.data();
    auto inside = [&](double f, float& l, float& r) {
        const int64_t i = std::min<int64_t>(int64_t(f), n - 2);
        const float a = float(f - double(i));
        l = s[2 * i] + (s[2 * i + 2] - s[2 * i]) * a;
        r = s[2 * i + 1] + (s[2 * i + 3] - s[2 * i + 1]) * a;
    };
    if (frame < 0) return;
    if (frame <= last) {
        inside(frame, left, right);
        return;
    }
    const double mirrored = 2 * last - frame;
    if (mirrored < 0) return;
    inside(mirrored, left, right);
    left = 2 * s[2 * (n - 1)] - left;
    right = 2 * s[2 * (n - 1) + 1] - right;
}

// The timeline signal at an absolute position: the clip repeated every loop length, with the
// loop point crossfaded from the clip's continuation past the loop length (or, when the clip
// ends there, its tail point-reflected about the last sample) into the head, and fades where the
// clip or a non-looping timeline ends.
void AudioRenderer::sampleAt(double absolute, float& left, float& right) {
    left = right = 0;
    if (absolute < 0) return;
    const double loopFrames = double(clock_->durationNs()) * clip_->sampleRate / 1e9;
    const double xfade = settings_.crossfadeMs * clip_->sampleRate / 1000.0;
    const double clipFrames = double(clip_->frames());
    double x = absolute;
    int64_t loop = 0;
    if (clock_->loop()) {
        loop = int64_t(absolute / loopFrames);
        x = absolute - double(loop) * loopFrames;
    } else if (absolute >= loopFrames) return;
    clipAt(x, left, right);
    double edge = 1;
    if (clipFrames < loopFrames) edge = std::min(edge, (clipFrames - x) / xfade);  // the clip ends inside the loop
    if (!clock_->loop()) edge = std::min(edge, (loopFrames - x) / xfade);          // the timeline ends
    edge = std::clamp(edge, 0.0, 1.0);
    edge = 0.5 - 0.5 * std::cos(M_PI * edge); // raised cosine: no corner where the fade starts or ends
    left *= float(edge);
    right *= float(edge);
    if (clock_->loop() && loop >= 1 && x < xfade) {
        if (loop != lastLoopSeen_) {
            lastLoopSeen_ = loop;
            ++stats_.loopCrossfades;
        }
        const double a = 0.5 - 0.5 * std::cos(M_PI * x / xfade);
        float tl = 0, tr = 0;
        clipAt(loopFrames + x, tl, tr); // the clip past the loop length, or its continuation
        left = float(left * a + tl * (1 - a));
        right = float(right * a + tr * (1 - a));
    }
}

void AudioRenderer::startCrossfade(double target) {
    fadeFrom_ = position_;
    position_ = target;
    fadeLength_ = std::max<int64_t>(1, int64_t(std::llround(settings_.crossfadeMs * outputRate_ / 1000.0)));
    fadeRemaining_ = fadeLength_;
}

void AudioRenderer::render(float* out, uint32_t frames, int64_t callbackNs) {
    std::lock_guard<std::mutex> lock(mutex_);
    ++stats_.callbacks;
    stats_.framesRendered += frames;
    const int64_t heardNs = callbackNs + latencyNs_;
    if (pending_) {
        const bool wasPlaying = clock_ && clock_->playing();
        const uint64_t oldGeneration = clock_ ? clock_->seekGeneration() : 0;
        clock_ = pending_;
        pending_.reset();
        const double target = absoluteFrames(heardNs);
        if (clock_->playing() && (!wasPlaying || envelope_ == 0)) {
            // Start or resume: cue to the clock and fade in; still audible from a pause that
            // has not faded out yet, so crossfade instead of jumping.
            if (envelope_ > 0) startCrossfade(target);
            else {
                position_ = target;
                fadeRemaining_ = 0;
            }
            envelopeTarget_ = 1;
            trim_ = 0;
        } else if (!clock_->playing()) {
            envelopeTarget_ = 0; // pause or buffering: fade out where we are
        } else if (clock_->seekGeneration() != oldGeneration) {
            startCrossfade(target);
            ++stats_.seekCrossfades;
            trim_ = 0;
        }
        driftSumMs_ = 0;
        driftCount_ = 0;
        lastMeasureNs_ = callbackNs;
    }
    if (!clock_) {
        std::fill(out, out + size_t(frames) * 2, 0.0f);
        return;
    }
    if (recueRequested_) {
        recueRequested_ = false;
        startCrossfade(absoluteFrames(heardNs));
        ++stats_.recues;
    }
    // Drift: where this callback's first frame is in content, against the clock at the moment it
    // is heard. Averaged over a second, so callback jitter does not trigger corrections.
    if (clock_->playing() && envelope_ >= 1 && fadeRemaining_ == 0) {
        driftSumMs_ += (position_ - absoluteFrames(heardNs)) * 1000.0 / rate_;
        ++driftCount_;
    }
    if (driftCount_ > 0 && callbackNs - lastMeasureNs_ >= settings_.measureIntervalNs) {
        const double drift = driftSumMs_ / double(driftCount_);
        driftSumMs_ = 0;
        driftCount_ = 0;
        lastMeasureNs_ = callbackNs;
        ++stats_.measurements;
        stats_.lastDriftMs = drift;
        driftHistory_.push_back(drift);
        while (driftHistory_.size() > 600) driftHistory_.pop_front();
        if (std::abs(drift) > settings_.recueThresholdMs) {
            recueRequested_ = true;
            trim_ = 0;
        } else if (std::abs(drift) > settings_.trimThresholdMs || trim_ != 0) {
            const double next = std::abs(drift) < settings_.trimStopMs
                                    ? 0.0
                                    : std::clamp(-drift / (settings_.trimTimeConstantS * 1000.0), -settings_.maxRateTrim, settings_.maxRateTrim);
            if (trim_ == 0 && next != 0) ++stats_.rateTrims;
            trim_ = next;
        }
    }
    const double step = double(rate_) / outputRate_ * (1.0 + trim_);
    const double envelopeStep = 1000.0 / (settings_.fadeMs * outputRate_);
    const double gainStep = 1000.0 / (settings_.crossfadeMs * outputRate_);
    // A signal renders whole blocks: where the clock is, and where a crossfade comes from. Frames
    // that stay silent (faded out) are rendered too: the signal is a pure function of position.
    if (signal_) {
        blockA_.resize(size_t(frames) * 2);
        signal_->render(position_, step, frames, blockA_.data());
        if (fadeRemaining_ > 0) {
            blockB_.assign(size_t(frames) * 2, 0.0f);
            signal_->render(fadeFrom_, step, uint32_t(std::min<int64_t>(frames, fadeRemaining_)), blockB_.data());
        }
    }
    for (uint32_t i = 0; i < frames; ++i) {
        if (envelope_ <= 0 && envelopeTarget_ <= 0) {
            out[2 * i] = out[2 * i + 1] = 0;
            continue;
        }
        float l = 0, r = 0;
        if (signal_) {
            l = blockA_[2 * i];
            r = blockA_[2 * i + 1];
        } else sampleAt(position_, l, r);
        if (fadeRemaining_ > 0) {
            const double a = 0.5 - 0.5 * std::cos(M_PI * double(fadeLength_ - fadeRemaining_) / double(fadeLength_));
            float ol = 0, orr = 0;
            if (signal_) {
                ol = blockB_[2 * i];
                orr = blockB_[2 * i + 1];
            } else sampleAt(fadeFrom_, ol, orr);
            l = float(l * a + ol * (1 - a));
            r = float(r * a + orr * (1 - a));
            fadeFrom_ += step;
            --fadeRemaining_;
        }
        if (envelope_ < envelopeTarget_) envelope_ = std::min(envelopeTarget_, envelope_ + envelopeStep);
        else if (envelope_ > envelopeTarget_) envelope_ = std::max(envelopeTarget_, envelope_ - envelopeStep);
        if (gain_ < gainTarget_) gain_ = std::min(gainTarget_, gain_ + gainStep);
        else if (gain_ > gainTarget_) gain_ = std::max(gainTarget_, gain_ - gainStep);
        if (transition_ < transitionTarget_) transition_ = std::min(transitionTarget_, transition_ + transitionStep_);
        else if (transition_ > transitionTarget_) transition_ = std::max(transitionTarget_, transition_ - transitionStep_);
        const double g = envelope_ * gain_ * transition_;
        out[2 * i] = float(l * g);
        out[2 * i + 1] = float(r * g);
        position_ += step;
    }
}

} // namespace madoverse
