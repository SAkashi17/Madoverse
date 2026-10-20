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
uniform int hasMain, hasDynamic, mainTurns, dynamicTurns, opaqueNode, coverageMode;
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
void main() {
    // Every texture is sampled unconditionally and the result selected afterwards: a sample
    // inside a per-pixel condition has undefined derivatives where a 2x2 quad straddles a layer
    // border, and picked a coarse mip level there (dark dashed outlines, found by the T20 check).
    vec2 t = (vUv - mainTransform.xy) * mainTransform.zw;
    vec2 td = (vUv - dynamicTransform.xy) * dynamicTransform.zw;
    vec2 tm = (vUv - maskTransform.xy) * maskTransform.zw;
    vec4 mainSample = texture(mainTexture, turn(t, mainTurns));
    vec4 dynamicSample = texture(dynamicTexture, turn(td, dynamicTurns));
    float maskSample = texture(maskTexture, tm).r;
    vec4 c = vec4(vColour.rgb * vColour.a, vColour.a);
    bool edge = false;
    if (hasMain == 1) {
        c *= inside(t) ? mainSample : vec4(0.0);
        vec2 size = vec2(textureSize(mainTexture, 0));
        if (mainTurns == 1 || mainTurns == 3) size = size.yx;
        vec2 margin = 1.5 / size;
        edge = inside(t) && (t.x < margin.x || t.y < margin.y || t.x > 1.0 - margin.x || t.y > 1.0 - margin.y);
    }
    if (hasDynamic == 1) {
        float k = inside(tm) ? clamp(maskSample, 0.0, 1.0) : 0.0;
        if (inside(td)) c = mix(c, dynamicSample, k);
    }
#ifdef COVERAGE_DEPTH
    gl_FragDepth = gl_FragCoord.z + (gl_FrontFacing ? 0.0 : 2e-5);
#endif
    if (coverageMode == 1) {
        if (opaqueNode == 0 && c.a < 0.5) discard;
        float covered = (opaqueNode == 1 || c.a >= 0.999) ? 1.0 : 0.0;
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
uniform float fade;
uniform int coverageMode;
out vec4 fragColour;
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
    fragColour = vec4(c.rgb * fade, 1.0);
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
        return NodeUniforms{u(p, "viewProjection"), u(p, "mainTexture"),   u(p, "maskTexture"),   u(p, "dynamicTexture"),   u(p, "hasMain"),
                            u(p, "hasDynamic"),     u(p, "mainTurns"),     u(p, "dynamicTurns"),  u(p, "opaqueNode"),       u(p, "coverageMode"),
                            u(p, "mainTransform"),  u(p, "maskTransform"), u(p, "dynamicTransform"), u(p, "fade")};
    };
    n = nodeUniforms(node);
    nc = nodeUniforms(nodeCoverage);
    b = {u(background, "eye"),      u(background, "corner"),   u(background, "right"), u(background, "up"),          u(background, "viewport"),
         u(background, "worldToSource"), u(background, "panorama"), u(background, "fade"), u(background, "coverageMode")};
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
    glUniformMatrix4fv(u.viewProjection, 1, GL_FALSE, target.viewProjection);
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
    glActiveTexture(GL_TEXTURE0);
    glBindVertexArray(mesh.vao);
    glDrawElements(GL_TRIANGLES, mesh.count, GL_UNSIGNED_INT, nullptr);
}

void SceneGpu::draw(const SurfaceDraw& t, float fade, bool coverage) {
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
