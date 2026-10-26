#pragma once

// The game of a stereo pack (SPEC 6.9, 6.10; M15): trick.json read from the pack and turned from S
// into W with the pack's T_W_S, every mesh and plane node in W, the figures' bounding radii for the
// judge, and the game part of the pack check (SPEC 6.5, 6.10): trick.json itself, its pieces among the
// pack's nodes, its effects in motion.json (glow effects with a cue) and sound.json (cues), and with
// the screens the geometry (a)-(e) of checkTrickGeometry. madoverse-window --validate-pack runs it.
#include "madoverse/pack.hpp"
#include "madoverse/trick.hpp"
#include "madoverse/trick_judge.hpp"

#include <map>
#include <string>
#include <vector>

namespace madoverse {

struct TrickPack {
    TrickGame game;                         // in W
    std::map<std::string, MeshData> meshes; // every mesh and plane node (a plane as two triangles), in W
    std::map<std::string, double> boundingRadii; // by figure id (trickBoundingRadii)
    std::map<std::string, Vec3> nodeCentres;     // every mesh node's bounding-box centre in W: the island changes scale about it
    std::map<std::string, const MeshData*> nodes() const;
};

// Centres in W, directions turned and normalised, distances scaled by T_W_S's uniform scale.
TrickGame trickGameToWorld(const TrickGame& game, const PackManifest& pack);
// Throws when the pack has no game file or a file cannot be read or parsed.
TrickPack loadTrickPack(const PackManifest& pack);

struct TrickPackCheck {
    bool hasGame = false;
    bool geometryChecked = false;           // with screens and readable files
    std::vector<PackIssue> issues;          // like checkPackContent's (errors fail the pack)
    std::vector<TrickFigureCheck> figures;  // (a)-(e) per figure when the geometry was checked
    bool ok() const;
};
TrickPackCheck checkTrickPack(const PackManifest& pack, const Screens* screens, const TrickCheckOptions& options = {});
// The light arrow of a shot (trick_judge.hpp TrickShot) in this pack: from the eye along the aim (W) with the
// phone's screen-up, at the hit figure (empty: a miss). It is first seen 1 cm behind the required screen
// the aim enters from its front (none: not visible), starting about 10 degrees below the aim; a hit ends 4 mm
// in front of the first mesh on the line from the eye to the figure's centre (or at the centre); a miss on
// the first mesh along the aim within 0.8 m behind the screen, or fades out there. Nodes the island changes
// have shrunk below half (nodeScales, trickNodeScales) are not met.
TrickShot planTrickShot(const TrickPack& pack, const Screens& screens, const Vec3& eyeW, const Vec3& aimW, const Vec3& upW,
                        const std::string& figureId, const std::map<std::string, double>& nodeScales = {});

// The "game" object of the --validate-pack report.
std::string trickPackCheckJson(const TrickPackCheck& check);

} // namespace madoverse
