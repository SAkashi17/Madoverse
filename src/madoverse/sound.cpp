#include "madoverse/sound.hpp"

#include "madoverse/geometry.hpp"
#include "madoverse/json.hpp"
#include "madoverse/pack.hpp"

#include <algorithm>
#include <cmath>
#include <fstream>
#include <regex>
#include <set>
#include <sstream>
#include <stdexcept>

namespace madoverse {

namespace {

constexpr double kPi = 3.14159265358979323846;

[[noreturn]] void bad(const std::string& where, const std::string& message) {
    throw std::runtime_error("sound.json " + where + ": " + message);
}

void allowKeys(const Json& o, const std::string& where, std::initializer_list<const char*> keys) {
    if (!o.isObject()) bad(where, "expected an object");
    for (const auto& [k, v] : o.members()) {
        (void)v;
        bool known = false;
        for (const char* key : keys) known = known || k == key;
        if (!known) bad(where, "unknown key \"" + k + "\"");
    }
}

const Json* needed(const Json& o, const char* key, const std::string& where) {
    const Json* v = o.find(key);
    if (!v) bad(where, std::string("missing \"") + key + "\"");
    return v;
}

double number(const Json& v, const std::string& where, double lo, double hi) {
    if (!v.isNumber()) bad(where, "expected a number");
    const double x = v.number();
    if (!(x >= lo && x <= hi)) {
        std::ostringstream out;
        out << "must be in [" << lo << ", " << hi << "], found " << x;
        bad(where, out.str());
    }
    return x;
}

std::string identifier(const Json& v, const std::string& where) {
    if (!v.isString()) bad(where, "expected a string");
    const std::string s = v.string();
    if (!std::regex_match(s, std::regex("[A-Za-z0-9_][A-Za-z0-9_.-]{0,63}"))) bad(where, "invalid identifier \"" + s + "\"");
    return s;
}

bool flag(const Json& o, const char* key, const std::string& where, bool fallback) {
    const Json* v = o.find(key);
    if (!v) return fallback;
    if (!v->isBool()) bad(where + "." + key, "expected true or false");
    return v->boolean();
}

uint64_t mix64(uint64_t x) {
    x += 0x9e3779b97f4a7c15ull;
    x = (x ^ (x >> 30)) * 0xbf58476d1ce4e5b9ull;
    x = (x ^ (x >> 27)) * 0x94d049bb133111ebull;
    return x ^ (x >> 31);
}
uint64_t hashText(const std::string& s) {
    uint64_t h = 1469598103934665603ull;
    for (unsigned char c : s) h = (h ^ c) * 1099511628211ull;
    return h;
}
double unit(uint64_t h) { return double(h >> 11) * (1.0 / 9007199254740992.0); }

double dbToGain(double db) { return std::pow(10.0, db / 20.0); }

// Zero-phase one-pole low-pass (forward and backward), for the dull versions of point sounds.
std::vector<float> lowPass(const std::vector<float>& x, double cutoffHz, int rate) {
    const double a = 1 - std::exp(-2 * kPi * cutoffHz / rate);
    std::vector<float> y(x.size());
    double s = x.empty() ? 0 : x.front();
    for (size_t i = 0; i < x.size(); ++i) y[i] = float(s += a * (x[i] - s));
    s = y.empty() ? 0 : y.back();
    for (size_t i = y.size(); i-- > 0;) y[i] = float(s += a * (y[i] - s));
    return y;
}

float monoAt(const std::vector<float>& m, double x) {
    const int64_t i = int64_t(x);
    if (i < 0 || i + 1 >= int64_t(m.size())) return 0;
    const float f = float(x - double(i));
    return m[size_t(i)] + (m[size_t(i) + 1] - m[size_t(i)]) * f;
}

constexpr double kVoiceFadeS = 0.01;     // 10 ms at both ends of every played sound (no clicks)
constexpr int kGustGridFrames = 480;     // bed gains follow the gust in 10 ms steps, interpolated

} // namespace

SoundSpec parseSound(const std::string& jsonText) {
    const Json root = Json::parse(jsonText);
    allowKeys(root, "root", {"schema_version", "seed", "beds", "point_sources", "cues"});
    const Json& version = *needed(root, "schema_version", "root");
    if (!version.isNumber() || version.numberText() != "1") bad("schema_version", "must be 1");
    SoundSpec s;
    if (const Json* v = root.find("seed")) {
        if (!v->isNumber() || !std::regex_match(v->numberText(), std::regex("0|[1-9][0-9]{0,14}"))) bad("seed", "expected a non-negative integer below 10^15");
        s.seed = std::stoull(v->numberText());
    }
    std::set<std::string> ids;
    if (const Json* beds = root.find("beds")) {
        if (!beds->isArray()) bad("beds", "expected an array");
        if (beds->items().size() > size_t(kMaxBeds)) bad("beds", "at most " + std::to_string(kMaxBeds) + " beds");
        for (size_t i = 0; i < beds->items().size(); ++i) {
            const std::string where = "beds[" + std::to_string(i) + "]";
            const Json& b = beds->items()[i];
            allowKeys(b, where, {"id", "asset_id", "gain_db", "wind_gain_db", "enabled"});
            SoundBed x;
            x.id = identifier(*needed(b, "id", where), where + ".id");
            if (!ids.insert(x.id).second) bad(where + ".id", "duplicate id " + x.id);
            x.assetId = identifier(*needed(b, "asset_id", where), where + ".asset_id");
            if (const Json* v = b.find("gain_db")) x.gainDb = number(*v, where + ".gain_db", -60, 6);
            if (const Json* v = b.find("wind_gain_db")) x.windGainDb = number(*v, where + ".wind_gain_db", 0, 12);
            x.enabled = flag(b, "enabled", where, true);
            s.beds.push_back(x);
        }
    }
    if (const Json* points = root.find("point_sources")) {
        if (!points->isArray()) bad("point_sources", "expected an array");
        if (points->items().size() > size_t(kMaxPointSources)) bad("point_sources", "at most " + std::to_string(kMaxPointSources) + " point sources");
        for (size_t i = 0; i < points->items().size(); ++i) {
            const std::string where = "point_sources[" + std::to_string(i) + "]";
            const Json& p = points->items()[i];
            allowKeys(p, where, {"id", "asset_ids", "azimuth_deg", "elevation_deg", "distance_m", "gain_db", "interval_s", "link", "enabled"});
            SoundPoint x;
            x.id = identifier(*needed(p, "id", where), where + ".id");
            if (!ids.insert(x.id).second) bad(where + ".id", "duplicate id " + x.id);
            const Json& assets = *needed(p, "asset_ids", where);
            if (!assets.isArray() || assets.items().empty() || assets.items().size() > 16) bad(where + ".asset_ids", "expected 1 to 16 asset ids");
            for (size_t k = 0; k < assets.items().size(); ++k) x.assetIds.push_back(identifier(assets.items()[k], where + ".asset_ids"));
            if (const Json* v = p.find("azimuth_deg")) x.azimuthDeg = number(*v, where + ".azimuth_deg", -180, 180);
            if (const Json* v = p.find("elevation_deg")) x.elevationDeg = number(*v, where + ".elevation_deg", -90, 90);
            if (const Json* v = p.find("distance_m")) x.distanceM = number(*v, where + ".distance_m", 0.5, 100000);
            if (const Json* v = p.find("gain_db")) x.gainDb = number(*v, where + ".gain_db", -60, 6);
            if (const Json* v = p.find("interval_s")) {
                if (!v->isArray() || v->items().size() != 2) bad(where + ".interval_s", "expected [shortest, longest]");
                x.intervalS = {number(v->items()[0], where + ".interval_s[0]", 0.5, 3600), number(v->items()[1], where + ".interval_s[1]", 0.5, 3600)};
                if (x.intervalS[0] > x.intervalS[1]) bad(where + ".interval_s", "shortest above longest");
            }
            if (const Json* v = p.find("link")) {
                allowKeys(*v, where + ".link", {"effect"});
                x.linkEffect = identifier(*needed(*v, "effect", where + ".link"), where + ".link.effect");
            }
            if (x.linkEffect.empty() && !x.azimuthDeg) bad(where, "a point source without a link needs azimuth_deg");
            x.enabled = flag(p, "enabled", where, true);
            s.points.push_back(x);
        }
    }
    if (const Json* cues = root.find("cues")) {
        // Played once after each cue (a cleared trick-art figure, SPEC 6.10), not on a schedule.
        if (!cues->isArray()) bad("cues", "expected an array");
        if (cues->items().size() > size_t(kMaxSoundCues)) bad("cues", "at most " + std::to_string(kMaxSoundCues) + " cue sounds");
        for (size_t i = 0; i < cues->items().size(); ++i) {
            const std::string where = "cues[" + std::to_string(i) + "]";
            const Json& c = cues->items()[i];
            allowKeys(c, where, {"id", "asset_ids", "azimuth_deg", "elevation_deg", "distance_m", "gain_db", "delay_s", "enabled"});
            SoundCue x;
            x.id = identifier(*needed(c, "id", where), where + ".id");
            if (!ids.insert(x.id).second) bad(where + ".id", "duplicate id " + x.id);
            const Json& assets = *needed(c, "asset_ids", where);
            if (!assets.isArray() || assets.items().empty() || assets.items().size() > 16) bad(where + ".asset_ids", "expected 1 to 16 asset ids");
            for (size_t k = 0; k < assets.items().size(); ++k) x.assetIds.push_back(identifier(assets.items()[k], where + ".asset_ids"));
            if (const Json* v = c.find("azimuth_deg")) x.azimuthDeg = number(*v, where + ".azimuth_deg", -180, 180);
            if (const Json* v = c.find("elevation_deg")) x.elevationDeg = number(*v, where + ".elevation_deg", -90, 90);
            if (const Json* v = c.find("distance_m")) x.distanceM = number(*v, where + ".distance_m", 0.1, 100000);
            if (const Json* v = c.find("gain_db")) x.gainDb = number(*v, where + ".gain_db", -60, 6);
            if (const Json* v = c.find("delay_s")) x.delayS = number(*v, where + ".delay_s", 0, 10);
            x.enabled = flag(c, "enabled", where, true);
            s.cues.push_back(x);
        }
    }
    return s;
}

const SoundCue* SoundSpec::cue(const std::string& id) const {
    for (const auto& c : cues)
        if (c.id == id) return &c;
    return nullptr;
}

SoundSpec loadSound(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) throw std::runtime_error("cannot read " + path);
    std::ostringstream text;
    text << in.rdbuf();
    return parseSound(text.str());
}

void checkSoundReferences(const SoundSpec& sound, const PackManifest& pack, const MotionSpec* motion) {
    std::set<std::string> used;
    auto audio = [&](const std::string& id, const std::string& where) {
        const PackAsset* a = pack.asset(id);
        if (!a) bad(where, "unknown asset " + id);
        if (a->kind != "audio") bad(where, "asset " + id + " is not audio");
        used.insert(id);
    };
    for (const auto& b : sound.beds) audio(b.assetId, "bed " + b.id);
    for (const auto& p : sound.points) {
        for (const auto& id : p.assetIds) audio(id, "point source " + p.id);
        if (!p.linkEffect.empty()) {
            const MotionEffect* e = motion ? motion->find(p.linkEffect) : nullptr;
            if (!e) bad("point source " + p.id, "link.effect " + p.linkEffect + " is not in motion.json");
            if (e->type != MotionType::particles) bad("point source " + p.id, "link.effect " + p.linkEffect + " is not a particles effect");
        }
    }
    for (const auto& c : sound.cues)
        for (const auto& id : c.assetIds) audio(id, "cue " + c.id);
    for (const auto& a : pack.assets)
        if (a.kind == "audio" && !used.count(a.id)) bad("assets", "audio asset " + a.id + " is not used by sound.json");
    // glass_drops rain_link (SPEC 6.7): an id not in motion.json is a sound here.
    if (const MotionEffect* g = motion ? motion->glassDrops() : nullptr)
        for (const auto& id : g->rainLink) {
            if (motion->find(id)) continue;
            const bool found = std::any_of(sound.beds.begin(), sound.beds.end(), [&](const SoundBed& b) { return b.id == id; }) ||
                               std::any_of(sound.points.begin(), sound.points.end(), [&](const SoundPoint& q) { return q.id == id; });
            if (!found) bad("glass_drops " + g->id, "rain_link " + id + " is neither in motion.json nor in sound.json");
        }
}

SoundView soundViewOf(const Screens& screens) {
    SoundView v;
    v.eye = screens.layout.referenceEye;
    v.azimuthMinDeg = v.elevationMinDeg = 1e9;
    v.azimuthMaxDeg = v.elevationMaxDeg = -1e9;
    bool any = false;
    for (const auto& s : screens.layout.surfaces) {
        if (!s.enabled) continue;
        const Vec3 right = s.b - s.a, up = s.c - s.a;
        for (double u : {0.0, 0.5, 1.0})
            for (double w : {0.0, 0.5, 1.0}) {
                const Vec3 d = s.a + right * u + up * w - v.eye;
                const double az = std::atan2(d.x, -d.z) * 180 / kPi, el = std::atan2(d.y, std::hypot(d.x, d.z)) * 180 / kPi;
                v.azimuthMinDeg = std::min(v.azimuthMinDeg, az);
                v.azimuthMaxDeg = std::max(v.azimuthMaxDeg, az);
                v.elevationMinDeg = std::min(v.elevationMinDeg, el);
                v.elevationMaxDeg = std::max(v.elevationMaxDeg, el);
                any = true;
            }
    }
    if (!any) return SoundView{screens.layout.referenceEye};
    return v;
}

std::array<double, 2> panGains(double azimuthDeg) {
    const double p = std::sin(azimuthDeg * kPi / 180);      // -1 left .. +1 right (behind folds back)
    const double theta = (p + 1) * kPi / 4;
    return {std::cos(theta), std::sin(theta)};
}

double offAxisGain(double azimuthDeg, double elevationDeg) {
    const double c = std::cos(azimuthDeg * kPi / 180) * std::cos(elevationDeg * kPi / 180);
    const double angle = std::acos(std::clamp(c, -1.0, 1.0)) * 180 / kPi;  // from the window's front
    return angle <= 60 ? 1.0 : 1.0 - 0.5 * (angle - 60) / 120;            // -6 dB straight behind
}

int dullnessBand(double azimuthDeg, double elevationDeg, double distanceM) {
    const double c = std::cos(azimuthDeg * kPi / 180) * std::cos(elevationDeg * kPi / 180);
    const double angle = std::acos(std::clamp(c, -1.0, 1.0)) * 180 / kPi;
    int band = angle <= 45 ? 0 : angle <= 90 ? 1 : angle <= 135 ? 2 : 3;
    if (distanceM > 300) ++band;      // air absorbs the highs of distant sounds
    return std::min(band, 3);
}

SoundScene::SoundScene(SoundSpec spec, const std::map<std::string, std::shared_ptr<const AudioClip>>& clips, std::shared_ptr<const MotionSpec> motion,
                       Vec3 particleOrigin, SoundView view)
    : spec_(std::move(spec)), motion_(std::move(motion)), origin_(particleOrigin), view_(view) {
    auto clipOf = [&](const std::string& id) {
        const auto found = clips.find(id);
        if (found == clips.end() || !found->second) throw std::runtime_error("sound: no decoded audio for asset " + id);
        if (found->second->sampleRate != rate_) throw std::runtime_error("sound: asset " + id + " is not at 48 kHz");
        return found->second;
    };
    for (const auto& b : spec_.beds) {
        Bed bed;
        bed.clip = clipOf(b.assetId);
        const int64_t n = bed.clip->frames();
        bed.crossfadeFrames = std::min<int64_t>(rate_ / 2, n / 4);
        bed.loopFrames = n - bed.crossfadeFrames;
        if (bed.loopFrames < rate_) throw std::runtime_error("sound: bed " + b.id + " is shorter than 1.3 s");
        beds_.push_back(bed);
    }
    const double cutoffs[3] = {8000, 4500, 2500};
    std::vector<std::string> voiced;
    for (const auto& p : spec_.points) voiced.insert(voiced.end(), p.assetIds.begin(), p.assetIds.end());
    for (const auto& c : spec_.cues) voiced.insert(voiced.end(), c.assetIds.begin(), c.assetIds.end());
    for (const auto& id : voiced) {
        if (voices_.count(id)) continue;
        const auto clip = clipOf(id);
        Voice v;
        v.band[0].resize(size_t(clip->frames()));
        for (int64_t i = 0; i < clip->frames(); ++i) v.band[0][size_t(i)] = 0.5f * (clip->samples[size_t(2 * i)] + clip->samples[size_t(2 * i + 1)]);
        for (int k = 0; k < 3; ++k) v.band[size_t(k + 1)] = lowPass(v.band[0], cutoffs[k], rate_);
        maxVoiceS_ = std::max(maxVoiceS_, double(clip->frames()) / rate_);
        voices_.emplace(id, std::move(v));
    }
}

int64_t SoundScene::bedLoopFrames(size_t bed) const { return beds_.at(bed).loopFrames; }

double SoundScene::gustAt(double timeS) const {
    if (!motion_ || motion_->wind.gustStrength <= 0) return 0;
    return windGust(motion_->wind, timeS) / motion_->wind.gustStrength; // 0 .. 1
}

double SoundScene::bedGainDb(size_t bed, double timeS) const {
    const SoundBed& b = spec_.beds.at(bed);
    return b.gainDb + b.windGainDb * gustAt(timeS) + rainDb(b.id, timeS);
}

// A rain sound linked to the glass drops (rain_link, SPEC 12.8) follows the rain's strength: its gain
// at the glass_drops intensity, quieter as the rain eases (20 log10 of the share, 0 .. -5.2 dB), and
// with the user's rain (SPEC 2.4): louder up to +6 dB at twice the rain, silent with none.
double SoundScene::rainDb(const std::string& id, double timeS) const {
    if (!motion_) return 0;
    const double share = rainLinkScale(*motion_, id, timeS, rainScale_ ? rainScale_->load() : 1.0);
    return share <= 1e-6 ? -120.0 : 20 * std::log10(std::max(0.05, share));
}

void SoundScene::followRainScale(std::shared_ptr<const std::atomic<double>> scale) { rainScale_ = std::move(scale); }

// The bed repeats every loopFrames; its last crossfadeFrames are mixed (equal power) into its
// head, so the joint continues the recording on both sides.
void SoundScene::bedAt(size_t bed, double frame, float& l, float& r) const {
    const Bed& b = beds_[bed];
    const double loop = double(b.loopFrames), fade = double(b.crossfadeFrames);
    double x = std::fmod(frame, loop);
    if (x < 0) x += loop;
    const float* s = b.clip->samples.data();
    const int64_t n = b.clip->frames();
    auto at = [&](double f, float& ol, float& orr) {
        const int64_t i = std::clamp<int64_t>(int64_t(f), 0, n - 2);
        const float a = float(std::clamp(f - double(i), 0.0, 1.0));
        ol = s[2 * i] + (s[2 * i + 2] - s[2 * i]) * a;
        orr = s[2 * i + 1] + (s[2 * i + 3] - s[2 * i + 1]) * a;
    };
    at(x, l, r);
    if (x < fade) {
        float tl = 0, tr = 0;
        at(loop + x, tl, tr);
        const double a = x / fade * kPi / 2;
        l = float(l * std::sin(a) + tl * std::cos(a));
        r = float(r * std::sin(a) + tr * std::cos(a));
    }
}

// Slot k of a source with interval [a, b] holds one event at (k + 1/2) * (a + b) / 2 plus a jitter
// of +-(b - a) / 4, so consecutive events are a to b apart and the first comes after about half a
// gap; a pure function of seed, id and slot.
std::optional<SoundEvent> SoundScene::eventOf(size_t source, int64_t slot) const {
    {
        std::lock_guard<std::mutex> lock(cacheMutex_);
        const auto found = cache_.find({source, slot});
        if (found != cache_.end()) return found->second;
    }
    const SoundPoint& p = spec_.points[source];
    const double mean = (p.intervalS[0] + p.intervalS[1]) / 2, spread = p.intervalS[1] - p.intervalS[0];
    const uint64_t base = mix64(mix64(spec_.seed) ^ hashText(p.id) ^ mix64(uint64_t(slot)));
    std::optional<SoundEvent> out;
    const double start = (double(slot) + 0.5) * mean + (unit(mix64(base ^ 1)) - 0.5) * spread / 2;
    if (start >= 0) {
        SoundEvent e;
        e.sourceId = p.id;
        e.slot = slot;
        e.startS = start;
        e.assetId = p.assetIds[size_t(mix64(base ^ 2) % p.assetIds.size())];
        e.gainDb = p.gainDb + (unit(mix64(base ^ 3)) - 0.5) * 4; // +-2 dB from call to call (the rain's share: when played)
        e.azimuthDeg = p.azimuthDeg.value_or(0);
        e.elevationDeg = p.elevationDeg.value_or(0);
        e.distanceM = p.distanceM.value_or(30);
        bool keep = true;
        if (!p.linkEffect.empty()) {
            // Linked (SPEC 5.9): only while one of the effect's particles is in the window, from the nearest one.
            keep = false;
            const MotionEffect* effect = motion_ ? motion_->find(p.linkEffect) : nullptr;
            if (effect) {
                MotionSpec one;
                one.wind = motion_->wind;
                one.effects = {*effect};
                const MotionFrame f = evaluateMotion(one, int64_t(std::llround(start * 1e9)), origin_);
                double best = 1e300;
                for (const auto& q : f.particles) {
                    const Vec3 d = q.positionW - view_.eye;
                    const double dist = std::sqrt(d.x * d.x + d.y * d.y + d.z * d.z);
                    const double az = std::atan2(d.x, -d.z) * 180 / kPi, el = std::atan2(d.y, std::hypot(d.x, d.z)) * 180 / kPi;
                    if (az < view_.azimuthMinDeg || az > view_.azimuthMaxDeg || el < view_.elevationMinDeg || el > view_.elevationMaxDeg) continue;
                    if (dist < best) {
                        best = dist;
                        e.azimuthDeg = az;
                        e.elevationDeg = el;
                        e.distanceM = dist;
                        keep = true;
                    }
                }
            }
        }
        if (keep) {
            e.durationS = double(voices_.at(e.assetId).band[0].size()) / rate_;
            out = e;
        }
    }
    std::lock_guard<std::mutex> lock(cacheMutex_);
    if (cache_.size() > 4096) cache_.clear(); // a pure function: forgetting only costs time
    cache_[{source, slot}] = out;
    return out;
}

std::vector<SoundEvent> SoundScene::events(double fromS, double toS) const {
    std::vector<SoundEvent> out;
    for (size_t s = 0; s < spec_.points.size(); ++s) {
        const SoundPoint& p = spec_.points[s];
        if (!p.enabled) continue;
        const double mean = (p.intervalS[0] + p.intervalS[1]) / 2, quarter = (p.intervalS[1] - p.intervalS[0]) / 4;
        const int64_t first = std::max<int64_t>(0, int64_t(std::floor((fromS - quarter) / mean - 0.5)) - 1);
        const int64_t last = int64_t(std::floor((toS + quarter) / mean - 0.5)) + 1;
        for (int64_t k = first; k <= last; ++k) {
            auto e = eventOf(s, k);
            if (!e || e->startS < fromS || e->startS >= toS) continue;
            e->gainDb += rainDb(e->sourceId, e->startS);
            out.push_back(*e);
        }
    }
    for (auto& e : cueEvents(cues(), fromS, toS))
        if (e.startS >= fromS) out.push_back(std::move(e));
    std::sort(out.begin(), out.end(), [](const SoundEvent& a, const SoundEvent& b) { return a.startS < b.startS; });
    return out;
}

void SoundScene::setCues(std::vector<EffectCue> cues) {
    auto next = std::make_shared<const std::vector<EffectCue>>(std::move(cues));
    std::lock_guard<std::mutex> lock(cueMutex_);
    cues_ = std::move(next);
}

std::vector<EffectCue> SoundScene::cues() const {
    std::lock_guard<std::mutex> lock(cueMutex_);
    return *cues_;
}

// Each cue of an enabled cue sound plays it once, delay_s after the cue: one event per cue, a pure
// function of the seed, the id and the cue's time. Events that sound in [fromS, toS) (they may start before).
std::vector<SoundEvent> SoundScene::cueEvents(const std::vector<EffectCue>& cues, double fromS, double toS) const {
    std::vector<SoundEvent> out;
    for (const auto& cue : cues) {
        const SoundCue* c = spec_.cue(cue.id);
        if (!c || !c->enabled) continue;
        SoundEvent e;
        e.sourceId = c->id;
        e.slot = cue.startNs;
        e.startS = double(cue.startNs) * 1e-9 + c->delayS;
        e.assetId = c->assetIds[size_t(mix64(mix64(spec_.seed) ^ hashText(c->id) ^ mix64(uint64_t(cue.startNs))) % c->assetIds.size())];
        e.gainDb = c->gainDb;
        e.azimuthDeg = c->azimuthDeg;
        e.elevationDeg = c->elevationDeg;
        e.distanceM = c->distanceM;
        e.durationS = double(voices_.at(e.assetId).band[0].size()) / rate_;
        if (e.startS < toS && e.startS + e.durationS > fromS) out.push_back(e);
    }
    return out;
}

void SoundScene::render(double start, double step, uint32_t frames, float* out) const {
    std::fill(out, out + size_t(frames) * 2, 0.0f);
    if (frames == 0) return;
    const double end = start + step * double(frames - 1);
    // Beds, their gain following the gust on a fixed 10 ms grid of content time.
    for (size_t b = 0; b < beds_.size(); ++b) {
        if (!spec_.beds[b].enabled) continue;
        const int64_t g0 = int64_t(std::floor(std::min(start, end) / kGustGridFrames)), g1 = int64_t(std::floor(std::max(start, end) / kGustGridFrames)) + 1;
        std::vector<double> gains;
        for (int64_t g = g0; g <= g1; ++g) gains.push_back(dbToGain(bedGainDb(b, double(g) * kGustGridFrames / rate_)));
        for (uint32_t i = 0; i < frames; ++i) {
            const double pos = start + step * i;
            if (pos < 0) continue;
            const double gp = pos / kGustGridFrames;
            const int64_t g = std::clamp<int64_t>(int64_t(std::floor(gp)) - g0, 0, int64_t(gains.size()) - 2);
            const double a = std::clamp(gp - double(g + g0), 0.0, 1.0);
            const double gain = gains[size_t(g)] + (gains[size_t(g) + 1] - gains[size_t(g)]) * a;
            float l = 0, r = 0;
            bedAt(b, pos, l, r);
            out[2 * i] += float(l * gain);
            out[2 * i + 1] += float(r * gain);
        }
    }
    // Point sources and cue sounds: every event whose sound overlaps the block.
    const double t0 = std::min(start, end) / rate_, t1 = std::max(start, end) / rate_;
    const double fadeFrames = kVoiceFadeS * rate_;
    auto play = [&](const SoundEvent& e) {
        const std::vector<float>& mono = voices_.at(e.assetId).band[size_t(dullnessBand(e.azimuthDeg, e.elevationDeg, e.distanceM))];
        const double length = double(mono.size());
        const double gain = dbToGain(e.gainDb) * offAxisGain(e.azimuthDeg, e.elevationDeg);
        const auto pan = panGains(e.azimuthDeg);
        const double startFrame = e.startS * rate_;
        for (uint32_t i = 0; i < frames; ++i) {
            const double x = start + step * i - startFrame;
            if (x < 0 || x >= length - 1) continue;
            const double edge = std::clamp(std::min(x, length - 1 - x) / fadeFrames, 0.0, 1.0);
            const double v = monoAt(mono, x) * gain * (0.5 - 0.5 * std::cos(kPi * edge));
            out[2 * i] += float(v * pan[0]);
            out[2 * i + 1] += float(v * pan[1]);
        }
    };
    for (size_t s = 0; s < spec_.points.size(); ++s) {
        const SoundPoint& p = spec_.points[s];
        if (!p.enabled) continue;
        const double mean = (p.intervalS[0] + p.intervalS[1]) / 2, quarter = (p.intervalS[1] - p.intervalS[0]) / 4;
        const int64_t first = std::max<int64_t>(0, int64_t(std::floor((t0 - maxVoiceS_ - quarter) / mean - 0.5)) - 1);
        const int64_t last = int64_t(std::floor((t1 + quarter) / mean - 0.5)) + 1;
        for (int64_t k = first; k <= last; ++k) {
            auto e = eventOf(s, k);
            if (!e || e->startS > t1 || e->startS + e->durationS < t0) continue;
            e->gainDb += rainDb(e->sourceId, e->startS); // the user's rain may change while the cache keeps the event
            play(*e);
        }
    }
    if (!spec_.cues.empty()) {
        std::shared_ptr<const std::vector<EffectCue>> cues;
        {
            std::lock_guard<std::mutex> lock(cueMutex_);
            cues = cues_;
        }
        for (const auto& e : cueEvents(*cues, t0, t1 + 1.0 / rate_)) play(e);
    }
}

} // namespace madoverse
