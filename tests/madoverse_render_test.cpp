// RasterSceneRenderer checks with software EGL (SPEC 18.1): depth occlusion and projected positions
// against the independent math (F03, F12), the frame-set code read back from every surface's
// pixels (T07 pixel part), in-flight limits (T26 renderer part), and resource counts across
// 2->3->4->2 reconfiguration and a rejected GPU budget (T08, T27 renderer part).
// M4: decoded video on the W-fixed plane: colour through matrix, range and transfer against
// independently computed codes, orientation marker under display rotation, sample aspect ratio
// (T21), and one uploaded picture seen by every surface (T15 pixel part).
#include "madoverse/frame.hpp"
#include "madoverse/pack.hpp"
#include "madoverse/raster.hpp"
#include "madoverse/scene.hpp"
#include "madoverse/screen_markers.hpp"
#include "madoverse/video.hpp"
#include "media_fixture.hpp"

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <iostream>
#include <map>
#include <stdexcept>
#include <string>

#include <unistd.h>

using namespace madoverse;

namespace {

int checks = 0;
const std::string root = PORTAL_RESOURCE_ROOT;

void expect(bool condition, const std::string& message) {
    ++checks;
    if (!condition) throw std::runtime_error(message);
}

Screens sample(const std::string& name) { return loadScreens(root + "/config/sample/madoverse/" + name); }

ViewFamily family(const Screens& screens, uint64_t number, const Vec3& eye, uint64_t generation) {
    ViewFamily f;
    f.frameSetNumber = number;
    f.eye.renderEyeWorldM = eye;
    f.surfaceSetGeneration = generation;
    const ViewPlan plan = planViews(screens, eye);
    f.targets = plan.targets;
    f.excluded = plan.excluded;
    return f;
}

struct Rgb {
    int r, g, b;
};

Rgb pixel(const RenderedSurface& s, int x, int yFromBottom) {
    const size_t i = (size_t(yFromBottom) * s.width + x) * 4;
    return {s.rgba[i], s.rgba[i + 1], s.rgba[i + 2]};
}

uint64_t setCode(const RenderedSurface& s) {
    const int cell = std::max(8, int(std::lround(s.height / 40.0)));
    const int top = s.height - 4, right = s.width - 4;
    uint64_t code = 0;
    for (int bit = 0; bit < 16; ++bit) {
        const Rgb p = pixel(s, right - bit * cell - cell / 2, top - cell / 2);
        if (p.r > 128 && p.g > 128 && p.b > 128) code |= 1ull << bit;
    }
    const Rgb marker = pixel(s, right - 16 * cell - cell / 2, top - cell / 2);
    if (!(marker.r > 200 && marker.g < 60 && marker.b < 60)) throw std::runtime_error("set code marker missing on " + s.id);
    return code;
}

const RenderedSurface& surfaceOf(const RenderedSet& set, const char* id) {
    for (const auto& s : set.surfaces)
        if (s.id == id) return s;
    throw std::runtime_error(std::string("surface missing from rendered set: ") + id);
}

void occlusionAndPositions(RasterSceneRenderer& renderer) {
    const Screens l2 = sample("screens-l2.json");
    renderer.configure(l2, 1);
    const Surface& a = *findSurface(l2, "A");
    // From x = -0.1 the near post (0.05 m behind A) hides the far post (1.9 m behind A).
    const Vec3 aligned{-0.1, 0, 0.8};
    renderer.submit(family(l2, 1, aligned, 1));
    expect(!renderer.canSubmit(), "one cycle in flight blocks the next submit (max_inflight_render_cycles 1)");
    auto sets = renderer.poll(true);
    expect(sets.size() == 1 && sets[0].surfaces.size() == 2 && renderer.canSubmit(), "one complete cycle with both surfaces");
    const Projection p = makeWindowProjection(a, aligned, 0.05);
    const PixelPoint nearCentre = projectToPixel(p, a, {-0.1, 0, -0.05});
    const RenderedSurface& image = surfaceOf(sets[0], "A");
    for (int dx = -2; dx <= 2; ++dx) {
        const Rgb c = pixel(image, int(nearCentre.x) + dx, int(nearCentre.y));
        expect(c.r > 150 && c.g < 110 && c.b < 110, "near post (red) occludes the far post at the projected centre");
    }
    // From x = +0.1 the far post is visible on its own where the math puts it.
    const Vec3 apart{0.1, 0, 0.8};
    renderer.submit(family(l2, 2, apart, 1));
    sets = renderer.poll(true);
    const PixelPoint farCentre = projectToPixel(makeWindowProjection(a, apart, 0.05), a, {-0.1, 0.2, -1.9});
    const Rgb far = pixel(surfaceOf(sets[0], "A"), int(std::lround(farCentre.x)), int(farCentre.y));
    expect(far.r < 60 && far.g > 120 && far.b > 180, "far post (cyan) drawn at its projected position");
    const PixelPoint nearAgain = projectToPixel(makeWindowProjection(a, apart, 0.05), a, {-0.1, 0, -0.05});
    const Rgb nearPixel = pixel(surfaceOf(sets[0], "A"), int(std::lround(nearAgain.x)), int(nearAgain.y));
    expect(nearPixel.r > 150 && nearPixel.g < 110, "near post drawn at its projected position");
}

// runtime screen_tilt (2026-10-22): a view family's scene turn moves the scene about the line through
// the pivot parallel to W x; the far post is drawn where the turned point projects.
void sceneTurn(RasterSceneRenderer& renderer) {
    const Screens l2 = sample("screens-l2.json");
    renderer.configure(l2, 12);
    const Surface& a = *findSurface(l2, "A");
    // The far post runs from y -0.3 to +0.3 at 1.9 m; turned 4 degrees about A's centre it rises about 13 cm.
    const Vec3 eye{0.1, 0, 0.8}, post{-0.1, 0.25, -1.9}, bottom{-0.1, -0.27, -1.9}, pivot = (a.b + a.c) * 0.5;
    const double angle = 4 * M_PI / 180;
    ViewFamily f = family(l2, 80, eye, 12);
    f.drawSetCode = false;
    f.sceneTurnRad = angle;
    f.sceneTurnPivot = pivot;
    renderer.submit(f);
    const RenderedSet set = renderer.poll(true).at(0);
    const double c = std::cos(angle), s = std::sin(angle);
    const Vec3 d = post - pivot, turned = pivot + Vec3{d.x, c * d.y - s * d.z, s * d.y + c * d.z};
    const Projection p = makeWindowProjection(a, eye, 0.05);
    const PixelPoint there = projectToPixel(p, a, turned), before = projectToPixel(p, a, bottom);
    expect(std::abs(there.y - projectToPixel(p, a, post).y) > 20, "the turn moves the far post by more than 20 px");
    const Rgb far = pixel(surfaceOf(set, "A"), int(std::lround(there.x)), int(std::lround(there.y)));
    expect(far.r < 60 && far.g > 120 && far.b > 180, "far post (cyan) drawn at its turned position");
    const Rgb old = pixel(surfaceOf(set, "A"), int(std::lround(before.x)), int(std::lround(before.y)));
    expect(!(old.r < 60 && old.g > 120 && old.b > 180), "the post's unturned bottom end is no longer drawn");
}

// The start-up alignment's inset (2026-10-22): drawn over its surface only, inside its rectangle,
// with its picture's top row at the top and its sRGB values kept.
void inset(RasterSceneRenderer& renderer) {
    const Screens l2 = sample("screens-l2.json");
    renderer.configure(l2, 13);
    ViewFamily f = family(l2, 90, {0, 0, 0.8}, 13);
    f.drawSetCode = false;
    auto picture = std::make_shared<ScreenInset>();
    picture->width = 4, picture->height = 4, picture->serial = 1;
    for (int y = 0; y < 4; ++y)
        for (int x = 0; x < 4; ++x) {
            const bool top = y < 2;
            picture->rgba.insert(picture->rgba.end(), {uint8_t(top ? 200 : 20), uint8_t(top ? 20 : 200), 128, 255});
        }
    f.inset = picture;
    f.insetSurface = "A";
    f.insetRect = {0.25, 0.25, 0.5, 0.5};
    renderer.submit(f);
    const RenderedSet with = renderer.poll(true).at(0);
    ViewFamily g = family(l2, 91, {0, 0, 0.8}, 13);
    g.drawSetCode = false;
    renderer.submit(g);
    const RenderedSet without = renderer.poll(true).at(0);
    const RenderedSurface &a = surfaceOf(with, "A"), &a0 = surfaceOf(without, "A");
    const int w = a.width, h = a.height;
    const Rgb upper = pixel(a, w / 2, int(h * 0.62)), lower = pixel(a, w / 2, int(h * 0.38)); // pixel(): rows from the bottom
    expect(std::abs(upper.r - 200) <= 3 && std::abs(upper.g - 20) <= 3 && std::abs(upper.b - 128) <= 3, "inset top half drawn at the top, sRGB kept");
    expect(std::abs(lower.r - 20) <= 3 && std::abs(lower.g - 200) <= 3, "inset bottom half drawn at the bottom");
    const Rgb outside = pixel(a, w / 10, h / 10), outside0 = pixel(a0, w / 10, h / 10);
    expect(outside.r == outside0.r && outside.g == outside0.g && outside.b == outside0.b, "outside the inset unchanged");
    const Rgb b = pixel(surfaceOf(with, "B"), surfaceOf(with, "B").width / 2, surfaceOf(with, "B").height / 2);
    const Rgb b0 = pixel(surfaceOf(without, "B"), surfaceOf(without, "B").width / 2, surfaceOf(without, "B").height / 2);
    expect(b.r == b0.r && b.g == b0.g && b.b == b0.b, "the other surface has no inset");
}

// SPEC 10.5 (T55): the edges towards where the eye left are darkened on every surface by the same
// rule, after the scene; other edges and the inside are unchanged.
void edgeDimming(RasterSceneRenderer& renderer) {
    const Screens l2 = sample("screens-l2.json");
    renderer.configure(l2, 11);
    auto render = [&](const Vec3& direction, double strength) {
        ViewFamily f = family(l2, 70, {0, 0, 0.8}, 11);
        f.drawSetCode = false;
        f.eye.edgeDimDirection = direction;
        f.eye.edgeDimStrength = strength;
        renderer.submit(f);
        return renderer.poll(true).at(0);
    };
    const RenderedSet plain = render({}, 0), right = render({1, 0, 0}, 1.0), up = render({0, 1, 0}, 1.0);
    const RenderedSurface &a0 = surfaceOf(plain, "A"), &a1 = surfaceOf(right, "A"), &b0 = surfaceOf(plain, "B"), &b1 = surfaceOf(right, "B");
    const int w = a0.width, h = a0.height;
    auto same = [](const RenderedSurface& x, const RenderedSurface& y, int px, int py) {
        const Rgb p = pixel(x, px, py), q = pixel(y, px, py);
        return p.r == q.r && p.g == q.g && p.b == q.b;
    };
    const Rgb edge = pixel(a1, w - 1, h / 2), before = pixel(a0, w - 1, h / 2);
    expect(edge.r <= 2 && edge.g <= 2 && edge.b <= 2 && before.r > 10, "T55 the right edge of A goes dark (strength 1 at the border)");
    const Rgb half = pixel(a1, w - 1 - int(0.04 * std::min(w, h)), h / 2);
    expect(half.r > edge.r && half.r < before.r, "T55 the darkening ramps over the band");
    expect(same(a0, a1, 0, h / 2) && same(a0, a1, w / 2, h / 2) && same(a0, a1, w / 2, h - 1), "T55 left edge, inside and top of A unchanged");
    // B's right axis is +z (towards the viewer): leaving to +x darkens none of its edges.
    bool unchanged = true;
    for (int y = 0; y < b0.height; y += 7)
        for (int x = 0; x < b0.width; x += 7) unchanged = unchanged && same(b0, b1, x, y);
    expect(unchanged, "T55 B unchanged when the eye left along its normal");
    // Upwards: the top edges of every surface, by the same rule.
    for (const char* id : {"A", "B"}) {
        const RenderedSurface &p = surfaceOf(plain, id), &q = surfaceOf(up, id);
        const Rgb top = pixel(q, p.width / 2, p.height - 1);
        expect(top.r <= 2 && same(p, q, p.width / 2, 0), std::string("T55 the top edge of ") + id + " darkened, the bottom not");
    }
}

void setCodes(RasterSceneRenderer& renderer) {
    const Screens flrf = sample("screens-flrf.json");
    renderer.configure(flrf, 7);
    const std::map<uint64_t, Vec3> eyes{{40961, {0.05, 0.02, 0.9}}, {40962, {-0.1, -0.05, 0.7}}, {40963, {0.15, 0.1, 1.1}}};
    for (const auto& [number, eye] : eyes) {
        renderer.submit(family(flrf, number, eye, 7));
        const auto sets = renderer.poll(true);
        expect(sets.size() == 1 && sets[0].frameSetNumber == number && sets[0].surfaces.size() == 4, "four surfaces per cycle");
        for (const auto& s : sets[0].surfaces)
            expect(setCode(s) == (number & 0xffff), "T07 every surface of set " + std::to_string(number) + " shows its code (" + s.id + ")");
    }
    expect(renderer.counters().inflightCycles == 0, "nothing left in flight");
}

// The stereo mode's screen markers (screen_markers.hpp): on every surface the GPU fills exactly the pixels
// of the CPU picture the detector was checked on (madoverse-screen-markers-test), and nothing else changes
// (the set code is left out), four on each surface, none at the seams.
void screenMarkers(RasterSceneRenderer& renderer) {
    const Screens flrf = sample("screens-flrf.json");
    renderer.configure(flrf, 8);
    ViewFamily plain = family(flrf, 41001, {0.05, 0.02, 0.9}, 8);
    plain.drawSetCode = false;
    ViewFamily marked = plain;
    marked.drawSetCode = true; // left out with the markers
    marked.screenMarkers.enabled = true;
    renderer.submit(plain);
    const auto a = renderer.poll(true);
    renderer.submit(marked);
    const auto b = renderer.poll(true);
    expect(a.size() == 1 && b.size() == 1 && b[0].surfaces.size() == 4, "screen markers: both cycles published");
    int index = 0;
    for (const auto& sf : flrf.layout.surfaces) {
        const RenderedSurface &p = surfaceOf(a[0], sf.id.c_str()), &q = surfaceOf(b[0], sf.id.c_str());
        cv::Mat want(sf.outputHeight, sf.outputWidth, CV_8UC1, cv::Scalar(77)); // 77: not a marker pixel
        drawScreenMarkers(want, sf, index++, screenMarkerSpots(flrf, sf.id, marked.screenMarkers), marked.screenMarkers);
        size_t marker = 0, wrong = 0, changed = 0;
        for (int y = 0; y < q.height; ++y)
            for (int x = 0; x < q.width; ++x) {
                const uint8_t w = want.at<uint8_t>(q.height - 1 - y, x); // the picture is y down, the read-back bottom row first
                const Rgb got = pixel(q, x, y), before = pixel(p, x, y);
                if (w == 77) {
                    changed += got.r != before.r || got.g != before.g || got.b != before.b;
                    continue;
                }
                ++marker;
                wrong += got.r != w || got.g != w || got.b != w;
            }
        expect(marker > 0 && wrong == 0, "screen markers: " + sf.id + " shows the CPU picture's marker pixels (" + std::to_string(wrong) + " of " +
                                             std::to_string(marker) + " differ)");
        expect(changed == 0, "screen markers: nothing else on " + sf.id + " changes, no set code (" + std::to_string(changed) + " pixels)");
    }
}

void reconfiguration(RasterSceneRenderer& renderer) {
    const std::map<std::string, size_t> sizes{{"screens-l2.json", 2}, {"screens-flr.json", 3}, {"screens-flrf.json", 4}};
    uint64_t generation = 100;
    for (int round = 0; round < 10; ++round)
        for (const char* name : {"screens-l2.json", "screens-flr.json", "screens-flrf.json", "screens-l2.json"}) {
            const Screens s = sample(name);
            renderer.configure(s, ++generation);
            const RendererCounters c = renderer.counters();
            expect(c.framebuffers == sizes.at(name) && c.pixelBuffers == 3 * sizes.at(name),
                   std::string("T27 resources match the surface count after ") + name);
            renderer.submit(family(s, generation, s.layout.referenceEye, generation));
            if (round % 2 == 0) renderer.poll(true); // odd rounds reconfigure with a cycle in flight
        }
    renderer.poll(true);
    const RendererCounters c = renderer.counters();
    expect(c.framebuffers == 2 && c.pixelBuffers == 6 && c.inflightCycles == 0, "T27 back to two surfaces without leftovers");
    expect(c.discardedCycles >= 15, "T08 cycles in flight at a reconfiguration are discarded, not published");
    // A family of an old generation is refused.
    bool refused = false;
    try {
        renderer.submit(family(sample("screens-l2.json"), 1, {0, 0, 0.8}, 1));
    } catch (const std::exception&) {
        refused = true;
    }
    expect(refused, "T08 a view family of another generation is refused");
}

void gpuBudget() {
    RuntimeConfig small;
    small.maxOwnedGpuBytes = 8ull << 20; // two 960x640 surfaces need about 19 MiB
    RasterSceneRenderer renderer(small);
    const Screens one = sample("screens-one.json");
    bool rejected = false;
    try {
        renderer.configure(sample("screens-l2.json"), 2);
    } catch (const std::exception& e) {
        rejected = std::string(e.what()).find("max_owned_gpu_bytes") != std::string::npos;
    }
    expect(rejected && renderer.counters().framebuffers == 0, "T26 a configuration over the GPU budget is rejected before allocation");
    RuntimeConfig fits;
    RasterSceneRenderer second(fits);
    second.configure(one, 1);
    bool keeps = false;
    try {
        second.configure(sample("screens-flrf.json"), 2);
        keeps = true;
    } catch (const std::exception&) {
    }
    expect(keeps, "four surfaces fit the default 512 MiB budget");
}

// ---- video (M4) ----------------------------------------------------------------------------

std::filesystem::path mediaDir;

double srgbEncode(double l) { return l <= 0.0031308 ? 12.92 * l : 1.055 * std::pow(l, 1 / 2.4) - 0.055; }
double srgbDecode(double v) { return v <= 0.04045 ? v / 12.92 : std::pow((v + 0.055) / 1.055, 2.4); }
// The 8-bit code an sRGB display needs for coded value v under the transfer (SPEC 12.3).
int expectedCode(double v, const std::string& transfer) {
    const double light = transfer == "srgb" ? srgbDecode(v) : std::pow(v, 2.4); // BT.1886 with zero black
    return int(std::lround(255 * srgbEncode(light)));
}

struct Shown {
    RenderedSet set;
    ViewFamily family;
};

// The video on a plane behind the anchor surface: a planar_video (D0) pack, as --video makes.
struct VideoPlane {
    Vec3 bottomLeft, bottomRight, topLeft;
};

VideoPlane useVideo(RasterSceneRenderer& r, const Screens& screens, const VideoAsset& asset, double fill = 1.3) {
    const VideoInfo& info = asset.info();
    const PackManifest pack = planarVideoPack(screens, info.path, info.displayAspect, "", info.loopLengthNs, true, 0.6, fill);
    r.beginScene(std::make_shared<PreparedScene>(prepareScene(pack, {{"video", info}})));
    while (!r.buildScene(1'000'000'000)) {
    }
    r.commitScene();
    const auto& c = pack.nodes.front().corners;
    return {c[0], c[1], c[2]};
}

Shown show(RasterSceneRenderer& r, const Screens& screens, uint64_t generation, uint64_t number, const Vec3& eye,
           const std::shared_ptr<const VideoFrame>& frame) {
    Shown out;
    out.family = family(screens, number, eye, generation);
    out.family.packId = r.sceneId();
    out.family.videoFrames = {{"video", frame}};
    r.submit(out.family);
    auto sets = r.poll(true);
    if (sets.size() != 1) throw std::runtime_error("one rendered set expected");
    out.set = std::move(sets.front());
    return out;
}

// The pixel showing display point (du, dv) of the plane (0,0 = top-left of the displayed picture),
// located with the independent projection; nullopt when it falls outside the surface.
std::optional<Rgb> planePixel(const Shown& shown, const Screens& screens, const char* id, const VideoPlane& plane, double du, double dv) {
    const Vec3 p = plane.bottomLeft + (plane.bottomRight - plane.bottomLeft) * du + (plane.topLeft - plane.bottomLeft) * (1 - dv);
    for (const auto& view : shown.family.targets)
        if (view.id == id) {
            const PixelPoint px = projectToPixel(view.projection, *findSurface(screens, id), p);
            const RenderedSurface& image = surfaceOf(shown.set, id);
            if (!px.inFront || px.x < 1 || px.y < 1 || px.x >= image.width - 1 || px.y >= image.height - 1) return std::nullopt;
            return pixel(image, int(px.x), int(px.y));
        }
    return std::nullopt;
}

std::shared_ptr<const VideoFrame> firstFrame(VideoAsset& asset) {
    auto f = asset.waitFrameAt(0, 0, 0, 5000);
    if (!f) throw std::runtime_error("no decoded frame");
    return f;
}

void videoColour(RasterSceneRenderer& r) {
    const Screens one = sample("screens-one.json");
    r.configure(one, 300);
    struct Case {
        const char* name;
        std::array<double, 3> rgb;
        bool fullRange, bt601;
        const char* policy;
    };
    const Case cases[] = {
        {"grey 50% limited BT.709, bt1886", {0.5, 0.5, 0.5}, false, false, "bt1886"},
        {"grey 50% limited BT.709, as_srgb", {0.5, 0.5, 0.5}, false, false, "as_srgb"},
        {"grey 50% full range", {0.5, 0.5, 0.5}, true, false, "bt1886"},
        {"orange limited BT.709", {0.8, 0.3, 0.1}, false, false, "bt1886"},
        {"orange limited BT.601", {0.8, 0.3, 0.1}, false, true, "bt1886"},
        {"orange full range BT.709, as_srgb", {0.8, 0.3, 0.1}, true, false, "as_srgb"},
        {"dark blue limited BT.709", {0.1, 0.15, 0.6}, false, false, "bt1886"},
    };
    int n = 0;
    std::map<std::string, int> greyCodes;
    for (const auto& c : cases) {
        fixture::VideoSpec spec;
        spec.path = (mediaDir / ("colour" + std::to_string(n++) + ".mkv")).string();
        spec.frames = 2;
        spec.uniform = true;
        spec.uniformColour = c.rgb;
        spec.fullRange = c.fullRange;
        spec.bt601 = c.bt601;
        fixture::writeVideo(spec);
        VideoOptions options;
        options.transferPolicy = c.policy;
        VideoAsset asset(spec.path, options);
        const VideoInfo& info = asset.info();
        expect(info.matrixUsed == (c.bt601 ? "bt601" : "bt709") && info.rangeUsed == (c.fullRange ? "full" : "limited"),
               std::string("T21 ") + c.name + ": matrix and range read from the stream tags");
        const VideoPlane plane = useVideo(r, one, asset);
        const Shown shown = show(r, one, 300, 900 + n, one.layout.referenceEye, firstFrame(asset));
        const std::string transfer = std::string(c.policy) == "as_srgb" ? "srgb" : "bt1886";
        for (double du : {0.35, 0.6})
            for (double dv : {0.3, 0.55}) {
                const auto px = planePixel(shown, one, "A", plane, du, dv);
                expect(px.has_value(), "plane point visible");
                const int want[3] = {expectedCode(c.rgb[0], transfer), expectedCode(c.rgb[1], transfer), expectedCode(c.rgb[2], transfer)};
                const int got[3] = {px->r, px->g, px->b};
                for (int k = 0; k < 3; ++k)
                    expect(std::abs(got[k] - want[k]) <= 3, std::string("T21 ") + c.name + ": channel " + std::to_string(k) + " code " +
                                                              std::to_string(got[k]) + ", expected " + std::to_string(want[k]));
                if (c.rgb[0] == 0.5) greyCodes[c.policy] = got[0];
            }
    }
    expect(greyCodes["bt1886"] < greyCodes["as_srgb"] - 4, "T21 BT.1886 and sRGB transfers give different codes (" +
                                                               std::to_string(greyCodes["bt1886"]) + " vs " + std::to_string(greyCodes["as_srgb"]) + ")");
    expect(r.counters().videoUploads >= 7, "one upload per new picture");
}

bool isRed(const Rgb& c) { return c.r > 150 && c.g < 80 && c.b < 80; }

void videoOrientation(RasterSceneRenderer& r) {
    const Screens one = sample("screens-one.json");
    r.configure(one, 400);
    // A clockwise display rotation moves the coded top-left marker: 90 -> top-right,
    // 180 -> bottom-right, 270 -> bottom-left of the displayed picture.
    const std::map<int, std::pair<double, double>> marker{{0, {0, 0}}, {90, {1, 0}}, {180, {1, 1}}, {270, {0, 1}}};
    for (const auto& [rotation, corner] : marker) {
        fixture::VideoSpec spec;
        spec.path = (mediaDir / ("rotate" + std::to_string(rotation) + ".mp4")).string();
        spec.frames = 2;
        spec.rotationDegrees = rotation;
        fixture::writeVideo(spec);
        VideoAsset asset(spec.path);
        const VideoInfo& info = asset.info();
        const double aspect = rotation % 180 ? 240.0 / 320 : 320.0 / 240;
        expect(info.rotationDegrees == rotation && std::abs(info.displayAspect - aspect) < 1e-9,
               "T21 rotation " + std::to_string(rotation) + " read from the display matrix (aspect " + std::to_string(info.displayAspect) + ")");
        const VideoPlane plane = useVideo(r, one, asset, 0.4);
        const Shown shown = show(r, one, 400, 1000 + uint64_t(rotation), one.layout.referenceEye, firstFrame(asset));
        // 8 coded pixels in from each corner: inside the 16-pixel marker when it is there.
        const double inset = 8.0 / (rotation % 180 ? 240 : 320), insetV = 8.0 / (rotation % 180 ? 320 : 240);
        for (const auto& [r2, c2] : marker) {
            const double du = c2.first ? 1 - inset : inset, dv = c2.second ? 1 - insetV : insetV;
            const auto px = planePixel(shown, one, "A", plane, du, dv);
            expect(px.has_value(), "corner of the displayed picture is on the surface");
            const bool expected = c2 == corner;
            expect(isRed(*px) == expected, "T21 rotation " + std::to_string(rotation) + ": marker " + (expected ? "at" : "not at") + " corner (" +
                                                std::to_string(c2.first) + "," + std::to_string(c2.second) + ")");
        }
    }
}

void videoAspect(RasterSceneRenderer& r) {
    const Screens one = sample("screens-one.json");
    r.configure(one, 500);
    fixture::VideoSpec spec;
    spec.path = (mediaDir / "sar2.mkv").string();
    spec.frames = 2;
    spec.sarNum = 2;
    spec.sarDen = 1;
    fixture::writeVideo(spec);
    VideoAsset asset(spec.path);
    const VideoInfo& info = asset.info();
    expect(info.sarNum == 2 && info.sarDen == 1 && std::abs(info.displayAspect - 640.0 / 240) < 1e-9, "T21 SAR 2:1 read; display aspect 8:3");
    const VideoPlane plane = useVideo(r, one, asset, 0.4);
    const Shown shown = show(r, one, 500, 1100, one.layout.referenceEye, firstFrame(asset));
    const int background = expectedCode(fixture::backgroundLevel(0), "bt1886");
    // Just inside and just outside the top and bottom edges of the 8:3 picture, away from patches.
    const auto inTop = planePixel(shown, one, "A", plane, 0.75, 0.12), outTop = planePixel(shown, one, "A", plane, 0.75, -0.06);
    const auto inBottom = planePixel(shown, one, "A", plane, 0.9, 0.95), outBottom = planePixel(shown, one, "A", plane, 0.9, 1.06);
    expect(inTop && outTop && inBottom && outBottom, "aspect sample points on the surface");
    expect(std::abs(inTop->g - background) <= 3 && std::abs(inBottom->g - background) <= 3, "T21 the picture fills its 8:3 rectangle");
    expect(std::abs(outTop->g - background) > 8 && std::abs(outBottom->g - background) > 8,
           "T21 nothing of the picture outside the 8:3 rectangle (SAR applied)");
}

// One picture per cycle on every surface: the frame index read from the background grey on A and
// B is the same and is the uploaded frame's.
void videoShared(RasterSceneRenderer& r) {
    const Screens l2 = sample("screens-l2.json");
    r.configure(l2, 600);
    fixture::VideoSpec spec;
    spec.path = (mediaDir / "shared.mkv").string();
    spec.frames = 6;
    const auto written = fixture::writeVideo(spec);
    VideoAsset asset(spec.path);
    const VideoPlane plane = useVideo(r, l2, asset);
    const uint64_t uploadsBefore = r.counters().videoUploads;
    for (size_t index = 0; index < written.startsNs.size(); ++index) {
        const auto frame = asset.waitFrameAt(0, written.startsNs[index], 0, 5000);
        expect(frame && frame->index == index, "frame decoded");
        const Shown shown = show(r, l2, 600, 1200 + index, l2.layout.referenceEye, frame);
        for (const char* id : {"A", "B"}) {
            int seen = 0;
            for (double du = 0.3; du < 0.99; du += 0.02) {
                const auto px = planePixel(shown, l2, id, plane, du, 0.42);
                if (!px || std::abs(px->r - px->g) > 3 || std::abs(px->g - px->b) > 3) continue; // off-surface or covered by the scene
                int best = -1, bestError = 1000;
                for (int k = 0; k < 16; ++k) {
                    const int e = std::abs(px->g - expectedCode(fixture::backgroundLevel(k), "bt1886"));
                    if (e < bestError) {
                        bestError = e;
                        best = k;
                    }
                }
                if (bestError > 3) continue; // a grid line or post edge
                expect(best == int(index % 16), std::string("T15 surface ") + id + " shows frame " + std::to_string(index) + " (read " +
                                                    std::to_string(best) + ")");
                ++seen;
            }
            expect(seen >= 2, std::string("T15 the video plane is visible on surface ") + id + " (" + std::to_string(seen) + " samples)");
        }
    }
    expect(r.counters().videoUploads - uploadsBefore == written.startsNs.size(), "T15 one upload per new picture, not per surface");
    // The same picture again is not uploaded again.
    const auto again = asset.waitFrameAt(0, written.startsNs.back(), 0, 5000);
    show(r, l2, 600, 1300, l2.layout.referenceEye, again);
    expect(r.counters().videoUploads - uploadsBefore == written.startsNs.size(), "T15 an unchanged picture is not uploaded again");
    r.beginScene(nullptr); // back to foundation_lab
    r.commitScene();
    expect(r.counters().sceneGpuBytes == 0 && r.sceneId() == "foundation_lab", "T27 video textures released with the scene");
}

void videoBudget() {
    RuntimeConfig small;
    small.maxOwnedGpuBytes = 24ull << 20; // fits the two surfaces (~19 MiB), not 1920x1080 video textures
    RasterSceneRenderer renderer(small);
    renderer.configure(sample("screens-l2.json"), 1);
    bool rejected = false;
    auto big = std::make_shared<PreparedScene>();
    big->packId = "big_video";
    big->videoSizes["video"] = {1920, 1080};
    big->bindings.push_back({"video|", "video", "", 1920, 1080, 0, "bt1886", false});
    try {
        renderer.beginScene(big);
    } catch (const std::exception& e) {
        rejected = std::string(e.what()).find("max_owned_gpu_bytes") != std::string::npos;
    }
    expect(rejected && !renderer.scenePending() && renderer.counters().sceneGpuBytes == 0,
           "T26 video textures over the GPU budget are refused before allocation");
}

} // namespace

int main() {
    try {
        RuntimeConfig runtime;
        RasterSceneRenderer renderer(runtime);
        std::cout << "renderer: " << renderer.glRenderer() << (renderer.softwareRenderer() ? " (software)" : "") << "\n";
        occlusionAndPositions(renderer);
        setCodes(renderer);
        screenMarkers(renderer);
        edgeDimming(renderer);
        sceneTurn(renderer);
        inset(renderer);
        reconfiguration(renderer);
        gpuBudget();
        mediaDir = std::filesystem::temp_directory_path() / ("madoverse-render-test-" + std::to_string(::getpid()));
        std::filesystem::create_directories(mediaDir);
        videoColour(renderer);
        videoOrientation(renderer);
        videoAspect(renderer);
        videoShared(renderer);
        videoBudget();
        std::filesystem::remove_all(mediaDir);
    } catch (const std::exception& e) {
        std::cerr << "FAIL after " << checks << " checks: " << e.what() << "\n";
        if (!mediaDir.empty()) std::filesystem::remove_all(mediaDir);
        return 1;
    }
    std::cout << "madoverse render: " << checks << " checks passed (depth/position, T07 set codes, screen markers, T55 edge darkening, T08/T26/T27 renderer, T21 colour/orientation/SAR, T15 shared picture)\n";
    return 0;
}
