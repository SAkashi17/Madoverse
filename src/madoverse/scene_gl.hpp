#pragma once

// GPU resources and drawing of one prepared scene (internal to the raster renderer; every call
// on the thread that owns the OpenGL context). SPEC 12.1-12.3.
#include "madoverse/scene.hpp"

#include "madoverse/gl.hpp"

#include <array>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace madoverse {

struct ScenePrograms {
    // nodeCoverage: the node shader for the coverage pass, which also pushes back faces slightly
    // back in depth so a closed mesh's back faces lose depth ties along its silhouette.
    GLuint node = 0, nodeCoverage = 0, background = 0, linearize = 0, emptyVao = 0;
    struct NodeUniforms {
        GLint viewProjection, mainTexture, maskTexture, dynamicTexture, hasMain, hasDynamic, mainTurns, dynamicTurns, opaqueNode, coverageMode,
            mainTransform, maskTransform, dynamicTransform, fade;
        // Procedural motion (SPEC 12.7) and v3 alpha masks.
        GLint alphaMaskTexture, hasAlphaMask, effectCount, mistNode, effectType, hasEffectMask, effectA, effectB, lightScale,
            forceDisplacement, forcedDirection;
        GLint effectMask[4];
        GLint glowAdd = -1;           // glow (SPEC 6.7, 6.10)
    } n{}, nc{};
    struct {
        GLint eye, corner, right, up, viewport, worldToSource, panorama, fade, coverageMode;
        GLint skyMask, driftActive, lonOffset, driftWarp, lightScale;
    } b{};
    struct {
        GLint raw, matte, hasMatte, transfer;
    } l{};
    void create();
    void destroy();
};

// What a surface's draw needs to know about its target.
struct SurfaceDraw {
    const float* viewProjection = nullptr; // 16 floats, column-major
    Vec3 eye, corner, right, up;           // W: eye; bottom-left corner and edge vectors of the surface
    int width = 0, height = 0;
    const MotionFrame* motion = nullptr;   // the cycle's procedural motion (same for every surface)
    bool forceDisplacement = false;        // validation: every displacing effect at its amplitude
    std::array<float, 2> forcedDirection{1, 0};
    // Nodes moved this cycle: their own view-projection (the view's times the node's transform).
    const std::vector<std::pair<std::string, std::array<float, 16>>>* nodeViewProjections = nullptr;
};

class SceneGpu {
public:
    SceneGpu(std::shared_ptr<const PreparedScene> scene, const ScenePrograms& programs);
    ~SceneGpu();
    SceneGpu(const SceneGpu&) = delete;
    SceneGpu& operator=(const SceneGpu&) = delete;

    // Uploads part of the scene within budgetNs (textures in row bands); true when complete.
    bool build(int64_t budgetNs);
    bool ready() const { return ready_; }
    // New pictures by video asset id; each changed video is uploaded once and its bindings
    // linearised once (with the matte, premultiplied) for every surface of the cycle.
    void uploadVideos(const std::vector<std::pair<std::string, std::shared_ptr<const VideoFrame>>>& frames, uint64_t& uploads);
    // Background, opaque nodes, then transparent nodes back to front from the eye (SPEC 12.1).
    // coverage: write flags instead of colours (R covered, G hard layer edge, B back face).
    void draw(const SurfaceDraw& target, float fade, bool coverage);
    const PreparedScene& scene() const { return *scene_; }
    uint64_t bytes() const { return scene_->gpuBytes(); }

private:
    struct Texture {
        GLuint id = 0;
        int width = 0, height = 0, level = 0, uploadedRows = 0; // upload progress: level, rows of that level
        bool coverage = false;
    };
    struct Binding {
        GLuint texture = 0, fbo = 0;
        const PreparedVideoBinding* source = nullptr;
    };
    struct Mesh {
        GLuint vao = 0, vbo = 0, ibo = 0;
        GLsizei count = 0;
    };
    void drawNode(const PreparedNode& node, const Mesh& mesh, const SurfaceDraw& target, float fade, bool coverage);
    void drawParticles(const SurfaceDraw& target, float fade);
    GLuint textureOf(const std::string& id) const;

    std::shared_ptr<const PreparedScene> scene_;
    const ScenePrograms& programs_;
    std::map<std::string, Texture> textures_;
    std::map<std::string, GLuint> raw_;                 // video asset id -> R'G'B'A8 upload texture
    std::map<std::string, const VideoFrame*> uploaded_; // identity of the last uploaded picture
    std::map<std::string, std::shared_ptr<const VideoFrame>> held_;
    std::map<std::string, Binding> bindings_;
    std::vector<Mesh> meshes_;                           // parallel to scene_->nodes
    Mesh particles_;                                     // rebuilt from the motion frame each draw
    size_t buildTexture_ = 0, createdRaw_ = 0, createdBindings_ = 0, createdTextures_ = 0;
    bool meshesCreated_ = false, ready_ = false;
};

} // namespace madoverse
