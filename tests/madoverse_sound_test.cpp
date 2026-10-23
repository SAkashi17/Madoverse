// Ambient sound from several sources (SPEC 6.8, 11.3, F56; T58) and the element rules of SPEC 5.9
// (T57, the rule part) without a sound card:
// - sound.json parsing and its references to the pack,
// - the event schedule: a pure function of seed and time (any query order, after 99 days), every
//   gap within the declared interval,
// - left/right placement (front: equal; +90: right only), quieter and duller away from the front,
// - beds that loop without a seam, gains that follow the gust, sources linked to particles that
//   only play while one is in the window and from it,
// - the renderer following a clock through pause, resume, seek and a scene fade without clicks,
// - the synthesized library (deterministic, seamless beds, checked hashes, recordings preferred),
// - the rules from elements to motion and sound (no sound or motion for what is absent, low
//   confidence Off, people never moved).
#include "madoverse/audio.hpp"
#include "madoverse/motion.hpp"
#include "madoverse/pack.hpp"
#include "madoverse/scene_elements.hpp"
#include "madoverse/sound.hpp"
#include "madoverse/sound_library.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <stdexcept>

#include <unistd.h>

using namespace madoverse;
namespace fs = std::filesystem;

namespace {

int checks = 0;
constexpr int kRate = 48000;
constexpr double kPi = 3.14159265358979323846;

void expect(bool condition, const std::string& message) {
    ++checks;
    if (!condition) throw std::runtime_error(message);
}

template <typename F>
bool throwsWith(F f, const std::string& text) {
    try {
        f();
    } catch (const std::exception& e) {
        return std::string(e.what()).find(text) != std::string::npos;
    }
    return false;
}

std::shared_ptr<const AudioClip> tone(double hz, double seconds, double amplitude) {
    auto c = std::make_shared<AudioClip>();
    c->sampleRate = kRate;
    const int64_t n = int64_t(seconds * kRate);
    c->samples.resize(size_t(2 * n));
    for (int64_t i = 0; i < n; ++i) c->samples[size_t(2 * i)] = c->samples[size_t(2 * i + 1)] = float(amplitude * std::sin(2 * kPi * hz * double(i) / kRate));
    return c;
}

std::vector<float> render(const SoundScene& s, double start, uint32_t frames) {
    std::vector<float> out(size_t(frames) * 2);
    s.render(start, 1.0, frames, out.data());
    return out;
}

MotionSpec birdsMotion(double gust, bool enabled = true) {
    return parseMotion(std::string(R"({"schema_version":1,"wind":{"direction_deg":90,"speed":0.3,"gust_strength":)") + std::to_string(gust) +
                       R"(,"seed":7},"effects":[{"id":"gulls","type":"particles","kind":"birds","count":8,"depth_m":[15,40],"enabled":)" +
                       (enabled ? "true" : "false") + "}]}");
}

void parsing() {
    const SoundSpec s = parseSound(R"({"schema_version":1,"seed":1729,
        "beds":[{"id":"sea_bed","asset_id":"sea_base","gain_db":-12,"wind_gain_db":3}],
        "point_sources":[{"id":"gulls","asset_ids":["gull_1","gull_2","gull_3"],"azimuth_deg":30,"elevation_deg":10,"distance_m":60,
                          "gain_db":-18,"interval_s":[8,25],"link":{"effect":"gulls"},"enabled":true}]})");
    expect(s.seed == 1729 && s.beds.size() == 1 && s.points.size() == 1 && s.points[0].assetIds.size() == 3 && s.points[0].linkEffect == "gulls" &&
               s.beds[0].windGainDb == 3,
           "the SPEC 6.8 example parses");
    const std::pair<const char*, const char*> bad[] = {
        {R"({"schema_version":2})", "schema_version"},
        {R"({"schema_version":1,"beds":[{"id":"a","asset_id":"x","volume":1}]})", "unknown key"},
        {R"({"schema_version":1,"point_sources":[{"id":"p","asset_ids":["x"]}]})", "needs azimuth_deg"},
        {R"({"schema_version":1,"point_sources":[{"id":"p","asset_ids":["x"],"azimuth_deg":0,"interval_s":[9,3]}]})", "shortest above longest"},
        {R"({"schema_version":1,"point_sources":[{"id":"p","asset_ids":["x"],"azimuth_deg":200}]})", "azimuth_deg"},
        {R"({"schema_version":1,"beds":[{"id":"a","asset_id":"x"}],"point_sources":[{"id":"a","asset_ids":["x"],"azimuth_deg":0}]})", "duplicate id"},
        {R"({"schema_version":1,"beds":[{"id":"a","asset_id":"x","gain_db":20}]})", "gain_db"},
    };
    for (const auto& [text, why] : bad) {
        const auto& t = text; // captured structured bindings are C++20
        expect(throwsWith([&] { parseSound(t); }, why), std::string("refused: ") + why);
    }
    // References against the pack.
    auto asset = [](const char* id, const char* kind) {
        PackAsset a;
        a.id = id;
        a.kind = kind;
        a.path = std::string(id) + ".wav";
        return a;
    };
    PackManifest pack;
    pack.assets = {asset("sea_base", "audio"), asset("gull_1", "audio"), asset("gull_2", "audio"), asset("gull_3", "audio"), asset("photo", "image")};
    const MotionSpec motion = birdsMotion(0.2);
    checkSoundReferences(s, pack, &motion);
    ++checks;
    PackManifest extra = pack;
    extra.assets.push_back(asset("spare", "audio"));
    expect(throwsWith([&] { checkSoundReferences(s, extra, &motion); }, "not used"), "an unused audio asset is refused");
    expect(throwsWith([&] { checkSoundReferences(s, pack, nullptr); }, "link.effect"), "a link needs motion.json");
    SoundSpec image = s;
    image.beds[0].assetId = "photo";
    expect(throwsWith([&] { checkSoundReferences(image, pack, &motion); }, "not audio"), "a bed must be audio");
    const MotionSpec noBirds = parseMotion(R"({"schema_version":1,"effects":[{"id":"gulls","type":"light_drift"}]})");
    expect(throwsWith([&] { checkSoundReferences(s, pack, &noBirds); }, "not a particles effect"), "a link must name particles");
}

void placement() {
    const auto front = panGains(0), right = panGains(90), left = panGains(-90);
    expect(std::abs(front[0] - std::sqrt(0.5)) < 1e-12 && std::abs(front[1] - std::sqrt(0.5)) < 1e-12, "T58 the front plays equally left and right");
    expect(std::abs(right[0]) < 1e-12 && std::abs(right[1] - 1) < 1e-12 && std::abs(left[0] - 1) < 1e-12 && std::abs(left[1]) < 1e-12,
           "T58 +90 degrees plays on the right only, -90 on the left only");
    for (double a = -180; a <= 180; a += 7.5) {
        const auto g = panGains(a);
        expect(std::abs(g[0] * g[0] + g[1] * g[1] - 1) < 1e-12, "equal power at every azimuth");
    }
    expect(offAxisGain(0, 0) == 1 && offAxisGain(60, 0) == 1 && std::abs(offAxisGain(180, 0) - 0.5) < 1e-12 && offAxisGain(120, 0) < 1,
           "quieter away from the front (-6 dB behind)");
    expect(dullnessBand(0, 0, 20) == 0 && dullnessBand(80, 0, 20) == 1 && dullnessBand(170, 0, 20) == 3 && dullnessBand(0, 0, 500) == 1,
           "duller away from the front and far away");
    // In the mix: a steady tone from +90 (right only), 0 (equal) and -90 (left only).
    for (double az : {90.0, 0.0, -90.0}) {
        SoundSpec spec;
        SoundPoint p;
        p.id = "beep";
        p.assetIds = {"beep"};
        p.azimuthDeg = az;
        p.distanceM = 10;
        p.gainDb = 0;
        p.intervalS = {4, 4};
        spec.points = {p};
        const SoundScene scene(spec, {{"beep", tone(500, 1, 0.5)}}, nullptr, {0, 0, 0}, SoundView{});
        const auto events = scene.events(0, 9);
        expect(events.size() == 2 && std::abs(events[0].startS - 2) < 1e-9 && std::abs(events[1].startS - 6) < 1e-9,
               "a fixed interval of 4 s plays at 2, 6, 10 s ...");
        const auto block = render(scene, 2.25 * kRate, 4800);
        double l = 0, r = 0;
        for (size_t i = 0; i < 4800; ++i) l += block[2 * i] * block[2 * i], r += block[2 * i + 1] * block[2 * i + 1];
        if (az > 0) expect(l < 1e-12 && r > 1, "T58 +90: right only");
        else if (az < 0) expect(r < 1e-12 && l > 1, "T58 -90: left only");
        else expect(std::abs(l - r) < 1e-6 * l, "T58 front: left equals right");
    }
}

void schedule() {
    SoundSpec spec;
    SoundPoint p;
    p.id = "calls";
    p.assetIds = {"a", "b", "c"};
    p.azimuthDeg = 20;
    p.intervalS = {8, 25};
    spec.points = {p};
    spec.seed = 42;
    const std::map<std::string, std::shared_ptr<const AudioClip>> clips{{"a", tone(800, 0.5, 0.3)}, {"b", tone(900, 0.7, 0.3)}, {"c", tone(1000, 0.4, 0.3)}};
    const SoundScene one(spec, clips, nullptr, {0, 0, 0}, SoundView{}), two(spec, clips, nullptr, {0, 0, 0}, SoundView{});
    const auto all = one.events(0, 3600);
    auto halves = two.events(1800, 3600);
    const auto first = two.events(0, 1800);
    halves.insert(halves.begin(), first.begin(), first.end());
    expect(all.size() == halves.size(), "the same events whatever the order of the questions");
    std::map<std::string, int> used;
    for (size_t i = 0; i < all.size(); ++i) {
        expect(all[i].startS == halves[i].startS && all[i].assetId == halves[i].assetId && all[i].gainDb == halves[i].gainDb, "T58 events from seed and time only");
        if (i) expect(all[i].startS - all[i - 1].startS >= 8 - 1e-9 && all[i].startS - all[i - 1].startS <= 25 + 1e-9, "every gap within interval_s");
        ++used[all[i].assetId];
    }
    expect(all.size() > 3600 / 25 && all.size() < 3600 / 8 + 1 && used.size() == 3, "an hour of calls, all three sounds used");
    // After 99 days, with the same rules.
    const double late = 99.0 * 86400;
    const auto far = one.events(late, late + 600);
    for (size_t i = 1; i < far.size(); ++i) expect(far[i].startS - far[i - 1].startS >= 8 - 1e-6 && far[i].startS - far[i - 1].startS <= 25 + 1e-6, "99 days on");
    expect(far.size() >= 600 / 25, "still playing after 99 days");
    spec.seed = 43;
    const SoundScene other(spec, clips, nullptr, {0, 0, 0}, SoundView{});
    expect(other.events(0, 600).front().startS != one.events(0, 600).front().startS, "another seed, other times");
}

void bedsAndGusts() {
    // A tone that is not periodic in its length: the crossfade must hide the join.
    SoundSpec spec;
    SoundBed bed;
    bed.id = "hum";
    bed.assetId = "hum";
    bed.gainDb = 0;
    bed.windGainDb = 6;
    spec.beds = {bed};
    auto motion = std::make_shared<const MotionSpec>(birdsMotion(1.0));
    const SoundScene scene(spec, {{"hum", tone(220, 3.3, 0.5)}}, motion, {0, 0, 0}, SoundView{});
    const int64_t loop = scene.bedLoopFrames(0);
    expect(loop == int64_t(3.3 * kRate) - kRate / 2, "the bed loops after its length minus the 0.5 s crossfade");
    // Calm moments: compare the seam with ordinary steps at the same gain.
    double calm = -1;
    for (double t = 0; t < 4000 && calm < 0; t += 1)
        if (windGust(motion->wind, t) == 0 && windGust(motion->wind, t + 30) == 0) calm = t;
    expect(calm >= 0, "a calm half minute exists");
    const double seam = std::ceil(calm * kRate / double(loop)) * double(loop);
    const auto around = render(scene, seam - 2400, 4800), elsewhere = render(scene, seam + 4800, 4800);
    double seamStep = 0, step = 0;
    for (size_t i = 1; i < 4800; ++i) {
        seamStep = std::max(seamStep, double(std::abs(around[2 * i] - around[2 * i - 2])));
        step = std::max(step, double(std::abs(elsewhere[2 * i] - elsewhere[2 * i - 2])));
    }
    expect(seamStep < 1.3 * step, "T58 the bed loops without a step (" + std::to_string(seamStep) + " vs " + std::to_string(step) + ")");
    const auto a = render(scene, seam + 9600, 960), b = render(scene, seam + 9600 + double(loop), 960);
    double same = 0;
    for (size_t i = 0; i < a.size(); ++i) same = std::max(same, double(std::abs(a[i] - b[i])) / std::max(1e-9, double(std::abs(a[i])) + 1e-3));
    // (the gust may differ between the two times; compare the shape, not the level)
    double gustA = windGust(motion->wind, (seam + 9600) / kRate), gustB = windGust(motion->wind, (seam + 9600 + double(loop)) / kRate);
    if (gustA == 0 && gustB == 0) expect(same < 1e-4, "the bed repeats every loop");
    // Gains follow the gust: wind_gain_db at the strongest gust, nothing when calm.
    double most = 0;
    double gustTime = 0;
    for (double t = 0; t < 4000; t += 0.25) {
        const double g = windGust(motion->wind, t);
        if (g > most) most = g, gustTime = t;
    }
    expect(most > 0.95, "a strong gust within the first hour");
    expect(std::abs(scene.bedGainDb(0, calm) - 0) < 1e-12 && std::abs(scene.bedGainDb(0, gustTime) - 6 * most) < 1e-9, "T58 the bed rises with the gust");
    auto rms = [](const std::vector<float>& v) {
        double s = 0;
        for (size_t i = 0; i < v.size(); i += 2) s += v[i] * v[i];
        return std::sqrt(s / double(v.size() / 2));
    };
    const double ratio = rms(render(scene, gustTime * kRate, 9600)) / rms(render(scene, calm * kRate + 48000, 9600));
    expect(std::abs(20 * std::log10(ratio) - 6 * most) < 0.6, "T58 louder by the gust's share of 6 dB (" + std::to_string(20 * std::log10(ratio)) + " dB)");
    // Purity: one block equals its halves, before or after other positions were rendered.
    const auto whole = render(scene, 123456, 4800);
    render(scene, 9e6, 4800);
    const auto h1 = render(scene, 123456, 2400), h2 = render(scene, 123456 + 2400, 2400);
    bool equal = true;
    for (size_t i = 0; i < 4800; ++i) equal = equal && whole[i] == h1[i] && whole[4800 + i] == h2[i];
    expect(equal, "the mix is a pure function of position");
}

void linkedParticles() {
    auto motion = std::make_shared<const MotionSpec>(birdsMotion(0.2));
    SoundSpec spec;
    SoundPoint p;
    p.id = "calls";
    p.assetIds = {"call"};
    p.linkEffect = "gulls";
    p.intervalS = {1, 3};
    spec.points = {p};
    const std::map<std::string, std::shared_ptr<const AudioClip>> clips{{"call", tone(1200, 0.4, 0.4)}};
    SoundView narrow;
    narrow.azimuthMinDeg = -4; // one bird of this seed circles in and out of it
    narrow.azimuthMaxDeg = 0;
    narrow.elevationMinDeg = -10;
    narrow.elevationMaxDeg = 40;
    const SoundScene scene(spec, clips, motion, {0, 0, 0}, narrow);
    const auto events = scene.events(0, 600);
    expect(events.size() > 5 && events.size() < 600 / 3, "linked calls play only part of the time (" + std::to_string(events.size()) + ")");
    for (const auto& e : events) {
        MotionSpec only = *motion;
        const MotionFrame f = evaluateMotion(only, int64_t(std::llround(e.startS * 1e9)), {0, 0, 0});
        double best = 1e300, az = 0;
        for (const auto& q : f.particles) {
            const Vec3 d = q.positionW;
            const double a = std::atan2(d.x, -d.z) * 180 / kPi, el = std::atan2(d.y, std::hypot(d.x, d.z)) * 180 / kPi;
            const double dist = std::sqrt(d.x * d.x + d.y * d.y + d.z * d.z);
            if (a >= -4 && a <= 0 && el >= -10 && el <= 40 && dist < best) best = dist, az = a;
        }
        expect(best < 1e300 && std::abs(az - e.azimuthDeg) < 1e-9 && std::abs(best - e.distanceM) < 1e-9, "T58 a call comes from a bird in the window");
    }
    SoundView nowhere;
    nowhere.azimuthMinDeg = 170;
    nowhere.azimuthMaxDeg = 175;
    expect(SoundScene(spec, clips, motion, {0, 0, 0}, nowhere).events(0, 600).empty(), "no bird in the window: no call");
    auto off = std::make_shared<const MotionSpec>(birdsMotion(0.2, false));
    expect(SoundScene(spec, clips, off, {0, 0, 0}, narrow).events(0, 600).empty(), "birds switched off: no call");
}

void noClicks() {
    // Bed and point sounds through the renderer as the device would ask for them, with pause,
    // resume, seek and a scene fade: no sample step above what the sounds themselves make.
    SoundSpec spec;
    SoundBed bed;
    bed.id = "hum";
    bed.assetId = "hum";
    bed.gainDb = -6;
    spec.beds = {bed};
    SoundPoint p;
    p.id = "beep";
    p.assetIds = {"beep"};
    p.azimuthDeg = 30;
    p.gainDb = -6;
    p.intervalS = {0.7, 1.3};
    spec.points = {p};
    auto scene = std::make_shared<const SoundScene>(spec, std::map<std::string, std::shared_ptr<const AudioClip>>{{"hum", tone(220, 2.7, 0.5)}, {"beep", tone(700, 0.3, 0.5)}},
                                                    nullptr, Vec3{0, 0, 0}, SoundView{});
    double own = 0;
    {
        const auto v = render(*scene, 0, 20 * kRate);
        for (size_t i = 2; i < v.size(); ++i) own = std::max(own, double(std::abs(v[i] - v[i - 2])));
    }
    AudioRenderer renderer(std::static_pointer_cast<const AudioSignal>(scene), kRate);
    renderer.setGain(0, false);
    PlaybackClock clock(int64_t(100) * 86400 * 1'000'000'000, true);
    const int64_t t0 = 1'000'000'000;
    clock.play(t0);
    renderer.follow(clock);
    std::vector<float> buffer(960);
    double worst = 0, last[2] = {0, 0};
    bool started = false;
    for (int64_t k = 0; k < 12LL * kRate; k += 480) {
        const int64_t now = t0 + k * 1'000'000'000 / kRate;
        if (k == 2 * kRate) clock.pause(now), renderer.follow(clock);
        if (k == 3 * kRate) clock.play(now), renderer.follow(clock);
        if (k == 5 * kRate) clock.seek(40'000'000'000, now), renderer.follow(clock);
        if (k == 7 * kRate) renderer.setTransition(0, 250);
        if (k == 8 * kRate) renderer.setTransition(1, 250);
        renderer.render(buffer.data(), 480, now);
        for (int j = 0; j < 480; ++j)
            for (int c = 0; c < 2; ++c) {
                const double v = buffer[size_t(2 * j + c)];
                if (started) worst = std::max(worst, std::abs(v - last[c]));
                last[c] = v;
            }
        started = true;
    }
    expect(worst <= 1.05 * own + 1e-6, "T58 no clicks through pause, resume, seek and scene fades (" + std::to_string(worst) + " vs " + std::to_string(own) + ")");
    expect(renderer.stats().seekCrossfades == 1, "the seek crossfades");
    // Cost on the device thread: a minute of this mix in 10 ms blocks (reported, not judged).
    const auto start = std::chrono::steady_clock::now();
    std::vector<float> block(960);
    for (int64_t k = 0; k < 60LL * kRate; k += 480) scene->render(double(k), 1.0, 480, block.data());
    const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
    std::cout << "mix cost: " << ms << " ms of CPU for 60 s of a bed and a point source (" << ms / 600 << " % of one core)\n";
}

void library(const fs::path& work) {
    const fs::path a = work / "lib_a", b = work / "lib_b";
    writeSynthesizedLibrary(a.string());
    writeSynthesizedLibrary(b.string());
    auto read = [](const fs::path& f) {
        std::ifstream in(f);
        std::ostringstream s;
        s << in.rdbuf();
        return s.str();
    };
    expect(read(a / "library.json") == read(b / "library.json"), "the synthesized library is the same every time (hashes included)");
    SoundLibrary lib = loadSoundLibrary(a.string());
    expect(lib.entries.size() == 19 && lib.find("gull", "point").size() == 3 && lib.find("songbird", "point").size() == 4 && lib.find("sea", "bed").size() == 1,
           "beds and calls with their tags");
    for (const auto& e : lib.entries) {
        expect(e.license == "CC0-1.0" && e.origin == "synthesized", "synthesized CC0 sounds");
        if (e.kind != "bed") continue;
        const AudioClip c = loadAudioClip(lib.path(e), kRate, 256ull << 20);
        std::vector<double> steps;
        for (int64_t i = 1; i < c.frames(); i += 3) steps.push_back(std::abs(c.samples[size_t(2 * i)] - c.samples[size_t(2 * i - 2)]));
        std::sort(steps.begin(), steps.end());
        const double wrap = std::abs(c.samples[0] - c.samples[size_t(2 * (c.frames() - 1))]);
        expect(wrap <= steps[steps.size() * 99 / 100], "T58 bed " + e.id + " repeats without a step");
        double peak = 0;
        for (float v : c.samples) peak = std::max(peak, double(std::abs(v)));
        expect(peak < 0.75, "bed " + e.id + " has headroom");
    }
    // A recording the user added is preferred; a changed file is refused.
    fs::copy_file(a / "gull_1.wav", a / "my_gull.wav");
    std::string index = read(a / "library.json");
    const std::string entry = std::string(R"({"id":"my_gull","kind":"point","file":"my_gull.wav","tags":["gull"],"origin":"recorded","license":"own recording",)") +
                              R"("author":"me","sha256":")" + sha256File((a / "my_gull.wav").string()) + "\"},\n";
    index.insert(index.find('[') + 2, entry);
    std::ofstream(a / "library.json") << index;
    expect(loadSoundLibrary(a.string()).find("gull", "point").front()->id == "my_gull", "recordings first");
    std::ofstream(a / "my_gull.wav", std::ios::app) << "x";
    expect(throwsWith([&] { loadSoundLibrary(a.string()); }, "sha256"), "a changed file is refused");
}

ElementSummary present(double area, double confidence, double azimuth = 0, double distance = 50) {
    ElementSummary s;
    s.areaRatio = area;
    s.confidence = confidence;
    s.azimuthDeg = azimuth;
    s.distanceM = distance;
    return s;
}

// Every sound and motion of a plan belongs to an element that is in the picture (T57: nothing
// that is not there), and switched-on things only to confident ones.
void groundedIn(ScenePlan& p, const ElementSummaries& e, const std::string& what) {
    auto shown = [&](const std::string& id) {
        for (int k = 0; k < kSceneElements; ++k)
            if (id == toString(SceneElement(k))) return e[size_t(k)].present();
        return false;
    };
    for (const auto& item : p.items) {
        if (item.kind == "detected") expect(shown(item.id), what + ": " + item.id + " is in the picture");
        for (const auto& f : item.from) expect(shown(f), what + ": " + item.id + " comes from " + f + ", which is in the picture");
        if (item.kind == "detected" && item.enabled) expect(item.summary.confidence >= kElementMinConfidence, what + ": only confident elements are on");
    }
    for (const auto& b : p.beds) expect(p.item(b.item) != nullptr, what + ": bed " + b.id + " belongs to a listed item");
    for (const auto& s : p.points) expect(p.item(s.item) != nullptr, what + ": " + s.id + " belongs to a listed item");
}

void rules() {
    {
        ElementSummaries e{};
        e[size_t(SceneElement::sky)] = present(0.3, 0.95, 0, 1000);
        e[size_t(SceneElement::sea)] = present(0.25, 0.9, -10, 80);
        e[size_t(SceneElement::beach)] = present(0.05, 0.8, 20, 20);
        ScenePlan p = planScene(e, 60);
        groundedIn(p, e, "seaside");
        expect(p.skyDrift && p.skyDriftEnabled && p.birds.wanted && p.birds.enabled && !p.lightDrift && !p.mist, "seaside: clouds and birds");
        expect(p.beds.size() == 1 && p.beds[0].tag == "sea" && p.beds[0].enabled, "seaside: the sea's bed");
        std::vector<std::string> points;
        for (const auto& s : p.points) points.push_back(s.id + ":" + s.tag + ":" + s.linkEffect);
        expect(points == std::vector<std::string>({"bird_calls:gull:birds", "waves:wave_crash:"}), "seaside: gulls linked to the birds, waves from the sea");
        const auto& waves = p.points[1];
        expect(waves.azimuthDeg == -10 && waves.distanceM == 80, "the waves come from where the sea is");
        expect(p.birds.nearM >= 8 && p.birds.farM > p.birds.nearM, "birds around the far layer");
        // The sea seen with low confidence: listed, but Off with its sounds and the birds it implies.
        e[size_t(SceneElement::sea)].confidence = 0.4;
        e[size_t(SceneElement::beach)] = {};
        p = planScene(e, 60);
        groundedIn(p, e, "unsure sea");
        expect(!p.item("sea")->enabled && !p.beds[0].enabled && !p.points[1].enabled && !p.birds.enabled, "T57 low confidence starts Off, with what it brings");
    }
    {
        ElementSummaries e{};
        e[size_t(SceneElement::trees)] = present(0.4, 0.9, 5, 10);
        e[size_t(SceneElement::plants)] = present(0.1, 0.9, 0, 4);
        ScenePlan p = planScene(e, 30);
        groundedIn(p, e, "no sky");
        expect(!p.birds.wanted && !p.skyDrift && p.beds.size() == 1 && p.beds[0].tag == "leaves" && p.beds[0].windGainDb == 6 && p.points.empty(),
               "a wood without sky: leaves that follow the wind, no birds");
    }
    {
        ElementSummaries e{};
        e[size_t(SceneElement::sky)] = present(0.2, 0.9, 0, 1000);
        e[size_t(SceneElement::town)] = present(0.5, 0.9, 3, 120);
        e[size_t(SceneElement::movers)] = present(0.06, 0.9, -8, 15);
        ScenePlan p = planScene(e, 120);
        groundedIn(p, e, "town");
        const ListedItem* movers = p.item("movers");
        expect(p.lightDrift && p.lightDriftEnabled && movers && !movers->enabled && movers->motion.empty() && movers->sound.empty() &&
                   movers->candidates == std::vector<std::string>({"video_patch"}),
               "T57 people and cars are never moved; a partial video is offered");
        expect(p.beds.size() == 1 && p.beds[0].tag == "town" && p.points.size() == 1 && p.points[0].tag == "bell" && !p.birds.wanted, "a town: murmur and a bell");
    }
    {
        ElementSummaries e{};
        e[size_t(SceneElement::sky)] = present(0.4, 0.9, 0, 1000);
        e[size_t(SceneElement::mountain)] = present(0.3, 0.9, 0, 3000);
        ScenePlan p = planScene(e, 400);
        groundedIn(p, e, "mountains");
        expect(p.mist && p.item("mist") && !p.item("mist")->enabled && p.beds.size() == 1 && p.beds[0].tag == "wind" && p.beds[0].enabled && p.birds.wanted,
               "mountains: haze offered (Off), the wind, birds");
    }
    {
        const ScenePlan p = planScene(ElementSummaries{}, 30);
        expect(p.items.empty() && p.beds.empty() && p.points.empty() && !p.birds.wanted && !p.skyDrift, "nothing detected: nothing added");
    }
    expect(elementGainDb(-14, 0.3, 20) == -14 && std::abs(elementGainDb(-14, 0.03, 20) + 24) < 1e-9 && std::abs(elementGainDb(-14, 0.3, 120) + 26) < 1e-9,
           "loudness from size and distance");
    expect(sceneItemsJson(planScene(ElementSummaries{}, 30).items) == "[]", "an empty list");
}

} // namespace

// A rain bed linked to the glass drops (glass_drops rain_link, SPEC 12.8, T59): it follows the rain's
// strength (at the intensity: its own gain; as the rain eases, quieter by 20 log10 of the share);
// an unlinked bed does not. The check of the pack refuses a rain_link nobody has.
void rainLink() {
    SoundSpec spec;
    SoundBed rain, hum;
    rain.id = "rain_bed", rain.assetId = "rain", rain.gainDb = -14;
    hum.id = "hum", hum.assetId = "hum", hum.gainDb = -20;
    spec.beds = {rain, hum};
    auto motion = std::make_shared<const MotionSpec>(parseMotion(R"({"schema_version":1,"wind":{"seed":3,"gust_strength":0},"effects":[
        {"id":"drops","type":"glass_drops","intensity":0.7,"rain_link":["rain_bed"]}]})"));
    const SoundScene scene(spec, {{"rain", tone(300, 3, 0.3)}, {"hum", tone(220, 3, 0.3)}}, motion, {0, 0, 0}, SoundView{});
    double quietest = 0;
    for (double t = 0; t < 2000; t += 13) {
        const double share = rainStrength(*motion->glassDrops(), motion->wind, t) / 0.7;
        expect(std::abs(scene.bedGainDb(0, t) - (-14 + 20 * std::log10(share))) < 1e-9 && scene.bedGainDb(1, t) == -20,
               "T59 the linked rain bed follows the rain's strength, the other bed does not");
        quietest = std::min(quietest, scene.bedGainDb(0, t) + 14);
    }
    expect(quietest < -1 && quietest > -5.3, "T59 the rain bed eases with the rain (" + std::to_string(quietest) + " dB)");
    PackManifest pack;
    for (const char* id : {"rain", "hum"}) {
        PackAsset a;
        a.id = id, a.kind = "audio", a.path = std::string(id) + ".wav";
        pack.assets.push_back(a);
    }
    checkSoundReferences(spec, pack, motion.get());
    auto unknown = std::make_shared<const MotionSpec>(parseMotion(R"({"schema_version":1,"effects":[
        {"id":"drops","type":"glass_drops","rain_link":["thunder"]}]})"));
    bool refused = false;
    try {
        checkSoundReferences(spec, pack, unknown.get());
    } catch (const std::exception& e) {
        refused = std::string(e.what()).find("rain_link thunder") != std::string::npos;
    }
    expect(refused, "T59 a rain_link that is neither in motion.json nor in sound.json is refused");

    // The user's rain (SPEC 2.4): the Window's scale, followed live. The bed and a linked point source
    // (whose events are cached) change with it; 0 is silence; the other bed stays.
    SoundSpec withCalls = spec;
    SoundPoint drip;
    drip.id = "drip", drip.assetIds = {"hum"}, drip.azimuthDeg = 0, drip.gainDb = -10, drip.intervalS = {1, 2};
    withCalls.points = {drip};
    auto linked = std::make_shared<const MotionSpec>(parseMotion(R"({"schema_version":1,"wind":{"seed":3,"gust_strength":0},"effects":[
        {"id":"drops","type":"glass_drops","intensity":0.4,"rain_link":["rain_bed","drip"]}]})"));
    SoundScene live(withCalls, {{"rain", tone(300, 3, 0.3)}, {"hum", tone(220, 3, 0.3)}}, linked, {0, 0, 0}, SoundView{});
    auto userScale = std::make_shared<std::atomic<double>>(1.0);
    live.followRainScale(userScale);
    const double at = 321.0, base = live.bedGainDb(0, at);
    const double callBase = live.events(at, at + 30).at(0).gainDb;
    userScale->store(0.5);
    expect(std::abs(live.bedGainDb(0, at) - (base + 20 * std::log10(0.5))) < 1e-9 && live.bedGainDb(1, at) == -20,
           "rain: half the rain, the rain bed 6 dB quieter, the other bed the same");
    expect(std::abs(live.events(at, at + 30).at(0).gainDb - (callBase + 20 * std::log10(0.5))) < 1e-9, "rain: a linked call too (cached or not)");
    userScale->store(2.0);
    expect(std::abs(live.bedGainDb(0, at) - (base + 20 * std::log10(2.0))) < 1e-9, "rain: twice the rain (0.4 x 2 <= 1), 6 dB louder");
    userScale->store(0.0);
    expect(live.bedGainDb(0, at) <= -120 && live.bedGainDb(1, at) == -20, "rain: no rain, the rain bed silent");
}

int main() {
    const fs::path work = fs::temp_directory_path() / ("madoverse-sound-test-" + std::to_string(::getpid()));
    try {
        fs::create_directories(work);
        parsing();
        placement();
        schedule();
        bedsAndGusts();
        linkedParticles();
        noClicks();
        rainLink();
        library(work);
        rules();
        fs::remove_all(work);
    } catch (const std::exception& e) {
        std::cerr << "FAIL after " << checks << " checks: " << e.what() << "\n(work directory kept: " << work << ")\n";
        return 1;
    }
    std::cout << "madoverse sound: " << checks << " checks passed (sound.json, T58 schedule/placement/beds/gusts/links/no clicks, T59 rain link, the user's rain, library, T57 rules)\n";
    return 0;
}
