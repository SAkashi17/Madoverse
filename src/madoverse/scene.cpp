#include "madoverse/scene.hpp"

#include <cmath>
#include <cstring>
#include <filesystem>
#include <set>
#include <stdexcept>

namespace madoverse {
namespace fs = std::filesystem;

uint16_t toHalf(float value) {
    uint32_t f;
    std::memcpy(&f, &value, 4);
    const uint32_t sign = (f >> 16) & 0x8000u;
    int32_t exponent = int32_t((f >> 23) & 0xFF) - 127 + 15;
    uint32_t mantissa = f & 0x7FFFFFu;
    if (((f >> 23) & 0xFF) == 0xFF) return uint16_t(sign | 0x7C00u | (mantissa ? 0x200u : 0)); // inf / nan
    if (exponent >= 31) return uint16_t(sign | 0x7C00u);                                        // overflow
    if (exponent <= 0) {                                                                          // subnormal or zero
        if (exponent < -10) return uint16_t(sign);
        mantissa |= 0x800000u;
        const uint32_t shift = uint32_t(14 - exponent);
        uint32_t half = mantissa >> shift;
        const uint32_t rest = mantissa & ((1u << shift) - 1), midpoint = 1u << (shift - 1);
        if (rest > midpoint || (rest == midpoint && (half & 1))) ++half;
        return uint16_t(sign | half);
    }
    uint32_t half = sign | (uint32_t(exponent) << 10) | (mantissa >> 13);
    const uint32_t rest = mantissa & 0x1FFFu;
    if (rest > 0x1000u || (rest == 0x1000u && (half & 1))) ++half; // round to nearest even (may carry into the exponent)
    return uint16_t(half);
}

namespace {

// Level 0 and every smaller level down to 1x1. Each texel of a level is the mean of the 2x2 (or
// 2x1 / 1x2 at an odd edge, the last row or column repeated) texels above it, in linear
// premultiplied light (or coverage), which is what SPEC 12.3 asks of mipmaps.
PreparedTexture textureFrom(const std::string& id, const LinearImage& image, bool wrapU) {
    PreparedTexture t;
    t.id = id;
    t.width = image.width;
    t.height = image.height;
    t.coverage = image.channels == 1;
    t.wrapU = wrapU;
    const int c = image.channels;
    std::vector<float> level = image.pixels;
    int w = image.width, h = image.height;
    for (;;) {
        PreparedTexture::Level out;
        out.width = w;
        out.height = h;
        out.halfs.resize(level.size());
        for (size_t i = 0; i < level.size(); ++i) out.halfs[i] = toHalf(level[i]);
        t.levels.push_back(std::move(out));
        if (w == 1 && h == 1) break;
        const int nw = std::max(1, w / 2), nh = std::max(1, h / 2);
        std::vector<float> next(size_t(nw) * nh * c);
        for (int y = 0; y < nh; ++y)
            for (int x = 0; x < nw; ++x) {
                const int x0 = std::min(2 * x, w - 1), x1 = std::min(2 * x + 1, w - 1), y0 = std::min(2 * y, h - 1), y1 = std::min(2 * y + 1, h - 1);
                for (int k = 0; k < c; ++k)
                    next[(size_t(y) * nw + x) * c + k] = 0.25f * (level[(size_t(y0) * w + x0) * c + k] + level[(size_t(y0) * w + x1) * c + k] +
                                                                   level[(size_t(y1) * w + x0) * c + k] + level[(size_t(y1) * w + x1) * c + k]);
            }
        level = std::move(next);
        w = nw;
        h = nh;
    }
    return t;
}

std::pair<double, double> displaySize(const VideoInfo& v) {
    return v.rotationDegrees % 180 ? std::pair<double, double>{v.height, v.width} : std::pair<double, double>{v.width, v.height};
}

} // namespace

uint64_t PreparedScene::gpuBytes() const {
    uint64_t bytes = 0;
    for (const auto& t : textures) bytes += uint64_t(t.width) * t.height * (t.coverage ? 2 : 8) * 4 / 3;
    for (const auto& [id, size] : videoSizes) bytes += uint64_t(size.first) * size.second * 4;
    for (const auto& b : bindings) bytes += uint64_t(b.width) * b.height * 8 * 4 / 3;
    for (const auto& n : nodes) bytes += n.vertices.size() * 4 + n.indices.size() * 4;
    return bytes;
}

PreparedScene prepareScene(const PackManifest& p, const std::map<std::string, VideoInfo>& videos) {
    PreparedScene s;
    s.packId = p.id;
    s.version = p.version;
    s.depthLevel = p.depthLevel;
    s.representation = p.representation;
    auto file = [&](const std::string& rel) { return p.directory.empty() ? rel : (fs::path(p.directory) / rel).string(); };
    auto videoInfo = [&](const std::string& id) -> const VideoInfo& {
        const auto v = videos.find(id);
        if (v == videos.end()) throw std::runtime_error("no decoder information for video " + id);
        return v->second;
    };
    std::set<std::string> textureIds;
    auto imageTexture = [&](const PackAsset& a) {
        const std::string id = "image:" + a.id;
        if (textureIds.insert(id).second)
            s.textures.push_back(textureFrom(id, loadColourImage(file(a.path), a.transfer, a.alpha), a.projection == "equirectangular_360x180"));
        return id;
    };
    auto maskTexture = [&](const std::string& path, bool wrapU = false) {
        const std::string id = "mask:" + path;
        if (textureIds.insert(id).second) s.textures.push_back(textureFrom(id, loadMaskImage(file(path)), wrapU));
        return id;
    };
    // Procedural motion (SPEC 6.7, F55): parsed and checked against the pack here, off the render thread.
    if (!p.motionFile.empty()) {
        auto motion = std::make_shared<MotionSpec>(loadMotion(file(p.motionFile)));
        for (auto& e : motion->effects) // the user's On/Off from the library (SPEC 5.9)
            if (const auto sw = p.switches.find(e.id); sw != p.switches.end()) e.enabled = sw->second;
        checkMotionReferences(*motion, p);
        s.motion = motion;
        s.motionOrigin = p.toWorld({0, 0, 0});
    }
    auto effectsOn = [&](const std::string& nodeId) {
        std::vector<const MotionEffect*> out;
        if (s.motion)
            for (const auto& e : s.motion->effects)
                if (e.node == nodeId && e.type != MotionType::videoPatch) out.push_back(&e);
        return out;
    };
    auto binding = [&](const std::string& video, const std::string& matte, bool wrapU) {
        const std::string id = video + "|" + matte;
        for (const auto& b : s.bindings)
            if (b.id == id) return id;
        const VideoInfo& v = videoInfo(video);
        s.videoSizes[video] = {v.width, v.height};
        if (!matte.empty()) s.videoSizes[matte] = {videoInfo(matte).width, videoInfo(matte).height};
        s.bindings.push_back({id, video, matte, v.width, v.height, (v.rotationDegrees / 90) % 4, v.transferUsed, wrapU});
        return id;
    };
    // W -> S rotation for direction lookups (scale removed).
    std::array<float, 9> worldToSource{};
    for (int r = 0; r < 3; ++r)
        for (int c = 0; c < 3; ++c) worldToSource[size_t(r * 3 + c)] = float(p.tws[size_t(c * 4 + r)] / p.scale);

    for (const auto& n : p.nodes) {
        PreparedNode out;
        out.id = n.id;
        out.opaque = n.opaque;
        if (n.geometry == "infinite_direction_background") {
            out.background = true;
            out.worldToSource = worldToSource;
            const PackAsset& a = *p.asset(n.assetId);
            if (a.kind == "image") out.mainTexture = imageTexture(a);
            else out.mainBinding = binding(a.id, "", true);
            for (const MotionEffect* e : effectsOn(n.id)) { // sky_drift only (checked)
                s.backgroundNodeId = n.id;
                s.backgroundSkyMask = maskTexture(e->mask, true);
            }
            s.nodes.push_back(std::move(out));
            continue;
        }
        auto push = [&](const Vec3& sPos, float u, float v, const std::array<float, 4>& rgba) {
            const Vec3 w = p.toWorld(sPos);
            out.vertices.insert(out.vertices.end(), {float(w.x), float(w.y), float(w.z), u, v, rgba[0], rgba[1], rgba[2], rgba[3]});
        };
        const std::array<float, 4> white{1, 1, 1, 1};
        if (n.geometry == "plane") {
            const Vec3 bl = n.corners[0], br = n.corners[1], tl = n.corners[2], tr = n.corners[1] + (n.corners[2] - n.corners[0]);
            const auto& r = n.uvRect;
            push(bl, float(r[0]), float(r[3]), white);
            push(br, float(r[2]), float(r[3]), white);
            push(tl, float(r[0]), float(r[1]), white);
            push(tr, float(r[2]), float(r[1]), white);
            out.indices = {0, 1, 3, 0, 3, 2}; // counter-clockwise seen from the front (normal = right x up)
        } else {
            const bool glb = fs::path(n.mesh).extension() == ".glb";
            const MeshData m = glb ? loadGlb(file(n.mesh)) : loadMeshFile(file(n.mesh));
            const size_t count = m.positions.size() / 3;
            for (size_t v = 0; v < count; ++v) {
                std::array<float, 4> c = white;
                if (!m.colours.empty()) c = {m.colours[4 * v], m.colours[4 * v + 1], m.colours[4 * v + 2], m.colours[4 * v + 3]};
                push({m.positions[3 * v], m.positions[3 * v + 1], m.positions[3 * v + 2]}, m.uvs[2 * v], m.uvs[2 * v + 1], c);
            }
            out.indices = m.indices;
            if (glb && !m.baseColourImage.empty()) {
                const std::string id = "glb:" + n.id;
                textureIds.insert(id);
                s.textures.push_back(textureFrom(id, decodeColourImage(std::vector<uint8_t>(m.baseColourImage.begin(), m.baseColourImage.end()), "srgb"), false));
                out.mainTexture = id;
            }
        }
        if (!n.assetId.empty()) {
            const PackAsset& main = *p.asset(n.assetId);
            // The video whose display pixels the uv space refers to (uv_space "video").
            const std::string uvVideo = main.kind == "video" ? main.id : n.dynamicAssetId;
            double vw = 1, vh = 1;
            if (n.uvSpace == "video") std::tie(vw, vh) = displaySize(videoInfo(uvVideo));
            if (main.kind == "image") {
                out.mainTexture = imageTexture(main);
                if (n.uvSpace == "video") {
                    const auto rect = n.plateRectPx ? *n.plateRectPx : std::array<double, 4>{0, 0, vw, vh};
                    out.mainTransform = {float(rect[0]), float(rect[1]), float(1 / (rect[2] - rect[0])), float(1 / (rect[3] - rect[1]))};
                }
                out.maskTransform = out.mainTransform;
            } else {
                out.mainBinding = binding(main.id, n.matteAssetId, false);
                if (n.uvSpace == "video") out.mainTransform = {0, 0, float(1 / vw), float(1 / vh)};
            }
            if (!n.dynamicAssetId.empty()) {
                out.dynamicBinding = binding(n.dynamicAssetId, "", false);
                out.dynamicTransform = {0, 0, float(1 / vw), float(1 / vh)};
                out.maskTexture = maskTexture(n.dynamicMask);
            }
            if (!n.alphaMask.empty()) out.alphaMaskTexture = maskTexture(n.alphaMask);
            // A partial video (video_patch) is a dynamic region over its plate rectangle (SPEC 5.8, 6.7).
            if (s.motion)
                for (const auto& e : s.motion->effects)
                    if (e.type == MotionType::videoPatch && e.node == n.id && e.enabled && main.kind == "image") {
                        const LinearImage plate = loadMaskImage(file(e.mask));
                        const auto& r = e.rectPx;
                        const double pw = double(plate.width), ph = double(plate.height);
                        out.dynamicBinding = binding(e.assetId, "", false);
                        out.dynamicTransform = {float(r[0] / pw), float(r[1] / ph), float(pw / (r[2] - r[0])), float(ph / (r[3] - r[1]))};
                        out.maskTexture = maskTexture(e.mask);
                        out.maskTransform = {0, 0, 1, 1};
                    }
            size_t slot = 0;
            for (const MotionEffect* e : effectsOn(n.id)) {
                out.effectIds.push_back(e->id);
                if (!e->mask.empty()) out.effectMasks[slot] = maskTexture(e->mask);
                ++slot;
            }
        }
        Vec3 sum{};
        const size_t count = out.vertices.size() / 9;
        out.boundsMin = {1e30, 1e30, 1e30};
        out.boundsMax = {-1e30, -1e30, -1e30};
        for (size_t v = 0; v < count; ++v) {
            const Vec3 p{out.vertices[9 * v], out.vertices[9 * v + 1], out.vertices[9 * v + 2]};
            sum = sum + p;
            out.boundsMin = {std::min(out.boundsMin.x, p.x), std::min(out.boundsMin.y, p.y), std::min(out.boundsMin.z, p.z)};
            out.boundsMax = {std::max(out.boundsMax.x, p.x), std::max(out.boundsMax.y, p.y), std::max(out.boundsMax.z, p.z)};
        }
        out.centroid = sum / double(std::max<size_t>(1, count));
        out.grabbable = n.grabbable;
        s.nodes.push_back(std::move(out));
    }
    // Mist (SPEC 5.6): a plane facing the reference eye half way between its two layers, wide enough
    // for every surface's view; its effect draws drifting translucent noise on it.
    if (s.motion)
        for (const auto& e : s.motion->effects) {
            if (e.type != MotionType::mist) continue;
            double depth = 0;
            for (const auto& id : e.between)
                for (const auto& node : s.nodes)
                    if (node.id == id) depth += std::max(0.5, s.motionOrigin.z - node.centroid.z) / 2;
            PreparedNode mist;
            mist.id = "mist:" + e.id;
            mist.opaque = false;
            mist.mist = true;
            mist.effectIds = {e.id};
            const double halfW = depth * std::tan(70.0 * M_PI / 180), halfH = depth * std::tan(40.0 * M_PI / 180);
            const Vec3 c{s.motionOrigin.x, s.motionOrigin.y, s.motionOrigin.z - depth};
            const std::array<Vec3, 4> corners{Vec3{c.x - halfW, c.y - halfH, c.z}, Vec3{c.x + halfW, c.y - halfH, c.z}, Vec3{c.x - halfW, c.y + halfH, c.z},
                                              Vec3{c.x + halfW, c.y + halfH, c.z}};
            const std::array<std::array<float, 2>, 4> uv{{{0, 1}, {1, 1}, {0, 0}, {1, 0}}};
            for (size_t k = 0; k < 4; ++k)
                mist.vertices.insert(mist.vertices.end(), {float(corners[k].x), float(corners[k].y), float(corners[k].z), uv[k][0], uv[k][1], 1, 1, 1, 1});
            mist.indices = {0, 1, 3, 0, 3, 2};
            mist.centroid = c;
            s.nodes.push_back(std::move(mist));
        }
    return s;
}

} // namespace madoverse
