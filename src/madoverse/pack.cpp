#include "madoverse/pack.hpp"
#include "madoverse/mode.hpp"
#include "madoverse/motion.hpp"
#include "madoverse/sound.hpp"

#include "madoverse/json.hpp"
#include "madoverse/video.hpp"

#include "cgltf.h"

// MADOVERSE_NO_FFMPEG: the remote renderer for another Mac (docs/madoverse/remote-surface.md 9.1) reads packs
// without FFmpeg: SHA-256 with CommonCrypto, no audio or video probing (it draws only the stereo mode's packs,
// which have no video, and plays no sound).
#if defined(MADOVERSE_NO_FFMPEG)
#include <CommonCrypto/CommonDigest.h>
#else
extern "C" {
#include <libavformat/avformat.h>
#include <libavutil/sha.h>
}
#endif

#include <opencv2/core.hpp>
#include <opencv2/imgcodecs.hpp>
#include <opencv2/imgproc.hpp>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <regex>
#include <set>
#include <sstream>
#include <stdexcept>

namespace madoverse {
namespace fs = std::filesystem;
namespace {

[[noreturn]] void bad(const std::string& where, const std::string& what) { throw std::runtime_error(where + ": " + what); }

void allowKeys(const Json& object, const std::string& where, std::initializer_list<const char*> keys) {
    std::set<std::string> allowed(keys.begin(), keys.end());
    for (const auto& [k, v] : object.members())
        if (!allowed.count(k)) bad(where, "unknown key \"" + k + "\"");
}

const Json& need(const Json& object, const std::string& key, const std::string& where) {
    const Json* v = object.find(key);
    if (!v) bad(where, "missing \"" + key + "\"");
    return *v;
}

// The same, as a pointer: binding a reference to need() with temporary string arguments trips
// GCC's dangling-reference heuristic although the result points into `object`.
const Json* needed(const Json& object, const std::string& key, const std::string& where) { return &need(object, key, where); }

std::string text(const Json& v, const std::string& where) {
    if (!v.isString()) bad(where, std::string("expected a string, found ") + jsonTypeName(v.type()));
    return v.string();
}

double real(const Json& v, const std::string& where) {
    if (!v.isNumber()) bad(where, std::string("expected a number, found ") + jsonTypeName(v.type()));
    return v.number();
}

bool flag(const Json& v, const std::string& where) {
    if (!v.isBool()) bad(where, std::string("expected true or false, found ") + jsonTypeName(v.type()));
    return v.boolean();
}

// Integers that may exceed 2^53 are strings of digits (SPEC 6.4, 13.3); small ones may be numbers.
int64_t integer(const Json& v, const std::string& where) {
    std::string digits;
    if (v.isString()) digits = v.string();
    else if (v.isNumber()) digits = v.numberText();
    else bad(where, "expected an integer");
    if (!std::regex_match(digits, std::regex("-?(0|[1-9][0-9]{0,18})"))) bad(where, "not an integer: " + digits);
    try {
        return std::stoll(digits);
    } catch (...) {
        bad(where, "integer out of range: " + digits);
    }
}

Vec3 vec3(const Json& v, const std::string& where) {
    if (!v.isArray() || v.items().size() != 3) bad(where, "expected [x, y, z]");
    return {real(v.items()[0], where + "[0]"), real(v.items()[1], where + "[1]"), real(v.items()[2], where + "[2]")};
}

std::array<double, 4> rect4(const Json& v, const std::string& where) {
    if (!v.isArray() || v.items().size() != 4) bad(where, "expected [x0, y0, x1, y1]");
    std::array<double, 4> r{};
    for (int i = 0; i < 4; ++i) r[size_t(i)] = real(v.items()[size_t(i)], where);
    if (!(r[2] > r[0] && r[3] > r[1])) bad(where, "empty rectangle");
    return r;
}

std::string identifier(const Json& v, const std::string& where) {
    const std::string s = text(v, where);
    if (!std::regex_match(s, std::regex("[A-Za-z0-9_][A-Za-z0-9_.-]{0,63}"))) bad(where, "invalid identifier \"" + s + "\"");
    return s;
}

std::string relativePath(const Json& v, const std::string& where) {
    const std::string s = text(v, where);
    const fs::path p(s);
    if (s.empty() || p.is_absolute()) bad(where, "path must be relative to the pack: " + s);
    for (const auto& part : p)
        if (part == "..") bad(where, "path must stay inside the pack: " + s);
    return s;
}

std::string oneOf(const Json& v, const std::string& where, std::initializer_list<const char*> values) {
    const std::string s = text(v, where);
    for (const char* x : values)
        if (s == x) return s;
    std::string list;
    for (const char* x : values) list += std::string(list.empty() ? "" : ", ") + x;
    bad(where, "\"" + s + "\" is not one of " + list);
}

double lengthOf(const Vec3& v) { return std::sqrt(portal::dot(v, v)); }

} // namespace

const PackAsset* PackManifest::asset(const std::string& assetId) const {
    for (const auto& a : assets)
        if (a.id == assetId) return &a;
    return nullptr;
}

Vec3 PackManifest::toWorld(const Vec3& s) const {
    const auto& m = tws;
    return {m[0] * s.x + m[1] * s.y + m[2] * s.z + m[3], m[4] * s.x + m[5] * s.y + m[6] * s.z + m[7],
            m[8] * s.x + m[9] * s.y + m[10] * s.z + m[11]};
}

Vec3 PackManifest::directionToWorld(const Vec3& s) const {
    const auto& m = tws;
    return portal::normalized({m[0] * s.x + m[1] * s.y + m[2] * s.z, m[4] * s.x + m[5] * s.y + m[6] * s.z, m[8] * s.x + m[9] * s.y + m[10] * s.z});
}

Vec3 PackManifest::directionToSource(const Vec3& w) const {
    const auto& m = tws; // transpose of the rotation (scale removed by normalising)
    return portal::normalized({m[0] * w.x + m[4] * w.y + m[8] * w.z, m[1] * w.x + m[5] * w.y + m[9] * w.z, m[2] * w.x + m[6] * w.y + m[10] * w.z});
}

PackManifest parsePackManifest(const std::string& jsonText, const std::string& directory) {
    const Json root = Json::parse(jsonText);
    if (!root.isObject()) bad("manifest", "expected an object");
    allowKeys(root, "manifest",
              {"schema_version", "id", "version", "title", "representation", "depth_level", "origin", "world_units", "T_W_S", "source_camera",
               "supported_eye_volume", "experience", "eye_z_mode", "screen_tilt_deg", "turn_with_lid", "timeline", "assets", "nodes", "quality", "provenance_file", "motion_file",
               "sound_file"});
    PackManifest p;
    p.directory = directory;
    const int64_t schema = integer(need(root, "schema_version", "manifest"), "schema_version");
    if (schema < 2 || schema > 4) bad("schema_version", "must be 2, 3 or 4");
    p.schemaVersion = int(schema);
    const bool v3 = schema >= 3; // 4 is 3 with the experience mode (docs/madoverse/modes.md)
    auto v3Only = [&](const char* key, const std::string& where) {
        if (!v3) bad(where, std::string("\"") + key + "\" needs schema_version 3");
    };
    p.id = identifier(need(root, "id", "manifest"), "id");
    const int64_t version = integer(need(root, "version", "manifest"), "version");
    if (version < 1) bad("version", "must be a positive integer");
    p.version = uint64_t(version);
    if (const Json* t = root.find("title")) p.title = text(*t, "title");
    p.representation = oneOf(need(root, "representation", "manifest"), "representation",
                             {"planar_video", "planar_image", "panorama_video", "layered_scene_video", "layered_scene_image", "world_scene"});
    if (p.representation == "layered_scene_image") v3Only("layered_scene_image", "representation");
    // A photo as it is (the user, 2026-10-26: no depth estimated), the window mode's far plate: schema 4.
    if (p.representation == "planar_image" && schema < 4) bad("representation", "planar_image needs schema_version 4");
    p.depthLevel = oneOf(need(root, "depth_level", "manifest"), "depth_level", {"D0", "D1", "D2", "D3"});
    if (const Json* z = root.find("eye_z_mode")) p.eyeZMode = oneOf(*z, "eye_z_mode", {"fixed", "smoothed", "tracked"});
    if (const Json* t = root.find("screen_tilt_deg")) {
        p.screenTiltDeg = real(*t, "screen_tilt_deg");
        if (!(p.screenTiltDeg >= -30 && p.screenTiltDeg <= 60)) bad("screen_tilt_deg", "must be -30..60");
    }
    const Json* turnWithLid = root.find("turn_with_lid");
    if (turnWithLid) p.turnWithLid = flag(*turnWithLid, "turn_with_lid");
    const Json* experience = root.find("experience");
    if (experience && schema < 4) bad("experience", "\"experience\" needs schema_version 4");
    if (schema == 4 && !experience) bad("manifest", "missing \"experience\" (schema_version 4)");
    if (experience) {
        // SPEC 6.9: a window-mode pack is not turned with the lid unless it says so (an upright window,
        // the horizon a few degrees below the eye); the stereo mode's screens stand fixed (no lid).
        p.experience = parsePackExperience(*experience);
        if (!turnWithLid) p.turnWithLid = false;
        if (p.experience.mode == "stereo" && p.turnWithLid) bad("turn_with_lid", "the stereo mode's screens do not turn with a lid");
        if (p.experience.mode == "stereo" && p.eyeZMode) bad("eye_z_mode", "the stereo mode uses the phone's position as it is (SPEC 10.7)");
    }
    const std::map<std::string, std::string> level{
        {"planar_video", "D0"}, {"planar_image", "D0"}, {"panorama_video", "D1"}, {"layered_scene_video", "D2"}, {"layered_scene_image", "D2"}, {"world_scene", "D3"}};
    if (level.at(p.representation) != p.depthLevel)
        bad("depth_level", p.depthLevel + " does not match representation " + p.representation + " (" + level.at(p.representation) + ")");
    p.origin = oneOf(need(root, "origin", "manifest"), "origin", {"authored", "imported", "generated"});
    if (text(need(root, "world_units", "manifest"), "world_units") != "meters") bad("world_units", "must be \"meters\"");

    // T_W_S: uniform scale times a proper rotation, plus translation (applied once, SPEC 6.2).
    if (const Json* t = root.find("T_W_S")) {
        if (!t->isArray() || t->items().size() != 4) bad("T_W_S", "expected 4 rows");
        for (size_t r = 0; r < 4; ++r) {
            const Json& row = t->items()[r];
            if (!row.isArray() || row.items().size() != 4) bad("T_W_S", "expected 4 columns in row " + std::to_string(r));
            for (size_t c = 0; c < 4; ++c) p.tws[r * 4 + c] = real(row.items()[c], "T_W_S");
        }
        const auto& m = p.tws;
        if (m[12] != 0 || m[13] != 0 || m[14] != 0 || m[15] != 1) bad("T_W_S", "last row must be [0, 0, 0, 1]");
        const Vec3 c0{m[0], m[4], m[8]}, c1{m[1], m[5], m[9]}, c2{m[2], m[6], m[10]};
        p.scale = lengthOf(c0);
        if (!(p.scale > 1e-9)) bad("T_W_S", "zero scale");
        for (const Vec3& c : {c1, c2})
            if (std::abs(lengthOf(c) / p.scale - 1) > 1e-6) bad("T_W_S", "scale must be uniform");
        if (std::abs(portal::dot(c0, c1)) / (p.scale * p.scale) > 1e-6 || std::abs(portal::dot(c0, c2)) / (p.scale * p.scale) > 1e-6 ||
            std::abs(portal::dot(c1, c2)) / (p.scale * p.scale) > 1e-6)
            bad("T_W_S", "rotation part is not orthogonal");
        if (portal::dot(portal::cross(c0, c1), c2) <= 0) bad("T_W_S", "reflection (determinant < 0) is not allowed");
    }
    if (const Json* camera = root.find("source_camera")) {
        allowKeys(*camera, "source_camera", {"hfov_deg", "hfov_source"});
        if (const Json* h = camera->find("hfov_deg")) {
            p.hfovDeg = real(*h, "source_camera.hfov_deg");
            // v3: panoramas (cylindrical up to 360 degrees) are sources too.
            if (p.schemaVersion >= 3 ? !(*p.hfovDeg > 0 && *p.hfovDeg <= 360) : !(*p.hfovDeg > 0 && *p.hfovDeg < 180))
                bad("source_camera.hfov_deg", p.schemaVersion >= 3 ? "must be in (0, 360]" : "must be in (0, 180)");
        }
        if (const Json* s = camera->find("hfov_source"))
            p.hfovSource = oneOf(*s, "source_camera.hfov_source", {"metadata", "user", "specified", "estimated", "measured"});
    }
    {
        const Json& box = *needed(root, "supported_eye_volume", "manifest");
        allowKeys(box, "supported_eye_volume", {"min_m", "max_m"});
        p.supportedEyeVolume.min = vec3(need(box, "min_m", "supported_eye_volume"), "supported_eye_volume.min_m");
        p.supportedEyeVolume.max = vec3(need(box, "max_m", "supported_eye_volume"), "supported_eye_volume.max_m");
        const auto& a = p.supportedEyeVolume.min;
        const auto& b = p.supportedEyeVolume.max;
        if (!(a.x < b.x && a.y < b.y && a.z < b.z)) bad("supported_eye_volume", "min must be below max on every axis");
    }
    if (const Json* t = root.find("timeline")) {
        allowKeys(*t, "timeline", {"duration_ns", "loop", "loop_trim_last_frame", "loop_crossfade_ns"});
        p.hasTimeline = true;
        p.durationNs = integer(need(*t, "duration_ns", "timeline"), "timeline.duration_ns");
        if (p.durationNs <= 0) bad("timeline.duration_ns", "must be positive");
        p.loop = flag(need(*t, "loop", "timeline"), "timeline.loop");
        if (const Json* v = t->find("loop_trim_last_frame")) p.loopTrimLastFrame = flag(*v, "timeline.loop_trim_last_frame");
        if (const Json* v = t->find("loop_crossfade_ns")) p.loopCrossfadeNs = integer(*v, "timeline.loop_crossfade_ns");
        if (p.loopCrossfadeNs != 0) bad("timeline.loop_crossfade_ns", "must be \"0\": loop seams are made when the pack is built (SPEC 5.0 I3)");
    }

    // Assets.
    const Json& assets = *needed(root, "assets", "manifest");
    if (!assets.isArray()) bad("assets", "expected an array");
    std::set<std::string> assetIds;
    int audios = 0;
    for (size_t i = 0; i < assets.items().size(); ++i) {
        const std::string where = "assets[" + std::to_string(i) + "]";
        const Json& a = assets.items()[i];
        if (!a.isObject()) bad(where, "expected an object");
        allowKeys(a, where, {"id", "kind", "path", "sha256", "timeline_offset_ns", "alpha", "transfer", "projection", "matrix", "range",
                             "color_primaries", "hfov_deg", "vfov_deg"});
        PackAsset x;
        x.id = identifier(need(a, "id", where), where + ".id");
        if (!assetIds.insert(x.id).second) bad(where + ".id", "duplicate asset id " + x.id);
        x.kind = oneOf(need(a, "kind", where), where + ".kind", {"video", "audio", "image"});
        x.path = relativePath(need(a, "path", where), where + ".path");
        if (const Json* v = a.find("sha256")) {
            x.sha256 = text(*v, where + ".sha256");
            if (!std::regex_match(x.sha256, std::regex("[0-9a-f]{64}"))) bad(where + ".sha256", "expected 64 lower-case hex digits");
        }
        if (const Json* v = a.find("timeline_offset_ns")) {
            if (x.kind == "image") bad(where + ".timeline_offset_ns", "images have no timeline");
            x.timelineOffsetNs = integer(*v, where + ".timeline_offset_ns");
            if (x.timelineOffsetNs != 0) bad(where + ".timeline_offset_ns", "must be \"0\" in this version");
        }
        if (const Json* v = a.find("alpha")) {
            x.alpha = oneOf(*v, where + ".alpha", {"none", "straight", "premultiplied"});
            if (x.kind != "image" && x.alpha != "none") bad(where + ".alpha", "video has no alpha; use a matte video (matte_asset_id)");
        }
        if (const Json* v = a.find("transfer")) {
            x.transfer = text(*v, where + ".transfer");
            if (x.kind == "image" && x.transfer != "srgb" && x.transfer != "linear") bad(where + ".transfer", "image transfer must be srgb or linear");
        } else if (x.kind == "image") x.transfer = "srgb";
        if (const Json* v = a.find("projection")) {
            x.projection = oneOf(*v, where + ".projection", {"planar", "equirectangular_360x180", "cylindrical"});
            if (x.kind == "audio") bad(where + ".projection", "audio has no projection");
            if (x.projection == "cylindrical") {
                v3Only("cylindrical", where + ".projection");
                if (x.kind != "image") bad(where + ".projection", "cylindrical applies to images");
            }
        }
        for (const char* key : {"hfov_deg", "vfov_deg"})
            if (const Json* v = a.find(key)) {
                if (x.projection != "cylindrical") bad(where + "." + key, "applies to a cylindrical image");
                const double deg = real(*v, where + "." + key);
                if (!(deg > 0 && deg <= (std::string(key) == "hfov_deg" ? 360.0 : 180.0))) bad(where + "." + key, "out of range");
                (std::string(key) == "hfov_deg" ? x.hfovDeg : x.vfovDeg) = deg;
            }
        if (x.projection == "cylindrical" && (!x.hfovDeg || !x.vfovDeg)) bad(where, "a cylindrical image needs hfov_deg and vfov_deg");
        if (const Json* v = a.find("matrix")) x.matrix = text(*v, where + ".matrix");
        if (const Json* v = a.find("range")) x.range = oneOf(*v, where + ".range", {"limited", "full"});
        if (const Json* v = a.find("color_primaries")) x.primaries = text(*v, where + ".color_primaries");
        if ((!x.matrix.empty() || !x.range.empty() || !x.primaries.empty()) && x.kind != "video")
            bad(where, "matrix, range and color_primaries describe videos");
        if (x.kind == "audio") ++audios;
        p.assets.push_back(std::move(x));
    }
    // v2: one audio asset, the ambient sound on the timeline. v3 with sound.json: any number, mixed
    // by the Window on the content clock (SPEC 6.8); they need no timeline of their own.
    const bool mixed = root.find("sound_file") != nullptr;
    if (audios > 1 && !mixed) bad("assets", "at most one audio asset (ambient sound) without sound_file");
    bool timed = false;
    for (const auto& a : p.assets) timed = timed || a.kind == "video" || (a.kind == "audio" && !mixed);
    if (timed && !p.hasTimeline) bad("timeline", "required when the pack has video or audio");

    // Nodes.
    const Json& nodes = *needed(root, "nodes", "manifest");
    if (!nodes.isArray() || nodes.items().empty()) bad("nodes", "expected a non-empty array");
    std::set<std::string> nodeIds;
    int backgrounds = 0, finite = 0, glbs = 0, videoPlanes = 0, imagePlanes = 0;
    auto assetOf = [&](const std::string& id, const std::string& where, const char* kind) -> const PackAsset& {
        const PackAsset* a = p.asset(id);
        if (!a) bad(where, "unknown asset " + id);
        if (kind && a->kind != kind) bad(where, "asset " + id + " must be a " + kind);
        return *a;
    };
    for (size_t i = 0; i < nodes.items().size(); ++i) {
        const std::string where = "nodes[" + std::to_string(i) + "]";
        const Json& n = nodes.items()[i];
        if (!n.isObject()) bad(where, "expected an object");
        allowKeys(n, where, {"id", "geometry", "asset_id", "mesh", "corners_m", "uv_space", "uv_rect", "plate_rect_px", "dynamic_mask",
                             "dynamic_asset_id", "matte_asset_id", "inpaint_mask", "outpaint_mask", "opaque", "alpha_mask", "screen_clipped", "grabbable"});
        PackNode x;
        x.id = identifier(need(n, "id", where), where + ".id");
        if (!nodeIds.insert(x.id).second) bad(where + ".id", "duplicate node id " + x.id);
        x.geometry = oneOf(need(n, "geometry", where), where + ".geometry", {"plane", "mesh", "infinite_direction_background"});
        if (const Json* v = n.find("asset_id")) x.assetId = identifier(*v, where + ".asset_id");
        if (const Json* v = n.find("opaque")) x.opaque = flag(*v, where + ".opaque");
        if (const Json* v = n.find("screen_clipped")) x.screenClipped = flag(*v, where + ".screen_clipped");
        if (const Json* v = n.find("grabbable")) {
            x.grabbable = flag(*v, where + ".grabbable");
            if (x.grabbable && x.geometry != "mesh") bad(where + ".grabbable", "only a mesh node can be grabbed");
        }
        if (const Json* v = n.find("uv_space")) x.uvSpace = oneOf(*v, where + ".uv_space", {"unit", "video"});
        if (const Json* v = n.find("dynamic_mask")) x.dynamicMask = relativePath(*v, where + ".dynamic_mask");
        if (const Json* v = n.find("dynamic_asset_id")) x.dynamicAssetId = identifier(*v, where + ".dynamic_asset_id");
        if (const Json* v = n.find("matte_asset_id")) x.matteAssetId = identifier(*v, where + ".matte_asset_id");
        if (const Json* v = n.find("inpaint_mask")) x.inpaintMask = relativePath(*v, where + ".inpaint_mask");
        if (const Json* v = n.find("outpaint_mask")) x.outpaintMask = relativePath(*v, where + ".outpaint_mask");
        if (const Json* v = n.find("plate_rect_px")) x.plateRectPx = rect4(*v, where + ".plate_rect_px");
        if (const Json* v = n.find("alpha_mask")) {
            v3Only("alpha_mask", where + ".alpha_mask");
            x.alphaMask = relativePath(*v, where + ".alpha_mask");
        }
        if (x.geometry == "infinite_direction_background") {
            ++backgrounds;
            const PackAsset& a = assetOf(x.assetId, where + ".asset_id", nullptr);
            if (a.kind == "audio") bad(where + ".asset_id", "a background needs an image or a video");
            if (a.projection != "equirectangular_360x180") bad(where, "the background asset must be equirectangular_360x180 (2:1 is never assumed)");
            for (const char* k : {"mesh", "corners_m", "uv_rect", "plate_rect_px", "dynamic_mask", "dynamic_asset_id", "matte_asset_id"})
                if (n.find(k)) bad(where, std::string("\"") + k + "\" does not apply to a direction background");
        } else {
            ++finite;
            if (x.geometry == "plane") {
                const Json& c = *needed(n, "corners_m", where);
                allowKeys(c, where + ".corners_m", {"bottom_left", "bottom_right", "top_left"});
                x.corners = {vec3(need(c, "bottom_left", where), where + ".corners_m.bottom_left"),
                             vec3(need(c, "bottom_right", where), where + ".corners_m.bottom_right"),
                             vec3(need(c, "top_left", where), where + ".corners_m.top_left")};
                const Vec3 r = x.corners[1] - x.corners[0], u = x.corners[2] - x.corners[0];
                if (lengthOf(r) < 1e-6 || lengthOf(u) < 1e-6) bad(where + ".corners_m", "degenerate plane");
                if (std::abs(portal::dot(r, u)) > 1e-3 * lengthOf(r) * lengthOf(u)) bad(where + ".corners_m", "the plane must be a rectangle");
                if (const Json* v = n.find("uv_rect")) x.uvRect = rect4(*v, where + ".uv_rect");
                if (n.find("mesh")) bad(where, "a plane has no mesh");
            } else {
                x.mesh = relativePath(need(n, "mesh", where), where + ".mesh");
                const std::string ext = fs::path(x.mesh).extension().string();
                if (ext == ".glb") {
                    ++glbs;
                    // v2: a GLB brings its own colours. v3: an image-based layer is a GLB whose UVs map
                    // the main image (SPEC 6.4).
                    if (!x.dynamicAssetId.empty() || !x.matteAssetId.empty() || !x.dynamicMask.empty())
                        bad(where, "dynamic and matte references do not apply to a GLB mesh");
                    if (!x.assetId.empty() && !v3) bad(where + ".asset_id", "a GLB mesh with an image needs schema_version 3");
                    if (!x.assetId.empty() && x.uvSpace != "unit") bad(where + ".uv_space", "a GLB mesh maps its image in uv_space unit");
                } else if (ext != ".mesh") bad(where + ".mesh", "expected a .mesh or .glb file");
                if (n.find("corners_m") || n.find("uv_rect")) bad(where, "corners_m and uv_rect apply to planes");
            }
            const bool texturedGlb = !x.mesh.empty() && fs::path(x.mesh).extension() == ".glb" && !x.assetId.empty();
            if (texturedGlb) {
                const PackAsset& main = assetOf(x.assetId, where + ".asset_id", "image");
                if (main.projection == "equirectangular_360x180") bad(where + ".asset_id", "layers use planar or cylindrical images");
            }
            if (!x.alphaMask.empty()) {
                const PackAsset* main = x.assetId.empty() ? nullptr : p.asset(x.assetId);
                if (!main || main->kind != "image") bad(where + ".alpha_mask", "an alpha mask cuts an image layer");
                if (x.opaque) bad(where + ".alpha_mask", "a layer with an alpha mask is not opaque");
            }
            if (x.mesh.empty() || fs::path(x.mesh).extension() != ".glb") {
                const PackAsset& main = assetOf(x.assetId, where + ".asset_id", nullptr);
                if (main.kind == "audio") bad(where + ".asset_id", "a layer needs an image or a video");
                if (main.projection == "equirectangular_360x180") bad(where + ".asset_id", "layers use planar or cylindrical assets");
                if (p.representation == "layered_scene_image" && main.kind != "image")
                    bad(where + ".asset_id", "layered_scene_image layers are images (partial videos are video_patch motions)");
                if (main.kind == "video" && x.geometry == "plane") ++videoPlanes;
                if (main.kind == "image" && x.geometry == "plane") ++imagePlanes;
                if (x.uvSpace == "video") {
                    const bool hasVideo = main.kind == "video" || !x.dynamicAssetId.empty();
                    if (!hasVideo) bad(where + ".uv_space", "\"video\" needs a video as asset_id or dynamic_asset_id");
                } else if (x.plateRectPx) bad(where + ".plate_rect_px", "applies to uv_space \"video\" with an image plate");
                if (x.plateRectPx && main.kind != "image") bad(where + ".plate_rect_px", "applies to an image plate");
                if (!x.dynamicMask.empty() || !x.dynamicAssetId.empty()) {
                    if (x.dynamicMask.empty() || x.dynamicAssetId.empty()) bad(where, "dynamic_mask and dynamic_asset_id go together");
                    if (main.kind != "image") bad(where, "a dynamic region mixes a video into an image plate");
                    assetOf(x.dynamicAssetId, where + ".dynamic_asset_id", "video");
                    if (x.uvSpace != "video") bad(where + ".uv_space", "a dynamic region needs uv_space \"video\"");
                }
                if (!x.matteAssetId.empty()) {
                    if (main.kind != "video") bad(where + ".matte_asset_id", "a matte belongs to a video");
                    assetOf(x.matteAssetId, where + ".matte_asset_id", "video");
                }
            }
        }
        p.nodes.push_back(std::move(x));
    }
    if (backgrounds > 1) bad("nodes", "at most one direction background");
    // Representation and content must agree (SPEC 6.1).
    if (p.representation == "planar_video" && (videoPlanes < 1 || glbs > 0))
        bad("representation", "planar_video (D0) shows video on finite planes and has no meshes");
    if (p.representation == "planar_image" && (imagePlanes != 1 || videoPlanes > 0 || glbs > 0 || finite != 1))
        bad("representation", "planar_image (D0) shows one still image on one plane (and a direction background), nothing else");
    if (p.depthLevel == "D1" && finite > 0) bad("representation", "panorama_video (D1) has only a direction background");
    if (p.depthLevel == "D1" && backgrounds == 0) bad("representation", "panorama_video (D1) needs a direction background");
    if (p.depthLevel == "D2" && finite < 2) bad("representation", p.representation + " (D2) needs at least two finite layers");
    if (p.depthLevel == "D3" && glbs == 0) bad("representation", "world_scene (D3) needs a world mesh (GLB)");

    if (const Json* q = root.find("quality")) {
        if (!q->isObject()) bad("quality", "expected an object");
        for (const auto& [k, v] : q->members()) {
            if (k == "scale_source") p.scaleSource = oneOf(v, "quality.scale_source", {"measured", "estimated", "authored", "unknown"});
            else if (k == "approximations") {
                if (!v.isArray()) bad("quality.approximations", "expected an array");
                for (const auto& s : v.items()) p.approximations.push_back(text(s, "quality.approximations"));
            } else if (k == "coverage_ratio" || k == "inpainted_ratio" || k == "outpainted_ratio") {
                const double r = real(v, "quality." + k);
                if (r < 0 || r > 1) bad("quality." + k, "must be in [0, 1]");
                p.qualityNumbers[k] = r;
            } else bad("quality", "unknown key \"" + k + "\"");
        }
    }
    if (const Json* v = root.find("provenance_file")) p.provenanceFile = relativePath(*v, "provenance_file");
    if (const Json* v = root.find("motion_file")) {
        v3Only("motion_file", "motion_file");
        p.motionFile = relativePath(*v, "motion_file");
    }
    if (const Json* v = root.find("sound_file")) {
        v3Only("sound_file", "sound_file");
        p.soundFile = relativePath(*v, "sound_file");
    }
    return p; // v2 and v3: the default PackExperience, the window mode (SPEC 6.9)
}

PackManifest loadPackManifest(const std::string& packDirectory) {
    const fs::path path = fs::path(packDirectory) / "manifest.json";
    std::ifstream in(path, std::ios::binary);
    if (!in) throw std::runtime_error("cannot read " + path.string());
    std::ostringstream all;
    all << in.rdbuf();
    if (all.str().size() > (4u << 20)) throw std::runtime_error("manifest larger than 4 MiB: " + path.string());
    try {
        return parsePackManifest(all.str(), packDirectory);
    } catch (const std::exception& e) {
        throw std::runtime_error(path.string() + ": " + e.what());
    }
}

// ---- meshes ---------------------------------------------------------------------------------

void writeMeshFile(const std::string& path, const MeshData& m) {
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    if (!out) throw std::runtime_error("cannot write " + path);
    const uint32_t vertices = uint32_t(m.positions.size() / 3), indices = uint32_t(m.indices.size());
    if (m.uvs.size() != size_t(vertices) * 2) throw std::runtime_error("mesh uv count does not match the vertices");
    out.write("MDVMESH1", 8);
    out.write(reinterpret_cast<const char*>(&vertices), 4);
    out.write(reinterpret_cast<const char*>(&indices), 4);
    out.write(reinterpret_cast<const char*>(m.positions.data()), std::streamsize(m.positions.size() * 4));
    out.write(reinterpret_cast<const char*>(m.uvs.data()), std::streamsize(m.uvs.size() * 4));
    out.write(reinterpret_cast<const char*>(m.indices.data()), std::streamsize(m.indices.size() * 4));
    if (!out) throw std::runtime_error("cannot write " + path);
}

void writeGlb(const std::string& path, const MeshData& m, const Vec3& translation) {
    const size_t vertices = m.positions.size() / 3;
    if (vertices == 0 || m.indices.empty() || (!m.colours.empty() && m.colours.size() != vertices * 4) ||
        (!m.uvs.empty() && m.uvs.size() != vertices * 2))
        throw std::runtime_error("GLB needs vertices, indices and (optionally) one RGBA colour and one UV per vertex");
    std::string bin;
    auto append = [&](const void* data, size_t bytes) {
        bin.append(static_cast<const char*>(data), bytes);
        while (bin.size() % 4) bin.push_back('\0');
    };
    std::array<float, 3> lo{1e30f, 1e30f, 1e30f}, hi{-1e30f, -1e30f, -1e30f};
    for (size_t v = 0; v < vertices; ++v)
        for (int k = 0; k < 3; ++k) {
            lo[size_t(k)] = std::min(lo[size_t(k)], m.positions[3 * v + size_t(k)]);
            hi[size_t(k)] = std::max(hi[size_t(k)], m.positions[3 * v + size_t(k)]);
        }
    // Buffer views in order: positions, [colours], [uvs], indices; one accessor each.
    struct View {
        size_t offset, bytes;
        int target;
    };
    std::vector<View> views;
    views.push_back({bin.size(), m.positions.size() * 4, 34962});
    append(m.positions.data(), m.positions.size() * 4);
    int colourAccessor = -1, uvAccessor = -1;
    if (!m.colours.empty()) {
        colourAccessor = int(views.size());
        views.push_back({bin.size(), m.colours.size() * 4, 34962});
        append(m.colours.data(), m.colours.size() * 4);
    }
    if (!m.uvs.empty()) {
        uvAccessor = int(views.size());
        views.push_back({bin.size(), m.uvs.size() * 4, 34962});
        append(m.uvs.data(), m.uvs.size() * 4); // glTF TEXCOORD_0: v = 0 at the image top, as here
    }
    const int indexAccessor = int(views.size());
    views.push_back({bin.size(), m.indices.size() * 4, 34963});
    append(m.indices.data(), m.indices.size() * 4);
    std::ostringstream j;
    j << std::setprecision(9) << "{\"asset\":{\"version\":\"2.0\",\"generator\":\"madoverse\"},\"buffers\":[{\"byteLength\":" << bin.size()
      << "}],\"bufferViews\":[";
    for (size_t i = 0; i < views.size(); ++i)
        j << (i ? "," : "") << "{\"buffer\":0,\"byteOffset\":" << views[i].offset << ",\"byteLength\":" << views[i].bytes << ",\"target\":" << views[i].target
          << '}';
    j << "],\"accessors\":[{\"bufferView\":0,\"componentType\":5126,\"count\":" << vertices << ",\"type\":\"VEC3\",\"min\":[" << lo[0] << ','
      << lo[1] << ',' << lo[2] << "],\"max\":[" << hi[0] << ',' << hi[1] << ',' << hi[2] << "]}";
    if (colourAccessor >= 0) j << ",{\"bufferView\":" << colourAccessor << ",\"componentType\":5126,\"count\":" << vertices << ",\"type\":\"VEC4\"}";
    if (uvAccessor >= 0) j << ",{\"bufferView\":" << uvAccessor << ",\"componentType\":5126,\"count\":" << vertices << ",\"type\":\"VEC2\"}";
    j << ",{\"bufferView\":" << indexAccessor << ",\"componentType\":5125,\"count\":" << m.indices.size() << ",\"type\":\"SCALAR\"}],"
      << "\"meshes\":[{\"primitives\":[{\"attributes\":{\"POSITION\":0";
    if (colourAccessor >= 0) j << ",\"COLOR_0\":" << colourAccessor;
    if (uvAccessor >= 0) j << ",\"TEXCOORD_0\":" << uvAccessor;
    j << "},\"indices\":" << indexAccessor << "}]}],\"nodes\":[{\"mesh\":0,\"translation\":[" << translation.x << ',' << translation.y << ','
      << translation.z << "]}],\"scenes\":[{\"nodes\":[0]}],\"scene\":0}";
    std::string json = j.str();
    while (json.size() % 4) json.push_back(' ');
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    auto u32 = [&](uint32_t v) { out.write(reinterpret_cast<const char*>(&v), 4); };
    out.write("glTF", 4);
    u32(2);
    u32(uint32_t(12 + 8 + json.size() + 8 + bin.size()));
    u32(uint32_t(json.size()));
    out.write("JSON", 4);
    out.write(json.data(), std::streamsize(json.size()));
    u32(uint32_t(bin.size()));
    out.write("BIN\0", 4);
    out.write(bin.data(), std::streamsize(bin.size()));
    if (!out) throw std::runtime_error("cannot write " + path);
}

MeshData loadMeshFile(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) throw std::runtime_error("cannot read mesh " + path);
    char magic[8];
    uint32_t vertices = 0, indices = 0;
    in.read(magic, 8);
    in.read(reinterpret_cast<char*>(&vertices), 4);
    in.read(reinterpret_cast<char*>(&indices), 4);
    if (!in || std::memcmp(magic, "MDVMESH1", 8) != 0) throw std::runtime_error("not a Madoverse mesh (MDVMESH1): " + path);
    if (vertices == 0 || vertices > (4u << 20) || indices == 0 || indices % 3 || indices > (24u << 20))
        throw std::runtime_error("mesh counts out of range: " + path);
    const auto size = fs::file_size(path);
    if (size != 16 + uint64_t(vertices) * 20 + uint64_t(indices) * 4) throw std::runtime_error("mesh file size does not match its counts: " + path);
    MeshData m;
    m.positions.resize(size_t(vertices) * 3);
    m.uvs.resize(size_t(vertices) * 2);
    m.indices.resize(indices);
    in.read(reinterpret_cast<char*>(m.positions.data()), std::streamsize(m.positions.size() * 4));
    in.read(reinterpret_cast<char*>(m.uvs.data()), std::streamsize(m.uvs.size() * 4));
    in.read(reinterpret_cast<char*>(m.indices.data()), std::streamsize(m.indices.size() * 4));
    if (!in) throw std::runtime_error("truncated mesh " + path);
    for (float v : m.positions)
        if (!std::isfinite(v)) throw std::runtime_error("non-finite vertex position in " + path);
    for (float v : m.uvs)
        if (!std::isfinite(v)) throw std::runtime_error("non-finite uv in " + path);
    for (uint32_t i : m.indices)
        if (i >= vertices) throw std::runtime_error("mesh index out of range in " + path);
    return m;
}

namespace {

std::array<float, 16> nodeMatrix(const cgltf_node* node) {
    std::array<float, 16> m{};
    cgltf_node_transform_world(node, m.data()); // column-major
    return m;
}

} // namespace

MeshData loadGlb(const std::string& path) {
    cgltf_options options{};
    cgltf_data* data = nullptr;
    if (cgltf_parse_file(&options, path.c_str(), &data) != cgltf_result_success) throw std::runtime_error("cannot parse GLB " + path);
    struct Free {
        cgltf_data* d;
        ~Free() { cgltf_free(d); }
    } guard{data};
    if (data->file_type != cgltf_file_type_glb) throw std::runtime_error("expected a binary glTF (.glb): " + path);
    if (cgltf_load_buffers(&options, data, path.c_str()) != cgltf_result_success) throw std::runtime_error("cannot load GLB buffers " + path);
    if (cgltf_validate(data) != cgltf_result_success) throw std::runtime_error("invalid glTF data in " + path);
    MeshData out;
    for (size_t n = 0; n < data->nodes_count; ++n) {
        const cgltf_node* node = &data->nodes[n];
        if (!node->mesh) continue;
        const auto m = nodeMatrix(node);
        for (size_t pi = 0; pi < node->mesh->primitives_count; ++pi) {
            const cgltf_primitive& prim = node->mesh->primitives[pi];
            if (prim.type != cgltf_primitive_type_triangles) throw std::runtime_error("only triangle primitives are supported: " + path);
            const cgltf_accessor *position = nullptr, *uv = nullptr, *colour = nullptr;
            for (size_t a = 0; a < prim.attributes_count; ++a) {
                const auto& attr = prim.attributes[a];
                if (attr.type == cgltf_attribute_type_position) position = attr.data;
                else if (attr.type == cgltf_attribute_type_texcoord && attr.index == 0) uv = attr.data;
                else if (attr.type == cgltf_attribute_type_color && attr.index == 0) colour = attr.data;
            }
            if (!position) throw std::runtime_error("primitive without POSITION in " + path);
            std::array<float, 4> factor{1, 1, 1, 1};
            if (prim.material && prim.material->has_pbr_metallic_roughness) {
                const auto& pbr = prim.material->pbr_metallic_roughness;
                for (int k = 0; k < 4; ++k) factor[size_t(k)] = pbr.base_color_factor[k];
                const cgltf_texture* tex = pbr.base_color_texture.texture;
                if (tex && tex->image && tex->image->buffer_view && out.baseColourImage.empty()) {
                    const auto* view = tex->image->buffer_view;
                    const auto* bytes = static_cast<const uint8_t*>(view->buffer->data) + view->offset;
                    out.baseColourImage.assign(reinterpret_cast<const char*>(bytes), view->size);
                } else if (tex && out.baseColourImage.empty())
                    throw std::runtime_error("only textures embedded in the GLB are supported: " + path);
            }
            const uint32_t base = uint32_t(out.positions.size() / 3);
            for (size_t v = 0; v < position->count; ++v) {
                float p[3] = {0, 0, 0};
                cgltf_accessor_read_float(position, v, p, 3);
                for (int r = 0; r < 3; ++r) out.positions.push_back(m[size_t(r)] * p[0] + m[size_t(4 + r)] * p[1] + m[size_t(8 + r)] * p[2] + m[size_t(12 + r)]);
                float t[2] = {0, 0};
                if (uv) cgltf_accessor_read_float(uv, v, t, 2);
                out.uvs.push_back(t[0]);
                out.uvs.push_back(t[1]);
                float c[4] = {1, 1, 1, 1};
                if (colour) cgltf_accessor_read_float(colour, v, c, colour->type == cgltf_type_vec3 ? 3 : 4);
                for (int k = 0; k < 4; ++k) out.colours.push_back(c[k] * factor[size_t(k)]);
            }
            if (prim.indices) {
                for (size_t k = 0; k < prim.indices->count; ++k) out.indices.push_back(base + uint32_t(cgltf_accessor_read_index(prim.indices, k)));
            } else
                for (uint32_t k = 0; k < position->count; ++k) out.indices.push_back(base + k);
        }
    }
    if (out.indices.empty()) throw std::runtime_error("GLB has no triangles: " + path);
    for (float v : out.positions)
        if (!std::isfinite(v)) throw std::runtime_error("non-finite GLB position in " + path);
    return out;
}

// ---- images ---------------------------------------------------------------------------------

namespace {

double srgbToLinear(double v) { return v <= 0.04045 ? v / 12.92 : std::pow((v + 0.055) / 1.055, 2.4); }

LinearImage toLinear(const cv::Mat& source, const std::string& transfer, const std::string& alpha, const std::string& name) {
    if (source.empty()) throw std::runtime_error("cannot decode image " + name);
    if (source.depth() != CV_8U && source.depth() != CV_16U) throw std::runtime_error("image must be 8 or 16 bit: " + name);
    cv::Mat rgba;
    switch (source.channels()) {
    case 1: cv::cvtColor(source, rgba, cv::COLOR_GRAY2RGBA); break;
    case 3: cv::cvtColor(source, rgba, cv::COLOR_BGR2RGBA); break;
    case 4: cv::cvtColor(source, rgba, cv::COLOR_BGRA2RGBA); break;
    default: throw std::runtime_error("unsupported channel count in " + name);
    }
    const double scale = source.depth() == CV_8U ? 1.0 / 255 : 1.0 / 65535;
    // A table per code value: the transfer is applied once per image, not per pixel.
    const int levels = source.depth() == CV_8U ? 256 : 65536;
    std::vector<float> lut(static_cast<size_t>(levels));
    for (int k = 0; k < levels; ++k) lut[size_t(k)] = float(transfer == "linear" ? k * scale : srgbToLinear(k * scale));
    LinearImage out;
    out.width = rgba.cols;
    out.height = rgba.rows;
    out.channels = 4;
    out.pixels.resize(size_t(out.width) * out.height * 4);
    for (int y = 0; y < rgba.rows; ++y)
        for (int x = 0; x < rgba.cols; ++x) {
            int c[4];
            if (rgba.depth() == CV_8U) {
                const auto& p = rgba.at<cv::Vec4b>(y, x);
                for (int k = 0; k < 4; ++k) c[k] = p[k];
            } else {
                const auto& p = rgba.at<cv::Vec4w>(y, x);
                for (int k = 0; k < 4; ++k) c[k] = p[k];
            }
            const float a = alpha == "none" ? 1.0f : float(c[3] * scale);
            float* o = &out.pixels[(size_t(y) * out.width + x) * 4];
            if (alpha == "premultiplied") {
                // Premultiplied in the coded space: unpremultiply, linearise, premultiply (SPEC 12.3).
                for (int k = 0; k < 3; ++k) {
                    const double coded = a > 0 ? std::min(1.0, c[k] * scale / a) : 0.0;
                    o[k] = float((transfer == "linear" ? coded : srgbToLinear(coded)) * a);
                }
            } else
                for (int k = 0; k < 3; ++k) o[k] = lut[size_t(c[k])] * a; // straight alpha: premultiply in linear light
            o[3] = a;
        }
    return out;
}

} // namespace

LinearImage loadColourImage(const std::string& path, const std::string& transfer, const std::string& alpha) {
    return toLinear(cv::imread(path, cv::IMREAD_UNCHANGED), transfer, alpha, path);
}

LinearImage decodeColourImage(const std::vector<uint8_t>& encoded, const std::string& transfer) {
    const cv::Mat buffer(1, int(encoded.size()), CV_8U, const_cast<uint8_t*>(encoded.data()));
    const cv::Mat image = cv::imdecode(buffer, cv::IMREAD_UNCHANGED);
    return toLinear(image, transfer, image.channels() == 4 ? "straight" : "none", "embedded texture");
}

LinearImage loadMaskImage(const std::string& path) {
    const cv::Mat m = cv::imread(path, cv::IMREAD_UNCHANGED);
    if (m.empty()) throw std::runtime_error("cannot decode mask " + path);
    if (m.channels() != 1) throw std::runtime_error("a mask must have one channel (coverage): " + path);
    if (m.depth() != CV_8U && m.depth() != CV_16U) throw std::runtime_error("mask must be 8 or 16 bit: " + path);
    LinearImage out;
    out.width = m.cols;
    out.height = m.rows;
    out.channels = 1;
    out.pixels.resize(size_t(m.cols) * m.rows);
    cv::Mat f;
    m.convertTo(f, CV_32F, m.depth() == CV_8U ? 1.0 / 255 : 1.0 / 65535); // coverage: no transfer function
    for (int y = 0; y < m.rows; ++y) std::memcpy(&out.pixels[size_t(y) * m.cols], f.ptr<float>(y), size_t(m.cols) * 4);
    return out;
}

std::string sha256File(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) throw std::runtime_error("cannot read " + path);
    std::vector<char> buffer(1 << 20);
    uint8_t digest[32];
#if defined(MADOVERSE_NO_FFMPEG)
    CC_SHA256_CTX sha;
    CC_SHA256_Init(&sha);
    while (in) {
        in.read(buffer.data(), std::streamsize(buffer.size()));
        if (in.gcount() > 0) CC_SHA256_Update(&sha, buffer.data(), CC_LONG(in.gcount()));
    }
    CC_SHA256_Final(digest, &sha);
#else
    struct AVSHA* sha = av_sha_alloc();
    av_sha_init(sha, 256);
    while (in) {
        in.read(buffer.data(), std::streamsize(buffer.size()));
        if (in.gcount() > 0) av_sha_update(sha, reinterpret_cast<const uint8_t*>(buffer.data()), size_t(in.gcount()));
    }
    av_sha_final(sha, digest);
    av_free(sha);
#endif
    std::ostringstream out;
    for (uint8_t b : digest) out << std::hex << std::setw(2) << std::setfill('0') << int(b);
    return out.str();
}

// ---- content checks -------------------------------------------------------------------------

bool PackCheck::ok() const {
    for (const auto& i : issues)
        if (i.severity == "error") return false;
    return true;
}

namespace {

int64_t audioDurationNs(const std::string& path) {
#if defined(MADOVERSE_NO_FFMPEG)
    (void)path;
    return -1; // not probed (unknown)
#else
    AVFormatContext* f = nullptr;
    if (avformat_open_input(&f, path.c_str(), nullptr, nullptr) < 0) throw std::runtime_error("cannot open audio " + path);
    struct Close {
        AVFormatContext** f;
        ~Close() { avformat_close_input(f); }
    } close{&f};
    if (avformat_find_stream_info(f, nullptr) < 0) throw std::runtime_error("cannot read audio stream information " + path);
    if (av_find_best_stream(f, AVMEDIA_TYPE_AUDIO, -1, -1, nullptr, 0) < 0) throw std::runtime_error("no audio stream in " + path);
    return f->duration == AV_NOPTS_VALUE ? -1 : f->duration * 1000;
#endif
}

#if !defined(MADOVERSE_NO_FFMPEG)
std::string mapName(const std::string& tag) {
    if (tag == "tv") return "limited";
    if (tag == "pc") return "full";
    return tag;
}
#endif

// Points of a finite node in W, for the in-front-of-screen check.
std::vector<Vec3> samplePoints(const PackManifest& p, const PackNode& n, const MeshData* mesh) {
    std::vector<Vec3> out;
    if (n.geometry == "plane") {
        for (int i = 0; i <= 16; ++i)
            for (int j = 0; j <= 16; ++j) {
                const Vec3 s = n.corners[0] + (n.corners[1] - n.corners[0]) * (i / 16.0) + (n.corners[2] - n.corners[0]) * (j / 16.0);
                out.push_back(p.toWorld(s));
            }
    } else if (mesh)
        for (size_t v = 0; v + 2 < mesh->positions.size(); v += 3)
            out.push_back(p.toWorld({mesh->positions[v], mesh->positions[v + 1], mesh->positions[v + 2]}));
    return out;
}

} // namespace

PackCheck checkPackContent(const PackManifest& p, const Screens* screens) {
    PackCheck r;
    auto error = [&](const std::string& where, const std::string& what) { r.issues.push_back({"error", where, what}); };
    auto warn = [&](const std::string& where, const std::string& what) { r.issues.push_back({"warning", where, what}); };
    auto file = [&](const std::string& rel) { return p.directory.empty() ? rel : (fs::path(p.directory) / rel).string(); };
    auto exists = [&](const std::string& rel, const std::string& where) {
        if (!fs::is_regular_file(file(rel))) {
            error(where, "missing file " + rel);
            return false;
        }
        return true;
    };
    std::map<std::string, std::pair<int, int>> imageSize;
    std::map<std::string, int64_t> audioLength; // audio assets, ns
    std::map<std::string, VideoInfo> videos;
    for (const auto& a : p.assets) {
        const std::string where = "asset " + a.id;
        if (!exists(a.path, where)) continue;
        if (!a.sha256.empty()) {
            try {
                if (sha256File(file(a.path)) != a.sha256) error(where, "sha256 does not match " + a.path);
            } catch (const std::exception& e) {
                error(where, e.what());
            }
        }
        try {
            if (a.kind == "image") {
                const LinearImage img = loadColourImage(file(a.path), a.transfer, a.alpha);
                imageSize[a.id] = {img.width, img.height};
                if (a.projection == "equirectangular_360x180" && std::abs(img.width - 2 * img.height) > 1)
                    error(where, "equirectangular image must be 2:1 (" + std::to_string(img.width) + "x" + std::to_string(img.height) + ")");
                if (a.projection == "cylindrical") {
                    // x is proportional to the angle, y to tan(elevation): w / h = hfov / (2 tan(vfov / 2)).
                    const double expected = (*a.hfovDeg * M_PI / 180) / (2 * std::tan(*a.vfovDeg * M_PI / 360));
                    if (std::abs(double(img.width) / img.height / expected - 1) > 0.02)
                        warn(where, "cylindrical image " + std::to_string(img.width) + "x" + std::to_string(img.height) +
                                        " does not match hfov/vfov (expected aspect " + std::to_string(expected) + ")");
                }
                if (a.alpha == "premultiplied") {
                    // Colour above alpha means the data is not premultiplied: it would show bright or dark fringes.
                    const cv::Mat raw = cv::imread(file(a.path), cv::IMREAD_UNCHANGED);
                    size_t badPixels = 0;
                    if (raw.channels() == 4)
                        for (int y = 0; y < raw.rows; ++y)
                            for (int x = 0; x < raw.cols; ++x) {
                                const int alpha = raw.depth() == CV_8U ? raw.at<cv::Vec4b>(y, x)[3] : raw.at<cv::Vec4w>(y, x)[3] / 257;
                                for (int k = 0; k < 3; ++k) {
                                    const int c = raw.depth() == CV_8U ? raw.at<cv::Vec4b>(y, x)[k] : raw.at<cv::Vec4w>(y, x)[k] / 257;
                                    if (c > alpha + 1) {
                                        ++badPixels;
                                        break;
                                    }
                                }
                            }
                    if (badPixels) error(where, std::to_string(badPixels) + " pixels have colour above alpha: not premultiplied");
                }
            } else if (a.kind == "video") {
#if defined(MADOVERSE_NO_FFMPEG)
                throw std::runtime_error(where + ": this build reads no video (the remote renderer draws packs without video)");
#else
                VideoOptions o;
                o.loopTrimLastFrame = p.loopTrimLastFrame;
                const VideoInfo info = probeVideo(file(a.path), o);
                videos[a.id] = info;
                if (std::abs(info.loopLengthNs - p.durationNs) > 1'000'000)
                    error(where, "loop length " + std::to_string(info.loopLengthNs) + " ns does not match timeline.duration_ns " +
                                     std::to_string(p.durationNs) + (p.loopTrimLastFrame ? " (last frame trimmed)" : ""));
                if (a.projection == "equirectangular_360x180" && std::abs(info.displayAspect - 2.0) > 0.01)
                    error(where, "equirectangular video must be 2:1");
                if (!a.matrix.empty() && a.matrix != info.matrix) error(where, "matrix " + a.matrix + " but the stream says " + info.matrix);
                if (!a.range.empty() && a.range != mapName(info.range)) error(where, "range " + a.range + " but the stream says " + info.range);
                if (!a.primaries.empty() && a.primaries != info.primaries)
                    error(where, "color_primaries " + a.primaries + " but the stream says " + info.primaries);
                if (!a.transfer.empty() && a.transfer != info.transfer) error(where, "transfer " + a.transfer + " but the stream says " + info.transfer);
                for (const auto& w : info.warnings) warn(where, w);
#endif
            } else {
                const int64_t d = audioDurationNs(file(a.path));
                if (p.soundFile.empty() && d >= 0 && d + 1'000'000 < p.durationNs)
                    warn(where, "audio is shorter than the timeline (silence until the loop restarts)");
                if (d >= 0) audioLength[a.id] = d;
            }
        } catch (const std::exception& e) {
            error(where, e.what());
        }
    }
    // Combined assets share the timeline: identical frame intervals (offsets are 0 in this version).
    for (const auto& n : p.nodes) {
        if (n.matteAssetId.empty()) continue;
        const auto a = videos.find(n.assetId), m = videos.find(n.matteAssetId);
        if (a == videos.end() || m == videos.end()) continue;
        if (a->second.startsNs != m->second.startsNs || a->second.endNs != m->second.endNs)
            error("node " + n.id, "matte " + n.matteAssetId + " is not frame-aligned with " + n.assetId + " on the common timeline");
        if (a->second.width != m->second.width || a->second.height != m->second.height || a->second.rotationDegrees != m->second.rotationDegrees)
            error("node " + n.id, "matte and video differ in size or rotation");
    }
    double inpaintCovered = 0, outpaintCovered = 0, maskArea = 0;
    for (const auto& n : p.nodes) {
        const std::string where = "node " + n.id;
        std::optional<MeshData> mesh;
        if (n.geometry == "mesh" && exists(n.mesh, where)) {
            try {
                mesh = fs::path(n.mesh).extension() == ".glb" ? loadGlb(file(n.mesh)) : loadMeshFile(file(n.mesh));
                size_t degenerate = 0;
                for (size_t t = 0; t + 2 < mesh->indices.size(); t += 3) {
                    auto v = [&](uint32_t i) { return Vec3{mesh->positions[3 * i], mesh->positions[3 * i + 1], mesh->positions[3 * i + 2]}; };
                    const Vec3 a = v(mesh->indices[t]), b = v(mesh->indices[t + 1]), c = v(mesh->indices[t + 2]);
                    if (lengthOf(portal::cross(b - a, c - a)) < 1e-12) ++degenerate;
                }
                if (degenerate) warn(where, std::to_string(degenerate) + " degenerate triangles");
                if (fs::path(n.mesh).extension() == ".mesh") {
                    double limitU = 1, limitV = 1;
                    if (n.uvSpace == "video") {
                        const std::string vid = videos.count(n.assetId) ? n.assetId : n.dynamicAssetId;
                        if (videos.count(vid)) {
                            const auto& vi = videos.at(vid);
                            const bool turned = vi.rotationDegrees % 180 != 0;
                            limitU = turned ? vi.height : vi.width;
                            limitV = turned ? vi.width : vi.height;
                        }
                        if (n.plateRectPx) {
                            limitU = std::max(limitU, (*n.plateRectPx)[2]);
                            limitV = std::max(limitV, (*n.plateRectPx)[3]);
                        }
                    }
                    size_t outside = 0;
                    const double lowU = n.plateRectPx ? std::min(0.0, (*n.plateRectPx)[0]) : 0, lowV = n.plateRectPx ? std::min(0.0, (*n.plateRectPx)[1]) : 0;
                    for (size_t k = 0; k + 1 < mesh->uvs.size(); k += 2)
                        if (mesh->uvs[k] < lowU - 0.01 * limitU || mesh->uvs[k] > limitU * 1.01 || mesh->uvs[k + 1] < lowV - 0.01 * limitV ||
                            mesh->uvs[k + 1] > limitV * 1.01)
                            ++outside;
                    if (outside) error(where, std::to_string(outside) + " uv coordinates outside the textured area");
                }
            } catch (const std::exception& e) {
                error(where, e.what());
            }
        }
        // Masks share the plate rectangle: same size as the plate image. Fill and extrapolation
        // are counted over the plate's visible pixels (alpha > 0; all of an opaque plate).
        const auto plate = imageSize.find(n.assetId);
        std::vector<uint8_t> visible;
        if (const PackAsset* a = p.asset(n.assetId); a && a->kind == "image" && a->alpha != "none" && (!n.inpaintMask.empty() || !n.outpaintMask.empty())) {
            try {
                const LinearImage img = loadColourImage(file(a->path), a->transfer, a->alpha);
                for (size_t k = 3; k < img.pixels.size(); k += 4) visible.push_back(img.pixels[k] > 0.5f / 255 ? 1 : 0);
            } catch (const std::exception&) {
                visible.clear(); // reported with the asset
            }
        }
        for (const auto& [kind, path] : {std::pair{"dynamic_mask", n.dynamicMask}, std::pair{"inpaint_mask", n.inpaintMask},
                                         std::pair{"outpaint_mask", n.outpaintMask}, std::pair{"alpha_mask", n.alphaMask}}) {
            if (path.empty() || !exists(path, where)) continue;
            try {
                const LinearImage m = loadMaskImage(file(path));
                if (plate != imageSize.end() && (m.width != plate->second.first || m.height != plate->second.second))
                    error(where, std::string(kind) + " size differs from the plate");
                const bool weighted = visible.size() == m.pixels.size();
                if (std::string(kind) == "alpha_mask") continue;
                if (std::string(kind) != "dynamic_mask") {
                    double sum = 0;
                    for (size_t k = 0; k < m.pixels.size(); ++k) sum += weighted && !visible[k] ? 0 : m.pixels[k];
                    (std::string(kind) == "inpaint_mask" ? inpaintCovered : outpaintCovered) += sum;
                }
                if (std::string(kind) == "inpaint_mask" || (n.inpaintMask.empty() && std::string(kind) == "outpaint_mask"))
                    maskArea += weighted ? double(std::count(visible.begin(), visible.end(), uint8_t(1))) : double(m.width) * m.height;
            } catch (const std::exception& e) {
                error(where, e.what());
            }
        }
        if (plate != imageSize.end() && n.opaque && n.dynamicAssetId.empty()) {
            const PackAsset* a = p.asset(n.assetId);
            if (a && a->alpha != "none") {
                const LinearImage img = loadColourImage(file(a->path), a->transfer, a->alpha);
                size_t clear = 0;
                for (size_t k = 3; k < img.pixels.size(); k += 4)
                    if (img.pixels[k] < 0.999f) ++clear;
                if (clear) warn(where, "opaque layer whose plate has " + std::to_string(clear) + " transparent pixels (drawn opaque)");
            }
        }
        // Geometry in front of a screen would be cut by the near plane (SPEC 6.2, 8.3).
        if (screens && n.geometry != "infinite_direction_background" && !n.screenClipped) {
            const Vec3 eye = center(p.supportedEyeVolume);
            size_t inFront = 0;
            std::string where2;
            for (const Vec3& w : samplePoints(p, n, mesh ? &*mesh : nullptr))
                for (const auto& s : screens->layout.surfaces) {
                    if (!s.enabled) continue;
                    const SurfaceFrame f = surfaceFrame(s);
                    const double d = portal::dot(w - f.origin, f.normal), de = portal::dot(eye - f.origin, f.normal);
                    if (d <= 0.001 || de <= 0 || d >= de) continue;
                    const Vec3 hit = eye + (w - eye) * (de / (de - d)); // the ray from the eye through w meets the screen plane
                    const double u = portal::dot(hit - f.origin, f.axisR) / f.widthM, v = portal::dot(hit - f.origin, f.axisU) / f.heightM;
                    if (u >= 0 && u <= 1 && v >= 0 && v <= 1) {
                        ++inFront;
                        where2 = s.id;
                    }
                }
            if (inFront) error(where, std::to_string(inFront) + " sampled points lie in front of surface " + where2 + " (cut by the screen plane)");
        }
    }
    if (maskArea > 0) {
        r.measured["inpainted_ratio"] = inpaintCovered / maskArea;
        r.measured["outpainted_ratio"] = outpaintCovered / maskArea;
        for (const char* k : {"inpainted_ratio", "outpainted_ratio"}) {
            const auto q = p.qualityNumbers.find(k);
            if (q != p.qualityNumbers.end() && std::abs(q->second - r.measured[k]) > 0.01)
                error("quality." + std::string(k), "declared " + std::to_string(q->second) + " but the masks give " + std::to_string(r.measured[k]));
        }
    }
    // Motion (SPEC 6.5, 6.7): the file, its references, its masks (the plate's size) and the patch rectangles.
    if (!p.motionFile.empty() && exists(p.motionFile, "motion_file")) {
        try {
            const MotionSpec motion = loadMotion(file(p.motionFile));
            checkMotionReferences(motion, p);
            for (const auto& e : motion.effects) {
                const std::string where = "motion " + e.id;
                std::string plateId;
                for (const auto& n : p.nodes)
                    if (n.id == e.node) plateId = n.assetId;
                const auto plate = imageSize.find(plateId);
                if (!e.mask.empty() && exists(e.mask, where)) {
                    const LinearImage m = loadMaskImage(file(e.mask));
                    if (plate != imageSize.end() && (m.width != plate->second.first || m.height != plate->second.second))
                        error(where, "mask size differs from the plate of node " + e.node);
                }
                if (e.type == MotionType::videoPatch && plate != imageSize.end() &&
                    (e.rectPx[2] > plate->second.first || e.rectPx[3] > plate->second.second))
                    error(where, "rect_px reaches outside the plate");
            }
            r.measured["motion_effects"] = double(motion.effects.size());
        } catch (const std::exception& e) {
            error("motion_file", e.what());
        }
    }
    // Sound (SPEC 6.5, 6.8): the file, its references, and lengths the mixer can use (a bed loops
    // with a 0.5 s crossfade, so it needs 2 s; a point sound plays once, at most 30 s).
    if (!p.soundFile.empty() && exists(p.soundFile, "sound_file")) {
        try {
            const SoundSpec sound = loadSound(file(p.soundFile));
            std::optional<MotionSpec> motion;
            if (!p.motionFile.empty() && fs::exists(file(p.motionFile))) motion = loadMotion(file(p.motionFile));
            checkSoundReferences(sound, p, motion ? &*motion : nullptr);
            for (const auto& b : sound.beds) {
                const auto d = audioLength.find(b.assetId);
                if (d != audioLength.end() && d->second < 2'000'000'000) error("sound bed " + b.id, "a bed needs at least 2 s to loop");
            }
            for (const auto& s : sound.points)
                for (const auto& id : s.assetIds) {
                    const auto d = audioLength.find(id);
                    if (d != audioLength.end() && d->second > 30'000'000'000) error("sound point " + s.id, "asset " + id + " is longer than 30 s");
                }
            for (const auto& c : sound.cues)
                for (const auto& id : c.assetIds) {
                    const auto d = audioLength.find(id);
                    if (d != audioLength.end() && d->second > 30'000'000'000) error("sound cue " + c.id, "asset " + id + " is longer than 30 s");
                }
            r.measured["sound_beds"] = double(sound.beds.size());
            r.measured["sound_point_sources"] = double(sound.points.size());
            if (!sound.cues.empty()) r.measured["sound_cues"] = double(sound.cues.size());
        } catch (const std::exception& e) {
            error("sound_file", e.what());
        }
    }
    // The stereo mode's game (SPEC 6.10): the file is there. Its contents, references and geometry are
    // checked by checkTrickPack (trick_pack.hpp), which --validate-pack runs with the screens.
    if (!p.experience.gameFile.empty()) exists(p.experience.gameFile, "experience.game_file");
    // Provenance (SPEC 15.5, F47): imported and generated packs must say where the material came from.
    if (p.origin != "authored") {
        if (p.provenanceFile.empty()) error("provenance_file", "required for " + p.origin + " packs");
        else if (exists(p.provenanceFile, "provenance_file")) {
            try {
                std::ifstream in(file(p.provenanceFile));
                std::ostringstream all;
                all << in.rdbuf();
                const Json prov = Json::parse(all.str());
                const Json* sources = prov.isObject() ? prov.find("sources") : nullptr;
                if (!sources || !sources->isArray() || sources->items().empty()) error("provenance", "\"sources\" must list the material");
                else
                    for (size_t i = 0; i < sources->items().size(); ++i) {
                        const Json& s = sources->items()[i];
                        const std::string where = "provenance.sources[" + std::to_string(i) + "]";
                        if (!s.isObject()) {
                            error(where, "expected an object");
                            continue;
                        }
                        const std::vector<const char*> required =
                            p.origin == "imported" ? std::vector<const char*>{"origin", "rights_confirmed", "rights_confirmed_on", "license", "sha256"}
                                                   : std::vector<const char*>{"origin", "provider", "model_id", "created_at"};
                        for (const char* k : required)
                            if (!s.find(k)) error(where, std::string("missing \"") + k + "\"");
                        if (p.origin == "imported") {
                            if (const Json* c = s.find("rights_confirmed"); c && !(c->isBool() && c->boolean()))
                                error(where, "rights_confirmed must be true");
                            if (!s.find("author") && !s.find("url")) error(where, "needs \"author\" or \"url\"");
                        }
                    }
            } catch (const std::exception& e) {
                error("provenance", e.what());
            }
        }
    }
    return r;
}

// ---- eye points -----------------------------------------------------------------------------

std::vector<std::pair<std::string, Vec3>> eyePointsP7(const EyeBox& b) {
    const Vec3 c = center(b);
    return {{"center", c},
            {"upper_left", {b.min.x, b.max.y, c.z}},
            {"upper_right", {b.max.x, b.max.y, c.z}},
            {"lower_left", {b.min.x, b.min.y, c.z}},
            {"lower_right", {b.max.x, b.min.y, c.z}},
            {"near_center", {c.x, c.y, b.min.z}},
            {"far_center", {c.x, c.y, b.max.z}}};
}

std::vector<std::pair<std::string, Vec3>> eyePointsP15(const EyeBox& b) {
    const Vec3 c = center(b);
    std::vector<std::pair<std::string, Vec3>> out{{"center", c}};
    for (int i = 0; i < 8; ++i)
        out.push_back({"corner" + std::to_string(i), {i & 1 ? b.max.x : b.min.x, i & 2 ? b.max.y : b.min.y, i & 4 ? b.max.z : b.min.z}});
    out.push_back({"face_x_min", {b.min.x, c.y, c.z}});
    out.push_back({"face_x_max", {b.max.x, c.y, c.z}});
    out.push_back({"face_y_min", {c.x, b.min.y, c.z}});
    out.push_back({"face_y_max", {c.x, b.max.y, c.z}});
    out.push_back({"face_z_min", {c.x, c.y, b.min.z}});
    out.push_back({"face_z_max", {c.x, c.y, b.max.z}});
    return out;
}

// ---- library --------------------------------------------------------------------------------

namespace {

struct LibraryMeta {
    bool trashed = false, favourite = false;
    std::vector<std::string> tags;
    int order = 0;
    bool placeSet = false; // library.json says where (or, with null, that there is no place)
    std::optional<ScenePlace> place;
};

// The provenance's "place" of a pack version (the default when library.json says nothing).
std::optional<ScenePlace> provenancePlace(const fs::path& versionDir, const std::string& provenanceFile) {
    if (provenanceFile.empty()) return std::nullopt;
    std::ifstream in(versionDir / provenanceFile, std::ios::binary);
    if (!in) return std::nullopt;
    std::string text(1u << 20, '\0'); // a provenance is small; more is not read
    in.read(text.data(), std::streamsize(text.size()));
    text.resize(size_t(in.gcount()));
    try {
        const Json j = Json::parse(text);
        if (const Json* v = j.isObject() ? j.find("place") : nullptr) return parseScenePlace(*v, "authored");
    } catch (const std::exception&) {
        // An unreadable provenance gives no place (the content check reports it).
    }
    return std::nullopt;
}

LibraryMeta readMeta(const fs::path& packDir) {
    LibraryMeta m;
    std::ifstream in(packDir / "library.json");
    if (!in) return m;
    std::ostringstream all;
    all << in.rdbuf();
    try {
        const Json j = Json::parse(all.str());
        if (const Json* v = j.find("trashed_at")) m.trashed = !v->isNull();
        if (const Json* v = j.find("favorite"); v && v->isBool()) m.favourite = v->boolean();
        if (const Json* v = j.find("order"); v && v->isNumber()) m.order = int(v->number());
        if (const Json* v = j.find("tags"); v && v->isArray())
            for (const auto& t : v->items())
                if (t.isString()) m.tags.push_back(t.string());
        if (const Json* v = j.find("place")) { // null: removed; a bad place is as if not there
            if (v->isNull()) m.placeSet = true;
            else if ((m.place = parseScenePlace(*v, "manual"))) m.placeSet = true;
        }
    } catch (const std::exception&) {
        // Unreadable metadata hides nothing: the pack stays listed without tags.
    }
    return m;
}

} // namespace

std::optional<ScenePlace> parseScenePlace(const Json& value, const std::string& source, std::string* problem) {
    auto fail = [&](const std::string& why) -> std::optional<ScenePlace> {
        if (problem) *problem = why;
        return std::nullopt;
    };
    if (!value.isObject()) return fail("a place must be an object");
    for (const auto& [key, v] : value.members()) {
        (void)v;
        if (key != "lat" && key != "lon" && key != "source") return fail("unknown key in a place: " + key);
    }
    const Json* lat = value.find("lat");
    const Json* lon = value.find("lon");
    const Json* from = value.find("source");
    if (!lat || !lon || !lat->isNumber() || !lon->isNumber()) return fail("a place needs the numbers lat and lon");
    if (!(lat->number() >= -90 && lat->number() <= 90) || !(lon->number() >= -180 && lon->number() <= 180))
        return fail("a place's lat must be within -90..90 and its lon within -180..180");
    if (!from || !from->isString() || from->string() != source) return fail("a place's source must be \"" + source + "\"");
    return ScenePlace{lat->number(), lon->number(), source};
}

std::map<std::string, bool> readPackSwitches(const std::string& packDirectory) {
    std::map<std::string, bool> out;
    std::ifstream in(fs::path(packDirectory) / "library.json");
    if (!in) return out;
    std::ostringstream all;
    all << in.rdbuf();
    try {
        const Json j = Json::parse(all.str());
        if (const Json* v = j.isObject() ? j.find("switches") : nullptr; v && v->isObject())
            for (const auto& [id, on] : v->members())
                if (on.isBool()) out[id] = on.boolean();
    } catch (const std::exception&) {
        // Unreadable metadata changes nothing: the pack plays as made.
    }
    return out;
}

std::vector<LibraryEntry> scanLibrary(const std::string& root) {
    std::vector<LibraryEntry> out;
    std::error_code ec;
    if (!fs::is_directory(root, ec)) return out;
    for (const auto& packDir : fs::directory_iterator(root, ec)) {
        const std::string name = packDir.path().filename().string();
        if (!packDir.is_directory() || name.empty() || name[0] == '.') continue; // .staging and other private areas
        const LibraryMeta meta = readMeta(packDir.path());
        if (meta.trashed) continue;
        uint64_t best = 0;
        fs::path bestDir;
        for (const auto& v : fs::directory_iterator(packDir.path(), ec)) {
            const std::string vn = v.path().filename().string();
            if (!v.is_directory() || !std::regex_match(vn, std::regex("[1-9][0-9]{0,8}"))) continue;
            if (std::stoull(vn) > best && fs::is_regular_file(v.path() / "manifest.json")) {
                best = std::stoull(vn);
                bestDir = v.path();
            }
        }
        if (!best) continue;
        LibraryEntry e;
        e.packId = name;
        e.version = best;
        e.directory = bestDir.string();
        e.favourite = meta.favourite;
        e.tags = meta.tags;
        e.order = meta.order;
        try {
            const PackManifest m = loadPackManifest(e.directory);
            if (m.id != name || m.version != best) e.problem = "manifest id/version differ from the library path";
            e.title = m.title.empty() ? m.id : m.title;
            e.representation = m.representation;
            e.depthLevel = m.depthLevel;
            e.origin = m.origin;
            e.experience = m.experience.mode;
            if (!meta.placeSet) e.place = provenancePlace(bestDir, m.provenanceFile);
        } catch (const std::exception& ex) {
            e.problem = ex.what();
        }
        if (meta.placeSet) e.place = meta.place;
        out.push_back(std::move(e));
    }
    std::sort(out.begin(), out.end(), [](const LibraryEntry& a, const LibraryEntry& b) {
        return std::tie(a.order, a.packId) < std::tie(b.order, b.packId);
    });
    return out;
}

std::optional<LibraryEntry> findLibraryPack(const std::string& root, const std::string& packId, uint64_t version) {
    for (auto& e : scanLibrary(root))
        if (e.packId == packId) {
            if (version == 0 || version == e.version) return e;
            // An older version is still activatable when it exists and is not trashed.
            const fs::path dir = fs::path(root) / packId / std::to_string(version);
            if (fs::is_regular_file(dir / "manifest.json")) {
                e.version = version;
                e.directory = dir.string();
                e.problem.clear();
                try { // that version's own mode (SPEC 6.9: switching is refused across modes)
                    e.experience = loadPackManifest(e.directory).experience.mode;
                } catch (const std::exception& ex) {
                    e.problem = ex.what();
                }
                return e;
            }
        }
    return std::nullopt;
}

PackManifest planarVideoPack(const Screens& screens, const std::string& videoPath, double displayAspect, const std::string& audioPath,
                             int64_t durationNs, bool loop, double distanceM, double fill) {
    if (!(displayAspect > 0 && distanceM > 0 && fill > 0)) throw std::invalid_argument("invalid video plane parameters");
    const Surface* anchor = findSurface(screens, screens.anchorSurfaceId);
    if (!anchor)
        for (const auto& s : screens.layout.surfaces)
            if (s.enabled) {
                anchor = &s;
                break;
            }
    if (!anchor) throw std::runtime_error("no surface for the video plane");
    const SurfaceFrame f = surfaceFrame(*anchor);
    const Vec3 middle = f.origin + f.axisR * (f.widthM / 2) + f.axisU * (f.heightM / 2);
    const Vec3 eye = screens.layout.referenceEye;
    const double eyeDistance = portal::dot(eye - middle, f.normal);
    if (!(eyeDistance > 0)) throw std::runtime_error("the reference eye is behind the anchor surface");
    // Parallel to the anchor, distanceM behind it, `fill` times as wide as the anchor seen from
    // the reference eye; the displayed aspect sets the height.
    const double k = (eyeDistance + distanceM) / eyeDistance;
    const Vec3 c = eye + (middle - eye) * k;
    const double w = f.widthM * k * fill, h = w / displayAspect;
    PackManifest p;
    p.id = "video_plane";
    p.title = fs::path(videoPath).filename().string();
    p.version = 1;
    p.representation = "planar_video";
    p.depthLevel = "D0";
    p.origin = "authored";
    p.supportedEyeVolume = screens.hasObservationVolume ? screens.observationVolume
                                                        : EyeBox{eye - Vec3{0.2, 0.15, 0.3}, eye + Vec3{0.2, 0.15, 0.3}};
    p.hasTimeline = true;
    p.durationNs = durationNs;
    p.loop = loop;
    PackAsset video;
    video.id = "video";
    video.kind = "video";
    video.path = videoPath;
    p.assets.push_back(video);
    if (!audioPath.empty()) {
        PackAsset audio;
        audio.id = "audio";
        audio.kind = "audio";
        audio.path = audioPath;
        p.assets.push_back(audio);
    }
    PackNode n;
    n.id = "video_plane";
    n.geometry = "plane";
    n.assetId = "video";
    n.corners = {c - f.axisR * (w / 2) - f.axisU * (h / 2), c + f.axisR * (w / 2) - f.axisU * (h / 2), c - f.axisR * (w / 2) + f.axisU * (h / 2)};
    p.nodes.push_back(n);
    return p;
}

} // namespace madoverse
