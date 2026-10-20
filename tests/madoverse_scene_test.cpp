// Scene packs on the GPU (SPEC 6, 8.4, 12.1-12.3; T05b, T06b, T19, T20 renderer parts) with the
// same renderer as the Window, checked against independent projections and colour arithmetic:
// near/far parallax and the screen-plane cut, seam continuity and one picture time across
// surfaces, straight/premultiplied alpha and mattes composited in linear light without fringes,
// coverage flags (holes, hard layer edges, back faces; black material is not a hole), the
// direction background (azimuth, T_W_S rotation, no seam at 0/360 degrees), GLB vertex colours,
// and the scene-change fade.
#include "madoverse/frame.hpp"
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
        fs::remove_all(work);
    } catch (const std::exception& e) {
        std::cerr << "FAIL after " << checks << " checks: " << e.what() << "\n";
        fs::remove_all(work);
        return 1;
    }
    std::cout << "madoverse scenes: " << checks << " checks passed (T05b, T06b, T19, T20, background, GLB, fade)\n";
    return 0;
}
