#include "madoverse/raster.hpp"

#include "madoverse/diagnostics.hpp"

#include <EGL/egl.h>
#include <EGL/eglext.h>
#define GL_GLEXT_PROTOTYPES 1
#include <GL/glcorearb.h>

#include <array>
#include <chrono>
#include <cmath>
#include <cstring>
#include <deque>
#include <map>
#include <mutex>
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
// The video plane: display coordinates (0,0 top-left) mapped to the coded picture by the stream's
// clockwise rotation; the texture is linear light with row 0 at the top of the coded picture.
const char* kVideoVertex = R"(#version 330 core
layout(location = 0) in vec3 position;
layout(location = 1) in vec2 display;
uniform mat4 viewProjection;
uniform int quarterTurns;
out vec2 coded;
void main() {
    vec2 d = display;
    if (quarterTurns == 1) coded = vec2(d.y, 1.0 - d.x);
    else if (quarterTurns == 2) coded = vec2(1.0 - d.x, 1.0 - d.y);
    else if (quarterTurns == 3) coded = vec2(1.0 - d.y, d.x);
    else coded = d;
    gl_Position = viewProjection * vec4(position, 1.0);
})";
const char* kVideoFragment = R"(#version 330 core
in vec2 coded;
uniform sampler2D picture;
out vec4 fragColour;
void main() { fragColour = vec4(texture(picture, coded).rgb, 1.0); })";
// Once per new picture: R'G'B' to linear light with the stream's transfer (SPEC 12.3), into a
// float texture whose mipmaps are then built in linear light.
const char* kFullscreenVertex = R"(#version 330 core
void main() {
    vec2 p = vec2(float((gl_VertexID << 1) & 2), float(gl_VertexID & 2));
    gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0);
})";
const char* kLinearizeFragment = R"(#version 330 core
uniform sampler2D raw;
uniform int transfer;
out vec4 fragColour;
void main() {
    vec3 c = texelFetch(raw, ivec2(gl_FragCoord.xy), 0).rgb;
    vec3 srgb = mix(c / 12.92, pow((c + 0.055) / 1.055, vec3(2.4)), step(0.04045, c));
    vec3 bt1886 = pow(c, vec3(2.4));
    fragColour = vec4(transfer == 0 ? srgb : bt1886, 1.0);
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

std::mutex& displayMutex() {
    static std::mutex m;
    return m;
}
int& liveRenderers() {
    static int n = 0;
    return n;
}

struct RasterSceneRenderer::Impl {
    RuntimeConfig runtime;
    EGLDisplay display = EGL_NO_DISPLAY;
    EGLSurface surface = EGL_NO_SURFACE;
    EGLContext context = EGL_NO_CONTEXT;
    std::string vendor, renderer, version;
    GLuint sceneProgram = 0, overlayProgram = 0, sceneVao = 0, sceneVbo = 0, overlayVao = 0, overlayVbo = 0;
    GLint viewProjectionLocation = -1;
    // Video layer.
    GLuint videoProgram = 0, linearizeProgram = 0, videoVao = 0, videoVbo = 0, emptyVao = 0;
    GLuint rawTexture = 0, linearTexture = 0, linearFbo = 0;
    GLint videoViewProjection = -1, videoQuarterTurns = -1, videoPicture = -1, linearizeRaw = -1, linearizeTransfer = -1;
    std::optional<VideoLayer> video;
    std::shared_ptr<const VideoFrame> uploaded;
    uint64_t surfaceBytes = 0, videoBytes = 0;
    GLsizei triangleCount = 0, sharedLineFirst = 0, sharedLineCount = 0;
    std::map<std::string, std::pair<GLsizei, GLsizei>> rulers; // per surface: first, count

    struct Target {
        std::string id;
        int width = 0, height = 0;
        GLuint fbo = 0, colour = 0, depth = 0;
        std::vector<GLuint> pbos;
        std::vector<bool> busy;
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

    explicit Impl(const RuntimeConfig& config) : runtime(config) {
        auto getPlatformDisplay = reinterpret_cast<PFNEGLGETPLATFORMDISPLAYEXTPROC>(eglGetProcAddress("eglGetPlatformDisplayEXT"));
        require(getPlatformDisplay != nullptr, "EGL surfaceless platform unavailable");
        display = getPlatformDisplay(EGL_PLATFORM_SURFACELESS_MESA, EGL_DEFAULT_DISPLAY, nullptr);
        EGLint major = 0, minor = 0;
        {
            std::lock_guard<std::mutex> lock(displayMutex());
            require(display != EGL_NO_DISPLAY && eglInitialize(display, &major, &minor), "surfaceless EGL initialize failed");
            ++liveRenderers();
        }
        require(eglBindAPI(EGL_OPENGL_API), "EGL OpenGL API unavailable");
        const EGLint configAttributes[] = {EGL_SURFACE_TYPE, EGL_PBUFFER_BIT, EGL_RENDERABLE_TYPE, EGL_OPENGL_BIT,
                                           EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8, EGL_NONE};
        EGLConfig eglConfig = nullptr;
        EGLint count = 0;
        require(eglChooseConfig(display, configAttributes, &eglConfig, 1, &count) && count == 1, "EGL pbuffer configuration unavailable");
        const EGLint pbuffer[] = {EGL_WIDTH, 1, EGL_HEIGHT, 1, EGL_NONE};
        const EGLint contextAttributes[] = {EGL_CONTEXT_MAJOR_VERSION, 3, EGL_CONTEXT_MINOR_VERSION, 3,
                                            EGL_CONTEXT_OPENGL_PROFILE_MASK, EGL_CONTEXT_OPENGL_CORE_PROFILE_BIT, EGL_NONE};
        surface = eglCreatePbufferSurface(display, eglConfig, pbuffer);
        context = eglCreateContext(display, eglConfig, EGL_NO_CONTEXT, contextAttributes);
        require(surface != EGL_NO_SURFACE && context != EGL_NO_CONTEXT && eglMakeCurrent(display, surface, surface, context),
                "EGL OpenGL 3.3 Core context failed");
        auto text = [](GLenum name) {
            const auto* s = reinterpret_cast<const char*>(glGetString(name));
            return std::string(s ? s : "");
        };
        vendor = text(GL_VENDOR);
        renderer = text(GL_RENDERER);
        version = text(GL_VERSION);
        sceneProgram = link(kSceneVertex, kFragment);
        overlayProgram = link(kOverlayVertex, kFragment);
        viewProjectionLocation = glGetUniformLocation(sceneProgram, "viewProjection");
        videoProgram = link(kVideoVertex, kVideoFragment);
        linearizeProgram = link(kFullscreenVertex, kLinearizeFragment);
        videoViewProjection = glGetUniformLocation(videoProgram, "viewProjection");
        videoQuarterTurns = glGetUniformLocation(videoProgram, "quarterTurns");
        videoPicture = glGetUniformLocation(videoProgram, "picture");
        linearizeRaw = glGetUniformLocation(linearizeProgram, "raw");
        linearizeTransfer = glGetUniformLocation(linearizeProgram, "transfer");
        glGenVertexArrays(1, &videoVao);
        glGenVertexArrays(1, &emptyVao);
        glGenBuffers(1, &videoVbo);
        glBindVertexArray(videoVao);
        glBindBuffer(GL_ARRAY_BUFFER, videoVbo);
        glEnableVertexAttribArray(0);
        glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 5 * sizeof(float), reinterpret_cast<void*>(0));
        glEnableVertexAttribArray(1);
        glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, 5 * sizeof(float), reinterpret_cast<void*>(3 * sizeof(float)));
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
        if (context == EGL_NO_CONTEXT) return;
        eglMakeCurrent(display, surface, surface, context);
        drain();
        for (auto& [id, t] : targets) destroy(t);
        destroyVideo();
        glDeleteProgram(videoProgram);
        glDeleteProgram(linearizeProgram);
        glDeleteVertexArrays(1, &videoVao);
        glDeleteVertexArrays(1, &emptyVao);
        glDeleteBuffers(1, &videoVbo);
        glDeleteProgram(sceneProgram);
        glDeleteProgram(overlayProgram);
        glDeleteVertexArrays(1, &sceneVao);
        glDeleteVertexArrays(1, &overlayVao);
        glDeleteBuffers(1, &sceneVbo);
        glDeleteBuffers(1, &overlayVbo);
        eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
        eglDestroyContext(display, context);
        if (surface != EGL_NO_SURFACE) eglDestroySurface(display, surface);
        // The surfaceless display is shared by every renderer of the process; terminating it
        // would invalidate the others, so only the last one does.
        std::lock_guard<std::mutex> lock(displayMutex());
        if (--liveRenderers() == 0) eglTerminate(display);
    }

    // Several renderers may share a thread (tests); each public call uses its own context.
    void makeCurrent() {
        if (eglGetCurrentContext() != context) require(eglMakeCurrent(display, surface, surface, context), "cannot make the EGL context current");
    }

    void destroyVideo() {
        if (rawTexture) glDeleteTextures(1, &rawTexture);
        if (linearTexture) glDeleteTextures(1, &linearTexture);
        if (linearFbo) glDeleteFramebuffers(1, &linearFbo);
        rawTexture = linearTexture = linearFbo = 0;
        uploaded.reset();
        video.reset();
        videoBytes = 0;
    }

    static uint64_t videoBytesFor(const VideoLayer& l) {
        const uint64_t pixels = uint64_t(l.width) * l.height;
        return pixels * 4 + pixels * 8 * 4 / 3; // R'G'B'A8 upload + RGBA16F linear with mipmaps
    }

    void createVideo(const VideoLayer& l) {
        glGenTextures(1, &rawTexture);
        glBindTexture(GL_TEXTURE_2D, rawTexture);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, l.width, l.height, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 0);
        glGenTextures(1, &linearTexture);
        glBindTexture(GL_TEXTURE_2D, linearTexture);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA16F, l.width, l.height, 0, GL_RGBA, GL_HALF_FLOAT, nullptr);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glGenerateMipmap(GL_TEXTURE_2D);
        glGenFramebuffers(1, &linearFbo);
        glBindFramebuffer(GL_FRAMEBUFFER, linearFbo);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, linearTexture, 0);
        const GLenum status = glCheckFramebufferStatus(GL_FRAMEBUFFER);
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
        glBindTexture(GL_TEXTURE_2D, 0);
        const GLenum error = glGetError();
        if (status != GL_FRAMEBUFFER_COMPLETE || error != GL_NO_ERROR) {
            destroyVideo();
            throw std::runtime_error("cannot create the video textures (framebuffer status " + std::to_string(status) + ", GL error " +
                                     std::to_string(error) + ")");
        }
        // The plane: display (0,0) is the top-left corner.
        const VideoPlane& q = l.plane;
        auto corner = [&](double dx, double dy) {
            const Vec3 p = q.center + q.right * ((dx - 0.5) * q.width) + q.up * ((0.5 - dy) * q.height);
            return std::array<float, 5>{float(p.x), float(p.y), float(p.z), float(dx), float(dy)};
        };
        std::vector<float> v;
        for (const auto& c : {corner(0, 1), corner(1, 1), corner(0, 0), corner(1, 0)}) v.insert(v.end(), c.begin(), c.end());
        glBindBuffer(GL_ARRAY_BUFFER, videoVbo);
        glBufferData(GL_ARRAY_BUFFER, GLsizeiptr(v.size() * sizeof(float)), v.data(), GL_STATIC_DRAW);
        video = l;
        videoBytes = videoBytesFor(l);
    }

    // Uploads a new picture once and linearises it; every surface then samples the same texture.
    void upload(const std::shared_ptr<const VideoFrame>& frame) {
        if (!video || !frame || frame == uploaded) return;
        if (frame->width != video->width || frame->height != video->height) return; // size change: keep the last picture
        const int64_t start = nowNs();
        glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
        glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, rawTexture);
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, frame->width, frame->height, GL_RGBA, GL_UNSIGNED_BYTE, frame->rgba.data());
        glBindFramebuffer(GL_FRAMEBUFFER, linearFbo);
        glViewport(0, 0, frame->width, frame->height);
        glDisable(GL_DEPTH_TEST);
        glDisable(GL_FRAMEBUFFER_SRGB);
        glUseProgram(linearizeProgram);
        glUniform1i(linearizeRaw, 0);
        glUniform1i(linearizeTransfer, video->transfer == "srgb" ? 0 : 1);
        glBindVertexArray(emptyVao);
        glDrawArrays(GL_TRIANGLES, 0, 3);
        glBindTexture(GL_TEXTURE_2D, linearTexture);
        glGenerateMipmap(GL_TEXTURE_2D);
        glBindTexture(GL_TEXTURE_2D, 0);
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
        uploaded = frame;
        ++counters.videoUploads;
        counters.lastUploadMs = double(nowNs() - start) / 1e6;
    }

    void drawVideo(const Mat4& vp) {
        if (!video || !uploaded) return;
        glUseProgram(videoProgram);
        const auto m = toFloat(vp);
        glUniformMatrix4fv(videoViewProjection, 1, GL_FALSE, m.data());
        glUniform1i(videoQuarterTurns, (video->rotationDegrees / 90) % 4);
        glUniform1i(videoPicture, 0);
        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, linearTexture);
        glBindVertexArray(videoVao);
        glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
        glBindTexture(GL_TEXTURE_2D, 0);
    }

    void destroy(Target& t) {
        glDeleteFramebuffers(1, &t.fbo);
        glDeleteRenderbuffers(1, &t.colour);
        glDeleteRenderbuffers(1, &t.depth);
        glDeleteBuffers(GLsizei(t.pbos.size()), t.pbos.data());
        t = Target{};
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

    void buildScene(const Screens& screens) {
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
};

VideoPlane defaultVideoPlane(const Screens& screens, double displayAspect, double distanceM, double fill) {
    require(displayAspect > 0 && distanceM > 0 && fill > 0, "invalid video plane parameters");
    const Surface* anchor = findSurface(screens, screens.anchorSurfaceId);
    if (!anchor)
        for (const auto& s : screens.layout.surfaces)
            if (s.enabled) {
                anchor = &s;
                break;
            }
    require(anchor != nullptr, "no surface for the video plane");
    const SurfaceFrame f = surfaceFrame(*anchor);
    const Vec3 middle = f.origin + f.axisR * (f.widthM / 2) + f.axisU * (f.heightM / 2);
    const Vec3 eye = screens.layout.referenceEye;
    const double eyeDistance = portal::dot(eye - middle, f.normal);
    require(eyeDistance > 0, "the reference eye is behind the anchor surface");
    const double k = (eyeDistance + distanceM) / eyeDistance;
    VideoPlane plane;
    plane.center = eye + (middle - eye) * k;
    plane.right = f.axisR;
    plane.up = f.axisU;
    plane.width = f.widthM * k * fill;
    plane.height = plane.width / displayAspect;
    return plane;
}

RasterSceneRenderer::RasterSceneRenderer(const RuntimeConfig& runtime) : impl_(std::make_unique<Impl>(runtime)) {}
RasterSceneRenderer::~RasterSceneRenderer() = default;

void RasterSceneRenderer::configure(const Screens& screens, uint64_t surfaceSetGeneration) {
    auto& p = *impl_;
    p.makeCurrent();
    uint64_t bytes = 0;
    for (const auto& s : screens.layout.surfaces)
        if (s.enabled) bytes += uint64_t(s.outputWidth) * s.outputHeight * (8 + 4ull * p.runtime.pboSlotsPerSurface);
    require(bytes + p.videoBytes <= p.runtime.maxOwnedGpuBytes, "estimated owned GPU memory " + std::to_string(bytes + p.videoBytes) +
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
    p.buildScene(screens);
    p.generation = surfaceSetGeneration;
    p.surfaceBytes = bytes;
    p.counters.ownedGpuBytes = bytes + p.videoBytes;
    require(glGetError() == GL_NO_ERROR, "OpenGL error while configuring surfaces");
}

void RasterSceneRenderer::setVideo(const std::optional<VideoLayer>& layer) {
    auto& p = *impl_;
    p.makeCurrent();
    if (layer) {
        require(layer->width > 0 && layer->height > 0 && layer->rotationDegrees % 90 == 0 && layer->plane.width > 0 && layer->plane.height > 0,
                "invalid video layer");
        require(layer->transfer == "bt1886" || layer->transfer == "srgb", "video transfer must be bt1886 or srgb");
        const uint64_t bytes = Impl::videoBytesFor(*layer);
        require(p.surfaceBytes + bytes <= p.runtime.maxOwnedGpuBytes,
                "video textures (" + std::to_string(bytes) + " bytes) exceed max_owned_gpu_bytes with the surfaces; video not shown");
    }
    p.drain(); // no in-flight cycle may still read the old textures
    p.destroyVideo();
    if (layer) p.createVideo(*layer);
    p.counters.ownedGpuBytes = p.surfaceBytes + p.videoBytes;
    p.counters.videoTextureBytes = p.videoBytes;
    require(glGetError() == GL_NO_ERROR, "OpenGL error while setting the video layer");
}

void RasterSceneRenderer::uploadVideo(const std::shared_ptr<const VideoFrame>& frame) {
    impl_->makeCurrent();
    impl_->upload(frame);
}

void RasterSceneRenderer::setBufferPool(std::shared_ptr<PixelBufferPool> pool) { impl_->pool = std::move(pool); }

bool RasterSceneRenderer::canSubmit() const { return impl_->inflight.size() < size_t(impl_->runtime.maxInflightRenderCycles); }

void RasterSceneRenderer::submit(const ViewFamily& family) {
    auto& p = *impl_;
    p.makeCurrent();
    require(canSubmit(), "render submit beyond max_inflight_render_cycles");
    require(family.surfaceSetGeneration == p.generation, "view family generation does not match the configured surfaces");
    Impl::Cycle cycle;
    cycle.frameSetNumber = family.frameSetNumber;
    cycle.generation = family.surfaceSetGeneration;
    cycle.submittedNs = nowNs();
    p.upload(family.videoFrame);
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_LESS);
    const float clear = 0.0070f; // linear for sRGB 0.08, the M3 background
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
        glClearColor(clear, clear, clear, 1.0f);
        glClearDepth(1.0);
        glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
        glEnable(GL_DEPTH_TEST);
        p.drawVideo(view.projection.vp);
        glUseProgram(p.sceneProgram);
        const auto vp = toFloat(view.projection.vp);
        glUniformMatrix4fv(p.viewProjectionLocation, 1, GL_FALSE, vp.data());
        glBindVertexArray(p.sceneVao);
        glDrawArrays(GL_TRIANGLES, 0, p.triangleCount);
        glDrawArrays(GL_LINES, p.sharedLineFirst, p.sharedLineCount);
        const auto ruler = p.rulers.find(view.id);
        if (ruler != p.rulers.end()) glDrawArrays(GL_LINES, ruler->second.first, ruler->second.second);
        glDisable(GL_DEPTH_TEST);
        p.drawSetCode(t, family.frameSetNumber);
        glDisable(GL_FRAMEBUFFER_SRGB); // read the stored sRGB-coded bytes as they are
        glBindBuffer(GL_PIXEL_PACK_BUFFER, t.pbos[size_t(slot)]);
        glReadPixels(0, 0, t.width, t.height, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
        glBindBuffer(GL_PIXEL_PACK_BUFFER, 0);
        t.busy[size_t(slot)] = true;
        cycle.reads.emplace_back(view.id, slot);
    }
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glBindVertexArray(0);
    cycle.fence = glFenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE, 0);
    glFlush();
    require(glGetError() == GL_NO_ERROR, "OpenGL error while rendering");
    p.inflight.push_back(std::move(cycle));
    ++p.counters.submittedCycles;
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
