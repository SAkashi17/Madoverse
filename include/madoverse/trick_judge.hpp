#pragma once

// The judge of the trick-art game (SPEC 6.10, F61; M15). Every render cycle of the stereo mode the
// Window hands it the phone camera the cycle was drawn for (the optical centre is the render eye,
// SPEC 10.7) with its orientation and intrinsics. The judge tests the conditions of every figure in
// play, (1) direction and distance, (2) roll, (3) aim, (4) framing and (5) tracking, and clears a
// figure once they have all held for hold_s. Its only state is when each figure's conditions began
// to hold and which figures are cleared, so the same cycles (a replay of the eye log) clear the same
// figures at the same times. The hint is a function of the cycle alone. No image recognition: the
// Window knows the island and the phone's pose. Everything is in W (trick_pack.hpp turns a pack's
// trick.json from S into W).
#include "madoverse/marker_pose.hpp"
#include "madoverse/motion.hpp"
#include "madoverse/trick.hpp"

#include <cstdint>
#include <limits>
#include <map>
#include <set>
#include <string>
#include <vector>

#include <opencv2/core.hpp>

namespace madoverse {

// What the judge sees of one render cycle.
struct TrickView {
    int64_t timeNs = 0;              // the cycle's monotonic time (RenderEye::renderNs, logged and replayed): hold_s runs on it
    int64_t motionTimeNs = 0;        // the cycle's motion time (ViewFamily::motionTimeNs): a clear's effects start at it
    bool tracking = false;           // the phone's pose is tracked (SPEC 10.7: not phone_stale, phone_lost or phone_disconnected)
    // The camera: t is the optical centre the cycle was drawn for (the render eye), r its orientation
    // (OpenCV camera axes, x right, y down, z forward, to W; smoothed apart from the eye, SPEC 10.7).
    RigidTransform worldFromCamera;
    CameraIntrinsics intrinsics;     // pixels of the sensor image (the markers' image); distortion is ignored
    int displayRotationDeg = 0;      // 0, 90, 180, 270: the sensor image turned clockwise this far on the phone's screen
    // The part of the sensor image the phone shows (aspect fill crops it), in sensor pixels; empty: all of it.
    // The aim point is its centre and the framing is judged against it and its short side.
    cv::Rect2d shown;
};

// One figure in one cycle: SPEC 6.10's conditions and what they measured.
struct TrickConditions {
    bool direction = false, distance = false, roll = false, aim = false, framing = false, tracking = false;
    double angleDeg = 180;           // view_direction against the direction from the centre to the camera
    double distanceM = 0;            // centre to optical centre
    double rollDeg = 180;            // the figure's up in the shown image against the image's top (signed, clockwise +)
    double aimRatio = 1e9;           // the centre's image from the aim point, over the shown short side
    double sizeRatio = 0;            // the bounding sphere's image diameter over the shown short side
    bool fits = false;               // the bounding sphere inside the shown image, margin_ratio of the short side from its edges
    bool all() const { return direction && distance && roll && aim && framing && tracking; }
};

// boundingRadiusM: the figure's pieces about its centre (trickBoundingRadii).
TrickConditions evaluateTrickConditions(const TrickFigure& figure, double boundingRadiusM, const TrickView& view);

// The soft hint's strength (SPEC 6.10): 0 from four times tolerance_deg off, rising linearly to 1 at
// tolerance_deg and 1 within it; 0 while the phone is not tracked. It never says which way to move.
double trickHintStrength(const TrickFigure& figure, const TrickView& view);

// The figure's pieces about its centre: the largest distance of a vertex (W). Missing pieces are left out.
std::map<std::string, double> trickBoundingRadii(const TrickGame& game, const std::map<std::string, const MeshData*>& nodes);

struct TrickClear {
    std::string figureId;
    int64_t timeNs = 0;              // the cycle that cleared it
    int64_t motionTimeNs = 0;        // its effects start here
};

// The judge's answer for one cycle.
struct TrickCycle {
    std::vector<TrickClear> cleared;  // figures cleared in this cycle (game order)
    std::string hintFigure;           // the figure in play with the strongest hint (empty: none)
    double hint = 0;                  // its strength (always 0 with hint none)
    std::string holding;              // a figure whose conditions hold now and is not yet cleared (empty: none); with
                                      // clear shoot: the figure a shot now would hit
    double heldS = 0;                 // how long they have held
    std::map<std::string, TrickConditions> conditions; // every figure judged this cycle (those in play)
};

// The light arrow (clear: shoot; the user's "射抜く", 2026-10-26). A shot hits the figure in play whose
// conditions (1)-(5) hold in the cycle it is judged on (the one nearest the aim when two would); the arrow
// flies kTrickArrowS, the figure clears when it arrives (its effects start then) and a burst of light
// lasts kTrickBurstS where the arrow stops.
constexpr double kTrickArrowS = 0.3, kTrickBurstS = 0.5;
struct TrickShotResult {
    bool judged = false;             // the game clears by shooting (with clear hold a shot is ignored)
    std::string figureId;            // the figure hit (empty: a miss)
    TrickClear clear;                // a hit's clear: the shot's times plus kTrickArrowS
};

class TrickJudge {
public:
    // boundingRadii by figure id; cleared: figures already found (the progress file, or a replay's start).
    TrickJudge(TrickGame game, std::map<std::string, double> boundingRadii, std::set<std::string> cleared = {});
    // With clear hold a figure clears once its conditions have held for hold_s; with clear shoot never here
    // (its holding is the figure a shot would hit).
    TrickCycle update(const TrickView& view);
    // A shot judged on a cycle's view (the cycle the shot message arrived in): the hit figure is cleared at once
    // (it cannot be hit twice); its clear carries the arrow's arrival times.
    TrickShotResult shoot(const TrickView& view);
    // Every figure it waits for (after) cleared: a hidden figure has come out.
    bool available(const std::string& figureId) const;
    // Not cleared, available and, with order sequential, the first figure not yet cleared.
    bool inPlay(const std::string& figureId) const;
    bool complete() const { return cleared_.size() == game_.figures.size(); }
    void reset();                     // play again from the start (the progress file is the caller's)
    const TrickGame& game() const { return game_; }
    const TrickFigure* figure(const std::string& id) const;
    const std::set<std::string>& cleared() const { return cleared_; }
    const std::map<std::string, int64_t>& holdingSince() const { return since_; } // the whole state with cleared()
    double boundingRadius(const std::string& figureId) const;

private:
    TrickGame game_;
    std::map<std::string, double> radii_;
    std::map<std::string, int64_t> since_, lastHeld_; // when each hold began; its last cycle with every condition
    std::set<std::string> cleared_;
};

// One shot of the light arrow as the Window draws it (W): it is first seen just behind the screen its aim
// enters, a little below the aim in the phone's picture so the phone sees it fly into the sight, and ends
// in front of the hit figure's nearest piece, on whatever else it meets, or fades out beyond.
struct TrickShot {
    uint64_t seq = 0;                // the phone's shot number
    std::string figureId;            // the figure it hits (empty: a miss)
    int64_t timeNs = 0, motionTimeNs = 0; // the cycle it was shot in
    Vec3 eyeW;                       // the phone's optical centre then: the light faces it
    Vec3 fromW, toW;
    bool stops = false;              // it ends on something and bursts there; else it fades out at toW
    bool visible = false;            // the aim enters a screen (else nothing is drawn)
};
// The arrow's light at a motion time: a streak of small glowing quads facing the phone while it flies
// (an ease-out over kTrickArrowS), then a burst where it stops (kTrickBurstS); nothing before the shot
// or after it is over. A function of the shot and the time alone (every surface, a replay alike).
std::vector<Particle> trickArrowParticles(const TrickShot& shot, int64_t motionTimeNs);
// The aim of a view (W): through the centre of the shown part of the image, as the judge's aim point;
// and the top of the phone's screen in W.
void trickViewAim(const TrickView& view, Vec3& aimW, Vec3& upW);
bool trickShotOver(const TrickShot& shot, int64_t motionTimeNs);

// The cues a clear gives (SPEC 6.10 effect): its motion_ids and sound_ids at the clear's motion time.
struct TrickCues {
    std::vector<EffectCue> motion, sound;
};
TrickCues trickClearCues(const TrickFigure& figure, const TrickClear& clear);

// The hint's light on the figure's pieces (the game's NodeGlow, ViewFamily::glows): a pale gold, up to
// kTrickHintGlow (linear) at full strength. Nothing below a strength of 0.01.
constexpr double kTrickHintGlow = 0.12;
// A hold goes on through cycles out of the conditions for up to this long (SPEC 6.10).
constexpr int64_t kTrickHoldGraceNs = 300'000'000;
std::vector<NodeGlow> trickHintGlows(const TrickFigure& figure, double strength);

// The island changes (the user, 2026-10-26): the scale of every node a figure reveals or conceals and of
// every hidden figure's pieces at a motion time, from the motion times the figures were cleared at (a
// figure found earlier, from the progress file, at the minimum time: its changes are complete). A
// revealed node is 0 until its clear, then grows to 1 over kTrickRevealS with a small overshoot; a
// concealed node shrinks from 1 to 0 over kTrickConcealS; a hidden figure's pieces grow in at the last
// clear they wait for. Nodes no figure names are not in the map. The Window scales each node about its
// centre (ViewFamily::nodeTransforms), the same on every surface, in a replay and in a preview.
constexpr double kTrickRevealS = 1.5, kTrickConcealS = 1.0;
constexpr int64_t kTrickFoundBefore = std::numeric_limits<int64_t>::min() / 4; // the clear time of a figure found before this play
std::map<std::string, double> trickNodeScales(const TrickGame& game, const std::map<std::string, int64_t>& clearMotionNs, int64_t motionTimeNs);

// experience.game of /api/v1/status and the phone's "game" message (SPEC 6.9, 13.6): the order, the
// hint mode, every figure (id, title, found, in play), the hint and the hold in progress.
std::string trickGameJson(const TrickJudge& judge, const TrickCycle& cycle);

// Progress (SPEC 6.10): the figures found per pack id and version, in a private state file
// (<XDG_STATE_HOME or ~/.local/state>/madoverse/trick-progress.json beside window-state.json; the
// macOS app's Application Support through XDG_STATE_HOME). A replay reads it but never writes it.
class TrickProgressStore {
public:
    explicit TrickProgressStore(std::string path); // reads the file when it exists; throws when it is malformed
    std::set<std::string> found(const std::string& packId, uint64_t version) const;
    void markFound(const std::string& packId, uint64_t version, const std::string& figureId); // writes the file
    void reset(const std::string& packId, uint64_t version);                                  // writes the file
    const std::string& path() const { return path_; }

private:
    void save() const;
    std::string path_;
    std::map<std::string, std::map<uint64_t, std::set<std::string>>> found_;
};
std::string defaultTrickProgressPath();

} // namespace madoverse
