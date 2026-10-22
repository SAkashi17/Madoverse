#pragma once

// A scene prepared on the CPU for the renderer (SPEC 7.1 SceneProvider, 12.1-12.3): every
// geometry already in W, every image already linear premultiplied light (masks as coverage),
// every video bound to the textures it feeds. Built off the render thread; the renderer only
// uploads it (in time-bounded steps) and draws it.
#include "madoverse/motion.hpp"
#include "madoverse/pack.hpp"
#include "madoverse/video.hpp"

#include <array>
#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace madoverse {

struct PreparedTexture {
    std::string id;
    int width = 0, height = 0;        // level 0
    bool coverage = false;            // one channel (mask), else RGBA premultiplied
    bool wrapU = false;               // equirectangular: repeats around the azimuth
    // The whole mip chain as IEEE half floats, row 0 = top, built here from linear premultiplied
    // light (2x2 box filter), so the render thread only uploads rows and never generates mipmaps.
    struct Level {
        int width = 0, height = 0;
        std::vector<uint16_t> halfs;
    };
    std::vector<Level> levels;
};

// A linear premultiplied texture fed by video: one video, optionally with a matte video.
struct PreparedVideoBinding {
    std::string id, videoAssetId, matteAssetId;
    int width = 0, height = 0;        // coded size
    int quarterTurns = 0;             // clockwise display rotation / 90
    std::string transfer = "bt1886";  // bt1886 | srgb
    bool wrapU = false;
};

struct PreparedNode {
    std::string id;
    bool background = false, opaque = true;
    std::vector<float> vertices;      // per vertex: x y z (W), u v (node uv space), r g b a (linear, straight)
    std::vector<uint32_t> indices;
    // Texture references by id (empty: none). Main: an image or a video binding.
    std::string mainTexture, mainBinding, maskTexture, dynamicBinding;
    // texcoord = (uv - xy) * zw before the display rotation of video bindings.
    std::array<float, 4> mainTransform{0, 0, 1, 1}, maskTransform{0, 0, 1, 1}, dynamicTransform{0, 0, 1, 1};
    Vec3 centroid;                    // for back-to-front sorting of transparent nodes
    Vec3 boundsMin, boundsMax;        // of the vertices (W)
    bool grabbable = false;           // the pack's grabbable: moved by the Window's hand interaction
    std::array<float, 9> worldToSource{1, 0, 0, 0, 1, 0, 0, 0, 1}; // background: W direction -> S (row-major)
    std::string alphaMaskTexture;     // v3 alpha_mask: coverage multiplying the main image
    // Procedural motion (SPEC 6.7): the ids of the effects drawn on this node in slot order and
    // their mask textures (empty: the whole node). A mist node is a plane made for its effect.
    std::vector<std::string> effectIds;
    std::array<std::string, kMaxEffectsPerNode> effectMasks{};
    bool mist = false;
};

struct PreparedScene {
    std::string packId, depthLevel, representation;
    uint64_t version = 0;
    std::vector<PreparedTexture> textures;
    std::vector<PreparedVideoBinding> bindings;
    std::map<std::string, std::pair<int, int>> videoSizes; // video asset id -> coded size (raw upload textures)
    std::vector<PreparedNode> nodes;
    // Procedural motion: the parsed motion.json (null: none), the background node whose sky
    // drifts and its mask, and where particles are placed around (S origin = the reference eye).
    std::shared_ptr<const MotionSpec> motion;
    std::string backgroundNodeId, backgroundSkyMask;
    Vec3 motionOrigin{};
    uint64_t gpuBytes() const;        // estimate of the GPU memory the renderer will own for it
};

// Loads and converts every file of the pack. videos: the probed info of each video asset (from
// the playback session, so sizes and rotations agree). Throws on any unreadable input.
PreparedScene prepareScene(const PackManifest& pack, const std::map<std::string, VideoInfo>& videos);

uint16_t toHalf(float value);

} // namespace madoverse
