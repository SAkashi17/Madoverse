// Ambient audio checks (SPEC 11.3, 18.1 T33) without a sound card:
// - clips decoded through FFmpeg (PCM WAV and AAC at another rate and channel count),
// - T33 simulated: 30 minutes against a virtual sink whose clock runs 150 ppm fast, with callback
//   jitter, a 100 ms device gap, loops, pause/resume, seek, volume and mute. Time-code beeps are
//   found in the rendered output (independently of the renderer's own drift estimate) and
//   compared with the playback clock at the moment each is heard; clicks are searched for in
//   the same signal over a continuous tone,
// - a short run on miniaudio's null backend (the real device path, no sound).
#include "madoverse/audio.hpp"
#include "media_fixture.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <iomanip>
#include <iostream>
#include <random>
#include <stdexcept>
#include <thread>

#include <unistd.h>

using namespace madoverse;
namespace fs = std::filesystem;

namespace {

int checks = 0;

void expect(bool condition, const std::string& message) {
    ++checks;
    if (!condition) throw std::runtime_error(message);
}

constexpr int kRate = 48000;
constexpr int64_t kSecond = 1'000'000'000;

void decoding(const fs::path& dir) {
    fixture::AudioSpec wav;
    wav.path = (dir / "tone.wav").string();
    wav.seconds = 2;
    fixture::writeAudio(wav);
    const AudioClip a = loadAudioClip(wav.path, kRate, 64ull << 20);
    expect(a.frames() == 2 * kRate && a.sourceRate == kRate && a.sourceChannels == 2, "WAV decodes to 2 s of stereo at 48 kHz");
    double sum = 0;
    for (size_t i = 0; i < a.samples.size(); ++i) sum += double(a.samples[i]) * a.samples[i];
    const double rms = std::sqrt(sum / double(a.samples.size()));
    expect(std::abs(rms - 0.25 / std::sqrt(2.0)) < 0.002, "WAV tone level kept (rms " + std::to_string(rms) + ")");

    fixture::AudioSpec aac;
    aac.path = (dir / "tone.m4a").string();
    aac.seconds = 3;
    aac.sampleRate = 44100;
    aac.channels = 1;
    fixture::writeAudio(aac);
    const AudioClip b = loadAudioClip(aac.path, kRate, 64ull << 20);
    expect(b.sourceRate == 44100 && b.sourceChannels == 1 && b.codec == "aac", "AAC 44.1 kHz mono source recognised");
    expect(std::abs(double(b.frames()) / kRate - 3.0) < 0.06, "AAC resampled to 48 kHz keeps its length (" + std::to_string(b.frames()) + " frames)");
    sum = 0;
    size_t n = 0;
    for (size_t i = 2 * kRate; i < size_t(2 * 2 * kRate); ++i, ++n) sum += double(b.samples[i]) * b.samples[i]; // the middle second
    expect(std::abs(std::sqrt(sum / double(n)) - 0.25 / std::sqrt(2.0)) < 0.01,
           "AAC mono tone at its own level in both channels (rms " + std::to_string(std::sqrt(sum / double(n))) + ")");
    bool limited = false;
    try {
        loadAudioClip(wav.path, kRate, 1000);
    } catch (const std::exception& e) {
        limited = std::string(e.what()).find("byte budget") != std::string::npos;
    }
    expect(limited, "T26 a clip over the media byte budget is refused");
}

// 60 s: a continuous 221.3 Hz tone (its phase does not meet itself at the loop point) and a
// 2 kHz, 30 ms Hann beep at every n + 0.5 s.
std::shared_ptr<AudioClip> timecodeClip() {
    auto clip = std::make_shared<AudioClip>();
    clip->sampleRate = kRate;
    const int64_t frames = 60LL * kRate;
    clip->samples.resize(size_t(frames) * 2);
    for (int64_t i = 0; i < frames; ++i) {
        const double t = double(i) / kRate;
        double v = 0.1 * std::sin(2 * M_PI * 221.3 * t);
        const double sinceOnset = t - (std::floor(t - 0.5) + 0.5);
        if (t >= 0.5 && sinceOnset < 0.03) v += 0.4 * (0.5 - 0.5 * std::cos(2 * M_PI * sinceOnset / 0.03)) * std::sin(2 * M_PI * 2000 * sinceOnset);
        clip->samples[size_t(2 * i)] = clip->samples[size_t(2 * i + 1)] = float(v);
    }
    return clip;
}

// Second difference |x[i] - 2x[i-1] + x[i-2]|: the 221 Hz tone stays below 1e-4, a 2 kHz beep
// reaches 0.027 and any step (a click) shows up at its own size. Events above 0.002 closer than
// 10 ms together form one event; longer than 5 ms is a beep (its centroid of d^2 marks it),
// shorter is a click.
struct Detector {
    struct Event {
        double centroid;
        int64_t length;
        double peak;
    };
    std::vector<Event> events;
    float p1 = 0, p2 = 0;
    int64_t index = 0, start = 0, lastAbove = 0;
    bool open = false;
    double w = 0, wt = 0, peak = 0;
    void push(float x) {
        const double d2 = double(x) - 2.0 * p1 + p2;
        p2 = p1;
        p1 = x;
        const int64_t i = index++;
        if (i < 2) return;
        if (std::abs(d2) > 0.002) {
            if (!open) {
                open = true;
                start = i;
                w = wt = peak = 0;
            }
            lastAbove = i;
        }
        if (!open) return;
        w += d2 * d2;
        wt += d2 * d2 * double(i);
        peak = std::max(peak, std::abs(d2));
        if (i - lastAbove > kRate / 100) {
            events.push_back({wt / w, lastAbove - start + 1, peak});
            open = false;
        }
    }
};

struct SimResult {
    std::vector<double> errorsMs;
    size_t beeps = 0, clicks = 0, excluded = 0;
    double clickPeak = 0;
    AudioStats stats;
};

struct ControlEvent {
    double atS;
    enum Kind { pause, play, seek, volume, mute, unmute, gap } kind;
    double value = 0;
};

SimResult simulate(double ppm, double jitterMs, double seconds, const std::vector<ControlEvent>& controls, uint32_t seed) {
    const auto clip = timecodeClip();
    // Where the beep's d^2 centroid sits after its onset, measured on the clip itself.
    Detector reference;
    for (int64_t i = 0; i < kRate; ++i) reference.push(clip->samples[size_t(2 * i)]);
    reference.push(0);
    for (int i = 0; i < kRate / 50; ++i) reference.push(clip->samples[size_t(2 * (kRate + i))]);
    if (reference.events.empty()) throw std::runtime_error("reference beep not found");
    const double centroidOffsetNs = (reference.events.front().centroid - 0.5 * kRate) * 1e9 / kRate;

    AudioRenderer renderer(clip, kRate);
    const int64_t latency = 30'000'000;
    renderer.setOutputLatency(latency);
    renderer.setGain(0, false);
    PlaybackClock clock(60 * kSecond, true);
    const int64_t t0 = 1000 * kSecond;
    std::vector<std::pair<int64_t, PlaybackClock>> history; // clock state from a steady time on
    std::mt19937 random(seed);
    std::uniform_real_distribution<double> jitter(0, jitterMs * 1e6);
    int64_t gapNs = 0;
    int64_t gapFromFrame = INT64_MAX;
    const double deviceRate = kRate * (1 + ppm * 1e-6);
    auto played = [&](int64_t frame) { // steady time at which device frame `frame` is heard
        return t0 + int64_t(double(frame) * 1e9 / deviceRate) + (frame >= gapFromFrame ? gapNs : 0);
    };
    std::vector<ControlEvent> pending = controls;
    std::vector<int64_t> eventTimes;
    clock.play(t0);
    renderer.follow(clock);
    history.emplace_back(t0, clock);
    eventTimes.push_back(t0);
    Detector detector;
    std::vector<float> buffer(480 * 2);
    const int64_t total = int64_t(seconds * kRate);
    for (int64_t k = 0; k < total; k += 480) {
        // The device asks for frames one output latency before they are heard, a little late at times.
        const int64_t callback = played(k) - latency + int64_t(jitter(random));
        for (auto it = pending.begin(); it != pending.end();) {
            const int64_t at = t0 + int64_t(it->atS * 1e9);
            if (at > callback) {
                ++it;
                continue;
            }
            switch (it->kind) {
            case ControlEvent::pause: clock.pause(at); break;
            case ControlEvent::play: clock.play(at); break;
            case ControlEvent::seek: clock.seek(int64_t(it->value * 1e9), at); break;
            case ControlEvent::volume: renderer.setGain(it->value, false); break;
            case ControlEvent::mute: renderer.setGain(0, true); break;
            case ControlEvent::unmute: renderer.setGain(0, false); break;
            case ControlEvent::gap:
                gapNs = int64_t(it->value * 1e9);
                gapFromFrame = k;
                break;
            }
            if (it->kind == ControlEvent::pause || it->kind == ControlEvent::play || it->kind == ControlEvent::seek) {
                renderer.follow(clock);
                history.emplace_back(at, clock);
            }
            eventTimes.push_back(at + (it->kind == ControlEvent::gap ? gapNs : 0));
            it = pending.erase(it);
        }
        renderer.render(buffer.data(), 480, callback);
        for (int j = 0; j < 480; ++j) detector.push(buffer[size_t(2 * j)]);
    }
    SimResult result;
    result.stats = renderer.stats();
    for (const auto& e : detector.events) {
        const int64_t heard = played(int64_t(e.centroid));
        bool near = false;
        for (int64_t t : eventTimes) near = near || (heard > t - 200'000'000 && heard < t + 2'500'000'000LL);
        if (e.length < kRate / 200) {
            if (getenv("MADOVERSE_AUDIO_DEBUG")) {
                const PlaybackClock* st = &history.front().second;
                for (const auto& [from, c] : history)
                    if (from <= heard) st = &c;
                const auto pp = st->at(heard);
                std::cerr << "click at steady " << (heard - t0) / 1e9 << " s, content " << pp.loopIndex << ":" << pp.contentTimeNs / 1e9
                          << " len " << e.length << " peak " << e.peak << "\n";
            }
            ++result.clicks;
            result.clickPeak = std::max(result.clickPeak, e.peak);
            continue;
        }
        ++result.beeps;
        if (near) {
            ++result.excluded; // within a pause, seek, volume, mute or device-gap transition
            continue;
        }
        const PlaybackClock* state = &history.front().second;
        for (const auto& [from, c] : history)
            if (from <= heard) state = &c;
        const auto p = state->at(heard);
        const double content = double(p.loopIndex) * 60e9 + double(p.contentTimeNs);
        const double beep = std::round((content - 0.5e9 - centroidOffsetNs) / 1e9) * 1e9 + 0.5e9 + centroidOffsetNs;
        result.errorsMs.push_back((content - beep) / 1e6);
    }
    return result;
}

double percentileAbs(std::vector<double> v, double q) {
    for (double& x : v) x = std::abs(x);
    std::sort(v.begin(), v.end());
    return v.empty() ? 0 : v[std::min(v.size() - 1, size_t(q * double(v.size())))];
}

void syncThirtyMinutes() {
    const std::vector<ControlEvent> controls{
        {300, ControlEvent::volume, -12}, {360, ControlEvent::volume, 0}, {600, ControlEvent::pause}, {605, ControlEvent::play},
        {900, ControlEvent::seek, 10.2},  {1000, ControlEvent::gap, 0.1}, {1200, ControlEvent::mute}, {1203, ControlEvent::unmute},
        {1500, ControlEvent::pause},      {1500.4, ControlEvent::play}};
    const auto start = std::chrono::steady_clock::now();
    const SimResult r = simulate(150, 1.0, 1800, controls, 7);
    const double elapsed = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
    const double p95 = percentileAbs(r.errorsMs, 0.95), worst = percentileAbs(r.errorsMs, 1.0);
    std::cout << std::fixed << std::setprecision(2) << "T33 simulated 30 min, sink +150 ppm, jitter 1 ms, 100 ms gap: beeps " << r.beeps
              << " (measured " << r.errorsMs.size() << ", near transitions " << r.excluded << "), |error| p50 " << percentileAbs(r.errorsMs, 0.5)
              << " p95 " << p95 << " max " << worst << " ms; trims " << r.stats.rateTrims << ", re-cues " << r.stats.recues << ", seek fades "
              << r.stats.seekCrossfades << ", loop fades " << r.stats.loopCrossfades << ", clicks " << r.clicks << " (" << elapsed << " s)\n";
    expect(r.errorsMs.size() > 1600, "T33 enough time-code beeps measured (" + std::to_string(r.errorsMs.size()) + ")");
    expect(p95 <= 40, "T33 time-code sound vs playback clock p95 within +-40 ms (" + std::to_string(p95) + " ms)");
    expect(r.stats.rateTrims >= 1 && r.stats.recues >= 1, "a 150 ppm sink is trimmed; a 100 ms device gap is re-cued");
    expect(r.stats.seekCrossfades == 1 && r.stats.loopCrossfades >= 28, "seek and loop points crossfaded");
    expect(r.clicks == 0, "T33 no clicks at loop points, pause, resume, seek, volume or mute (" + std::to_string(r.clicks) + ", peak " +
                              std::to_string(r.clickPeak) + ")");
    // A slow sink with more jitter, five minutes.
    const SimResult slow = simulate(-300, 4.0, 300, {{120, ControlEvent::pause}, {121, ControlEvent::play}}, 11);
    const double slowP95 = percentileAbs(slow.errorsMs, 0.95);
    std::cout << "T33 simulated 5 min, sink -300 ppm, jitter 4 ms: |error| p95 " << slowP95 << " ms, trims " << slow.stats.rateTrims << ", clicks "
              << slow.clicks << "\n";
    expect(slowP95 <= 40 && slow.clicks == 0 && slow.stats.rateTrims >= 1, "T33 a slow sink with jitter stays within +-40 ms");
}

// The renderer's own drift statistic sees an injected offset and corrects it.
void driftEstimate() {
    auto clip = timecodeClip();
    AudioRenderer renderer(clip, kRate);
    renderer.setOutputLatency(0);
    PlaybackClock clock(60 * kSecond, true);
    clock.play(0);
    renderer.follow(clock);
    std::vector<float> buffer(480 * 2);
    // The callback times run 50 ms ahead of the frames: the audio appears 50 ms late.
    for (int64_t k = 0; k < 20LL * kRate; k += 480) renderer.render(buffer.data(), 480, k * kSecond / kRate + (k > kRate ? 50'000'000 : 0));
    const AudioStats s = renderer.stats();
    expect(s.rateTrims >= 1 && s.recues == 0, "a 50 ms offset is trimmed (above 20 ms), not re-cued (below 80 ms)");
    expect(std::abs(s.lastDriftMs) < 20, "after trimming the drift is back under 20 ms (" + std::to_string(s.lastDriftMs) + ")");
}

void nullDevice() {
    auto clip = timecodeClip();
    auto renderer = std::make_shared<AudioRenderer>(clip, kRate);
    renderer->setGain(-6, false);
    AudioOutput output(renderer, "null");
    PlaybackClock clock(60 * kSecond, true);
    clock.play(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());
    renderer->follow(clock);
    std::this_thread::sleep_for(std::chrono::milliseconds(1500));
    const AudioStats s = renderer->stats();
    std::cout << "null backend: " << output.backendName() << ", latency " << output.latencyNs() / 1e6 << " ms, callbacks " << s.callbacks
              << ", frames " << s.framesRendered << ", drift " << s.lastDriftMs << " ms\n";
    expect(output.backendName() == "Null" && s.callbacks > 10, "miniaudio null device runs the renderer");
    expect(s.framesRendered > 48000 && s.framesRendered < 100000, "about 1.5 s of frames rendered");
    expect(s.playing && s.envelope == 1 && std::abs(s.lastDriftMs) < 40, "playing, faded in, drift within 40 ms");
}

} // namespace

int main() {
    const fs::path dir = fs::temp_directory_path() / ("madoverse-audio-test-" + std::to_string(::getpid()));
    try {
        fs::create_directories(dir);
        decoding(dir);
        driftEstimate();
        syncThirtyMinutes();
        nullDevice();
        fs::remove_all(dir);
    } catch (const std::exception& e) {
        std::cerr << "FAIL after " << checks << " checks: " << e.what() << "\n";
        fs::remove_all(dir);
        return 1;
    }
    std::cout << "madoverse audio: " << checks << " checks passed (decode, drift, T33 simulated, null device)\n";
    return 0;
}
