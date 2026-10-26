#pragma once

// The pure parts of the app's control strip and the labels at the display's corners
// (docs/madoverse/ui-design-brief.md 4.1, src/madoverse/app_ui_macos.mm), in plain C++ so they are
// tested without a window (tests/madoverse_app_strip_test.cpp): the shown scene's place among the
// scenes N/P step through, the volume shown 0-100, the logo's chromatic aberration, the scene's
// brightness that chooses the labels' colour, and the kind of scene.
#include <cstdint>
#include <string>
#include <vector>

namespace madoverse {

// A row of /api/v1/scenes.
struct StripScene {
    std::string packId;
    bool builtin = false; // foundation_lab
    bool problem = false; // cannot be read
};
// index: the shown pack's 1-based place among the scenes N/P step through (the library's readable
// packs in its order, as the Window's stepScene; the built-in foundation_lab is not one of them),
// 0 when it is not among them.
struct StripPosition {
    int index = 0, count = 0;
};
StripPosition stripPosition(const std::vector<StripScene>& scenes, const std::string& shownPackId);
// "02 / 04"; "— / 04" when the shown scene is not among them; "" without any.
std::string stripCounter(const StripPosition& p);
// One dot per scene up to this many; with more, the counter alone.
constexpr int kStripMaxDots = 12;

// The strip's volume is 0-100, linear in dB over kStripVolumeFloorDb..0 (the API's volume_db).
constexpr double kStripVolumeFloorDb = -60;
int volumePercent(double volumeDb);
double volumeDbForPercent(double percent);

// The logo's chromatic aberration in points (ui-design-brief.md 3.3): base + the eye's speed x
// pointsPerMps + a rare flash (burstChance per step, then x burstDecay per step), at most
// maxPoints. None while tracking is off or the system asks for reduced motion.
struct AberrationParams {
    double base;         // at rest, tracking on
    double pointsPerMps; // per m/s of the eye's speed
    double burstPoints;  // the flash at its height
    double burstChance;  // per step
    double burstDecay;   // the flash's factor per step
    double maxPoints;
};
class Aberration {
public:
    explicit Aberration(const AberrationParams& params) : params_(params) {}
    // One step (30 Hz); random01 is uniform in [0, 1).
    double step(double eyeSpeedMps, bool tracking, bool reduceMotion, double random01);
    double amount() const { return amount_; }

private:
    AberrationParams params_;
    double burst_ = 0, amount_ = 0;
};

// The mean luma (Rec. 709 weights on the 8-bit sRGB values, 0..1) of an RGB(A) picture.
double meanLuma(const uint8_t* pixels, int width, int height, int bytesPerRow, int bytesPerPixel);
// Below this the scene counts as dark: the labels over it turn light.
constexpr double kDarkSceneLuma = 0.42;
inline bool isDarkScene(double luma) { return luma < kDarkSceneLuma; }

// The kind of scene: 基準シーン (built in); an imported one by its material (写真, 動画, パノラマ動画);
// otherwise modeTitle when given (the app passes none since the modes became two, SPEC 6.9), else 3D or 風景.
std::string sceneKind(bool builtin, const std::string& origin, const std::string& representation, const std::string& modeTitle);
// The top-left label: "#01 — 写真 · D2" (index 0: no number; no depth level: the kind alone).
std::string sceneLabel(int index, const std::string& kind, const std::string& depthLevel);

// ---- the library and import window (ui-design-brief.md 4.6, 4.8) -------------------------------

// The library's filters: all, the two experience modes (SPEC 6.9: window, stereo; modes.md 6),
// photos (imported pictures) and favourites. The library lists every mode's packs (/api/v1/scenes?all=1).
enum class LibraryFilter { all, window, stereo, photos, favourites };
struct LibraryRow {
    bool builtin = false, favourite = false;
    std::string origin, representation, mode; // mode: the pack's "experience" (window | stereo; empty: built in)
};
bool inLibraryFilter(LibraryFilter filter, const LibraryRow& row);
// A mode's short word on the cards and the filters: 窓 (window), 立体視 (stereo); empty for anything else.
std::string modeShortTitle(const std::string& mode);
// Showing a pack of another mode first switches the mode (POST /api/v1/experience), then the pack.
bool needsModeSwitch(const std::string& currentMode, const std::string& packMode);

// The import's five steps (Import.dc.html) from what is going on: a file waiting for its rights
// confirmation, else the chosen job's state (empty: none).
enum class ImportStep { drop = 1, rights, depth, look, added };
ImportStep importStep(bool rightsPending, const std::string& jobState);
const char* importHeadline(ImportStep step); // "Drop." .. "Added."
// Where a job is among the import's stages (I1 .. I7, StageLabels), for the bar: index 1-based of
// the stage being done (count when the job is past them all, 0 when it has not started).
struct StageProgress {
    int index = 0, count = 0;
};
StageProgress importStageProgress(const std::string& stage, const std::string& state);
// The grid's columns in a width: as many tiles of at least minTile as fit with gap between them,
// sharing the width (whole points).
struct TileGrid {
    int columns = 1;
    double tileWidth = 0;
};
TileGrid tileGrid(double width, double minTile, double gap);
// ---- the depth library (ui-design-brief.md 4.7, LibraryDepth.dc.html) ----------------------------

// Where a pack floats: x, y in points around the middle and its depth z (0 front .. 0.8 back), from
// its id alone (the same place however the library is ordered); a new import comes nearer the front.
struct DepthCard {
    double x = 0, y = 0, z = 0;
};
DepthCard depthPlace(const std::string& packId, bool isNew);
// The view: where it looks (pan), how near (zoom 0.55 .. 2), and the eye's offset, -1 .. 1 each way.
struct DepthView {
    double camX = 0, camY = 0, zoom = 1, eyeX = 0, eyeY = 0;
};
constexpr double kDepthZoomMin = 0.55, kDepthZoomMax = 2;
double clampDepthZoom(double zoom);
// A card as drawn: its offset from the middle, scale, opacity, blur radius, the share of the edge
// fringes it gets, and its order (higher in front). Chosen: lifted in front; under the pointer: a
// little nearer; filtered out: sunk to the back, faint (0.14). Nearer cards move more with the eye.
struct DepthPose {
    double x = 0, y = 0, scale = 1, opacity = 1, blur = 0, fringe = 1;
    int order = 0;
};
DepthPose depthPose(const DepthCard& card, const DepthView& view, bool inFilter, bool chosen, bool hover);

// ---- the modes (ui-design-brief.md 4.5; SPEC 2.4, 6.9, 14.1: the window mode and the stereo mode) -

// A mode from the status's experience.modes (whatever their number), with the words of mode.cpp.
struct ModeInfo {
    std::string id, title, titleEn, description;
    std::string eyeSource = "face";   // face | phone
    bool current = false, available = true;
    std::string reasonCode, reason;   // why it cannot be chosen
    int surfacesRequired = 1, surfaces = 0; // surfaces: in the mode's screens (0 when not known)
};
// What this Mac has now, from the status: the face's tracking, and the phone (known only while the
// stereo mode is the current one: phoneKnown).
struct ModeMachine {
    bool tracking = true, camera = false, faceFound = false;
    bool phoneKnown = false, phoneConfigured = false, phoneListening = false, phoneConnected = false;
    int phoneDevices = 0;
};
// The way out of a reason a mode cannot be chosen (never a grey button): where the app can send the
// user now, or none (then the reason alone says what to do).
enum class ModeWay { none, screens, displays, phonePairing };
ModeWay modeWayOut(const std::string& reasonCode);
const char* modeWayLabel(ModeWay way); // "" for none
// One need of a mode with how it stands; marks: the row's short labels (up to three).
struct ModeNeed {
    std::string key; // "screens" or "eye"
    std::string label, shortLabel, state;
    bool ok = true;
};
struct ModeRow {
    std::string id, number, title, titleEn, description;
    std::vector<ModeNeed> needs, marks;
    bool ready = true, current = false;
    std::string reason;
    ModeWay way = ModeWay::none;
};
std::vector<ModeRow> modeRows(const std::vector<ModeInfo>& modes, const ModeMachine& machine);

// After 始める (POST /api/v1/experience): by the mode's eye. face: the start-up alignment once a run
// (when the Window uses it), then the window; phone: no alignment, the phone's connection (and its
// pairing when none is registered) before the window.
enum class StartStep { align, window, phone };
StartStep startStep(const std::string& eyeSource, bool alignmentUsable, bool alignedThisRun);
// The phone's panel: what stands now and what to offer.
struct PhoneWords {
    std::string state, line;
    bool offerPairing = false, ready = false; // ready: a phone is connected
};
PhoneWords phoneWords(const ModeMachine& machine);

// The mode's settings panel: only what works now, from a small table per mode, drawn with general
// parts (ui-design-brief.md 4.5). window: 頭の追跡, 動きの大きさ (the viewpoint gain), and with raindrops
// in the scene ガラスの雨粒 and 雨の強さ; stereo: ゲームをやり直す (with a game) and スマートフォンをつなぐ.
enum class SettingKind { toggle, choice, range, action };
struct ModeSetting {
    std::string key, label;
    SettingKind kind = SettingKind::toggle;
    double min = 0, max = 0, step = 0;
    std::string unit;
};
std::vector<ModeSetting> modeSettings(const std::string& mode, bool sceneHasDrops, bool sceneHasGame);

// ---- the alignment's words (ui-design-brief.md 4.3, Align.dc.html) ------------------------------

// From the status's alignment: the headline, the line over it, what to do, and the bar's word. The
// thresholds and their order are the Window's own (SPEC 10.5.1, composeAlignmentInset): distance
// beyond 40 mm first, then sideways beyond 20 mm, then up and down. offset: the eye minus the home
// position in mm (x right, y up, z away from the screen).
struct AlignmentWords {
    std::string step, headline, guide, progress;
    bool done = false;
};
AlignmentWords alignmentWords(bool face, bool aligned, double progress, double dxMm, double dyMm, double dzMm);

// Whole days left before the Studio deletes a trashed pack (30 days after trashed_at), never below 0.
int trashDaysLeft(double trashedAtS, double nowS);
// trashed_at as the Studio writes it ("2026-10-23T01:02:03Z", UTC) in seconds since 1970; NaN if not.
double parseUtcSeconds(const std::string& iso);

} // namespace madoverse
