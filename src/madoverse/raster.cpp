#include "madoverse/raster.hpp"

#include "madoverse/diagnostics.hpp"
#include "madoverse/glass_drops.hpp"
#include "madoverse/screen_markers.hpp"
#include "madoverse/timecode.hpp"
#include "scene_gl.hpp"

#include "madoverse/gl.hpp"
#include "madoverse/gl_context.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstring>
#include <deque>
#include <map>
#include <mutex>
#include <optional>
#include <stdexcept>

namespace madoverse {
namespace {

void require(bool ok, const std::string& message) {
    if (!ok) throw std::runtime_error(message);
}

int64_t nowNs() {
    return std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

struct Vertex {
    float x, y, z, r, g, b;
};
using Colour = std::array<float, 3>;

const char* kSceneVertex = R"(#version 330 core
layout(location = 0) in vec3 position;
layout(location = 1) in vec3 colour;
uniform mat4 viewProjection;
out vec3 vColour;
void main() {
    vColour = colour;
    gl_Position = viewProjection * vec4(position, 1.0);
})";
const char* kOverlayVertex = R"(#version 330 core
layout(location = 0) in vec3 position;
layout(location = 1) in vec3 colour;
out vec3 vColour;
void main() {
    vColour = colour;
    gl_Position = vec4(position.xy, 0.0, 1.0);
})";
// Scene colours are given sRGB-coded; the sRGB target encodes the linear output back, so a flat
// colour reads back as given while shading, blending and filtering happen in linear light.
const char* kFragment = R"(#version 330 core
in vec3 vColour;
out vec4 fragColour;
vec3 toLinear(vec3 c) { return mix(c / 12.92, pow((c + 0.055) / 1.055, vec3(2.4)), step(0.04045, c)); }
void main() { fragColour = vec4(toLinear(vColour), 1.0); })";
// Edge darkening (SPEC 10.5): a full-screen triangle that multiplies the image, in linear light,
// by 1 - d, where d ramps from the given strength at an edge to 0 at band pixels inside.
const char* kEdgeVertex = R"(#version 330 core
void main() {
    vec2 p = vec2((gl_VertexID << 1) & 2, gl_VertexID & 2);
    gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0);
})";
const char* kEdgeFragment = R"(#version 330 core
uniform vec4 strength; // left, right, bottom, top
uniform vec2 size;
uniform float band;
out vec4 fragColour;
void main() {
    vec2 p = gl_FragCoord.xy;
    float l = strength.x * (1.0 - smoothstep(0.0, band, p.x));
    float r = strength.y * (1.0 - smoothstep(0.0, band, size.x - p.x));
    float b = strength.z * (1.0 - smoothstep(0.0, band, p.y));
    float t = strength.w * (1.0 - smoothstep(0.0, band, size.y - p.y));
    fragColour = vec4(vec3(1.0 - max(max(l, r), max(b, t))), 1.0);
})";
const char* kInsetVertex = R"(#version 330 core
uniform vec4 rect; // x0, y0, x1, y1 in clip space
out vec2 uv;
void main() {
    vec2 c = vec2(gl_VertexID & 1, (gl_VertexID >> 1) & 1);
    gl_Position = vec4(mix(rect.xy, rect.zw, c), 0.0, 1.0);
    uv = vec2(c.x, 1.0 - c.y); // the picture's first row is its top
})";
const char* kInsetFragment = R"(#version 330 core
uniform sampler2D picture;
uniform float alpha;
in vec2 uv;
out vec4 fragColour;
void main() {
    vec4 c = texture(picture, uv);
    fragColour = vec4(c.rgb, c.a * alpha);
})";
// Raindrops on the glass (SPEC 12.8, F58): one instanced quad per drop over the drawn surface. Each
// drop is a small water lens: the view bends at the cap (its edge meets the glass at 60 degrees, n 1.33),
// leaves through the flat glass, and reads the surface as drawn (a copy) that far away - the scene
// behind, small and upside down (glass_drops.hpp glassDropRefraction, the same formula). The rim is
// darker, a highlight faces up the glass (the sky), the bottom gathers a little light. Pixels outside
// the drops are not touched (discard).
const char* kGlassVertex = R"(#version 330 core
layout(location = 0) in vec4 drop;  // centre x, y (px), radius across (px), stretch along the flow
layout(location = 1) in vec4 shape; // flow x, y (unit, pixel axes), alpha, unused
uniform vec2 size;
out vec2 local;                     // in the drop's radii: x across, y along the flow
flat out vec4 vDrop;
flat out vec4 vShape;
void main() {
    vec2 corner = vec2(gl_VertexID & 1, (gl_VertexID >> 1) & 1) * 2.0 - 1.0;
    float pad = 1.0 + 2.0 / max(drop.z, 0.5); // room for the soft edge
    vec2 f = shape.xy, a = vec2(-f.y, f.x);
    local = corner * pad;
    vec2 p = drop.xy + a * (local.x * drop.z) + f * (local.y * drop.z * drop.w);
    gl_Position = vec4(p / size * 2.0 - 1.0, 0.0, 1.0);
    vDrop = drop;
    vShape = shape;
})";
const char* kGlassFragment = R"(#version 330 core
uniform sampler2D source; // the surface as drawn (sRGB: reads linear)
uniform vec2 size;
uniform float depthPx;    // kGlassDropVirtualDepthMm in pixels
uniform vec2 up;          // up the glass, pixel axes (towards the sky)
uniform float fade;
in vec2 local;
flat in vec4 vDrop;
flat in vec4 vShape;
out vec4 colour;
void main() {
    float rho = length(local);
    float edge = 1.5 / max(vDrop.z, 0.5);
    float coverage = 1.0 - smoothstep(1.0 - edge, 1.0, rho);
    if (coverage <= 0.0) discard;
    vec2 f = vShape.xy, a = vec2(-f.y, f.x);
    vec2 r = rho > 1.0 ? local / rho : local;
    vec2 nl = r * 0.8660254; // sin 60deg at the rim
    vec3 n = vec3(a * nl.x + f * nl.y, sqrt(max(0.0, 1.0 - dot(nl, nl))));
    vec3 t = refract(vec3(0.0, 0.0, -1.0), n, 1.0 / 1.33);
    vec2 side = t.xy * 1.33; // out of the water through the flat glass into air
    float tz = sqrt(max(1e-6, 1.0 - dot(side, side)));
    vec3 seen = texture(source, (gl_FragCoord.xy + side / tz * depthPx) / size).rgb;
    float rim = smoothstep(0.55, 1.0, rho);
    vec3 c = seen * (1.0 - 0.5 * rim);
    float spec = pow(max(dot(n, normalize(vec3(up * 0.55, 1.0))), 0.0), 70.0);
    float gather = smoothstep(0.5, 0.95, rho) * max(0.0, r.y);
    c += vec3(0.85) * spec * fade + seen * 0.3 * gather;
    colour = vec4(c, coverage * vShape.z);
})";

GLuint compile(GLenum type, const char* source) {
    const GLuint shader = glCreateShader(type);
    glShaderSource(shader, 1, &source, nullptr);
    glCompileShader(shader);
    GLint ok = 0;
    glGetShaderiv(shader, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char log[2048] = {};
        glGetShaderInfoLog(shader, sizeof(log), nullptr, log);
        glDeleteShader(shader);
        throw std::runtime_error(std::string("shader compile failed: ") + log);
    }
    return shader;
}

GLuint link(const char* vertex, const char* fragment) {
    const GLuint vs = compile(GL_VERTEX_SHADER, vertex), fs = compile(GL_FRAGMENT_SHADER, fragment);
    const GLuint program = glCreateProgram();
    glAttachShader(program, vs);
    glAttachShader(program, fs);
    glLinkProgram(program);
    glDeleteShader(vs);
    glDeleteShader(fs);
    GLint ok = 0;
    glGetProgramiv(program, GL_LINK_STATUS, &ok);
    if (!ok) {
        char log[2048] = {};
        glGetProgramInfoLog(program, sizeof(log), nullptr, log);
        glDeleteProgram(program);
        throw std::runtime_error(std::string("shader link failed: ") + log);
    }
    return program;
}

Colour colourOf(SegmentKind kind) {
    switch (kind) {
    case SegmentKind::ruler: return {1.0f, 1.0f, 1.0f};
    case SegmentKind::room: return {0.43f, 0.43f, 0.43f};
    case SegmentKind::seamBar: return {1.0f, 0.84f, 0.0f};
    case SegmentKind::nearPost: return {1.0f, 0.24f, 0.24f};
    case SegmentKind::farPost: return {0.0f, 0.78f, 1.0f};
    }
    return {1, 0, 1};
}

void addLine(std::vector<Vertex>& v, const Vec3& a, const Vec3& b, const Colour& c) {
    v.push_back({float(a.x), float(a.y), float(a.z), c[0], c[1], c[2]});
    v.push_back({float(b.x), float(b.y), float(b.z), c[0], c[1], c[2]});
}

// A square prism around segment a-b; faces flat-shaded by a fixed light so depth reads clearly.
void addBox(std::vector<Vertex>& v, const Vec3& a, const Vec3& b, double half, const Colour& c) {
    const Vec3 d = portal::normalized(b - a);
    const Vec3 reference = std::abs(d.y) < 0.9 ? Vec3{0, 1, 0} : Vec3{1, 0, 0};
    const Vec3 u = portal::normalized(portal::cross(d, reference)), w = portal::cross(d, u);
    const Vec3 light = portal::normalized({0.3, 0.5, 1.0});
    auto corner = [&](const Vec3& end, int su, int sw) { return end + u * (su * half) + w * (sw * half); };
    auto quad = [&](const Vec3& p0, const Vec3& p1, const Vec3& p2, const Vec3& p3, const Vec3& normal) {
        const float shade = float(0.55 + 0.45 * std::max(0.0, std::abs(portal::dot(normal, light))));
        const Colour s{c[0] * shade, c[1] * shade, c[2] * shade};
        for (const Vec3* p : {&p0, &p1, &p2, &p0, &p2, &p3})
            v.push_back({float(p->x), float(p->y), float(p->z), s[0], s[1], s[2]});
    };
    quad(corner(a, 1, -1), corner(b, 1, -1), corner(b, 1, 1), corner(a, 1, 1), u);
    quad(corner(a, -1, 1), corner(b, -1, 1), corner(b, -1, -1), corner(a, -1, -1), -u);
    quad(corner(a, 1, 1), corner(b, 1, 1), corner(b, -1, 1), corner(a, -1, 1), w);
    quad(corner(a, -1, -1), corner(b, -1, -1), corner(b, 1, -1), corner(a, 1, -1), -w);
    quad(corner(a, -1, -1), corner(a, 1, -1), corner(a, 1, 1), corner(a, -1, 1), -d);
    quad(corner(b, -1, 1), corner(b, 1, 1), corner(b, 1, -1), corner(b, -1, -1), d);
}

// The scene turn of a view family (frame.hpp): p -> R_x(angle) (p - pivot) + pivot, column-major.
Mat4 sceneTurn(double angle, const Vec3& pivot) {
    Mat4 m = Mat4::identity();
    const double c = std::cos(angle), s = std::sin(angle);
    m.m[5] = c, m.m[6] = s, m.m[9] = -s, m.m[10] = c;
    m.m[12] = 0;
    m.m[13] = pivot.y - (c * pivot.y - s * pivot.z);
    m.m[14] = pivot.z - (s * pivot.y + c * pivot.z);
    return m;
}

Vec3 point(const Mat4& m, const Vec3& p) {
    const auto r = m.apply({p.x, p.y, p.z, 1});
    return {r[0], r[1], r[2]};
}

Vec3 direction(const Mat4& m, const Vec3& d) {
    const auto r = m.apply({d.x, d.y, d.z, 0});
    return {r[0], r[1], r[2]};
}

std::array<float, 16> toFloat(const Mat4& m) {
    std::array<float, 16> out{};
    for (int i = 0; i < 16; ++i) out[i] = float(m.m[i]);
    return out;
}

bool isSoftware(const std::string& renderer) {
    for (const char* name : {"llvmpipe", "softpipe", "swrast", "Software"})
        if (renderer.find(name) != std::string::npos) return true;
    return false;
}

} // namespace

struct RasterSceneRenderer::Impl {
    RuntimeConfig runtime;
    std::unique_ptr<OffscreenGlContext> context;
    std::string vendor, renderer, version;
    GLuint sceneProgram = 0, overlayProgram = 0, sceneVao = 0, sceneVbo = 0, overlayVao = 0, overlayVbo = 0;
    GLuint edgeProgram = 0, edgeVao = 0;
    GLint edgeStrength = -1, edgeSize = -1, edgeBand = -1;
    GLuint insetProgram = 0, insetTexture = 0;
    GLint insetRect = -1, insetAlpha = -1, insetPicture = -1;
    GLuint glassProgram = 0, glassVao = 0, glassVbo = 0;
    GLint glassSource = -1, glassSize = -1, glassDepth = -1, glassUp = -1, glassFade = -1;
    uint64_t insetSerial = 0;
    GLint viewProjectionLocation = -1;
    // Scene packs (M5): the committed scene and one being built for a change.
    ScenePrograms scenePrograms;
    std::unique_ptr<SceneGpu> scene, pendingScene;
    bool pendingFoundation = false;    // a change back to foundation_lab is pending
    std::map<std::string, Surface> surfaces;
    std::vector<std::string> surfaceOrder; // configuration order: a surface's timecode markers (timecode.hpp)
    Screens screens;                       // as configured: where the screen markers go (the seams, screen_markers.hpp)
    uint64_t surfaceBytes = 0;
    uint64_t sceneBytes() const { return (scene ? scene->bytes() : 0) + (pendingScene ? pendingScene->bytes() : 0); }
    GLsizei triangleCount = 0, sharedLineFirst = 0, sharedLineCount = 0;
    std::map<std::string, std::pair<GLsizei, GLsizei>> rulers; // per surface: first, count

    struct Target {
        std::string id;
        int width = 0, height = 0;
        GLuint fbo = 0, colour = 0, depth = 0;
        std::vector<GLuint> pbos;
        std::vector<bool> busy;
        GLuint copyFbo = 0, copyTexture = 0; // the surface as drawn, for the glass drops (made when first needed)
    };
    std::map<std::string, Target> targets;
    struct Cycle {
        uint64_t frameSetNumber = 0, generation = 0;
        GLsync fence = nullptr;
        std::vector<std::pair<std::string, int>> reads;
        int64_t submittedNs = 0;
    };
    std::deque<Cycle> inflight;
    uint64_t generation = 0;
    RendererCounters counters;
    std::shared_ptr<PixelBufferPool> pool;

    explicit Impl(const RuntimeConfig& config, bool presentable) : runtime(config) {
        context = std::make_unique<OffscreenGlContext>(presentable);
        auto text = [](GLenum name) {
            const auto* s = reinterpret_cast<const char*>(glGetString(name));
            return std::string(s ? s : "");
        };
        vendor = text(GL_VENDOR);
        renderer = text(GL_RENDERER);
        version = text(GL_VERSION);
        sceneProgram = link(kSceneVertex, kFragment);
        overlayProgram = link(kOverlayVertex, kFragment);
        edgeProgram = link(kEdgeVertex, kEdgeFragment);
        edgeStrength = glGetUniformLocation(edgeProgram, "strength");
        edgeSize = glGetUniformLocation(edgeProgram, "size");
        edgeBand = glGetUniformLocation(edgeProgram, "band");
        glGenVertexArrays(1, &edgeVao);
        insetProgram = link(kInsetVertex, kInsetFragment);
        insetRect = glGetUniformLocation(insetProgram, "rect");
        insetAlpha = glGetUniformLocation(insetProgram, "alpha");
        insetPicture = glGetUniformLocation(insetProgram, "picture");
        glGenTextures(1, &insetTexture);
        glassProgram = link(kGlassVertex, kGlassFragment);
        glassSource = glGetUniformLocation(glassProgram, "source");
        glassSize = glGetUniformLocation(glassProgram, "size");
        glassDepth = glGetUniformLocation(glassProgram, "depthPx");
        glassUp = glGetUniformLocation(glassProgram, "up");
        glassFade = glGetUniformLocation(glassProgram, "fade");
        glGenVertexArrays(1, &glassVao);
        glGenBuffers(1, &glassVbo);
        glBindVertexArray(glassVao);
        glBindBuffer(GL_ARRAY_BUFFER, glassVbo);
        for (GLuint k = 0; k < 2; ++k) {
            glEnableVertexAttribArray(k);
            glVertexAttribPointer(k, 4, GL_FLOAT, GL_FALSE, 8 * sizeof(float), reinterpret_cast<void*>(k * 4 * sizeof(float)));
            glVertexAttribDivisor(k, 1);
        }
        glBindVertexArray(0);
        viewProjectionLocation = glGetUniformLocation(sceneProgram, "viewProjection");
        scenePrograms.create();
        for (GLuint* vao : {&sceneVao, &overlayVao}) glGenVertexArrays(1, vao);
        for (GLuint* vbo : {&sceneVbo, &overlayVbo}) glGenBuffers(1, vbo);
        for (auto [vao, vbo] : {std::pair{sceneVao, sceneVbo}, std::pair{overlayVao, overlayVbo}}) {
            glBindVertexArray(vao);
            glBindBuffer(GL_ARRAY_BUFFER, vbo);
            glEnableVertexAttribArray(0);
            glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(Vertex), reinterpret_cast<void*>(0));
            glEnableVertexAttribArray(1);
            glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, sizeof(Vertex), reinterpret_cast<void*>(3 * sizeof(float)));
        }
        glBindVertexArray(0);
        require(glGetError() == GL_NO_ERROR, "OpenGL setup error");
    }

    ~Impl() {
        if (!context) return;
        context->makeCurrent();
        drain();
        for (auto& [id, t] : targets) destroy(t);
        scene.reset();
        pendingScene.reset();
        scenePrograms.destroy();
        glDeleteProgram(sceneProgram);
        glDeleteProgram(overlayProgram);
        glDeleteProgram(edgeProgram);
        glDeleteVertexArrays(1, &edgeVao);
        glDeleteProgram(insetProgram);
        glDeleteTextures(1, &insetTexture);
        glDeleteProgram(glassProgram);
        glDeleteVertexArrays(1, &glassVao);
        glDeleteBuffers(1, &glassVbo);
        glDeleteVertexArrays(1, &sceneVao);
        glDeleteVertexArrays(1, &overlayVao);
        glDeleteBuffers(1, &sceneVbo);
        glDeleteBuffers(1, &overlayVbo);
        context.reset();
    }

    // Several renderers may share a thread (tests); each public call uses its own context.
    void makeCurrent() {
        context->makeCurrent();
    }

    void destroy(Target& t) {
        glDeleteFramebuffers(1, &t.fbo);
        glDeleteRenderbuffers(1, &t.colour);
        glDeleteRenderbuffers(1, &t.depth);
        glDeleteBuffers(GLsizei(t.pbos.size()), t.pbos.data());
        if (t.copyFbo) {
            glDeleteFramebuffers(1, &t.copyFbo);
            glDeleteTextures(1, &t.copyTexture);
            surfaceBytes -= uint64_t(t.width) * t.height * 4;
        }
        t = Target{};
    }

    // SPEC 12.8: the drops on this surface's glass at the motion time, over what was drawn. Their cost
    // is the motion's (motion.max_cost_ms): validation measures it with the rest of the motion.
    void drawGlassDrops(Target& t, const Surface& sf, const MotionEffect& g, const MotionWind& wind, int64_t timeNs, double fade, double rainScale) {
        const int64_t started = nowNs();
        const GlassSurface glass = glassSurfaceOf(sf);
        const GlassDropsFrame f = evaluateGlassDrops(g, wind, timeNs, glass, rainScale);
        counters.glassDrops += f.drops.size();
        counters.glassDropsDropped += uint64_t(f.dropped);
        counters.glassEvaluateMs += double(nowNs() - started) / 1e6;
        if (f.drops.empty() || glass.widthMm <= 0 || glass.heightMm <= 0) return;
        if (!t.copyFbo) {
            glGenTextures(1, &t.copyTexture);
            glBindTexture(GL_TEXTURE_2D, t.copyTexture);
            glTexImage2D(GL_TEXTURE_2D, 0, GL_SRGB8_ALPHA8, t.width, t.height, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
            glGenFramebuffers(1, &t.copyFbo);
            glBindFramebuffer(GL_FRAMEBUFFER, t.copyFbo);
            glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, t.copyTexture, 0);
            require(glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE, "cannot create the glass-drop copy of surface " + t.id);
            surfaceBytes += uint64_t(t.width) * t.height * 4;
            counters.ownedGpuBytes = surfaceBytes + sceneBytes();
        }
        // The surface as drawn: the drops read it (they never read what they write).
        glBindFramebuffer(GL_READ_FRAMEBUFFER, t.fbo);
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER, t.copyFbo);
        glBlitFramebuffer(0, 0, t.width, t.height, 0, 0, t.width, t.height, GL_COLOR_BUFFER_BIT, GL_NEAREST);
        glBindFramebuffer(GL_FRAMEBUFFER, t.fbo);
        const double sx = t.width / glass.widthMm, sy = t.height / glass.heightMm, scale = 0.5 * (sx + sy);
        std::vector<float> data;
        data.reserve(f.drops.size() * 8);
        for (const auto& d : f.drops) {
            double fx = d.flow[0] * sx, fy = d.flow[1] * sy;
            const double fl = std::hypot(fx, fy);
            if (fl > 1e-9) fx /= fl, fy /= fl;
            else fx = 0, fy = -1;
            for (double v : {d.xMm * sx, d.yMm * sy, d.radiusMm * scale, d.stretch, fx, fy, d.alpha, 0.0}) data.push_back(float(v));
        }
        double ux = -glass.gravity[0] * sx, uy = -glass.gravity[1] * sy;
        const double ul = std::hypot(ux, uy);
        if (ul > 1e-6) ux /= ul, uy /= ul;
        else ux = 0, uy = 1; // a level glass: towards the top of the picture
        glBindBuffer(GL_ARRAY_BUFFER, glassVbo);
        glBufferData(GL_ARRAY_BUFFER, GLsizeiptr(data.size() * sizeof(float)), data.data(), GL_STREAM_DRAW);
        glDisable(GL_DEPTH_TEST);
        glEnable(GL_BLEND);
        glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
        glUseProgram(glassProgram);
        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, t.copyTexture);
        glUniform1i(glassSource, 0);
        glUniform2f(glassSize, float(t.width), float(t.height));
        glUniform1f(glassDepth, float(kGlassDropVirtualDepthMm * scale));
        glUniform2f(glassUp, float(ux), float(uy));
        glUniform1f(glassFade, float(std::clamp(fade, 0.0, 1.0)));
        glBindVertexArray(glassVao);
        glDrawArraysInstanced(GL_TRIANGLE_STRIP, 0, 4, GLsizei(f.drops.size()));
        glBindVertexArray(0);
        glBindTexture(GL_TEXTURE_2D, 0);
        glDisable(GL_BLEND);
    }

    // Waits for every in-flight cycle so no resource is freed or reused before its fence.
    void drain() {
        for (auto& c : inflight) {
            glClientWaitSync(c.fence, GL_SYNC_FLUSH_COMMANDS_BIT, 1'000'000'000ull);
            glDeleteSync(c.fence);
            for (const auto& [id, slot] : c.reads) {
                auto t = targets.find(id);
                if (t != targets.end()) t->second.busy[size_t(slot)] = false;
            }
            ++counters.discardedCycles;
        }
        inflight.clear();
    }

    Target create(const Surface& s) {
        Target t;
        t.id = s.id;
        t.width = s.outputWidth;
        t.height = s.outputHeight;
        glGenFramebuffers(1, &t.fbo);
        glGenRenderbuffers(1, &t.colour);
        glGenRenderbuffers(1, &t.depth);
        glBindRenderbuffer(GL_RENDERBUFFER, t.colour);
        glRenderbufferStorage(GL_RENDERBUFFER, GL_SRGB8_ALPHA8, t.width, t.height);
        glBindRenderbuffer(GL_RENDERBUFFER, t.depth);
        glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT24, t.width, t.height);
        glBindFramebuffer(GL_FRAMEBUFFER, t.fbo);
        glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, t.colour);
        glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, t.depth);
        const bool complete = glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
        t.pbos.resize(size_t(runtime.pboSlotsPerSurface));
        t.busy.assign(t.pbos.size(), false);
        glGenBuffers(GLsizei(t.pbos.size()), t.pbos.data());
        for (GLuint pbo : t.pbos) {
            glBindBuffer(GL_PIXEL_PACK_BUFFER, pbo);
            glBufferData(GL_PIXEL_PACK_BUFFER, GLsizeiptr(t.width) * t.height * 4, nullptr, GL_STREAM_READ);
        }
        glBindBuffer(GL_PIXEL_PACK_BUFFER, 0);
        if (!complete || glGetError() != GL_NO_ERROR) {
            destroy(t);
            throw std::runtime_error("cannot create the render target for surface " + s.id);
        }
        return t;
    }

    void buildFoundation(const Screens& screens) {
        const auto scene = diagnosticScene(screens);
        std::vector<Vertex> triangles, shared;
        std::map<std::string, std::vector<Vertex>> perSurface;
        for (const auto& seg : scene) {
            switch (seg.kind) {
            case SegmentKind::room: addLine(shared, seg.p0, seg.p1, colourOf(seg.kind)); break;
            case SegmentKind::ruler: addLine(perSurface[seg.surfaceId], seg.p0, seg.p1, colourOf(seg.kind)); break;
            case SegmentKind::seamBar: addBox(triangles, seg.p0, seg.p1, 0.006, colourOf(seg.kind)); break;
            case SegmentKind::nearPost:
            case SegmentKind::farPost: addBox(triangles, seg.p0, seg.p1, 0.012, colourOf(seg.kind)); break;
            }
        }
        std::vector<Vertex> all = triangles;
        triangleCount = GLsizei(triangles.size());
        sharedLineFirst = GLsizei(all.size());
        sharedLineCount = GLsizei(shared.size());
        all.insert(all.end(), shared.begin(), shared.end());
        rulers.clear();
        for (const auto& [id, lines] : perSurface) {
            rulers[id] = {GLsizei(all.size()), GLsizei(lines.size())};
            all.insert(all.end(), lines.begin(), lines.end());
        }
        glBindBuffer(GL_ARRAY_BUFFER, sceneVbo);
        glBufferData(GL_ARRAY_BUFFER, GLsizeiptr(all.size() * sizeof(Vertex)), all.data(), GL_STATIC_DRAW);
    }

    // SPEC 10.5: the edges of every surface towards where the eye left, darkened by the same rule
    // (the direction projected on the surface's right and up axes). Drawn last, like overlays.
    // The family's inset (frame.hpp) over the target, blended by its alpha; sRGB in, sRGB out.
    void drawInset(const ViewFamily& family) {
        const ScreenInset& in = *family.inset;
        if (in.width <= 0 || in.height <= 0 || in.rgba.size() != size_t(in.width) * size_t(in.height) * 4) return;
        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, insetTexture);
        if (in.serial != insetSerial) {
            glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
            glTexImage2D(GL_TEXTURE_2D, 0, GL_SRGB8_ALPHA8, in.width, in.height, 0, GL_RGBA, GL_UNSIGNED_BYTE, in.rgba.data());
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
            insetSerial = in.serial;
        }
        const auto& r = family.insetRect;
        glEnable(GL_BLEND);
        glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
        glUseProgram(insetProgram);
        glUniform4f(insetRect, float(r[0] * 2 - 1), float(r[1] * 2 - 1), float((r[0] + r[2]) * 2 - 1), float((r[1] + r[3]) * 2 - 1));
        glUniform1f(insetAlpha, float(std::clamp(family.insetAlpha, 0.0, 1.0)));
        glUniform1i(insetPicture, 0);
        glBindVertexArray(edgeVao);
        glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
        glDisable(GL_BLEND);
        glBindTexture(GL_TEXTURE_2D, 0);
    }

    void drawEdgeDim(const Target& t, const Surface& sf, const RenderEye& eye) {
        const Vec3 right = portal::normalized(sf.b - sf.a), up = portal::normalized(sf.c - sf.a);
        const double along = portal::dot(eye.edgeDimDirection, right), upward = portal::dot(eye.edgeDimDirection, up);
        const double k = eye.edgeDimStrength;
        const float strength[4] = {float(k * std::max(0.0, -along)), float(k * std::max(0.0, along)), float(k * std::max(0.0, -upward)),
                                   float(k * std::max(0.0, upward))};
        if (std::max({strength[0], strength[1], strength[2], strength[3]}) <= 0) return;
        glEnable(GL_BLEND);
        glBlendFunc(GL_DST_COLOR, GL_ZERO);
        glUseProgram(edgeProgram);
        glUniform4fv(edgeStrength, 1, strength);
        glUniform2f(edgeSize, float(t.width), float(t.height));
        glUniform1f(edgeBand, float(0.08 * std::min(t.width, t.height)));
        glBindVertexArray(edgeVao);
        glDrawArrays(GL_TRIANGLES, 0, 3);
        glDisable(GL_BLEND);
    }

    // The frame-set number as 16 black/white cells after a red marker, top right: identical on
    // every surface of one set, so an external camera can match surfaces (SPEC 13.5, F24).
    void drawSetCode(const Target& t, uint64_t number) {
        const int cell = std::max(8, int(std::lround(t.height / 40.0)));
        const int top = t.height - 4, right = t.width - 4;
        std::vector<Vertex> v;
        auto quad = [&](int x0, int y0, int x1, int y1, const Colour& c) {
            auto nx = [&](int x) { return float(2.0 * x / t.width - 1.0); };
            auto ny = [&](int y) { return float(2.0 * y / t.height - 1.0); };
            const Vertex a{nx(x0), ny(y0), 0, c[0], c[1], c[2]}, b{nx(x1), ny(y0), 0, c[0], c[1], c[2]},
                d{nx(x1), ny(y1), 0, c[0], c[1], c[2]}, e{nx(x0), ny(y1), 0, c[0], c[1], c[2]};
            for (const Vertex& p : {a, b, d, a, d, e}) v.push_back(p);
        };
        for (int bit = 0; bit < 16; ++bit) {
            const int x1 = right - bit * cell;
            const bool on = (number >> bit) & 1u;
            quad(x1 - cell, top - cell, x1, top, on ? Colour{1, 1, 1} : Colour{0, 0, 0});
        }
        const int markerRight = right - 16 * cell;
        quad(markerRight - cell, top - cell, markerRight, top, {1, 0, 0});
        glBindBuffer(GL_ARRAY_BUFFER, overlayVbo);
        glBufferData(GL_ARRAY_BUFFER, GLsizeiptr(v.size() * sizeof(Vertex)), v.data(), GL_STREAM_DRAW);
        glUseProgram(overlayProgram);
        glBindVertexArray(overlayVao);
        glDrawArrays(GL_TRIANGLES, 0, GLsizei(v.size()));
    }

    // The stereo mode's screen markers (screen_markers.hpp): pixels (y down from the top) to NDC (y up).
    void drawScreenMarkers(const Target& t, const Surface& surface, int surfaceIndex, const ScreenMarkerSettings& settings) {
        std::vector<Vertex> v;
        for (const auto& r : screenMarkerRects(surface, surfaceIndex, screenMarkerSpots(screens, surface.id, settings), settings)) {
            const float x0 = float(2 * r.x0 / t.width - 1), x1 = float(2 * r.x1 / t.width - 1);
            const float y0 = float(1 - 2 * r.y0 / t.height), y1 = float(1 - 2 * r.y1 / t.height);
            const float c = r.dark ? 0.0f : 1.0f;
            const Vertex a{x0, y0, 0, c, c, c}, b{x1, y0, 0, c, c, c}, d{x1, y1, 0, c, c, c}, e{x0, y1, 0, c, c, c};
            for (const Vertex& q : {a, b, d, a, d, e}) v.push_back(q);
        }
        glBindBuffer(GL_ARRAY_BUFFER, overlayVbo);
        glBufferData(GL_ARRAY_BUFFER, GLsizeiptr(v.size() * sizeof(Vertex)), v.data(), GL_STREAM_DRAW);
        glUseProgram(overlayProgram);
        glBindVertexArray(overlayVao);
        glDrawArrays(GL_TRIANGLES, 0, GLsizei(v.size()));
    }

    // The display timecode panel (timecode.hpp) in the middle of the surface, over everything.
    void drawTimecode(const Target& t, int surfaceIndex, uint32_t code) {
        const TimecodePlacement place = timecodePlacement(t.width, t.height);
        std::vector<Vertex> v;
        for (const auto& r : timecodeRects(surfaceIndex, code)) {
            // Cells (y down from the panel's top) to NDC (y up).
            const float x0 = float(2 * (place.left + r.x0 * place.cell) / t.width - 1), x1 = float(2 * (place.left + r.x1 * place.cell) / t.width - 1);
            const float y0 = float(1 - 2 * (place.top + r.y0 * place.cell) / t.height), y1 = float(1 - 2 * (place.top + r.y1 * place.cell) / t.height);
            const float c = r.dark ? 0.0f : 1.0f;
            const Vertex a{x0, y0, 0, c, c, c}, b{x1, y0, 0, c, c, c}, d{x1, y1, 0, c, c, c}, e{x0, y1, 0, c, c, c};
            for (const Vertex& q : {a, b, d, a, d, e}) v.push_back(q);
        }
        glBindBuffer(GL_ARRAY_BUFFER, overlayVbo);
        glBufferData(GL_ARRAY_BUFFER, GLsizeiptr(v.size() * sizeof(Vertex)), v.data(), GL_STREAM_DRAW);
        glUseProgram(overlayProgram);
        glBindVertexArray(overlayVao);
        glDrawArrays(GL_TRIANGLES, 0, GLsizei(v.size()));
    }
};

RasterSceneRenderer::RasterSceneRenderer(const RuntimeConfig& runtime, bool presentable)
    : impl_(std::make_unique<Impl>(runtime, presentable)) {}
RasterSceneRenderer::~RasterSceneRenderer() = default;

void RasterSceneRenderer::configure(const Screens& screens, uint64_t surfaceSetGeneration) {
    auto& p = *impl_;
    p.makeCurrent();
    uint64_t bytes = 0;
    for (const auto& s : screens.layout.surfaces)
        if (s.enabled) bytes += uint64_t(s.outputWidth) * s.outputHeight * (8 + 4ull * p.runtime.pboSlotsPerSurface);
    require(bytes + p.sceneBytes() <= p.runtime.maxOwnedGpuBytes, "estimated owned GPU memory " + std::to_string(bytes + p.sceneBytes()) +
                                                                       " bytes exceeds max_owned_gpu_bytes; configuration kept");
    p.drain();
    std::map<std::string, Impl::Target> next;
    for (const auto& s : screens.layout.surfaces) {
        if (!s.enabled) continue;
        auto old = p.targets.find(s.id);
        if (old != p.targets.end() && old->second.width == s.outputWidth && old->second.height == s.outputHeight) {
            next[s.id] = old->second;
            p.targets.erase(old);
        } else next[s.id] = p.create(s);
    }
    for (auto& [id, t] : p.targets) p.destroy(t);
    p.targets.swap(next);
    p.buildFoundation(screens);
    p.surfaces.clear();
    p.surfaceOrder.clear();
    for (const auto& sf : screens.layout.surfaces) {
        p.surfaces[sf.id] = sf;
        p.surfaceOrder.push_back(sf.id);
    }
    p.screens = screens;
    p.generation = surfaceSetGeneration;
    p.surfaceBytes = bytes;
    p.counters.ownedGpuBytes = bytes + p.sceneBytes();
    require(glGetError() == GL_NO_ERROR, "OpenGL error while configuring surfaces");
}

void RasterSceneRenderer::beginScene(std::shared_ptr<const PreparedScene> scene) {
    auto& p = *impl_;
    p.makeCurrent();
    p.pendingScene.reset();
    p.pendingFoundation = false;
    if (!scene) {
        p.pendingFoundation = true;
        return;
    }
    const uint64_t current = p.scene ? p.scene->bytes() : 0;
    require(p.surfaceBytes + current + scene->gpuBytes() <= p.runtime.maxOwnedGpuBytes,
            "scene " + scene->packId + " needs " + std::to_string(scene->gpuBytes()) +
                " GPU bytes; with the surfaces and the current scene that exceeds max_owned_gpu_bytes");
    p.pendingScene = std::make_unique<SceneGpu>(std::move(scene), p.scenePrograms);
    p.counters.ownedGpuBytes = p.surfaceBytes + p.sceneBytes();
}

bool RasterSceneRenderer::buildScene(int64_t budgetNs) {
    auto& p = *impl_;
    if (p.pendingFoundation) return true;
    if (!p.pendingScene) return true;
    p.makeCurrent();
    try {
        return p.pendingScene->build(budgetNs);
    } catch (...) {
        p.pendingScene.reset();
        p.counters.ownedGpuBytes = p.surfaceBytes + p.sceneBytes();
        throw;
    }
}

bool RasterSceneRenderer::scenePending() const { return impl_->pendingFoundation || impl_->pendingScene != nullptr; }

void RasterSceneRenderer::commitScene() {
    auto& p = *impl_;
    p.makeCurrent();
    require(scenePending(), "no scene change pending");
    require(p.pendingFoundation || p.pendingScene->ready(), "the pending scene is not built yet");
    p.drain(); // cycles in flight may still read the old scene's textures
    p.scene = std::move(p.pendingScene);
    p.pendingFoundation = false;
    p.counters.ownedGpuBytes = p.surfaceBytes + p.sceneBytes();
    p.counters.sceneGpuBytes = p.scene ? p.scene->bytes() : 0;
}

void RasterSceneRenderer::abortScene() {
    impl_->makeCurrent();
    impl_->pendingScene.reset();
    impl_->pendingFoundation = false;
    impl_->counters.ownedGpuBytes = impl_->surfaceBytes + impl_->sceneBytes();
}

std::string RasterSceneRenderer::sceneId() const { return impl_->scene ? impl_->scene->scene().packId : "foundation_lab"; }

void RasterSceneRenderer::uploadVideos(const std::vector<std::pair<std::string, std::shared_ptr<const VideoFrame>>>& frames) {
    auto& p = *impl_;
    if (!p.scene || frames.empty()) return;
    p.makeCurrent();
    const int64_t start = nowNs();
    const uint64_t before = p.counters.videoUploads;
    p.scene->uploadVideos(frames, p.counters.videoUploads);
    if (p.counters.videoUploads != before) p.counters.lastUploadMs = double(nowNs() - start) / 1e6;
}

void RasterSceneRenderer::setBufferPool(std::shared_ptr<PixelBufferPool> pool) { impl_->pool = std::move(pool); }

bool RasterSceneRenderer::canSubmit() const { return impl_->inflight.size() < size_t(impl_->runtime.maxInflightRenderCycles); }

void RasterSceneRenderer::submit(const ViewFamily& family) {
    auto& p = *impl_;
    p.makeCurrent();
    require(!family.readback || canSubmit(), "render submit beyond max_inflight_render_cycles");
    require(family.surfaceSetGeneration == p.generation, "view family generation does not match the configured surfaces");
    Impl::Cycle cycle;
    cycle.frameSetNumber = family.frameSetNumber;
    cycle.generation = family.surfaceSetGeneration;
    cycle.submittedNs = nowNs();
    require(family.packId == sceneId(), "view family scene " + family.packId + " is not the committed scene " + sceneId());
    uploadVideos(family.videoFrames);
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_LESS);
    const bool coverage = family.mode == RenderMode::coverage;
    const float clear = coverage ? 0.0f : 0.0070f; // linear for sRGB 0.08, the M3 background
    p.counters.glassDrops = p.counters.glassDropsDropped = 0; // this cycle's
    p.counters.glassEvaluateMs = 0;
    // The cycle's procedural motion, evaluated once for every surface (SPEC 12.7). Forced
    // displacement (validation) includes switched-off effects: the user may switch them on later.
    std::optional<MotionFrame> motion;
    if (p.scene && p.scene->scene().motion && !family.motionOff)
        motion = evaluateMotion(*p.scene->scene().motion, family.motionTimeNs, p.scene->scene().motionOrigin, p.scene->scene().backgroundNodeId,
                                family.forceDisplacement, &family.cues, family.rainScale);
    if (p.scene && !family.glows.empty() && !family.motionOff) {
        if (!motion) motion.emplace(); // a pack without motion.json still shows the game's light
        motion->glows.insert(motion->glows.end(), family.glows.begin(), family.glows.end());
    }
    if (p.scene && !family.particles.empty() && !family.motionOff) {
        if (!motion) motion.emplace(); // the light arrow without motion.json
        motion->particles.insert(motion->particles.end(), family.particles.begin(), family.particles.end());
    }
    for (const auto& view : family.targets) {
        auto found = p.targets.find(view.id);
        require(found != p.targets.end(), "no render target for surface " + view.id);
        auto& t = found->second;
        int slot = -1;
        for (size_t i = 0; i < t.busy.size(); ++i)
            if (!t.busy[i]) {
                slot = int(i);
                break;
            }
        require(slot >= 0, "no free pixel buffer for surface " + view.id);
        glBindFramebuffer(GL_FRAMEBUFFER, t.fbo);
        glViewport(0, 0, t.width, t.height);
        glEnable(GL_FRAMEBUFFER_SRGB);
        glClearColor(clear, clear, clear, coverage ? 0.0f : 1.0f);
        glClearDepth(1.0);
        glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
        glEnable(GL_DEPTH_TEST);
        // The scene's turn (runtime screen_tilt): its vertices go through the turn before the view's
        // projection; the eye and the surface go back through it for the direction lookups.
        const bool turned = family.sceneTurnRad != 0;
        const Mat4 turn = turned ? sceneTurn(family.sceneTurnRad, family.sceneTurnPivot) : Mat4::identity();
        const Mat4 back = turned ? sceneTurn(-family.sceneTurnRad, family.sceneTurnPivot) : Mat4::identity();
        const auto vp = toFloat(turned ? view.projection.vp * turn : view.projection.vp);
        if (p.scene) {
            const Surface& sf = p.surfaces.at(view.id);
            SurfaceDraw draw;
            draw.motion = motion ? &*motion : nullptr;
            draw.forceDisplacement = family.forceDisplacement;
            draw.forcedDirection = family.forcedDirection;
            draw.viewProjection = vp.data();
            std::vector<std::pair<std::string, std::array<float, 16>>> nodeVps;
            for (const auto& [id, model] : family.nodeTransforms)
                nodeVps.emplace_back(id, toFloat((turned ? view.projection.vp * turn : view.projection.vp) * model));
            if (!nodeVps.empty()) draw.nodeViewProjections = &nodeVps;
            draw.eye = point(back, family.eye.renderEyeWorldM);
            draw.corner = point(back, sf.a);
            draw.right = direction(back, sf.b - sf.a);
            draw.up = direction(back, sf.c - sf.a);
            draw.width = t.width;
            draw.height = t.height;
            p.scene->draw(draw, float(family.fade), coverage);
            // Raindrops on this surface's glass (SPEC 12.8): after the scene, fixed to the surface.
            if (!coverage && motion && p.scene->scene().motion)
                if (const MotionEffect* glass = p.scene->scene().motion->glassDrops(); glass && glass->enabled && family.glassDropsOn)
                    p.drawGlassDrops(t, sf, *glass, p.scene->scene().motion->wind, family.motionTimeNs, family.fade, family.rainScale);
        } else if (!coverage) {
            glUseProgram(p.sceneProgram);
            glUniformMatrix4fv(p.viewProjectionLocation, 1, GL_FALSE, vp.data());
            glBindVertexArray(p.sceneVao);
            glDrawArrays(GL_TRIANGLES, 0, p.triangleCount);
            glDrawArrays(GL_LINES, p.sharedLineFirst, p.sharedLineCount);
            const auto ruler = p.rulers.find(view.id);
            if (ruler != p.rulers.end()) glDrawArrays(GL_LINES, ruler->second.first, ruler->second.second);
        }
        glDisable(GL_DEPTH_TEST);
        if (!coverage && family.eye.edgeDimStrength > 0) p.drawEdgeDim(t, p.surfaces.at(view.id), family.eye);
        if (!coverage && family.inset && family.insetAlpha > 0 && view.id == family.insetSurface) p.drawInset(family);
        if (!coverage && family.drawSetCode && !family.screenMarkers.enabled) p.drawSetCode(t, family.frameSetNumber);
        if (!coverage && family.screenMarkers.enabled) {
            int index = 0; // among the enabled surfaces, in configuration order (screen_markers.hpp)
            for (const auto& id : p.surfaceOrder) {
                if (id == view.id) break;
                if (p.surfaces.at(id).enabled) ++index;
            }
            p.drawScreenMarkers(t, p.surfaces.at(view.id), index, family.screenMarkers);
        }
        if (!coverage && family.timecode >= 0) {
            const auto at = std::find(p.surfaceOrder.begin(), p.surfaceOrder.end(), view.id);
            const int index = int(at - p.surfaceOrder.begin());
            if (index < kTimecodeMaxSurfaces) p.drawTimecode(t, index, uint32_t(family.timecode));
        }
        glDisable(GL_FRAMEBUFFER_SRGB); // read the stored sRGB-coded bytes as they are
        if (!family.readback) continue;
        glBindBuffer(GL_PIXEL_PACK_BUFFER, t.pbos[size_t(slot)]);
        glReadPixels(0, 0, t.width, t.height, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
        glBindBuffer(GL_PIXEL_PACK_BUFFER, 0);
        t.busy[size_t(slot)] = true;
        cycle.reads.emplace_back(view.id, slot);
    }
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glBindVertexArray(0);
    if (!family.readback) {
        require(glGetError() == GL_NO_ERROR, "OpenGL error while rendering");
        ++p.counters.presentedOnlyCycles;
        return;
    }
    cycle.fence = glFenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE, 0);
    glFlush();
    require(glGetError() == GL_NO_ERROR, "OpenGL error while rendering");
    p.inflight.push_back(std::move(cycle));
    ++p.counters.submittedCycles;
}

void RasterSceneRenderer::present(const std::string& surfaceId, int drawableWidth, int drawableHeight) {
    auto& p = *impl_;
    p.makeCurrent();
    const auto found = p.targets.find(surfaceId);
    require(found != p.targets.end(), "no render target for surface " + surfaceId);
    require(drawableWidth > 0 && drawableHeight > 0, "present needs a drawable size");
    // The stored bytes are sRGB-coded already: copy them as they are (no linear -> sRGB on the way).
    glDisable(GL_FRAMEBUFFER_SRGB);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, found->second.fbo);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, 0);
    glViewport(0, 0, drawableWidth, drawableHeight);
    glBlitFramebuffer(0, 0, found->second.width, found->second.height, 0, 0, drawableWidth, drawableHeight, GL_COLOR_BUFFER_BIT, GL_LINEAR);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    require(glGetError() == GL_NO_ERROR, "OpenGL error while presenting");
}

void* RasterSceneRenderer::nativeContext() const { return impl_->context->nativeHandle(); }

std::optional<SurfaceImage> RasterSceneRenderer::surfaceImage(const std::string& surfaceId) const {
    const auto found = impl_->targets.find(surfaceId);
    if (found == impl_->targets.end()) return std::nullopt;
    return SurfaceImage{found->second.colour, found->second.width, found->second.height};
}

RenderedSurface RasterSceneRenderer::readSurface(const std::string& surfaceId) {
    auto& p = *impl_;
    p.makeCurrent();
    const auto found = p.targets.find(surfaceId);
    require(found != p.targets.end(), "no render target for surface " + surfaceId);
    const auto& t = found->second;
    RenderedSurface s;
    s.id = surfaceId;
    s.width = t.width;
    s.height = t.height;
    s.rgba.resize(size_t(t.width) * t.height * 4);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, t.fbo);
    glPixelStorei(GL_PACK_ALIGNMENT, 1);
    glReadPixels(0, 0, t.width, t.height, GL_RGBA, GL_UNSIGNED_BYTE, s.rgba.data());
    glBindFramebuffer(GL_READ_FRAMEBUFFER, 0);
    require(glGetError() == GL_NO_ERROR, "OpenGL error while reading surface " + surfaceId);
    return s;
}

std::vector<RenderedSet> RasterSceneRenderer::poll(bool wait) {
    auto& p = *impl_;
    p.makeCurrent();
    std::vector<RenderedSet> out;
    while (!p.inflight.empty()) {
        auto& c = p.inflight.front();
        const GLenum status = glClientWaitSync(c.fence, wait ? GL_SYNC_FLUSH_COMMANDS_BIT : 0, wait ? 1'000'000'000ull : 0);
        if (status == GL_TIMEOUT_EXPIRED) break;
        require(status != GL_WAIT_FAILED, "OpenGL fence wait failed");
        const int64_t signalledNs = nowNs();
        RenderedSet set;
        set.frameSetNumber = c.frameSetNumber;
        set.surfaceSetGeneration = c.generation;
        set.submittedNs = c.submittedNs;
        for (const auto& [id, slot] : c.reads) {
            auto& t = p.targets.at(id);
            RenderedSurface s;
            s.id = id;
            s.width = t.width;
            s.height = t.height;
            const size_t bytes = size_t(t.width) * t.height * 4;
            if (p.pool) s.rgba = p.pool->acquire(bytes);
            else s.rgba.resize(bytes);
            glBindBuffer(GL_PIXEL_PACK_BUFFER, t.pbos[size_t(slot)]);
            const void* mapped = glMapBufferRange(GL_PIXEL_PACK_BUFFER, 0, GLsizeiptr(s.rgba.size()), GL_MAP_READ_BIT);
            require(mapped != nullptr, "cannot map pixel buffer");
            std::memcpy(s.rgba.data(), mapped, s.rgba.size());
            glUnmapBuffer(GL_PIXEL_PACK_BUFFER);
            t.busy[size_t(slot)] = false;
            set.surfaces.push_back(std::move(s));
        }
        glBindBuffer(GL_PIXEL_PACK_BUFFER, 0);
        glDeleteSync(c.fence);
        set.completedNs = nowNs();
        p.counters.lastGpuMs = double(signalledNs - c.submittedNs) / 1e6;
        p.counters.lastReadbackMs = double(set.completedNs - signalledNs) / 1e6;
        p.counters.maxReadbackMs = std::max(p.counters.maxReadbackMs, p.counters.lastReadbackMs);
        p.inflight.pop_front();
        ++p.counters.completedCycles;
        out.push_back(std::move(set));
    }
    return out;
}

std::string RasterSceneRenderer::glVendor() const { return impl_->vendor; }
std::string RasterSceneRenderer::glRenderer() const { return impl_->renderer; }
std::string RasterSceneRenderer::glVersion() const { return impl_->version; }
bool RasterSceneRenderer::softwareRenderer() const { return isSoftware(impl_->renderer); }

RendererCounters RasterSceneRenderer::counters() const {
    RendererCounters c = impl_->counters;
    c.inflightCycles = impl_->inflight.size();
    c.surfaces = impl_->targets.size();
    c.framebuffers = impl_->targets.size();
    c.pixelBuffers = 0;
    for (const auto& [id, t] : impl_->targets) c.pixelBuffers += t.pbos.size();
    return c;
}

} // namespace madoverse
