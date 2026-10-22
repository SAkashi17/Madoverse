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

} // namespace madoverse
