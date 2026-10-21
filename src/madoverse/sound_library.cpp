#include "madoverse/sound_library.hpp"

#include "madoverse/http.hpp"
#include "madoverse/json.hpp"
#include "madoverse/pack.hpp"

#include <opencv2/core.hpp>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <sstream>
#include <stdexcept>

namespace madoverse {
namespace fs = std::filesystem;

namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr int kRate = 48000;

uint64_t mix64(uint64_t x) {
    x += 0x9e3779b97f4a7c15ull;
    x = (x ^ (x >> 30)) * 0xbf58476d1ce4e5b9ull;
    x = (x ^ (x >> 27)) * 0x94d049bb133111ebull;
    return x ^ (x >> 31);
}

// Deterministic on every platform (std::*_distribution is not).
struct Rng {
    uint64_t state;
    explicit Rng(uint64_t seed) : state(mix64(seed)) {}
    double uniform() { return double((state = mix64(state)) >> 11) * (1.0 / 9007199254740992.0); }
    double range(double a, double b) { return a + (b - a) * uniform(); }
};

using Signal = std::vector<double>;

// Noise of exactly n samples that repeats seamlessly (random phases on a shaped spectrum).
Signal periodicNoise(int64_t n, const std::function<double(double)>& amplitude, uint64_t seed) {
    Rng rng(seed);
    cv::Mat spectrum(1, int(n), CV_64FC2, cv::Scalar(0, 0));
    auto* x = spectrum.ptr<cv::Vec2d>();
    for (int64_t k = 1; k <= n / 2; ++k) {
        const double a = amplitude(double(k) * kRate / double(n)), phase = 2 * kPi * rng.uniform();
        x[k] = {a * std::cos(phase), a * std::sin(phase)};
        if (k != n - k) x[n - k] = {x[k][0], -x[k][1]};
        else x[k][1] = 0;
    }
    cv::Mat out;
    cv::dft(spectrum, out, cv::DFT_INVERSE | cv::DFT_REAL_OUTPUT);
    Signal s(out.ptr<double>(), out.ptr<double>() + n);
    double rms = 0;
    for (double v : s) rms += v * v;
    rms = std::sqrt(rms / double(n));
    for (double& v : s) v /= std::max(rms, 1e-12);
    return s;
}

// A band with smooth fourth-order edges and a spectral slope (-0.5 pink, -1 brown).
std::function<double(double)> band(double lo, double hi, double slope = -0.5) {
    return [=](double f) {
        if (f <= 0) return 0.0;
        const double hp = 1 / std::sqrt(1 + std::pow(lo / f, 4)), lp = 1 / std::sqrt(1 + std::pow(f / hi, 4));
        return hp * lp * std::pow(f / 1000, slope);
    };
}

// Adds a bump at time t (wrapping around the loop): rises over attack, falls over decay.
void addBump(Signal& env, double t, double attack, double decay, double peak) {
    const int64_t n = int64_t(env.size());
    const int64_t first = int64_t(std::floor((t - attack) * kRate)), last = int64_t(std::ceil((t + decay * 5) * kRate));
    for (int64_t i = first; i <= last; ++i) {
        const double dt = double(i) / kRate - t;
        double v = 0;
        if (dt < 0) {
            const double a = 1 + dt / attack;
            v = a <= 0 ? 0 : a * a * (3 - 2 * a);
        } else v = std::exp(-dt / decay);
        env[size_t(((i % n) + n) % n)] += peak * v;
    }
}

// A slow periodic modulation: sum of sines with whole cycles per loop.
Signal lfo(int64_t n, std::initializer_list<std::pair<int, double>> cyclesAndDepth, uint64_t seed) {
    Rng rng(seed);
    Signal s(size_t(n), 0.0);
    for (const auto& [cycles, depth] : cyclesAndDepth) {
        const double phase = 2 * kPi * rng.uniform();
        for (int64_t i = 0; i < n; ++i) s[size_t(i)] += depth * std::sin(2 * kPi * cycles * double(i) / double(n) + phase);
    }
    return s;
}

void scaleTo(std::vector<Signal*> channels, double rmsDb, double peakDb) {
    double sum = 0, peak = 0;
    size_t count = 0;
    for (const Signal* c : channels)
        for (double v : *c) sum += v * v, peak = std::max(peak, std::abs(v)), ++count;
    const double rms = std::sqrt(sum / double(std::max<size_t>(count, 1)));
    double gain = std::pow(10, rmsDb / 20) / std::max(rms, 1e-12);
    gain = std::min(gain, std::pow(10, peakDb / 20) / std::max(peak, 1e-12));
    for (Signal* c : channels)
        for (double& v : *c) v *= gain;
}

std::vector<float> interleave(const Signal& l, const Signal& r) {
    std::vector<float> out(l.size() * 2);
    for (size_t i = 0; i < l.size(); ++i) {
        out[2 * i] = float(l[i]);
        out[2 * i + 1] = float(r[i]);
    }
    return out;
}

// ---- beds (stereo, seamless loops) ------------------------------------------------------------

std::vector<float> seaWaves() {
    const int64_t n = int64_t(48) * kRate;
    Signal out[2];
    Rng rng(101);
    Signal waves(size_t(n), 0.0);
    for (int w = 0; w < 6; ++w) addBump(waves, 8.0 * w + rng.range(-1.5, 1.5), rng.range(1.2, 2.2), rng.range(1.6, 2.6), rng.range(0.6, 1.0));
    for (int c = 0; c < 2; ++c) {
        const Signal low = periodicNoise(n, band(60, 900, -0.8), 110 + c), wash = periodicNoise(n, band(900, 7000, -0.4), 120 + c);
        const double lag = c * 0.12 * kRate; // the right ear hears the wash a little later
        out[c].resize(size_t(n));
        for (int64_t i = 0; i < n; ++i) {
            const double e = waves[size_t(i)], el = waves[size_t((i + n - int64_t(lag)) % n)];
            out[c][size_t(i)] = low[size_t(i)] * (0.35 + 0.5 * e) + wash[size_t(i)] * (0.08 + 0.9 * el * el);
        }
    }
    scaleTo({&out[0], &out[1]}, -20, -3);
    return interleave(out[0], out[1]);
}

std::vector<float> lakeLapping() {
    const int64_t n = int64_t(32) * kRate;
    Rng rng(201);
    Signal laps(size_t(n), 0.0);
    for (double t = 0; t < 32; t += rng.range(0.5, 1.3)) addBump(laps, t, rng.range(0.05, 0.12), rng.range(0.25, 0.5), rng.range(0.3, 1.0));
    Signal out[2];
    for (int c = 0; c < 2; ++c) {
        const Signal water = periodicNoise(n, band(180, 1800, -0.6), 210 + c);
        out[c].resize(size_t(n));
        for (int64_t i = 0; i < n; ++i) out[c][size_t(i)] = water[size_t(i)] * (0.12 + laps[size_t((i + c * 2400) % n)]);
    }
    scaleTo({&out[0], &out[1]}, -24, -3);
    return interleave(out[0], out[1]);
}

std::vector<float> stream() {
    const int64_t n = int64_t(32) * kRate;
    Signal out[2];
    for (int c = 0; c < 2; ++c) {
        Rng rng(301 + c);
        const Signal hiss = periodicNoise(n, band(900, 6000, -0.3), 310 + c), wobble = periodicNoise(n, band(4, 18, 0), 320 + c);
        out[c].resize(size_t(n));
        for (int64_t i = 0; i < n; ++i) out[c][size_t(i)] = hiss[size_t(i)] * (0.5 + 0.25 * wobble[size_t(i)]);
        // Bubbles: short rising sine chirps with a fast decay, about 45 a second.
        for (double t = 0; t < 32; t += rng.range(0.005, 0.04)) {
            const double f0 = rng.range(500, 2600), rise = rng.range(1.1, 1.5), length = rng.range(0.02, 0.06), amp = rng.range(0.4, 1.6);
            double phase = 0;
            for (int64_t k = 0; k < int64_t(length * 3 * kRate); ++k) {
                const double dt = double(k) / kRate;
                phase += 2 * kPi * f0 * (1 + (rise - 1) * std::min(1.0, dt / length)) / kRate;
                const double v = amp * std::sin(phase) * std::exp(-dt / length) * std::min(1.0, dt / 0.002);
                out[c][size_t((int64_t(t * kRate) + k) % n)] += v;
            }
        }
    }
    scaleTo({&out[0], &out[1]}, -24, -3);
    return interleave(out[0], out[1]);
}

std::vector<float> waterfall() {
    const int64_t n = int64_t(24) * kRate;
    Signal out[2];
    const Signal swell = lfo(n, {{3, 0.05}, {7, 0.03}}, 401);
    for (int c = 0; c < 2; ++c) {
        const Signal roar = periodicNoise(n, band(50, 5000, -0.55), 410 + c);
        out[c].resize(size_t(n));
        for (int64_t i = 0; i < n; ++i) out[c][size_t(i)] = roar[size_t(i)] * (1 + swell[size_t(i)]);
    }
    scaleTo({&out[0], &out[1]}, -20, -3);
    return interleave(out[0], out[1]);
}

std::vector<float> wind() {
    const int64_t n = int64_t(40) * kRate;
    Signal out[2];
    const Signal gusts = lfo(n, {{2, 0.25}, {5, 0.15}, {9, 0.08}}, 501);
    for (int c = 0; c < 2; ++c) {
        const Signal low = periodicNoise(n, band(80, 700, -0.9), 510 + c), air = periodicNoise(n, band(700, 3000, -0.6), 520 + c);
        out[c].resize(size_t(n));
        for (int64_t i = 0; i < n; ++i) {
            const double g = std::max(0.15, 0.6 + gusts[size_t(i)]);
            out[c][size_t(i)] = low[size_t(i)] * g + air[size_t(i)] * 0.25 * g * g;
        }
    }
    scaleTo({&out[0], &out[1]}, -26, -3);
    return interleave(out[0], out[1]);
}

std::vector<float> leaves() {
    const int64_t n = int64_t(32) * kRate;
    Signal out[2];
    const Signal gusts = lfo(n, {{3, 0.3}, {7, 0.15}}, 601);
    for (int c = 0; c < 2; ++c) {
        Rng rng(602 + c);
        Signal rustle(size_t(n), 0.0);
        for (double t = 0; t < 32; t += rng.range(0.03, 0.2)) addBump(rustle, t, rng.range(0.02, 0.08), rng.range(0.05, 0.2), rng.range(0.2, 1.0));
        const Signal hiss = periodicNoise(n, band(1800, 10000, -0.2), 610 + c);
        out[c].resize(size_t(n));
        for (int64_t i = 0; i < n; ++i) {
            const double g = std::max(0.1, 0.55 + gusts[size_t(i)]);
            out[c][size_t(i)] = hiss[size_t(i)] * g * (0.15 + 0.6 * std::min(1.5, rustle[size_t(i)]));
        }
    }
    scaleTo({&out[0], &out[1]}, -28, -3);
    return interleave(out[0], out[1]);
}

std::vector<float> rain() {
    const int64_t n = int64_t(30) * kRate;
    Signal out[2];
    for (int c = 0; c < 2; ++c) {
        Rng rng(701 + c);
        const Signal hiss = periodicNoise(n, band(500, 9000, -0.4), 710 + c), ticks = periodicNoise(n, band(2000, 12000, 0), 720 + c);
        out[c].resize(size_t(n));
        for (int64_t i = 0; i < n; ++i) out[c][size_t(i)] = hiss[size_t(i)] * 0.5;
        for (double t = 0; t < 30; t += rng.range(0.0005, 0.006)) {
            const double amp = std::pow(rng.uniform(), 3) * 3, decay = rng.range(0.001, 0.004);
            const int64_t at = int64_t(t * kRate);
            for (int64_t k = 0; k < int64_t(decay * 5 * kRate); ++k)
                out[c][size_t((at + k) % n)] += amp * ticks[size_t((at + k) % n)] * std::exp(-double(k) / kRate / decay);
        }
    }
    scaleTo({&out[0], &out[1]}, -22, -3);
    return interleave(out[0], out[1]);
}

std::vector<float> town() {
    const int64_t n = int64_t(40) * kRate;
    Signal out[2];
    Rng rng(801);
    Signal cars(size_t(n), 0.0);
    for (int k = 0; k < 4; ++k) addBump(cars, rng.range(0, 40), rng.range(2, 4), rng.range(2, 3.5), rng.range(0.3, 0.8));
    const Signal murmurLevel = lfo(n, {{4, 0.2}, {11, 0.1}}, 802);
    for (int c = 0; c < 2; ++c) {
        const Signal rumble = periodicNoise(n, band(30, 350, -1.0), 810 + c), murmur = periodicNoise(n, band(250, 2500, -0.5), 820 + c);
        out[c].resize(size_t(n));
        for (int64_t i = 0; i < n; ++i)
            out[c][size_t(i)] = rumble[size_t(i)] * (0.5 + 0.8 * cars[size_t((i + c * 9600) % n)]) + murmur[size_t(i)] * 0.3 * (1 + murmurLevel[size_t(i)]);
    }
    scaleTo({&out[0], &out[1]}, -26, -3);
    return interleave(out[0], out[1]);
}

std::vector<float> fire() {
    const int64_t n = int64_t(20) * kRate;
    Signal out[2];
    for (int c = 0; c < 2; ++c) {
        Rng rng(901 + c);
        const Signal roar = periodicNoise(n, band(40, 400, -1.0), 910 + c), crack = periodicNoise(n, band(1500, 12000, 0), 920 + c);
        out[c].resize(size_t(n));
        for (int64_t i = 0; i < n; ++i) out[c][size_t(i)] = roar[size_t(i)] * 0.6;
        for (double t = 0; t < 20; t += rng.range(0.02, 0.3)) {
            const double amp = std::pow(rng.uniform(), 2) * 4, decay = rng.range(0.001, 0.008);
            const int64_t at = int64_t(t * kRate);
            for (int64_t k = 0; k < int64_t(decay * 5 * kRate); ++k)
                out[c][size_t((at + k) % n)] += amp * crack[size_t((at + k) % n)] * std::exp(-double(k) / kRate / decay);
        }
    }
    scaleTo({&out[0], &out[1]}, -24, -3);
    return interleave(out[0], out[1]);
}

// ---- point sounds (mono) ---------------------------------------------------------------------

Signal fadeEnds(Signal s) {
    const int64_t f = kRate / 200; // 5 ms
    const int64_t n = int64_t(s.size());
    for (int64_t i = 0; i < std::min(f, n); ++i) {
        const double a = double(i) / f;
        s[size_t(i)] *= a;
        s[size_t(n - 1 - i)] *= a;
    }
    return s;
}

// A gull: two to four falling "kyow" notes, a harmonic tone with a little breath.
Signal gull(uint64_t seed) {
    Rng rng(seed);
    const int notes = 2 + int(rng.uniform() * 3);
    double t = 0.05;
    std::vector<std::array<double, 4>> plan; // start, length, f0 start, f0 end
    for (int k = 0; k < notes; ++k) {
        const double length = rng.range(0.18, 0.34);
        plan.push_back({t, length, rng.range(1150, 1450), rng.range(700, 900)});
        t += length + rng.range(0.06, 0.16);
    }
    Signal s(size_t((t + 0.1) * kRate), 0.0);
    const Signal breath = periodicNoise(int64_t(s.size()), band(2000, 4500, 0), seed ^ 77);
    for (const auto& [start, length, fa, fb] : plan) {
        double phase = 0;
        for (int64_t i = 0; i < int64_t(length * kRate); ++i) {
            const double x = double(i) / (length * kRate);
            const double contour = x < 0.2 ? fa * (1 + 0.1 * x / 0.2) : fa * 1.1 + (fb - fa * 1.1) * (x - 0.2) / 0.8;
            phase += 2 * kPi * contour * (1 + 0.01 * std::sin(2 * kPi * 6 * x * length)) / kRate;
            const double env = std::min(1.0, x * length / 0.015) * std::min(1.0, (1 - x) * length / 0.06);
            double v = 0;
            const double amps[6] = {1, 0.6, 0.4, 0.25, 0.15, 0.1};
            for (int h = 0; h < 6; ++h) v += amps[h] * std::sin((h + 1) * phase);
            const int64_t at = int64_t(start * kRate) + i;
            s[size_t(at)] += env * (v + 0.15 * breath[size_t(at)]);
        }
    }
    return fadeEnds(s);
}

// A songbird: a phrase of short frequency sweeps between 2 and 6 kHz.
Signal songbird(uint64_t seed) {
    Rng rng(seed);
    const int chirps = 6 + int(rng.uniform() * 9);
    double t = 0.03;
    Signal s(size_t(3.0 * kRate), 0.0);
    double phase = 0;
    const double pattern = rng.uniform();
    for (int k = 0; k < chirps && t < 2.6; ++k) {
        const double length = rng.range(0.03, 0.09);
        const double fa = rng.range(2200, 5500), fb = pattern < 0.5 ? fa * rng.range(1.2, 1.6) : fa / rng.range(1.2, 1.6);
        for (int64_t i = 0; i < int64_t(length * kRate); ++i) {
            const double x = double(i) / (length * kRate);
            phase += 2 * kPi * (fa + (fb - fa) * x) / kRate;
            const double env = std::sin(kPi * x);
            s[size_t(int64_t(t * kRate) + i)] += env * env * (std::sin(phase) + 0.15 * std::sin(2 * phase));
        }
        t += length + rng.range(0.02, 0.09);
    }
    s.resize(size_t((t + 0.05) * kRate));
    return fadeEnds(s);
}

// A distant bell: inharmonic partials with long decays and a short strike.
Signal bell() {
    const double f0 = 392, length = 5.0;
    const double ratios[8] = {0.5, 1, 1.2, 1.5, 2, 2.5, 3, 4.2}, amps[8] = {0.6, 1, 0.5, 0.4, 0.35, 0.25, 0.2, 0.1}, decays[8] = {4, 3, 2.2, 1.8, 1.4, 1, 0.8, 0.5};
    Signal s(size_t(length * kRate), 0.0);
    const Signal strike = periodicNoise(int64_t(s.size()), band(800, 6000, 0), 1201);
    for (int64_t i = 0; i < int64_t(s.size()); ++i) {
        const double t = double(i) / kRate;
        double v = 0;
        for (int k = 0; k < 8; ++k) v += amps[k] * std::sin(2 * kPi * f0 * ratios[k] * t) * std::exp(-t / decays[k]);
        s[size_t(i)] = v * std::min(1.0, t / 0.002) + 0.3 * strike[size_t(i)] * std::exp(-t / 0.01);
    }
    return fadeEnds(s);
}

// A wave breaking on rocks: a noise swell that darkens as it falls.
Signal waveCrash(uint64_t seed) {
    Rng rng(seed);
    const double length = 3.2, peak = rng.range(0.2, 0.35);
    const int64_t n = int64_t(length * kRate);
    const Signal bright = periodicNoise(n, band(1500, 8000, -0.3), seed ^ 1), dark = periodicNoise(n, band(80, 1500, -0.8), seed ^ 2);
    Signal s(size_t(n), 0.0);
    for (int64_t i = 0; i < n; ++i) {
        const double t = double(i) / kRate;
        const double env = t < peak ? std::pow(t / peak, 2) : std::exp(-(t - peak) / rng.range(0.6, 0.7));
        const double brightness = std::exp(-std::max(0.0, t - peak) / 0.5);
        s[size_t(i)] = env * (dark[size_t(i)] + bright[size_t(i)] * brightness);
    }
    return fadeEnds(s);
}

std::vector<float> mono(Signal s, double peakDb) {
    scaleTo({&s}, 0, peakDb);
    return std::vector<float>(s.begin(), s.end());
}

std::string jsonString(const std::string& s) { return jsonQuote(s); }

} // namespace

void writeWav(const std::string& path, const std::vector<float>& samples, int channels, int sampleRate) {
    std::ofstream out(path, std::ios::binary);
    if (!out) throw std::runtime_error("cannot write " + path);
    const uint32_t dataBytes = uint32_t(samples.size() * 2);
    auto u32 = [&](uint32_t v) { out.write(reinterpret_cast<const char*>(&v), 4); };
    auto u16 = [&](uint16_t v) { out.write(reinterpret_cast<const char*>(&v), 2); };
    out.write("RIFF", 4);
    u32(36 + dataBytes);
    out.write("WAVEfmt ", 8);
    u32(16);
    u16(1);
    u16(uint16_t(channels));
    u32(uint32_t(sampleRate));
    u32(uint32_t(sampleRate * channels * 2));
    u16(uint16_t(channels * 2));
    u16(16);
    out.write("data", 4);
    u32(dataBytes);
    std::vector<int16_t> pcm(samples.size());
    for (size_t i = 0; i < samples.size(); ++i) pcm[i] = int16_t(std::lround(std::clamp(double(samples[i]), -1.0, 1.0) * 32767));
    out.write(reinterpret_cast<const char*>(pcm.data()), std::streamsize(pcm.size() * 2));
    if (!out) throw std::runtime_error("cannot write " + path);
}

void writeSynthesizedLibrary(const std::string& directory) {
    fs::create_directories(directory);
    struct Item {
        std::string id, kind;
        std::vector<std::string> tags;
        std::function<std::vector<float>()> make;
        int channels;
    };
    const std::vector<Item> items{
        {"sea_waves", "bed", {"sea", "waves", "seaside"}, seaWaves, 2},
        {"lake_lapping", "bed", {"lake", "water"}, lakeLapping, 2},
        {"stream", "bed", {"river", "stream"}, stream, 2},
        {"waterfall", "bed", {"waterfall"}, waterfall, 2},
        {"wind", "bed", {"wind", "open", "mountain"}, wind, 2},
        {"leaves", "bed", {"leaves", "trees", "plants"}, leaves, 2},
        {"rain", "bed", {"rain"}, rain, 2},
        {"town", "bed", {"town"}, town, 2},
        {"fire", "bed", {"fire"}, fire, 2},
        {"gull_1", "point", {"gull", "bird"}, [] { return mono(gull(1001), -3); }, 1},
        {"gull_2", "point", {"gull", "bird"}, [] { return mono(gull(1002), -3); }, 1},
        {"gull_3", "point", {"gull", "bird"}, [] { return mono(gull(1003), -3); }, 1},
        {"songbird_1", "point", {"songbird", "bird"}, [] { return mono(songbird(1101), -3); }, 1},
        {"songbird_2", "point", {"songbird", "bird"}, [] { return mono(songbird(1102), -3); }, 1},
        {"songbird_3", "point", {"songbird", "bird"}, [] { return mono(songbird(1103), -3); }, 1},
        {"songbird_4", "point", {"songbird", "bird"}, [] { return mono(songbird(1104), -3); }, 1},
        {"bell_1", "point", {"bell"}, [] { return mono(bell(), -3); }, 1},
        {"wave_crash_1", "point", {"wave_crash"}, [] { return mono(waveCrash(1301), -3); }, 1},
        {"wave_crash_2", "point", {"wave_crash"}, [] { return mono(waveCrash(1302), -3); }, 1},
    };
    std::ostringstream index;
    index << "{\"schema_version\":1,\"entries\":[\n";
    for (size_t k = 0; k < items.size(); ++k) {
        const Item& it = items[k];
        const std::vector<float> samples = it.make();
        const std::string file = it.id + ".wav";
        writeWav((fs::path(directory) / file).string(), samples, it.channels, kRate);
        index << (k ? ",\n" : "") << " {\"id\":" << jsonString(it.id) << ",\"kind\":" << jsonString(it.kind) << ",\"file\":" << jsonString(file) << ",\"tags\":[";
        for (size_t t = 0; t < it.tags.size(); ++t) index << (t ? "," : "") << jsonString(it.tags[t]);
        index << "],\"origin\":\"synthesized\",\"license\":\"CC0-1.0\",\"author\":\"Madoverse (madoverse-make-sounds)\",\"source\":\"synthesized locally\""
              << ",\"sha256\":" << jsonString(sha256File((fs::path(directory) / file).string())) << ",\"duration_s\":"
              << double(samples.size() / size_t(it.channels)) / kRate << '}';
    }
    index << "\n]}\n";
    const fs::path tmp = fs::path(directory) / "library.json.tmp";
    std::ofstream(tmp) << index.str();
    fs::rename(tmp, fs::path(directory) / "library.json");
}

std::vector<const SoundLibraryEntry*> SoundLibrary::find(const std::string& tag, const std::string& kind) const {
    std::vector<const SoundLibraryEntry*> out;
    for (const auto& e : entries)
        if (e.kind == kind && std::find(e.tags.begin(), e.tags.end(), tag) != e.tags.end()) out.push_back(&e);
    std::stable_sort(out.begin(), out.end(), [](const SoundLibraryEntry* a, const SoundLibraryEntry* b) {
        if ((a->origin == "recorded") != (b->origin == "recorded")) return a->origin == "recorded";
        return a->id < b->id;
    });
    return out;
}

std::string SoundLibrary::path(const SoundLibraryEntry& e) const { return (fs::path(directory) / e.file).string(); }

SoundLibrary loadSoundLibrary(const std::string& directory) {
    std::ifstream in(fs::path(directory) / "library.json");
    if (!in) throw std::runtime_error("no sound library at " + directory + " (library.json)");
    std::ostringstream text;
    text << in.rdbuf();
    const Json root = Json::parse(text.str());
    const Json* entries = root.isObject() ? root.find("entries") : nullptr;
    if (!entries || !entries->isArray()) throw std::runtime_error("sound library: \"entries\" missing");
    SoundLibrary lib;
    lib.directory = directory;
    for (size_t i = 0; i < entries->items().size(); ++i) {
        const Json& e = entries->items()[i];
        const std::string where = "sound library entry " + std::to_string(i);
        auto str = [&](const char* key, bool required) {
            const Json* v = e.isObject() ? e.find(key) : nullptr;
            if (!v || !v->isString()) {
                if (required) throw std::runtime_error(where + ": \"" + key + "\" missing");
                return std::string();
            }
            return v->string();
        };
        SoundLibraryEntry x;
        x.id = str("id", true);
        x.kind = str("kind", true);
        if (x.kind != "bed" && x.kind != "point") throw std::runtime_error(where + ": kind must be bed or point");
        x.file = str("file", true);
        if (fs::path(x.file).is_absolute() || x.file.find("..") != std::string::npos) throw std::runtime_error(where + ": file must stay in the library");
        x.origin = str("origin", true);
        x.license = str("license", true);
        x.author = str("author", false);
        x.source = str("source", false);
        x.sha256 = str("sha256", true);
        if (const Json* tags = e.find("tags"); tags && tags->isArray())
            for (const auto& t : tags->items())
                if (t.isString()) x.tags.push_back(t.string());
        if (const Json* d = e.find("duration_s"); d && d->isNumber()) x.durationS = d->number();
        const std::string file = lib.path(x);
        if (!fs::exists(file)) throw std::runtime_error(where + ": missing file " + x.file);
        if (sha256File(file) != x.sha256) throw std::runtime_error(where + ": " + x.file + " does not match its sha256");
        lib.entries.push_back(x);
    }
    return lib;
}

} // namespace madoverse
