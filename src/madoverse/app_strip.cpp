#include "madoverse/app_strip.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace madoverse {

StripPosition stripPosition(const std::vector<StripScene>& scenes, const std::string& shownPackId) {
    StripPosition p;
    for (const auto& s : scenes) {
        if (s.builtin || s.problem) continue;
        ++p.count;
        if (p.index == 0 && s.packId == shownPackId) p.index = p.count;
    }
    return p;
}

std::string stripCounter(const StripPosition& p) {
    if (p.count <= 0) return "";
    char buf[48];
    if (p.index > 0) std::snprintf(buf, sizeof buf, "%02d / %02d", p.index, p.count);
    else std::snprintf(buf, sizeof buf, "— / %02d", p.count);
    return buf;
}

int volumePercent(double volumeDb) {
    if (!std::isfinite(volumeDb)) return 0;
    const double t = (std::clamp(volumeDb, kStripVolumeFloorDb, 0.0) - kStripVolumeFloorDb) / -kStripVolumeFloorDb;
    return int(std::lround(t * 100));
}

double volumeDbForPercent(double percent) {
    if (!std::isfinite(percent)) return kStripVolumeFloorDb;
    return kStripVolumeFloorDb + std::clamp(percent, 0.0, 100.0) / 100 * -kStripVolumeFloorDb;
}

double Aberration::step(double eyeSpeedMps, bool tracking, bool reduceMotion, double random01) {
    if (!tracking || reduceMotion) {
        burst_ = 0;
        amount_ = 0;
        return amount_;
    }
    burst_ *= params_.burstDecay;
    if (random01 < params_.burstChance) burst_ = 1;
    const double speed = std::isfinite(eyeSpeedMps) ? std::max(0.0, eyeSpeedMps) : 0.0;
    amount_ = std::min(params_.maxPoints, params_.base + speed * params_.pointsPerMps + burst_ * params_.burstPoints);
    return amount_;
}

double meanLuma(const uint8_t* pixels, int width, int height, int bytesPerRow, int bytesPerPixel) {
    if (!pixels || width <= 0 || height <= 0 || bytesPerPixel < 3 || bytesPerRow < width * bytesPerPixel) return 0.5;
    double sum = 0;
    for (int y = 0; y < height; ++y) {
        const uint8_t* row = pixels + size_t(y) * size_t(bytesPerRow);
        for (int x = 0; x < width; ++x) {
            const uint8_t* px = row + size_t(x) * size_t(bytesPerPixel);
            sum += 0.2126 * px[0] + 0.7152 * px[1] + 0.0722 * px[2];
        }
    }
    return sum / (255.0 * double(width) * double(height));
}

std::string sceneKind(bool builtin, const std::string& origin, const std::string& representation, const std::string& modeTitle) {
    if (builtin) return "基準シーン";
    if (origin == "imported") {
        if (representation == "layered_scene_image" || representation == "planar_image") return "写真";
        if (representation == "panorama_video") return "パノラマ動画";
        if (representation == "planar_video" || representation == "layered_scene_video") return "動画";
    }
    if (!modeTitle.empty()) return modeTitle;
    if (representation == "world_scene") return "3D";
    return "風景";
}

std::string sceneLabel(int index, const std::string& kind, const std::string& depthLevel) {
    std::string out;
    if (index > 0) {
        char buf[16];
        std::snprintf(buf, sizeof buf, "#%02d — ", index);
        out = buf;
    }
    out += kind;
    if (!depthLevel.empty()) out += " · " + depthLevel;
    return out;
}

bool inLibraryFilter(LibraryFilter filter, const LibraryRow& row) {
    switch (filter) {
    case LibraryFilter::all: return true;
    case LibraryFilter::photos:
        return !row.builtin && row.origin == "imported" && (row.representation == "layered_scene_image" || row.representation == "planar_image");
    case LibraryFilter::window: return !row.builtin && row.mode == "window";
    case LibraryFilter::stereo: return !row.builtin && row.mode == "stereo";
    case LibraryFilter::favourites: return !row.builtin && row.favourite;
    }
    return true;
}

std::string modeShortTitle(const std::string& mode) {
    if (mode == "window") return "窓";
    if (mode == "stereo") return "立体視";
    return "";
}

bool needsModeSwitch(const std::string& currentMode, const std::string& packMode) {
    return !packMode.empty() && !currentMode.empty() && packMode != currentMode;
}

ImportStep importStep(bool rightsPending, const std::string& jobState) {
    if (rightsPending) return ImportStep::rights;
    if (jobState.empty() || jobState == "discarded") return ImportStep::drop;
    if (jobState == "preview_ready") return ImportStep::look;
    if (jobState == "installed") return ImportStep::added;
    return ImportStep::depth; // queued, running, suspended, needs_decision, and the ends that failed
}

const char* importHeadline(ImportStep step) {
    switch (step) {
    case ImportStep::drop: return "Drop.";
    case ImportStep::rights: return "Rights.";
    case ImportStep::depth: return "Depth.";
    case ImportStep::look: return "Look.";
    case ImportStep::added: return "Added.";
    }
    return "";
}

StageProgress importStageProgress(const std::string& stage, const std::string& state) {
    static const char* const kStages[] = {"I1", "I2", "I3", "I4", "I5", "I7"};
    StageProgress p;
    p.count = int(sizeof kStages / sizeof kStages[0]);
    if (state == "preview_ready" || state == "installed") {
        p.index = p.count;
        return p;
    }
    for (int i = 0; i < p.count; ++i)
        if (stage == kStages[i]) p.index = i + 1;
    return p;
}

namespace {
// FNV-1a: a stable 64-bit hash of a pack id.
uint64_t fnv1a(const std::string& s) {
    uint64_t h = 1469598103934665603ull;
    for (unsigned char c : s) {
        h ^= c;
        h *= 1099511628211ull;
    }
    return h;
}
double unit(uint64_t h, int shift) { return double((h >> shift) & 0xFFFFF) / double(0xFFFFF); } // 0 .. 1
} // namespace

DepthCard depthPlace(const std::string& packId, bool isNew) {
    const uint64_t h = fnv1a(packId);
    DepthCard c;
    c.x = (unit(h, 0) - 0.5) * 1800; // the design spreads the cards over about 1800 x 1000 pt
    c.y = (unit(h, 20) - 0.5) * 1000;
    c.z = unit(h, 40) * 0.8;
    if (isNew) c.z *= 0.35;
    return c;
}

double clampDepthZoom(double zoom) {
    if (!std::isfinite(zoom)) return 1;
    return std::clamp(zoom, kDepthZoomMin, kDepthZoomMax);
}

DepthPose depthPose(const DepthCard& card, const DepthView& v, bool inFilter, bool chosen, bool hover) {
    double z = chosen ? -0.12 : hover ? card.z - 0.07 : card.z;
    if (!inFilter) z = std::max(z, 0.9);
    const double ds = 1 / (1 + z * 1.3), near = std::max(0.0, 1 - z), zoom = clampDepthZoom(v.zoom);
    DepthPose p;
    p.scale = zoom * ds;
    p.x = (card.x - v.camX) * p.scale - v.eyeX * 70 * near;
    p.y = (card.y - v.camY) * p.scale - v.eyeY * 40 * near;
    p.blur = inFilter ? std::max(0.0, z) * 3.2 : 4;
    p.opacity = inFilter ? 1 - std::max(0.0, z) * 0.55 : 0.14;
    p.fringe = near;
    p.order = 300 - int(std::lround(z * 100));
    return p;
}

ModeWay modeWayOut(const std::string& code) {
    if (code == "too_few_surfaces" || code == "no_screens" || code == "screens_unreadable") return ModeWay::screens;
    if (code == "displays_missing") return ModeWay::displays;
    // no_phone_settings: the runtime's phone settings, which the app cannot write; the reason says how.
    return ModeWay::none;
}

const char* modeWayLabel(ModeWay way) {
    switch (way) {
    case ModeWay::screens: return "画面の設定を見る";
    case ModeWay::displays: return "ディスプレイをつなぐ";
    case ModeWay::phonePairing: return "スマートフォンをつなぐ";
    case ModeWay::none: return "";
    }
    return "";
}

std::vector<ModeRow> modeRows(const std::vector<ModeInfo>& modes, const ModeMachine& m) {
    std::vector<ModeRow> rows;
    for (size_t i = 0; i < modes.size(); ++i) {
        const ModeInfo& mode = modes[i];
        ModeRow r;
        r.id = mode.id;
        char n[16];
        std::snprintf(n, sizeof n, "%02zu", i + 1);
        r.number = n;
        r.title = mode.title;
        r.titleEn = mode.titleEn;
        r.description = mode.description;
        r.current = mode.current;
        const int need = std::max(1, mode.surfacesRequired);
        ModeNeed screens;
        screens.key = "screens";
        screens.label = need > 1 ? "画面 " + std::to_string(need) + "面以上" : "画面 1面";
        screens.shortLabel = need > 1 ? "画面" + std::to_string(need) + "+" : "";
        screens.state = mode.surfaces > 0 ? "設定は" + std::to_string(mode.surfaces) + "面" : "設定を読めません";
        screens.ok = mode.surfaces >= need;
        r.needs.push_back(screens);
        ModeNeed eye;
        eye.key = "eye";
        if (mode.eyeSource == "phone") {
            eye.label = "スマートフォン";
            eye.shortLabel = "スマホ";
            if (mode.reasonCode == "no_phone_settings" || (m.phoneKnown && !m.phoneConfigured)) {
                eye.state = "接続の設定がありません";
                eye.ok = false;
            } else if (!m.phoneKnown) eye.state = "立体視モードで確かめます";
            else if (m.phoneConnected) eye.state = "接続中";
            else if (m.phoneDevices == 0) eye.state = "まだ登録していません";
            else eye.state = m.phoneListening ? "接続を待っています" : "接続していません";
        } else {
            eye.label = "顔の追跡";
            eye.shortLabel = "顔";
            eye.state = !m.tracking ? "Off（基準の眼）" : !m.camera ? "カメラなし" : m.faceFound ? "追跡中" : "顔を探しています";
        }
        r.needs.push_back(eye);
        for (const auto& nd : r.needs)
            if (!nd.shortLabel.empty() && r.marks.size() < 3) r.marks.push_back(nd);
        r.ready = mode.available;
        if (!r.ready) {
            r.reason = mode.reason.empty() ? "このモードは今は選べません。" : mode.reason;
            r.way = modeWayOut(mode.reasonCode);
        }
        rows.push_back(std::move(r));
    }
    return rows;
}

StartStep startStep(const std::string& eyeSource, bool alignmentUsable, bool alignedThisRun) {
    if (eyeSource == "phone") return StartStep::phone;
    return alignmentUsable && !alignedThisRun ? StartStep::align : StartStep::window;
}

PhoneWords phoneWords(const ModeMachine& m) {
    PhoneWords w;
    if (!m.phoneKnown) {
        w.state = "確かめています";
        w.line = "立体視モードに切り替わると、スマートフォンの接続の状態が出ます。";
    } else if (!m.phoneConfigured) {
        w.state = "接続の設定がありません";
        w.line = "実行設定に phone.enabled と phone.interface を書くと、スマートフォンとつなげます。";
    } else if (m.phoneConnected) {
        w.state = "接続中";
        w.line = "スマートフォンで箱の印（貼った印か、画面の隅の印）を映すと、島が現れます。";
        w.ready = true;
    } else if (m.phoneDevices == 0) {
        w.state = "まだ登録していません";
        w.line = "スマートフォンのMadoverseのアプリで、このQRコードを読んでください（初回だけ）。";
        w.offerPairing = true;
    } else {
        w.state = m.phoneListening ? "接続を待っています" : "接続していません";
        w.line = "登録したスマートフォンでアプリを開くと、自動でつながります。別の端末なら、もう一度ペアリングします。";
        w.offerPairing = true;
    }
    return w;
}

std::vector<ModeSetting> modeSettings(const std::string& mode, bool sceneHasDrops, bool sceneHasGame) {
    std::vector<ModeSetting> out;
    if (mode == "window") {
        out.push_back({"tracking", "頭の追跡", SettingKind::toggle, 0, 0, 0, ""});
        out.push_back({"motion_gain", "動きの大きさ", SettingKind::range, 0.5, 2, 0.05, "×"});
        if (sceneHasDrops) {
            out.push_back({"glass_drops", "ガラスの雨粒", SettingKind::toggle, 0, 0, 0, ""});
            out.push_back({"rain", "雨の強さ", SettingKind::range, 0, 200, 5, "%"});
        }
    } else if (mode == "stereo") {
        // The phone camera is the eye: no gain and no z mode (docs/madoverse/modes.md 1).
        if (sceneHasGame) out.push_back({"game_reset", "ゲームをやり直す", SettingKind::action, 0, 0, 0, ""});
        out.push_back({"phone_pairing", "スマートフォンをつなぐ", SettingKind::action, 0, 0, 0, ""});
    }
    return out;
}

AlignmentWords alignmentWords(bool face, bool aligned, double progress, double dxMm, double dyMm, double dzMm) {
    constexpr double kSide = 20, kDistance = 40; // mm
    AlignmentWords w;
    w.done = std::isfinite(progress) && progress >= 1;
    w.step = w.done ? "追跡中" : "顔合わせ";
    w.headline = w.done ? "You are\nin." : "Meet the\nwindow.";
    const std::string eyes = "両目を白い丸に合わせてください。";
    if (w.done) w.guide = "合いました。ここから頭の動きに合わせて、窓の向こうが動きます。";
    else if (!face) w.guide = "顔が見つかりません。画面の正面に座ってください。";
    else if (aligned) w.guide = "そのまま。1秒で追跡に切り替わります。";
    else if (dzMm > kDistance) w.guide = "もう少し画面に近づいてください。" + eyes;
    else if (dzMm < -kDistance) w.guide = "もう少し画面から離れてください。" + eyes;
    else if (dxMm > kSide) w.guide = "少し左へ。" + eyes;
    else if (dxMm < -kSide) w.guide = "少し右へ。" + eyes;
    else if (dyMm > kSide) w.guide = "少し下へ。" + eyes;
    else w.guide = "少し上へ。" + eyes;
    w.progress = w.done ? "完了" : aligned ? "合わせ中" : "待機";
    return w;
}

TileGrid tileGrid(double width, double minTile, double gap) {
    TileGrid g;
    if (!std::isfinite(width) || width <= 0 || minTile <= 0) return g;
    g.columns = std::max(1, int(std::floor((width + gap) / (minTile + gap))));
    g.tileWidth = std::floor((width - gap * (g.columns - 1)) / g.columns);
    if (g.tileWidth < 1) g.tileWidth = std::floor(width);
    return g;
}

int trashDaysLeft(double trashedAtS, double nowS) {
    if (!std::isfinite(trashedAtS) || !std::isfinite(nowS)) return 0;
    const double left = (trashedAtS + 30 * 86400.0 - nowS) / 86400.0;
    return left <= 0 ? 0 : int(std::ceil(left));
}

double parseUtcSeconds(const std::string& iso) {
    int y = 0, mo = 0, d = 0, h = 0, mi = 0, s = 0;
    char z = 0;
    if (std::sscanf(iso.c_str(), "%4d-%2d-%2dT%2d:%2d:%2d%c", &y, &mo, &d, &h, &mi, &s, &z) != 7 || z != 'Z') return NAN;
    if (mo < 1 || mo > 12 || d < 1 || d > 31 || h > 23 || mi > 59 || s > 60) return NAN;
    // Days from 1970-01-01 to y-mo-d (the proleptic Gregorian calendar).
    const int yy = y - (mo <= 2), era = (yy >= 0 ? yy : yy - 399) / 400, yoe = yy - era * 400;
    const int doy = (153 * (mo + (mo > 2 ? -3 : 9)) + 2) / 5 + d - 1, doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    const double days = double(era) * 146097 + doe - 719468;
    return days * 86400 + h * 3600 + mi * 60 + s;
}

} // namespace madoverse
