// Scene packs on the GPU (SPEC 6, 8.4, 12.1-12.3; T05b, T06b, T19, T20 renderer parts) with the
// same renderer as the Window, checked against independent projections and colour arithmetic:
// near/far parallax and the screen-plane cut, seam continuity and one picture time across
// surfaces, straight/premultiplied alpha and mattes composited in linear light without fringes,
// coverage flags (holes, hard layer edges, back faces; black material is not a hole), the
// direction background (azimuth, T_W_S rotation, no seam at 0/360 degrees), GLB vertex colours,
// and the scene-change fade.
#include "madoverse/frame.hpp"
#include "madoverse/motion.hpp"
#include "madoverse/pack.hpp"
#include "madoverse/raster.hpp"
#include "madoverse/scene.hpp"
#include "madoverse/video.hpp"
#include "media_fixture.hpp"

#include <opencv2/imgcodecs.hpp>
#include <opencv2/imgproc.hpp>

#include <cmath>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <optional>
#include <sstream>
#include <stdexcept>
#include <string>

#include <unistd.h>

using namespace madoverse;
namespace fs = std::filesystem;

namespace {

int checks = 0;
fs::path work;
const std::string root = PORTAL_RESOURCE_ROOT;
constexpr double kPi = 3.14159265358979323846;

void expect(bool condition, const std::string& message) {
    ++checks;
    if (!condition) throw std::runtime_error(message);
}

Screens sample(const std::string& name) { return loadScreens(root + "/config/sample/madoverse/" + name); }

struct Rgb {
    int r, g, b;
};

double srgbEncode(double l) { return l <= 0.0031308 ? 12.92 * l : 1.055 * std::pow(l, 1 / 2.4) - 0.055; }
int code(double linear) { return int(std::lround(255 * srgbEncode(linear))); }

std::string plane(const std::string& id, const std::string& asset, const Vec3& bl, const Vec3& br, const Vec3& tl, const std::string& extra = "") {
    std::ostringstream o;
    o << "{\"id\":\"" << id << "\",\"geometry\":\"plane\",\"asset_id\":\"" << asset << "\",\"corners_m\":{\"bottom_left\":[" << bl.x << ',' << bl.y << ','
      << bl.z << "],\"bottom_right\":[" << br.x << ',' << br.y << ',' << br.z << "],\"top_left\":[" << tl.x << ',' << tl.y << ',' << tl.z << "]}" << extra
      << '}';
    return o.str();
}

std::string image(const std::string& id, const std::string& path, const std::string& extra = "") {
    return "{\"id\":\"" + id + "\",\"kind\":\"image\",\"path\":\"" + path + "\"" + extra + "}";
}

// Writes the manifest, prepares the scene with decoder information for its videos and commits it.
PackManifest usePack(RasterSceneRenderer& r, const fs::path& dir, const std::string& depth, const std::string& assets, const std::string& nodes,
                     const std::string& tws = "[[1,0,0,0],[0,1,0,0],[0,0,1,0],[0,0,0,1]]", const std::string& timeline = "") {
    std::ofstream(dir / "manifest.json") << "{\"schema_version\":2,\"id\":\"" << dir.filename().string() << "\",\"version\":1,\"representation\":\""
                                         << (depth == "D2" ? "layered_scene_video" : depth == "D1" ? "panorama_video" : "planar_video")
                                         << "\",\"depth_level\":\"" << depth << "\",\"origin\":\"authored\",\"world_units\":\"meters\",\"T_W_S\":" << tws
                                         << ",\"supported_eye_volume\":{\"min_m\":[-0.2,-0.15,0.5],\"max_m\":[0.2,0.15,1.2]}," << timeline
                                         << "\"assets\":[" << assets << "],\"nodes\":[" << nodes << "]}";
    PackManifest pack = loadPackManifest(dir.string());
    std::map<std::string, VideoInfo> videos;
    for (const auto& a : pack.assets)
        if (a.kind == "video") videos[a.id] = probeVideo((dir / a.path).string());
    r.beginScene(std::make_shared<PreparedScene>(prepareScene(pack, videos)));
    while (!r.buildScene(1'000'000'000)) {
    }
    r.commitScene();
    return pack;
}

struct Shown {
    RenderedSet set;
    ViewFamily family;
    const RenderedSurface& surface(const std::string& id) const {
        for (const auto& s : set.surfaces)
            if (s.id == id) return s;
        throw std::runtime_error("surface " + id + " not rendered");
    }
};

Shown show(RasterSceneRenderer& r, const Screens& screens, uint64_t generation, const Vec3& eye, RenderMode mode = RenderMode::colour,
           std::vector<std::pair<std::string, std::shared_ptr<const VideoFrame>>> frames = {}, double fade = 1) {
    static uint64_t number = 1;
    Shown out;
    out.family.frameSetNumber = number++;
    out.family.eye.renderEyeWorldM = eye;
    out.family.packId = r.sceneId();
    out.family.surfaceSetGeneration = generation;
    out.family.mode = mode;
    out.family.videoFrames = std::move(frames);
    out.family.fade = fade;
    out.family.drawSetCode = false;
    const ViewPlan plan = planViews(screens, eye);
    out.family.targets = plan.targets;
    r.submit(out.family);
    auto sets = r.poll(true);
    if (sets.size() != 1) throw std::runtime_error("one set expected");
    out.set = std::move(sets.front());
    return out;
}

Rgb pixel(const RenderedSurface& s, int x, int yFromBottom) {
    const size_t i = (size_t(yFromBottom) * s.width + x) * 4;
    return {s.rgba[i], s.rgba[i + 1], s.rgba[i + 2]};
}

// The pixel through which the eye sees world point p on a surface (independent projection).
std::optional<std::pair<int, int>> where(const Shown& shown, const Screens& screens, const std::string& id, const Vec3& p) {
    for (const auto& v : shown.family.targets)
        if (v.id == id) {
            const PixelPoint px = projectToPixel(v.projection, *findSurface(screens, id), p);
            const auto& s = shown.surface(id);
            if (!px.inFront || px.x < 0 || px.y < 0 || px.x >= s.width || px.y >= s.height) return std::nullopt;
            return std::make_pair(int(px.x), int(px.y));
        }
    return std::nullopt;
}

// Centroid of pixels matching a colour predicate.
std::optional<std::pair<double, double>> centroid(const RenderedSurface& s, bool (*match)(const Rgb&)) {
    double sx = 0, sy = 0;
    size_t n = 0;
    for (int y = 0; y < s.height; ++y)
        for (int x = 0; x < s.width; ++x)
            if (match(pixel(s, x, y))) {
                sx += x + 0.5;
                sy += y + 0.5;
                ++n;
            }
    if (n < 4) return std::nullopt;
    return std::make_pair(sx / n, sy / n);
}

void writeColour(const fs::path& path, int w, int h, const cv::Scalar& bgr) { cv::imwrite(path.string(), cv::Mat(h, w, CV_8UC3, bgr)); }

void writeSky(const fs::path& path) {
    // 1024x512: grey sky, dark ground; markers 40x40 px at (lon, lat): red (0, +10), blue (+90, +10), green (0, -10).
    cv::Mat m(512, 1024, CV_8UC3, cv::Scalar(150, 150, 150));
    cv::rectangle(m, {0, 256}, {1023, 511}, cv::Scalar(40, 60, 40), cv::FILLED);
    auto mark = [&](double lon, double lat, const cv::Scalar& c) {
        const int x = int(std::lround((0.5 + lon / 360) * 1024)), y = int(std::lround((0.5 - lat / 180) * 512));
        cv::rectangle(m, {x - 20, y - 20}, {x + 20, y + 20}, c, cv::FILLED);
    };
    mark(0, 10, cv::Scalar(0, 0, 255));
    mark(90, 10, cv::Scalar(255, 0, 0));
    mark(0, -10, cv::Scalar(0, 255, 0));
    cv::imwrite(path.string(), m);
}

Vec3 direction(double lonDeg, double latDeg) {
    const double lon = lonDeg * kPi / 180, lat = latDeg * kPi / 180;
    return {std::cos(lat) * std::sin(lon), std::sin(lat), -std::cos(lat) * std::cos(lon)}; // lon 0 = -Z, +90 = +X
}

bool isRed(const Rgb& c) { return c.r > 200 && c.g < 60 && c.b < 60; }
bool isBlue(const Rgb& c) { return c.b > 200 && c.r < 60 && c.g < 60; }
bool isGreen(const Rgb& c) { return c.g > 200 && c.r < 60 && c.b < 60; }

void parallax(RasterSceneRenderer& r) {
    const Screens one = sample("screens-one.json");
    r.configure(one, 10);
    const fs::path dir = work / "parallax";
    fs::create_directories(dir);
    writeColour(dir / "red.png", 8, 8, cv::Scalar(0, 0, 255));
    writeColour(dir / "blue.png", 8, 8, cv::Scalar(255, 0, 0));
    writeColour(dir / "grey.png", 8, 8, cv::Scalar(90, 90, 90));
    writeColour(dir / "green.png", 8, 8, cv::Scalar(0, 255, 0));
    // Near red square 0.04 m at z = -0.2; far blue square 0.6 m at z = -3; grey wall behind; and a
    // green plane tilted through the screen plane (z from -0.1 to +0.1) whose front half must not be drawn.
    usePack(r, dir, "D2",
            image("red", "red.png") + "," + image("blue", "blue.png") + "," + image("grey", "grey.png") + "," + image("green", "green.png"),
            plane("near", "red", {-0.02, 0.03, -0.2}, {0.02, 0.03, -0.2}, {-0.02, 0.07, -0.2}) + "," +
                plane("far", "blue", {-0.3, -0.9, -3}, {0.3, -0.9, -3}, {-0.3, -0.3, -3}) + "," +
                plane("wall", "grey", {-20, -20, -4}, {20, -20, -4}, {-20, 20, -4}) + "," +
                plane("cut", "green", {0.15, -0.15, -0.1}, {0.25, -0.15, 0.1}, {0.15, -0.05, -0.1}));
    std::map<double, std::pair<double, double>> nearAt, farAt;
    for (double ex : {-0.1, 0.1}) {
        const Vec3 eye{ex, 0, 0.8};
        const Shown s = show(r, one, 10, eye);
        const auto& a = s.surface("A");
        const auto n = centroid(a, isRed), f = centroid(a, isBlue);
        expect(n && f, "T05b near and far squares visible");
        // Square centres (the projection of a square's centre is its image's centroid: an affine
        // map within a plane parallel to the screen).
        const PixelPoint pn = projectToPixel(s.family.targets[0].projection, *findSurface(one, "A"), {0, 0.05, -0.2});
        const PixelPoint pf = projectToPixel(s.family.targets[0].projection, *findSurface(one, "A"), {0, -0.6, -3});
        expect(std::abs(n->first - pn.x) < 1.5 && std::abs(n->second - pn.y) < 1.5, "T05b near square where the window projection puts it");
        expect(std::abs(f->first - pf.x) < 1.5 && std::abs(f->second - pf.y) < 1.5, "T05b far square where the window projection puts it");
        nearAt[ex] = *n;
        farAt[ex] = *f;
        // The tilted plane: its part behind the screen is drawn, its part in front is not.
        const auto behind = where(s, one, "A", {0.17, -0.1, -0.06}), front = where(s, one, "A", {0.23, -0.1, 0.06});
        expect(behind && isGreen(pixel(a, behind->first, behind->second)), "T05b geometry behind the screen plane is drawn");
        expect(front && !isGreen(pixel(a, front->first, front->second)), "T05b geometry in front of the screen plane is not drawn");
    }
    // Moving the eye 0.2 m: on the screen the far square moves more than the near one (a window:
    // d / (z_eye + d) of the eye motion), i.e. 0.2/1.0 vs 3/3.8 of 0.2 m at 1600 px per m.
    const double nearShift = nearAt[0.1].first - nearAt[-0.1].first, farShift = farAt[0.1].first - farAt[-0.1].first;
    const double pxPerM = 960 / 0.6;
    expect(std::abs(nearShift - 0.2 * 0.2 / 1.0 * pxPerM) < 2 && std::abs(farShift - 0.2 * 3 / 3.8 * pxPerM) < 2,
           "T05b screen shift of near " + std::to_string(nearShift) + " px and far " + std::to_string(farShift) + " px as the geometry predicts");
}

void seam(RasterSceneRenderer& r) {
    const Screens l2 = sample("screens-l2.json");
    r.configure(l2, 20);
    const fs::path dir = work / "seam";
    fs::create_directories(dir / "media");
    // A far wall whose colour encodes its own (u, v): R = u, G = v (sRGB-coded ramps).
    cv::Mat ramp(256, 512, CV_8UC3);
    for (int y = 0; y < 256; ++y)
        for (int x = 0; x < 512; ++x) ramp.at<cv::Vec3b>(y, x) = cv::Vec3b(40, uint8_t(y), uint8_t(x / 2));
    cv::imwrite((dir / "ramp.png").string(), ramp);
    writeColour(dir / "grey.png", 8, 8, cv::Scalar(90, 90, 90));
    fixture::VideoSpec v;
    v.path = (dir / "media/v.mkv").string();
    v.frames = 6;
    const auto written = fixture::writeVideo(v);
    const Vec3 bl{-3, -1, -2}, br{5, -1, -2}, tl{-3, 3, -2};
    usePack(r, dir, "D2", image("ramp", "ramp.png") + "," + image("grey", "grey.png") + ",{\"id\":\"v\",\"kind\":\"video\",\"path\":\"media/v.mkv\"}",
            plane("wall", "ramp", bl, br, tl) + "," + plane("video", "v", {-3, -0.8, -1.5}, {5, -0.8, -1.5}, {-3, -0.3, -1.5}) + "," +
                plane("back", "grey", {-30, -30, -6}, {30, -30, -6}, {-30, 30, -6}),
            "[[1,0,0,0],[0,1,0,0],[0,0,1,0],[0,0,0,1]]", "\"timeline\":{\"duration_ns\":\"" + std::to_string(written.endNs) + "\",\"loop\":true},");
    VideoAsset asset(v.path);
    const Vec3 eye{0, 0, 0.8};
    for (size_t index : {size_t(1), size_t(4)}) {
        const auto frame = asset.waitFrameAt(0, written.startsNs[index], 0, 5000);
        const Shown s = show(r, l2, 20, eye, RenderMode::colour, {{"v", frame}});
        // Rows on both sides of the seam: the colour equals the wall's (u, v) where the ray from
        // the eye through the pixel centre meets the wall (independent ray-plane intersection).
        int compared = 0;
        for (const std::string id : {"A", "B"}) {
            const Surface& sf = *findSurface(l2, id);
            const auto& img = s.surface(id);
            for (int k = 0; k < 6; ++k) {
                const int x = id == "A" ? img.width - 3 - k * 7 : 2 + k * 7, y = 380 + k * 9;
                const Vec3 pc = sf.a + (sf.b - sf.a) * ((x + 0.5) / img.width) + (sf.c - sf.a) * ((y + 0.5) / img.height);
                const Vec3 d = pc - eye;
                const double t = (-2 - eye.z) / d.z;
                const Vec3 hit = eye + d * t;
                const double u = (hit.x - bl.x) / (br.x - bl.x), vv = (tl.y - hit.y) / (tl.y - bl.y);
                if (t <= 0 || u < 0.02 || u > 0.98 || vv < 0.02 || vv > 0.98) continue;
                const Rgb c = pixel(img, x, y);
                const int wantR = int(std::lround(u * 255.5)), wantG = int(std::lround(vv * 255));
                expect(std::abs(c.r - wantR) <= 3 && std::abs(c.g - wantG) <= 3,
                       "T06b " + id + " pixel (" + std::to_string(x) + "," + std::to_string(y) + ") shows the wall at u=" + std::to_string(u) +
                           " (" + std::to_string(c.r) + " vs " + std::to_string(wantR) + ")");
                ++compared;
            }
        }
        expect(compared >= 8, "T06b enough wall pixels on both sides of the seam (" + std::to_string(compared) + ")");
        // The video plane on both surfaces shows the same frame (background grey encodes its index).
        int frameOn[2] = {-1, -1};
        for (int side = 0; side < 2; ++side) {
            const std::string id = side ? "B" : "A";
            const auto& img = s.surface(id);
            for (double x = -1; x < 4.9 && frameOn[side] < 0; x += 0.05) {
                // A point of the video plane in its background area (display row 0.45 from the top).
                const Vec3 p{x, -0.3 - 0.5 * 0.45, -1.5};
                const auto px = where(s, l2, id, p);
                if (!px) continue;
                const Rgb c = pixel(img, px->first, px->second);
                for (int k = 0; k < 16; ++k)
                    if (std::abs(c.g - code(std::pow(fixture::backgroundLevel(k), 2.4))) <= 3 && std::abs(c.r - c.g) <= 3) frameOn[side] = k;
            }
        }
        expect(frameOn[0] == int(index % 16) && frameOn[1] == int(index % 16),
               "T06b the video shows frame " + std::to_string(index) + " on A and B (" + std::to_string(frameOn[0]) + ", " + std::to_string(frameOn[1]) + ")");
    }
}

void compositing(RasterSceneRenderer& r) {
    const Screens one = sample("screens-one.json");
    r.configure(one, 30);
    const fs::path dir = work / "alpha";
    fs::create_directories(dir / "media");
    writeColour(dir / "black.png", 8, 8, cv::Scalar(0, 0, 0));
    writeColour(dir / "white.png", 8, 8, cv::Scalar(255, 255, 255));
    // Half-transparent white (straight alpha 128).
    cv::imwrite((dir / "half.png").string(), cv::Mat(8, 8, CV_8UC4, cv::Scalar(255, 255, 255, 128)));
    // A white disk, transparent outside where the colour is black (straight alpha): naive
    // filtering of straight data darkens the rim; premultiplied filtering does not.
    cv::Mat disk(256, 256, CV_8UC4, cv::Scalar(0, 0, 0, 0));
    cv::circle(disk, {128, 128}, 100, cv::Scalar(255, 255, 255, 255), cv::FILLED);
    cv::imwrite((dir / "disk.png").string(), disk);
    usePack(r, dir, "D2",
            image("black", "black.png") + "," + image("white", "white.png") + "," + image("half", "half.png", ",\"alpha\":\"straight\"") + "," +
                image("disk", "disk.png", ",\"alpha\":\"straight\""),
            plane("bg_black", "black", {-1, -1, -2}, {0, -1, -2}, {-1, 1, -2}) + "," + plane("bg_white", "white", {0, -1, -2}, {1, -1, -2}, {0, 1, -2}) +
                "," + plane("half", "half", {-0.5, -0.1, -1}, {-0.1, -0.1, -1}, {-0.5, 0.3, -1}, ",\"opaque\":false") + "," +
                plane("disk", "disk", {0.2, -0.2, -1.9}, {0.24, -0.2, -1.9}, {0.2, -0.16, -1.9}, ",\"opaque\":false"));
    const Shown s = show(r, one, 30, one.layout.referenceEye);
    const auto& a = s.surface("A");
    const auto half = where(s, one, "A", {-0.3, 0.1, -1});
    expect(half.has_value(), "half-transparent layer on screen");
    const Rgb h = pixel(a, half->first, half->second);
    expect(std::abs(h.r - code(0.5)) <= 2, "T19 50% white over black blends in linear light: code " + std::to_string(h.r) + " (" +
                                               std::to_string(code(0.5)) + "), not 128");
    // The disk is minified (256 px onto about 20): every pixel of it over white stays white.
    int darkest = 255, seen = 0;
    for (double dx = 0.2; dx <= 0.24; dx += 0.002)
        for (double dy = -0.2; dy <= -0.16; dy += 0.002)
            if (const auto p = where(s, one, "A", {dx, dy, -1.9})) {
                darkest = std::min(darkest, pixel(a, p->first, p->second).r);
                ++seen;
            }
    expect(seen > 50 && darkest >= 250, "T19 no dark fringe around a straight-alpha layer after mipmapping (darkest " + std::to_string(darkest) + ")");

    // A video with its matte (coverage 50 %) over black; and a dynamic mask mixing 50 %.
    const fs::path vdir = work / "matte";
    fs::create_directories(vdir / "media");
    fixture::VideoSpec rgb;
    rgb.path = (vdir / "media/rgb.mkv").string();
    rgb.frames = 4;
    rgb.uniform = true;
    rgb.uniformColour = {1, 1, 1};
    rgb.fullRange = true;
    const auto w = fixture::writeVideo(rgb);
    fixture::VideoSpec matte = rgb;
    matte.path = (vdir / "media/matte.mkv").string();
    matte.uniformColour = {0.5, 0.5, 0.5};
    fixture::writeVideo(matte);
    writeColour(vdir / "black.png", 8, 8, cv::Scalar(0, 0, 0));
    cv::imwrite((vdir / "mask.png").string(), cv::Mat(8, 8, CV_8U, cv::Scalar(128)));
    usePack(r, vdir, "D2",
            "{\"id\":\"rgb\",\"kind\":\"video\",\"path\":\"media/rgb.mkv\"},{\"id\":\"matte\",\"kind\":\"video\",\"path\":\"media/matte.mkv\"}," +
                image("black", "black.png"),
            plane("bg", "black", {-2, -2, -3}, {2, -2, -3}, {-2, 2, -3}) + "," +
                plane("matted", "rgb", {-0.5, -0.2, -1}, {-0.1, -0.2, -1}, {-0.5, 0.1, -1}, ",\"matte_asset_id\":\"matte\",\"opaque\":false") + "," +
                plane("mixed", "black", {0.1, -0.2, -1}, {0.5, -0.2, -1}, {0.1, 0.1, -1},
                      ",\"uv_space\":\"video\",\"uv_rect\":[0,0,320,240],\"dynamic_mask\":\"mask.png\",\"dynamic_asset_id\":\"rgb\""),
            "[[1,0,0,0],[0,1,0,0],[0,0,1,0],[0,0,0,1]]", "\"timeline\":{\"duration_ns\":\"" + std::to_string(w.endNs) + "\",\"loop\":true},");
    VideoAsset va(rgb.path), vm(matte.path);
    const Shown m = show(r, one, 30, one.layout.referenceEye, RenderMode::colour,
                         {{"rgb", va.waitFrameAt(0, 0, 0, 5000)}, {"matte", vm.waitFrameAt(0, 0, 0, 5000)}});
    const auto& ma = m.surface("A");
    const auto pm = where(m, one, "A", {-0.3, -0.05, -1}), pd = where(m, one, "A", {0.3, -0.05, -1});
    const double coverage = 128.0 / 255; // the matte's coded grey is its coverage, without a transfer
    expect(std::abs(pixel(ma, pm->first, pm->second).r - code(coverage)) <= 3,
           "T19 a matte video gives the colour video its coverage (" + std::to_string(pixel(ma, pm->first, pm->second).r) + " vs " +
               std::to_string(code(coverage)) + ")");
    expect(std::abs(pixel(ma, pd->first, pd->second).r - code(coverage)) <= 3,
           "T19 a dynamic mask mixes plate and video in linear light (" + std::to_string(pixel(ma, pd->first, pd->second).r) + ")");
}

void coverage(RasterSceneRenderer& r) {
    const Screens one = sample("screens-one.json");
    r.configure(one, 40);
    const fs::path dir = work / "coverage";
    fs::create_directories(dir);
    writeColour(dir / "black.png", 8, 8, cv::Scalar(0, 0, 0));
    writeSky(dir / "sky.png");
    auto count = [&](const RenderedSurface& s, int channel) {
        size_t n = 0;
        for (size_t k = 0; k + 3 < s.rgba.size(); k += 4)
            if (channel == 0 ? s.rgba[k] < 128 : s.rgba[k + size_t(channel)] >= 128) ++n;
        return n;
    };
    const Vec3 eye = one.layout.referenceEye;
    // (a) Without a background, a small layer leaves undefined pixels.
    usePack(r, dir, "D2", image("black", "black.png"),
            plane("a", "black", {-0.1, -0.1, -1}, {0.1, -0.1, -1}, {-0.1, 0.1, -1}) + "," + plane("b", "black", {-0.1, -0.1, -2}, {0.1, -0.1, -2}, {-0.1, 0.1, -2}));
    expect(count(show(r, one, 40, eye, RenderMode::coverage).surface("A"), 0) > 1000, "T20 holes are found where nothing is defined");
    // (b) Night: a black layer covering everything is not a hole; its plate edges are outside the view.
    usePack(r, dir, "D2", image("black", "black.png") + "," + image("sky", "sky.png", ",\"projection\":\"equirectangular_360x180\""),
            "{\"id\":\"sky\",\"geometry\":\"infinite_direction_background\",\"asset_id\":\"sky\"}," +
                plane("night", "black", {-20, -20, -3}, {20, -20, -3}, {-20, 20, -3}) + "," + plane("b", "black", {-20, -20, -4}, {20, -20, -4}, {-20, 20, -4}));
    const Shown night = show(r, one, 40, eye, RenderMode::coverage);
    expect(count(night.surface("A"), 0) == 0 && count(night.surface("A"), 1) == 0, "T20 black material counts as covered, not as a hole");
    // (c) A visible opaque plate border is a hard layer edge; (d) a layer seen from behind is a back face.
    usePack(r, dir, "D2", image("black", "black.png") + "," + image("sky", "sky.png", ",\"projection\":\"equirectangular_360x180\""),
            "{\"id\":\"sky\",\"geometry\":\"infinite_direction_background\",\"asset_id\":\"sky\"}," +
                plane("edge", "black", {-0.2, -0.2, -1}, {0.2, -0.2, -1}, {-0.2, 0.2, -1}) + "," +
                plane("reversed", "black", {0.4, -0.1, -1.5}, {0.2, -0.1, -1.5}, {0.4, 0.1, -1.5}));
    const Shown edges = show(r, one, 40, eye, RenderMode::coverage);
    expect(count(edges.surface("A"), 1) > 50, "T20 a hard layer edge in view is flagged");
    expect(count(edges.surface("A"), 2) > 50, "T20 a back face in view is flagged");
    expect(count(edges.surface("A"), 0) == 0, "T20 the background covers the rest");
}

void background(RasterSceneRenderer& r) {
    const Screens l2 = sample("screens-l2.json");
    r.configure(l2, 50);
    const fs::path dir = work / "sky";
    fs::create_directories(dir);
    writeSky(dir / "sky.png");
    const std::string assets = image("sky", "sky.png", ",\"projection\":\"equirectangular_360x180\"");
    const std::string nodes = "{\"id\":\"sky\",\"geometry\":\"infinite_direction_background\",\"asset_id\":\"sky\"}";
    const Vec3 eye{0, 0, 0.5};
    auto at = [&](const Shown& s, const std::string& id, const Vec3& d) {
        // A direction background is at infinity: the pixel is where the ray from the eye crosses the screen.
        const auto p = where(s, l2, id, eye + d * 0.05);
        if (!p) throw std::runtime_error("direction not on surface " + id);
        return pixel(s.surface(id), p->first, p->second);
    };
    PackManifest pack = usePack(r, dir, "D1", assets, nodes);
    Shown s = show(r, l2, 50, eye);
    expect(isRed(at(s, "A", direction(0, 10))) && isGreen(at(s, "A", direction(0, -10))), "8.4 azimuth 0 straight ahead through A, up is up");
    expect(isBlue(at(s, "B", direction(90, 10))), "8.4 azimuth +90 to the right, through B");
    // Turned by T_W_S (90 degrees about +Y: S forward -Z goes to W -X... here to +X so it shows on B).
    pack = usePack(r, dir, "D1", assets, nodes, "[[0,0,-1,0],[0,1,0,0],[1,0,0,0],[0,0,0,1]]");
    s = show(r, l2, 50, eye);
    const Vec3 redW = pack.directionToWorld(direction(0, 10));
    expect(redW.x > 0.9 && isRed(at(s, "B", redW)), "T_W_S turns the background: the red marker now shows through B");
    // The 0/360 seam straight ahead: no line where the azimuth wraps (mip level taken across it).
    cv::Mat stripes(512, 1024, CV_8UC3);
    for (int y = 0; y < 512; ++y)
        for (int x = 0; x < 1024; ++x) stripes.at<cv::Vec3b>(y, x) = ((y / 2) % 2) ? cv::Vec3b(230, 230, 230) : cv::Vec3b(30, 30, 30);
    cv::imwrite((dir / "sky.png").string(), stripes);
    usePack(r, dir, "D1", assets, nodes, "[[-1,0,0,0],[0,1,0,0],[0,0,-1,0],[0,0,0,1]]"); // azimuth 180 straight ahead
    s = show(r, l2, 50, eye);
    const auto& a = s.surface("A");
    const auto seamPx = where(s, l2, "A", eye + Vec3{0, 0, -1} * 0.05);
    double worst = 0;
    for (int y = 100; y < 540; y += 7) {
        const int c0 = pixel(a, seamPx->first, y).r, left = pixel(a, seamPx->first - 3, y).r, right = pixel(a, seamPx->first + 3, y).r;
        worst = std::max(worst, std::abs(c0 - 0.5 * (left + right)));
    }
    expect(worst < 12, "8.4 no line at the 0/360 degree seam (largest step " + std::to_string(worst) + ")");
}

void glbAndFade(RasterSceneRenderer& r) {
    const Screens one = sample("screens-one.json");
    r.configure(one, 60);
    const fs::path dir = work / "glb";
    fs::create_directories(dir);
    MeshData m;
    m.positions = {-0.1f, -0.1f, 0, 0.1f, -0.1f, 0, 0, 0.1f, 0};
    m.colours = {1, 0, 0, 1, 1, 0, 0, 1, 1, 0, 0, 1};
    m.indices = {0, 1, 2};
    writeGlb((dir / "tri.glb").string(), m, {0, 0, -1});
    writeColour(dir / "white.png", 8, 8, cv::Scalar(255, 255, 255));
    usePack(r, dir, "D2", image("white", "white.png"),
            "{\"id\":\"tri\",\"geometry\":\"mesh\",\"mesh\":\"tri.glb\"}," + plane("wall", "white", {-5, -5, -3}, {5, -5, -3}, {-5, 5, -3}));
    const Vec3 eye = one.layout.referenceEye;
    const Shown s = show(r, one, 60, eye);
    const auto c = where(s, one, "A", {0, -0.03, -1});
    expect(c && isRed(pixel(s.surface("A"), c->first, c->second)), "a GLB triangle shows its vertex colour at its W position");
    // Scene change fade: half way, an opaque white wall is half the light (linear), the set code stays.
    const Shown faded = show(r, one, 60, eye, RenderMode::colour, {}, 0.5);
    const auto w = where(faded, one, "A", {0.3, 0.3, -3});
    expect(w && std::abs(pixel(faded.surface("A"), w->first, w->second).r - code(0.5)) <= 2, "the fade scales linear light");
}

// ---- M9: procedural motion on the GPU (SPEC 6.7, 12.7; T56) ---------------------------------

PackManifest useMotionPack(RasterSceneRenderer& r, const fs::path& dir, const std::string& assets, const std::string& nodes, const std::string& motion,
                           const std::string& timeline = "") {
    std::ofstream(dir / "motion.json") << motion;
    std::ofstream(dir / "manifest.json") << "{\"schema_version\":3,\"id\":\"" << dir.filename().string()
                                         << "\",\"version\":1,\"representation\":\"layered_scene_image\",\"depth_level\":\"D2\",\"origin\":\"authored\","
                                            "\"world_units\":\"meters\",\"supported_eye_volume\":{\"min_m\":[-0.2,-0.15,0.5],\"max_m\":[0.2,0.15,1.2]},"
                                         << timeline << "\"motion_file\":\"motion.json\",\"assets\":[" << assets << "],\"nodes\":[" << nodes << "]}";
    PackManifest pack = loadPackManifest(dir.string());
    const PackCheck check = checkPackContent(pack, nullptr);
    for (const auto& is : check.issues)
        if (is.severity == "error") throw std::runtime_error("motion test pack " + dir.string() + ": " + is.where + ": " + is.message);
    std::map<std::string, VideoInfo> videos;
    for (const auto& a : pack.assets)
        if (a.kind == "video") videos[a.id] = probeVideo((dir / a.path).string());
    r.beginScene(std::make_shared<PreparedScene>(prepareScene(pack, videos)));
    while (!r.buildScene(1'000'000'000)) {
    }
    r.commitScene();
    return pack;
}

Shown showAt(RasterSceneRenderer& r, const Screens& screens, uint64_t generation, const Vec3& eye, int64_t motionNs,
             const std::array<float, 2>* forced = nullptr, RenderMode mode = RenderMode::colour,
             std::vector<std::pair<std::string, std::shared_ptr<const VideoFrame>>> frames = {}) {
    static uint64_t number = 100000;
    Shown out;
    out.family.frameSetNumber = number++;
    out.family.eye.renderEyeWorldM = eye;
    out.family.packId = r.sceneId();
    out.family.surfaceSetGeneration = generation;
    out.family.mode = mode;
    out.family.videoFrames = std::move(frames);
    out.family.drawSetCode = false;
    out.family.motionTimeNs = motionNs;
    if (forced) {
        out.family.forceDisplacement = true;
        out.family.forcedDirection = *forced;
    }
    out.family.targets = planViews(screens, eye).targets;
    r.submit(out.family);
    auto sets = r.poll(true);
    if (sets.size() != 1) throw std::runtime_error("one set expected");
    out.set = std::move(sets.front());
    return out;
}

double toLinear(int code8) {
    const double c = code8 / 255.0;
    return c <= 0.04045 ? c / 12.92 : std::pow((c + 0.055) / 1.055, 2.4);
}

// Pixels around a projected point that differ between two renders (a 7x7 window).
int differing(const Shown& a, const Shown& b, const Screens& screens, const Vec3& p) {
    const auto at = where(a, screens, "A", p);
    if (!at) throw std::runtime_error("test point not on screen A");
    int n = 0;
    for (int dy = -3; dy <= 3; ++dy)
        for (int dx = -3; dx <= 3; ++dx) {
            const Rgb u = pixel(a.surface("A"), at->first + dx, at->second + dy), v = pixel(b.surface("A"), at->first + dx, at->second + dy);
            n += (u.r != v.r || u.g != v.g || u.b != v.b) ? 1 : 0;
        }
    return n;
}

cv::Mat noiseTexture(int w, int h, double blur, int seed, const cv::Scalar& base, double spread) {
    cv::Mat n(h, w, CV_8UC3);
    cv::RNG rng{static_cast<uint64_t>(seed)};
    rng.fill(n, cv::RNG::UNIFORM, cv::Scalar::all(0), cv::Scalar::all(255));
    cv::GaussianBlur(n, n, cv::Size(0, 0), blur);
    cv::Mat out(h, w, CV_8UC3);
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x)
            for (int k = 0; k < 3; ++k)
                out.at<cv::Vec3b>(y, x)[k] = cv::saturate_cast<uint8_t>(base[k] + spread * (n.at<cv::Vec3b>(y, x)[k] - 128.0) / 128.0 * 4);
    return out;
}

void motion(RasterSceneRenderer& r) {
    const Screens one = sample("screens-one.json");
    r.configure(one, 50);
    const Vec3 eye = one.layout.referenceEye;
    const std::string far = plane("far", "far", {-12, -12, -20}, {12, -12, -20}, {-12, 12, -20});
    // (1) Water on the left half of the far plate, a swaying textured GLB tree; the rest still.
    {
        const fs::path dir = work / "motion";
        fs::create_directories(dir / "m");
        cv::Mat plate = noiseTexture(512, 512, 2.0, 1, cv::Scalar(120, 90, 40), 40);
        cv::Mat stripes(512, 256, CV_8UC3);
        for (int x = 0; x < 256; ++x) stripes.col(x).setTo(x % 16 < 8 ? cv::Scalar(60, 140, 200) : cv::Scalar(40, 90, 150));
        stripes.copyTo(plate(cv::Rect(256, 0, 256, 512)));
        cv::imwrite((dir / "far.png").string(), plate);
        cv::Mat water(512, 512, CV_8U, cv::Scalar(0));
        water(cv::Rect(0, 0, 240, 512)).setTo(255);
        cv::GaussianBlur(water, water, cv::Size(0, 0), 6);
        cv::imwrite((dir / "m/water.png").string(), water);
        cv::Mat tree(256, 256, CV_8UC4, cv::Scalar(0, 0, 0, 0)), weight(256, 256, CV_8U, cv::Scalar(0));
        const cv::Mat leaves = noiseTexture(256, 256, 1.5, 2, cv::Scalar(40, 140, 50), 50);
        for (int y = 0; y < 256; ++y)
            for (int x = 0; x < 256; ++x) {
                const double dx = (x - 128) / 100.0, dy = (y - 128) / 100.0;
                if (dx * dx + dy * dy <= 1) {
                    const cv::Vec3b c = leaves.at<cv::Vec3b>(y, x);
                    tree.at<cv::Vec4b>(y, x) = cv::Vec4b(c[0], c[1], c[2], 255);
                }
                weight.at<uint8_t>(y, x) = uint8_t(255 * (255 - y) / 255);
            }
        cv::imwrite((dir / "tree.png").string(), tree);
        cv::imwrite((dir / "m/weight.png").string(), weight);
        MeshData quad;
        quad.positions = {0.2f, -0.5f, -4, 1.2f, -0.5f, -4, 0.2f, 0.5f, -4, 1.2f, 0.5f, -4};
        quad.uvs = {0, 1, 1, 1, 0, 0, 1, 0};
        quad.indices = {0, 1, 3, 0, 3, 2};
        writeGlb((dir / "tree.glb").string(), quad, {0, 0, 0});
        useMotionPack(r, dir, image("far", "far.png") + "," + image("tree", "tree.png", ",\"alpha\":\"straight\""),
                      far + ",{\"id\":\"tree\",\"geometry\":\"mesh\",\"mesh\":\"tree.glb\",\"asset_id\":\"tree\",\"opaque\":false}",
                      R"({"schema_version":1,"wind":{"direction_deg":90,"speed":0.5,"seed":7},"effects":[
                         {"id":"sea","type":"water_ripple","node":"far","mask":"m/water.png","amplitude_px":3,"wavelength_px":16,"glint":0},
                         {"id":"sway","type":"foliage_sway","node":"tree","mask":"m/weight.png","amplitude_px":8,"frequency_hz":0.7}]})");
        const Shown a = showAt(r, one, 50, eye, 5'000'000'000), a2 = showAt(r, one, 50, eye, 5'000'000'000), b = showAt(r, one, 50, eye, 5'700'000'000);
        expect(a.surface("A").rgba == a2.surface("A").rgba, "T56 the same motion time gives the same picture (a paused scene stands still)");
        expect(differing(a, b, one, {-5, 0, -20}) > 10, "T56 the water moves");
        expect(differing(a, b, one, {0.7, 0.25, -4}) > 10, "T56 the tree sways (near its top)");
        expect(differing(a, b, one, {6, -4, -20}) == 0, "T56 the still part of the plate does not move");
        expect(differing(a, b, one, {0.7, -0.45, -4}) <= 6, "T56 the tree's root hardly moves (weight 0 at the bottom)");
    }
    // (2) The largest displacement must not read outside a plate: an opaque plate that just covers
    //     every view of the volume passes still, and fails with the motion forced to its amplitude.
    {
        const fs::path dir = work / "motion_edge";
        fs::create_directories(dir);
        const EyeBox box = intersect(one.observationVolume, EyeBox{{-0.2, -0.15, 0.5}, {0.2, 0.15, 1.2}});
        const Surface& s = *findSurface(one, "A");
        double x0 = 1e9, x1 = -1e9, y0 = 1e9, y1 = -1e9;
        for (const auto& [name, e] : eyePointsP15(box))
            for (const Vec3& c : {s.a, s.b, s.c, s.b + (s.c - s.a)}) {
                const double k = (-5 - e.z) / (c.z - e.z);
                const Vec3 p = e + (c - e) * k;
                x0 = std::min(x0, p.x), x1 = std::max(x1, p.x), y0 = std::min(y0, p.y), y1 = std::max(y1, p.y);
            }
        const double m = 0.02;
        cv::imwrite((dir / "plate.png").string(), noiseTexture(512, 512, 2.0, 3, cv::Scalar(120, 120, 120), 30));
        cv::imwrite((dir / "all.png").string(), cv::Mat(512, 512, CV_8U, cv::Scalar(255)));
        auto holes = [&](const Shown& sh) {
            size_t n = 0;
            for (const auto& surf : sh.set.surfaces)
                for (size_t k = 0; k + 3 < surf.rgba.size(); k += 4) n += surf.rgba[k] < 128 ? 1 : 0;
            return n;
        };
        // Holes over P15, at the normal phase and with every displacement forced to its amplitude.
        auto check = [&](const std::string& effect) {
            useMotionPack(r, dir, image("plate", "plate.png"),
                          plane("wall", "plate", {x0 - m, y0 - m, -5}, {x1 + m, y0 - m, -5}, {x0 - m, y1 + m, -5}) + "," +
                              plane("behind", "plate", {x0 - m, y0 - m, -6}, {x1 + m, y0 - m, -6}, {x0 - m, y1 + m, -6}),
                          "{\"schema_version\":1,\"effects\":[" + effect + "]}");
            size_t n = 0;
            for (const auto& [name, e] : eyePointsP15(box)) {
                n += holes(showAt(r, one, 50, e, 0, nullptr, RenderMode::coverage));
                for (int k = 0; k < 8; ++k) {
                    const std::array<float, 2> d{float(std::cos(k * kPi / 4)), float(std::sin(k * kPi / 4))};
                    n += holes(showAt(r, one, 50, e, 0, &d, RenderMode::coverage));
                }
            }
            return n;
        };
        // The plate is 512 px over about 6 m: 2 cm of margin is about 1.7 px.
        const size_t none = check("");
        const size_t small = check(R"({"id":"w","type":"water_ripple","node":"wall","mask":"all.png","amplitude_px":0.5})");
        const size_t large = check(R"({"id":"w","type":"water_ripple","node":"wall","mask":"all.png","amplitude_px":8})");
        const size_t off = check(R"({"id":"w","type":"water_ripple","node":"wall","mask":"all.png","amplitude_px":8,"enabled":false})");
        expect(none == 0, "T56 the plate covers every view of the volume (" + std::to_string(none) + " holes)");
        expect(off > 100, "T56 a switched-off effect is checked at its amplitude too: the user may switch it on (SPEC 5.9)");
        expect(small == 0, "T56 a displacement within the margin shows no hole even at its largest (" + std::to_string(small) + ")");
        expect(large > 100, "T56 a displacement beyond the margin reads outside the plate: holes are found (" + std::to_string(large) + ")");
    }
    // (3) Light drift scales the picture in linear light by the expected factor.
    {
        const fs::path dir = work / "motion_light";
        fs::create_directories(dir);
        writeColour(dir / "grey.png", 8, 8, cv::Scalar(100, 100, 100));
        useMotionPack(r, dir, image("grey", "grey.png"),
                      plane("far", "grey", {-12, -12, -20}, {12, -12, -20}, {-12, 12, -20}) + "," + plane("far2", "grey", {-12, -12, -21}, {12, -12, -21}, {-12, 12, -21}),
                      R"({"schema_version":1,"effects":[{"id":"day","type":"light_drift","period_min":1,"amplitude":0.2}]})");
        const Shown base = showAt(r, one, 50, eye, 0), peak = showAt(r, one, 50, eye, 15'000'000'000); // sin = 1 at a quarter period
        const Rgb p0 = pixel(base.surface("A"), 480, 320), p1 = pixel(peak.surface("A"), 480, 320);
        const double kr = toLinear(p1.r) / toLinear(p0.r), kb = toLinear(p1.b) / toLinear(p0.b);
        expect(std::abs(kr - 1.2) < 0.03 && std::abs(kb - 1.1) < 0.03,
               "T56 light drift: x" + std::to_string(kr) + " red, x" + std::to_string(kb) + " blue (expected 1.2, 1.1)");
    }
    // (4) Mist between two layers brightens some of the view; (5) birds are where the motion puts them.
    {
        const fs::path dir = work / "motion_air";
        fs::create_directories(dir);
        writeColour(dir / "dark.png", 8, 8, cv::Scalar(30, 30, 30));
        writeColour(dir / "light.png", 8, 8, cv::Scalar(220, 220, 220));
        const std::string nodes = plane("far", "dark", {-30, -30, -40}, {30, -30, -40}, {-30, 30, -40}) + "," +
                                  plane("side", "dark", {50, 0, -6}, {51, 0, -6}, {50, 1, -6});
        useMotionPack(r, dir, image("dark", "dark.png"), nodes,
                      R"({"schema_version":1,"effects":[{"id":"haze","type":"mist","between":["far","side"],"density":0.5}]})");
        const Shown misty = showAt(r, one, 50, eye, 3'000'000'000);
        useMotionPack(r, dir, image("dark", "dark.png"), nodes,
                      R"({"schema_version":1,"effects":[{"id":"haze","type":"mist","between":["far","side"],"density":0.5,"enabled":false}]})");
        const Shown clear = showAt(r, one, 50, eye, 3'000'000'000);
        size_t brighter = 0;
        for (size_t k = 0; k + 3 < clear.surface("A").rgba.size(); k += 4) brighter += misty.surface("A").rgba[k] > clear.surface("A").rgba[k] + 3 ? 1 : 0;
        expect(brighter > 5000, "T56 mist lightens part of the view (" + std::to_string(brighter) + " px)");
        const std::string birds = R"({"schema_version":1,"wind":{"seed":3},"effects":[{"id":"gulls","type":"particles","kind":"birds","count":40,"depth_m":[4,8]}]})";
        const PackManifest pack = useMotionPack(r, dir, image("light", "light.png"),
                                                plane("far", "light", {-30, -30, -40}, {30, -30, -40}, {-30, 30, -40}) + "," +
                                                    plane("side", "light", {50, 0, -6}, {51, 0, -6}, {50, 1, -6}),
                                                birds);
        const int64_t t = 4'000'000'000;
        const Shown flock = showAt(r, one, 50, eye, t);
        const MotionFrame f = evaluateMotion(parseMotion(birds), t, pack.toWorld({0, 0, 0}));
        int visible = 0, dark = 0;
        for (const auto& p : f.particles)
            if (const auto at = where(flock, one, "A", p.positionW)) {
                ++visible;
                dark += pixel(flock.surface("A"), at->first, at->second).r < 120 ? 1 : 0;
            }
        expect(visible >= 3 && dark >= visible * 8 / 10,
               "T56 birds drawn at their positions in W (" + std::to_string(dark) + " of " + std::to_string(visible) + " in view are dark)");
    }
    // (6) An alpha mask cuts a shared plate; (7) a textured GLB maps its image by UV.
    {
        const fs::path dir = work / "motion_layers";
        fs::create_directories(dir / "m");
        writeColour(dir / "white.png", 8, 8, cv::Scalar(255, 255, 255));
        writeColour(dir / "red.png", 64, 64, cv::Scalar(0, 0, 255));
        cv::Mat half(64, 64, CV_8U, cv::Scalar(0));
        half(cv::Rect(0, 0, 32, 64)).setTo(255);
        cv::imwrite((dir / "m/half.png").string(), half);
        cv::Mat quads(64, 64, CV_8UC3);
        quads(cv::Rect(0, 0, 32, 32)).setTo(cv::Scalar(0, 0, 255));
        quads(cv::Rect(32, 0, 32, 32)).setTo(cv::Scalar(0, 255, 0));
        quads(cv::Rect(0, 32, 32, 32)).setTo(cv::Scalar(255, 0, 0));
        quads(cv::Rect(32, 32, 32, 32)).setTo(cv::Scalar(255, 255, 255));
        cv::imwrite((dir / "quads.png").string(), quads);
        MeshData quad;
        quad.positions = {0.1f, -0.4f, -3, 0.9f, -0.4f, -3, 0.1f, 0.4f, -3, 0.9f, 0.4f, -3};
        quad.uvs = {0, 1, 1, 1, 0, 0, 1, 0};
        quad.indices = {0, 1, 3, 0, 3, 2};
        writeGlb((dir / "quads.glb").string(), quad, {0, 0, 0});
        useMotionPack(r, dir, image("white", "white.png") + "," + image("red", "red.png") + "," + image("quads", "quads.png"),
                      plane("far", "white", {-12, -12, -20}, {12, -12, -20}, {-12, 12, -20}) + "," +
                          plane("cut", "red", {-0.9, -0.3, -2}, {-0.1, -0.3, -2}, {-0.9, 0.3, -2}, ",\"alpha_mask\":\"m/half.png\",\"opaque\":false") +
                          ",{\"id\":\"quads\",\"geometry\":\"mesh\",\"mesh\":\"quads.glb\",\"asset_id\":\"quads\"}",
                      R"({"schema_version":1,"effects":[]})");
        const Shown s = showAt(r, one, 50, eye, 0);
        auto at = [&](const Vec3& p) { return pixel(s.surface("A"), where(s, one, "A", p)->first, where(s, one, "A", p)->second); };
        expect(isRed(at({-0.7, 0, -2})) && at({-0.3, 0, -2}).r > 240 && at({-0.3, 0, -2}).g > 240, "T56 the alpha mask keeps the left half of the plate");
        expect(isRed(at({0.3, 0.2, -3})) && isGreen(at({0.7, 0.2, -3})) && isBlue(at({0.3, -0.2, -3})) && at({0.7, -0.2, -3}).g > 240,
               "T56 a textured GLB layer maps its image by UV (top-left red, top-right green, bottom-left blue)");
    }
    // (8) A partial video (video_patch) over its plate rectangle; (9) the sky drifts in longitude, the ground stays.
    {
        const fs::path dir = work / "motion_patch";
        fs::create_directories(dir / "media");
        writeColour(dir / "grey.png", 256, 256, cv::Scalar(128, 128, 128));
        cv::imwrite((dir / "mask.png").string(), cv::Mat(256, 256, CV_8U, cv::Scalar(255)));
        fixture::VideoSpec v;
        v.path = (dir / "media/red.mkv").string();
        v.frames = 4;
        v.uniform = true;
        v.uniformColour = {1, 0, 0};
        v.fullRange = true;
        const auto w = fixture::writeVideo(v);
        useMotionPack(r, dir, image("grey", "grey.png") + ",{\"id\":\"patch\",\"kind\":\"video\",\"path\":\"media/red.mkv\"}",
                      plane("far", "grey", {-12, -12, -20}, {12, -12, -20}, {-12, 12, -20}) + "," + plane("far2", "grey", {-12, -12, -21}, {12, -12, -21}, {-12, 12, -21}),
                      R"({"schema_version":1,"effects":[{"id":"falls","type":"video_patch","node":"far","mask":"mask.png","asset_id":"patch","rect_px":[64,64,192,192]}]})",
                      "\"timeline\":{\"duration_ns\":\"" + std::to_string(w.endNs) + "\",\"loop\":true},");
        VideoAsset va(v.path);
        const Shown s = showAt(r, one, 50, eye, 0, nullptr, RenderMode::colour, {{"patch", va.waitFrameAt(0, 0, 0, 5000)}});
        const Rgb inside = pixel(s.surface("A"), where(s, one, "A", {0, 0, -20})->first, where(s, one, "A", {0, 0, -20})->second);
        const Rgb outside = pixel(s.surface("A"), where(s, one, "A", {-7, -4, -20})->first, where(s, one, "A", {-7, -4, -20})->second);
        expect(inside.r > 200 && inside.g < 60 && std::abs(outside.r - 128) <= 3 && std::abs(outside.g - 128) <= 3,
               "T56 the partial video covers its rectangle of the plate and nothing else");

        const fs::path sky = work / "motion_sky";
        fs::create_directories(sky);
        writeSky(sky / "sky.png");
        cv::Mat skyMask(512, 1024, CV_8U, cv::Scalar(0));
        skyMask(cv::Rect(0, 0, 1024, 250)).setTo(255);
        cv::imwrite((sky / "skymask.png").string(), skyMask);
        writeColour(sky / "grey.png", 8, 8, cv::Scalar(128, 128, 128));
        useMotionPack(r, sky, image("sky", "sky.png", ",\"projection\":\"equirectangular_360x180\"") + "," + image("grey", "grey.png"),
                      "{\"id\":\"sky\",\"geometry\":\"infinite_direction_background\",\"asset_id\":\"sky\"}," +
                          plane("a", "grey", {50, 0, -6}, {51, 0, -6}, {50, 1, -6}) + "," + plane("b", "grey", {50, 0, -7}, {51, 0, -7}, {50, 1, -7}),
                      R"({"schema_version":1,"wind":{"direction_deg":90,"speed":0.5},"effects":[{"id":"c","type":"sky_drift","node":"sky","mask":"skymask.png","speed_deg_per_min":30}]})");
        const Shown t0 = showAt(r, one, 50, eye, 0), t1 = showAt(r, one, 50, eye, 20'000'000'000);
        const auto red0 = centroid(t0.surface("A"), isRed), red1 = centroid(t1.surface("A"), isRed);
        const auto green0 = centroid(t0.surface("A"), isGreen), green1 = centroid(t1.surface("A"), isGreen);
        expect(red0 && red1 && green0 && green1, "T56 sky and ground markers visible");
        expect(red1->first - red0->first > 20, "T56 the sky drifts with the wind (+X): the cloud marker moved right " + std::to_string(red1->first - red0->first) + " px");
        expect(std::abs(green1->first - green0->first) < 0.5 && std::abs(green1->second - green0->second) < 0.5, "T56 the ground does not drift");
    }
}

} // namespace

int main() {
    work = fs::temp_directory_path() / ("madoverse-scene-test-" + std::to_string(::getpid()));
    try {
        fs::create_directories(work);
        RuntimeConfig runtime;
        RasterSceneRenderer renderer(runtime);
        std::cout << "renderer: " << renderer.glRenderer() << (renderer.softwareRenderer() ? " (software)" : "") << "\n";
        parallax(renderer);
        seam(renderer);
        compositing(renderer);
        coverage(renderer);
        background(renderer);
        glbAndFade(renderer);
        motion(renderer);
        fs::remove_all(work);
    } catch (const std::exception& e) {
        std::cerr << "FAIL after " << checks << " checks: " << e.what() << "\n";
        fs::remove_all(work);
        return 1;
    }
    std::cout << "madoverse scenes: " << checks << " checks passed (T05b, T06b, T19, T20, background, GLB, fade, T56 motion)\n";
    return 0;
}
