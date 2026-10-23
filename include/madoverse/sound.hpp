#pragma once

// Ambient sound from several sources (SPEC 6.8, 11.3, F56): sound.json declares beds (always
// playing seamless loops) and point sources (sounds that play now and then from a direction).
// The mix is a pure function of the content time, the seed and the wind: event times come from
// the seed and a slot schedule, so a seek or a replay plays the same sounds at the same times.
#include "madoverse/audio.hpp"
#include "madoverse/geometry.hpp"
#include "madoverse/motion.hpp"

#include <array>
#include <atomic>
#include <cstdint>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

namespace madoverse {

struct PackManifest;

struct SoundBed {
    std::string id, assetId;
    double gainDb = -12;
    double windGainDb = 0;            // added at the strongest gust of motion.json's wind
    bool enabled = true;
};

struct SoundPoint {
    std::string id;
    std::vector<std::string> assetIds; // one chosen per event
    std::optional<double> azimuthDeg, elevationDeg, distanceM; // W: -Z is 0, +X is +90; required unless linked
    double gainDb = -18;
    std::array<double, 2> intervalS{8, 25};
    std::string linkEffect;           // a particles effect: plays only while one of them is in view, from it
    bool enabled = true;
};

// A sound played once after each of its cues (SPEC 6.8, 6.10; M15): e.g. the chime of a cleared
// trick-art figure. It starts delay_s after the cue's time; the asset is chosen by the seed, the id and
// the cue's time, so the same cues play the same sounds at the same times.
struct SoundCue {
    std::string id;
    std::vector<std::string> assetIds;
    double azimuthDeg = 0, elevationDeg = 0, distanceM = 1; // W: -Z is 0, +X is +90
    double gainDb = -12;
    double delayS = 0;
    bool enabled = true;
};

struct SoundSpec {
    uint64_t seed = 1;
    std::vector<SoundBed> beds;
    std::vector<SoundPoint> points;
    std::vector<SoundCue> cues;
    const SoundCue* cue(const std::string& id) const;
};

// Parses and range-checks sound.json (SPEC 6.8). Unknown keys are errors.
SoundSpec parseSound(const std::string& jsonText);
SoundSpec loadSound(const std::string& path);
// References against the pack: assets are audio, every audio asset is used, linked effects are
// particles of motion.json.
void checkSoundReferences(const SoundSpec& sound, const PackManifest& pack, const MotionSpec* motion);
constexpr int kMaxBeds = 4;
constexpr int kMaxPointSources = 16;
constexpr int kMaxSoundCues = 16;

// Where the window is, for linked sources: the reference eye and the range of directions the
// surfaces cover from it (W degrees).
struct SoundView {
    Vec3 eye{0, 0, 0};
    double azimuthMinDeg = -45, azimuthMaxDeg = 45, elevationMinDeg = -30, elevationMaxDeg = 30;
};

struct Screens;
// The directions every enabled surface covers from the reference eye.
SoundView soundViewOf(const Screens& screens);

struct SoundEvent {
    std::string sourceId, assetId;
    int64_t slot = 0;
    double startS = 0, durationS = 0;
    double azimuthDeg = 0, elevationDeg = 0, distanceM = 0, gainDb = 0;
};

// Equal-power left/right gains for a W azimuth: 0 is the window's front (both 0.707), +90 right only.
std::array<double, 2> panGains(double azimuthDeg);
// Quieter and duller away from the front (SPEC 6.8): gain factor and low-pass band (0 none .. 3).
double offAxisGain(double azimuthDeg, double elevationDeg);
int dullnessBand(double azimuthDeg, double elevationDeg, double distanceM);

class SoundScene : public AudioSignal {
public:
    // clips: decoded audio by asset id (48 kHz stereo). motion: the pack's motion.json for gusts
    // and linked particles (may be null). particleOrigin: motion.json's particle origin in W.
    SoundScene(SoundSpec spec, const std::map<std::string, std::shared_ptr<const AudioClip>>& clips, std::shared_ptr<const MotionSpec> motion,
               Vec3 particleOrigin, SoundView view);
    int sampleRate() const override { return rate_; }
    void render(double start, double step, uint32_t frames, float* out) const override;
    // Events of enabled point sources and cued sounds starting in [fromS, toS), in time order.
    std::vector<SoundEvent> events(double fromS, double toS) const;
    // The cues so far (motion time, SPEC 6.8, 6.10): cue sounds play once after each of theirs. Any thread;
    // render() uses the cues set before it began.
    void setCues(std::vector<EffectCue> cues);
    std::vector<EffectCue> cues() const;
    // The user's rain (SPEC 2.4; motion.hpp rainStrength): rain sounds of rain_link follow this scale,
    // read as the sound is mixed (the Window changes it live). Unset: 1.
    void followRainScale(std::shared_ptr<const std::atomic<double>> scale);
    // A bed's gain at a time, gust included.
    double bedGainDb(size_t bed, double timeS) const;
    const SoundSpec& spec() const { return spec_; }
    // Loop length of a bed in frames (its clip minus the crossfade that joins its end to its head).
    int64_t bedLoopFrames(size_t bed) const;

private:
    struct Bed {
        std::shared_ptr<const AudioClip> clip;
        int64_t loopFrames = 0, crossfadeFrames = 0;
    };
    struct Voice {                    // a point source asset, mono, per dullness band
        std::array<std::vector<float>, 4> band;
    };
    std::optional<SoundEvent> eventOf(size_t source, int64_t slot) const;
    std::vector<SoundEvent> cueEvents(const std::vector<EffectCue>& cues, double fromS, double toS) const;
    void bedAt(size_t bed, double frame, float& l, float& r) const;
    double gustAt(double timeS) const;
    double rainDb(const std::string& id, double timeS) const;

    SoundSpec spec_;
    std::shared_ptr<const MotionSpec> motion_;
    Vec3 origin_;
    SoundView view_;
    int rate_ = 48000;
    std::vector<Bed> beds_;
    std::map<std::string, Voice> voices_;
    double maxVoiceS_ = 0;
    mutable std::mutex cacheMutex_;
    mutable std::map<std::pair<size_t, int64_t>, std::optional<SoundEvent>> cache_;
    std::shared_ptr<const std::atomic<double>> rainScale_;
    mutable std::mutex cueMutex_;
    std::shared_ptr<const std::vector<EffectCue>> cues_ = std::make_shared<std::vector<EffectCue>>();
};

} // namespace madoverse
