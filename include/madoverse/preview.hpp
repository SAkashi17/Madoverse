#pragma once

// Offline rendering with the Window's own projection and renderer (SPEC F50, 6.3, 6.5):
// previews of a pack from given eyes (madoverse-window --render-preview), and the pack check
// with the P15 coverage pass (madoverse-window --validate-pack).
#include "madoverse/geometry.hpp"
#include "madoverse/motion.hpp"

#include <cstdint>
#include <map>
#include <string>
#include <utility>
#include <vector>

namespace madoverse {

struct OfflineOptions {
    std::string screensPath, runtimePath;
    std::string packDir;                 // a pack directory, or
    std::string libraryDir, scene;       // a library pack (id or id@version)
    std::string outputDir;
    std::vector<std::pair<std::string, Vec3>> eyes; // named eyes; empty: the point set below
    std::string points = "p7";           // p7 | p15 | sweep (nine eyes left to right through the centre); inside the
                                         // pack's supported eye volume and the screens' range
    int64_t timeNs = 0;                  // content time of the pictures
    std::vector<EffectCue> cues;         // cued effects started at these motion times (SPEC 6.7, 6.10; --cue)
    // Trick-art figures taken as cleared at these motion times (--cleared FIGURE[@TIME_NS]; no time: found
    // before): the island changes they reveal and conceal and the hidden figures they open (SPEC 6.10).
    std::map<std::string, int64_t> cleared;
    // Shots of the light arrow (--shot X,Y,Z@TIME_NS, 2026-10-26): from each picture's eye at this point (W),
    // shot at this motion time; a hit when the point is a figure's centre (within 1 cm), else a miss.
    std::vector<std::pair<Vec3, int64_t>> shots;
};

// Writes <output>/<point>/<surface>.png (top row first, sRGB as published before JPEG) and
// <output>/preview.json. Returns a process exit code (0 ok, 2 invalid pack, 4 output failed).
int renderPreview(const OfflineOptions& options);

// Static checks (checkPackContent) and the game's (checkTrickPack) plus, with screens, the coverage
// pass from P15 through every renderable surface: undefined pixels (holes), visible hard layer edges
// and back faces, and the geometry (a)-(e) of the trick-art figures.
// JSON report on stdout (and <output>/validation.json). Exit 0 pass, 2 fail.
int validatePack(const OfflineOptions& options);

} // namespace madoverse
