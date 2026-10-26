#pragma once

// Procedural motion (SPEC 5.6, 6.7, 12.7, F55): motion.json says which region moves how, the
// Window draws it. Every effect is a function of the content time, the wind and the seed only:
// no state, so every surface, a replay and a preview show the same picture. Time-dependent
// values are evaluated here in double precision and wrapped to their own periods (noise lattices
// repeat every 256 units), so the shaders only see small numbers however long a scene runs.
#include "madoverse/geometry.hpp"

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace madoverse {

struct PackManifest;

enum class MotionType { skyDrift, cloudShadow, waterRipple, foliageSway, mist, particles, lightDrift, videoPatch, glassDrops, glow };
const char* toString(MotionType);

// A cue (SPEC 6.7, 6.8, 6.10; M15): an effect of motion.json or a sound of sound.json started at a
// motion time (loop index x timeline + content time, ns), e.g. by a trick-art figure cleared in that
// cycle. Effects and sounds that take a cue do nothing until one starts them and then run as a function
// of the time since it, so the same cues give the same picture and sound at the same time on every
// surface, in a replay and in a preview.
struct EffectCue {
    std::string id;                   // the effect's or the sound's id
    int64_t startNs = 0;
    bool operator==(const EffectCue& o) const { return id == o.id && startNs == o.startNs; }
};
// The latest cue of `id` at or before timeNs (a later cue restarts the effect); null when none.
const EffectCue* latestCue(const std::vector<EffectCue>& cues, const std::string& id, int64_t timeNs);

// How a cued effect runs after its cue: it fades in, holds and fades out within duration_s.
struct CueTiming {
    double durationS = 3, fadeInS = 0.15, fadeOutS = 1.5;
};
// 0 before the cue and from duration_s on; smooth steps up over fade_in_s and down over the last fade_out_s.
double cueEnvelope(const CueTiming& timing, double sinceCueS);

struct MotionWind {
    double directionDeg = 0;          // where the wind blows to: W -Z (into the window) 0, +X 90
    double speed = 0.3;               // 0 (still) .. 1 (strong)
    double gustStrength = 0.2;        // 0 .. 1
    uint64_t seed = 1;
};

struct MotionEffect {
    std::string id;
    MotionType type = MotionType::skyDrift;
    bool enabled = true;
    std::string node, mask, assetId;  // node-bound effects; mask: coverage (sway: root 0 .. tip 1)
    std::array<std::string, 2> between; // mist: the farther and the nearer layer
    double speedDegPerMin = 1.5;      // sky_drift on a direction background
    double amplitudePx = 2;           // sky_drift (finite layer), water_ripple, foliage_sway: source pixels
    double strength = 0.15;           // cloud_shadow
    double wavelengthPx = 24, glint = 0.5; // water_ripple
    std::optional<double> flowDeg;    // water_ripple: flow direction in the image (0 right, 90 up); default from the wind
    double frequencyHz = 0.4;         // foliage_sway
    double density = 0.12;            // mist
    std::string kind = "birds", path = "soaring"; // particles
    int count = 6;
    std::array<double, 2> depthM{20, 80};
    double periodMin = 30, amplitude = 0.05; // light_drift
    std::array<double, 4> rectPx{};   // video_patch: x0 y0 x1 y1 of the plate the video covers
    // glass_drops (SPEC 6.7, 12.8, F58): raindrops on every surface's glass (no node).
    double intensity = 0.5;           // the rain's strength, 0 .. 1
    std::array<double, 2> sizeMm{0.5, 4}; // the drops' diameters
    int maxDrops = 400;               // per surface
    bool flow = true;                 // large drops run down
    std::vector<std::string> rainLink; // rain particles (motion.json) and rain sounds (sound.json) sharing the strength
    // glow (SPEC 6.7, 6.10; M15): light added to whole nodes (meshes or layers), e.g. the pieces of a
    // cleared trick-art figure. Steady without a cue; with one, it runs for cue->durationS after each cue.
    std::vector<std::string> nodes;
    std::array<double, 3> colour{1.0, 0.85, 0.45}; // sRGB-coded 0..1
    double glowStrength = 0.6;        // 0 .. 1: light added at the colour, linear (1: the colour itself on black)
    double pulseHz = 0;               // 0 steady; else 0.75 .. 1 of the strength (top at the cue or at time 0)
    std::optional<CueTiming> cue;     // only glow takes a cue in this version
};

struct MotionSpec {
    MotionWind wind;
    std::vector<MotionEffect> effects;
    const MotionEffect* find(const std::string& id) const;
    const MotionEffect* glassDrops() const; // the scene's glass_drops (at most one), enabled or not
};

// Parses and range-checks motion.json (SPEC 6.7). Unknown types and keys are errors, never ignored.
MotionSpec parseMotion(const std::string& jsonText);
MotionSpec loadMotion(const std::string& path);
// References against the pack: nodes exist and fit the effect, assets are videos (video_patch),
// at most four node-bound effects per node, one light_drift, particle total within the limit.
void checkMotionReferences(const MotionSpec& motion, const PackManifest& pack);
constexpr int kMaxEffectsPerNode = 4;
constexpr int kMaxParticles = 500;

// One node-bound effect at one content time, packed for the shader (layout in scene_gl.cpp).
struct EffectUniform {
    int type = 0;                     // 1 water, 2 foliage, 3 sky drift (finite), 4 cloud shadow, 5 mist
    std::array<float, 4> a{}, b{};
};
struct BackgroundDrift {
    bool active = false;
    float lonOffset = 0;              // fraction of 360 degrees (wrapped)
    std::array<float, 4> warp{};      // amplitude (uv), noise offset x, y, unused
};
struct Particle {
    Vec3 positionW;
    float size = 0.1f;                // metres
    std::array<float, 4> colour{0, 0, 0, 1}; // sRGB-coded, straight alpha
    float stretch = 1;                // rain: streak length factor along -Y
    std::optional<Vec3> faceW;        // the point the quad faces (the game's light arrow: the phone); else the scene's origin
};

// Everything time-dependent for one cycle (enabled effects only).
struct NodeEffect {
    std::string effectId, node;       // mist: node "mist:<effect id>"
    EffectUniform uniform;
};
// Light added to a node this cycle (glow, and the game's hint): linear, premultiplied by the node's coverage.
struct NodeGlow {
    std::string source, node;         // source: the glow effect's id (or "hint")
    std::array<float, 3> add{0, 0, 0};
};
struct MotionFrame {
    double timeS = 0, gust = 0;
    std::array<float, 3> lightScale{1, 1, 1};
    std::vector<NodeEffect> nodeEffects;
    BackgroundDrift background;       // sky_drift on the direction background
    std::vector<Particle> particles;
    std::vector<NodeGlow> glows;
    std::array<float, 3> glowOf(const std::string& node) const; // the sum over glows of the node
};
// timeNs: continuous content time (loop index x timeline + content time, so loops have no seam).
// origin: where particles are placed around (the pack's S origin, the reference eye).
// backgroundNodeId: the direction background's node (its sky_drift drifts in longitude).
// includeDisabled: validation's worst case (SPEC 5.9: the user may switch any effect on later).
// cues: the cues so far (effects with a cue run only after one of theirs; null or empty: none).
// rainScale: the user's rain (rainStrength): linked rain particles thin out or fill in with it.
MotionFrame evaluateMotion(const MotionSpec& motion, int64_t timeNs, const Vec3& origin, const std::string& backgroundNodeId = "",
                           bool includeDisabled = false, const std::vector<EffectCue>* cues = nullptr, double rainScale = 1);
// The wind's gust at a time, 0 .. wind.gustStrength (shared by motion and sound, SPEC 6.8).
double windGust(const MotionWind& wind, double timeS);
// The rain's strength at a time (SPEC 12.8): the glass_drops intensity, swelling and easing slowly
// (0.55 .. 1 of it over minutes) by the wind's seed. The same function for the drops, the rain
// particles and the rain sounds of rain_link, so they rise and fall together.
// userScale: the user's rain (SPEC 2.4; runtime glass_drops.scale, 0 no rain .. 2): it scales the
// scene's intensity, which stays at most 1.
double rainStrength(const MotionEffect& glassDrops, const MotionWind& wind, double timeS, double userScale = 1);
// The glass_drops intensity with the user's scale (0 .. 1).
double userIntensity(const MotionEffect& glassDrops, double userScale);
constexpr double kMaxRainScale = 2;
// For an id in the scene's rain_link (a particles effect or a sound bed or point source): the rain's
// strength at that time relative to the scene's glass_drops intensity (0.55 .. 1 at the user's scale 1;
// 0 with no rain, above 1 when the user asks for more); 1 when not linked. A switched-off glass_drops
// still links (only the drops go).
double rainLinkScale(const MotionSpec& motion, const std::string& id, double timeS, double userScale = 1);

// The largest UV displacement an effect can produce on its node, in source pixels (SPEC 6.5:
// the extra inpainted margin must cover it). 0 for effects that do not displace.
double maxDisplacementPx(const MotionEffect& effect);

} // namespace madoverse
