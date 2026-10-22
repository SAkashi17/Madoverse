// madoverse-render-landscape: renders a procedural landscape shader (scenes/landscapes/<name>/scene.frag)
// offline on the GPU through the Window's headless context (CGL on macOS, EGL on Linux) and writes
//   - the 360x180 equirectangular colour image (sRGB PNG, azimuth 0 at the centre column, +x right), and/or
//   - a perspective view (sRGB PNG, looking along -z, horizontal field of view in degrees),
// which the Door-mode packs use as the far landscape (madoverse-make-miniature --kind door-*).
// Adapted from the Ubuntu host's fuji-like renderer (CC0, ~/madoverse-scenes/fuji-like/render.cpp,
// 2026-10-22): the same tiled, jittered passes and tone curve. Opens no window or camera.
//
//   madoverse-render-landscape --scene DIR --out DIR [--name STEM] [--equirect-width W]
//       [--view-width W --view-height H --view-hfov DEG --view-turn AZ,EL] [--eye X,Y,Z] [--spp N] [--exposure E] [--tile T]
#include "madoverse/gl.hpp"
#include "madoverse/gl_context.hpp"

#include <opencv2/core.hpp>
#include <opencv2/imgcodecs.hpp>
#include <opencv2/imgproc.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

#ifndef PORTAL_RESOURCE_ROOT
#define PORTAL_RESOURCE_ROOT "."
#endif

namespace fs = std::filesystem;

namespace {

std::string readText(const fs::path& path) {
    std::ifstream f(path);
    if (!f) throw std::runtime_error("cannot read " + path.string());
    std::stringstream s;
    s << f.rdbuf();
    return s.str();
}

GLuint compile(GLenum type, const std::string& src, const std::string& name) {
    const GLuint sh = glCreateShader(type);
    const char* p = src.c_str();
    glShaderSource(sh, 1, &p, nullptr);
    glCompileShader(sh);
    GLint ok = 0;
    glGetShaderiv(sh, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        std::vector<char> log(65536);
        glGetShaderInfoLog(sh, GLsizei(log.size()), nullptr, log.data());
        throw std::runtime_error("shader " + name + ":\n" + log.data());
    }
    return sh;
}

GLuint program(const std::string& vs, const std::string& fsrc) {
    const GLuint p = glCreateProgram();
    glAttachShader(p, compile(GL_VERTEX_SHADER, vs, "fullscreen.vert"));
    glAttachShader(p, compile(GL_FRAGMENT_SHADER, fsrc, "scene.frag"));
    glLinkProgram(p);
    GLint ok = 0;
    glGetProgramiv(p, GL_LINK_STATUS, &ok);
    if (!ok) {
        char log[8192];
        glGetProgramInfoLog(p, sizeof log, nullptr, log);
        throw std::runtime_error(std::string("link:\n") + log);
    }
    return p;
}

struct Renderer {
    GLuint prog = 0, vao = 0, tex = 0, fbo = 0;
    int tileSize = 256;
    float exposure = 1.4f, ambient[3] = {0, 0, 0}, eye[3] = {0, 80, 0}, viewTurn[2] = {0, 0};
    GLint loc(const char* n) const { return glGetUniformLocation(prog, n); }
    void makeTile() {
        glGenTextures(1, &tex);
        glBindTexture(GL_TEXTURE_2D, tex);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA32F, tileSize, tileSize, 0, GL_RGBA, GL_FLOAT, nullptr);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        glGenFramebuffers(1, &fbo);
        glBindFramebuffer(GL_FRAMEBUFFER, fbo);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, tex, 0);
        if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) throw std::runtime_error("framebuffer incomplete");
    }
    // One image (projection 0: equirectangular W x H; 1: perspective at hfovDeg) in tiles. mode 0:
    // colour, spp jittered passes averaged (display-linear after the tone curve); mode 2: the ambient.
    std::vector<float> render(int W, int H, int projection, double hfovDeg, int mode, int spp, const char* label) {
        std::vector<float> out(size_t(W) * H * 4);
        glUseProgram(prog);
        glBindVertexArray(vao);
        glUniform2i(loc("uImageSize"), W, H);
        glUniform1i(loc("uProjection"), projection);
        glUniform1f(loc("uHfovDeg"), float(hfovDeg));
        glUniform1i(loc("uMode"), mode);
        glUniform1f(loc("uExposure"), exposure);
        glUniform3fv(loc("uAmbient"), 1, ambient);
        glUniform3fv(loc("uEye"), 1, eye);
        glUniform2fv(loc("uViewTurnDeg"), 1, viewTurn);
        glBindFramebuffer(GL_FRAMEBUFFER, fbo);
        std::vector<float> px(size_t(tileSize) * tileSize * 4);
        const int tilesX = (W + tileSize - 1) / tileSize, tilesY = (H + tileSize - 1) / tileSize;
        const auto t0 = std::chrono::steady_clock::now();
        int done = 0;
        for (int ty = 0; ty < tilesY; ++ty)
            for (int tx = 0; tx < tilesX; ++tx) {
                const int x0 = tx * tileSize, y0 = ty * tileSize;
                const int tw = std::min(tileSize, W - x0), th = std::min(tileSize, H - y0);
                glViewport(0, 0, tw, th);
                glUniform2i(loc("uTileOrigin"), x0, y0);
                glUniform1i(loc("uTileH"), th);
                glClearColor(0, 0, 0, 0);
                glClear(GL_COLOR_BUFFER_BIT);
                const int passes = mode == 0 ? spp : 1;
                if (mode == 0) {
                    glEnable(GL_BLEND);
                    glBlendFunc(GL_ONE, GL_ONE);
                } else glDisable(GL_BLEND);
                glUniform1f(loc("uWeight"), 1.0f / float(passes));
                for (int s = 0; s < passes; ++s) {
                    // R2 low-discrepancy offsets within the pixel (the first one is its centre).
                    const double jx = mode == 0 ? std::fmod(0.5 + 0.7548776662466927 * s, 1.0) - 0.5 : 0.0;
                    const double jy = mode == 0 ? std::fmod(0.5 + 0.5698402909980532 * s, 1.0) - 0.5 : 0.0;
                    glUniform2f(loc("uJitter"), float(jx), float(jy));
                    glUniform1i(loc("uPass"), s);
                    glDrawArrays(GL_TRIANGLES, 0, 3);
                    glFinish(); // short GPU jobs: the display and other programs keep their frames
                }
                glReadPixels(0, 0, tw, th, GL_RGBA, GL_FLOAT, px.data());
                if (const GLenum err = glGetError(); err != GL_NO_ERROR) throw std::runtime_error("GL error " + std::to_string(err));
                for (int r = 0; r < th; ++r) // GL rows count from the bottom
                    std::memcpy(&out[(size_t(y0 + th - 1 - r) * W + x0) * 4], &px[size_t(r) * tw * 4], size_t(tw) * 4 * sizeof(float));
                ++done;
                if (done % 32 == 0 || done == tilesX * tilesY) {
                    const double s = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
                    std::fprintf(stderr, "\r%s: %d/%d tiles, %.0f s", label, done, tilesX * tilesY, s);
                }
            }
        glDisable(GL_BLEND);
        std::fprintf(stderr, "\n");
        return out;
    }
};

double srgbEncode(double v) { return v <= 0.0031308 ? 12.92 * v : 1.055 * std::pow(v, 1 / 2.4) - 0.055; }

// Display-linear RGBA floats to an 8-bit sRGB BGR image, with a small triangular dither against banding.
cv::Mat toSrgb8(const std::vector<float>& rgba, int W, int H) {
    cv::Mat img(H, W, CV_8UC3);
    uint32_t state = 0x9E3779B9u;
    auto rnd = [&]() {
        state ^= state << 13;
        state ^= state >> 17;
        state ^= state << 5;
        return (state >> 8) / 16777216.0;
    };
    for (int y = 0; y < H; ++y)
        for (int x = 0; x < W; ++x) {
            const float* p = &rgba[(size_t(y) * W + x) * 4];
            cv::Vec3b& o = img.at<cv::Vec3b>(y, x);
            for (int c = 0; c < 3; ++c) {
                const double v = srgbEncode(std::clamp(double(p[c]), 0.0, 1.0)) * 255.0 + (rnd() - rnd());
                o[2 - c] = uint8_t(std::clamp(std::lround(v), 0L, 255L));
            }
        }
    return img;
}

} // namespace

int main(int argc, char** argv) {
    try {
        fs::path sceneDir, outDir;
        std::string name;
        int equirectWidth = 0, viewWidth = 0, viewHeight = 0, spp = 16, tile = 256;
        double viewHfov = 100, exposure = 1.4;
        float eye[3] = {0, 80, 0}, viewTurn[2] = {0, 0};
        for (int i = 1; i < argc; ++i) {
            const std::string a = argv[i];
            auto next = [&]() -> std::string {
                if (i + 1 >= argc) throw std::runtime_error("missing value for " + a);
                return argv[++i];
            };
            if (a == "--help") {
                std::puts("madoverse-render-landscape --scene DIR --out DIR [--name STEM] [--equirect-width W]\n"
                          "    [--view-width W --view-height H --view-hfov DEG --view-turn AZ,EL] [--eye X,Y,Z] [--spp N] [--exposure E] [--tile T]");
                return 0;
            }
            if (a == "--scene") sceneDir = next();
            else if (a == "--out") outDir = next();
            else if (a == "--name") name = next();
            else if (a == "--equirect-width") equirectWidth = std::stoi(next());
            else if (a == "--view-width") viewWidth = std::stoi(next());
            else if (a == "--view-height") viewHeight = std::stoi(next());
            else if (a == "--view-hfov") viewHfov = std::stod(next());
            else if (a == "--spp") spp = std::stoi(next());
            else if (a == "--exposure") exposure = std::stod(next());
            else if (a == "--tile") tile = std::stoi(next());
            else if (a == "--eye") {
                const std::string v = next();
                if (std::sscanf(v.c_str(), "%f,%f,%f", &eye[0], &eye[1], &eye[2]) != 3) throw std::runtime_error("--eye takes X,Y,Z (metres)");
            } else if (a == "--view-turn") {
                const std::string v = next();
                if (std::sscanf(v.c_str(), "%f,%f", &viewTurn[0], &viewTurn[1]) != 2) throw std::runtime_error("--view-turn takes AZIMUTH,ELEVATION (degrees)");
            } else throw std::runtime_error("unknown option " + a);
        }
        if (sceneDir.empty() || outDir.empty()) throw std::runtime_error("--scene and --out are required");
        if (equirectWidth % 2) throw std::runtime_error("--equirect-width must be even (2:1)");
        if (viewWidth > 0 && viewHeight <= 0) viewHeight = int(std::lround(viewWidth * 9.0 / 16));
        if (!(spp >= 1 && spp <= 256) || !(tile >= 16 && tile <= 2048) || !(viewHfov > 1 && viewHfov < 179))
            throw std::runtime_error("--spp 1..256, --tile 16..2048, --view-hfov 1..179");
        if (name.empty()) name = sceneDir.filename().string();
        fs::create_directories(outDir);
        madoverse::OffscreenGlContext context;
        context.makeCurrent();
        std::fprintf(stderr, "GL: %s | %s\n", glGetString(GL_RENDERER), glGetString(GL_VERSION));
        Renderer r;
        r.tileSize = tile;
        r.exposure = float(exposure);
        std::copy(eye, eye + 3, r.eye);
        std::copy(viewTurn, viewTurn + 2, r.viewTurn);
        const auto tc = std::chrono::steady_clock::now();
        const fs::path vert = fs::path(PORTAL_RESOURCE_ROOT) / "scenes/landscapes/fullscreen.vert";
        r.prog = program(readText(vert), readText(sceneDir / "scene.frag"));
        std::fprintf(stderr, "shader compiled in %.1f s\n", std::chrono::duration<double>(std::chrono::steady_clock::now() - tc).count());
        glGenVertexArrays(1, &r.vao);
        r.makeTile();
        // Sky irradiance on a horizontal surface (mode 2, one pixel): the ambient light of the shading.
        {
            const auto a = r.render(1, 1, 0, 0, 2, 1, "ambient");
            r.ambient[0] = a[0], r.ambient[1] = a[1], r.ambient[2] = a[2];
            std::fprintf(stderr, "ambient irradiance %.4f %.4f %.4f\n", a[0], a[1], a[2]);
        }
        if (equirectWidth > 0) {
            const int W = equirectWidth, H = equirectWidth / 2;
            const cv::Mat img = toSrgb8(r.render(W, H, 0, 0, 0, spp, "equirect"), W, H);
            const fs::path path = outDir / (name + "_equirect_" + std::to_string(W) + "x" + std::to_string(H) + ".png");
            cv::imwrite(path.string(), img);
            std::printf("%s\n", path.string().c_str());
        }
        if (viewWidth > 0) {
            const cv::Mat img = toSrgb8(r.render(viewWidth, viewHeight, 1, viewHfov, 0, spp, "view"), viewWidth, viewHeight);
            std::ostringstream tag;
            tag << name << "_view_hfov" << std::lround(viewHfov) << "_" << viewWidth << "x" << viewHeight << ".png";
            cv::imwrite((outDir / tag.str()).string(), img);
            std::printf("%s\n", (outDir / tag.str()).string().c_str());
        }
        return 0;
    } catch (const std::exception& e) {
        std::fprintf(stderr, "madoverse-render-landscape: %s\n", e.what());
        return 1;
    }
}
