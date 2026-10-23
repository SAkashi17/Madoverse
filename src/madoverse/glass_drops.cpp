#include "madoverse/glass_drops.hpp"

#include <algorithm>
#include <cmath>

namespace madoverse {
namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr double kSlotS = 0.5;         // drops are born in 0.5 s slots
constexpr double kLookBackS = 120;     // the oldest slot that can still have drops on the glass
constexpr double kMeanLifeS = 45;      // resting drops stay 25 .. 65 s
constexpr double kMaxRestS = 65;
constexpr double kDensityPerCm2 = 0.8; // drops on the glass in steady rain at strength 1 (before max_drops)
constexpr double kImpactS = 0.15, kDryS = 2.0;
constexpr int kMaxTrail = 30;          // drops a running drop leaves behind

// SplitMix64, as in motion.cpp: the same inputs give the same drops on every platform.
uint64_t mix64(uint64_t x) {
    x += 0x9e3779b97f4a7c15ull;
    x = (x ^ (x >> 30)) * 0xbf58476d1ce4e5b9ull;
    x = (x ^ (x >> 27)) * 0x94d049bb133111ebull;
    return x ^ (x >> 31);
}
double unit(uint64_t h) { return double(h >> 11) * (1.0 / 9007199254740992.0); }
uint64_t hashText(const std::string& s) {
    uint64_t h = 1469598103934665603ull;
    for (unsigned char c : s) h = (h ^ c) * 1099511628211ull;
    return h;
}

// A drop as born: everything about it from (seed, surface, slot, index).
struct Seed {
    double born = 0, x = 0, y = 0, diameter = 0, life = 0;
    bool runs = false;
    // a running drop: when it starts, its acceleration and top speed (mm/s), and its sideways wander
    double hold = 0, accel = 0, vmax = 0, wanderMm = 0, wanderWaveMm = 1, wanderPhase = 0, trailStepMm = 4;
    uint64_t base = 0;
};

// How far a running drop has gone after tau seconds of running (accelerating, then steady), and back.
double runDistance(const Seed& d, double tau) {
    if (tau <= 0) return 0;
    const double t1 = d.vmax / d.accel;
    return tau < t1 ? 0.5 * d.accel * tau * tau : 0.5 * d.vmax * t1 + d.vmax * (tau - t1);
}
double runTime(const Seed& d, double s) {
    const double t1 = d.vmax / d.accel, s1 = 0.5 * d.vmax * t1;
    return s < s1 ? std::sqrt(2 * s / d.accel) : t1 + (s - s1) / d.vmax;
}
double wander(const Seed& d, double s) {
    return d.wanderMm * (std::sin(2 * kPi * s / d.wanderWaveMm + d.wanderPhase) - std::sin(d.wanderPhase));
}

} // namespace

GlassSurface glassSurfaceOf(const portal::Surface& s) {
    GlassSurface g;
    const Vec3 right = s.b - s.a, up = s.c - s.a;
    g.widthMm = portal::length(right) * 1000;
    g.heightMm = portal::length(up) * 1000;
    const Vec3 down{0, -1, 0};
    g.gravity = {portal::dot(down, portal::normalized(right)), portal::dot(down, portal::normalized(up))};
    g.key = mix64(hashText(s.id));
    return g;
}

std::array<double, 2> glassDropRefraction(double rx, double ry) {
    // The cap's normal at radius r tilts by asin(r sin 60deg); straight view I = (0, 0, -1) into water
    // (n 1.33), then out through the flat glass into air: the sideways part grows by 1.33.
    const double eta = 1 / 1.33, sinEdge = std::sin(kPi / 3);
    const double nx = rx * sinEdge, ny = ry * sinEdge, nz = std::sqrt(std::max(0.0, 1 - nx * nx - ny * ny));
    const double cosi = nz; // -dot(N, I)
    const double k = 1 - eta * eta * (1 - cosi * cosi);
    const double c = eta * cosi - std::sqrt(k);
    const double tx = c * nx * 1.33, ty = c * ny * 1.33; // eta I + c N, its sideways part, times 1.33 in air
    const double tz = std::sqrt(std::max(1e-6, 1 - tx * tx - ty * ty));
    return {tx / tz, ty / tz};
}

GlassDropsFrame evaluateGlassDrops(const MotionEffect& g, const MotionWind& wind, int64_t timeNs, const GlassSurface& surface, double userScale) {
    GlassDropsFrame f;
    const double t = double(timeNs) * 1e-9;
    f.strength = rainStrength(g, wind, t, userScale);
    if (surface.widthMm <= 0 || surface.heightMm <= 0 || g.maxDrops <= 0) return f;
    const double slope = std::hypot(surface.gravity[0], surface.gravity[1]);
    std::array<double, 2> down = slope > 1e-6 ? std::array<double, 2>{surface.gravity[0] / slope, surface.gravity[1] / slope} : std::array<double, 2>{0, -1};
    const std::array<double, 2> across{-down[1], down[0]};
    const bool runs = g.flow && slope > 0.25; // a nearly level glass holds its drops (SPEC 12.8)
    const uint64_t seed = mix64(mix64(wind.seed) ^ hashText(g.id) ^ surface.key);
    const double dMin = g.sizeMm[0], dMax = g.sizeMm[1];

    // Every drop born in the look-back window (resting drops: their longest life). A slot spawns as many
    // as keep 0.8 drops a cm^2 on the glass in steady rain at strength 1, but never more than 1.5 x
    // max_drops (beyond max_drops the smallest are left out and counted).
    const double areaCm2 = surface.widthMm * surface.heightMm / 100;
    std::vector<Seed> seeds;
    const int64_t lastSlot = int64_t(std::floor(t / kSlotS));
    const int64_t firstSlot = std::max<int64_t>(0, lastSlot - int64_t(kLookBackS / kSlotS));
    for (int64_t k = firstSlot; k <= lastSlot; ++k) {
        const uint64_t slotBase = mix64(seed ^ mix64(uint64_t(k) * 0x9e3779b97f4a7c15ull + 1));
        const double strength = rainStrength(g, wind, (double(k) + 0.5) * kSlotS, userScale);
        const double steady = std::min(kDensityPerCm2 * areaCm2 * strength, 1.5 * g.maxDrops);
        const double expected = steady / kMeanLifeS * kSlotS;
        const int count = int(std::floor(expected + unit(mix64(slotBase ^ 0x51))));
        for (int j = 0; j < count; ++j) {
            Seed d;
            d.base = mix64(slotBase ^ (uint64_t(j + 1) << 20));
            auto h = [&](int m) { return unit(mix64(d.base ^ uint64_t(m))); };
            d.born = (double(k) + h(1)) * kSlotS;
            if (d.born > t) continue;
            d.x = h(2) * surface.widthMm;
            d.y = h(3) * surface.heightMm;
            const double size = std::pow(h(4), 1.8); // mostly small, a few large
            d.diameter = dMin + (dMax - dMin) * size;
            d.life = 25 + 40 * h(5);
            d.runs = runs && size > 0.7 && h(6) < 0.6;
            if (!d.runs && t - d.born >= kMaxRestS) continue; // dried already
            if (d.runs) {
                d.hold = 0.5 + 6 * h(7);
                d.accel = (6 + 14 * h(8)) * slope;
                d.vmax = (8 + 27 * h(9)) * slope;
                d.wanderMm = (0.3 + 1.2 * h(10)) * d.diameter / std::max(dMax, 1e-6);
                d.wanderWaveMm = 6 + 14 * h(11);
                d.wanderPhase = 2 * kPi * h(12);
                d.trailStepMm = 2.5 + 3 * h(13);
            }
            seeds.push_back(d);
        }
    }

    // A running drop's place after s mm of running.
    auto along = [&](const Seed& d, double s) {
        const double w = wander(d, s);
        return std::array<double, 2>{d.x + down[0] * s + across[0] * w, d.y + down[1] * s + across[1] * w};
    };
    // How far a running drop can go before it leaves the glass (its centre past the edge by its size).
    auto exitDistance = [&](const Seed& d) {
        const double r = d.diameter;
        double s = 1e9;
        for (int axis = 0; axis < 2; ++axis) {
            const double p = axis ? d.y : d.x, lim = axis ? surface.heightMm : surface.widthMm, v = down[size_t(axis)];
            if (v > 1e-9) s = std::min(s, (lim + r - p) / v);
            if (v < -1e-9) s = std::min(s, (-r - p) / v);
        }
        return s + 3 * d.wanderMm; // the wander may carry it a little further
    };

    struct Runner {
        size_t seed;
        double s = 0, sEnd = 0, startS = 0; // run so far, run when it leaves, time it starts running
        double area = 0;                    // mm^2 of water: its own and what it took in
    };
    std::vector<Runner> runners;
    for (size_t i = 0; i < seeds.size(); ++i)
        if (seeds[i].runs) {
            Runner r{i};
            r.startS = seeds[i].born + seeds[i].hold;
            r.s = runDistance(seeds[i], t - r.startS);
            r.sEnd = exitDistance(seeds[i]);
            r.area = 0.25 * kPi * seeds[i].diameter * seeds[i].diameter;
            runners.push_back(r);
        }

    std::vector<GlassDrop> drops;
    auto fadeOf = [&](double age, double life) {
        const double in = std::clamp(age / kImpactS, 0.0, 1.0), out = std::clamp((life - age) / kDryS, 0.0, 1.0);
        return std::make_pair(in, out);
    };
    // Resting drops (and running drops still waiting): gone when their life ends or a runner took them in.
    for (size_t i = 0; i < seeds.size(); ++i) {
        const Seed& d = seeds[i];
        if (d.runs) continue;
        const double age = t - d.born;
        if (age < 0 || age >= d.life) continue;
        const double r = 0.5 * d.diameter;
        bool taken = false;
        for (Runner& run : runners) {
            const Seed& q = seeds[run.seed];
            if (q.born >= d.born + d.life) continue;
            const double rx = d.x - q.x, ry = d.y - q.y;
            const double s = rx * down[0] + ry * down[1];
            if (s <= 0 || s > run.sEnd) continue;
            const double off = rx * across[0] + ry * across[1] - wander(q, s);
            if (std::abs(off) > 0.5 * q.diameter + r) continue;
            const double passed = run.startS + runTime(q, s);
            if (passed < d.born || passed > t) continue; // not yet there, or it went by before this drop fell
            if (passed >= d.born + d.life) continue;     // this drop dried first
            run.area += kPi * r * r;
            taken = true;
            break;
        }
        if (taken) continue;
        const auto [in, out] = fadeOf(age, d.life);
        GlassDrop o;
        o.xMm = d.x;
        o.yMm = d.y;
        o.radiusMm = r * (0.6 + 0.4 * in) * (0.7 + 0.3 * out) * (1 + 0.15 * std::min(1.0, age / 20));
        o.alpha = out;
        o.flow = down;
        o.id = d.base;
        drops.push_back(o);
    }
    // Running drops (still on the glass) and what they left behind.
    for (const Runner& run : runners) {
        const Seed& d = seeds[run.seed];
        const double age = t - d.born;
        if (age < 0 || run.s >= run.sEnd) continue;
        const double tau = t - run.startS;
        const double speed = tau <= 0 ? 0 : std::min(d.vmax, d.accel * tau);
        const auto p = along(d, run.s);
        GlassDrop o;
        o.xMm = p[0];
        o.yMm = p[1];
        o.radiusMm = std::sqrt(run.area / kPi) * (0.6 + 0.4 * std::clamp(age / kImpactS, 0.0, 1.0));
        o.stretch = 1 + 0.6 * speed / std::max(d.vmax, 1e-6);
        o.radiusMm /= std::sqrt(o.stretch); // the same water, drawn out
        o.flow = down;
        o.kind = 1;
        o.id = d.base;
        // the wander's direction tilts the drop a little
        const double ds = 0.5, w0 = wander(d, run.s), w1 = wander(d, run.s + ds);
        const double tx = down[0] * ds + across[0] * (w1 - w0), ty = down[1] * ds + across[1] * (w1 - w0), tl = std::hypot(tx, ty);
        if (tl > 1e-9) o.flow = {tx / tl, ty / tl};
        drops.push_back(o);
        const int trails = std::min(kMaxTrail, int(run.s / d.trailStepMm));
        for (int j = 1; j <= trails; ++j) {
            auto h = [&](int m) { return unit(mix64(d.base ^ (uint64_t(j) << 32) ^ uint64_t(m))); };
            if (h(1) < 0.35) continue; // not every step leaves one
            const double s = j * d.trailStepMm;
            const double born = run.startS + runTime(d, s), life = 8 + 17 * h(2), tage = t - born;
            if (tage < 0 || tage >= life) continue;
            const auto q = along(d, s);
            const double jitter = (h(3) - 0.5) * 0.4 * d.diameter;
            GlassDrop m;
            m.xMm = q[0] + across[0] * jitter;
            m.yMm = q[1] + across[1] * jitter;
            m.radiusMm = 0.5 * d.diameter * (0.18 + 0.15 * h(4)) * (0.7 + 0.3 * fadeOf(tage, life).second);
            m.alpha = fadeOf(tage, life).second;
            m.flow = down;
            m.kind = 2;
            m.id = mix64(d.base ^ (uint64_t(j) << 40));
            drops.push_back(m);
        }
    }
    // Inside max_drops: running ones first, then resting, then the left-behind, each largest first.
    // The order is total (position breaks ties), so the same drops are kept every time.
    std::sort(drops.begin(), drops.end(), [](const GlassDrop& a, const GlassDrop& b) {
        const int pa = a.kind == 1 ? 0 : a.kind == 0 ? 1 : 2, pb = b.kind == 1 ? 0 : b.kind == 0 ? 1 : 2;
        if (pa != pb) return pa < pb;
        if (a.radiusMm != b.radiusMm) return a.radiusMm > b.radiusMm;
        if (a.xMm != b.xMm) return a.xMm < b.xMm;
        return a.yMm < b.yMm;
    });
    if (int(drops.size()) > g.maxDrops) {
        f.dropped = int(drops.size()) - g.maxDrops;
        drops.resize(size_t(g.maxDrops));
    }
    f.drops = std::move(drops);
    return f;
}

} // namespace madoverse
