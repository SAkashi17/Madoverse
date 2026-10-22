// The pure parts of the app's control strip and corner labels (include/madoverse/app_strip.hpp,
// docs/madoverse/ui-design-brief.md 4.1): no window, no AppKit, so it runs on Linux and macOS.
#include "madoverse/app_strip.hpp"

#include <cmath>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

using namespace madoverse;

namespace {

int checks = 0;

void expect(bool condition, const std::string& message) {
    ++checks;
    if (!condition) throw std::runtime_error(message);
}

void testPosition() {
    // /api/v1/scenes: the built-in foundation_lab first, then the library in its order.
    const std::vector<StripScene> scenes = {
        {"foundation_lab", true, false}, {"door_fuji", false, false}, {"broken", false, true}, {"door_sea", false, false}, {"miniature_island", false, false}};
    StripPosition p = stripPosition(scenes, "door_sea");
    expect(p.index == 2 && p.count == 3, "door_sea is the second of three readable packs (the broken one and foundation_lab skipped)");
    expect(stripCounter(p) == "02 / 03", "counter " + stripCounter(p));
    p = stripPosition(scenes, "foundation_lab");
    expect(p.index == 0 && p.count == 3, "foundation_lab is not among the scenes N/P step through");
    expect(stripCounter(p) == "— / 03", "counter without a place " + stripCounter(p));
    p = stripPosition(scenes, "broken");
    expect(p.index == 0, "a pack with a problem has no place");
    p = stripPosition({{"foundation_lab", true, false}}, "foundation_lab");
    expect(p.count == 0 && stripCounter(p).empty(), "no counter without library scenes");
    std::vector<StripScene> many;
    for (int i = 0; i < 120; ++i) many.push_back({"p" + std::to_string(i), false, false});
    p = stripPosition(many, "p99");
    expect(p.index == 100 && stripCounter(p) == "100 / 120", "three digits " + stripCounter(p));
}

void testVolume() {
    expect(volumePercent(0) == 100 && volumePercent(-60) == 0 && volumePercent(-30) == 50, "0, -60 and -30 dB as 100, 0 and 50");
    expect(volumePercent(6) == 100 && volumePercent(-90) == 0 && volumePercent(NAN) == 0, "clamped, NaN as 0");
    expect(volumePercent(-6) == 90, "the default -6 dB as 90");
    expect(std::abs(volumeDbForPercent(50) + 30) < 1e-9 && volumeDbForPercent(100) == 0 && volumeDbForPercent(-5) == -60, "back to dB");
    for (int p = 0; p <= 100; ++p) expect(volumePercent(volumeDbForPercent(p)) == p, "round trip " + std::to_string(p));
}

void testAberration() {
    const AberrationParams params{1, 20, 8, 0.004, 0.88, 12};
    Aberration a(params);
    expect(std::abs(a.step(0, true, false, 0.5) - 1) < 1e-9, "at rest, tracking on: the base");
    expect(std::abs(a.step(0.2, true, false, 0.5) - 5) < 1e-9, "0.2 m/s adds 4 points");
    expect(a.step(5, true, false, 0.5) == 12, "never above the maximum");
    expect(a.step(0.3, false, false, 0.5) == 0, "none with tracking off");
    expect(a.step(0.3, true, true, 0.0) == 0, "none with reduced motion, even on a flash");
    // The flash: to burstPoints at once, then x0.88 per step.
    const double flash = a.step(0, true, false, 0.001);
    expect(std::abs(flash - 9) < 1e-9, "the flash at its height");
    const double next = a.step(0, true, false, 0.5);
    expect(std::abs(next - (1 + 8 * 0.88)) < 1e-9, "the flash decays");
    for (int i = 0; i < 100; ++i) a.step(0, true, false, 0.5);
    expect(std::abs(a.amount() - 1) < 1e-3, "back to the base");
    expect(std::abs(a.step(NAN, true, false, 0.5) - 1) < 1e-3 && std::abs(a.step(-1, true, false, 0.5) - 1) < 1e-3, "a missing or negative speed counts as still");
}

void testLuma() {
    const uint8_t white[] = {255, 255, 255, 255, 255, 255, 255, 255};
    expect(std::abs(meanLuma(white, 2, 1, 8, 4) - 1) < 1e-9, "white");
    const uint8_t mixed[] = {0, 0, 0, 77, 77, 77, 255, 255, 255, 77, 77, 77}; // RGB, 1x2, rows padded to 6 bytes
    expect(std::abs(meanLuma(mixed, 1, 2, 6, 3) - 0.5) < 1e-9, "black and white rows (padding ignored)");
    const uint8_t blue[] = {0x1F, 0x2B, 0xE0};
    expect(meanLuma(blue, 1, 1, 3, 3) < kDarkSceneLuma && isDarkScene(meanLuma(blue, 1, 1, 3, 3)), "the accent is dark");
    const uint8_t paper[] = {0xEE, 0xF0, 0xF5};
    expect(!isDarkScene(meanLuma(paper, 1, 1, 3, 3)), "paperBlue is light");
    expect(meanLuma(nullptr, 1, 1, 3, 3) == 0.5 && meanLuma(white, 2, 1, 4, 4) == 0.5, "bad input: neither light nor dark");
}

void testKind() {
    expect(sceneKind(true, "authored", "foundation", "") == "基準シーン", "built in");
    expect(sceneKind(false, "imported", "layered_scene_image", "どこでもドア") == "写真", "an imported photo");
    expect(sceneKind(false, "imported", "planar_video", "どこでもドア") == "動画", "an imported video");
    expect(sceneKind(false, "imported", "panorama_video", "どこでもドア") == "パノラマ動画", "an imported panorama");
    expect(sceneKind(false, "authored", "layered_scene_image", "どこでもドア") == "どこでもドア", "authored: the mode");
    expect(sceneKind(false, "authored", "world_scene", "ミニチュア") == "ミニチュア", "a miniature");
    expect(sceneKind(false, "authored", "world_scene", "") == "3D" && sceneKind(false, "authored", "layered_scene_video", "") == "風景", "without a mode");
    expect(sceneLabel(1, "写真", "D2") == "#01 — 写真 · D2", "label " + sceneLabel(1, "写真", "D2"));
    expect(sceneLabel(0, "基準シーン", "") == "基準シーン", "built in label");
    expect(sceneLabel(12, "ミニチュア", "") == "#12 — ミニチュア", "no depth level");
}

} // namespace

int main() {
    try {
        testPosition();
        testVolume();
        testAberration();
        testLuma();
        testKind();
    } catch (const std::exception& e) {
        std::cerr << "madoverse-app-strip-test: FAIL: " << e.what() << std::endl;
        return 1;
    }
    std::cout << "madoverse-app-strip-test: " << checks << " checks passed" << std::endl;
    return 0;
}
