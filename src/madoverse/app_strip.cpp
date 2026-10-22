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
        if (representation == "layered_scene_image") return "写真";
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

} // namespace madoverse
