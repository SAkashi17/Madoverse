#include "scene_gl.hpp"

#include <algorithm>
#include <chrono>
#include <iterator>
#include <cmath>
#include <stdexcept>

namespace madoverse {
namespace {

int64_t nowNs() {
    return std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

GLuint compileShader(GLenum type, const char* source) {
    const GLuint shader = glCreateShader(type);
    glShaderSource(shader, 1, &source, nullptr);
    glCompileShader(shader);
    GLint ok = 0;
    glGetShaderiv(shader, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char log[4096] = {};
        glGetShaderInfoLog(shader, sizeof(log), nullptr, log);
        glDeleteShader(shader);
        throw std::runtime_error(std::string("scene shader compile failed: ") + log);
    }
    return shader;
}

GLuint linkProgram(const char* vertex, const char* fragment) {
    const GLuint vs = compileShader(GL_VERTEX_SHADER, vertex), fs = compileShader(GL_FRAGMENT_SHADER, fragment);
    const GLuint program = glCreateProgram();
    glAttachShader(program, vs);
    glAttachShader(program, fs);
    glLinkProgram(program);
    glDeleteShader(vs);
    glDeleteShader(fs);
    GLint ok = 0;
    glGetProgramiv(program, GL_LINK_STATUS, &ok);
    if (!ok) {
        char log[4096] = {};
        glGetProgramInfoLog(program, sizeof(log), nullptr, log);
        glDeleteProgram(program);
        throw std::runtime_error(std::string("scene shader link failed: ") + log);
    }
    return program;
}

const char* kNodeVertex = R"(#version 330 core
layout(location = 0) in vec3 position;
layout(location = 1) in vec2 uv;
layout(location = 2) in vec4 colour;
uniform mat4 viewProjection;
out vec2 vUv;
out vec4 vColour;
void main() {
    vUv = uv;
    vColour = colour;
    gl_Position = viewProjection * vec4(position, 1.0);
})";

// Textures hold linear premultiplied light; masks hold coverage. The sRGB target encodes.
// COVERAGE_DEPTH (the coverage pass only): back faces are pushed 2e-5 back in depth.
const char* kNodeFragment = R"(#version 330 core
//COVERAGE_DEPTH
in vec2 vUv;
in vec4 vColour;
uniform sampler2D mainTexture;
uniform sampler2D maskTexture;
uniform sampler2D dynamicTexture;
uniform sampler2D alphaMaskTexture;
uniform sampler2D effectMask0, effectMask1, effectMask2, effectMask3;
uniform int hasMain, hasDynamic, mainTurns, dynamicTurns, opaqueNode, coverageMode, hasAlphaMask, effectCount, mistNode;
uniform int effectType[4];
uniform int hasEffectMask[4];
uniform vec4 effectA[4], effectB[4];
uniform vec3 lightScale;
uniform vec3 glowAdd;
uniform int forceDisplacement;
uniform vec2 forcedDirection;
uniform vec4 mainTransform, maskTransform, dynamicTransform;
uniform float fade;
out vec4 fragColour;
vec2 turn(vec2 d, int q) {
    if (q == 1) return vec2(d.y, 1.0 - d.x);
    if (q == 2) return vec2(1.0 - d.x, 1.0 - d.y);
    if (q == 3) return vec2(1.0 - d.y, d.x);
    return d;
}
bool inside(vec2 t) { return t.x >= 0.0 && t.y >= 0.0 && t.x <= 1.0 && t.y <= 1.0; }
// Value noise on a lattice that repeats every 256 units: the time offsets come wrapped to 256
// (motion.cpp), so a wrap never shows. Octaves use integer scales to keep the period.
float hash2(vec2 p) {
    uvec2 q = uvec2(mod(p, 256.0));
    uint h = (q.x * 1597334677u) ^ (q.y * 3812015801u);
    h ^= h >> 16; h *= 0x7feb352du; h ^= h >> 15; h *= 0x846ca68bu; h ^= h >> 16;
    return float(h) * (1.0 / 4294967296.0);
}
float vnoise(vec2 p) {
    vec2 i = floor(p), f = p - i, u = f * f * (3.0 - 2.0 * f);
    return mix(mix(hash2(i), hash2(i + vec2(1.0, 0.0)), u.x), mix(hash2(i + vec2(0.0, 1.0)), hash2(i + vec2(1.0, 1.0)), u.x), u.y);
}
float fbm(vec2 p) { return 0.65 * vnoise(p) + 0.35 * vnoise(2.0 * p + 19.0); }
vec2 limit(vec2 d, float r) { float l = length(d); return l > r ? d * (r / l) : d; }
void main() {
    // Every texture is sampled unconditionally and the result selected afterwards: a sample
    // inside a per-pixel condition has undefined derivatives where a 2x2 quad straddles a layer
    // border, and picked a coarse mip level there (dark dashed outlines, found by the T20 check).
    vec2 t = (vUv - mainTransform.xy) * mainTransform.zw;
    vec2 td = (vUv - dynamicTransform.xy) * dynamicTransform.zw;
    vec2 tm = (vUv - maskTransform.xy) * maskTransform.zw;
    float masks[4] = float[4](texture(effectMask0, t).r, texture(effectMask1, t).r, texture(effectMask2, t).r, texture(effectMask3, t).r);
    if (mistNode == 1) {
        // Mist (SPEC 5.6): drifting translucent noise on a plane between two layers; never cover.
        if (coverageMode == 1) discard;
        vec2 p = vUv * vec2(64.0, 32.0) + effectB[0].xy;
        float n = 0.7 * fbm(p * 0.25) + 0.3 * fbm(p);
        float edge = smoothstep(0.0, 0.15, vUv.x) * smoothstep(0.0, 0.15, 1.0 - vUv.x) * smoothstep(0.0, 0.2, vUv.y) * smoothstep(0.0, 0.2, 1.0 - vUv.y);
        float a = effectA[0].x * smoothstep(0.3, 0.8, n) * edge;
        if (a <= 0.0) discard;
        fragColour = vec4(vec3(0.40, 0.43, 0.48) * lightScale * a * fade, a);
        return;
    }
    // Procedural motion (SPEC 6.7, 12.7): a displacement of the image coordinates in source pixels,
    // each effect's within its amplitude, before the image is read.
    vec2 size = vec2(textureSize(mainTexture, 0));
    if (mainTurns == 1 || mainTurns == 3) size = size.yx;
    vec2 x = t * size;
    vec2 disp = vec2(0.0);
    float glintAdd = 0.0, shade = 1.0, reach = 0.0;
    for (int i = 0; i < 4; ++i) {
        if (i >= effectCount) break;
        float m = hasEffectMask[i] == 1 ? clamp(masks[i], 0.0, 1.0) : 1.0;
        vec4 A = effectA[i], B = effectB[i];
        int type = effectType[i];
        if (type == 1) { // water_ripple: waves along the flow, noise, glints
            vec2 k = A.xy;
            float wave = sin(6.2831853 * (dot(x, k) / A.w - B.x));
            float n = fbm(x / (A.w * 2.0) + B.yz) - 0.5;
            float n2 = fbm(x.yx / (A.w * 3.0) + B.zy + 37.0) - 0.5;
            disp += limit(A.z * ((0.5 * wave + 0.8 * n) * k + 0.4 * n2 * vec2(-k.y, k.x)), A.z) * m;
            float g = fbm(x / (A.w * 0.5) + B.yz * 2.0 + 11.0);
            glintAdd += B.w * m * pow(clamp((g - 0.62) * 4.0, 0.0, 1.0), 2.0);
            reach += A.z * m;
        } else if (type == 2) { // foliage_sway: weight root 0 .. tip 1, gusts, a phase that varies over the canopy
            float phi = 6.2831853 * fbm(x / 160.0 + 17.0);
            float sway = 0.7 * sin(6.2831853 * B.x + phi) + 0.3 * B.y;
            float flutter = 0.15 * (fbm(x / 24.0 + B.zw) - 0.5);
            disp += limit(A.z * m * vec2((sway + flutter) * sign(A.x + 1e-6), -0.1 * abs(sway)), A.z * m);
            reach += A.z * m;
        } else if (type == 3) { // sky_drift on a finite layer: slow warping noise along the wind
            float n = fbm(x / 220.0 + B.xy) - 0.5, n2 = fbm(x / 140.0 + B.yx + 53.0) - 0.5;
            disp += limit(A.z * (2.0 * n * A.xy + 0.6 * n2 * vec2(-A.y, A.x)), A.z) * m;
            reach += A.z * m;
        } else if (type == 4) { // cloud_shadow: drifting shade, no displacement
            shade *= 1.0 - A.x * smoothstep(0.45, 0.75, fbm(x / A.y + B.xy)) * m;
        }
    }
    if (forceDisplacement == 1) disp = forcedDirection * reach; // validation: every effect at its largest displacement
    vec2 t2 = t + disp / size;
    vec4 mainSample = texture(mainTexture, turn(t2, mainTurns));
    float alphaSample = texture(alphaMaskTexture, t2).r;
    vec4 dynamicSample = texture(dynamicTexture, turn(td, dynamicTurns));
    float maskSample = texture(maskTexture, tm).r;
    vec4 c = vec4(vColour.rgb * vColour.a, vColour.a);
    bool edge = false;
    bool movedOut = (disp.x != 0.0 || disp.y != 0.0) && inside(t) && !inside(t2);
    if (hasMain == 1) {
        c *= inside(t2) ? mainSample : vec4(0.0);
        if (hasAlphaMask == 1) c *= inside(t2) ? clamp(alphaSample, 0.0, 1.0) : 0.0;
        vec2 margin = 1.5 / size;
        edge = inside(t2) && (t2.x < margin.x || t2.y < margin.y || t2.x > 1.0 - margin.x || t2.y > 1.0 - margin.y);
    }
    if (hasDynamic == 1) {
        float k = inside(tm) ? clamp(maskSample, 0.0, 1.0) : 0.0;
        if (inside(td)) c = mix(c, dynamicSample, k);
    }
    // glow (SPEC 6.7, 6.10): light added over the node's coverage (a cleared figure, the game's hint).
    c.rgb = c.rgb * shade * lightScale + glintAdd * 0.5 * c.a + glowAdd * c.a;
#ifdef COVERAGE_DEPTH
    gl_FragDepth = gl_FragCoord.z + (gl_FrontFacing ? 0.0 : 2e-5);
#endif
    if (coverageMode == 1) {
        if (opaqueNode == 0 && c.a < 0.5) discard;
        // A displacement that reads outside the plate shows nothing there: a hole (SPEC 6.5).
        float covered = ((opaqueNode == 1 && !movedOut) || c.a >= 0.999) ? 1.0 : 0.0;
        fragColour = vec4(covered, edge ? 1.0 : 0.0, gl_FrontFacing ? 0.0 : 1.0, 1.0);
        return;
    }
    if (opaqueNode == 1) c.a = 1.0;
    else if (c.a <= 0.0) discard;
    fragColour = vec4(c.rgb * fade, c.a);
})";

const char* kFullscreenVertex = R"(#version 330 core
void main() {
    vec2 p = vec2(float((gl_VertexID << 1) & 2), float(gl_VertexID & 2));
    gl_Position = vec4(p * 2.0 - 1.0, 1.0, 1.0);
})";

// The direction background: the view direction of each pixel through the screen rectangle,
// turned into S and looked up in a 360x180 equirectangular image (u = 0.5 straight ahead along
// -Z_S, growing to the right; v = 0 at the zenith). Gradients are taken across the 0/360 seam
// from the wrapped coordinate, so the mipmap level does not jump there.
const char* kBackgroundFragment = R"(#version 330 core
uniform vec3 eye, corner, right, up;
uniform vec2 viewport;
uniform mat3 worldToSource;
uniform sampler2D panorama;
uniform sampler2D skyMask;
uniform int driftActive;
uniform float lonOffset;
uniform vec4 driftWarp;
uniform vec3 lightScale;
uniform float fade;
uniform int coverageMode;
out vec4 fragColour;
float hash2(vec2 p) {
    uvec2 q = uvec2(mod(p, 256.0));
    uint h = (q.x * 1597334677u) ^ (q.y * 3812015801u);
    h ^= h >> 16; h *= 0x7feb352du; h ^= h >> 15; h *= 0x846ca68bu; h ^= h >> 16;
    return float(h) * (1.0 / 4294967296.0);
}
float vnoise(vec2 p) {
    vec2 i = floor(p), f = p - i, u = f * f * (3.0 - 2.0 * f);
    return mix(mix(hash2(i), hash2(i + vec2(1.0, 0.0)), u.x), mix(hash2(i + vec2(0.0, 1.0)), hash2(i + vec2(1.0, 1.0)), u.x), u.y);
}
float fbm(vec2 p) { return 0.65 * vnoise(p) + 0.35 * vnoise(2.0 * p + 19.0); }
void main() {
    if (coverageMode == 1) {
        fragColour = vec4(1.0, 0.0, 0.0, 1.0);
        return;
    }
    vec2 f = gl_FragCoord.xy / viewport;
    vec3 d = normalize(corner + right * f.x + up * f.y - eye);
    vec3 s = worldToSource * d;
    float lon = atan(s.x, -s.z);
    float lat = asin(clamp(s.y, -1.0, 1.0));
    vec2 uv = vec2(0.5 + lon / 6.283185307, 0.5 - lat / 3.141592654);
    vec2 wrapped = vec2(fract(uv.x + 0.5), uv.y);
    vec2 dx = dFdx(uv), dy = dFdy(uv), dxw = dFdx(wrapped), dyw = dFdy(wrapped);
    if (abs(dxw.x) < abs(dx.x)) dx.x = dxw.x;
    if (abs(dyw.x) < abs(dy.x)) dy.x = dyw.x;
    vec4 c = textureGrad(panorama, uv, dx, dy);
    // sky_drift (SPEC 5.6): the sky drifts in longitude and slowly changes shape; only where both
    // the pixel and the place it reads from are sky, so nothing else slides into it.
    vec2 p = uv * vec2(256.0, 128.0);
    // 256 lattice units around the azimuth: the noise repeats exactly at the 0/360 seam.
    vec2 w = driftWarp.x * vec2(fbm(p + driftWarp.yz) - 0.5, fbm(p + driftWarp.zy + 31.0) - 0.5);
    vec2 uv2 = vec2(uv.x - lonOffset, uv.y) + w;
    vec4 c2 = textureGrad(panorama, uv2, dx, dy);
    float k = textureGrad(skyMask, uv, dx, dy).r * textureGrad(skyMask, uv2, dx, dy).r;
    if (driftActive == 1) c = mix(c, c2, clamp(k, 0.0, 1.0));
    fragColour = vec4(c.rgb * lightScale * fade, 1.0);
})";

// Once per new picture: R'G'B' to linear light, times the matte's coverage, premultiplied.
const char* kLinearizeFragment = R"(#version 330 core
uniform sampler2D raw;
uniform sampler2D matte;
uniform int hasMatte;
uniform int transfer;
out vec4 fragColour;
void main() {
    ivec2 p = ivec2(gl_FragCoord.xy);
    vec3 c = texelFetch(raw, p, 0).rgb;
    vec3 srgb = mix(c / 12.92, pow((c + 0.055) / 1.055, vec3(2.4)), step(0.04045, c));
    vec3 light = transfer == 0 ? srgb : pow(c, vec3(2.4));
    float a = 1.0;
    if (hasMatte == 1) a = clamp(dot(texelFetch(matte, p, 0).rgb, vec3(0.2126, 0.7152, 0.0722)), 0.0, 1.0);
    fragColour = vec4(light * a, a);
})";

} // namespace

void ScenePrograms::create() {
    node = linkProgram(kNodeVertex, kNodeFragment);
    std::string coverageSource = kNodeFragment;
    coverageSource.replace(coverageSource.find("//COVERAGE_DEPTH"), 16, "#define COVERAGE_DEPTH 1");
    nodeCoverage = linkProgram(kNodeVertex, coverageSource.c_str());
    background = linkProgram(kFullscreenVertex, kBackgroundFragment);
    linearize = linkProgram(kFullscreenVertex, kLinearizeFragment);
    glGenVertexArrays(1, &emptyVao);
    auto u = [](GLuint program, const char* name) { return glGetUniformLocation(program, name); };
    auto nodeUniforms = [&](GLuint p) {
        NodeUniforms x{u(p, "viewProjection"), u(p, "mainTexture"),   u(p, "maskTexture"),   u(p, "dynamicTexture"),   u(p, "hasMain"),
                       u(p, "hasDynamic"),     u(p, "mainTurns"),     u(p, "dynamicTurns"),  u(p, "opaqueNode"),       u(p, "coverageMode"),
                       u(p, "mainTransform"),  u(p, "maskTransform"), u(p, "dynamicTransform"), u(p, "fade"),
                       u(p, "alphaMaskTexture"), u(p, "hasAlphaMask"), u(p, "effectCount"), u(p, "mistNode"), u(p, "effectType"),
                       u(p, "hasEffectMask"), u(p, "effectA"), u(p, "effectB"), u(p, "lightScale"), u(p, "forceDisplacement"),
                       u(p, "forcedDirection"), {}};
        for (int k = 0; k < 4; ++k) x.effectMask[k] = u(p, ("effectMask" + std::to_string(k)).c_str());
        x.glowAdd = u(p, "glowAdd");
        return x;
    };
    n = nodeUniforms(node);
    nc = nodeUniforms(nodeCoverage);
    b = {u(background, "eye"),      u(background, "corner"),   u(background, "right"), u(background, "up"),          u(background, "viewport"),
         u(background, "worldToSource"), u(background, "panorama"), u(background, "fade"), u(background, "coverageMode"),
         u(background, "skyMask"), u(background, "driftActive"), u(background, "lonOffset"), u(background, "driftWarp"), u(background, "lightScale")};
    l = {u(linearize, "raw"), u(linearize, "matte"), u(linearize, "hasMatte"), u(linearize, "transfer")};
}

void ScenePrograms::destroy() {
    for (GLuint p : {node, nodeCoverage, background, linearize})
        if (p) glDeleteProgram(p);
    if (emptyVao) glDeleteVertexArrays(1, &emptyVao);
    node = nodeCoverage = background = linearize = emptyVao = 0;
}

SceneGpu::SceneGpu(std::shared_ptr<const PreparedScene> scene, const ScenePrograms& programs) : scene_(std::move(scene)), programs_(programs) {}

SceneGpu::~SceneGpu() {
    for (auto& [id, t] : textures_)
        if (t.id) glDeleteTextures(1, &t.id);
    for (auto& [id, t] : raw_) glDeleteTextures(1, &t);
    for (auto& [id, b] : bindings_) {
        glDeleteTextures(1, &b.texture);
        glDeleteFramebuffers(1, &b.fbo);
    }
    for (auto& m : meshes_) {
        if (m.vao) glDeleteVertexArrays(1, &m.vao);
        if (m.vbo) glDeleteBuffers(1, &m.vbo);
        if (m.ibo) glDeleteBuffers(1, &m.ibo);
    }
    if (particles_.vao) glDeleteVertexArrays(1, &particles_.vao);
    if (particles_.vbo) glDeleteBuffers(1, &particles_.vbo);
}

bool SceneGpu::build(int64_t budgetNs) {
    if (ready_) return true;
    const int64_t start = nowNs();
    auto over = [&] { return nowNs() - start > budgetNs; };
    // Small objects one at a time with the budget checked after each: geometry, the video upload
    // textures, the video bindings with their framebuffers, then the image textures' storage.
    if (!meshesCreated_) {
        for (const auto& node : scene_->nodes) {
            Mesh m;
            if (!node.background) {
                glGenVertexArrays(1, &m.vao);
                glGenBuffers(1, &m.vbo);
                glGenBuffers(1, &m.ibo);
                glBindVertexArray(m.vao);
                glBindBuffer(GL_ARRAY_BUFFER, m.vbo);
                glBufferData(GL_ARRAY_BUFFER, GLsizeiptr(node.vertices.size() * 4), node.vertices.data(), GL_STATIC_DRAW);
                glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, m.ibo);
                glBufferData(GL_ELEMENT_ARRAY_BUFFER, GLsizeiptr(node.indices.size() * 4), node.indices.data(), GL_STATIC_DRAW);
                glEnableVertexAttribArray(0);
                glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 36, reinterpret_cast<void*>(0));
                glEnableVertexAttribArray(1);
                glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, 36, reinterpret_cast<void*>(12));
                glEnableVertexAttribArray(2);
                glVertexAttribPointer(2, 4, GL_FLOAT, GL_FALSE, 36, reinterpret_cast<void*>(20));
                glBindVertexArray(0);
                m.count = GLsizei(node.indices.size());
            }
            meshes_.push_back(m);
        }
        meshesCreated_ = true;
        if (over()) return false;
    }
    while (createdRaw_ < scene_->videoSizes.size()) {
        auto it = scene_->videoSizes.begin();
        std::advance(it, createdRaw_++);
        GLuint t = 0;
        glGenTextures(1, &t);
        glBindTexture(GL_TEXTURE_2D, t);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, it->second.first, it->second.second, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 0);
        glBindTexture(GL_TEXTURE_2D, 0);
        raw_[it->first] = t;
        if (over()) return false;
    }
    while (createdBindings_ < scene_->bindings.size()) {
        const auto& b = scene_->bindings[createdBindings_++];
        Binding x;
        x.source = &b;
        glGenTextures(1, &x.texture);
        glBindTexture(GL_TEXTURE_2D, x.texture);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA16F, b.width, b.height, 0, GL_RGBA, GL_HALF_FLOAT, nullptr);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, b.wrapU ? GL_REPEAT : GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glGenerateMipmap(GL_TEXTURE_2D); // storage for every level; filled at the first picture
        glBindTexture(GL_TEXTURE_2D, 0);
        glGenFramebuffers(1, &x.fbo);
        glBindFramebuffer(GL_FRAMEBUFFER, x.fbo);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, x.texture, 0);
        const GLenum status = glCheckFramebufferStatus(GL_FRAMEBUFFER);
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
        bindings_[b.id] = x;
        if (status != GL_FRAMEBUFFER_COMPLETE) throw std::runtime_error("cannot create the video texture for " + b.id);
        if (over()) return false;
    }
    while (createdTextures_ < scene_->textures.size()) {
        const auto& t = scene_->textures[createdTextures_++];
        Texture x;
        x.width = t.width;
        x.height = t.height;
        x.coverage = t.coverage;
        glGenTextures(1, &x.id);
        glBindTexture(GL_TEXTURE_2D, x.id);
        for (size_t level = 0; level < t.levels.size(); ++level)
            glTexImage2D(GL_TEXTURE_2D, GLint(level), t.coverage ? GL_R16F : GL_RGBA16F, t.levels[level].width, t.levels[level].height, 0,
                         t.coverage ? GL_RED : GL_RGBA, GL_HALF_FLOAT, nullptr);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, GLint(t.levels.size()) - 1);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, t.wrapU ? GL_REPEAT : GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glBindTexture(GL_TEXTURE_2D, 0);
        textures_[t.id] = x;
        if (glGetError() != GL_NO_ERROR) throw std::runtime_error("OpenGL error while creating scene resources for " + scene_->packId);
        if (over()) return false;
    }
    // Images in bands of rows, level by level (the mip chain comes prepared from the CPU), so a
    // scene change never stalls a render cycle for long.
    glPixelStorei(GL_UNPACK_ALIGNMENT, 2);
    while (buildTexture_ < scene_->textures.size()) {
        const PreparedTexture& t = scene_->textures[buildTexture_];
        Texture& x = textures_.at(t.id);
        const int channels = t.coverage ? 1 : 4;
        glBindTexture(GL_TEXTURE_2D, x.id);
        while (size_t(x.level) < t.levels.size()) {
            const auto& level = t.levels[size_t(x.level)];
            const int band = std::max(1, (1 << 20) / std::max(1, level.width * channels * 2));
            while (x.uploadedRows < level.height) {
                const int rows = std::min(band, level.height - x.uploadedRows);
                glTexSubImage2D(GL_TEXTURE_2D, x.level, 0, x.uploadedRows, level.width, rows, t.coverage ? GL_RED : GL_RGBA, GL_HALF_FLOAT,
                                level.halfs.data() + size_t(x.uploadedRows) * level.width * channels);
                x.uploadedRows += rows;
                if (over()) {
                    glBindTexture(GL_TEXTURE_2D, 0);
                    return false;
                }
            }
            ++x.level;
            x.uploadedRows = 0;
        }
        ++buildTexture_;
        glBindTexture(GL_TEXTURE_2D, 0);
    }
    glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
    if (glGetError() != GL_NO_ERROR) throw std::runtime_error("OpenGL error while uploading scene textures for " + scene_->packId);
    ready_ = true;
    return true;
}

GLuint SceneGpu::textureOf(const std::string& id) const {
    const auto t = textures_.find(id);
    if (t != textures_.end()) return t->second.id;
    const auto b = bindings_.find(id);
    if (b != bindings_.end()) return b->second.texture;
    throw std::runtime_error("scene texture missing: " + id);
}

void SceneGpu::uploadVideos(const std::vector<std::pair<std::string, std::shared_ptr<const VideoFrame>>>& frames, uint64_t& uploads) {
    std::vector<std::string> changed;
    glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
    glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
    glActiveTexture(GL_TEXTURE0);
    for (const auto& [id, frame] : frames) {
        const auto raw = raw_.find(id);
        if (!frame || raw == raw_.end() || uploaded_[id] == frame.get()) continue;
        const auto size = scene_->videoSizes.at(id);
        if (frame->width != size.first || frame->height != size.second) continue; // keep the last picture
        glBindTexture(GL_TEXTURE_2D, raw->second);
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, frame->width, frame->height, GL_RGBA, GL_UNSIGNED_BYTE, frame->rgba.data());
        uploaded_[id] = frame.get();
        held_[id] = frame;
        changed.push_back(id);
        ++uploads;
    }
    if (changed.empty()) return;
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_BLEND);
    glDisable(GL_FRAMEBUFFER_SRGB);
    glUseProgram(programs_.linearize);
    glUniform1i(programs_.l.raw, 0);
    glUniform1i(programs_.l.matte, 1);
    glBindVertexArray(programs_.emptyVao);
    for (auto& [id, b] : bindings_) {
        const auto& src = *b.source;
        const bool affected = std::find(changed.begin(), changed.end(), src.videoAssetId) != changed.end() ||
                              (!src.matteAssetId.empty() && std::find(changed.begin(), changed.end(), src.matteAssetId) != changed.end());
        if (!affected || !uploaded_[src.videoAssetId] || (!src.matteAssetId.empty() && !uploaded_[src.matteAssetId])) continue;
        glBindFramebuffer(GL_FRAMEBUFFER, b.fbo);
        glViewport(0, 0, src.width, src.height);
        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, raw_.at(src.videoAssetId));
        glActiveTexture(GL_TEXTURE1);
        glBindTexture(GL_TEXTURE_2D, src.matteAssetId.empty() ? 0 : raw_.at(src.matteAssetId));
        glUniform1i(programs_.l.hasMatte, src.matteAssetId.empty() ? 0 : 1);
        glUniform1i(programs_.l.transfer, src.transfer == "srgb" ? 0 : 1);
        glDrawArrays(GL_TRIANGLES, 0, 3);
        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, b.texture);
        glGenerateMipmap(GL_TEXTURE_2D);
    }
    glActiveTexture(GL_TEXTURE1);
    glBindTexture(GL_TEXTURE_2D, 0);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, 0);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
}

void SceneGpu::drawNode(const PreparedNode& node, const Mesh& mesh, const SurfaceDraw& target, float fade, bool coverage) {
    const auto& u = coverage ? programs_.nc : programs_.n;
    glUseProgram(coverage ? programs_.nodeCoverage : programs_.node);
    const float* viewProjection = target.viewProjection;
    if (target.nodeViewProjections)
        for (const auto& [id, vp] : *target.nodeViewProjections)
            if (id == node.id) viewProjection = vp.data();
    glUniformMatrix4fv(u.viewProjection, 1, GL_FALSE, viewProjection);
    const std::string mainId = !node.mainBinding.empty() ? node.mainBinding : node.mainTexture;
    const bool hasMain = !mainId.empty(), hasDynamic = !node.dynamicBinding.empty();
    glUniform1i(u.hasMain, hasMain ? 1 : 0);
    glUniform1i(u.hasDynamic, hasDynamic ? 1 : 0);
    glUniform1i(u.opaqueNode, node.opaque ? 1 : 0);
    glUniform1i(u.coverageMode, coverage ? 1 : 0);
    glUniform1f(u.fade, fade);
    glUniform4fv(u.mainTransform, 1, node.mainTransform.data());
    glUniform4fv(u.maskTransform, 1, node.maskTransform.data());
    glUniform4fv(u.dynamicTransform, 1, node.dynamicTransform.data());
    auto turnsOf = [&](const std::string& binding) {
        for (const auto& b : scene_->bindings)
            if (b.id == binding) return b.quarterTurns;
        return 0;
    };
    glUniform1i(u.mainTurns, node.mainBinding.empty() ? 0 : turnsOf(node.mainBinding));
    glUniform1i(u.dynamicTurns, hasDynamic ? turnsOf(node.dynamicBinding) : 0);
    glUniform1i(u.mainTexture, 0);
    glUniform1i(u.maskTexture, 1);
    glUniform1i(u.dynamicTexture, 2);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, hasMain ? textureOf(mainId) : 0);
    glActiveTexture(GL_TEXTURE1);
    glBindTexture(GL_TEXTURE_2D, hasDynamic ? textureOf(node.maskTexture) : 0);
    glActiveTexture(GL_TEXTURE2);
    glBindTexture(GL_TEXTURE_2D, hasDynamic ? textureOf(node.dynamicBinding) : 0);
    // v3 alpha mask (unit 3) and the node's motion effects (masks on units 4..7).
    const bool hasAlphaMask = !node.alphaMaskTexture.empty();
    glUniform1i(u.alphaMaskTexture, 3);
    glUniform1i(u.hasAlphaMask, hasAlphaMask ? 1 : 0);
    glActiveTexture(GL_TEXTURE3);
    glBindTexture(GL_TEXTURE_2D, hasAlphaMask ? textureOf(node.alphaMaskTexture) : 0);
    std::array<GLint, kMaxEffectsPerNode> types{}, hasMasks{};
    std::array<float, 4 * kMaxEffectsPerNode> a{}, b{};
    int count = 0;
    if (target.motion)
        for (size_t slot = 0; slot < node.effectIds.size() && slot < size_t(kMaxEffectsPerNode); ++slot) {
            for (const auto& e : target.motion->nodeEffects)
                if (e.effectId == node.effectIds[slot]) {
                    types[slot] = e.uniform.type;
                    for (int k = 0; k < 4; ++k) {
                        a[slot * 4 + size_t(k)] = e.uniform.a[size_t(k)];
                        b[slot * 4 + size_t(k)] = e.uniform.b[size_t(k)];
                    }
                }
            hasMasks[slot] = node.effectMasks[slot].empty() ? 0 : 1;
            count = int(slot) + 1;
        }
    glUniform1i(u.effectCount, count);
    glUniform1i(u.mistNode, node.mist ? 1 : 0);
    glUniform1iv(u.effectType, kMaxEffectsPerNode, types.data());
    glUniform1iv(u.hasEffectMask, kMaxEffectsPerNode, hasMasks.data());
    glUniform4fv(u.effectA, kMaxEffectsPerNode, a.data());
    glUniform4fv(u.effectB, kMaxEffectsPerNode, b.data());
    const auto light = target.motion ? target.motion->lightScale : std::array<float, 3>{1, 1, 1};
    glUniform3f(u.lightScale, light[0], light[1], light[2]);
    const auto glow = target.motion ? target.motion->glowOf(node.id) : std::array<float, 3>{0, 0, 0};
    glUniform3f(u.glowAdd, glow[0], glow[1], glow[2]);
    glUniform1i(u.forceDisplacement, target.forceDisplacement ? 1 : 0);
    glUniform2f(u.forcedDirection, target.forcedDirection[0], target.forcedDirection[1]);
    for (int k = 0; k < kMaxEffectsPerNode; ++k) {
        glUniform1i(u.effectMask[k], 4 + k);
        glActiveTexture(GLenum(GL_TEXTURE4 + k));
        glBindTexture(GL_TEXTURE_2D, hasMasks[size_t(k)] ? textureOf(node.effectMasks[size_t(k)]) : 0);
    }
    glActiveTexture(GL_TEXTURE0);
    glBindVertexArray(mesh.vao);
    glDrawElements(GL_TRIANGLES, mesh.count, GL_UNSIGNED_INT, nullptr);
}

// Particles (SPEC 5.6): small quads in W, each facing the scene's origin (the reference eye), so
// every surface sees the same flock from its own window (parallax, no per-surface billboards).
void SceneGpu::drawParticles(const SurfaceDraw& target, float fade) {
    if (!target.motion || target.motion->particles.empty()) return;
    std::vector<float> v;
    std::vector<uint32_t> idx;
    auto toLinear = [](float c) { return c <= 0.04045f ? c / 12.92f : std::pow((c + 0.055f) / 1.055f, 2.4f); };
    for (const Particle& p : target.motion->particles) {
        const Vec3 toOrigin = portal::normalized((p.faceW ? *p.faceW : scene_->motionOrigin) - p.positionW);
        Vec3 r = portal::cross(Vec3{0, 1, 0}, toOrigin);
        if (portal::length(r) < 1e-6) r = {1, 0, 0};
        r = portal::normalized(r);
        const Vec3 up = portal::cross(toOrigin, r);
        const bool bird = p.colour[0] < 0.2f;
        const double w = p.size * (bird ? 1.0 : 0.5) / (p.stretch > 1 ? 4 : 1), h = p.size * (bird ? 0.25 : 0.5) * p.stretch;
        const uint32_t base = uint32_t(v.size() / 9);
        for (const auto& [sx, sy] : {std::pair{-1.0, -1.0}, std::pair{1.0, -1.0}, std::pair{-1.0, 1.0}, std::pair{1.0, 1.0}}) {
            const Vec3 q = p.positionW + r * (sx * w) + up * (sy * h);
            v.insert(v.end(), {float(q.x), float(q.y), float(q.z), 0, 0, toLinear(p.colour[0]), toLinear(p.colour[1]), toLinear(p.colour[2]), p.colour[3]});
        }
        idx.insert(idx.end(), {base, base + 1, base + 3, base, base + 3, base + 2});
    }
    if (!particles_.vao) {
        glGenVertexArrays(1, &particles_.vao);
        glGenBuffers(1, &particles_.vbo);
        glGenBuffers(1, &particles_.ibo);
        glBindVertexArray(particles_.vao);
        glBindBuffer(GL_ARRAY_BUFFER, particles_.vbo);
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, particles_.ibo);
        glEnableVertexAttribArray(0);
        glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 36, reinterpret_cast<void*>(0));
        glEnableVertexAttribArray(1);
        glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, 36, reinterpret_cast<void*>(12));
        glEnableVertexAttribArray(2);
        glVertexAttribPointer(2, 4, GL_FLOAT, GL_FALSE, 36, reinterpret_cast<void*>(20));
    }
    glBindVertexArray(particles_.vao);
    glBindBuffer(GL_ARRAY_BUFFER, particles_.vbo);
    glBufferData(GL_ARRAY_BUFFER, GLsizeiptr(v.size() * 4), v.data(), GL_STREAM_DRAW);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, particles_.ibo);
    glBufferData(GL_ELEMENT_ARRAY_BUFFER, GLsizeiptr(idx.size() * 4), idx.data(), GL_STREAM_DRAW);
    const auto& u = programs_.n;
    glUseProgram(programs_.node);
    glUniformMatrix4fv(u.viewProjection, 1, GL_FALSE, target.viewProjection);
    glUniform1i(u.hasMain, 0);
    glUniform1i(u.hasDynamic, 0);
    glUniform1i(u.hasAlphaMask, 0);
    glUniform1i(u.effectCount, 0);
    glUniform1i(u.mistNode, 0);
    glUniform1i(u.opaqueNode, 0);
    glUniform1i(u.coverageMode, 0);
    glUniform1i(u.forceDisplacement, 0);
    glUniform1f(u.fade, fade);
    const float identity[4] = {0, 0, 1, 1};
    glUniform4fv(u.mainTransform, 1, identity);
    glUniform4fv(u.maskTransform, 1, identity);
    glUniform4fv(u.dynamicTransform, 1, identity);
    glUniform3f(u.lightScale, 1, 1, 1);
    glUniform3f(u.glowAdd, 0, 0, 0);
    glDrawElements(GL_TRIANGLES, GLsizei(idx.size()), GL_UNSIGNED_INT, nullptr);
}

void SceneGpu::draw(const SurfaceDraw& t, float fade, bool coverage) {
    const SurfaceDraw& target = t;
    if (!ready_) throw std::runtime_error("scene drawn before its resources are ready");
    glDisable(GL_CULL_FACE); // layers are seen from the front; a back face is a pack error the coverage pass reports
    if (coverage) {
        glEnable(GL_BLEND);
        glBlendEquation(GL_MAX); // flags accumulate
        glBlendFunc(GL_ONE, GL_ONE);
    } else glDisable(GL_BLEND);
    // 1. Direction background (no depth).
    for (const auto& node : scene_->nodes) {
        if (!node.background) continue;
        const auto& u = programs_.b;
        glDisable(GL_DEPTH_TEST);
        glDepthMask(GL_FALSE);
        glUseProgram(programs_.background);
        glUniform3f(u.eye, float(t.eye.x), float(t.eye.y), float(t.eye.z));
        glUniform3f(u.corner, float(t.corner.x), float(t.corner.y), float(t.corner.z));
        glUniform3f(u.right, float(t.right.x), float(t.right.y), float(t.right.z));
        glUniform3f(u.up, float(t.up.x), float(t.up.y), float(t.up.z));
        glUniform2f(u.viewport, float(t.width), float(t.height));
        glUniformMatrix3fv(u.worldToSource, 1, GL_TRUE, node.worldToSource.data());
        glUniform1i(u.panorama, 0);
        glUniform1f(u.fade, fade);
        glUniform1i(u.coverageMode, coverage ? 1 : 0);
        const bool drift = target.motion && target.motion->background.active && node.id == scene_->backgroundNodeId &&
                           !scene_->backgroundSkyMask.empty();
        glUniform1i(u.driftActive, drift ? 1 : 0);
        glUniform1f(u.lonOffset, drift ? target.motion->background.lonOffset : 0.0f);
        glUniform4fv(u.driftWarp, 1, drift ? target.motion->background.warp.data() : std::array<float, 4>{}.data());
        const auto light = target.motion ? target.motion->lightScale : std::array<float, 3>{1, 1, 1};
        glUniform3f(u.lightScale, light[0], light[1], light[2]);
        glUniform1i(u.skyMask, 1);
        glActiveTexture(GL_TEXTURE1);
        glBindTexture(GL_TEXTURE_2D, drift ? textureOf(scene_->backgroundSkyMask) : 0);
        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, textureOf(!node.mainBinding.empty() ? node.mainBinding : node.mainTexture));
        glBindVertexArray(programs_.emptyVao);
        glDrawArrays(GL_TRIANGLES, 0, 3);
    }
    glEnable(GL_DEPTH_TEST);
    std::vector<size_t> opaque, transparent;
    for (size_t i = 0; i < scene_->nodes.size(); ++i) {
        if (scene_->nodes[i].background) continue;
        (scene_->nodes[i].opaque ? opaque : transparent).push_back(i);
    }
    // 2. Opaque nodes with depth. For coverage flags, a depth-only pass first so only the
    //    visible surface of each pixel contributes.
    if (coverage) {
        glColorMask(GL_FALSE, GL_FALSE, GL_FALSE, GL_FALSE);
        glDepthMask(GL_TRUE);
        glDepthFunc(GL_LESS);
        for (size_t i : opaque) drawNode(scene_->nodes[i], meshes_[i], t, fade, true);
        glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
        glDepthMask(GL_FALSE);
        glDepthFunc(GL_LEQUAL);
    } else {
        glDepthMask(GL_TRUE);
        glDepthFunc(GL_LESS);
    }
    for (size_t i : opaque) drawNode(scene_->nodes[i], meshes_[i], t, fade, coverage);
    // 2b. Particles: depth-tested against the opaque layers, under the transparent ones.
    if (!coverage) {
        glDepthMask(GL_FALSE);
        glDepthFunc(GL_LEQUAL);
        glEnable(GL_BLEND);
        glBlendEquation(GL_FUNC_ADD);
        glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
        drawParticles(t, fade);
        glDisable(GL_BLEND);
    }
    // 3. Transparent nodes back to front from the one eye of the cycle (same order on every
    //    surface), depth-tested against the opaque ones, without depth writes.
    std::sort(transparent.begin(), transparent.end(), [&](size_t a, size_t b) {
        const Vec3 da = scene_->nodes[a].centroid - t.eye, db = scene_->nodes[b].centroid - t.eye;
        return portal::dot(da, da) > portal::dot(db, db);
    });
    glDepthMask(GL_FALSE);
    glDepthFunc(GL_LEQUAL);
    if (!coverage) {
        glEnable(GL_BLEND);
        glBlendEquation(GL_FUNC_ADD);
        glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA); // premultiplied, in linear light (sRGB target)
    }
    for (size_t i : transparent) drawNode(scene_->nodes[i], meshes_[i], t, fade, coverage);
    glDisable(GL_BLEND);
    glBlendEquation(GL_FUNC_ADD);
    glDepthMask(GL_TRUE);
    glDepthFunc(GL_LESS);
    glBindVertexArray(0);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, 0);
}

} // namespace madoverse
