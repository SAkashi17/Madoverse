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
    expect(sceneKind(false, "imported", "planar_image", "") == "写真", "an imported photo as it is (D0)");
    expect(sceneKind(false, "imported", "planar_video", "どこでもドア") == "動画", "an imported video");
    expect(sceneKind(false, "imported", "panorama_video", "どこでもドア") == "パノラマ動画", "an imported panorama");
    expect(sceneKind(false, "authored", "layered_scene_image", "どこでもドア") == "どこでもドア", "authored: the mode");
    expect(sceneKind(false, "authored", "world_scene", "ミニチュア") == "ミニチュア", "a miniature");
    expect(sceneKind(false, "authored", "world_scene", "") == "3D" && sceneKind(false, "authored", "layered_scene_video", "") == "風景", "without a mode");
    expect(sceneLabel(1, "写真", "D2") == "#01 — 写真 · D2", "label " + sceneLabel(1, "写真", "D2"));
    expect(sceneLabel(0, "基準シーン", "") == "基準シーン", "built in label");
    expect(sceneLabel(12, "ミニチュア", "") == "#12 — ミニチュア", "no depth level");
}

void testLibrary() {
    // The packs' "experience" from /api/v1/scenes?all=1 (SPEC 6.9): window or stereo; the built-in scene has none.
    LibraryRow photo{false, false, "imported", "layered_scene_image", "window"}, door{false, true, "authored", "world_scene", "window"};
    LibraryRow island{false, false, "authored", "world_scene", "stereo"}, lab{true, false, "authored", "foundation", ""};
    for (const auto& r : {photo, door, island, lab}) expect(inLibraryFilter(LibraryFilter::all, r), "all shows everything");
    expect(inLibraryFilter(LibraryFilter::window, photo) && inLibraryFilter(LibraryFilter::window, door) && !inLibraryFilter(LibraryFilter::window, island),
           "window: the window mode's packs, photos included");
    expect(inLibraryFilter(LibraryFilter::stereo, island) && !inLibraryFilter(LibraryFilter::stereo, door), "stereo: the stereo mode's packs");
    expect(!inLibraryFilter(LibraryFilter::window, lab) && !inLibraryFilter(LibraryFilter::stereo, lab), "the built-in scene is in no mode's filter");
    expect(!inLibraryFilter(LibraryFilter::window, {false, false, "authored", "world_scene", "peek"}), "the 2026-10-23 trial modes are no mode");
    expect(inLibraryFilter(LibraryFilter::photos, photo) && !inLibraryFilter(LibraryFilter::photos, door), "photos: imported pictures");
    expect(!inLibraryFilter(LibraryFilter::photos, {false, false, "imported", "planar_video", "window"}), "an imported video is not a photo");
    expect(inLibraryFilter(LibraryFilter::photos, {false, false, "imported", "planar_image", "window"}), "a photo as it is is a photo");
    expect(inLibraryFilter(LibraryFilter::favourites, door) && !inLibraryFilter(LibraryFilter::favourites, photo), "favourites");
    expect(!inLibraryFilter(LibraryFilter::favourites, {true, true, "", "", ""}), "the built-in scene is never a favourite");
    expect(modeShortTitle("window") == "窓" && modeShortTitle("stereo") == "立体視" && modeShortTitle("peek").empty() && modeShortTitle("").empty(),
           "the modes' short words");
    expect(needsModeSwitch("window", "stereo") && needsModeSwitch("stereo", "window"), "another mode's pack: switch the mode first");
    expect(!needsModeSwitch("window", "window") && !needsModeSwitch("window", "") && !needsModeSwitch("", "stereo"),
           "the same mode, the built-in scene or an unknown current mode: activate directly");
}

void testImport() {
    expect(importStep(false, "") == ImportStep::drop && importStep(false, "discarded") == ImportStep::drop, "nothing going on: drop");
    expect(importStep(true, "running") == ImportStep::rights, "a file waiting for its rights comes first");
    for (const char* s : {"queued", "running", "suspended", "needs_decision", "failed", "cancelled", "rejected", "expired"})
        expect(importStep(false, s) == ImportStep::depth, std::string("depth for ") + s);
    expect(importStep(false, "preview_ready") == ImportStep::look && importStep(false, "installed") == ImportStep::added, "look, added");
    expect(std::string(importHeadline(ImportStep::drop)) == "Drop." && std::string(importHeadline(ImportStep::added)) == "Added.", "headlines");
    StageProgress p = importStageProgress("I5", "running");
    expect(p.index == 5 && p.count == 6, "I5 is the fifth of six stages");
    expect(importStageProgress("I7", "running").index == 6 && importStageProgress("", "queued").index == 0, "the last; not started");
    expect(importStageProgress("I5", "preview_ready").index == 6 && importStageProgress("", "installed").index == 6, "done");
    const double at = parseUtcSeconds("2026-10-23T01:02:03Z");
    expect(at == 1792717323.0, "parse " + std::to_string(at));
    expect(parseUtcSeconds("1970-01-01T00:00:00Z") == 0 && parseUtcSeconds("2000-03-01T00:00:00Z") == 951868800.0, "epoch, leap year");
    expect(std::isnan(parseUtcSeconds("2026-10-23 01:02:03")) && std::isnan(parseUtcSeconds("")), "not the Studio's form");
    expect(trashDaysLeft(at, at) == 30 && trashDaysLeft(at, at + 86400 * 29.5) == 1 && trashDaysLeft(at, at + 86400 * 31) == 0, "days left");
    expect(trashDaysLeft(NAN, at) == 0, "an unreadable date: nothing promised");
    TileGrid g = tileGrid(1000, 236, 20);
    expect(g.columns == 3 && g.tileWidth == 320, "1000 pt: three tiles of 320 (" + std::to_string(g.columns) + ")");
    g = tileGrid(1004, 236, 20);
    expect(g.columns == 4 && g.tileWidth == 236, "1004 pt: four of 236");
    g = tileGrid(200, 236, 20);
    expect(g.columns == 1 && g.tileWidth == 200, "narrower than one tile: one, the width");
    expect(tileGrid(0, 236, 20).columns == 1 && tileGrid(NAN, 236, 20).tileWidth == 0, "no width");
}

void testDepth() {
    const DepthCard a = depthPlace("door_fuji", false), again = depthPlace("door_fuji", false);
    expect(a.x == again.x && a.y == again.y && a.z == again.z, "the same id: the same place");
    expect(std::abs(a.x) <= 900 && std::abs(a.y) <= 500 && a.z >= 0 && a.z <= 0.8, "within the spread");
    const DepthCard b = depthPlace("door_sea", false);
    expect(a.x != b.x || a.z != b.z, "another id, another place");
    const DepthCard fresh = depthPlace("door_fuji", true);
    expect(fresh.z < a.z || a.z == 0, "a new import comes nearer");
    for (int i = 0; i < 200; ++i) {
        const DepthCard c = depthPlace("pack_" + std::to_string(i), i % 3 == 0);
        expect(c.z >= 0 && c.z <= 0.8 && std::abs(c.x) <= 900 && std::abs(c.y) <= 500, "every place within range");
    }
    expect(clampDepthZoom(5) == 2 && clampDepthZoom(0.1) == 0.55 && clampDepthZoom(1.3) == 1.3 && clampDepthZoom(NAN) == 1, "zoom 0.55 .. 2");
    DepthView view;
    const DepthCard front{100, 50, 0}, back{100, 50, 0.8};
    const DepthPose pf = depthPose(front, view, true, false, false), pb = depthPose(back, view, true, false, false);
    expect(pf.scale == 1 && pf.opacity == 1 && pf.blur == 0 && pb.scale < pf.scale && pb.opacity < 1 && pb.blur > 0, "farther: smaller, fainter, blurred");
    expect(std::abs(pb.opacity - (1 - 0.8 * 0.55)) < 1e-9 && pb.order < pf.order, "1 - 0.55 z; behind");
    const DepthPose chosen = depthPose(back, view, true, true, false);
    expect(chosen.scale > 1 && chosen.order > pf.order && chosen.opacity == 1, "chosen: lifted in front");
    const DepthPose out = depthPose(front, view, false, false, false);
    expect(out.opacity == 0.14 && out.blur == 4 && out.scale < pb.scale + 1e-9, "filtered out: sunk to the back");
    view.eyeX = 1;
    const DepthPose mf = depthPose(front, view, true, false, false), mb = depthPose(back, view, true, false, false);
    expect(std::abs(mf.x - pf.x) > std::abs(mb.x - pb.x), "nearer cards move more with the eye");
    view = DepthView{};
    view.zoom = 2;
    expect(std::abs(depthPose(front, view, true, false, false).x - 200) < 1e-9, "zoom scales the offsets");
    view.zoom = 9;
    expect(depthPose(front, view, true, false, false).scale == 2, "zoom is clamped");
}

void testModes() {
    ModeMachine mac;
    mac.camera = true;
    mac.faceFound = true;
    ModeInfo window{"window", "窓モード", "Window", "1つの画面で", "face", true, true, "", "", 1, 1};
    ModeInfo stereo{"stereo", "立体視モード", "Stereo", "3つの画面で", "phone", false, false, "too_few_surfaces", "面が足りません", 2, 1};
    auto rows = modeRows({window, stereo}, mac);
    expect(rows.size() == 2 && rows[0].number == "01" && rows[1].number == "02", "numbered");
    expect(rows[0].ready && rows[0].current && rows[0].marks.size() == 1 && rows[0].marks[0].shortLabel == "顔", "the window mode: one screen, the face");
    expect(rows[0].needs[1].state == "追跡中" && rows[0].needs[0].ok, "the face followed, one screen there");
    expect(rows[0].needs[0].key == "screens" && rows[0].needs[1].key == "eye", "each need says what it is");
    expect(!rows[1].ready && rows[1].reason == "面が足りません" && rows[1].way == ModeWay::screens, "too few surfaces: the reason and the screens' way");
    expect(rows[1].marks.size() == 2 && rows[1].marks[0].shortLabel == "画面2+" && !rows[1].marks[0].ok, "two screens wanted, one set");
    expect(rows[1].needs[1].label == "スマートフォン" && rows[1].needs[1].state == "立体視モードで確かめます", "the phone not known outside the stereo mode");
    // Whatever their number: 1 .. 12 modes keep their numbers and at most three marks.
    for (int count : {1, 2, 5, 12}) {
        std::vector<ModeInfo> many;
        for (int i = 0; i < count; ++i) many.push_back({"m" + std::to_string(i), "モード", "Mode", "", i % 2 ? "phone" : "face", false, i % 3 != 0, "", "", 1 + i % 4, 2});
        const auto r = modeRows(many, mac);
        expect(int(r.size()) == count, "a row per mode");
        for (int i = 0; i < count; ++i) {
            char n[8];
            std::snprintf(n, sizeof n, "%02d", i + 1);
            expect(r[size_t(i)].number == n && r[size_t(i)].marks.size() <= 3 && r[size_t(i)].ready == (i % 3 != 0), "row " + std::to_string(i));
        }
    }
    expect(modeRows({}, mac).empty(), "no modes, no rows");
    // The ways out.
    expect(modeWayOut("too_few_surfaces") == ModeWay::screens && modeWayOut("no_screens") == ModeWay::screens &&
               modeWayOut("screens_unreadable") == ModeWay::screens && modeWayOut("displays_missing") == ModeWay::displays,
           "screens and displays have a way");
    expect(modeWayOut("no_phone_settings") == ModeWay::none && modeWayOut("") == ModeWay::none && modeWayOut("anything") == ModeWay::none,
           "no way the app has: the reason alone");
    expect(std::string(modeWayLabel(ModeWay::displays)).size() > 0 && std::string(modeWayLabel(ModeWay::none)).empty(), "labels");
    stereo.reasonCode = "no_phone_settings";
    stereo.surfaces = 3;
    rows = modeRows({stereo}, mac);
    expect(!rows[0].needs[1].ok && rows[0].needs[1].state == "接続の設定がありません" && rows[0].needs[0].ok, "no phone settings shown on the phone");
    // The phone known (the stereo mode is current).
    mac.phoneKnown = mac.phoneConfigured = true;
    stereo = {"stereo", "立体視モード", "Stereo", "", "phone", true, true, "", "", 2, 3};
    expect(modeRows({stereo}, mac)[0].needs[1].state == "まだ登録していません", "no phone registered");
    mac.phoneDevices = 1;
    mac.phoneListening = true;
    expect(modeRows({stereo}, mac)[0].needs[1].state == "接続を待っています", "registered, waiting");
    mac.phoneConnected = true;
    expect(modeRows({stereo}, mac)[0].needs[1].state == "接続中", "connected");
    // The start by the eye.
    expect(startStep("face", true, false) == StartStep::align && startStep("face", true, true) == StartStep::window, "the face: align once a run");
    expect(startStep("face", false, false) == StartStep::window, "no alignment (not the camera): the window");
    expect(startStep("phone", true, false) == StartStep::phone && startStep("phone", false, true) == StartStep::phone, "the phone: never the alignment");
    // The phone's panel.
    ModeMachine p;
    expect(!phoneWords(p).offerPairing && !phoneWords(p).ready, "not known yet");
    p.phoneKnown = true;
    expect(!phoneWords(p).offerPairing && phoneWords(p).state == "接続の設定がありません", "not configured: no pairing to offer");
    p.phoneConfigured = true;
    expect(phoneWords(p).offerPairing && phoneWords(p).state == "まだ登録していません", "none registered: the pairing");
    p.phoneDevices = 1;
    expect(phoneWords(p).offerPairing && phoneWords(p).state == "接続していません" && !phoneWords(p).ready, "registered, not connected");
    p.phoneConnected = true;
    expect(phoneWords(p).ready && !phoneWords(p).offerPairing, "connected: ready");
    // The settings table: only what works.
    auto keys = [](const std::vector<ModeSetting>& v) {
        std::string k;
        for (const auto& s : v) k += s.key + ",";
        return k;
    };
    expect(keys(modeSettings("window", false, false)) == "tracking,motion_gain,", "window without drops");
    expect(keys(modeSettings("window", true, false)) == "tracking,motion_gain,glass_drops,rain,", "window with drops");
    expect(keys(modeSettings("stereo", false, true)) == "game_reset,phone_pairing,", "stereo with a game: no gain");
    expect(keys(modeSettings("stereo", true, false)) == "phone_pairing,", "stereo without a game; drops are the window mode's");
    expect(modeSettings("nothing", true, true).empty(), "an unknown mode: none");
    const auto gain = modeSettings("window", true, false)[1];
    expect(gain.kind == SettingKind::range && gain.min == 0.5 && gain.max == 2 && gain.step == 0.05, "the gain's range (the viewpoint API takes 0.5 .. 3)");
    expect(modeSettings("window", true, false)[3].max == 200 && modeSettings("stereo", false, true)[0].kind == SettingKind::action, "rain to 200 %, actions");
}

void testAlignment() {
    AlignmentWords w = alignmentWords(false, false, 0, 0, 0, 0);
    expect(!w.done && w.guide.find("顔が見つかりません") == 0 && w.progress == "待機" && w.headline == "Meet the\nwindow.", "no face");
    expect(alignmentWords(true, false, 0, 0, 0, 60).guide.find("近づいて") != std::string::npos, "too far (z first)");
    expect(alignmentWords(true, false, 0, 30, 0, -60).guide.find("離れて") != std::string::npos, "too near before sideways");
    expect(alignmentWords(true, false, 0, 30, 0, 0).guide.find("少し左へ") == 0, "right of home: left");
    expect(alignmentWords(true, false, 0, -30, 0, 0).guide.find("少し右へ") == 0, "left of home: right");
    expect(alignmentWords(true, false, 0, 10, 30, 0).guide.find("少し下へ") == 0, "above home: down");
    expect(alignmentWords(true, false, 0, 10, -30, 39).guide.find("少し上へ") == 0, "within 40 mm away, below: up");
    w = alignmentWords(true, true, 0.4, 5, 5, 5);
    expect(!w.done && w.guide.find("そのまま") == 0 && w.progress == "合わせ中", "held");
    w = alignmentWords(true, true, 1, 0, 0, 0);
    expect(w.done && w.headline == "You are\nin." && w.step == "追跡中" && w.progress == "完了", "done");
    expect(!alignmentWords(true, true, NAN, 0, 0, 0).done, "no progress: not done");
}

} // namespace

int main() {
    try {
        testPosition();
        testVolume();
        testAberration();
        testLuma();
        testKind();
        testLibrary();
        testImport();
        testAlignment();
        testModes();
        testDepth();
    } catch (const std::exception& e) {
        std::cerr << "madoverse-app-strip-test: FAIL: " << e.what() << std::endl;
        return 1;
    }
    std::cout << "madoverse-app-strip-test: " << checks << " checks passed" << std::endl;
    return 0;
}
