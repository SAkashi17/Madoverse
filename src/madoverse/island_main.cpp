// madoverse-make-island: the floating island of the stereo mode (SPEC 2.4, 6.9, 6.10; M15). A sky
// island hangs in the middle of the box of three screens (front, side and top, screens-stereo.json):
// grass and trees on top, a stone ruin, a small domed tower and a waterfall falling from its rim, and
// a rock mass tapering to points underneath. Around it float rocks; from one chosen viewpoint per
// screen some of them line up into a figure (a drop, a star, a key, ...), from anywhere else they are
// just floating rocks (the trick-art game, trick.json). Behind everything is a 360-degree sky above a
// sea of clouds, the same direction through every screen; its clouds drift (motion.json sky_drift).
//
// The renderer has no lighting (SPEC 12.4): the sun of the sky, the sky light, the light from the
// clouds below, cast shadows and contact shade are baked into vertex colours. Everything is made
// here from the seed (deterministic, CC0); nothing is downloaded. The look is inspired by the sky
// islands of a well-known game, but every shape, colour and layout is Madoverse's own.
//
//   madoverse-make-island --screens SCREENS (--output DIR | --library DIR) [--report FILE]
//                         [--seed N] [--stage sky|sunset|snow|desert|night] [--figures drop,star,key] [--tolerance-deg 4]
//                         [--id ID] [--title TITLE]
//
// --stage (2026-10-26): the island's world, its sky, light, colours and things, its pack id and title and
// its figures (Stage, stageTable): sky (空の浮島, the first island, unchanged), sunset (夕焼けの浮島:
// a low sun beyond the box, lanterns), snow (雪の浮島: snow, conifers under snow, a frozen fall),
// desert (砂漠の空中遺跡: sand, an oasis with palms, a golden dome, falling sand), night (夜の浮島:
// stars and the moon, lanterns, fireflies, faintly glowing rocks).
//
// --output writes the pack (manifest v4, experience {"mode":"stereo","game_file":"trick.json"},
// SPEC 6.9; docs/madoverse/pack-format.md 2.6 and 11); --library writes DIR/ID/1. The pack is read
// back as the Window reads it and passes its static checks before it is published. --report writes
// the placement of the figures and the results of the checks (a)-(e) of SPEC 6.10 (also printed on
// stdout).
//
// Figures (--figures, at least one, at most one per required surface is the intent: figure k is seen
// through required surface k mod n): drop (雫), star (星), key (鍵), heart (ハート), crescent (三日月), and since
// 2026-10-26 fish (魚), cat (猫), crown (王冠), bolt (稲妻), arrow (矢印), house (家), flower (花), sun (太陽).
//
// How a figure is made (docs/madoverse/modes.md 3.4): its outline is split into convex cells; the
// viewpoint and the direction are found by a search over the observation range (the figure must be
// seen through its surface inside its edges, with nothing of the island in front of it or behind it);
// each cell becomes a rock whose front face lies on the rays from the viewpoint through the cell, at
// a near or a far depth (neighbouring cells at different depths), so a rock further away is larger
// and every rock covers exactly its cell from the viewpoint. Seen from elsewhere the near and the far
// rocks slide apart.
//
// Shared parts (mesh, noise, colours, baking the light) are in procedural_mesh.cpp, with
// madoverse-make-miniature.
#include "madoverse/geometry.hpp"
#include "madoverse/http.hpp"
#include "madoverse/pack.hpp"
#include "madoverse/procedural_mesh.hpp"
#include "madoverse/sound_library.hpp"
#include "madoverse/trick.hpp"

#include <opencv2/core.hpp>
#include <opencv2/imgcodecs.hpp>
#include <opencv2/imgproc.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iomanip>
#include <iostream>
#include <map>
#include <memory>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <tuple>
#include <vector>

namespace fs = std::filesystem;
using namespace madoverse::procedural;
using madoverse::MeshData;
using portal::cross;
using portal::dot;
using portal::length;
using portal::normalized;
using portal::Vec3;

namespace {

double radians(double deg) { return deg * kPi / 180; }
double degrees(double rad) { return rad * 180 / kPi; }
double angleBetween(const Vec3& a, const Vec3& b) { return std::acos(std::clamp(dot(normalized(a), normalized(b)), -1.0, 1.0)); }
std::string vec(const Vec3& v) {
    std::ostringstream o;
    o << std::setprecision(10) << '[' << v.x << ',' << v.y << ',' << v.z << ']';
    return o.str();
}

// ---- The box -----------------------------------------------------------------------------------
// The required surfaces and the space behind all of them: the box they enclose (the bounds of their
// corners), extended by `beyond` on every side the planes do not close (no screen there: rocks may
// float a little outside the box, seen through the screens like anything behind a window).
struct Box {
    Vec3 lo, hi;
    double size = 0; // the smallest extent
    std::vector<madoverse::SurfaceFrame> faces;
    std::vector<std::string> ids;
    double beyond = 0;
    Vec3 centre() const { return (lo + hi) / 2.0; }
    bool inside(const Vec3& p, double margin, bool extended = true) const {
        const double b = extended ? beyond : 0.0;
        if (p.x < lo.x - b + margin || p.y < lo.y - b + margin || p.z < lo.z - b + margin || p.x > hi.x + b - margin || p.y > hi.y + b - margin ||
            p.z > hi.z + b - margin)
            return false;
        for (const auto& f : faces)
            if (dot(p - f.origin, f.normal) > -margin) return false;
        return true;
    }
    // The depths z > 0 for which e + w z is inside (lo > hi when never).
    std::pair<double, double> interval(const Vec3& e, const Vec3& w, double margin) const {
        double a = 1e-6, b = 1e9;
        const double ex[3] = {e.x, e.y, e.z}, wx[3] = {w.x, w.y, w.z};
        const double l[3] = {lo.x - beyond + margin, lo.y - beyond + margin, lo.z - beyond + margin};
        const double h[3] = {hi.x + beyond - margin, hi.y + beyond - margin, hi.z + beyond - margin};
        for (int k = 0; k < 3; ++k) {
            if (std::abs(wx[k]) < 1e-12) {
                if (ex[k] < l[k] || ex[k] > h[k]) return {1, 0};
                continue;
            }
            const double t1 = (l[k] - ex[k]) / wx[k], t2 = (h[k] - ex[k]) / wx[k];
            a = std::max(a, std::min(t1, t2));
            b = std::min(b, std::max(t1, t2));
        }
        for (const auto& f : faces) {
            const double k = dot(w, f.normal), c = dot(e - f.origin, f.normal);
            if (std::abs(k) < 1e-12) {
                if (c > -margin) return {1, 0};
            } else if (k < 0) a = std::max(a, (-margin - c) / k);
            else b = std::min(b, (-margin - c) / k);
        }
        return {a, b};
    }
};

Box boxOf(const madoverse::Screens& screens) {
    Box box;
    box.lo = {1e9, 1e9, 1e9};
    box.hi = {-1e9, -1e9, -1e9};
    for (const auto& id : screens.requiredSurfaceIds) {
        const portal::Surface* s = madoverse::findSurface(screens, id);
        if (!s) throw std::runtime_error("required surface " + id + " is not configured");
        const Vec3 d = s->b + (s->c - s->a);
        for (const Vec3& p : {s->a, s->b, s->c, d}) {
            box.lo = {std::min(box.lo.x, p.x), std::min(box.lo.y, p.y), std::min(box.lo.z, p.z)};
            box.hi = {std::max(box.hi.x, p.x), std::max(box.hi.y, p.y), std::max(box.hi.z, p.z)};
        }
        box.faces.push_back(madoverse::surfaceFrame(*s));
        box.ids.push_back(id);
    }
    box.size = std::min({box.hi.x - box.lo.x, box.hi.y - box.lo.y, box.hi.z - box.lo.z});
    // Two surfaces (front and side, the user's trial of 2026-10-25) already bound the box: their corners give all three sides.
    if (box.faces.size() < 2 || box.size < 0.1)
        throw std::runtime_error("the stereo island needs a box of at least two required surfaces about 10 cm or more on a side (screens-stereo.json)");
    // The island stays inside: something must lie behind every surface.
    if (!box.inside(box.centre(), 0.02, false)) throw std::runtime_error("the centre of the box is not behind every required surface");
    box.beyond = 0.5 * box.size;
    return box;
}

// ---- Light -------------------------------------------------------------------------------------
// The sun of the sky picture, the sky above and the sea of clouds below. Colours multiply the albedo
// (sRGB), as in the other generators.
struct Light {
    Vec3 sun = normalized(Vec3{-0.25, 0.80, 0.55}); // towards the sun: high, behind the viewers and a little to the left
    Colour sunColour{1.0, 0.95, 0.86}, skyColour{0.80, 0.88, 1.0}, bounceColour{0.86, 0.90, 0.98};
};

// Cast shadows from tree crowns and buildings onto the ground and the ruins.
struct Occluders {
    std::vector<std::pair<Vec3, double>> spheres;
    std::vector<std::pair<Vec3, Vec3>> boxes;
    bool blocked(const Vec3& p, const Vec3& d) const {
        for (const auto& [c, r] : spheres) {
            const Vec3 oc = p - c;
            const double b = dot(oc, d), cc = dot(oc, oc) - r * r;
            if (cc < 0) return true;
            if (b < 0 && b * b - cc > 0) return true;
        }
        for (const auto& [lo, hi] : boxes) {
            double a = 0, b = 1e9;
            const double o[3] = {p.x, p.y, p.z}, v[3] = {d.x, d.y, d.z}, l[3] = {lo.x, lo.y, lo.z}, h[3] = {hi.x, hi.y, hi.z};
            bool miss = false;
            for (int k = 0; k < 3 && !miss; ++k) {
                if (std::abs(v[k]) < 1e-12) {
                    miss = o[k] < l[k] || o[k] > h[k];
                    continue;
                }
                const double t1 = (l[k] - o[k]) / v[k], t2 = (h[k] - o[k]) / v[k];
                a = std::max(a, std::min(t1, t2));
                b = std::min(b, std::max(t1, t2));
            }
            if (!miss && a <= b) return true;
        }
        return false;
    }
};

Colour lightUp(const Light& L, const Vec3& n, const Colour& albedo, double sunShare, double ao) {
    const double diffuse = std::max(0.0, dot(n, L.sun)) * sunShare, sky = (0.55 + 0.45 * n.y) * ao, bounce = std::max(0.0, -n.y) * ao;
    const Colour k = add(add(scale(L.sunColour, 0.80 * diffuse), scale(L.skyColour, 0.42 * sky)), scale(L.bounceColour, 0.30 * bounce));
    return multiply(albedo, k);
}

// ---- Stages ------------------------------------------------------------------------------------
// The user (2026-10-26): "新しいステージを作って欲しい", "何個か作って". A stage is the island's world:
// the sky picture, the light, the colours and things of the island and of the floating rocks, and the
// figures it uses unless --figures names others. "sky" is the first island, with every value as before.
struct Stage {
    std::string name, id, title;
    std::vector<std::string> figures;
    Light light;
    // The sky picture (linear light): above the horizon, its clouds, below it down to a sea of clouds.
    Colour zenith{0.10, 0.27, 0.64}, horizon{0.62, 0.74, 0.88}, haze{0.74, 0.80, 0.88};
    Colour cloudShade{0.80, 0.84, 0.92}, cloudLit{1.0, 0.99, 0.96};
    double cloudFrom = 0.50, cloudTo = 0.68;
    Colour airHigh{0.50, 0.63, 0.82}, airLow{0.14, 0.27, 0.55}, seaShade{0.36, 0.45, 0.62}, seaLit{0.90, 0.92, 0.96}, deepSea{0.03, 0.10, 0.26};
    Colour sunDisc{1.0, 0.92, 0.75};
    double sunGlow = 0.25, sunGlowPower = 6;
    Colour horizonGlow{0, 0, 0}; // a band of the sun's colour along the horizon towards it (sunset)
    bool stars = false;           // night: stars above, the "sun" is the moon
    // The island.
    Colour grass{0.44, 0.65, 0.29}, deepGrass{0.31, 0.53, 0.25}, dry{0.66, 0.68, 0.36}, path{0.72, 0.62, 0.46}, bank{0.86, 0.80, 0.62},
        water{0.30, 0.60, 0.78}, shallow{0.50, 0.76, 0.80}, plaza{0.80, 0.76, 0.66}, earth{0.56, 0.47, 0.36};
    std::array<Colour, 5> strata{{{0.70, 0.58, 0.44}, {0.60, 0.48, 0.38}, {0.78, 0.68, 0.53}, {0.54, 0.45, 0.39}, {0.66, 0.53, 0.43}}};
    enum class Trees { mixed, conifers, palms } trees = Trees::mixed;
    bool snowCaps = false;
    Colour snow{0.95, 0.96, 0.99};
    Colour bark{0.42, 0.30, 0.22};
    std::vector<Colour> greens{{0.36, 0.60, 0.27}, {0.28, 0.52, 0.29}, {0.45, 0.66, 0.30}, {0.24, 0.46, 0.30}, {0.40, 0.58, 0.24}};
    Colour landmarkLow{0.86, 0.62, 0.20}, landmarkHigh{0.97, 0.80, 0.30};
    Colour boulder{0.66, 0.64, 0.60}, boulderTop{0.50, 0.62, 0.34};
    Colour pale{0.88, 0.84, 0.74}, worn{0.80, 0.76, 0.67}, mossy{0.62, 0.70, 0.50};
    Colour towerWall{0.90, 0.86, 0.76}, towerBand{0.74, 0.70, 0.62}, dome{0.36, 0.66, 0.60}, windows{0.20, 0.22, 0.26}, finial{0.95, 0.80, 0.38};
    Colour fallWhite{0.92, 0.96, 1.0}, fallBlue{0.62, 0.80, 0.94}, mist{0.93, 0.95, 0.98};
    // The floating rocks: the figures' pieces (moss or snow on their tops) and the islets.
    Colour pieceStone{0.74, 0.70, 0.63}, pieceTop{0.62, 0.80, 0.45};
    double pieceTopFrom = 0.86, pieceTopNoise = 0.5;
    Colour decoyTop{0.46, 0.64, 0.30}, decoyRock{0.70, 0.62, 0.50};
    // Lights: lit tower windows and lanterns along the paths (sunset, night), fireflies (night), and a
    // faint glow of the floating rocks so they show against a dark sky (night).
    bool lanterns = false, fireflies = false;
    Colour lamp{1.0, 0.80, 0.45};
    Colour rockGlow{0, 0, 0};
    // The game (the user, 2026-10-26: "島が変わる"): the hidden figure that comes out once the others are
    // found, the dry bed the water fills, the flowers that bloom.
    std::string hidden = "heart";
    Colour dryBed{0.58, 0.50, 0.40};
    std::vector<Colour> flowers{{0.98, 0.62, 0.74}, {1.0, 0.96, 0.98}, {0.98, 0.86, 0.32}, {0.70, 0.62, 0.96}};
    // Motion and sound (the user, 2026-10-26: "ステージに動きと音"): particles behind the island (motion.json
    // places them 0.5 m or more from the centre of A, beyond the back of a 30 cm box), a slow
    // change of the light, the synthesized library's beds (id, gain dB) and calls (ids, gain dB).
    std::string particles = "birds"; // birds | snow | fireflies | "" (none)
    int particleCount = 10;
    std::array<double, 2> particleDepth{{1.5, 20}};
    std::string particlePath = "soaring";
    double lightDriftMin = 30, lightDriftAmplitude = 0.04;
    std::vector<std::pair<std::string, double>> beds{{"wind", -24}, {"leaves", -26}};
    std::vector<std::string> calls{"songbird_1", "songbird_2", "songbird_3", "songbird_4"};
    double callsGain = -24;
};

std::vector<Stage> stageTable() {
    std::vector<Stage> t;
    {
        Stage s; // 空の浮島: the first island
        s.name = "sky", s.id = "stereo_island", s.title = "立体視：空の浮島", s.figures = {"drop", "star", "key"};
        t.push_back(s);
    }
    {
        Stage s; // 夕焼けの浮島: a low sun on the left beyond the box, an orange sky, lanterns lit
        s.name = "sunset", s.id = "stereo_island_sunset", s.title = "立体視：夕焼けの浮島", s.figures = {"house", "cat", "flower"};
        s.light.sun = normalized(Vec3{-0.80, 0.22, -0.30});
        s.light.sunColour = {1.0, 0.66, 0.38}, s.light.skyColour = {0.74, 0.62, 0.86}, s.light.bounceColour = {0.98, 0.72, 0.52};
        s.zenith = {0.05, 0.07, 0.26}, s.horizon = {0.95, 0.42, 0.20}, s.haze = {0.98, 0.56, 0.30};
        s.cloudShade = {0.40, 0.20, 0.30}, s.cloudLit = {1.0, 0.62, 0.38};
        s.airHigh = {0.92, 0.48, 0.28}, s.airLow = {0.28, 0.15, 0.30}, s.seaShade = {0.34, 0.18, 0.30}, s.seaLit = {1.0, 0.64, 0.42}, s.deepSea = {0.06, 0.04, 0.12};
        s.sunDisc = {1.0, 0.70, 0.40}, s.sunGlow = 0.9, s.sunGlowPower = 4;
        s.horizonGlow = {0.9, 0.35, 0.12};
        s.landmarkLow = {0.78, 0.20, 0.12}, s.landmarkHigh = {0.95, 0.42, 0.20}; // a maple in its autumn red
        s.lanterns = true;
        s.hidden = "sun";
        s.flowers = {{0.98, 0.42, 0.30}, {1.0, 0.70, 0.30}, {0.92, 0.30, 0.42}, {1.0, 0.88, 0.50}};
        s.particleCount = 8, s.particleDepth = {{2, 25}}, s.particlePath = "gliding";
        s.lightDriftMin = 20, s.lightDriftAmplitude = 0.06;
        s.calls = {"gull_1", "gull_2", "gull_3"}, s.callsGain = -28;
        t.push_back(s);
    }
    {
        Stage s; // 雪の浮島: snow, conifers under snow, a frozen fall, ice on the pond
        s.name = "snow", s.id = "stereo_island_snow", s.title = "立体視：雪の浮島", s.figures = {"fish", "crown", "arrow"};
        s.light.sun = normalized(Vec3{-0.35, 0.45, 0.60});
        s.light.sunColour = {1.0, 0.96, 0.90}, s.light.skyColour = {0.80, 0.88, 1.0}, s.light.bounceColour = {0.92, 0.95, 1.0};
        s.zenith = {0.12, 0.25, 0.52}, s.horizon = {0.70, 0.78, 0.88}, s.haze = {0.82, 0.86, 0.92};
        s.airHigh = {0.62, 0.70, 0.82}, s.airLow = {0.30, 0.40, 0.58}, s.seaShade = {0.55, 0.62, 0.74}, s.seaLit = {0.94, 0.95, 0.98}, s.deepSea = {0.20, 0.28, 0.42};
        s.grass = {0.94, 0.95, 0.98}, s.deepGrass = {0.80, 0.85, 0.93}, s.dry = {0.88, 0.90, 0.95}, s.path = {0.70, 0.66, 0.62}, s.bank = {0.82, 0.90, 0.96};
        s.water = {0.62, 0.80, 0.90}, s.shallow = {0.80, 0.90, 0.96}, s.plaza = {0.82, 0.83, 0.86}, s.earth = {0.52, 0.50, 0.52};
        s.strata = {{{0.62, 0.64, 0.68}, {0.52, 0.54, 0.58}, {0.70, 0.72, 0.76}, {0.46, 0.48, 0.52}, {0.58, 0.60, 0.64}}};
        s.trees = Stage::Trees::conifers, s.snowCaps = true;
        s.bark = {0.36, 0.28, 0.24};
        s.greens = {{0.18, 0.36, 0.30}, {0.14, 0.30, 0.26}, {0.22, 0.40, 0.32}, {0.16, 0.34, 0.28}, {0.20, 0.38, 0.30}};
        s.landmarkLow = {0.70, 0.84, 0.96}, s.landmarkHigh = {0.92, 0.97, 1.0}; // a tree of frost
        s.boulder = {0.62, 0.64, 0.68}, s.boulderTop = {0.95, 0.96, 0.98};
        s.pale = {0.90, 0.92, 0.95}, s.worn = {0.76, 0.78, 0.82}, s.mossy = {0.94, 0.95, 0.98};
        s.towerWall = {0.86, 0.86, 0.88}, s.towerBand = {0.70, 0.72, 0.76}, s.dome = {0.92, 0.95, 0.99};
        s.fallWhite = {0.90, 0.96, 1.0}, s.fallBlue = {0.66, 0.84, 0.95}, s.mist = {0.92, 0.96, 1.0};
        // Dark slate rocks, snow only on their tops: against the pale clouds they must stay dark.
        s.pieceStone = {0.42, 0.45, 0.52}, s.pieceTop = {0.96, 0.97, 0.99}, s.pieceTopFrom = 0.86, s.pieceTopNoise = 0.45;
        s.decoyTop = {0.95, 0.96, 0.98}, s.decoyRock = {0.62, 0.64, 0.70};
        s.hidden = "star";
        s.dryBed = {0.80, 0.84, 0.90}; // snow on the pond's bed; the clear brings the ice
        s.flowers = {{0.86, 0.94, 1.0}, {1.0, 1.0, 1.0}, {0.72, 0.84, 1.0}, {0.90, 0.86, 1.0}}; // frost crystals
        s.particles = "snow", s.particleCount = 220, s.particleDepth = {{0.5, 3}};
        s.beds = {{"wind", -18}};
        s.calls = {};
        t.push_back(s);
    }
    {
        Stage s; // 砂漠の空中遺跡: a high sun, sand, an oasis with palms, a golden dome, falling sand
        s.name = "desert", s.id = "stereo_island_desert", s.title = "立体視：砂漠の空中遺跡", s.figures = {"sun", "bolt", "crown"};
        s.light.sun = normalized(Vec3{-0.30, 0.85, 0.42});
        s.light.sunColour = {1.0, 0.93, 0.80}, s.light.skyColour = {0.88, 0.86, 0.92}, s.light.bounceColour = {0.98, 0.88, 0.72};
        s.zenith = {0.16, 0.34, 0.66}, s.horizon = {0.82, 0.76, 0.62}, s.haze = {0.90, 0.82, 0.66};
        s.cloudShade = {0.82, 0.76, 0.70}, s.cloudLit = {1.0, 0.96, 0.88}, s.cloudFrom = 0.58, s.cloudTo = 0.74;
        s.airHigh = {0.84, 0.74, 0.58}, s.airLow = {0.50, 0.40, 0.32}, s.seaShade = {0.62, 0.50, 0.38}, s.seaLit = {0.96, 0.88, 0.72}, s.deepSea = {0.40, 0.28, 0.18};
        s.sunDisc = {1.0, 0.95, 0.82}, s.sunGlow = 0.35;
        s.grass = {0.92, 0.80, 0.56}, s.deepGrass = {0.84, 0.68, 0.46}, s.dry = {0.95, 0.86, 0.64}, s.path = {0.74, 0.60, 0.42}, s.bank = {0.46, 0.62, 0.30};
        s.water = {0.18, 0.58, 0.62}, s.shallow = {0.40, 0.76, 0.70}, s.plaza = {0.90, 0.78, 0.58}, s.earth = {0.72, 0.52, 0.36};
        s.strata = {{{0.80, 0.52, 0.34}, {0.70, 0.42, 0.28}, {0.88, 0.64, 0.42}, {0.62, 0.38, 0.26}, {0.76, 0.50, 0.32}}};
        s.trees = Stage::Trees::palms;
        s.bark = {0.56, 0.42, 0.28};
        s.greens = {{0.34, 0.56, 0.24}, {0.28, 0.50, 0.22}, {0.40, 0.60, 0.26}, {0.30, 0.52, 0.26}, {0.36, 0.58, 0.22}};
        s.boulder = {0.80, 0.60, 0.42}, s.boulderTop = {0.92, 0.80, 0.56};
        s.pale = {0.94, 0.84, 0.64}, s.worn = {0.86, 0.72, 0.52}, s.mossy = {0.80, 0.66, 0.48};
        s.towerWall = {0.92, 0.82, 0.62}, s.towerBand = {0.78, 0.62, 0.44}, s.dome = {0.90, 0.72, 0.32};
        s.fallWhite = {0.96, 0.88, 0.68}, s.fallBlue = {0.86, 0.72, 0.50}, s.mist = {0.92, 0.84, 0.68};
        s.pieceStone = {0.84, 0.64, 0.46}, s.pieceTop = {0.94, 0.82, 0.58};
        s.decoyTop = {0.92, 0.80, 0.56}, s.decoyRock = {0.80, 0.54, 0.36};
        s.hidden = "key";
        s.dryBed = {0.80, 0.64, 0.44}; // the dry oasis, cracked sand
        s.flowers = {{0.98, 0.44, 0.62}, {1.0, 0.78, 0.30}, {0.96, 0.60, 0.80}, {1.0, 0.92, 0.70}}; // desert blooms
        s.particleCount = 4, s.particleDepth = {{3, 30}};
        s.lightDriftMin = 10, s.lightDriftAmplitude = 0.05;
        s.beds = {{"wind", -20}};
        s.calls = {};
        t.push_back(s);
    }
    {
        Stage s; // 夜の浮島: stars and the moon, lanterns and fireflies, the floating rocks glowing faintly
        s.name = "night", s.id = "stereo_island_night", s.title = "立体視：夜の浮島", s.figures = {"fish", "cat", "flower"};
        s.light.sun = normalized(Vec3{-0.45, 0.50, -0.74}); // the moon
        s.light.sunColour = {0.62, 0.70, 0.95}, s.light.skyColour = {0.26, 0.30, 0.48}, s.light.bounceColour = {0.14, 0.16, 0.26};
        s.zenith = {0.004, 0.008, 0.035}, s.horizon = {0.02, 0.035, 0.09}, s.haze = {0.03, 0.045, 0.10};
        s.cloudShade = {0.02, 0.025, 0.05}, s.cloudLit = {0.10, 0.12, 0.20}, s.cloudFrom = 0.56, s.cloudTo = 0.72;
        s.airHigh = {0.03, 0.045, 0.10}, s.airLow = {0.01, 0.015, 0.04}, s.seaShade = {0.03, 0.04, 0.08}, s.seaLit = {0.16, 0.19, 0.30}, s.deepSea = {0.005, 0.01, 0.03};
        s.sunDisc = {0.85, 0.88, 0.95}, s.sunGlow = 0.08, s.sunGlowPower = 8;
        s.stars = true;
        s.landmarkLow = {0.62, 0.52, 0.92}, s.landmarkHigh = {0.86, 0.80, 1.0}; // pale violet blossoms
        // Moonstones: pale, and glowing enough to stand out against the night sky.
        s.pieceStone = {0.86, 0.88, 0.98};
        s.lanterns = true, s.fireflies = true;
        s.rockGlow = {0.36, 0.42, 0.62};
        s.hidden = "crescent";
        s.flowers = {{0.62, 0.78, 1.0}, {0.82, 0.70, 1.0}, {0.70, 0.95, 0.92}, {0.95, 0.90, 1.0}}; // pale night flowers
        s.particles = "fireflies", s.particleCount = 40, s.particleDepth = {{0.5, 1.5}};
        s.lightDriftMin = 40, s.lightDriftAmplitude = 0.03;
        s.beds = {{"wind", -28}, {"leaves", -30}};
        s.calls = {};
        t.push_back(s);
    }
    return t;
}

std::string stageNames() {
    std::string names;
    for (const auto& s : stageTable()) names += (names.empty() ? "" : ", ") + s.name;
    return names;
}

// ---- 2D helpers ----------------------------------------------------------------------------------
using Point = cv::Point2d;
using Poly = std::vector<Point>; // convex, counter-clockwise

double cross2(const Point& a, const Point& b) { return a.x * b.y - a.y * b.x; }
double area(const Poly& p) {
    double s = 0;
    for (size_t i = 0; i < p.size(); ++i) s += cross2(p[i], p[(i + 1) % p.size()]);
    return s / 2;
}
Point centroid(const Poly& p) {
    double a = 0, x = 0, y = 0;
    for (size_t i = 0; i < p.size(); ++i) {
        const Point& u = p[i];
        const Point& w = p[(i + 1) % p.size()];
        const double c = cross2(u, w);
        a += c;
        x += (u.x + w.x) * c;
        y += (u.y + w.y) * c;
    }
    if (std::abs(a) < 1e-12) return p.empty() ? Point() : p[0];
    return {x / (3 * a), y / (3 * a)};
}
Poly hull(std::vector<Point> pts) {
    std::sort(pts.begin(), pts.end(), [](const Point& a, const Point& b) { return a.x < b.x || (a.x == b.x && a.y < b.y); });
    if (pts.size() < 3) return pts;
    Poly h(2 * pts.size());
    size_t k = 0;
    for (size_t i = 0; i < pts.size(); ++i) {
        while (k >= 2 && cross2(h[k - 1] - h[k - 2], pts[i] - h[k - 2]) <= 0) --k;
        h[k++] = pts[i];
    }
    for (size_t i = pts.size() - 1, t = k + 1; i > 0; --i) {
        while (k >= t && cross2(h[k - 1] - h[k - 2], pts[i - 1] - h[k - 2]) <= 0) --k;
        h[k++] = pts[i - 1];
    }
    h.resize(k - 1);
    return h;
}
// Keeps the part with dot(n, q) <= c (Sutherland-Hodgman).
Poly clip(const Poly& p, const Point& n, double c) {
    Poly out;
    for (size_t i = 0; i < p.size(); ++i) {
        const Point& a = p[i];
        const Point& b = p[(i + 1) % p.size()];
        const double da = n.dot(a) - c, db = n.dot(b) - c;
        if (da <= 0) out.push_back(a);
        if ((da < 0 && db > 0) || (da > 0 && db < 0)) out.push_back(a + (b - a) * (da / (da - db)));
    }
    return out;
}
Poly inset(const Poly& p, double g) {
    Poly out = p;
    for (size_t i = 0; i < p.size() && out.size() >= 3; ++i) {
        const Point e = p[(i + 1) % p.size()] - p[i];
        const double len = std::hypot(e.x, e.y);
        if (len < 1e-12) continue;
        const Point n{e.y / len, -e.x / len}; // outward for a counter-clockwise polygon
        out = clip(out, n, n.dot(p[i]) - g);
    }
    return out;
}
bool insidePoly(const Poly& p, const Point& q) {
    for (size_t i = 0; i < p.size(); ++i)
        if (cross2(p[(i + 1) % p.size()] - p[i], q - p[i]) < 0) return false;
    return true;
}
// Voronoi cells of k seeds inside a convex polygon (each convex).
std::vector<Poly> split(const Poly& p, int k, Rng& rng) {
    if (k <= 1) return {p};
    double x0 = 1e9, x1 = -1e9, y0 = 1e9, y1 = -1e9;
    for (const auto& q : p) x0 = std::min(x0, q.x), x1 = std::max(x1, q.x), y0 = std::min(y0, q.y), y1 = std::max(y1, q.y);
    const double spacing = 0.8 * std::sqrt(area(p) / k);
    std::vector<Point> seeds;
    for (int attempt = 0; attempt < 4000 && int(seeds.size()) < k; ++attempt) {
        const Point s{rng.range(x0, x1), rng.range(y0, y1)};
        if (!insidePoly(p, s)) continue;
        bool clear = true;
        for (const auto& t : seeds) clear = clear && std::hypot(t.x - s.x, t.y - s.y) >= spacing;
        if (clear) seeds.push_back(s);
    }
    std::vector<Poly> cells;
    for (size_t i = 0; i < seeds.size(); ++i) {
        Poly cell = p;
        for (size_t j = 0; j < seeds.size() && cell.size() >= 3; ++j)
            if (j != i) {
                const Point n = seeds[j] - seeds[i];
                cell = clip(cell, n, n.dot((seeds[i] + seeds[j]) * 0.5));
            }
        if (cell.size() >= 3 && area(cell) > 1e-4) cells.push_back(cell);
    }
    return cells;
}
Poly rect(double x0, double y0, double x1, double y1) { return {{x0, y0}, {x1, y0}, {x1, y1}, {x0, y1}}; }
Point onCircle(double cx, double cy, double r, double deg) { return {cx + r * std::cos(radians(deg)), cy + r * std::sin(radians(deg))}; }
// An ellipse (semi-axes a, b, turned by deg) as a convex polygon.
Poly ellipse(double cx, double cy, double a, double b, double deg = 0, int n = 40) {
    Poly p;
    const double c = std::cos(radians(deg)), s = std::sin(radians(deg));
    for (int k = 0; k < n; ++k) {
        const double t = 2 * kPi * k / n, x = a * std::cos(t), y = b * std::sin(t);
        p.push_back({cx + c * x - s * y, cy + s * x + c * y});
    }
    return p;
}
// The part of p on the far side of the line through a and b from `away`, `gap` from the line.
Poly beyond(const Poly& p, const Point& a, const Point& b, const Point& away, double gap) {
    const Point e = b - a;
    Point n{e.y, -e.x};
    n *= 1.0 / std::hypot(n.x, n.y);
    if (n.dot(away - a) > 0) n = -n; // n points away from `away`
    return clip(p, -n, -(n.dot(a) + gap));
}

// ---- Figures (the trick art) ---------------------------------------------------------------------
// Each shape is a set of convex cells in figure units (x right, y up), normalised afterwards to its
// area centroid at the origin and a largest radius of 1.
struct ShapeDef {
    std::string name, title;
    std::function<std::vector<Poly>(Rng&)> cells;
};

std::vector<ShapeDef> shapeTable() {
    std::vector<ShapeDef> t;
    t.push_back({"drop", "雫", [](Rng& rng) {
                     std::vector<Point> pts{{0, 1.08}};
                     for (int k = 0; k < 64; ++k) pts.push_back(onCircle(0, -0.30, 0.66, 360.0 * k / 64));
                     return split(hull(pts), 9, rng);
                 }});
    t.push_back({"star", "星", [](Rng& rng) {
                     std::vector<Poly> cells;
                     Poly pentagon;
                     for (int k = 0; k < 5; ++k) pentagon.push_back(onCircle(0, 0, 0.40, 90 + 36 + 72.0 * k));
                     for (const auto& c : split(hull(pentagon), 3, rng)) cells.push_back(c);
                     for (int k = 0; k < 5; ++k) {
                         const Point tip = onCircle(0, 0, 1.0, 90 + 72.0 * k), b0 = onCircle(0, 0, 0.40, 90 - 36 + 72.0 * k), b1 = onCircle(0, 0, 0.40, 90 + 36 + 72.0 * k);
                         const Poly spike = hull({tip, b0, b1});
                         const Point m = (b0 + b1) * 0.5, n = (tip - m) * (1.0 / std::hypot(tip.x - m.x, tip.y - m.y));
                         const double c = n.dot(m + (tip - m) * rng.range(0.42, 0.55));
                         cells.push_back(clip(spike, n, c));
                         cells.push_back(clip(spike, -n, -c));
                     }
                     return cells;
                 }});
    t.push_back({"key", "鍵", [](Rng& rng) {
                     std::vector<Poly> cells;
                     const double cy = 0.48, ro = 0.47, ri = 0.19;
                     for (int k = 0; k < 8; ++k) {
                         const double a0 = 292.5 + 45.0 * k, a1 = a0 + 45;
                         cells.push_back(hull({onCircle(0, cy, ri, a0), onCircle(0, cy, ro, a0), onCircle(0, cy, ro, (a0 + a1) / 2), onCircle(0, cy, ro, a1),
                                               onCircle(0, cy, ri, a1)}));
                     }
                     const double cut1 = rng.range(-0.70, -0.60), cut2 = rng.range(-0.34, -0.26), top = cy - ro + 0.02;
                     cells.push_back(rect(-0.15, -1.0, 0.15, cut1));
                     cells.push_back(rect(-0.15, cut1, 0.15, cut2));
                     cells.push_back(rect(-0.15, cut2, 0.15, top));
                     cells.push_back(rect(0.15, -1.0, 0.46, -0.74));
                     cells.push_back(rect(0.15, -0.64, 0.38, -0.42));
                     return cells;
                 }});
    t.push_back({"heart", "ハート", [](Rng& rng) {
                     std::vector<Point> left{{0, 5.0 / 16}, {0, -17.0 / 16}}, right = left;
                     for (int k = 0; k < 96; ++k) {
                         const double s = 2 * kPi * k / 96;
                         const Point p{std::pow(std::sin(s), 3), (13 * std::cos(s) - 5 * std::cos(2 * s) - 2 * std::cos(3 * s) - std::cos(4 * s)) / 16};
                         if (p.x <= 0) left.push_back(p);
                         if (p.x >= 0) right.push_back(p);
                     }
                     std::vector<Poly> cells;
                     for (const auto& half : {left, right})
                         for (const auto& c : split(hull(half), 5, rng)) cells.push_back(c);
                     return cells;
                 }});
    t.push_back({"crescent", "三日月", [](Rng&) {
                     // The crescent between an outer circle and an offset inner one, cut into strips from horn to horn.
                     const Point o{0, 0}, ic{0.45, 0.20};
                     const double R = 1.0, r = 0.82, d = std::hypot(ic.x, ic.y);
                     const double a = (R * R - r * r + d * d) / (2 * d), h = std::sqrt(R * R - a * a);
                     const Point base = o + ic * (a / d), perp{-ic.y / d, ic.x / d};
                     const Point p1 = base + perp * h, p2 = base - perp * h;
                     const double o1 = std::atan2(p1.y, p1.x), o2 = std::atan2(p2.y, p2.x);
                     const double i1 = std::atan2(p1.y - ic.y, p1.x - ic.x), i2 = std::atan2(p2.y - ic.y, p2.x - ic.x);
                     // The outer arc the long way round (away from the inner circle), the inner arc the short way.
                     double oEnd = o2;
                     while (oEnd <= o1) oEnd += 2 * kPi;
                     double iEnd = i2;
                     while (iEnd <= i1) iEnd += 2 * kPi;
                     std::vector<Poly> cells;
                     const int n = 7;
                     for (int k = 0; k < n; ++k) {
                         auto outer = [&](double f) { const double t = o1 + (oEnd - o1) * f; return Point{R * std::cos(t), R * std::sin(t)}; };
                         auto inner = [&](double f) { const double t = i1 + (iEnd - i1) * f; return Point{ic.x + r * std::cos(t), ic.y + r * std::sin(t)}; };
                         const double f0 = double(k) / n, f1 = double(k + 1) / n;
                         cells.push_back(hull({outer(f0), outer((f0 + f1) / 2), outer(f1), inner(f1), inner(f0)}));
                     }
                     return cells;
                 }});
    // More figures (the user, 2026-10-26: "他に図形を作って欲しい"): chunky silhouettes of separate convex
    // parts; thin parts (like the key's shaft) slide apart within the tolerance.
    t.push_back({"fish", "魚", [](Rng& rng) {
                     std::vector<Poly> cells = split(ellipse(-0.2, 0, 0.78, 0.44), 5, rng);
                     cells.push_back(hull({{0.62, 0.04}, {1.02, 0.50}, {0.90, 0.04}})); // the forked tail
                     cells.push_back(hull({{0.62, -0.04}, {1.02, -0.50}, {0.90, -0.04}}));
                     return cells;
                 }});
    t.push_back({"cat", "猫", [](Rng& rng) {
                     const Point c{0, -0.18};
                     const double r = 0.78;
                     Poly head = ellipse(c.x, c.y, r, r * 0.9);
                     std::vector<Poly> cells;
                     for (const double side : {-1.0, 1.0}) {
                         // An ear on a chord of the head, the head cut along that chord.
                         const Point p = c + Point{side * r * std::cos(radians(40)), 0.9 * r * std::sin(radians(40))};
                         const Point q = c + Point{side * r * std::cos(radians(80)), 0.9 * r * std::sin(radians(80))};
                         const Point tip = c + Point{side * 0.86, 1.12};
                         head = beyond(head, p, q, tip, 0.0);
                         cells.push_back(hull({p, q, tip}));
                     }
                     for (const auto& h : split(head, 5, rng)) cells.push_back(h);
                     return cells;
                 }});
    t.push_back({"crown", "王冠", [](Rng& rng) {
                     std::vector<Poly> cells = split(rect(-0.85, -0.62, 0.85, -0.22), 3, rng);
                     cells.push_back(hull({{-0.85, -0.18}, {-0.36, -0.18}, {-0.78, 0.55}}));
                     cells.push_back(hull({{-0.30, -0.18}, {0.30, -0.18}, {0.0, 0.72}}));
                     cells.push_back(hull({{0.36, -0.18}, {0.85, -0.18}, {0.78, 0.55}}));
                     return cells;
                 }});
    t.push_back({"bolt", "稲妻", [](Rng& rng) {
                     std::vector<Poly> cells = split(hull({{-0.02, 1.0}, {0.50, 1.0}, {0.14, 0.12}, {-0.44, 0.12}}), 3, rng);
                     for (const auto& c : split(hull({{-0.14, 0.04}, {0.44, 0.04}, {-0.46, -1.0}}), 2, rng)) cells.push_back(c);
                     return cells;
                 }});
    t.push_back({"arrow", "矢印", [](Rng& rng) {
                     std::vector<Poly> cells = split(hull({{-0.62, 0.18}, {0.62, 0.18}, {0.0, 1.0}}), 3, rng);
                     const double cut1 = rng.range(-0.62, -0.52), cut2 = rng.range(-0.22, -0.12);
                     cells.push_back(rect(-0.22, -1.0, 0.22, cut1));
                     cells.push_back(rect(-0.22, cut1, 0.22, cut2));
                     cells.push_back(rect(-0.22, cut2, 0.22, 0.14));
                     return cells;
                 }});
    t.push_back({"house", "家", [](Rng& rng) {
                     std::vector<Poly> cells = split(rect(-0.62, -0.88, 0.62, 0.14), 4, rng);
                     const Point eaveL{-0.88, 0.18}, eaveR{0.88, 0.18}, ridge{0.0, 0.95};
                     for (const auto& c : split(hull({eaveL, eaveR, ridge}), 3, rng)) cells.push_back(c);
                     cells.push_back(beyond(rect(0.36, 0.30, 0.58, 0.92), eaveR, ridge, Point{0, 0.3}, 0.03)); // the chimney above the roof
                     return cells;
                 }});
    t.push_back({"flower", "花", [](Rng&) {
                     std::vector<Poly> cells = {ellipse(0, 0, 0.30, 0.30, 0, 24)};
                     for (int k = 0; k < 6; ++k) {
                         const double a = 90 + 60.0 * k;
                         const Point c = onCircle(0, 0, 0.64, a);
                         cells.push_back(ellipse(c.x, c.y, 0.33, 0.21, a, 24));
                     }
                     return cells;
                 }});
    t.push_back({"sun", "太陽", [](Rng& rng) {
                     std::vector<Poly> cells = split(ellipse(0, 0, 0.52, 0.52, 0, 32), 3, rng);
                     for (int k = 0; k < 8; ++k) {
                         const double a = 22.5 + 45.0 * k;
                         cells.push_back(hull({onCircle(0, 0, 0.60, a - 13), onCircle(0, 0, 0.60, a + 13), onCircle(0, 0, 1.0, a)}));
                     }
                     return cells;
                 }});
    return t;
}

std::string shapeNames() {
    std::string names;
    for (const auto& s : shapeTable()) names += (names.empty() ? "" : ", ") + s.name;
    return names;
}

std::vector<Poly> figureCells(const ShapeDef& shape, Rng& rng) {
    std::vector<Poly> cells = shape.cells(rng);
    double a = 0;
    Point c{0, 0};
    for (const auto& p : cells) {
        const double w = area(p);
        a += w;
        c += centroid(p) * w;
    }
    c *= 1.0 / a;
    double radius = 0;
    for (auto& p : cells)
        for (auto& q : p) radius = std::max(radius, std::hypot(q.x - c.x, q.y - c.y));
    for (auto& p : cells)
        for (auto& q : p) q = (q - c) * (1.0 / radius);
    std::vector<Poly> out;
    for (const auto& p : cells) {
        const Poly q = inset(p, 0.022); // thin cracks between the rocks
        if (q.size() >= 3 && area(q) > 2e-3) out.push_back(q);
    }
    return out;
}

// ---- The island ----------------------------------------------------------------------------------
// Local coordinates: (lx, lz) = (x - cx, z - cz) / R, heights in units of R above the centre.
struct Spike {
    double x, z, height, width;
};

double polylineDistance(const std::vector<Point>& line, const Point& p, double* along = nullptr) {
    double best = 1e9, total = 0, at = 0;
    for (size_t i = 0; i + 1 < line.size(); ++i) {
        const Point ab = line[i + 1] - line[i];
        const double len2 = ab.dot(ab), len = std::sqrt(len2);
        const double t = std::clamp((p - line[i]).dot(ab) / len2, 0.0, 1.0);
        const Point q = line[i] + ab * t;
        const double d = std::hypot(p.x - q.x, p.y - q.y);
        if (d < best) best = d, at = total + t * len;
        total += len;
    }
    if (along) *along = total > 0 ? at / total : 0;
    return best;
}

struct Island {
    Vec3 centre;
    double R = 0.08;
    uint32_t seed = 0;
    double p1 = 0, p2 = 0, p3 = 0;
    double thetaFall = 0;
    Point hill, pond, ruins, tower, arch;
    std::vector<Point> channel;
    std::vector<std::vector<Point>> paths;
    std::vector<Spike> spikes;
    double pondRadius = 0.15, pondLevel = 0.08;

    double edge(double theta) const {
        return 1 + 0.07 * std::sin(3 * theta + p1) + 0.045 * std::sin(5 * theta + p2) + 0.03 * std::sin(8 * theta + p3) +
               0.05 * (noise(std::cos(theta) * 1.7 + 4, std::sin(theta) * 1.7 + 9, seed) - 0.5);
    }
    double rho(double lx, double lz) const { return std::hypot(lx, lz) / edge(std::atan2(lz, lx)); }
    Point rim(double theta, double q = 1) const { return {q * edge(theta) * std::cos(theta), q * edge(theta) * std::sin(theta)}; }
    double pondMask(const Point& p) const { return smoothstep(pondRadius + 0.03, pondRadius - 0.01, std::hypot(p.x - pond.x, p.y - pond.y)); }
    double channelMask(const Point& p, double* along = nullptr) const { return smoothstep(0.050, 0.028, polylineDistance(channel, p, along)); }
    double waterAt(double along) const { return pondLevel + (0.014 - pondLevel) * std::pow(along, 1.3); }
    double ground(double lx, double lz) const {
        const double r = rho(lx, lz), inner = 1 - smoothstep(0.84, 1.0, r);
        const double base = 0.02 + 0.075 * inner;
        const double hd2 = (lx - hill.x) * (lx - hill.x) + (lz - hill.y) * (lz - hill.y);
        const double bumps = 0.032 * (fbm(lx * 2.3 + 5, lz * 2.3 + 9, seed + 3, 3) - 0.5) + 0.010 * (noise(lx * 9 + 1, lz * 9 + 2, seed + 4) - 0.5);
        double t = base + 0.24 * std::exp(-hd2 / (2 * 0.21 * 0.21)) * inner + bumps * (1 - smoothstep(0.92, 1.0, r));
        const double plaza = smoothstep(0.34, 0.25, std::hypot(lx - ruins.x, lz - ruins.y));
        const double plazaLevel = 0.02 + 0.075 * (1 - smoothstep(0.84, 1.0, rho(ruins.x, ruins.y))) + 0.004;
        return t * (1 - plaza) + plazaLevel * plaza;
    }
    double top(double lx, double lz) const {
        double t = ground(lx, lz);
        const Point p{lx, lz};
        double along = 0;
        const double c = channelMask(p, &along), w = pondMask(p);
        t = t * (1 - c) + std::min(t, waterAt(along) - 0.008) * c;
        return t * (1 - w) + (pondLevel - 0.014) * w; // the bed; the water (island_water) lies on it
    }
    double water(double lx, double lz) const { return std::max(pondMask({lx, lz}), channelMask({lx, lz})); }
    double bottom(double lx, double lz) const { // depth of the underside below the centre, positive
        const double r = rho(lx, lz);
        double u = 0.08 + 0.80 * std::pow(std::max(0.0, 1 - r * r), 0.8);
        for (const Spike& s : spikes) u += s.height * std::pow(std::max(0.0, 1 - std::hypot(lx - s.x, lz - s.z) / s.width), 1.7);
        return u + 0.07 * fbm(lx * 3.1 + 2, lz * 3.1 + 7, seed + 7, 3) * smoothstep(1.05, 0.7, r);
    }
    Vec3 world(double lx, double ly, double lz) const { return centre + Vec3{lx, ly, lz} * R; }
    double topY(double x, double z) const { return centre.y + R * top((x - centre.x) / R, (z - centre.z) / R); }
};

Island planIsland(const Box& box, Rng& rng, uint32_t seed) {
    Island is;
    is.seed = seed;
    is.R = 0.22 * box.size;
    // A little low and away from the viewers (towards -X, -Z, the sides without screens): the lines of
    // sight past it have room in front and above, where the figures float against the sky.
    is.centre = box.centre() + Vec3{-0.05, -0.07, -0.05} * box.size;
    is.p1 = rng.range(0, 2 * kPi), is.p2 = rng.range(0, 2 * kPi), is.p3 = rng.range(0, 2 * kPi);
    // Facing the viewers (the observation range lies towards +X, +Z of the box): the waterfall at the
    // front right, the ruins at the front left, the hill with the tower at the back.
    is.thetaFall = radians(rng.range(18, 48));
    is.pond = {0.44 * std::cos(is.thetaFall + 0.45), 0.44 * std::sin(is.thetaFall + 0.45)};
    is.pondRadius = rng.range(0.13, 0.16);
    is.channel = {is.pond, is.pond * 0.6 + is.rim(is.thetaFall, 0.78) * 0.4, is.rim(is.thetaFall, 0.86), is.rim(is.thetaFall, 1.04)};
    const double thetaHill = is.thetaFall + radians(rng.range(165, 200)), thetaRuins = is.thetaFall + radians(rng.range(95, 120));
    is.hill = {0.42 * std::cos(thetaHill), 0.42 * std::sin(thetaHill)};
    is.tower = is.hill;
    is.ruins = {0.47 * std::cos(thetaRuins), 0.47 * std::sin(thetaRuins)};
    is.arch = (is.ruins + is.pond) * 0.5 + Point{rng.range(-0.04, 0.04), rng.range(-0.04, 0.04)};
    is.paths = {{is.ruins, is.arch, is.pond + (is.arch - is.pond) * (is.pondRadius + 0.06) / std::hypot(is.arch.x - is.pond.x, is.arch.y - is.pond.y)},
                {is.ruins, (is.ruins + is.tower) * 0.5 + Point{rng.range(-0.08, 0.08), rng.range(-0.08, 0.08)}, is.tower}};
    is.pondLevel = 0.02 + 0.075 * (1 - smoothstep(0.84, 1.0, 0.44)) - 0.012;
    // The rock underneath: a main point under the middle and a few smaller ones.
    is.spikes.push_back({rng.range(-0.08, 0.08), rng.range(-0.08, 0.08), rng.range(0.40, 0.52), rng.range(0.40, 0.50)});
    const int n = 4 + rng.index(3);
    for (int k = 0; k < n; ++k) {
        const double a = 2 * kPi * (k + rng.range(0.2, 0.8)) / n, r = rng.range(0.35, 0.68);
        is.spikes.push_back({r * std::cos(a), r * std::sin(a), rng.range(0.14, 0.34), rng.range(0.14, 0.24)});
    }
    return is;
}

// Island-wide rock colours: layered sandstone, darker towards the points.
Colour strata(const Island& is, const Stage& st, const Vec3& p) {
    const auto& bands = st.strata;
    const double depth = (is.centre.y - p.y) / is.R + 0.10 * (noise(p.x / is.R * 3, p.z / is.R * 3, is.seed + 11) - 0.5);
    const int k = int(std::floor(depth / 0.085 + 50));
    Colour c = bands[size_t(k % 5)];
    c = scale(c, 1 - 0.28 * smoothstep(0.6, 1.4, depth));
    return scale(c, 0.94 + 0.12 * noise(p.x * 700, p.z * 700 + p.y * 300, is.seed + 12));
}

struct Feature {
    Point at;
    double radius; // units of R
};

struct IslandParts {
    BakedMesh rock, life, ruins, tower, water;
    BakedMesh lights; // lamps and fireflies: their own colour, no light baked (stages with lanterns)
    // The island changes (2026-10-26): the water of the pond and the stream, the flowers, the ruins as
    // they are (broken) and as they were (restored).
    BakedMesh pond, blossoms, ruinsBroken, ruinsRestored;
    Occluders shade;
    std::vector<Feature> contacts; // trunks and footings that darken the ground around them
};

// The rock: the top heightfield, the cliff of the rim and the underside, one closed polar mesh.
void buildRock(const Island& is, const Stage& st, BakedMesh& m) {
    const int rings = 44, sectors = 150;
    auto topAt = [&](int i, int j) {
        const double th = 2 * kPi * j / sectors, q = double(i) / rings;
        const Point p = is.rim(th, q);
        return is.world(p.x, is.top(p.x, p.y), p.y);
    };
    auto bottomAt = [&](int i, int j) {
        const double th = 2 * kPi * j / sectors, q = double(i) / rings;
        const Point p = is.rim(th, q);
        return is.world(p.x, -is.bottom(p.x, p.y), p.y);
    };
    const Colour grass = st.grass, deep = st.deepGrass, dry = st.dry, path = st.path, sand = st.bank, plaza = st.plaza, earth = st.earth;
    auto topColour = [&](const Vec3& c) {
        const double lx = (c.x - is.centre.x) / is.R, lz = (c.z - is.centre.z) / is.R, r = is.rho(lx, lz);
        const double w = is.water(lx, lz);
        if (w > 0.5) return scale(st.dryBed, 0.92 + 0.12 * hash2(int(c.x * 3000), int(c.z * 3000), 8)); // the dry bed (the water is island_water)
        if (w > 0.15) return sand;
        if (r > 0.965) return scale(earth, 0.95 + 0.1 * hash2(int(c.x * 3000), int(c.z * 3000), 5));
        if (std::hypot(lx - is.ruins.x, lz - is.ruins.y) < 0.27) return scale(plaza, 0.92 + 0.12 * hash2(int(c.x * 2000), int(c.z * 2000), 6));
        for (const auto& line : is.paths)
            if (polylineDistance(line, {lx, lz}) < 0.032 + 0.012 * noise(lx * 20, lz * 20, is.seed + 21)) return path;
        const double n = fbm(lx * 4 + 3, lz * 4 + 1, is.seed + 23, 3);
        Colour g = mix(deep, grass, smoothstep(0.35, 0.6, n));
        g = mix(g, dry, 0.6 * smoothstep(0.62, 0.78, fbm(lx * 6 + 9, lz * 6 + 4, is.seed + 24, 2)));
        return scale(g, 0.93 + 0.14 * hash2(int(c.x * 4000), int(c.z * 4000), 7));
    };
    const double dy = 0.002;
    const Vec3 ctop = is.world(0, is.top(0, 0), 0), cbot = is.world(0, -is.bottom(0, 0), 0);
    for (int j = 0; j < sectors; ++j) {
        const int k = (j + 1) % sectors;
        // Top.
        {
            const Vec3 a = ctop, b = topAt(1, j), c = topAt(1, k);
            m.lit(a, b, c, topColour((a + b + c) / 3.0), (a + b + c) / 3.0 - Vec3{0, dy, 0});
        }
        for (int i = 1; i < rings; ++i) {
            const Vec3 a = topAt(i, j), b = topAt(i, k), c = topAt(i + 1, k), d = topAt(i + 1, j);
            m.lit(a, b, c, topColour((a + b + c) / 3.0), (a + b + c) / 3.0 - Vec3{0, dy, 0});
            m.lit(a, c, d, topColour((a + c + d) / 3.0), (a + c + d) / 3.0 - Vec3{0, dy, 0});
        }
        // Underside.
        {
            const Vec3 a = cbot, b = bottomAt(1, j), c = bottomAt(1, k);
            m.lit(a, b, c, strata(is, st, (a + b + c) / 3.0), (a + b + c) / 3.0 + Vec3{0, dy, 0});
        }
        for (int i = 1; i < rings; ++i) {
            const Vec3 a = bottomAt(i, j), b = bottomAt(i, k), c = bottomAt(i + 1, k), d = bottomAt(i + 1, j);
            m.lit(a, b, c, strata(is, st, (a + b + c) / 3.0), (a + b + c) / 3.0 + Vec3{0, dy, 0});
            m.lit(a, c, d, strata(is, st, (a + c + d) / 3.0), (a + c + d) / 3.0 + Vec3{0, dy, 0});
        }
        // The cliff of the rim: three rows bulging a little.
        const int rows = 3;
        auto cliff = [&](int row, int s) {
            const Vec3 t = topAt(rings, s), b = bottomAt(rings, s);
            const double f = double(row) / rows, th = 2 * kPi * s / sectors;
            Vec3 p = t + (b - t) * f;
            if (row > 0 && row < rows) {
                const double bulge = 0.045 * (noise(std::cos(th) * 6 + row * 3.1, std::sin(th) * 6, is.seed + 31) - 0.35);
                p = p + Vec3{p.x - is.centre.x, 0, p.z - is.centre.z} * bulge;
            }
            return p;
        };
        for (int row = 0; row < rows; ++row) {
            const Vec3 a = cliff(row, j), b = cliff(row, k), c = cliff(row + 1, k), d = cliff(row + 1, j);
            const Vec3 mid = (a + b + c + d) / 4.0, inward = normalized(Vec3{is.centre.x - mid.x, 0, is.centre.z - mid.z}) * dy;
            const Colour col = row == 0 ? scale(earth, 0.9) : strata(is, st, mid);
            m.lit(a, b, c, col, mid + inward);
            m.lit(a, c, d, col, mid + inward);
        }
    }
}

void trunk(BakedMesh& m, const Vec3& base, double r, double h, const Colour& c) {
    std::vector<Vec3> ring;
    for (int k = 0; k < 6; ++k) ring.push_back({base.x + r * std::cos(kPi * k / 3), 0, base.z + r * std::sin(kPi * k / 3)});
    prism(m, ring, base.y, base.y + h, c, c);
}

// A cylinder between two points (closed), for columns lying on the ground.
void cylinderBetween(BakedMesh& m, const Vec3& p0, const Vec3& p1, double r, int n, const Colour& c) {
    const Vec3 axis = normalized(p1 - p0);
    const Vec3 u = normalized(std::abs(axis.y) < 0.9 ? cross(axis, Vec3{0, 1, 0}) : cross(axis, Vec3{1, 0, 0})), w = cross(axis, u);
    const Vec3 inside = (p0 + p1) / 2.0;
    for (int k = 0; k < n; ++k) {
        const double a0 = 2 * kPi * k / n, a1 = 2 * kPi * (k + 1) / n;
        const Vec3 d0 = (u * std::cos(a0) + w * std::sin(a0)) * r, d1 = (u * std::cos(a1) + w * std::sin(a1)) * r;
        m.litQuad(p0 + d0, p0 + d1, p1 + d1, p1 + d0, c, inside);
        m.lit(p0, p0 + d0, p0 + d1, c, inside);
        m.lit(p1, p1 + d0, p1 + d1, c, inside);
    }
}

// A palm (the desert): a leaning trunk of closed drums and drooping fronds (closed slabs); its crown shades.
void palm(BakedMesh& m, const Vec3& base, double height, double lean, double yaw, const Colour& bark, const Colour& frond, Rng& rng, Occluders& shade) {
    const Vec3 dir{std::cos(yaw), 0, std::sin(yaw)}, up{0, 1, 0};
    const int drums = 6;
    auto at = [&](double f) { return base + dir * (lean * f * f) + up * (height * f); };
    for (int k = 0; k < drums; ++k) {
        const double f0 = double(k) / drums, f1 = double(k + 1) / drums;
        cylinderBetween(m, at(f0), at(f1) + (at(f1) - at(f0)) * 0.08, height * 0.045 * (1 - 0.35 * f0), 6, scale(bark, 0.9 + 0.1 * (k % 2)));
    }
    const Vec3 crown = at(1.0);
    const double length = height * 0.55;
    const int fronds = 7;
    for (int k = 0; k < fronds; ++k) {
        const double a = 2 * kPi * (k + rng.range(-0.2, 0.2)) / fronds;
        const Vec3 out{std::cos(a), 0, std::sin(a)}, side = cross(out, up);
        const Vec3 mid = crown + out * (0.5 * length) + up * (0.12 * length), tip = crown + out * length - up * (0.30 * length);
        const double w0 = length * 0.05, w1 = length * 0.11, t = length * 0.025;
        const Colour c = scale(frond, rng.range(0.9, 1.08));
        slab(m, crown - side * w0, crown + side * w0, mid + side * w1, mid - side * w1, t, c);
        slab(m, mid - side * w1, mid + side * w1, tip + side * (w1 * 0.15), tip - side * (w1 * 0.15), t, scale(c, 0.92));
    }
    shade.spheres.push_back({crown, length * 0.55});
}

void buildLife(const Island& is, const Stage& st, Rng& rng, IslandParts& parts) {
    const double R = is.R;
    auto clearOf = [&](const Point& p, double extra) {
        if (is.rho(p.x, p.y) > 0.86 || is.rho(p.x, p.y) < 0.1) return false;
        if (std::hypot(p.x - is.pond.x, p.y - is.pond.y) < is.pondRadius + 0.08 + extra) return false;
        if (polylineDistance(is.channel, p) < 0.09 + extra) return false;
        if (std::hypot(p.x - is.ruins.x, p.y - is.ruins.y) < 0.33 + extra) return false;
        if (std::hypot(p.x - is.tower.x, p.y - is.tower.y) < 0.16 + extra) return false;
        if (std::hypot(p.x - is.arch.x, p.y - is.arch.y) < 0.10 + extra) return false;
        for (const auto& line : is.paths)
            if (polylineDistance(line, p) < 0.06 + extra) return false;
        return true;
    };
    const Colour bark = st.bark;
    const std::vector<Colour>& greens = st.greens;
    std::vector<Point> trees;
    // A golden tree on the hill next to the tower: the island's landmark (a red maple at sunset, a tree of
    // frost in the snow, pale violet blossoms at night, a tall palm in the desert).
    if (st.trees == Stage::Trees::palms) {
        const double a = rng.range(0, 2 * kPi);
        const Point p = is.tower + Point{0.20 * std::cos(a), 0.20 * std::sin(a)};
        trees.push_back(p);
        palm(parts.life, is.world(p.x, is.top(p.x, p.y) - 0.02, p.y), 0.42 * R, 0.08 * R, a, bark, greens[0], rng, parts.shade);
        parts.contacts.push_back({p, 0.03});
    } else {
        const double a = rng.range(0, 2 * kPi);
        const Point p = is.tower + Point{0.20 * std::cos(a), 0.20 * std::sin(a)};
        trees.push_back(p);
        const Vec3 base = is.world(p.x, is.top(p.x, p.y) - 0.02, p.y);
        const double h = 0.20 * R;
        trunk(parts.life, base, 0.026 * R, h + 0.02 * R, bark);
        for (int k = 0; k < 3; ++k) {
            const Vec3 c = base + Vec3{rng.range(-0.05, 0.05) * R, h + rng.range(0.02, 0.07) * R, rng.range(-0.05, 0.05) * R};
            const double r = rng.range(0.10, 0.13) * R;
            const uint32_t s = is.seed + 100 + uint32_t(k);
            icosphere(parts.life, c, {r, r * 0.85, r}, 1, [&](const Vec3& d) { return 0.85 + 0.3 * noise3(d * 2.5, s); },
                      [&](const Vec3& d, const Vec3&) { return scale(mix(st.landmarkLow, st.landmarkHigh, smoothstep(-0.2, 0.7, d.y)), 0.92 + 0.16 * noise3(d * 4, s + 1)); });
            parts.shade.spheres.push_back({c, r * 0.9});
        }
        parts.contacts.push_back({p, 0.03});
    }
    for (int attempt = 0; attempt < 3000 && trees.size() < 17; ++attempt) {
        const double a = rng.range(0, 2 * kPi), q = std::sqrt(rng.range(0.02, 0.74));
        const Point p{q * is.edge(a) * std::cos(a), q * is.edge(a) * std::sin(a)};
        if (!clearOf(p, 0)) continue;
        bool spaced = true;
        for (const auto& t : trees) spaced = spaced && std::hypot(t.x - p.x, t.y - p.y) > 0.15;
        if (!spaced) continue;
        trees.push_back(p);
        const double size = rng.range(0.8, 1.2);
        const Vec3 base = is.world(p.x, is.top(p.x, p.y) - 0.02, p.y);
        const Colour green = greens[size_t(rng.index(int(greens.size())))];
        parts.contacts.push_back({p, 0.02 * size});
        const bool conifer = rng.next() < 0.3 || st.trees == Stage::Trees::conifers;
        if (st.trees == Stage::Trees::palms) { // a palm, leaning a little
            palm(parts.life, base, 0.30 * R * size, rng.range(0.02, 0.07) * R, rng.range(0, 2 * kPi), bark, green, rng, parts.shade);
        } else if (conifer) { // a slim conifer (under snow on the snow stage)
            trunk(parts.life, base, 0.014 * R * size, 0.08 * R * size, bark);
            for (int k = 0; k < 3; ++k) {
                const double y0 = base.y + (0.05 + 0.08 * k) * R * size, y1 = y0 + (0.16 - 0.025 * k) * R * size, r0 = (0.085 - 0.02 * k) * R * size;
                const double phase = rng.range(0, 1);
                cone(parts.life, base.x, base.z, y0, y1, r0, 0, 7, scale(green, 0.85 + 0.06 * k), phase);
                if (st.snowCaps) cone(parts.life, base.x, base.z, y0 + 0.45 * (y1 - y0), y1 + 0.03 * (y1 - y0), r0 * 0.60, 0, 7, st.snow, phase);
                parts.shade.spheres.push_back({{base.x, (y0 + y1) / 2, base.z}, r0 * 0.75});
            }
        } else { // a round broadleaf
            const double h = 0.12 * R * size;
            trunk(parts.life, base, 0.016 * R * size, h + 0.03 * R * size, bark);
            const int blobs = 1 + rng.index(3);
            for (int k = 0; k < blobs; ++k) {
                const Vec3 c = base + Vec3{rng.range(-0.035, 0.035) * R * size, h + (0.07 + rng.range(0, 0.04)) * R * size, rng.range(-0.035, 0.035) * R * size};
                const double r = rng.range(0.075, 0.10) * R * size;
                const uint32_t s = is.seed + 200 + uint32_t(attempt * 3 + k);
                icosphere(parts.life, c, {r, r * 0.9, r}, 1, [&](const Vec3& d) { return 0.86 + 0.28 * noise3(d * 2.5, s); },
                          [&](const Vec3& d, const Vec3&) { return scale(green, (0.86 + 0.22 * smoothstep(-0.3, 0.8, d.y)) * (0.93 + 0.14 * noise3(d * 5, s + 1))); });
                parts.shade.spheres.push_back({c, r * 0.9});
            }
        }
    }
    // A few boulders near the rim.
    const Colour stone = st.boulder;
    for (int k = 0, placed = 0; k < 400 && placed < 6; ++k) {
        const double a = rng.range(0, 2 * kPi);
        const Point p = is.rim(a, rng.range(0.72, 0.9));
        if (!clearOf(p, -0.03)) continue;
        bool spaced = true;
        for (const auto& t : trees) spaced = spaced && std::hypot(t.x - p.x, t.y - p.y) > 0.08;
        if (!spaced) continue;
        ++placed;
        const double r = rng.range(0.025, 0.045) * R;
        const Vec3 c = is.world(p.x, is.top(p.x, p.y), p.y);
        const uint32_t s = is.seed + 300 + uint32_t(k);
        icosphere(parts.life, c, {r, r * 0.7, r * 1.2}, 0, [&](const Vec3& d) { return 0.8 + 0.4 * noise3(d * 2, s); },
                  [&](const Vec3& d, const Vec3&) { return d.y > 0.5 ? st.boulderTop : stone; });
        parts.contacts.push_back({p, 0.03});
    }
}

void buildRuins(const Island& is, const Stage& st, Rng& rng, IslandParts& parts) {
    const double R = is.R;
    const Colour pale = st.pale, worn = st.worn, mossy = st.mossy;
    const double ground = is.top(is.ruins.x, is.ruins.y);
    // The round floor: twelve slabs a little above the flattened ground.
    const double y0 = is.centre.y + (ground - 0.02) * R, y1 = is.centre.y + (ground + 0.012) * R;
    for (int k = 0; k < 12; ++k) {
        const double a0 = 2 * kPi * k / 12, a1 = 2 * kPi * (k + 1) / 12;
        std::vector<Vec3> ring;
        for (const double r : {0.0, 0.25})
            for (const double a : {a0, a1})
                if (r > 0 || a == a0) ring.push_back(is.world(is.ruins.x + r * std::cos(a), 0, is.ruins.y + r * std::sin(a)));
        std::vector<Vec3> wedge = {ring[0], ring[1], ring[2]};
        prism(parts.ruins, wedge, y0, y1 - 0.002 * R * (k % 3), k % 2 ? pale : worn, k % 2 ? pale : worn);
    }
    // Columns around it, one missing, two broken.
    const int columns = 8, missing = rng.index(columns), brokenA = (missing + 3) % columns, brokenB = (missing + 6) % columns;
    std::vector<Vec3> tops(columns);
    std::vector<double> heights(columns);
    for (int k = 0; k < columns; ++k) {
        if (k == missing) continue;
        const double a = 2 * kPi * (k + 0.5) / columns;
        const Point p = is.ruins + Point{0.21 * std::cos(a), 0.21 * std::sin(a)};
        const bool broken = k == brokenA || k == brokenB;
        const double h = (broken ? rng.range(0.07, 0.12) : 0.27) * R;
        const Vec3 base = is.world(p.x, ground + 0.012, p.y);
        cone(parts.ruins, base.x, base.z, base.y - 0.004 * R, base.y + 0.02 * R, 0.040 * R, 0.040 * R, 8, worn);
        cone(parts.ruins, base.x, base.z, base.y + 0.02 * R, base.y + h, 0.028 * R, 0.026 * R, 8, broken ? mossy : pale, a);
        if (broken) {
            cone(parts.ruinsBroken, base.x, base.z, base.y + h, base.y + h + 0.02 * R, 0.026 * R, 0.012 * R, 5, worn, a);
            cone(parts.ruinsRestored, base.x, base.z, base.y + h - 0.004 * R, base.y + 0.27 * R, 0.0262 * R, 0.026 * R, 8, pale, a); // rebuilt
        }
        tops[size_t(k)] = base + Vec3{0, h, 0};
        heights[size_t(k)] = broken ? 0 : h;
        parts.shade.boxes.push_back({base - Vec3{0.028 * R, 0, 0.028 * R}, base + Vec3{0.028 * R, h, 0.028 * R}});
        parts.contacts.push_back({p, 0.035});
    }
    // The missing column, rebuilt.
    {
        const double a = 2 * kPi * (missing + 0.5) / columns;
        const Point p = is.ruins + Point{0.21 * std::cos(a), 0.21 * std::sin(a)};
        const Vec3 base = is.world(p.x, ground + 0.012, p.y);
        cone(parts.ruinsRestored, base.x, base.z, base.y - 0.004 * R, base.y + 0.02 * R, 0.040 * R, 0.040 * R, 8, worn);
        cone(parts.ruinsRestored, base.x, base.z, base.y + 0.02 * R, base.y + 0.27 * R, 0.028 * R, 0.026 * R, 8, pale, a);
    }
    // Lintels over neighbouring whole columns.
    std::vector<bool> spanned(columns, false);
    for (int k = 0; k < columns; ++k) {
        const int n = (k + 1) % columns;
        if (heights[size_t(k)] <= 0 || heights[size_t(n)] <= 0 || rng.next() < 0.35) continue;
        spanned[size_t(k)] = true;
        const Vec3 a = tops[size_t(k)], b = tops[size_t(n)], along = normalized(b - a), side = normalized(cross(along, Vec3{0, 1, 0})) * (0.03 * R);
        const Vec3 a0 = a - along * (0.03 * R), b0 = b + along * (0.03 * R);
        slab(parts.ruins, a0 - side + Vec3{0, 0.012 * R, 0}, b0 - side + Vec3{0, 0.012 * R, 0}, b0 + side + Vec3{0, 0.012 * R, 0},
             a0 + side + Vec3{0, 0.012 * R, 0}, 0.024 * R, pale);
    }
    // Restored, a ring of lintels over every pair of columns that a lintel does not span yet.
    for (int k = 0; k < columns; ++k) {
        const int n = (k + 1) % columns;
        if (spanned[size_t(k)]) continue;
        const double a0 = 2 * kPi * (k + 0.5) / columns, a1 = 2 * kPi * (n + 0.5) / columns;
        const Point p0 = is.ruins + Point{0.21 * std::cos(a0), 0.21 * std::sin(a0)}, p1 = is.ruins + Point{0.21 * std::cos(a1), 0.21 * std::sin(a1)};
        const Vec3 a = is.world(p0.x, ground + 0.012 + 0.27, p0.y), b = is.world(p1.x, ground + 0.012 + 0.27, p1.y);
        const Vec3 along = normalized(b - a), side = normalized(cross(along, Vec3{0, 1, 0})) * (0.03 * R), lift{0, 0.026 * R, 0};
        slab(parts.ruinsRestored, a - along * (0.03 * R) - side + lift, b + along * (0.03 * R) - side + lift, b + along * (0.03 * R) + side + lift,
             a - along * (0.03 * R) + side + lift, 0.022 * R, pale);
    }
    // A fallen drum of a column on the floor (it goes back up when the ruins are restored), and the
    // stone gate on the path to the pond.
    {
        const double a = rng.range(0, 2 * kPi);
        const Point p = is.ruins + Point{0.08 * std::cos(a), 0.08 * std::sin(a)};
        const Vec3 c = is.world(p.x, ground + 0.012 + 0.026, p.y), d{std::cos(a + 1.3) * 0.07 * R, 0, std::sin(a + 1.3) * 0.07 * R};
        cylinderBetween(parts.ruinsBroken, c - d, c + d, 0.026 * R, 8, worn);
    }
    {
        const Point dir = is.pond - is.ruins;
        const double len = std::hypot(dir.x, dir.y);
        const Point side{-dir.y / len * 0.055, dir.x / len * 0.055};
        const double g = is.top(is.arch.x, is.arch.y);
        for (const Point& p : {is.arch + side, is.arch - side}) {
            const Vec3 b = is.world(p.x, g - 0.02, p.y);
            box(parts.ruins, b - Vec3{0.018 * R, 0, 0.018 * R}, b + Vec3{0.018 * R, 0.21 * R, 0.018 * R}, pale);
            parts.shade.boxes.push_back({b - Vec3{0.018 * R, 0, 0.018 * R}, b + Vec3{0.018 * R, 0.21 * R, 0.018 * R}});
            parts.contacts.push_back({p, 0.03});
        }
        const Vec3 a = is.world((is.arch + side * 1.5).x, g + 0.19, (is.arch + side * 1.5).y), b = is.world((is.arch - side * 1.5).x, g + 0.19, (is.arch - side * 1.5).y);
        const Vec3 along = normalized(b - a), across = normalized(cross(along, Vec3{0, 1, 0})) * (0.024 * R);
        slab(parts.ruins, a - across, b - across, b + across, a + across, 0.035 * R, worn);
    }
}

void buildTower(const Island& is, const Stage& st, IslandParts& parts) {
    const double R = is.R;
    const Colour wall = st.towerWall, band = st.towerBand, copper = st.dome, dark = st.windows, gold = st.finial;
    const Point p = is.tower;
    const double g = is.top(p.x, p.y);
    const Vec3 base = is.world(p.x, g - 0.03, p.y);
    const double r = 0.075 * R, h = 0.25 * R;
    cone(parts.tower, base.x, base.z, base.y, base.y + h, r * 1.08, r, 12, wall);
    cone(parts.tower, base.x, base.z, base.y + h, base.y + h + 0.025 * R, r * 1.12, r * 1.12, 12, band);
    // The dome: stacked rings of a half sphere, and a small gold finial.
    const Vec3 top = base + Vec3{0, h + 0.025 * R, 0};
    const int steps = 5;
    for (int k = 0; k < steps; ++k) {
        const double a0 = kPi / 2 * k / steps, a1 = kPi / 2 * (k + 1) / steps, rd = r * 1.05;
        cone(parts.tower, top.x, top.z, top.y + rd * std::sin(a0), top.y + rd * std::sin(a1), rd * std::cos(a0), k + 1 == steps ? 0.0 : rd * std::cos(a1), 12,
             scale(copper, 0.9 + 0.05 * k));
    }
    cone(parts.tower, top.x, top.z, top.y + r * 1.0, top.y + r * 1.0 + 0.05 * R, 0.012 * R, 0, 6, gold);
    // A door towards the front (the viewers are towards +X, +Z) and windows around.
    const Vec3 front = normalized(Vec3{1, 0, 1});
    for (int k = 0; k < 4; ++k) {
        const double a = std::atan2(front.z, front.x) + kPi / 2 * k;
        const Vec3 out{std::cos(a), 0, std::sin(a)}, side{-out.z, 0, out.x};
        const Vec3 c = base + out * (r * 1.02) + Vec3{0, k == 0 ? 0.075 * R : 0.17 * R, 0};
        const double w = (k == 0 ? 0.022 : 0.014) * R, hh = (k == 0 ? 0.045 : 0.022) * R;
        // With lanterns the windows are lit (the door stays dark).
        const bool lit = st.lanterns && k > 0;
        slab(lit ? parts.lights : parts.tower, c - side * w - Vec3{0, hh, 0}, c + side * w - Vec3{0, hh, 0}, c + side * w + Vec3{0, hh, 0}, c - side * w + Vec3{0, hh, 0},
             0.006 * R, lit ? st.lamp : dark);
    }
    parts.shade.boxes.push_back({base - Vec3{r, 0, r}, base + Vec3{r, h + r, r}});
    parts.contacts.push_back({p, 0.09});
}

void buildWater(const Island& is, const Stage& st, Rng& rng, IslandParts& parts) {
    const double R = is.R;
    // The stream reaches the rim at thetaFall; the water falls from there, free of the rock (the
    // underside draws back under the rim), widening and fading into mist.
    const double th = is.thetaFall;
    const Point rimPoint = is.rim(th, 0.985);
    const double topLevel = is.waterAt(1.0) - 0.003;
    const Vec3 out{std::cos(th), 0, std::sin(th)}, side{-std::sin(th), 0, std::cos(th)};
    const Vec3 start = is.world(rimPoint.x, topLevel, rimPoint.y);
    const int segments = 16, across = 3;
    const double fall = rng.range(1.05, 1.25) * R;
    auto centreAt = [&](double s) { return start + out * (R * (0.015 + 0.07 * std::sqrt(s))) - Vec3{0, fall * s, 0}; };
    auto widthAt = [&](double s) { return R * (0.055 + 0.05 * s); };
    auto thickAt = [&](double s) { return R * (0.014 + 0.01 * s); };
    const Colour white = st.fallWhite, blue = st.fallBlue;
    for (int i = 0; i < segments; ++i) {
        const double s0 = double(i) / segments, s1 = double(i + 1) / segments;
        const Vec3 c0 = centreAt(s0), c1 = centreAt(s1);
        // Outward normal of the sheet at each end (perpendicular to the fall and the width).
        auto normalAt = [&](double s) { return normalized(cross(side, centreAt(std::min(1.0, s + 0.01)) - centreAt(std::max(0.0, s - 0.01)))); };
        const Vec3 n0 = normalAt(s0), n1 = normalAt(s1);
        const Vec3 inside = (c0 + c1) / 2.0;
        for (int j = 0; j < across; ++j) {
            const double u0 = -1 + 2.0 * j / across, u1 = -1 + 2.0 * (j + 1) / across;
            const Colour col = scale(mix(blue, white, 0.35 + 0.5 * hash2(i, j, is.seed + 41) + 0.15 * s0), 1.0);
            for (const double f : {1.0, -1.0}) {
                const Vec3 a = c0 + side * (u0 * widthAt(s0)) + n0 * (f * thickAt(s0) / 2), b = c0 + side * (u1 * widthAt(s0)) + n0 * (f * thickAt(s0) / 2);
                const Vec3 c = c1 + side * (u1 * widthAt(s1)) + n1 * (f * thickAt(s1) / 2), d = c1 + side * (u0 * widthAt(s1)) + n1 * (f * thickAt(s1) / 2);
                parts.water.litQuad(a, b, c, d, col, inside);
            }
        }
        for (const double u : {1.0, -1.0}) {
            const Vec3 a = c0 + side * (u * widthAt(s0)) + n0 * (thickAt(s0) / 2), b = c0 + side * (u * widthAt(s0)) - n0 * (thickAt(s0) / 2);
            const Vec3 c = c1 + side * (u * widthAt(s1)) - n1 * (thickAt(s1) / 2), d = c1 + side * (u * widthAt(s1)) + n1 * (thickAt(s1) / 2);
            parts.water.litQuad(a, b, c, d, white, inside);
        }
        if (i == 0 || i + 1 == segments) {
            const double s = i == 0 ? s0 : s1;
            const Vec3 c = centreAt(s), n = i == 0 ? n0 : n1, w = side * widthAt(s), t = n * (thickAt(s) / 2);
            parts.water.litQuad(c - w - t, c + w - t, c + w + t, c - w + t, white, centreAt(i == 0 ? 0.03 : 0.97));
        }
    }
    // Mist where it ends.
    const Vec3 end = centreAt(1.0);
    for (int k = 0; k < 4; ++k) {
        const Vec3 c = end + side * (rng.range(-0.06, 0.06) * R) + out * (rng.range(-0.02, 0.04) * R) - Vec3{0, rng.range(0.0, 0.05) * R, 0};
        const double r = rng.range(0.06, 0.09) * R;
        const uint32_t s = is.seed + 400 + uint32_t(k);
        icosphere(parts.water, c, {r, r * 0.8, r}, 1, [&](const Vec3& d) { return 0.85 + 0.3 * noise3(d * 2.2, s); },
                  [&](const Vec3& d, const Vec3&) { return scale(st.mist, 0.94 + 0.06 * d.y); });
    }
}

// The water of the pond and of the stream to the fall (revealed by a clear): a disc a little above the
// dry bed and closed slabs along the stream, in the stage's water colour.
void buildPondWater(const Island& is, const Stage& st, IslandParts& parts) {
    const double R = is.R;
    std::vector<Vec3> ring;
    for (int k = 0; k < 40; ++k) {
        const double a = 2 * kPi * k / 40;
        ring.push_back(is.world(is.pond.x + 0.98 * is.pondRadius * std::cos(a), 0, is.pond.y + 0.98 * is.pondRadius * std::sin(a)));
    }
    const double y = is.centre.y + is.pondLevel * R;
    prism(parts.pond, ring, y - 0.03 * R, y + 0.004 * R, st.shallow, st.water);
    const int steps = 14;
    for (int i = 0; i < steps; ++i) {
        // Points along the stream (the channel polyline by its length).
        auto at = [&](double f) {
            double total = 0;
            for (size_t k = 0; k + 1 < is.channel.size(); ++k) total += std::hypot(is.channel[k + 1].x - is.channel[k].x, is.channel[k + 1].y - is.channel[k].y);
            double want = f * total;
            for (size_t k = 0; k + 1 < is.channel.size(); ++k) {
                const Point d = is.channel[k + 1] - is.channel[k];
                const double len = std::hypot(d.x, d.y);
                if (want <= len || k + 2 == is.channel.size()) return is.channel[k] + d * std::min(1.0, want / len);
                want -= len;
            }
            return is.channel.back();
        };
        const Point a = at(double(i) / steps), b = at(double(i + 1) / steps), d = b - a;
        const double len = std::max(1e-9, std::hypot(d.x, d.y));
        const Point side{-d.y / len * 0.03, d.x / len * 0.03};
        if (is.rho(b.x, b.y) > 1.0) break;
        const double ya = is.waterAt(double(i) / steps) - 0.002, yb = is.waterAt(double(i + 1) / steps) - 0.002;
        slab(parts.pond, is.world((a - side).x, ya, (a - side).y), is.world((b - side).x, yb, (b - side).y), is.world((b + side).x, yb, (b + side).y),
             is.world((a + side).x, ya, (a + side).y), 0.008 * R, st.water);
    }
}

// Flowers over the grass (revealed by a clear): small clusters of petals with a centre, in the stage's
// colours, from their own random numbers.
void buildBlossoms(const Island& is, const Stage& st, uint32_t seed, IslandParts& parts) {
    const double R = is.R;
    Rng rng(seed * 6151ull + 7);
    int placed = 0;
    for (int k = 0; k < 2000 && placed < 34; ++k) {
        const double a = rng.range(0, 2 * kPi), q = std::sqrt(rng.range(0.02, 0.8));
        const Point p = is.rim(a, q);
        if (is.water(p.x, p.y) > 0.05 || std::hypot(p.x - is.ruins.x, p.y - is.ruins.y) < 0.28 || std::hypot(p.x - is.tower.x, p.y - is.tower.y) < 0.14) continue;
        bool onPath = false;
        for (const auto& line : is.paths) onPath = onPath || polylineDistance(line, p) < 0.05;
        if (onPath) continue;
        const Colour petal = st.flowers[size_t(rng.index(int(st.flowers.size())))];
        const Vec3 base = is.world(p.x, is.top(p.x, p.y), p.y);
        for (int j = 0; j < 3; ++j) {
            const double b = rng.range(0, 2 * kPi), r = 0.028 * R;
            const Vec3 c = base + Vec3{std::cos(b) * 0.035 * R, 0.03 * R + rng.range(0, 0.015) * R, std::sin(b) * 0.035 * R};
            icosphere(parts.blossoms, c, {r, r * 0.7, r}, 0, nullptr, [&](const Vec3& d, const Vec3&) { return d.y > 0.6 ? Colour{1.0, 0.86, 0.30} : petal; });
        }
        ++placed;
    }
}

// Lanterns along the paths and at the gate and the tower door (stages with lanterns), fireflies over the
// grass (night). Placed from their own random numbers, after everything else, so the rest of the island
// is the same with or without them.
void buildLights(const Island& is, const Stage& st, uint32_t seed, IslandParts& parts) {
    if (!st.lanterns && !st.fireflies) return;
    const double R = is.R;
    const Colour post{0.24, 0.20, 0.18};
    auto lantern = [&](const Point& p) {
        const Vec3 base = is.world(p.x, is.top(p.x, p.y) - 0.01, p.y);
        const double h = 0.10 * R, w = 0.006 * R, head = 0.014 * R;
        box(parts.ruins, base - Vec3{w, 0, w}, base + Vec3{w, h, w}, post);
        box(parts.lights, base + Vec3{-head, h, -head}, base + Vec3{head, h + 2 * head, head}, st.lamp);
        parts.contacts.push_back({p, 0.012});
    };
    if (st.lanterns) {
        for (const auto& line : is.paths)
            for (size_t i = 0; i + 1 < line.size(); ++i) {
                const Point a = line[i], b = line[i + 1], d = b - a;
                const double len = std::hypot(d.x, d.y);
                const Point side{-d.y / len * 0.05, d.x / len * 0.05};
                for (double t = 0.07; t < len - 0.03; t += 0.15) {
                    const Point p = a + d * (t / len) + side * ((int(t / 0.15) % 2) ? 1.0 : -1.0);
                    if (is.water(p.x, p.y) < 0.05 && is.rho(p.x, p.y) < 0.9) lantern(p);
                }
            }
    }
    if (st.fireflies) {
        Rng rng(seed * 7477ull + 31);
        for (int k = 0, placed = 0; k < 400 && placed < 26; ++k) {
            const double a = rng.range(0, 2 * kPi), q = std::sqrt(rng.range(0.0, 0.8));
            const Point p = is.rim(a, q);
            const Vec3 c = is.world(p.x, is.top(p.x, p.y) + rng.range(0.05, 0.28), p.y);
            const double r = rng.range(0.005, 0.009) * R;
            icosphere(parts.lights, c, {r, r, r}, 0, nullptr, [&](const Vec3&, const Vec3&) { return Colour{0.85, 1.0, 0.55}; });
            ++placed;
        }
    }
}

// ---- Floating rocks --------------------------------------------------------------------------------
struct FigureFrame {
    Vec3 eye, axis, up, right;
    double tanHalf = 0;
    Vec3 at(const Point& p, double z) const { return eye + (axis + (right * p.x + up * p.y) * tanHalf) * z; }
};

// A rock covering exactly `cell` seen from the frame's eye: the front face on the rays through the
// cell's outline (bumpy along the rays), the body narrowing behind it to a blunt point.
BakedMesh pieceRock(const FigureFrame& f, const Poly& cell, double zFront, const Colour& stone, Rng& rng) {
    BakedMesh m;
    const Point c = centroid(cell);
    const double size = std::sqrt(area(cell)) * f.tanHalf * zFront, tau = size * rng.range(0.75, 1.0);
    std::vector<Point> ring;
    for (size_t i = 0; i < cell.size(); ++i) {
        const Point a = cell[i], b = cell[(i + 1) % cell.size()];
        const int n = std::max(1, int(std::ceil(std::hypot(b.x - a.x, b.y - a.y) / 0.13)));
        for (int k = 0; k < n; ++k) ring.push_back(a + (b - a) * (double(k) / n));
    }
    std::vector<Vec3> front, back;
    for (const auto& p : ring) {
        front.push_back(f.at(p, zFront + tau * rng.range(-0.10, 0.16)));
        back.push_back(f.at(c + (p - c) * rng.range(0.55, 0.78), zFront + tau * rng.range(0.72, 1.0)));
    }
    const Vec3 bulge = f.at(c, zFront - tau * 0.22), apex = f.at(c, zFront + tau * rng.range(1.15, 1.35)), inside = f.at(c, zFront + tau * 0.45);
    for (size_t i = 0; i < ring.size(); ++i) {
        const size_t j = (i + 1) % ring.size();
        m.lit(bulge, front[i], front[j], scale(stone, rng.range(0.92, 1.06)), inside);
        m.litQuad(front[i], front[j], back[j], back[i], scale(stone, rng.range(0.86, 1.0)), inside);
        m.lit(apex, back[j], back[i], scale(stone, rng.range(0.80, 0.95)), inside);
    }
    return m;
}

// A small floating islet: a rough rock with a grassy top.
BakedMesh decoyRock(const Vec3& c, double r, uint32_t seed, const Stage& st) {
    BakedMesh m;
    icosphere(m, c, {r, r * 0.8, r}, 1,
              [&](const Vec3& d) {
                  const double k = 0.8 + 0.4 * noise3(d * 1.8, seed);
                  return d.y > 0.35 ? std::min(k, 0.45 / std::max(0.36, d.y)) : k * (1 + 0.5 * std::max(0.0, -d.y - 0.4)); // flat top, pointed bottom
              },
              [&](const Vec3& d, const Vec3&) { return d.y > 0.32 ? st.decoyTop : scale(st.decoyRock, 0.9 + 0.1 * noise3(d * 4, seed + 1)); });
    return m;
}

// The island's mesh nodes in the pack, by name (empty parts are left out by the callers).
std::vector<std::pair<std::string, const BakedMesh*>> islandMeshes(const IslandParts& p) {
    return {{"island_rock", &p.rock},        {"island_trees", &p.life},           {"island_ruins", &p.ruins},
            {"island_tower", &p.tower},      {"island_waterfall", &p.water},      {"island_lights", &p.lights},
            {"island_water", &p.pond},       {"island_blossoms", &p.blossoms},    {"island_ruins_broken", &p.ruinsBroken},
            {"island_ruins_restored", &p.ruinsRestored}};
}

// Spheres around the island's geometry (cells of `cell` m), for the search of the figures.
std::vector<std::pair<Vec3, double>> obstacleSpheres(const std::vector<const BakedMesh*>& meshes, double cell) {
    std::map<std::tuple<int, int, int>, std::vector<Vec3>> cells;
    for (const BakedMesh* m : meshes)
        for (const auto& t : m->triangles())
            for (const Vec3* p : {&t.a, &t.b, &t.c})
                cells[{int(std::floor(p->x / cell)), int(std::floor(p->y / cell)), int(std::floor(p->z / cell))}].push_back(*p);
    std::vector<std::pair<Vec3, double>> out;
    for (const auto& [key, pts] : cells) {
        const Vec3 c{(std::get<0>(key) + 0.5) * cell, (std::get<1>(key) + 0.5) * cell, (std::get<2>(key) + 0.5) * cell};
        double r = 0;
        for (const auto& p : pts) r = std::max(r, length(p - c));
        out.push_back({c, r});
    }
    return out;
}

struct PlacedFigure {
    madoverse::TrickFigure trick;
    std::string shape, surface;
    FigureFrame frame;
    double halfAngleDeg = 0, zNear = 0, zFar = 0;
    std::vector<BakedMesh> rocks;
    std::vector<std::pair<Vec3, double>> bounds; // spheres around the rocks
};

bool coneClear(const Vec3& eye, const Vec3& axis, double halfAngle, const std::vector<std::pair<Vec3, double>>& spheres, double marginRad, double* worst = nullptr) {
    double best = 1e9;
    for (const auto& [c, r] : spheres) {
        const Vec3 d = c - eye;
        const double dist = length(d);
        if (dist <= r) return false;
        const double clearance = angleBetween(axis, d) - halfAngle - std::asin(std::min(1.0, r / dist));
        best = std::min(best, clearance);
        if (clearance < marginRad) return false;
    }
    if (worst) *worst = best;
    return true;
}

struct Options {
    std::string screensPath, output, library, report, id, title; // id, title: the stage's when not given
    std::string stage = "sky";
    std::string hidden;  // the hidden figure: the stage's when empty, none for no hidden figure
    std::string clear = "shoot"; // how a figure is found: shoot the light arrow (2026-10-26) or hold it in the sight
    uint64_t version = 1;        // the pack's version (--library: DIR/<id>/<version>, never over an existing one)
    int stageNumber = 0, stageCount = 0; // --stage-number N/M: this island is stage N of M (trick.json stage)
    std::string next;                    // --next ID: the pack the Window goes on to once every figure is found
    std::string sounds;  // a sound library (madoverse-make-sounds DIR); empty: synthesized for this pack
    uint64_t seed = 1;
    std::vector<std::string> figures; // the stage's when not given
    double toleranceDeg = 4;
    // The nearest viewpoint at least this far in front of the screen it looks through: closer, the phone sees too
    // few of the screens' own markers to keep its pose (2026-10-26: lost about 21 cm from the MacBook Pro's
    // screen, and the drop's viewpoint was 13 cm from it; 0.30 placed no star through the Air's screen).
    double minScreenDistanceM = 0.25;
};

// Finds a viewpoint and builds the rocks of one figure seen through `face`, clear of the island and of
// the figures already placed; checks it as SPEC 6.10 does. Throws when no placement passes.
PlacedFigure placeFigure(const madoverse::Screens& screens, const Box& box, size_t faceIndex, const ShapeDef& shape, const Options& o, const Stage& st, Rng& rng,
                         const std::vector<std::pair<Vec3, double>>& islandSpheres, const std::map<std::string, const MeshData*>& meshes,
                         const std::vector<PlacedFigure>& placed, std::string& log) {
    const madoverse::SurfaceFrame& face = box.faces[faceIndex];
    const madoverse::EyeBox volume = screens.observationVolume;
    const std::vector<Poly> cells = figureCells(shape, rng);
    std::vector<std::pair<Vec3, double>> obstacles = islandSpheres;
    for (const auto& p : placed) obstacles.insert(obstacles.end(), p.bounds.begin(), p.bounds.end());
    struct Candidate {
        Vec3 eye, axis;
        double tIn, tOut, score, halfAngle;
    };
    for (const double halfDeg : {9.5, 8.5, 7.5, 6.5, 5.8, 5.2, 4.6, 4.0}) {
        const double half = radians(halfDeg), tanHalf = std::tan(half);
        std::vector<Candidate> candidates;
        int counts[6] = {0, 0, 0, 0, 0, 0}; // eyes, fitting cones, deep enough, clear of the island, not hiding, apart
        const int ne = 9, nq = 11;
        for (int ix = 0; ix < ne; ++ix)
            for (int iy = 0; iy < ne; ++iy)
                for (int iz = 0; iz < ne; ++iz) {
                    const Vec3 eye{volume.min.x + (volume.max.x - volume.min.x) * (0.06 + 0.88 * ix / (ne - 1)),
                                   volume.min.y + (volume.max.y - volume.min.y) * (0.06 + 0.88 * iy / (ne - 1)),
                                   volume.min.z + (volume.max.z - volume.min.z) * (0.06 + 0.88 * iz / (ne - 1))};
                    // Outside the box, in front of this surface (SPEC 6.10 (c)); the other surfaces may face away.
                    if (madoverse::insideBox(screens, eye, 0.05)) continue;
                    if (dot(eye - face.origin, face.normal) < o.minScreenDistanceM) continue; // the phone that far from its screen
                    ++counts[0];
                    for (int iu = 0; iu < nq; ++iu)
                        for (int iv = 0; iv < nq; ++iv) {
                            const Vec3 q = face.origin + face.axisR * (face.widthM * (0.15 + 0.7 * iu / (nq - 1))) + face.axisU * (face.heightM * (0.15 + 0.7 * iv / (nq - 1)));
                            const Vec3 axis = normalized(q - eye);
                            const Vec3 up = normalized(Vec3{0, 1, 0} - axis * axis.y), right = normalized(cross(axis, up));
                            // The cone must cross the face inside its edges (1.5 cm to spare) and lie behind every surface for a good depth.
                            bool fits = true;
                            double tIn = 1e-6, tOut = 1e9;
                            for (int k = 0; k <= 16 && fits; ++k) {
                                const double a = 2 * kPi * k / 16;
                                const Vec3 w = k == 16 ? axis : axis + (right * std::cos(a) + up * std::sin(a)) * (tanHalf * 1.1);
                                const double de = dot(eye - face.origin, face.normal), dw = dot(w, face.normal);
                                if (dw >= 0) {
                                    fits = false;
                                    break;
                                }
                                const Vec3 hit = eye + w * (-de / dw);
                                const double u = dot(hit - face.origin, face.axisR), v = dot(hit - face.origin, face.axisU);
                                if (std::min({u, face.widthM - u, v, face.heightM - v}) < 0.015) fits = false;
                                const auto [a0, b0] = box.interval(eye, w, 0.012);
                                tIn = std::max(tIn, a0);
                                tOut = std::min(tOut, b0);
                            }
                            if (!fits) continue;
                            // Seen through this face mostly from in front of it: it faces the eye more than any other surface.
                            bool facing = true;
                            for (const auto& other : box.faces)
                                if (&other != &face && dot(-axis, other.normal) >= dot(-axis, face.normal)) facing = false;
                            if (!facing) continue;
                            ++counts[1];
                            if (tOut - tIn < 0.12) continue;
                            const double dMid = (tIn + tOut) / 2;
                            tIn = std::max(tIn, 0.62 * dMid);
                            tOut = std::min(tOut, 1.45 * dMid);
                            if (tOut - tIn < 0.12) continue;
                            ++counts[2];
                            double clearance = 0;
                            if (!coneClear(eye, axis, std::atan(tanHalf * 1.06), obstacles, radians(0.6), &clearance)) continue;
                            ++counts[3];
                            // The rocks must not hide the figures placed before.
                            bool hides = false;
                            for (const auto& p : placed)
                                for (int k = 0; k <= 6 && !hides; ++k) {
                                    const double z = tIn + (tOut - tIn) * k / 6;
                                    hides = !coneClear(p.frame.eye, p.frame.axis, radians(p.halfAngleDeg) * 1.12, {{eye + axis * z, z * tanHalf * 1.15}}, radians(1.0));
                                }
                            if (hides) continue;
                            ++counts[4];
                            // The viewpoint ranges must stay apart (SPEC 6.10 (e)), with room: a range twice as wide.
                            madoverse::TrickFigure guess;
                            guess.viewDirection = -axis;
                            guess.centre = eye + axis * (0.9 * dMid);
                            guess.distanceMin = 0.9 * dMid * 0.80;
                            guess.distanceMax = 0.9 * dMid * 1.20;
                            guess.toleranceDeg = 2 * o.toleranceDeg;
                            guess.up = normalized(Vec3{0, 1, 0} - axis * axis.y);
                            bool overlaps = false;
                            for (const auto& p : placed) {
                                madoverse::TrickFigure wide = p.trick;
                                wide.toleranceDeg *= 2;
                                overlaps = overlaps || madoverse::trickRangesOverlap(guess, wide);
                            }
                            if (overlaps) continue;
                            // Away from where one naturally stands (the screens' reference eye, seeing all of them) and from the
                            // other figures' viewpoints, so each figure has to be looked for.
                            const Vec3 natural = screens.layout.referenceEye;
                            if (degrees(angleBetween(-axis, natural - guess.centre)) < 4 * o.toleranceDeg) continue;
                            bool close = false;
                            for (const auto& p : placed) close = close || degrees(angleBetween(-axis, p.trick.viewDirection)) < 4 * o.toleranceDeg;
                            if (close) continue;
                            ++counts[5];
                            double spread = 1e9;
                            for (const auto& p : placed) spread = std::min(spread, degrees(angleBetween(-axis, p.trick.viewDirection)));
                            const double score = 0.8 * std::min(tOut / tIn - 1, 0.8) / 0.8 + 1.5 * dot(-axis, face.normal) + 0.4 * std::min(degrees(clearance), 6.0) / 6.0 +
                                                 0.4 * std::min(spread, 40.0) / 40.0 + 0.3 * std::min(degrees(angleBetween(-axis, natural - guess.centre)), 30.0) / 30.0 -
                                                 0.5 * std::max(0.0, std::abs(dMid - 0.65) - 0.2) / 0.2 + 0.1 * rng.next();
                            candidates.push_back({eye, axis, tIn, tOut, score, half});
                        }
                }
        std::stable_sort(candidates.begin(), candidates.end(), [](const Candidate& a, const Candidate& b) { return a.score > b.score; });
        {
            std::ostringstream c;
            c << "  " << shape.name << " through " << box.ids[faceIndex] << " at " << halfDeg << " degrees: eyes " << counts[0] << ", cones on the face " << counts[1]
              << ", deep enough " << counts[2] << ", clear of the island " << counts[3] << ", hiding nothing " << counts[4] << ", apart " << counts[5] << "\n";
            log += c.str();
        }
        size_t tried = 0;
        for (const Candidate& cand : candidates) {
            if (++tried > 30) break;
            PlacedFigure out;
            out.shape = shape.name;
            out.halfAngleDeg = degrees(cand.halfAngle);
            out.frame.eye = cand.eye;
            out.frame.axis = cand.axis;
            out.frame.up = normalized(Vec3{0, 1, 0} - cand.axis * cand.axis.y);
            out.frame.right = normalized(cross(cand.axis, out.frame.up));
            out.frame.tanHalf = std::tan(cand.halfAngle);
            // Near and far layers, neighbouring cells apart: a greedy two-colouring by distance.
            std::vector<int> layer(cells.size(), 0);
            std::vector<Point> centres;
            for (const auto& c : cells) centres.push_back(centroid(c));
            for (size_t i = 0; i < cells.size(); ++i) layer[i] = int(i % 2);
            for (int pass = 0; pass < 6; ++pass)
                for (size_t i = 0; i < cells.size(); ++i) {
                    double same = 0, other = 0;
                    for (size_t j = 0; j < cells.size(); ++j) {
                        if (i == j) continue;
                        const double w = 1.0 / (0.05 + std::hypot(centres[i].x - centres[j].x, centres[i].y - centres[j].y));
                        (layer[j] == layer[i] ? same : other) += w;
                    }
                    if (same > other * 1.15) layer[i] = 1 - layer[i];
                }
            const double span = cand.tOut - cand.tIn;
            std::vector<double> depth(cells.size());
            for (size_t i = 0; i < cells.size(); ++i)
                depth[i] = layer[i] == 0 ? cand.tIn + span * rng.range(0.05, 0.20) : cand.tOut - span * rng.range(0.05, 0.20);
            bool inside = true;
            for (size_t i = 0; i < cells.size() && inside; ++i) {
                // Pull a rock towards the middle until all of it lies behind the surfaces.
                BakedMesh rock;
                for (int pull = 0; pull < 12; ++pull) {
                    Rng local(o.seed * 1000003ull + faceIndex * 7919ull + i * 104729ull + uint64_t(pull));
                    rock = pieceRock(out.frame, cells[i], depth[i], st.pieceStone, local);
                    bool ok = true;
                    for (const auto& t : rock.triangles())
                        for (const Vec3* p : {&t.a, &t.b, &t.c}) ok = ok && box.inside(*p, 0.006);
                    if (ok) break;
                    depth[i] += (layer[i] == 0 ? 1 : -1) * span * 0.04;
                    rock = BakedMesh();
                }
                if (rock.empty()) inside = false;
                else out.rocks.push_back(rock);
            }
            if (!inside) continue;
            double nearSum = 0, farSum = 0;
            int nearCount = 0, farCount = 0;
            for (size_t i = 0; i < cells.size(); ++i) (layer[i] == 0 ? nearSum : farSum) += depth[i], ++(layer[i] == 0 ? nearCount : farCount);
            out.zNear = nearSum / std::max(1, nearCount);
            out.zFar = farSum / std::max(1, farCount);
            const double dc = 2 / (1 / out.zNear + 1 / out.zFar);
            madoverse::TrickFigure& t = out.trick;
            t.id = shape.name;
            t.title = shape.title;
            t.centre = cand.eye + cand.axis * dc;
            t.viewDirection = -cand.axis;
            t.distanceMin = dc * 0.86;
            t.distanceMax = dc * 1.14;
            t.toleranceDeg = o.toleranceDeg;
            t.up = out.frame.up;
            if (dot(t.centre + t.viewDirection * t.distanceMin - face.origin, face.normal) < o.minScreenDistanceM) {
                log += "  " + shape.name + ": candidate rejected: the nearest viewpoint is closer to the screen than --min-screen-distance;\n";
                continue;
            }
            // The framing of the judge (SPEC 6.10 condition 4): the bounding sphere about the centre must reach
            // min_size_ratio of the short side of the phone's image at the farthest distance; 0.2 when the figure
            // is large enough, less for a small one (with 10 % to spare).
            {
                double radius = 0;
                for (const auto& r : out.rocks)
                    for (const auto& tri : r.triangles())
                        for (const Vec3* p : {&tri.a, &tri.b, &tri.c}) radius = std::max(radius, length(*p - t.centre));
                const madoverse::TrickCheckOptions defaults;
                const double tanShort = std::tan(radians(defaults.phoneHfovDeg) / 2) / defaults.phoneAspect;
                const double farRatio = std::tan(std::asin(std::min(0.999, radius / t.distanceMax))) / tanShort;
                t.minSizeRatio = std::min(0.2, std::floor(90 * farRatio) / 100);
            }
            for (size_t i = 0; i < out.rocks.size(); ++i) {
                std::ostringstream id;
                id << shape.name << '_' << std::setw(2) << std::setfill('0') << i + 1;
                t.pieces.push_back(id.str());
            }
            // Check it as SPEC 6.10 does, against the island and the figures before it.
            std::vector<MeshData> geometry;
            for (const auto& r : out.rocks) geometry.push_back(r.geometry());
            std::map<std::string, const MeshData*> nodes = meshes;
            for (size_t i = 0; i < geometry.size(); ++i) nodes[t.pieces[i]] = &geometry[i];
            madoverse::TrickGame game;
            game.figures = {t};
            const auto check = madoverse::checkTrickGeometry(game, screens, nodes);
            if (!check.front().pass()) {
                log += "  " + shape.name + ": candidate rejected:";
                for (const auto& p : check.front().problems) log += " " + p + ";";
                log += "\n";
                continue;
            }
            out.surface = check.front().surface;
            for (const auto& r : out.rocks) {
                Vec3 lo{1e9, 1e9, 1e9}, hi{-1e9, -1e9, -1e9};
                for (const auto& tri : r.triangles())
                    for (const Vec3* p : {&tri.a, &tri.b, &tri.c})
                        lo = {std::min(lo.x, p->x), std::min(lo.y, p->y), std::min(lo.z, p->z)}, hi = {std::max(hi.x, p->x), std::max(hi.y, p->y), std::max(hi.z, p->z)};
                out.bounds.push_back({(lo + hi) / 2.0, length(hi - lo) / 2});
            }
            return out;
        }
    }
    throw std::runtime_error("no viewpoint for figure " + shape.name + " through surface " + box.ids[faceIndex] + " (a larger box or observation range, or another seed)\n" + log);
}

// ---- The sky ---------------------------------------------------------------------------------------
// A 360x180 picture (SPEC 2.3: u = 0.5 straight ahead along -Z, growing to the right; v = 0 at the
// zenith): blue above with fair-weather clouds, a sea of clouds below. And the mask of what drifts
// (the sky above the horizon, away from the sun).
void writeSky(const fs::path& colourPath, const fs::path& maskPath, int width, const Stage& st, uint32_t seed) {
    const int height = width / 2;
    const Light& light = st.light;
    cv::Mat image(height, width, CV_8UC3), mask(height, width, CV_8UC1);
    const Colour zenith = st.zenith, horizon = st.horizon, haze = st.haze;
    const double sunXZ = std::hypot(light.sun.x, light.sun.z);
    for (int j = 0; j < height; ++j)
        for (int i = 0; i < width; ++i) {
            const double lon = ((i + 0.5) / width - 0.5) * 2 * kPi, lat = (0.5 - (j + 0.5) / height) * kPi;
            const Vec3 d{std::cos(lat) * std::sin(lon), std::sin(lat), -std::cos(lat) * std::cos(lon)};
            const double mu = dot(d, light.sun);
            Colour c; // linear
            if (d.y >= 0) {
                c = mix(horizon, zenith, std::pow(d.y, 0.5));
                // Clouds on a layer above: perspective-correct, thinning into the haze.
                if (d.y > 0.015) {
                    const double s = 1.0 / d.y, x = d.x * s, z = d.z * s;
                    const double n = fbm(x * 0.9 + 11, z * 0.9 + 3, seed + 501, 5);
                    const double far = std::exp(-std::hypot(x, z) / 9.0);
                    const double cover = smoothstep(st.cloudFrom, st.cloudTo, n) * far * (1 - smoothstep(0.80, 0.93, mu));
                    const double lit = smoothstep(0.35, 0.75, fbm(x * 0.9 + 11 + light.sun.x * 0.25, z * 0.9 + 3 + light.sun.z * 0.25, seed + 501, 5));
                    const Colour cloud = mix(st.cloudShade, st.cloudLit, 1 - 0.6 * lit);
                    c = mix(c, cloud, cover);
                }
                c = mix(c, haze, std::exp(-d.y * 30) * 0.6);
            } else {
                // Below: blue air down to a sea of clouds far below, with gaps to a deep sea.
                const double down = -d.y;
                const Colour air = mix(st.airHigh, st.airLow, std::pow(down, 0.6));
                const double s = 1.0 / std::max(1e-3, down), x = d.x * s, z = d.z * s;
                const double n = fbm(x * 0.45 + 7, z * 0.45 + 1, seed + 601, 5);
                const double billow = 1 - std::abs(2 * fbm(x * 1.5 + 2, z * 1.5 + 8, seed + 602, 4) - 1);
                const double cover = smoothstep(0.40, 0.58, n);
                const double lit = smoothstep(0.25, 0.85, 0.55 * billow + 0.45 * fbm(x * 1.5 + 2 + light.sun.x * 0.3, z * 1.5 + 8 + light.sun.z * 0.3, seed + 602, 4));
                const Colour cloud = mix(st.seaShade, st.seaLit, lit);
                const Colour sea = mix(st.deepSea, air, 0.35);
                c = mix(sea, cloud, cover);
                c = mix(c, air, 1 - std::exp(-std::hypot(x, z) / 6.0));
            }
            // The sun (the moon at night) and its glow; along the horizon towards it, the sunset's band.
            c = add(c, scale(st.sunDisc, st.sunGlow * std::pow(std::max(0.0, mu), st.sunGlowPower) + 4.0 * std::pow(std::max(0.0, mu), 900)));
            if (st.horizonGlow.r + st.horizonGlow.g + st.horizonGlow.b > 0) {
                const double toward = (d.x * light.sun.x + d.z * light.sun.z) / (std::max(1e-9, std::hypot(d.x, d.z)) * std::max(1e-9, sunXZ));
                c = add(c, scale(st.horizonGlow, std::exp(-std::abs(d.y) * 6) * std::pow(std::max(0.0, toward), 3)));
            }
            if (st.stars && d.y > 0.02) {
                const double h = hash2(i, j, seed + 77);
                if (h > 0.9975) c = add(c, scale(Colour{0.80, 0.85, 1.0}, (h - 0.9975) / 0.0025 * 1.6 * smoothstep(0.02, 0.25, d.y)));
            }
            image.at<cv::Vec3b>(j, i) = {uint8_t(std::lround(255 * std::clamp(linearToSrgb(c.b), 0.0, 1.0))), uint8_t(std::lround(255 * std::clamp(linearToSrgb(c.g), 0.0, 1.0))),
                                         uint8_t(std::lround(255 * std::clamp(linearToSrgb(c.r), 0.0, 1.0)))};
            mask.at<uint8_t>(j, i) = uint8_t(std::lround(255 * smoothstep(0.01, 0.05, d.y) * (1 - smoothstep(0.78, 0.90, mu))));
        }
    if (!cv::imwrite(colourPath.string(), image) || !cv::imwrite(maskPath.string(), mask)) throw std::runtime_error("cannot write the sky");
}

// ---- The pack ----------------------------------------------------------------------------------------
std::string manifestJson(const Options& o, const madoverse::EyeBox& volume, const std::vector<std::string>& meshNodes, const std::string& audioAssets) {
    std::ostringstream m;
    m << std::setprecision(10) << "{\n\"schema_version\":4,\"id\":" << madoverse::jsonQuote(o.id) << ",\"version\":" << o.version << ",\"title\":" << madoverse::jsonQuote(o.title)
      << ",\n\"representation\":\"world_scene\",\"depth_level\":\"D3\",\"origin\":\"authored\",\"world_units\":\"meters\",\n"
      << "\"experience\":{\"mode\":\"stereo\",\"game_file\":\"trick.json\"},\n"
      << "\"turn_with_lid\":false,\"T_W_S\":[[1,0,0,0],[0,1,0,0],[0,0,1,0],[0,0,0,1]],\n"
      << "\"supported_eye_volume\":{\"min_m\":" << vec(volume.min) << ",\"max_m\":" << vec(volume.max) << "},\n"
      << "\"assets\":[{\"id\":\"sky\",\"kind\":\"image\",\"path\":\"media/sky.png\",\"projection\":\"equirectangular_360x180\",\"transfer\":\"srgb\"}" << audioAssets << "],\n"
      << "\"nodes\":[\n {\"id\":\"sky\",\"geometry\":\"infinite_direction_background\",\"asset_id\":\"sky\"}";
    for (const auto& n : meshNodes) m << ",\n {\"id\":" << madoverse::jsonQuote(n) << ",\"geometry\":\"mesh\",\"mesh\":\"meshes/" << n << ".glb\"}";
    m << "\n],\n\"motion_file\":\"motion.json\",\"sound_file\":\"sound.json\",\n"
         "\"quality\":{\"coverage_ratio\":1.0,\"scale_source\":\"authored\",\"approximations\":[\"baked_lighting\"]},\n"
         "\"provenance_file\":\"provenance.json\"\n}\n";
    return m.str();
}

void publish(const fs::path& staging, const fs::path& out) {
    fs::remove_all(out);
    fs::create_directories(out.parent_path());
    fs::rename(staging, out);
}

int run(Options o) {
    const std::vector<Stage> stages = stageTable();
    const auto chosen = std::find_if(stages.begin(), stages.end(), [&](const Stage& s) { return s.name == o.stage; });
    if (chosen == stages.end()) throw std::runtime_error("unknown stage " + o.stage + " (" + stageNames() + ")");
    const Stage& stage = *chosen;
    if (o.figures.empty()) o.figures = stage.figures;
    if (o.id.empty()) o.id = stage.id;
    if (o.title.empty()) o.title = stage.title;
    const madoverse::Screens screens = madoverse::loadScreens(o.screensPath);
    if (!screens.hasObservationVolume) throw std::runtime_error("the screens need observation_volume_m (where the phone can be held)");
    const Box box = boxOf(screens);
    const std::vector<ShapeDef> table = shapeTable();
    std::vector<ShapeDef> shapes;
    for (const auto& name : o.figures) {
        const auto found = std::find_if(table.begin(), table.end(), [&](const ShapeDef& s) { return s.name == name; });
        if (found == table.end()) throw std::runtime_error("unknown figure " + name + " (" + shapeNames() + ")");
        shapes.push_back(*found);
    }
    // The hidden figure (2026-10-26): it waits for every other figure, its rocks come out at the last clear.
    // The stage's hidden figure gives way when --figures already has it; one named with --hidden does not.
    const size_t regular = shapes.size();
    const bool taken = std::find(o.figures.begin(), o.figures.end(), stage.hidden) != o.figures.end();
    const std::string hidden = !o.hidden.empty() ? o.hidden : taken ? "none" : stage.hidden;
    if (hidden != "none") {
        const auto found = std::find_if(table.begin(), table.end(), [&](const ShapeDef& s) { return s.name == hidden; });
        if (found == table.end()) throw std::runtime_error("unknown hidden figure " + hidden + " (" + shapeNames() + ", none)");
        if (std::find(o.figures.begin(), o.figures.end(), hidden) != o.figures.end()) throw std::runtime_error("the hidden figure " + hidden + " is also in --figures");
        shapes.push_back(*found);
    }
    const Light light = stage.light;

    // The island and its figures, one per required surface in turn. A figure placed first can take the
    // only room a later one had: when one cannot be placed, all of them are placed again in another
    // order; when no order works around this island, the island is laid out again from the seed and the
    // attempt (still deterministic; provenance.json records the attempt).
    std::string log, why;
    Rng rng(o.seed);
    uint32_t seed32 = 0;
    int attempt = 0;
    std::unique_ptr<Island> islandPtr;
    std::unique_ptr<IslandParts> partsPtr;
    std::vector<std::pair<Vec3, double>> islandSpheres;
    std::vector<PlacedFigure> figures;
    for (; attempt < 8 && figures.empty(); ++attempt) {
        const uint64_t sub = attempt == 0 ? o.seed : o.seed * 1000003ull + uint64_t(attempt);
        rng = Rng(sub);
        seed32 = uint32_t(sub * 2654435761ull);
        if (attempt) log += "  (attempt " + std::to_string(attempt) + ": the island laid out again)\n";
        auto island = std::make_unique<Island>(planIsland(box, rng, seed32));
        auto parts = std::make_unique<IslandParts>();
        buildRock(*island, stage, parts->rock);
        buildLife(*island, stage, rng, *parts);
        buildRuins(*island, stage, rng, *parts);
        buildTower(*island, stage, *parts);
        buildWater(*island, stage, rng, *parts);
        buildLights(*island, stage, seed32, *parts);
        buildPondWater(*island, stage, *parts);
        buildBlossoms(*island, stage, seed32, *parts);
        if (regular < 3) parts->ruinsRestored = BakedMesh(); // no third figure to restore the ruins: they stay broken
        std::map<std::string, MeshData> islandGeometry;
        std::map<std::string, const MeshData*> islandNodes;
        std::vector<const BakedMesh*> all;
        for (const auto& [name, mesh] : islandMeshes(*parts)) {
            if (mesh->empty()) continue;
            islandGeometry[name] = mesh->geometry();
            islandNodes[name] = &islandGeometry[name];
            all.push_back(mesh);
        }
        islandSpheres = obstacleSpheres(all, 0.012);
        std::vector<size_t> order(shapes.size());
        for (size_t k = 0; k < order.size(); ++k) order[k] = k;
        do {
            std::vector<PlacedFigure> placed;
            std::vector<size_t> index;
            try {
                for (size_t k : order) {
                    Rng figureRng(sub * 7919ull + k * 104729ull + 17);
                    std::map<std::string, const MeshData*> seen = islandNodes;
                    std::vector<MeshData> earlier;
                    for (const auto& p : placed)
                        for (const auto& r : p.rocks) earlier.push_back(r.geometry());
                    size_t e = 0;
                    for (const auto& p : placed)
                        for (const auto& id : p.trick.pieces) seen[id] = &earlier[e++];
                    // Figure k through surface k; one beyond the surfaces (the hidden figure) through the first of them,
                    // in turn from k mod n, that has room (2026-10-26: 25 cm from the screens left none through A
                    // beside the first figure's viewpoint).
                    const size_t n = box.faces.size();
                    for (size_t tried = 0;; ++tried) {
                        try {
                            Rng tryRng = figureRng;
                            placed.push_back(placeFigure(screens, box, (k + tried) % n, shapes[k], o, stage, tryRng, islandSpheres, seen, placed, log));
                            break;
                        } catch (const std::exception&) {
                            if (k < n || tried + 1 >= n) throw;
                        }
                    }
                    index.push_back(k);
                }
            } catch (const std::exception& e) {
                why = e.what();
                log += "  (order";
                for (size_t k : order) log += " " + shapes[k].name;
                log += " failed)\n";
                continue;
            }
            figures.resize(shapes.size());
            for (size_t i = 0; i < index.size(); ++i) figures[index[i]] = placed[i];
            break;
        } while (std::next_permutation(order.begin(), order.end()));
        islandPtr = std::move(island);
        partsPtr = std::move(parts);
    }
    if (figures.empty()) throw std::runtime_error(why);
    --attempt; // the one that worked
    const Island& island = *islandPtr;
    IslandParts& parts = *partsPtr;
    std::map<std::string, MeshData> geometry;
    std::map<std::string, const MeshData*> nodes;
    for (const auto& [name, mesh] : islandMeshes(parts)) {
        if (mesh->empty()) continue;
        geometry[name] = mesh->geometry();
        nodes[name] = &geometry[name];
    }
    for (const auto& f : figures)
        for (size_t i = 0; i < f.rocks.size(); ++i) {
            geometry[f.trick.pieces[i]] = f.rocks[i].geometry();
            nodes[f.trick.pieces[i]] = &geometry[f.trick.pieces[i]];
        }
    // Floating islets that belong to no figure, outside every figure's view.
    BakedMesh decoys;
    {
        std::vector<std::pair<Vec3, double>> taken = islandSpheres;
        for (const auto& f : figures) taken.insert(taken.end(), f.bounds.begin(), f.bounds.end());
        int placed = 0;
        for (int attempt = 0; attempt < 4000 && placed < 7; ++attempt) {
            const double r = rng.range(0.010, 0.018) * box.size / 0.31;
            const Vec3 c{rng.range(box.lo.x, box.hi.x), rng.range(box.lo.y, box.hi.y), rng.range(box.lo.z, box.hi.z)};
            if (!box.inside(c, r * 1.6 + 0.01, false)) continue;
            bool clear = true;
            for (const auto& [s, sr] : taken) clear = clear && length(c - s) > sr + r * 1.5 + 0.01;
            for (const auto& f : figures) clear = clear && coneClear(f.frame.eye, f.frame.axis, radians(f.halfAngleDeg) * 1.15, {{c, r * 1.4}}, radians(1.5));
            if (!clear) continue;
            decoys.append(decoyRock(c, r, seed32 + 700 + uint32_t(attempt), stage));
            taken.push_back({c, r * 1.4});
            ++placed;
        }
    }
    if (!decoys.empty()) {
        geometry["floating_rocks"] = decoys.geometry();
        nodes["floating_rocks"] = &geometry["floating_rocks"];
    }

    // All the figures again, together (SPEC 6.10 (a)-(e)).
    madoverse::TrickGame game;
    game.clear = o.clear;
    game.stageNumber = o.stageNumber;
    game.stageCount = o.stageCount;
    game.stageNext = o.next;
    for (const auto& f : figures) game.figures.push_back(f.trick);
    // What each clear does (2026-10-26, "島が変わる"): its rocks glow and a chime rings; the first figure
    // fills the pond and starts the fall, the second makes flowers bloom (and lights the lanterns), the
    // third restores the ruins; the hidden figure comes out at the last of them and ends with every rock
    // glowing and a longer chime.
    auto has = [&](const std::string& node) { return nodes.count(node) > 0; };
    for (size_t k = 0; k < game.figures.size(); ++k) {
        madoverse::TrickFigure& f = game.figures[k];
        f.effectMotionIds = {f.id + "_glow"};
        f.effectSoundIds = {"chime"};
        if (k >= regular) {
            for (size_t j = 0; j < regular; ++j) f.after.push_back(game.figures[j].id);
            f.effectMotionIds.push_back("finale");
            f.effectSoundIds.push_back("fanfare");
            continue;
        }
        if (k == 0) f.effectReveal = {"island_water", "island_waterfall"};
        if (k == 1) {
            f.effectReveal = {"island_blossoms"};
            if (has("island_lights")) f.effectReveal.push_back("island_lights");
        }
        if (k == 2 && has("island_ruins_restored")) {
            f.effectReveal = {"island_ruins_restored"};
            if (has("island_ruins_broken")) f.effectConceal = {"island_ruins_broken"};
        }
    }
    const auto checks = madoverse::checkTrickGeometry(game, screens, nodes);
    bool pass = true;
    for (const auto& c : checks) pass = pass && c.pass();

    // Bake the light: shadows on the ground and the ruins, contact shade around trunks and footings.
    auto aoGround = [&](const Vec3& p) {
        const double lx = (p.x - island.centre.x) / island.R, lz = (p.z - island.centre.z) / island.R;
        double ao = 1;
        for (const auto& c : parts.contacts) ao *= 1 - 0.38 * smoothstep(c.radius * 2.4, c.radius * 0.9, std::hypot(lx - c.at.x, lz - c.at.y));
        return ao;
    };
    auto aoHeight = [&](const Vec3& p) {
        const double h = p.y - island.topY(p.x, p.z);
        return 0.62 + 0.38 * smoothstep(0.0, 0.08 * island.R, h);
    };
    const Shader groundShader = [&](const Triangle& t) {
        const Vec3 c = t.centre(), &n = t.normal;
        const bool shadowed = n.y > 0 && parts.shade.blocked(c + n * 0.0008, light.sun);
        return lightUp(light, n, t.albedo, shadowed ? 0.0 : 1.0, n.y > 0.2 ? aoGround(c) : 1.0);
    };
    const Shader ruinShader = [&](const Triangle& t) {
        const Vec3 c = t.centre(), &n = t.normal;
        const bool shadowed = parts.shade.blocked(c + n * 0.0008, light.sun);
        return lightUp(light, n, t.albedo, shadowed ? 0.25 : 1.0, aoHeight(c));
    };
    const Shader objectShader = [&](const Triangle& t) { return lightUp(light, t.normal, t.albedo, 1.0, aoHeight(t.centre())); };
    const Shader waterShader = [&](const Triangle& t) {
        // Water is lit from all around (and a little self-luminous foam): mostly the albedo.
        return mix(lightUp(light, t.normal, t.albedo, 0.7, 1.4), t.albedo, 0.55);
    };
    const Shader rockShader = [&](const Triangle& t) {
        const Vec3 c = t.centre(), &n = t.normal;
        Colour a = t.albedo;
        if (n.y > stage.pieceTopFrom && noise3(c * 260.0, seed32 + 900) > stage.pieceTopNoise) a = multiply(stage.pieceTop, scale(t.albedo, 1.0 / stage.pieceStone.r));
        return add(lightUp(light, n, a, 1.0, 1.0), stage.rockGlow);
    };

    std::vector<std::pair<std::string, MeshData>> baked;
    baked.push_back({"island_rock", parts.rock.bake(groundShader)});
    baked.push_back({"island_trees", parts.life.bake(objectShader)});
    baked.push_back({"island_ruins", parts.ruins.bake(ruinShader)});
    baked.push_back({"island_tower", parts.tower.bake(objectShader)});
    baked.push_back({"island_waterfall", parts.water.bake(waterShader)});
    if (!parts.lights.empty()) baked.push_back({"island_lights", parts.lights.bake([](const Triangle& t) { return t.albedo; })}); // they shine
    if (!parts.pond.empty()) baked.push_back({"island_water", parts.pond.bake(waterShader)});
    if (!parts.blossoms.empty()) baked.push_back({"island_blossoms", parts.blossoms.bake(objectShader)});
    if (!parts.ruinsBroken.empty()) baked.push_back({"island_ruins_broken", parts.ruinsBroken.bake(ruinShader)});
    if (!parts.ruinsRestored.empty()) baked.push_back({"island_ruins_restored", parts.ruinsRestored.bake(ruinShader)});
    if (!decoys.empty()) baked.push_back({"floating_rocks", decoys.bake(rockShader)});
    for (const auto& f : figures)
        for (size_t i = 0; i < f.rocks.size(); ++i) baked.push_back({f.trick.pieces[i], f.rocks[i].bake(rockShader)});
    size_t triangles = 0;
    std::vector<std::string> meshNodes;
    for (const auto& [name, mesh] : baked) {
        triangles += mesh.indices.size() / 3;
        meshNodes.push_back(name);
    }
    if (triangles > 150000) throw std::runtime_error("too many triangles: " + std::to_string(triangles) + " (at most 150000 for three screens on a Mac)");

    // Write the pack: staging, then rename (SPEC 7.2).
    const fs::path out = fs::absolute(o.output.empty() ? fs::path(o.library) / o.id / std::to_string(o.version) : fs::path(o.output));
    // A library keeps every version (the Window shows the newest): a new one goes beside them, never over one.
    if (o.output.empty() && fs::exists(out))
        throw std::runtime_error("version " + std::to_string(o.version) + " of " + o.id + " is already in the library " + o.library +
                                 " (--version " + std::to_string(o.version + 1) + " adds a new one)");
    const fs::path staging = out.parent_path() / (out.filename().string() + ".staging");
    fs::remove_all(staging);
    fs::create_directories(staging / "meshes");
    fs::create_directories(staging / "media");
    for (const auto& [name, mesh] : baked) madoverse::writeGlb((staging / "meshes" / (name + ".glb")).string(), mesh, {0, 0, 0});
    writeSky(staging / "media" / "sky.png", staging / "media" / "sky_mask.png", 2048, stage, seed32);
    {
        // Motion (SPEC 6.7): the clouds drift; the stage's birds, snow or fireflies; the light changes
        // slowly; a clear's rocks glow (cued); the lanterns breathe; the finale lights every rock.
        std::ostringstream m;
        m << std::setprecision(6) << "{\"schema_version\":1,\"wind\":{\"direction_deg\":60,\"speed\":0.25,\"gust_strength\":0.15,\"seed\":" << (o.seed % 1000000000000000ull)
          << "},\n\"effects\":[\n {\"id\":\"clouds\",\"type\":\"sky_drift\",\"node\":\"sky\",\"mask\":\"media/sky_mask.png\",\"speed_deg_per_min\":1.0}";
        if (!stage.particles.empty()) {
            m << ",\n {\"id\":\"life\",\"type\":\"particles\",\"kind\":" << madoverse::jsonQuote(stage.particles) << ",\"count\":" << stage.particleCount
              << ",\"depth_m\":[" << stage.particleDepth[0] << ',' << stage.particleDepth[1] << ']';
            if (stage.particles == "birds") m << ",\"path\":" << madoverse::jsonQuote(stage.particlePath);
            m << '}';
        }
        m << ",\n {\"id\":\"daylight\",\"type\":\"light_drift\",\"period_min\":" << stage.lightDriftMin << ",\"amplitude\":" << stage.lightDriftAmplitude << '}';
        if (has("island_lights"))
            m << ",\n {\"id\":\"lamps\",\"type\":\"glow\",\"nodes\":[\"island_lights\"],\"colour\":[1,0.8,0.5],\"strength\":0.25,\"pulse_hz\":0.6}";
        auto idList = [](const std::vector<std::string>& v) {
            std::string out;
            for (const auto& x : v) out += (out.empty() ? "" : ",") + madoverse::jsonQuote(x);
            return "[" + out + "]";
        };
        std::vector<std::string> everyRock;
        for (const auto& f : game.figures) {
            m << ",\n {\"id\":" << madoverse::jsonQuote(f.id + "_glow") << ",\"type\":\"glow\",\"nodes\":" << idList(f.pieces)
              << ",\"colour\":[1,0.85,0.45],\"strength\":0.7,\"pulse_hz\":1.5,\"cue\":{\"duration_s\":3,\"fade_in_s\":0.15,\"fade_out_s\":1.5}}";
            for (const auto& p : f.pieces)
                if (everyRock.size() < 63) everyRock.push_back(p);
        }
        if (has("floating_rocks")) everyRock.push_back("floating_rocks");
        if (game.figures.size() > regular)
            m << ",\n {\"id\":\"finale\",\"type\":\"glow\",\"nodes\":" << idList(everyRock)
              << ",\"colour\":[1,0.9,0.6],\"strength\":0.8,\"pulse_hz\":1.0,\"cue\":{\"duration_s\":10,\"fade_in_s\":0.5,\"fade_out_s\":4}}";
        m << "\n]}\n";
        std::ofstream(staging / "motion.json") << m.str();
    }
    // Sound (SPEC 6.8): the stage's beds and calls and the clears' chimes, from the synthesized starter
    // library (CC0; --sounds names one already written, or it is synthesized here), copied into the pack.
    std::string audioAssets, soundProvenance;
    {
        fs::path library = o.sounds;
        const fs::path work = out.parent_path() / (out.filename().string() + ".sounds");
        if (library.empty()) {
            fs::remove_all(work);
            library = work;
            madoverse::writeSynthesizedLibrary(library.string());
        }
        const madoverse::SoundLibrary sounds = madoverse::loadSoundLibrary(library.string());
        std::set<std::string> used;
        auto use = [&](const std::string& id) {
            const auto e = std::find_if(sounds.entries.begin(), sounds.entries.end(), [&](const madoverse::SoundLibraryEntry& x) { return x.id == id; });
            if (e == sounds.entries.end()) throw std::runtime_error("the sound library " + library.string() + " has no " + id);
            if (!used.insert(id).second) return;
            fs::create_directories(staging / "media" / "sounds");
            const std::string file = "media/sounds/" + id + fs::path(e->file).extension().string();
            fs::copy_file(sounds.path(*e), staging / file, fs::copy_options::overwrite_existing);
            audioAssets += ",\n {\"id\":" + madoverse::jsonQuote(id) + ",\"kind\":\"audio\",\"path\":" + madoverse::jsonQuote(file) + "}";
            // A recording added to the library (library.json) keeps its own origin and source.
            const bool recorded = e->origin == "recorded";
            soundProvenance += std::string(",{\"origin\":") + (recorded ? "\"recorded\",\"source\":" + madoverse::jsonQuote(e->source)
                                                                      : std::string("\"authored\",\"tool\":\"madoverse-make-sounds\"")) +
                               ",\"asset\":" + madoverse::jsonQuote(id) + ",\"license\":" + madoverse::jsonQuote(e->license) + ",\"author\":" +
                               madoverse::jsonQuote(e->author) + ",\"sha256\":" + madoverse::jsonQuote(e->sha256) + "}";
        };
        std::ostringstream snd;
        snd << std::setprecision(6) << "{\"schema_version\":1,\"seed\":" << (o.seed % 1000000000000000ull) << ",\n\"beds\":[";
        for (size_t k = 0; k < stage.beds.size(); ++k) {
            use(stage.beds[k].first);
            snd << (k ? "," : "") << "\n {\"id\":" << madoverse::jsonQuote(stage.beds[k].first + "_bed") << ",\"asset_id\":" << madoverse::jsonQuote(stage.beds[k].first)
                << ",\"gain_db\":" << stage.beds[k].second << ",\"wind_gain_db\":3}";
        }
        snd << "],\n\"point_sources\":[";
        if (!stage.calls.empty()) {
            for (const auto& c : stage.calls) use(c);
            std::string list;
            for (const auto& c : stage.calls) list += (list.empty() ? "" : ",") + madoverse::jsonQuote(c);
            snd << "\n {\"id\":\"calls\",\"asset_ids\":[" << list << "],\"azimuth_deg\":-35,\"elevation_deg\":20,\"distance_m\":8,\"gain_db\":" << stage.callsGain
                << ",\"interval_s\":[7,20]}";
        }
        use("bell_1");
        snd << "],\n\"cues\":[\n {\"id\":\"chime\",\"asset_ids\":[\"bell_1\"],\"gain_db\":-10},\n {\"id\":\"fanfare\",\"asset_ids\":[\"bell_1\"],\"gain_db\":-6,\"delay_s\":0.5}\n]}\n";
        std::ofstream(staging / "sound.json") << snd.str();
        if (o.sounds.empty()) fs::remove_all(work);
    }
    std::ostringstream figuresList;
    for (size_t k = 0; k < figures.size(); ++k) figuresList << (k ? "," : "") << madoverse::jsonQuote(figures[k].shape);
    std::ofstream(staging / "provenance.json") << "{\"schema_version\":1,\"origin\":\"authored\",\"sources\":[{\"origin\":\"authored\",\"tool\":\"madoverse-make-island\",\"stage\":"
                                               << madoverse::jsonQuote(stage.name) << ",\"seed\":" << o.seed << ",\"figures\":[" << figuresList.str() << "],\"tolerance_deg\":" << o.toleranceDeg
                                               << ",\"attempt\":" << attempt << ",\"license\":\"CC0-1.0\",\"note\":\"procedural; no game assets or downloaded images (the sounds are listed below)\"}"
                                               << soundProvenance << "]}\n";
    const std::string trickText = madoverse::trickJson(game);
    madoverse::parseTrickJson(trickText); // refuse to publish what the parser would refuse
    std::ofstream(staging / "trick.json") << trickText;
    std::ofstream(staging / "manifest.json") << manifestJson(o, screens.observationVolume, meshNodes, audioAssets);
    // Read it back as the Window does and refuse to publish a pack that fails the static checks.
    const madoverse::PackCheck content = madoverse::checkPackContent(madoverse::loadPackManifest(staging.string()), &screens);
    if (!content.ok()) {
        std::string why;
        for (const auto& issue : content.issues) why += " " + issue.where + ": " + issue.message + ";";
        throw std::runtime_error("the pack fails its static checks:" + why);
    }
    publish(staging, out);

    // The report: where the figures are and how they did.
    std::ostringstream r;
    r << std::boolalpha << std::setprecision(6) << "{\"pack\":" << madoverse::jsonQuote(out.string())
      << ",\"stage\":" << madoverse::jsonQuote(stage.name) << ",\"seed\":" << o.seed << ",\"attempt\":" << attempt << ",\"triangles\":" << triangles << ",\"mesh_nodes\":" << meshNodes.size() << ",\"island_centre\":" << vec(island.centre)
      << ",\"island_radius_m\":" << island.R << ",\"sun_direction\":" << vec(light.sun) << ",\"box\":{\"min_m\":" << vec(box.lo) << ",\"max_m\":" << vec(box.hi) << "}"
      << ",\"overview_eye\":" << vec(screens.observationVolume.min + (screens.observationVolume.max - screens.observationVolume.min) * 0.72) << ",\"figures\":[";
    for (size_t k = 0; k < figures.size(); ++k) {
        const PlacedFigure& f = figures[k];
        const auto& c = checks[k];
        r << (k ? "," : "") << "{\"id\":" << madoverse::jsonQuote(f.trick.id) << ",\"title\":" << madoverse::jsonQuote(f.trick.title) << ",\"surface\":" << madoverse::jsonQuote(c.surface)
          << ",\"eye\":" << vec(f.trick.eye()) << ",\"centre\":" << vec(f.trick.centre) << ",\"view_direction\":" << vec(f.trick.viewDirection) << ",\"up\":" << vec(f.trick.up)
          << ",\"distance_m\":[" << f.trick.distanceMin << ',' << f.trick.distanceMax << "],\"tolerance_deg\":" << f.trick.toleranceDeg << ",\"half_angle_deg\":" << f.halfAngleDeg
          << ",\"depth_near_m\":" << f.zNear << ",\"depth_far_m\":" << f.zFar << ",\"pieces\":" << f.trick.pieces.size() << ",\"checks\":{\"a_pieces_exist\":" << c.piecesExist
          << ",\"b_visible\":" << c.visible << ",\"c_reachable\":" << c.reachable << ",\"d_scattered_off\":" << c.scatteredOff << ",\"e_apart\":" << c.apart
          << ",\"holds_inside\":" << c.holdsInside << ",\"framable\":" << c.framable << "},\"screen_margin_m\":" << c.screenMarginM << ",\"off_overlaps\":[";
        for (size_t i = 0; i < c.offOverlaps.size(); ++i) r << (i ? "," : "") << c.offOverlaps[i];
        r << "],\"inside_overlap\":" << c.insideOverlap << ",\"edge_overlap\":" << c.edgeOverlap << ",\"bounding_radius_m\":" << c.boundingRadiusM << ",\"size_ratio\":[" << c.sizeRatioNear << ',' << c.sizeRatioFar
          << "],\"problems\":[";
        for (size_t i = 0; i < c.problems.size(); ++i) r << (i ? "," : "") << madoverse::jsonQuote(c.problems[i]);
        r << "]}";
    }
    r << "],\"search_log\":" << madoverse::jsonQuote(log) << ",\"pass\":" << (pass ? "true" : "false") << "}";
    std::cout << r.str() << "\n";
    if (!o.report.empty()) {
        fs::create_directories(fs::absolute(o.report).parent_path());
        std::ofstream(o.report) << r.str() << "\n";
    }
    return pass ? 0 : 3;
}

const char* kUsage =
    "usage: madoverse-make-island --screens SCREENS (--output DIR | --library DIR) [--report FILE] [--seed N]\n"
    "                             [--stage sky|sunset|snow|desert|night] [--figures drop,star,key] [--tolerance-deg 4] [--id ID] [--title TITLE]\n"
    "                             [--hidden FIGURE|none] [--sounds LIBRARY] [--clear shoot|hold] [--version N] [--min-screen-distance 0.25]\n"
    "                             [--stage-number N/M [--next PACK_ID]]\n"
    "  --stage-number, --next: this island is stage N of M; once every figure is found the Window goes on to the pack\n"
    "           PACK_ID of its library (none for the last stage, N = M)\n"
    "  --version: the pack's version (default 1); with --library it goes to DIR/<id>/<N>, and an existing version is refused\n"
    "  --clear: shoot (default, 2026-10-26): a figure is found by shooting the light arrow from the phone while it\n"
    "           forms in the sight; hold: by keeping it there for hold_s (phone apps before the light arrow)\n"
    "  --hidden: the figure that comes out once every other one is found (the stage's: sky heart, sunset sun,\n"
    "            snow star, desert key, night crescent; none when --figures has it)\n"
    "  --sounds: the sound library to copy the stage's sounds from (synthesized by madoverse-make-sounds when absent)\n"
    "  --min-screen-distance: the nearest viewpoint at least this far in front of its screen (m; the phone keeps its pose)\n"
    "  stages: sky (the first island; figures drop, star, key), sunset (house, cat, flower), snow (fish, crown, arrow),\n"
    "          desert (sun, bolt, crown), night (fish, cat, flower); --figures replaces the stage's\n"
    "  figures: drop, star, key, heart, crescent, fish, cat, crown, bolt, arrow, house, flower, sun\n"
    "           (figure k through required surface k; the ones beyond them through the first with room from k mod n)\n"
    "  exit 0: written and every figure passes SPEC 6.10 (a)-(e); 3: written but a check failed; 1: error\n";

} // namespace

int main(int argc, char** argv) {
    Options o;
    try {
        for (int i = 1; i < argc; ++i) {
            const std::string key = argv[i];
            if (key == "--help" || key == "-h") {
                std::cout << kUsage;
                return 0;
            }
            if (i + 1 >= argc) throw std::runtime_error("missing value for " + key);
            const std::string value = argv[++i];
            if (key == "--screens") o.screensPath = value;
            else if (key == "--output") o.output = value;
            else if (key == "--library") o.library = value;
            else if (key == "--report") o.report = value;
            else if (key == "--stage") o.stage = value;
            else if (key == "--hidden") o.hidden = value;
            else if (key == "--sounds") o.sounds = value;
            else if (key == "--version") {
                size_t used = 0;
                o.version = std::stoull(value, &used);
                if (used != value.size() || o.version < 1) throw std::runtime_error("--version takes a positive integer");
            } else if (key == "--clear") {
                if (value != "shoot" && value != "hold") throw std::runtime_error("--clear takes shoot or hold");
                o.clear = value;
            } else if (key == "--stage-number") {
                char slash = 0;
                std::istringstream in(value);
                if (!(in >> o.stageNumber >> slash >> o.stageCount) || slash != '/' || !in.eof() || o.stageNumber < 1 || o.stageNumber > o.stageCount ||
                    o.stageCount > 99)
                    throw std::runtime_error("--stage-number takes N/M with 1 <= N <= M <= 99");
            } else if (key == "--next") o.next = value;
            else if (key == "--seed") {
                size_t used = 0;
                o.seed = std::stoull(value, &used);
                if (used != value.size()) throw std::runtime_error("--seed takes an integer");
            } else if (key == "--figures") {
                o.figures.clear();
                std::stringstream list(value);
                for (std::string name; std::getline(list, name, ',');)
                    if (!name.empty()) o.figures.push_back(name);
            } else if (key == "--tolerance-deg") o.toleranceDeg = std::stod(value);
            else if (key == "--min-screen-distance") o.minScreenDistanceM = std::stod(value);
            else if (key == "--id") o.id = value;
            else if (key == "--title") o.title = value;
            else throw std::runtime_error("unknown option " + key);
        }
        if (o.screensPath.empty() || o.output.empty() == o.library.empty()) throw std::runtime_error(kUsage);
        if (o.figures.size() > 6) throw std::runtime_error("--figures takes 1 to 6 names");
        if (!(o.toleranceDeg >= 2 && o.toleranceDeg <= 10)) throw std::runtime_error("--tolerance-deg must be 2..10");
        if (!(o.minScreenDistanceM >= 0.12 && o.minScreenDistanceM <= 0.8)) throw std::runtime_error("--min-screen-distance must be 0.12..0.8 (m)");
        if (!o.next.empty() && (o.stageNumber == 0 || o.stageNumber == o.stageCount))
            throw std::runtime_error("--next needs --stage-number N/M with N < M (the last stage has no next)");
        return run(o);
    } catch (const std::exception& e) {
        std::cerr << "madoverse-make-island: " << e.what() << "\n";
        return 1;
    }
}
