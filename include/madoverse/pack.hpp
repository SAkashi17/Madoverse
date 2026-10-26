#pragma once

// Scene packs (SPEC chapter 6, F13, F14, F18, F19, F43): the manifest v2/v3 data contract between
// Studio and the Window, its static checks (validate-content), the CPU side of loading
// (images to linear premultiplied light, masks as coverage, meshes and minimal GLB into W),
// the read-only library, and the eye point sets P7 / P15. The format is documented in
// docs/madoverse/pack-format.md and schemas/manifest-v2.schema.json.
#include "madoverse/geometry.hpp"
#include "madoverse/mode.hpp"

#include <array>
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace madoverse {

struct PackAsset {
    std::string id, kind;            // kind: video | audio | image
    std::string path;                // relative to the pack directory
    std::string sha256;              // optional; checked when given
    int64_t timelineOffsetNs = 0;    // video / audio: must be 0 in this version
    std::string alpha = "none";      // image: none | straight | premultiplied; video: none
    std::string transfer;            // image: srgb (default) | linear; video: tag to compare (optional)
    std::string projection = "planar"; // planar | equirectangular_360x180 | cylindrical (v3)
    std::optional<double> hfovDeg, vfovDeg; // cylindrical: the image's horizontal and vertical field of view
    std::string matrix, range, primaries; // video tags to compare with the stream (optional)
};

struct PackNode {
    std::string id, geometry;        // plane | mesh | infinite_direction_background
    std::string assetId;             // main texture (image or video); empty for a GLB mesh
    std::string mesh;                // mesh path (.mesh or .glb)
    std::array<Vec3, 3> corners{};   // plane: bottom-left, bottom-right, top-left in S
    std::string uvSpace = "unit";    // unit (0..1 over the main asset) | video (display pixels of uvVideo)
    std::array<double, 4> uvRect{0, 0, 1, 1}; // plane: u0 v0 (top-left) u1 v1 (bottom-right) in uvSpace
    std::optional<std::array<double, 4>> plateRectPx; // image plate in video pixel space (uvSpace video)
    std::string dynamicMask, dynamicAssetId; // mix(plate, video, mask) in linear light (SPEC 12.2)
    std::string matteAssetId;        // video whose luma is the coverage of the main video
    std::string inpaintMask, outpaintMask; // quality bookkeeping (same rectangle as the plate)
    std::string alphaMask;           // v3: coverage of the main image from a mask (a shared plate cut into layers)
    bool opaque = true;
    // Continues in front of the screen on purpose and is cut by the screen plane (a miniature's box,
    // which must reach the screen's edges however far the scene is turned for the lid, 2026-10-22):
    // the check for geometry in front of a screen leaves it out.
    bool screenClipped = false;
    // The viewer may take hold of it with a hand and move it (2026-10-22; the Window's hand interaction).
    bool grabbable = false;
};

struct PackManifest {
    int schemaVersion = 2;            // 2, 3 or 4 (SPEC 6.4: 3 adds image-based D2, motion and sound; 4 the experience mode, 6.9)
    std::string id, title;
    uint64_t version = 0;
    std::string representation, depthLevel, origin;
    std::array<double, 16> tws{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1}; // row-major T_W_S
    double scale = 1;                 // uniform scale of T_W_S
    std::optional<double> hfovDeg;
    std::string hfovSource;
    EyeBox supportedEyeVolume{};
    std::optional<std::string> eyeZMode; // fixed | smoothed | tracked (SPEC 6.4, 10.6); unset: from the geometry
    double screenTiltDeg = 0;         // how far back the anchor screen leaned for T_W_S (0: upright; runtime screen_tilt)
    // false: never turned for the lid (drawn as through an upright window). v2/v3 default true; v4 default
    // false (the window mode, SPEC 6.9; the stereo mode never turns).
    bool turnWithLid = true;
    // v4 "experience" (SPEC 6.9); v2 and v3: the window mode.
    PackExperience experience;
    bool hasTimeline = false;
    int64_t durationNs = 0;
    bool loop = true, loopTrimLastFrame = false;
    int64_t loopCrossfadeNs = 0;
    std::vector<PackAsset> assets;
    std::vector<PackNode> nodes;
    std::map<std::string, double> qualityNumbers;   // coverage_ratio, inpainted_ratio, ...
    std::string scaleSource;
    std::vector<std::string> approximations;
    std::string provenanceFile;
    // The user's On/Off of effects and sound sources by id (library.json "switches", SPEC 5.9 step
    // 6), applied over motion.json and sound.json when the pack is shown. Not part of the manifest.
    std::map<std::string, bool> switches;
    std::string motionFile, soundFile; // v3: motion.json (SPEC 6.7), sound.json (6.8)
    std::string directory;            // where it was read from

    const PackAsset* asset(const std::string& id) const;
    Vec3 toWorld(const Vec3& s) const;      // T_W_S applied once (SPEC 6.2)
    Vec3 directionToWorld(const Vec3& s) const;
    Vec3 directionToSource(const Vec3& w) const;
    bool depthWindow() const { return depthLevel == "D2" || depthLevel == "D3"; } // F14
};

// Parses and checks the manifest itself (types, enums, ids, references, T_W_S, eyebox,
// timeline). Throws with the JSON path of the first problem. Files are not opened.
PackManifest parsePackManifest(const std::string& jsonText, const std::string& directory);
PackManifest loadPackManifest(const std::string& packDirectory);

// Triangle meshes in S (.mesh: "MDVMESH1", counts, float32 xyz, float32 uv, uint32 indices).
struct MeshData {
    std::vector<float> positions;     // xyz per vertex
    std::vector<float> uvs;           // uv per vertex (node uv space)
    std::vector<float> colours;       // rgba per vertex, linear (GLB COLOR_0 x baseColorFactor); empty for .mesh
    std::vector<uint32_t> indices;
    std::string baseColourImage;      // GLB: encoded base colour texture (PNG/JPEG bytes), sRGB
};
MeshData loadMeshFile(const std::string& path);
MeshData loadGlb(const std::string& path);
void writeMeshFile(const std::string& path, const MeshData& mesh); // tools and tests
// A GLB with one node (translation) and one triangle primitive: POSITION, COLOR_0 (when the mesh
// has colours) and uint32 indices. For tools and tests; no textures.
void writeGlb(const std::string& path, const MeshData& mesh, const Vec3& translation);

// A decoded image as linear light. Colour images: premultiplied RGBA (SPEC 12.3); masks:
// coverage in [0,1] without any transfer function.
struct LinearImage {
    int width = 0, height = 0, channels = 4;  // 4: RGBA premultiplied, 1: coverage
    std::vector<float> pixels;                // row 0 = top
};
LinearImage loadColourImage(const std::string& path, const std::string& transfer, const std::string& alpha);
LinearImage loadMaskImage(const std::string& path);
LinearImage decodeColourImage(const std::vector<uint8_t>& encoded, const std::string& transfer); // GLB textures

// Static content checks of a pack directory (SPEC 6.5) that need no GPU: files, hashes, sizes,
// image projections, meshes (finite, indices, UVs), video frame tables, RGB/matte alignment,
// timeline vs loop length, geometry in front of the screens, quality numbers vs masks,
// provenance fields. The coverage check from P15 needs the renderer (madoverse-window --validate-pack).
struct PackIssue {
    std::string severity; // error | warning
    std::string where, message;
};
struct PackCheck {
    std::vector<PackIssue> issues;
    bool ok() const;
    std::map<std::string, double> measured; // e.g. inpainted_ratio from the masks
};
PackCheck checkPackContent(const PackManifest& pack, const Screens* screens);

// Eye point sets (SPEC 6.3) inside a volume: P7 (centre, 4 corners at the centre depth, nearest
// and farthest centre along W z) and P15 (centre, 8 corners, 6 face centres).
std::vector<std::pair<std::string, Vec3>> eyePointsP7(const EyeBox& box);
std::vector<std::pair<std::string, Vec3>> eyePointsP15(const EyeBox& box);

// A scene's place on the library's globe (Madoverse.app, ui-design-brief.md 6 C): library.json's
// "place", set by the user (source "manual"; null: the user removed it), or when library.json says
// nothing, the pack's provenance "place" (source "authored": the window mode's landscapes). A place is
// personal: it is never logged.
struct ScenePlace {
    double lat = 0, lon = 0; // degrees, -90..90 and -180..180
    std::string source;      // manual | authored
};
class Json;
// {"lat", "lon", "source"} with that source: the place, or nullopt with the reason in *problem.
std::optional<ScenePlace> parseScenePlace(const Json& value, const std::string& source, std::string* problem = nullptr);

// The read-only library (SPEC 7.2): <root>/<packId>/<version>/manifest.json. ".staging" and
// other dot directories are ignored; <root>/<packId>/library.json (written by Studio) may mark
// a pack trashed, favourite, tagged, ordered or placed.
struct LibraryEntry {
    std::string packId, title, representation, depthLevel, origin, directory;
    std::string experience;           // the pack's mode, window | stereo (SPEC 6.9); empty when unreadable
    uint64_t version = 0;
    bool favourite = false;
    std::vector<std::string> tags;
    int order = 0;
    std::optional<ScenePlace> place;  // none: a scene without a place
    std::string problem;              // manifest unreadable: listed with the reason, not activatable
};
std::vector<LibraryEntry> scanLibrary(const std::string& root); // newest version per pack, trashed excluded
// library.json's "switches" of a pack directory (<library>/<pack>), empty when none or unreadable.
std::map<std::string, bool> readPackSwitches(const std::string& packDirectory);
std::optional<LibraryEntry> findLibraryPack(const std::string& root, const std::string& packId, uint64_t version = 0);

// A planar_video (D0) pack in memory for a single video (M4's --video): one plane behind the
// anchor surface, optional ambient audio. Absolute paths; directory empty.
PackManifest planarVideoPack(const Screens& screens, const std::string& videoPath, double displayAspect, const std::string& audioPath,
                             int64_t durationNs, bool loop, double distanceM, double fill);

std::string sha256File(const std::string& path);

} // namespace madoverse
