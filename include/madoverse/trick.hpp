#pragma once

// The trick-art game of the stereo mode (SPEC 6.10, F61): trick.json and the geometric checks of a
// figure, (a) to (e) of SPEC 6.10. The generator of the island (madoverse-make-island, M15) runs the
// checks on what it built; the pack check of the Window (M15) can run the same functions on the GLBs
// of a pack. The judge of a live pose (TrickJudge) is not here (M15). Everything is in W: a pack's
// meshes are passed with T_W_S already applied.
#include "madoverse/geometry.hpp"
#include "madoverse/pack.hpp"

#include <map>
#include <string>
#include <vector>

#include <opencv2/core.hpp>

namespace madoverse {

// One figure of trick.json (SPEC 6.10). Directions are unit vectors.
struct TrickFigure {
    std::string id, title;
    std::vector<std::string> pieces;  // node ids of the manifest
    Vec3 centre;                      // the point to aim at
    Vec3 viewDirection;               // from the centre towards the camera
    double distanceMin = 0, distanceMax = 0;
    double toleranceDeg = 4;
    Vec3 up{0, 1, 0};                 // the figure's up (the top of the phone's image)
    double rollToleranceDeg = 30;
    double aimToleranceRatio = 0.08;
    double minSizeRatio = 0.2, marginRatio = 0.03;
    double holdS = 0.5;
    std::vector<std::string> effectMotionIds, effectSoundIds; // "effect" (omitted when every list is empty)
    // The island changes (the user, 2026-10-26: "島が変わる"): mesh nodes that grow in (reveal) or shrink
    // away (conceal) when this figure is cleared; they are hidden (reveal) or shown (conceal) before.
    std::vector<std::string> effectReveal, effectConceal;
    // A hidden figure: in play only once every figure listed here is cleared; its pieces are hidden until
    // then and grow into place at the last of those clears.
    std::vector<std::string> after;
    // The centre of the viewpoint range: the camera on the view direction at the middle distance.
    Vec3 eye() const { return centre + viewDirection * ((distanceMin + distanceMax) / 2); }
};

struct TrickGame {
    int schemaVersion = 1;
    std::string order = "free"; // free | sequential
    std::string hint = "soft";  // none | soft
    std::vector<TrickFigure> figures;
    // hold: a figure clears once its conditions have held for hold_s; shoot: once the light arrow is shot
    // while they hold (the phone's shoot message, the user's "射抜く", 2026-10-26). Written only when shoot.
    std::string clear = "hold";
    // The game's stage in a run of islands (the user, 2026-10-26: "次のステージに自動的に進みたい"): its number,
    // how many there are, and the library pack the Window goes on to once every figure is found (empty: the
    // last stage, where it stops). number 0: not a stage (written only when set).
    int stageNumber = 0, stageCount = 0;
    std::string stageNext;
};

// trick.json (schemas/trick.schema.json). The parser is strict (unknown keys, wrong types and
// ranges are errors) and does not look at the pack; checkTrickGeometry does.
std::string trickJson(const TrickGame& game);
TrickGame parseTrickJson(const std::string& text);

// ---- Geometry ---------------------------------------------------------------------------------
// A pinhole camera at eye looking at target, `up` the top of the image (re-orthogonalised).
struct TrickCamera {
    Vec3 eye, right, up, forward;
    double tanHalfX = 0, tanHalfY = 0;
    int width = 0, height = 0;
    static TrickCamera lookAt(const Vec3& eye, const Vec3& target, const Vec3& up, double hfovDeg, int width, int height);
    // Pixel position (x right, y down, continuous); false behind the camera.
    bool project(const Vec3& p, cv::Point2d& pixel) const;
};

// The silhouette of the meshes seen by the camera, as a 0/255 mask (every triangle filled).
cv::Mat silhouetteMask(const std::vector<const MeshData*>& meshes, const TrickCamera& camera);
// Intersection over union of two masks of the same size (0 when both are empty).
double overlapRatio(const cv::Mat& a, const cv::Mat& b);
// Whether the segment from -> to crosses a triangle of the mesh (ends excluded by `endGap` m).
bool segmentHitsMesh(const Vec3& from, const Vec3& to, const MeshData& mesh, double endGap = 1e-4);
// How far from `from` the segment first meets a triangle of the mesh (m); infinity when it does not.
double segmentMeshDistance(const Vec3& from, const Vec3& to, const MeshData& mesh);
// v turned by `angleDeg` away from itself, towards the direction at `azimuthDeg` around it (0: towards up).
Vec3 tiltedDirection(const Vec3& v, const Vec3& up, double angleDeg, double azimuthDeg);

// Whether p lies in the box the required surfaces enclose (the bounds of their corners), grown by margin.
bool insideBox(const Screens& screens, const Vec3& p, double margin);
// Whether the viewpoint ranges of two figures share an eye (sampled over both ranges; SPEC 6.10 (e)).
bool trickRangesOverlap(const TrickFigure& a, const TrickFigure& b);

struct TrickCheckOptions {
    double offFactor = 3;             // (d): the off directions are offFactor x tolerance_deg away
    double overlapThreshold = 0.5;    // (d): the overlap of an off view must stay below this
    double insideOverlapMin = 0.6;    // at half the tolerance and over the distance range the figure must still match this well
    double edgeMarginM = 0.005;       // (b): distance of every piece from the edges of its surface, on the screen
    int maskSize = 256;               // the masks of (d)
    // The phone's camera assumed for the framing (SPEC 6.10 condition 4): about an iPhone's wide camera, 4:3.
    double phoneHfovDeg = 67, phoneAspect = 4.0 / 3.0;
};

struct TrickFigureCheck {
    std::string id;
    bool piecesExist = false;         // (a)
    bool visible = false;             // (b) every piece through one surface, inside its edges, nothing in front
    bool reachable = false;           // (c) the centre of the range inside the observation range and outside the box
    bool scatteredOff = false;        // (d) no off view forms the figure
    bool apart = false;               // (e) no other figure's range overlaps this one
    bool holdsInside = false;         // the figure still matches at half its tolerance and over its distance range (not in SPEC 6.10)
    bool framable = false;            // the bounding sphere fits the phone's image with the margin at the nearest distance and
                                      // reaches min_size_ratio of its short side at the farthest (condition 4 can be met)
    std::string surface;              // the surface the figure is seen through
    double screenMarginM = 0;         // smallest distance of a piece from its surface's edges on the screen
    std::vector<double> offOverlaps;  // (d), one per off direction
    double insideOverlap = 0;         // smallest overlap at half the tolerance and at both ends of the distance range
    double edgeOverlap = 0;           // smallest overlap at the full tolerance (reported: how much the figure has slid apart there)
    double boundingRadiusM = 0;       // the figure's bounding sphere about its centre
    double sizeRatioNear = 0, sizeRatioFar = 0; // its diameter over the short side of the phone's image
    std::vector<std::string> problems;
    bool pass() const { return piecesExist && visible && reachable && scatteredOff && apart && holdsInside && framable; }
};

// nodes: every mesh node of the pack in W (pieces and everything that may hide them).
std::vector<TrickFigureCheck> checkTrickGeometry(const TrickGame& game, const Screens& screens, const std::map<std::string, const MeshData*>& nodes,
                                                 const TrickCheckOptions& options = {});

} // namespace madoverse
