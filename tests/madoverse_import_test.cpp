// Import path checks without a GPU or the depth model (SPEC 5.0, 5.4-5.6; T40, T41 mesh part,
// T42, T43, T52 geometry part, I3): synthetic clips with known pan, zoom, shake, scene cuts,
// static segments and loop periods; normalisation (constant rate, key frames, colour tags, seam
// crossfade, audio length and seam, rotation, stabilisation); the coverage plan against an
// independent brute-force ray computation for 1-4 surfaces and several eye volumes; reconstruction
// of a synthetic scene with known depth (layer depths and boundaries, fill and extrapolation
// masks, quality numbers, meshes in S, no triangles across depth steps) and of a 360x180 source.
// M9 (T40-T42 image items, T52 panorama): image checks on a synthetic landscape with known tilt,
// blur, resolution, exposure and 360 seam defects; tiled depth against a synthetic estimator with
// per-tile scales; photos with an element map (motion.json, water and sway masks, the wider fill
// behind moving regions, GLB layers, manifest v3); levelling; a cylindrical panorama. The
// segmentation model is used only when present (local/models), otherwise reported as not run.
// 2026-10-27: HEIC photos (an iPhone's) read through the system on macOS, upright, with their 35 mm focal length; a
// portrait picture's field of view across its short side; elsewhere HEIC refused with the reason.
#include "madoverse/import.hpp"
#include "madoverse/image_file.hpp"
#include "madoverse/audio.hpp"
#include "madoverse/motion.hpp"
#include "madoverse/pack.hpp"
#include "madoverse/segmentation.hpp"
#include "madoverse/sound.hpp"
#include "madoverse/sound_library.hpp"
#include "madoverse/video.hpp"
#include "import_fixture.hpp"

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/channel_layout.h>
#include <libavutil/display.h>
#include <libavutil/opt.h>
#include <libswscale/swscale.h>
}

#include <opencv2/imgcodecs.hpp>
#include <opencv2/imgproc.hpp>
#include "portal/opencv_compat.hpp"

#ifdef __APPLE__
#include <CoreFoundation/CoreFoundation.h>
#include <CoreGraphics/CoreGraphics.h>
#include <ImageIO/ImageIO.h>
#endif

#include <cmath>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <limits>
#include <random>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>

#include <unistd.h>

using namespace madoverse;
using namespace madoverse::importfx;
namespace fs = std::filesystem;

namespace {

constexpr double kPi = 3.14159265358979323846;
int checks = 0;
fs::path work;
const std::string root = PORTAL_RESOURCE_ROOT;

void expect(bool condition, const std::string& message) {
    ++checks;
    if (!condition) throw std::runtime_error(message);
}

void check(int code, const char* what) {
    if (code < 0) {
        char text[256];
        av_strerror(code, text, sizeof(text));
        throw std::runtime_error(std::string(what) + ": " + text);
    }
}

MotionOptions shortOptions() {
    MotionOptions o;
    o.minSegmentNs = 2'000'000'000;
    o.loopMinNs = 2'000'000'000;
    o.loopMaxNs = 7'000'000'000;
    return o;
}

const int64_t kFrame24 = 41'666'667;

// ---- T40: motion, cuts, static segments, loops -------------------------------------------------

void motion() {
    const cv::Mat land = texture(800, 500, 1), other = texture(800, 500, 2), water = texture(640, 360, 3);
    auto still = [&](int i) { return noisy(withWater(shifted(land, 0, 0, 1, 640, 360), water, 270, i * 2.5), unsigned(i)); };
    // Static camera with moving water and sensor noise: one segment, the whole clip (no false rejection).
    {
        ClipSpec s{(work / "static.mkv").string()};
        s.frame = still;
        writeClip(s);
        const MotionReport r = analyzeMotion(s.path, shortOptions());
        expect(r.cuts == 0, "static: no cuts");
        expect(r.segments.size() == 1, "static: one segment, got " + std::to_string(r.segments.size()));
        expect(r.segments[0].startNs == 0 && std::abs(r.segments[0].endNs - 8'000'000'000) <= kFrame24, "static: the segment is the whole clip");
        expect(r.segments[0].maxRmsPx <= 0.3 && r.segments[0].driftPx <= 2.0, "static: motion within the limits");
        expect(std::abs(r.fps - 24) < 1e-6, "static: nominal fps");
        expect(!r.lastFrameRepeatsFirst, "static: last frame is not the first");
    }
    // Pan, zoom, shake: no static segment, and the motion is measured above the limit.
    cv::RNG shake(7);
    std::vector<cv::Point2d> jitter;
    for (int i = 0; i < 192; ++i) jitter.push_back({shake.gaussian(1.0), shake.gaussian(1.0)});
    const std::vector<std::pair<std::string, std::function<cv::Mat(int)>>> moving = {
        {"pan", [&](int i) { return noisy(shifted(land, i * 0.5, 0, 1, 640, 360), unsigned(i)); }},
        {"zoom", [&](int i) { return noisy(shifted(land, 0, 0, std::pow(1.002, i), 640, 360), unsigned(i)); }},
        {"shake", [&](int i) { return noisy(shifted(land, jitter[size_t(i)].x, jitter[size_t(i)].y, 1, 640, 360), unsigned(i)); }},
    };
    for (const auto& [name, frame] : moving) {
        ClipSpec s{(work / (name + ".mkv")).string()};
        s.frame = frame;
        writeClip(s);
        const MotionReport r = analyzeMotion(s.path, shortOptions());
        double maxRms = 0;
        for (const auto& m : r.samples) maxRms = std::max(maxRms, m.rmsPx);
        expect(r.segments.empty(), name + ": no static segment");
        expect(maxRms > 0.6, name + ": motion measured (" + std::to_string(maxRms) + " px)");
        expect(r.cuts == 0, name + ": camera motion is not a cut");
    }
    // A scene cut at 4 s: one cut at the right frame and the two halves as segments.
    {
        ClipSpec s{(work / "cut.mkv").string()};
        s.frame = [&](int i) { return noisy(shifted(i < 96 ? land : other, 0, 0, 1, 640, 360), unsigned(i)); };
        writeClip(s);
        const MotionReport r = analyzeMotion(s.path, shortOptions());
        expect(r.cuts == 1, "cut: one cut, got " + std::to_string(r.cuts));
        int64_t cutAt = -1;
        for (const auto& m : r.samples)
            if (m.cut) cutAt = m.timeNs;
        expect(std::abs(cutAt - 96 * kFrame24) <= 1'000'000, "cut: at frame 96");
        expect(r.segments.size() == 2, "cut: two segments");
        for (const auto& seg : r.segments)
            expect((seg.startNs == 0 && std::abs(seg.endNs - 96 * kFrame24) <= 1'000'000) ||
                       (std::abs(seg.startNs - 96 * kFrame24) <= 1'000'000 && std::abs(seg.endNs - 8'000'000'000) <= kFrame24),
                   "cut: segments are the halves");
    }
    // Still 0-3 s, a pan 3-4 s, still 4-8 s: the known segments, longest first.
    {
        ClipSpec s{(work / "partial.mkv").string()};
        s.frame = [&](int i) {
            const double x = i < 72 ? 0 : i < 96 ? (i - 72) * 1.0 : 24.0;
            return noisy(shifted(land, x, 0, 1, 640, 360), unsigned(i));
        };
        writeClip(s);
        const MotionReport r = analyzeMotion(s.path, shortOptions());
        expect(r.segments.size() == 2, "partial: two segments, got " + std::to_string(r.segments.size()));
        expect(std::abs(r.segments[0].startNs - 96 * kFrame24) <= 1'000'000 + kFrame24 && std::abs(r.segments[0].endNs - 8'000'000'000) <= kFrame24,
               "partial: 4-8 s first");
        expect(r.segments[1].startNs == 0 && std::abs(r.segments[1].endNs - 73 * kFrame24) <= 1'000'000 + kFrame24, "partial: then 0-3 s");
    }
    // Loop seams: water whose pattern repeats every 3 s. Passing seams (SSIM 0.95) are multiples
    // of 3 s and the longest comes first; the clip whose last frame repeats the first is told.
    {
        ClipSpec s{(work / "period.mkv").string()};
        s.frames = 7 * 24 + 1;
        s.frame = [&](int i) { return noisy(withWater(shifted(land, 0, 0, 1, 640, 360), water, 250, i * 640.0 / 72), unsigned(i % 72)); };
        writeClip(s);
        const MotionReport r = analyzeMotion(s.path, shortOptions());
        expect(!r.loops.empty() && r.loops[0].similarity >= 0.95, "period: a passing seam");
        expect(std::abs(r.loops[0].lengthNs - 6'000'000'000) <= 1'000'000, "period: the longest passing seam is 6 s, got " + std::to_string(r.loops[0].lengthNs));
        for (const auto& l : r.loops)
            if (l.similarity >= 0.95) {
                const double periods = l.lengthNs / 3e9;
                expect(std::abs(periods - std::round(periods)) < 0.01, "period: passing seams are whole periods");
            }
        expect(!r.lastFrameRepeatsFirst, "period: 7 s + 1 frame is not a repeat of the first (2.33 periods)");
        ClipSpec t{(work / "repeat.mkv").string()};
        t.frames = 72 + 1;
        t.frame = s.frame;
        writeClip(t);
        expect(analyzeMotion(t.path, shortOptions()).lastFrameRepeatsFirst, "repeat: the last frame equals the first");
        // Water that never repeats: no seam passes.
        ClipSpec u{(work / "aperiodic.mkv").string()};
        u.frame = [&](int i) {
            return noisy(withWater(shifted(land, 0, 0, 1, 640, 360), texture(640, 360, unsigned(100 + i / 6)), 250, 0), unsigned(i));
        };
        writeClip(u);
        const MotionReport ra = analyzeMotion(u.path, shortOptions());
        expect(ra.loops.empty() || ra.loops[0].similarity < 0.95, "aperiodic: no passing seam");
    }
    // The survey of a clip.
    {
        const SourceSurvey sv = surveySource((work / "static.mkv").string());
        expect(sv.problems.empty() && sv.kind == "video" && sv.width == 640 && sv.height == 360, "survey: size");
        expect(std::abs(sv.fps - 24) < 0.05 && !sv.hasAudio && !sv.equirectangular && sv.videoCodec == "h264", "survey: fps, audio, codec");
        expect(surveySource((work / "missing.mkv").string()).problems.size() == 1, "survey: missing file is a problem");
        std::ofstream(work / "garbage.mkv") << "not a video";
        expect(!surveySource((work / "garbage.mkv").string()).problems.empty(), "survey: unreadable file is a problem");
    }
}

// ---- I3: normalisation -------------------------------------------------------------------------

std::vector<cv::Mat> decodeAll(const std::string& path, int w = 0) {
    FrameReader r(path, w);
    std::vector<cv::Mat> frames;
    cv::Mat f;
    int64_t t;
    while (r.next(f, t)) frames.push_back(f.clone());
    return frames;
}

// Mean absolute luma difference (chroma is subsampled 4:2:0 twice on the way, so busy colour
// textures differ per pixel in R and B while the picture and its timing agree).
double meanAbs(const cv::Mat& a, const cv::Mat& b) {
    cv::Mat ga, gb, d;
    cv::cvtColor(a, ga, cv::COLOR_BGR2GRAY);
    cv::cvtColor(b, gb, cv::COLOR_BGR2GRAY);
    cv::absdiff(ga, gb, d);
    return cv::mean(d)[0];
}

void normalisation() {
    const cv::Mat land = texture(1400, 800, 11), water = texture(1280, 720, 12);
    // 1280x720, a slow brightness ramp (the head and the tail differ), patches, a tone track.
    auto source = [&](int i) {
        cv::Mat f = withWater(shifted(land, 0, 0, 1, 1280, 720), water, 560, i * 3.0);
        f.convertTo(f, -1, 1, (i - 96) * 0.25);
        cv::rectangle(f, {40, 40}, {120, 120}, {60, 60, 200}, cv::FILLED);  // a red patch (BGR)
        cv::rectangle(f, {140, 40}, {220, 120}, {128, 128, 128}, cv::FILLED);
        return noisy(f, unsigned(i), 1.0);
    };
    ClipSpec s{(work / "source720.mkv").string(), 1280, 720};
    s.audio = true;
    s.frame = source;
    writeClip(s);
    const std::string sourceHash = sha256File(s.path);
    NormalizeOptions o;
    o.inputPath = s.path;
    o.outputPath = (work / "clip.mp4").string();
    o.audioOutputPath = (work / "clip.wav").string();
    o.startNs = 1'000'000'000;
    o.endNs = 7'000'000'000;
    o.crossfadeNs = 1'000'000'000;
    o.longEdge = 640;
    o.preset = "veryfast";
    const NormalizeReport r = normalizeClip(o);
    expect(sha256File(s.path) == sourceHash, "normalise: the source is unchanged");
    expect(r.width == 640 && r.height == 360, "normalise: long edge 640");
    expect(r.fpsNum == 24 && r.fpsDen == 1 && r.frames == 120 && r.crossfadeFrames == 24, "normalise: 6 s at 24 fps minus a 1 s crossfade");
    expect(r.durationNs == 5'000'000'000, "normalise: 5 s");
    expect(r.seamSsim >= 0.95, "normalise: the seam passes after the crossfade (" + std::to_string(r.seamSsim) + ")");
    // Timing and tags as the Window reads them.
    const VideoInfo info = probeVideo(o.outputPath);
    expect(info.codec == "h264" && info.startsNs.size() == 120, "normalise: 120 H.264 frames");
    bool cfr = true;
    for (size_t i = 0; i < info.startsNs.size(); ++i) cfr = cfr && std::abs(info.startsNs[i] - int64_t(i) * kFrame24) <= 1'000'000;
    expect(cfr && !info.variableFrameRate, "normalise: constant frame rate");
    expect(std::abs(info.loopLengthNs - 5'000'000'000) <= 1'000'000, "normalise: loop length 5 s, got " + std::to_string(info.loopLengthNs));
    expect(info.matrix == "bt709" && info.range == "tv" && info.primaries == "bt709" && info.transfer == "bt709", "normalise: BT.709 limited tags");
    // Profile and key frames: High, one every 24 frames exactly.
    {
        AVFormatContext* f = nullptr;
        check(avformat_open_input(&f, o.outputPath.c_str(), nullptr, nullptr), "open output");
        check(avformat_find_stream_info(f, nullptr), "stream info");
        expect(f->streams[0]->codecpar->profile == 100 && f->streams[0]->codecpar->format == AV_PIX_FMT_YUV420P, "normalise: High profile yuv420p");
        AVPacket* p = av_packet_alloc();
        std::vector<int64_t> keys;
        const AVRational tb = f->streams[0]->time_base;
        while (av_read_frame(f, p) >= 0) {
            if (p->flags & AV_PKT_FLAG_KEY) keys.push_back(av_rescale_q(p->pts, tb, {1, 24}));
            av_packet_unref(p);
        }
        av_packet_free(&p);
        avformat_close_input(&f);
        expect(keys == std::vector<int64_t>({0, 24, 48, 72, 96}), "normalise: key frames every second");
    }
    // Content: after the crossfade the clip is the source from 1 s on; colours survive.
    const auto out = decodeAll(o.outputPath), src = decodeAll(s.path, 640);
    {
        int best = -1;
        double bestDiff = 1e9;
        for (int k = 70; k < 100; ++k)
            if (meanAbs(out[60], src[size_t(k)]) < bestDiff) {
                bestDiff = meanAbs(out[60], src[size_t(k)]);
                best = k;
            }
        expect(best == 84 && bestDiff < 2.5, "normalise: frame 60 is source frame 84 (closest " + std::to_string(best) + ", " + std::to_string(bestDiff) + ")");
    }
    expect(meanAbs(out[60], src[24 + 61]) > meanAbs(out[60], src[24 + 60]), "normalise: aligned to the frame");
    const cv::Vec3b red = out[60].at<cv::Vec3b>(40, 40), grey = out[60].at<cv::Vec3b>(40, 90);
    const cv::Vec3b redSrc = src[84].at<cv::Vec3b>(40, 40), greySrc = src[84].at<cv::Vec3b>(40, 90);
    for (int c = 0; c < 3; ++c) expect(std::abs(red[c] - redSrc[c]) <= 4 && std::abs(grey[c] - greySrc[c]) <= 4, "normalise: patch colours");
    // The seam: frame 0 continues from the last frame (mostly the source just after it).
    expect(meanAbs(out[0], src[24 + 120]) < meanAbs(out[0], src[24]), "normalise: frame 0 is mostly the tail");
    expect(meanAbs(out[23], src[24 + 23]) < meanAbs(out[23], src[24 + 143]), "normalise: frame 23 is mostly the head");
    // Audio: exactly the clip's length, the source after the fade, a continuous seam.
    {
        const AudioClip a = loadAudioClip(o.audioOutputPath, 48000, 1 << 26);
        expect(a.frames() == 240000 && r.audioSamples == 240000, "normalise: audio 5 s at 48 kHz");
        double worst = 0;
        for (int64_t k = 48000; k < 240000; k += 97) {
            const double t = double(48000 + k) / 48000;
            worst = std::max(worst, std::abs(a.samples[size_t(k) * 2] - 8000 * std::sin(2 * kPi * 440 * t) / 32768.0));
        }
        expect(worst < 3.0 / 32768, "normalise: audio is the source segment");
        const double jump = std::abs(a.samples[0] - a.samples[size_t(239999) * 2]), step = 2 * kPi * 440 / 48000 * 8000 / 32768;
        expect(jump < 1.2 * step, "normalise: no click at the audio seam");
    }
    // Rotation: a portrait phone clip comes out upright without a display matrix.
    {
        ClipSpec p{(work / "rotated.mkv").string(), 640, 360, 48};
        p.rotationDegrees = 90;
        p.frame = [&](int i) {
            cv::Mat f = noisy(shifted(land, 0, 0, 1, 640, 360), unsigned(i));
            cv::rectangle(f, {0, 0}, {60, 60}, {0, 0, 255}, cv::FILLED); // coded top-left
            return f;
        };
        writeClip(p);
        NormalizeOptions po;
        po.inputPath = p.path;
        po.outputPath = (work / "rotated.mp4").string();
        po.preset = "veryfast";
        const NormalizeReport pr = normalizeClip(po);
        const VideoInfo pi = probeVideo(po.outputPath);
        expect(pr.width == 360 && pr.height == 640 && pi.rotationDegrees == 0, "rotation: upright portrait");
        const cv::Mat f0 = decodeAll(po.outputPath).front();
        const cv::Vec3b corner = f0.at<cv::Vec3b>(20, 340);
        expect(corner[2] > 200 && corner[0] < 60, "rotation: the coded top-left shows at the top right (clockwise 90)");
    }
    // Stabilisation: a shaking camera passes the motion check after normalisation.
    {
        cv::RNG rng(5);
        std::vector<cv::Point2d> jitter;
        for (int i = 0; i < 96; ++i) jitter.push_back({rng.gaussian(0.7), rng.gaussian(0.7)});
        ClipSpec k{(work / "shaky.mkv").string(), 640, 360, 96};
        k.frame = [&](int i) { return noisy(shifted(land, jitter[size_t(i)].x, jitter[size_t(i)].y, 1, 640, 360), unsigned(i)); };
        writeClip(k);
        MotionOptions mo = shortOptions();
        mo.minSegmentNs = 3'000'000'000;
        expect(analyzeMotion(k.path, mo).segments.empty(), "shaky: fails before stabilisation");
        NormalizeOptions ko;
        ko.inputPath = k.path;
        ko.outputPath = (work / "stable.mp4").string();
        ko.stabilize = true;
        ko.preset = "veryfast";
        const NormalizeReport kr = normalizeClip(ko);
        expect(kr.stabilizeMaxShiftPx > 1 && kr.stabilizeMaxShiftPx < 6, "shaky: corrections measured");
        expect(std::abs(kr.fovScale - 0.96) < 1e-9, "shaky: the crop narrows the field of view by 4 %");
        const MotionReport after = analyzeMotion(ko.outputPath, mo);
        expect(after.segments.size() == 1 && after.segments[0].startNs == 0, "shaky: one static segment after stabilisation");
    }
    // Refusals.
    bool refused = false;
    try {
        NormalizeOptions bad = o;
        bad.outputPath = (work / "other.mp4").string();
        bad.crossfadeNs = 300'000'000;
        normalizeClip(bad);
    } catch (const std::invalid_argument&) {
        refused = true;
    }
    expect(refused, "normalise: crossfade outside 0.5-2 s refused");
    refused = false;
    try {
        normalizeClip(o); // output exists
    } catch (const std::invalid_argument&) {
        refused = true;
    }
    expect(refused, "normalise: never overwrites");
}

// ---- T43: coverage plan against independent ray sampling --------------------------------------

void coverage() {
    for (const char* name : {"screens-one", "screens-l2", "screens-flr", "screens-flrf"}) {
        const Screens screens = loadScreens(root + "/config/sample/madoverse/" + name + ".json");
        const auto tws = cameraAtReferenceEye(screens, 0);
        const EyeBox sample = screens.observationVolume;
        const std::vector<EyeBox> boxes = {sample, EyeBox{sample.min + Vec3{0.1, 0.05, 0.1}, sample.max + Vec3{0.1, 0.05, 0.3}},
                                           EyeBox{screens.layout.referenceEye - Vec3{0.02, 0.02, 0.02}, screens.layout.referenceEye + Vec3{0.02, 0.02, 0.02}}};
        for (const EyeBox& box : boxes) {
            const SourceCamera camera{1920, 1080, 65};
            const CoveragePlan plan = planCoverage(screens, box, tws, camera, {3, 10});
            size_t index = 0;
            for (const auto& s : screens.layout.surfaces) {
                if (!s.enabled) continue;
                const SurfaceNeed& need = plan.surfaces[index++];
                expect(need.surfaceId == s.id, "coverage: surface order");
                // Independent computation: a 7x7x7 grid of eyes and a 17x17 grid on the surface,
                // rays turned into S by the inverse of T_W_S built here from its columns.
                double azMin = 1e9, azMax = -1e9, elMin = 1e9, elMax = -1e9;
                for (int i = 0; i < 7; ++i)
                    for (int j = 0; j < 7; ++j)
                        for (int k = 0; k < 7; ++k) {
                            const Vec3 eye{box.min.x + (box.max.x - box.min.x) * i / 6, box.min.y + (box.max.y - box.min.y) * j / 6,
                                           box.min.z + (box.max.z - box.min.z) * k / 6};
                            for (int u = 0; u <= 16; ++u)
                                for (int v = 0; v <= 16; ++v) {
                                    const Vec3 p = s.a + (s.b - s.a) * (u / 16.0) + (s.c - s.a) * (v / 16.0);
                                    const Vec3 w = p - eye;
                                    const Vec3 xS{tws[0], tws[4], tws[8]}, yS{tws[1], tws[5], tws[9]}, zS{tws[2], tws[6], tws[10]};
                                    const double x = portal::dot(w, xS), y = portal::dot(w, yS), z = portal::dot(w, zS);
                                    const double az = std::atan2(x, -z) * 180 / kPi, el = std::atan2(y, std::hypot(x, z)) * 180 / kPi;
                                    azMin = std::min(azMin, az);
                                    azMax = std::max(azMax, az);
                                    elMin = std::min(elMin, el);
                                    elMax = std::max(elMax, el);
                                }
                        }
                const std::string where = std::string(name) + "/" + s.id;
                expect(std::abs(need.azimuth.minDeg - azMin) < 1e-6 && std::abs(need.azimuth.maxDeg - azMax) < 1e-6, where + ": azimuth range equals the sampled one");
                expect(need.elevation.minDeg <= elMin + 1e-6 && need.elevation.maxDeg >= elMax - 1e-6, where + ": elevation range contains the sampled one");
                expect(elMin - need.elevation.minDeg < 0.3 && need.elevation.maxDeg - elMax < 0.3, where + ": elevation range is tight");
            }
            // Layer rectangles contain every sampled ray's hit and are attained.
            for (size_t l = 0; l < plan.layers.size(); ++l) {
                const LayerNeed& layer = plan.layers[l];
                double x0 = 1e9, y0 = 1e9, x1 = -1e9, y1 = -1e9;
                bool unreachable = false;
                for (const auto& s : screens.layout.surfaces) {
                    if (!s.enabled) continue;
                    for (int i = 0; i <= 4; ++i)
                        for (int j = 0; j <= 4; ++j)
                            for (int k = 0; k <= 4; ++k) {
                                const Vec3 eye{box.min.x + (box.max.x - box.min.x) * i / 4, box.min.y + (box.max.y - box.min.y) * j / 4,
                                               box.min.z + (box.max.z - box.min.z) * k / 4};
                                for (int u = 0; u <= 8; ++u)
                                    for (int v = 0; v <= 8; ++v) {
                                        const Vec3 p = s.a + (s.b - s.a) * (u / 8.0) + (s.c - s.a) * (v / 8.0);
                                        const Vec3 d = directionInSource(tws, eye, p);
                                        const Vec3 e{portal::dot(eye - Vec3{tws[3], tws[7], tws[11]}, Vec3{tws[0], tws[4], tws[8]}),
                                                     portal::dot(eye - Vec3{tws[3], tws[7], tws[11]}, Vec3{tws[1], tws[5], tws[9]}),
                                                     portal::dot(eye - Vec3{tws[3], tws[7], tws[11]}, Vec3{tws[2], tws[6], tws[10]})};
                                        if (d.z >= -1e-9 || e.z <= -layer.depthM) {
                                            unreachable = true;
                                            continue;
                                        }
                                        const Vec3 hit = e + d * ((-layer.depthM - e.z) / d.z);
                                        const auto px = camera.pixelOf(hit);
                                        if (!px) continue;
                                        x0 = std::min(x0, (*px)[0]);
                                        y0 = std::min(y0, (*px)[1]);
                                        x1 = std::max(x1, (*px)[0]);
                                        y1 = std::max(y1, (*px)[1]);
                                    }
                            }
                }
                const std::string where = std::string(name) + " layer " + std::to_string(l);
                expect(layer.reachable == !unreachable, where + ": rays that never meet the layer are reported");
                if (!layer.reachable) continue; // the corners no longer bound the hits (rays near parallel)
                expect(layer.rectPx[0] <= x0 + 1e-6 && layer.rectPx[1] <= y0 + 1e-6 && layer.rectPx[2] >= x1 - 1e-6 && layer.rectPx[3] >= y1 - 1e-6,
                       where + ": rectangle contains the sampled hits");
                expect(std::abs(layer.rectPx[0] - x0) < 1e-6 && std::abs(layer.rectPx[3] - y1) < 1e-6, where + ": rectangle is attained at the corners");
            }
        }
    }
    // The sample L: the side surface needs about 5..90 degrees to the right and a 16:9 clip at
    // 65 degrees does not cover it (SPEC 5.6); a 360 x 180 view does.
    const Screens l2 = loadScreens(root + "/config/sample/madoverse/screens-l2.json");
    const CoveragePlan plan = planCoverage(l2, l2.observationVolume, cameraAtReferenceEye(l2, 0), SourceCamera{1920, 1080, 65}, {});
    expect(std::abs(plan.surfaces[0].azimuth.maxDeg - 39.8) < 0.5 && std::abs(plan.surfaces[1].azimuth.minDeg - 5.2) < 0.5 &&
               std::abs(plan.surfaces[1].azimuth.maxDeg - 90) < 0.5,
           "coverage: the sample L needs A +-40 and B 5-90 degrees");
    expect(std::find(plan.deficientSurfaces.begin(), plan.deficientSurfaces.end(), "B") != plan.deficientSurfaces.end(), "coverage: B is deficient for 16:9");
    expect(plan.capturedRatio > 0.4 && plan.capturedRatio < 0.8, "coverage: part of the needed directions captured");
    const CoveragePlan wide = planCoverage(l2, l2.observationVolume, cameraAtReferenceEye(l2, 0), SourceCamera{1920, 1080, 170}, {});
    expect(wide.capturedRatio > plan.capturedRatio, "coverage: a wider camera captures more");
    // Facing: turning the camera right moves the needed azimuths left.
    const CoveragePlan turned = planCoverage(l2, l2.observationVolume, cameraAtReferenceEye(l2, 30), SourceCamera{1920, 1080, 65}, {});
    expect(std::abs(turned.surfaces[0].azimuth.minDeg - (plan.surfaces[0].azimuth.minDeg - 30)) < 1e-6, "coverage: yaw turns the needed directions");
}

// ---- T42: reconstruction of a scene with known depth -------------------------------------------

// The scene in the camera frame (camera at the origin, looking along -Z): planes at z = -4 (a rock,
// bottom left), -12 (hills) and -40 (mountains) with their own textures, sky above. Returns the
// image and the depth along the axis (infinity for the sky).
struct Scene {
    cv::Mat image, depth, label; // label: 0 near, 1 mid, 2 far, 3 sky
};

Scene renderScene(const SourceCamera& cam, const std::function<Vec3(double, double)>& rayOf) {
    Scene s;
    s.image.create(cam.height, cam.width, CV_8UC3);
    s.depth.create(cam.height, cam.width, CV_32F);
    s.label.create(cam.height, cam.width, CV_8U);
    const cv::Mat tex[3] = {texture(512, 512, 21), texture(512, 512, 22), texture(512, 512, 23)};
    const double planes[3] = {4, 12, 40};
    for (int y = 0; y < cam.height; ++y)
        for (int x = 0; x < cam.width; ++x) {
            const Vec3 d = rayOf(x + 0.5, y + 0.5);
            int hit = 3;
            Vec3 p{0, 0, 0};
            for (int k = 0; k < 3 && hit == 3; ++k) {
                if (d.z >= -1e-6) break;
                p = d * (planes[k] / -d.z);
                const bool inside = k == 0 ? (p.x < -0.4 && p.y < -0.5) : k == 1 ? (p.y < -0.6 + 0.5 * std::sin(p.x / 1.5)) : (p.y < 4 + 2.5 * std::sin(p.x / 6));
                if (inside) hit = k;
            }
            s.label.at<uint8_t>(y, x) = uint8_t(hit);
            if (hit == 3) {
                const double el = std::asin(std::clamp(d.y, -1.0, 1.0));
                s.image.at<cv::Vec3b>(y, x) = cv::Vec3b(uint8_t(230 - 60 * el), uint8_t(190 - 40 * el), uint8_t(150 - 50 * el));
                s.depth.at<float>(y, x) = std::numeric_limits<float>::infinity();
            } else {
                const double scale = 512 / (hit == 0 ? 3.0 : hit == 1 ? 9.0 : 30.0);
                const int tx = int(std::floor(p.x * scale)) & 511, ty = int(std::floor(p.y * scale)) & 511;
                s.image.at<cv::Vec3b>(y, x) = tex[hit].at<cv::Vec3b>(ty, tx);
                s.depth.at<float>(y, x) = float(planes[hit]);
            }
        }
    return s;
}

void reconstruction() {
    const std::string screens = root + "/config/sample/madoverse/screens-l2.json";
    const SourceCamera cam{960, 540, 65};
    const Scene scene = renderScene(cam, [&](double u, double v) { return cam.directionOf(u, v); });
    cv::imwrite((work / "scene.png").string(), scene.image);
    cv::imwrite((work / "scene_depth.tiff").string(), scene.depth);
    ReconstructOptions o;
    o.imagePath = (work / "scene.png").string();
    o.depthInputPath = (work / "scene_depth.tiff").string();
    o.outputDir = (work / "pack_photo").string();
    o.packId = "synthetic_photo";
    o.screensPath = screens;
    o.hfovDeg = 65;
    o.hfovSource = "specified";
    o.layers = 3;
    o.workWidth = 960;
    o.provenanceJson = R"({"schema_version":1,"sources":[{"origin":"own_recording","author":"test","rights_confirmed":true,)"
                       R"("rights_confirmed_on":"2026-10-20","license":"own","sha256":")" + sha256File(o.imagePath) + R"("}]})";
    const ReconstructReport r = reconstructPack(o);
    expect(r.layerDepthsM.size() == 3 && std::abs(r.layerDepthsM[0] - 4) < 0.04 && std::abs(r.layerDepthsM[1] - 12) < 0.12 && std::abs(r.layerDepthsM[2] - 40) < 0.4,
           "reconstruct: layer depths 4, 12, 40 m");
    const PackManifest m = loadPackManifest(o.outputDir);
    expect(m.depthLevel == "D2" && m.nodes.size() == 4, "reconstruct: D2 with a background and three layers");
    {
        const Screens l2s = loadScreens(screens);
        const PackCheck c = checkPackContent(m, &l2s);
        std::string first;
        for (const auto& i : c.issues)
            if (i.severity == "error" && first.empty()) first = i.where + ": " + i.message;
        expect(c.ok(), "reconstruct: the pack passes the content check (" + first + ")");
    }
    // Layer boundaries: alpha inside the regions (unit uv, plates in C pixels plus margins).
    const Screens l2 = loadScreens(screens);
    for (int k = 0; k < 3; ++k) {
        const cv::Mat plate = cv::imread((fs::path(o.outputDir) / ("layers/layer" + std::to_string(k) + "_plate.png")).string(), cv::IMREAD_UNCHANGED);
        const cv::Mat inpaint = cv::imread((fs::path(o.outputDir) / ("layers/layer" + std::to_string(k) + "_inpaint.png")).string(), cv::IMREAD_GRAYSCALE);
        const cv::Mat outpaint = cv::imread((fs::path(o.outputDir) / ("layers/layer" + std::to_string(k) + "_outpaint.png")).string(), cv::IMREAD_GRAYSCALE);
        expect(plate.type() == CV_8UC4 && inpaint.size() == plate.size() && outpaint.size() == plate.size(), "reconstruct: plate and masks of one size");
        // The frame's position in the plate: the outpaint mask is 0 exactly there.
        cv::Mat inside = outpaint == 0;
        const cv::Rect frame = cv::boundingRect(inside);
        expect(frame.width == 960 && frame.height == 540 && cv::countNonZero(inside) == 960 * 540, "reconstruct: outpaint is everything outside the frame");
        cv::Mat eroded[4];
        for (int c = 0; c < 4; ++c) {
            cv::erode(scene.label == c, eroded[c], cv::getStructuringElement(cv::MORPH_ELLIPSE, {13, 13}));
        }
        int wrong = 0, total = 0, inpaintWrong = 0;
        for (int y = 0; y < 540; y += 3)
            for (int x = 0; x < 960; x += 3) {
                const int a = plate.at<cv::Vec4b>(frame.y + y, frame.x + x)[3];
                const uint8_t fill = inpaint.at<uint8_t>(frame.y + y, frame.x + x);
                for (int c = 0; c < 4; ++c)
                    if (eroded[c].at<uint8_t>(y, x)) {
                        ++total;
                        const bool shouldShow = c <= k;
                        if (shouldShow != (a > 200) || (!shouldShow && a > 20)) ++wrong;
                        // Filled exactly where nearer layers cover this one.
                        if ((c < k) != (fill > 0)) ++inpaintWrong;
                    }
            }
        expect(wrong == 0, "reconstruct: layer " + std::to_string(k) + " alpha follows the depth classes (" + std::to_string(wrong) + " wrong)");
        expect(inpaintWrong == 0, "reconstruct: layer " + std::to_string(k) + " fill mask is the nearer layers (" + std::to_string(inpaintWrong) + " wrong)");
        // Mesh: vertices of the layer's own region lie on its plane and project to their pixel;
        // no triangle spans a depth step.
        // Photos: GLB layers (manifest v3).
        const MeshData mesh = loadGlb((fs::path(o.outputDir) / ("layers/layer" + std::to_string(k) + ".glb")).string());
        const double planes[3] = {4, 12, 40};
        int onPlane = 0, offPlane = 0;
        for (size_t v = 0; v < mesh.positions.size() / 3; ++v) {
            const Vec3 p{mesh.positions[3 * v], mesh.positions[3 * v + 1], mesh.positions[3 * v + 2]};
            const double u = (mesh.uvs[2 * v] * plate.cols) - frame.x, w = (mesh.uvs[2 * v + 1] * plate.rows) - frame.y;
            const auto px = cam.pixelOf(p);
            if (!px || std::abs((*px)[0] - u) > 0.01 || std::abs((*px)[1] - w) > 0.01) ++offPlane;
            const int ix = int(u), iy = int(w);
            if (ix >= 0 && iy >= 0 && ix < 960 && iy < 540 && eroded[k].at<uint8_t>(iy, ix)) {
                if (std::abs(-p.z - planes[k]) < 1e-3 * planes[k]) ++onPlane;
                else ++offPlane;
            }
        }
        expect(offPlane == 0 && onPlane > 20, "reconstruct: layer " + std::to_string(k) + " vertices on the plane and on their pixel");
        // The step rule: 3 source pixels of parallax from the farthest eye of the volume.
        double baseline = 0;
        for (const auto& [name, eye] : eyePointsP15(m.supportedEyeVolume)) baseline = std::max(baseline, portal::length(eye - l2.layout.referenceEye));
        const double maxStep = 3.0 / (cam.focalPx() * baseline);
        int across = 0;
        for (size_t t = 0; t < mesh.indices.size(); t += 3) {
            double lo = 1e9, hi = 0;
            for (int i = 0; i < 3; ++i) {
                const double z = -mesh.positions[3 * mesh.indices[t + i] + 2];
                lo = std::min(lo, z);
                hi = std::max(hi, z);
            }
            if (1 / lo - 1 / hi > maxStep * 1.0001) ++across;
        }
        expect(across == 0, "reconstruct: no triangle across a depth step (T41)");
    }
    expect(r.discontinuityTrianglesDropped > 0, "reconstruct: depth steps were found and not bridged");
    // Quality numbers agree with the masks (T44): fill and extrapolation over visible plate pixels.
    {
        double visible = 0, filled = 0, extrapolated = 0;
        for (int k = 0; k < 3; ++k) {
            const auto base = fs::path(o.outputDir) / ("layers/layer" + std::to_string(k));
            const cv::Mat plate = cv::imread(base.string() + "_plate.png", cv::IMREAD_UNCHANGED);
            std::vector<cv::Mat> ch;
            cv::split(plate, ch);
            const cv::Mat vis = ch[3] > 0;
            visible += cv::countNonZero(vis);
            filled += cv::countNonZero(cv::imread(base.string() + "_inpaint.png", cv::IMREAD_GRAYSCALE) & vis);
            extrapolated += cv::countNonZero(cv::imread(base.string() + "_outpaint.png", cv::IMREAD_GRAYSCALE) & vis);
        }
        expect(std::abs(m.qualityNumbers.at("inpainted_ratio") - filled / visible) < 1e-6 && std::abs(m.qualityNumbers.at("outpainted_ratio") - extrapolated / visible) < 1e-6,
               "reconstruct: quality ratios match the masks");
        expect(std::abs(m.qualityNumbers.at("coverage_ratio") - r.coverage.capturedRatio) < 1e-6, "reconstruct: coverage ratio from the plan");
    }
    // T_W_S puts the camera at the reference eye facing -Z_W (the anchor's normal reversed).
    expect(std::abs(m.tws[3] - l2.layout.referenceEye.x) < 1e-9 && std::abs(m.tws[7] - l2.layout.referenceEye.y) < 1e-9 &&
               std::abs(m.tws[11] - l2.layout.referenceEye.z) < 1e-9,
           "reconstruct: S origin at the reference eye");
    expect(std::abs(m.tws[10] - 1) < 1e-9 && std::abs(m.tws[0] - 1) < 1e-9, "reconstruct: S axes along W for the sample anchor");

    // T52 (geometry): a 360 x 180 photo with azimuth marks. The front view at azimuth +40 degrees
    // gets the D2 layers; the background is the panorama itself; T_W_S turns S so that the front
    // azimuth is straight ahead in W and right stays right.
    {
        const int EW = 2048, EH = 1024;
        cv::Mat equirect(EH, EW, CV_8UC3);
        for (int y = 0; y < EH; ++y)
            for (int x = 0; x < EW; ++x) {
                const double az = ((x + 0.5) / EW - 0.5) * 360, el = (0.5 - (y + 0.5) / EH) * 180;
                cv::Vec3b c(uint8_t(128 + 100 * std::sin(az * kPi / 180)), uint8_t(128 + 100 * std::cos(az * kPi / 180)), uint8_t(140 + el));
                if (std::abs(el) < 0.5) c = cv::Vec3b(255, 255, 255); // horizon
                equirect.at<cv::Vec3b>(y, x) = c;
            }
        cv::imwrite((work / "pano.png").string(), equirect);
        {
            ReconstructOptions p = o;
            p.imagePath = (work / "pano.png").string();
            p.outputDir = (work / "pack_360").string();
            p.packId = "synthetic_360";
            p.equirectangular = true;
            p.frontAzimuthDeg = 40;
            p.hfovDeg = 70;
            // Depth for the 960x540 front view: the synthetic scene seen through the turned camera.
            const SourceCamera view{960, 540, 70};
            const Scene front = renderScene(view, [&](double u, double v) { return view.directionOf(u, v); });
            cv::imwrite((work / "front_depth.tiff").string(), front.depth);
            p.depthInputPath = (work / "front_depth.tiff").string();
            const ReconstructReport pr = reconstructPack(p);
            const PackManifest pm = loadPackManifest(p.outputDir);
            expect(pr.quality.at("coverage_ratio") == 1.0, "360: the panorama covers every direction");
            expect(std::find(pr.approximations.begin(), pr.approximations.end(), "direction_background_without_parallax") != pr.approximations.end(),
                   "360: the sides have no parallax and say so");
            bool background = false;
            for (const auto& n : pm.nodes)
                if (n.geometry == "infinite_direction_background") background = true;
            expect(background, "360: direction background node");
            // S direction of azimuth +40 (front) maps to -Z_W; azimuth +130 to +X_W; the horizon stays level.
            auto toW = [&](double azDeg, double elDeg) {
                const double a = azDeg * kPi / 180, e = elDeg * kPi / 180;
                const Vec3 d{std::cos(e) * std::sin(a), std::sin(e), -std::cos(e) * std::cos(a)};
                return Vec3{pm.tws[0] * d.x + pm.tws[1] * d.y + pm.tws[2] * d.z, pm.tws[4] * d.x + pm.tws[5] * d.y + pm.tws[6] * d.z,
                            pm.tws[8] * d.x + pm.tws[9] * d.y + pm.tws[10] * d.z};
            };
            const Vec3 front0 = toW(40, 0), right = toW(130, 0), up = toW(0, 90);
            expect(std::abs(front0.z + 1) < 1e-9 && std::abs(right.x - 1) < 1e-9 && std::abs(up.y - 1) < 1e-9, "360: front, right and up in W");
            // Layer 2 (40 m) vertex at the view's centre lies 40 m along the front azimuth in S.
            const MeshData mesh = loadGlb((fs::path(p.outputDir) / "layers/layer2.glb").string());
            double best = 1e9;
            Vec3 centre{0, 0, 0};
            for (size_t v = 0; v < mesh.positions.size() / 3; ++v) {
                const Vec3 q{mesh.positions[3 * v], mesh.positions[3 * v + 1], mesh.positions[3 * v + 2]};
                const double az = azimuthDeg(q), el = elevationDeg(q);
                const double dist = std::hypot(az - 40, el);
                if (dist < best) {
                    best = dist;
                    centre = q;
                }
            }
            const double along = centre.x * std::sin(40 * kPi / 180) - centre.z * std::cos(40 * kPi / 180);
            expect(std::abs(along - 40) < 0.4, "360: the far layer stands 40 m out along the front azimuth");
        }
    }
}

// ---- M9: image checks, tiled depth, photo motion, levelling, cylindrical panoramas -------------

ImageCheck checkOf(const ImageInspection& r, const std::string& name) { // a copy: callers pass temporaries
    for (const auto& c : r.checks)
        if (c.name == name) return c;
    throw std::runtime_error("no image check " + name);
}

cv::Mat rotated(const cv::Mat& m, double degrees) { // rising to the right by +degrees
    cv::Mat out;
    cv::warpAffine(m, out, cv::getRotationMatrix2D({m.cols / 2.f, m.rows / 2.f}, degrees, 1.1), m.size(), cv::INTER_LINEAR, cv::BORDER_REFLECT);
    return out;
}

// T40 (image): known defects are found, the normal image is not rejected.
void imageChecks() {
    const cv::Mat good = landscape();
    const ImageInspection g = inspectImage(good, "perspective", 65);
    for (const char* name : {"resolution", "horizon_tilt", "sharpness_far", "sharpness_near", "exposure_clipping"})
        expect(checkOf(g, name).state == "pass", std::string("T40 the normal landscape passes ") + name + " (" + std::to_string(checkOf(g, name).value) + ")");
    for (const char* name : {"panorama_seam", "near_people", "text"}) expect(checkOf(g, name).state == "not_run", std::string("T40 not run: ") + name);
    expect(g.pass() && std::abs(checkOf(g, "horizon_tilt").value) < 0.1, "T40 the normal landscape passes, level");
    // Tilt: measured to 0.15 degrees; 0.3 passes, beyond 0.5 fails.
    for (double a : {0.3, 0.8, -1.5, 3.0}) {
        const ImageCheck c = checkOf(inspectImage(rotated(good, a), "perspective", 65), "horizon_tilt");
        expect(std::abs(c.value - a) < 0.15 && (c.state == "pass") == (std::abs(a) <= 0.5),
               "T40 horizon tilt " + std::to_string(a) + " measured " + std::to_string(c.value) + " (" + c.state + ")");
    }
    {
        // Converging lines (a road, roofs in perspective) and no level line: no horizon is read, so
        // nothing is levelled.
        cv::Mat street(1080, 1920, CV_8UC3, cv::Scalar(150, 150, 150));
        for (double a : {-12.0, -8.0, -5.0, -2.0, 3.0, 6.0, 9.0, 13.0}) {
            const double t = std::tan(a * kPi / 180);
            cv::line(street, {0, int(540 + 960 * t)}, {1919, int(540 - 960 * t)}, cv::Scalar(40, 40, 40), 3);
        }
        const ImageCheck c = checkOf(inspectImage(street, "perspective", 65), "horizon_tilt");
        expect(c.state == "not_run", "T40 lines in perspective give no horizon (" + c.state + " " + std::to_string(c.value) + ")");
    }
    {
        cv::Mat blurred;
        cv::GaussianBlur(good, blurred, {0, 0}, 4);
        const ImageInspection b = inspectImage(blurred, "perspective", 65);
        expect(checkOf(b, "sharpness_far").state == "fail" && checkOf(b, "sharpness_near").state == "fail", "T40 a blurred image fails both sharpness checks");
        expect(checkOf(b, "resolution").state == "pass" && checkOf(b, "exposure_clipping").state == "pass", "T40 blur does not touch the other checks");
    }
    {
        cv::Mat low;
        cv::resize(good, low, {1280, 720}, 0, 0, cv::INTER_AREA);
        const ImageCheck c = checkOf(inspectImage(low, "perspective", 65), "resolution");
        expect(c.state == "fail" && std::abs(c.value - 1280 / 65.0) < 1e-9, "T40 1280 px over 65 degrees is too few pixels per degree");
        expect(checkOf(inspectImage(good, "cylindrical", 120), "resolution").state == "fail", "T40 the same pixels over a 120 degree panorama are too few");
    }
    {
        cv::Mat blown = good.clone();
        blown.rowRange(0, 330).setTo(cv::Scalar(255, 255, 255));
        expect(checkOf(inspectImage(blown, "perspective", 65), "exposure_clipping").state == "fail", "T40 a blown-out sky fails the exposure check");
    }
    // 360 left/right edges: a seamless panorama passes; a brightness step or a vertical misalignment
    // at 0/360 degrees fails.
    {
        const cv::Mat pano = seamlessPanorama(4096, 2048);
        const ImageInspection p = inspectImage(pano, "equirectangular", 360);
        expect(checkOf(p, "panorama_seam").state == "pass", "T40 a seamless panorama passes the seam check (" + std::to_string(checkOf(p, "panorama_seam").value) + ")");
        expect(checkOf(p, "horizon_tilt").state == "not_run" && checkOf(p, "near_people").state == "not_run", "T40 360: tilt and people checks are for the front view");
        cv::Mat stepped = pano.clone(), shifted = pano.clone();
        for (int x = 0; x < pano.cols; ++x) stepped.col(x) = pano.col(x) * (0.5 + 0.5 * x / pano.cols);
        pano.rowRange(0, pano.rows - 24).colRange(0, pano.cols / 2).copyTo(shifted.rowRange(24, pano.rows).colRange(0, pano.cols / 2));
        for (const auto& [what, broken] : {std::pair<std::string, cv::Mat>{"brightness step", stepped}, {"misalignment", shifted}}) {
            const ImageCheck c = checkOf(inspectImage(broken, "equirectangular", 360), "panorama_seam");
            expect(c.state == "fail", "T40 360 seam with a " + what + " fails (" + std::to_string(c.value) + ")");
        }
    }
    bool threw = false;
    try {
        inspectImage(good, "fisheye", 65);
    } catch (const std::invalid_argument&) {
        threw = true;
    }
    expect(threw, "T40 an unknown projection is refused");
    // People: the segmentation model's person class (only with the model; the images here are synthetic).
    const std::string model = root + "/local/models/ade20k_mobilenetv2dilated_c1.onnx";
    if (fs::exists(model)) {
        SegmentationModel m(model);
        const ImageInspection s = inspectImage(good, "perspective", 65, &m);
        expect(checkOf(s, "near_people").state == "pass", "T40 no person in the synthetic landscape");
        const std::vector<cv::Mat> p = m.classProbabilities(good);
        cv::Mat sum = cv::Mat::zeros(p[0].size(), CV_32F);
        for (const auto& c : p) sum += c;
        double lo = 0, hi = 0;
        cv::minMaxLoc(sum, &lo, &hi);
        expect(p.size() == 150 && lo > 0.999 && hi < 1.001, "segmentation: 150 class probabilities summing to 1");
        const ElementMaps e = m.segment(good);
        const double skyTop = cv::mean(e.probability[size_t(SceneElement::sky)].rowRange(0, 200))[0];
        std::cout << "segmentation model: run (sky probability in the top rows " << skyTop << ")\n";
    } else std::cout << "segmentation model: not_run (local/models/ade20k_mobilenetv2dilated_c1.onnx absent)\n";
}

// T41 (image): tiles estimated with their own scale and shift come back to one scale.
void tiledDepth() {
    const int W = 1800, H = 600;
    cv::Mat img(H, W, CV_8UC3), truth(H, W, CV_32F);
    for (int y = 0; y < H; ++y)
        for (int x = 0; x < W; ++x) {
            const double t = 120 + 60 * std::sin(x / 150.0) + 40.0 * y / H + 20 * std::cos(y / 40.0 + x / 90.0);
            truth.at<float>(y, x) = float(std::lround(t));
            img.at<cv::Vec3b>(y, x) = cv::Vec3b(uint8_t(std::lround(t)), 0, 0);
        }
    const double scales[] = {1, 2.5, 0.7, 1.8, 1.2, 3}, shifts[] = {0, 30, -10, 5, 50, -20};
    auto run = [&](bool inconsistent, double& disagreement, int& tiles, int& calls) {
        calls = 0;
        return tiledInverseDepth(
            [&](const cv::Mat& tile) {
                cv::Mat b;
                cv::extractChannel(tile, b, 0);
                b.convertTo(b, CV_32F);
                const int i = calls++;
                if (inconsistent && i == 2) cv::flip(cv::Mat(b), b, 1); // a tile whose depth no scale and shift can reconcile
                return cv::Mat(b * scales[i % 6] + shifts[i % 6]);
            },
            img, disagreement, tiles);
    };
    double disagreement = 0;
    int tiles = 0, calls = 0;
    const cv::Mat merged = run(false, disagreement, tiles, calls);
    expect(tiles == 5 && calls == 5, "T41 a 3:1 view is estimated in 5 square tiles");
    // The merge is one affine function of the truth (tile 0's scale): fit and look at the residual.
    double sxx = 0, sx = 0, sxy = 0, sy = 0, n = 0;
    for (int y = 0; y < H; y += 3)
        for (int x = 0; x < W; x += 3) {
            const double a = truth.at<float>(y, x), b = merged.at<float>(y, x);
            sxx += a * a, sx += a, sxy += a * b, sy += b, n += 1;
        }
    const double k = (n * sxy - sx * sy) / (n * sxx - sx * sx), c = (sy - k * sx) / n;
    double worst = 0;
    for (int y = 0; y < H; ++y)
        for (int x = 0; x < W; ++x) worst = std::max(worst, std::abs(merged.at<float>(y, x) - (k * truth.at<float>(y, x) + c)));
    expect(std::abs(k - 1) < 1e-3 && std::abs(c) < 0.1 && worst < 0.05, "T41 the tiles come to one scale and shift (largest residual " + std::to_string(worst) + ")");
    expect(disagreement < 1e-3, "T41 consistent tiles: no disagreement in the overlaps (" + std::to_string(disagreement) + ")");
    run(true, disagreement, tiles, calls);
    expect(disagreement > 0.1, "T41 a tile that disagrees is measured (" + std::to_string(disagreement) + ")");
    run(false, disagreement, tiles, calls); // narrow views are one tile
    tiledInverseDepth([&](const cv::Mat& m) { ++calls; return cv::Mat(m.size(), CV_32F, cv::Scalar(1)); }, img.colRange(0, 800).clone(), disagreement, tiles);
    expect(tiles == 1 && disagreement == 0, "T41 a view up to 1.4:1 is one tile");
}

std::string provenanceFor(const std::string& image) {
    return R"({"schema_version":1,"sources":[{"origin":"own_recording","author":"test","rights_confirmed":true,)"
           R"("rights_confirmed_on":"2026-10-20","license":"own","sha256":")" + sha256File(image) + R"("}]})";
}

void expectContentOk(const PackManifest& m, const std::string& screens, const std::string& what) {
    const Screens s = loadScreens(screens);
    const PackCheck c = checkPackContent(m, &s);
    std::string first;
    for (const auto& i : c.issues)
        if (i.severity == "error" && first.empty()) first = i.where + ": " + i.message;
    expect(c.ok(), what + ": the pack passes the content check (" + first + ")");
}

// A photo with an element map: motion.json, masks, the wider fill behind moving regions (T42),
// GLB layers and manifest v3; --no-motion and levelling.
void photoMotion() {
    const std::string screens = root + "/config/sample/madoverse/screens-l2.json";
    const SourceCamera cam{960, 540, 65};
    const Scene scene = renderScene(cam, [&](double u, double v) { return cam.directionOf(u, v); });
    // Elements (value = SceneElement + 1): sky, sea on the hills (layer 1), trees on the near block (layer 0).
    cv::Mat elements(scene.label.size(), CV_8U, cv::Scalar(0));
    elements.setTo(int(SceneElement::sky) + 1, scene.label == 3);
    elements.setTo(int(SceneElement::sea) + 1, scene.label == 1);
    elements.setTo(int(SceneElement::trees) + 1, scene.label == 0);
    const fs::path sounds = work / "sounds";
    writeSynthesizedLibrary(sounds.string());
    cv::imwrite((work / "elements.png").string(), elements);
    ReconstructOptions o;
    o.imagePath = (work / "scene.png").string();
    o.depthInputPath = (work / "scene_depth.tiff").string();
    o.outputDir = (work / "pack_motion").string();
    o.packId = "synthetic_motion";
    o.screensPath = screens;
    o.hfovDeg = 65;
    o.hfovSource = "specified";
    o.layers = 3;
    o.workWidth = 960;
    o.elementMapPath = (work / "elements.png").string();
    o.soundLibraryPath = sounds.string();
    o.provenanceJson = provenanceFor(o.imagePath);
    const ReconstructReport r = reconstructPack(o);
    const PackManifest m = loadPackManifest(o.outputDir);
    expect(m.schemaVersion == 3 && m.representation == "layered_scene_image" && m.motionFile == "motion.json" && m.soundFile == "sound.json",
           "photo: manifest v3, layered_scene_image, motion.json and sound.json");
    for (const auto& n : m.nodes)
        if (n.geometry == "mesh") expect(n.mesh.size() > 4 && n.mesh.substr(n.mesh.size() - 4) == ".glb" && n.assetId == "plate" + n.id.substr(5), "photo: layers are GLB meshes on their plates");
    expectContentOk(m, screens, "photo with motion");
    const MotionSpec spec = loadMotion((fs::path(o.outputDir) / "motion.json").string());
    std::vector<std::string> ids;
    for (const auto& e : spec.effects) ids.push_back(e.id + ":" + toString(e.type) + ":" + e.node + ":" + e.mask);
    const std::vector<std::string> expected{"clouds:sky_drift:background:media/background_sky.png", "shade2:cloud_shadow:layer2:layers/layer2_land.png",
                                            "sea1:water_ripple:layer1:layers/layer1_sea.png", "trees0:foliage_sway:layer0:layers/layer0_trees.png", "birds:particles::"};
    expect(ids == expected && r.motionEffects == std::vector<std::string>({"clouds", "shade2", "sea1", "trees0", "birds"}),
           "photo: sky drift, cloud shadows on the far land, the sea on the hills, trees swaying, birds by the sea");
    for (const auto& e : spec.effects) expect(e.enabled, "photo: confident elements are on");
    expect(spec.find("sea1")->amplitudePx == 2.5 && spec.find("birds")->kind == "birds", "photo: the sea moves more than a lake would");
    // Sound (SPEC 5.9, 6.8): the sea and the leaves as beds, waves from the sea, gulls with the birds.
    {
        const SoundSpec sound = loadSound((fs::path(o.outputDir) / "sound.json").string());
        std::set<std::string> beds, points;
        for (const auto& b : sound.beds) beds.insert(b.id + ":" + b.assetId + (b.enabled ? "" : ":off"));
        for (const auto& p : sound.points) points.insert(p.id + ":" + p.assetIds.front() + ":" + p.linkEffect + (p.enabled ? "" : ":off"));
        expect(beds == std::set<std::string>({"sea_bed:sea_waves", "leaves_bed:leaves"}), "photo: sea and leaves beds");
        expect(points == std::set<std::string>({"waves:wave_crash_1:", "bird_calls:gull_1:birds"}), "photo: waves and gull calls (linked to the birds)");
        const SoundPoint* waves = nullptr;
        for (const auto& p : sound.points)
            if (p.id == "waves") waves = &p;
        expect(waves && waves->azimuthDeg && std::abs(*waves->azimuthDeg) < 20 && waves->distanceM && std::abs(*waves->distanceM - 12) < 0.5,
               "photo: the waves come from the sea's direction and distance");
        expect(r.sounds.size() == 7 && std::all_of(r.sounds.begin(), r.sounds.end(), [](const SoundLibraryEntry& e) { return e.license == "CC0-1.0"; }),
               "photo: the library sounds and their licence are reported for the provenance");
        std::map<std::string, const ListedItem*> items;
        for (const auto& i : r.sceneItems) items[i.id] = &i;
        expect(items.size() == 4 && items.at("sky")->motion == std::vector<std::string>({"clouds", "shade2"}) && items.at("sea")->motion == std::vector<std::string>({"sea1"}) &&
                   items.at("trees")->motion == std::vector<std::string>({"trees0"}) && items.at("birds")->kind == "derived" &&
                   items.at("sea")->sound == std::vector<std::string>({"sea_bed", "waves"}) && items.at("birds")->sound == std::vector<std::string>({"bird_calls"}),
               "photo: the confirmation list ties every motion and sound to its element");
        expect(std::abs(items.at("sea")->summary.distanceM - 12) < 0.5 && std::abs(items.at("trees")->summary.distanceM - 4) < 0.1 && items.at("sky")->summary.distanceM == 1000,
               "photo: element distances from the depth");
    }
    expect(std::abs(r.elements.at("sky_area_ratio") - cv::countNonZero(scene.label == 3) / double(scene.label.total())) < 0.01, "photo: the sky's area from the map");
    // Masks in plate pixels: water only where the hills are, sway 0 at the plants' foot to 1 at their top.
    const fs::path dir = o.outputDir;
    const cv::Mat outpaint = cv::imread((dir / "layers/layer1_outpaint.png").string(), cv::IMREAD_GRAYSCALE);
    const cv::Rect frame = cv::boundingRect(outpaint == 0);
    const cv::Mat water = cv::imread((dir / "layers/layer1_sea.png").string(), cv::IMREAD_GRAYSCALE)(frame);
    cv::Mat hills, others;
    cv::erode(scene.label == 1, hills, cv::getStructuringElement(cv::MORPH_ELLIPSE, {7, 7}));
    cv::erode(scene.label != 1, others, cv::getStructuringElement(cv::MORPH_ELLIPSE, {7, 7}));
    expect(cv::countNonZero(hills & (water < 250)) == 0 && cv::countNonZero(others & (water > 5)) == 0, "photo: the water mask is the hills");
    const cv::Mat outpaint0 = cv::imread((dir / "layers/layer0_outpaint.png").string(), cv::IMREAD_GRAYSCALE);
    const cv::Mat sway = cv::imread((dir / "layers/layer0_trees.png").string(), cv::IMREAD_GRAYSCALE)(cv::boundingRect(outpaint0 == 0));
    const cv::Rect plants = cv::boundingRect(scene.label == 0);
    const int cx = plants.x + plants.width / 2;
    expect(sway.at<uint8_t>(plants.y + 2, cx) > 200 && sway.at<uint8_t>(plants.y + plants.height - 1, cx) < 10 &&
               sway.at<uint8_t>(plants.y + plants.height / 2, cx) > 40 && sway.at<uint8_t>(plants.y + plants.height / 2, cx) < 90,
           "photo: the sway weight rises from the plants' foot (0) to their top (1), squared");
    // T42: under the swaying plants layer 1 is filled 4 px past them (the 3 px amplitude and one
    // more); without motion the fill stops nearer.
    {
        cv::Mat outside, dist;
        outside = scene.label != 0;
        cv::distanceTransform(outside, dist, cv::DIST_L2, 5);
        const cv::Mat ring = (dist > 0.5) & (dist <= 4.0) & (scene.label <= 1);
        const cv::Mat moving = cv::imread((dir / "layers/layer1_inpaint.png").string(), cv::IMREAD_GRAYSCALE)(frame);
        const cv::Mat still = cv::imread((work / "pack_photo/layers/layer1_inpaint.png").string(), cv::IMREAD_GRAYSCALE)(frame);
        const cv::Mat outer = ring & (dist > 3.7);
        const int ringPx = cv::countNonZero(ring), movingPx = cv::countNonZero(ring & (moving > 0));
        const int outerPx = cv::countNonZero(outer), stillPx = cv::countNonZero(outer & (still > 0));
        expect(ringPx > 100 && movingPx == ringPx, "T42 the fill behind swaying plants reaches 4 px past them (" + std::to_string(movingPx) + "/" + std::to_string(ringPx) + ")");
        expect(outerPx > 50 && stillPx < outerPx / 2, "T42 without motion the fill stops nearer (" + std::to_string(stillPx) + "/" + std::to_string(outerPx) + " at 3.7-4 px)");
    }
    // The direction background's sky mask: sky straight ahead at +10 degrees, hills at -5.
    {
        const cv::Mat sky = cv::imread((dir / "media/background_sky.png").string(), cv::IMREAD_GRAYSCALE);
        auto at = [&](double latDeg) { return sky.at<uint8_t>(int((0.5 - latDeg / 180) * sky.rows), sky.cols / 2); };
        expect(sky.size() == cv::Size(2048, 1024) && at(10) > 200 && at(-5) < 50, "photo: the background sky mask");
    }
    // Every effect evaluates at a late time (the shader sees wrapped, finite values).
    {
        const MotionFrame f = evaluateMotion(spec, int64_t(5e14), {0, 0, 0}, "background");
        expect(f.nodeEffects.size() == 3 && f.background.active && f.particles.size() == size_t(spec.find("birds")->count),
               "photo: shadow, sea and sway on their nodes, sky drift on the background, the birds");
    }
    // T57: an element seen with low confidence is listed but Off, with everything it brings.
    {
        cv::Mat sure(scene.label.size(), CV_8U, cv::Scalar(255));
        sure.setTo(140, scene.label == 1); // 0.55: seen (above 0.5) but not sure (below 0.6)
        cv::imwrite((work / "sure.png").string(), sure);
        ReconstructOptions unsure = o;
        unsure.outputDir = (work / "pack_unsure").string();
        unsure.elementConfidencePath = (work / "sure.png").string();
        const ReconstructReport ur = reconstructPack(unsure);
        const MotionSpec um = loadMotion((fs::path(unsure.outputDir) / "motion.json").string());
        const SoundSpec us = loadSound((fs::path(unsure.outputDir) / "sound.json").string());
        expect(um.find("sea1") && um.find("birds") && um.find("trees0") && um.find("clouds"), "T57 the unsure sea keeps its effects (Off)");
        expect(!um.find("sea1")->enabled && !um.find("birds")->enabled && um.find("trees0")->enabled && um.find("clouds")->enabled,
               "T57 the unsure sea is Off, and the birds it implied; the trees stay on");
        for (const auto& b : us.beds) expect(b.enabled == (b.id != "sea_bed"), "T57 the sea's bed is Off");
        for (const auto& p : us.points) expect(!p.enabled, "T57 the waves and the gulls are Off");
        bool listed = false;
        for (const auto& i : ur.sceneItems) listed = listed || (i.id == "sea" && !i.enabled && i.summary.confidence < 0.6);
        expect(listed, "T57 the sea is listed (to switch on)");
        expectContentOk(loadPackManifest(unsure.outputDir), screens, "unsure photo");
    }
    // --no-motion: no motion.json, the layers and manifest of a still photo.
    {
        ReconstructOptions still = o;
        still.outputDir = (work / "pack_nomotion").string();
        still.motion = false;
        const ReconstructReport sr = reconstructPack(still);
        const PackManifest sm = loadPackManifest(still.outputDir);
        expect(sr.motionEffects.empty() && sm.motionFile.empty() && !fs::exists(fs::path(still.outputDir) / "motion.json"), "photo --no-motion: no motion");
        expectContentOk(sm, screens, "photo without motion");
    }
    // Levelling (SPEC 5.4): a horizon rising 1.5 degrees is measured, the photo levelled, re-checked.
    {
        const cv::Mat tilted = rotated(landscape(), 1.5);
        const ImageCheck before = checkOf(inspectImage(tilted, "perspective", 65), "horizon_tilt");
        expect(before.state == "fail", "levelling: the tilted landscape fails the horizon check");
        cv::imwrite((work / "tilted.png").string(), tilted);
        cv::Mat depth(1080, 1920, CV_32F);
        depth.rowRange(0, 540).setTo(40);
        depth.rowRange(540, 1080).setTo(8);
        cv::imwrite((work / "tilted_depth.tiff").string(), depth);
        ReconstructOptions l = o;
        l.imagePath = (work / "tilted.png").string();
        l.depthInputPath = (work / "tilted_depth.tiff").string();
        l.elementMapPath.clear();
        l.outputDir = (work / "pack_levelled").string();
        l.packId = "levelled";
        l.layers = 2;
        l.rollDeg = before.value;
        l.provenanceJson = provenanceFor(l.imagePath);
        l.debugDir = (work / "levelled_debug").string();
        const ReconstructReport lr = reconstructPack(l);
        const cv::Mat levelled = cv::imread((work / "levelled_debug/source_levelled.png").string());
        double k = 0;
        expect(cv::norm(levelPhoto(tilted, before.value, cv::INTER_LINEAR, k), levelled, cv::NORM_INF) == 0 && k < 1 && k > 0.95,
               "levelling: the pack is made from the levelled photo");
        const ImageCheck after = checkOf(inspectImage(levelled, "perspective", 65), "horizon_tilt");
        expect(after.state == "pass" && std::abs(after.value) < 0.15, "levelling: the levelled photo is level (" + std::to_string(after.value) + ")");
        expect(std::abs(lr.quality.at("roll_corrected_deg") - before.value) < 1e-9 &&
                   std::find(lr.approximations.begin(), lr.approximations.end(), "levelled_horizon") != lr.approximations.end(),
               "levelling: the quality records the correction");
        expectContentOk(loadPackManifest(l.outputDir), screens, "levelled photo");
        {
            ReconstructOptions plain = l;
            plain.debugDir.clear();
            plain.outputDir = (work / "pack_levelled_plain").string();
            reconstructPack(plain);
            expect(!fs::exists(fs::path(plain.outputDir) / ".levelled_source.png"), "levelling: the levelled intermediate does not stay in the pack");
        }
        bool threw = false;
        try {
            ReconstructOptions bad = l;
            bad.outputDir = (work / "pack_bad_roll").string();
            bad.rollDeg = 12;
            reconstructPack(bad);
        } catch (const std::invalid_argument&) {
            threw = true;
        }
        expect(threw, "levelling: more than 10 degrees is refused");
    }
}

// T52 (panorama): a cylindrical panorama of 180 x 60 degrees with azimuth and elevation marks comes
// out as a 360x180 background with the marks at their angles, right staying right.
void cylindricalPanorama() {
    const std::string screens = root + "/config/sample/madoverse/screens-l2.json";
    const int CW = 2160, CH = 900; // 12 px/deg across 180 degrees; rows by the tangent of the elevation
    const double hfov = 180, vfov = 60, fy = (CH / 2.0) / std::tan(30 * kPi / 180);
    cv::Mat cyl(CH, CW, CV_8UC3);
    auto colOf = [&](double azDeg) { return int(std::lround(CW / 2.0 + azDeg / hfov * CW)); };
    auto rowOf = [&](double elDeg) { return int(std::lround(CH / 2.0 - std::tan(elDeg * kPi / 180) * fy)); };
    for (int y = 0; y < CH; ++y)
        for (int x = 0; x < CW; ++x) cyl.at<cv::Vec3b>(y, x) = y < CH / 2 ? cv::Vec3b(200, 170, 140) : cv::Vec3b(70, 110, 90);
    cv::rectangle(cyl, {colOf(-2), rowOf(25)}, {colOf(2), rowOf(5)}, cv::Scalar(0, 0, 255), cv::FILLED);   // red at 0
    cv::rectangle(cyl, {colOf(43), rowOf(25)}, {colOf(47), rowOf(5)}, cv::Scalar(255, 0, 0), cv::FILLED);  // blue at +45 (right)
    cv::rectangle(cyl, {colOf(-60), rowOf(21)}, {colOf(-50), rowOf(19)}, cv::Scalar(0, 255, 0), cv::FILLED); // green at -55, +20
    cv::imwrite((work / "cylinder.png").string(), cyl);
    const SourceCamera view{960, 540, 100};
    const Scene front = renderScene(view, [&](double u, double v) { return view.directionOf(u, v); });
    cv::imwrite((work / "cylinder_depth.tiff").string(), front.depth);
    ReconstructOptions o;
    o.imagePath = (work / "cylinder.png").string();
    o.depthInputPath = (work / "cylinder_depth.tiff").string();
    o.outputDir = (work / "pack_cylinder").string();
    o.packId = "synthetic_cylinder";
    o.screensPath = screens;
    o.hfovDeg = hfov;
    o.vfovDeg = vfov;
    o.cylindrical = true;
    o.hfovSource = "specified";
    o.layers = 3;
    o.workWidth = 960;
    o.provenanceJson = provenanceFor(o.imagePath);
    const ReconstructReport r = reconstructPack(o);
    expect(std::abs(r.quality.at("panorama_captured_ratio") - 1.0 / 6) < 0.01, "T52 a 180 x 60 degree panorama covers a sixth of the sphere");
    expect(std::find(r.approximations.begin(), r.approximations.end(), "extrapolated_directions") != r.approximations.end(), "T52 the rest is extrapolated and says so");
    const PackManifest m = loadPackManifest(o.outputDir);
    expectContentOk(m, screens, "cylindrical panorama");
    const PackAsset* bg = m.asset("background");
    expect(bg && bg->projection == "equirectangular_360x180", "T52 the background is a 360x180 panorama");
    const cv::Mat pano = cv::imread((fs::path(o.outputDir) / bg->path).string());
    expect(pano.cols == 2 * pano.rows, "T52 2:1");
    auto at = [&](double azDeg, double elDeg) {
        return pano.at<cv::Vec3b>(int((0.5 - elDeg / 180) * pano.rows), int((azDeg / 360 + 0.5) * pano.cols));
    };
    auto near = [](cv::Vec3b a, cv::Vec3b b) { return std::abs(a[0] - b[0]) + std::abs(a[1] - b[1]) + std::abs(a[2] - b[2]) < 60; };
    expect(near(at(0, 15), {0, 0, 255}) && near(at(45, 15), {255, 0, 0}) && near(at(-55, 20), {0, 255, 0}), "T52 the marks at their azimuth and elevation, right staying right");
    expect(near(at(0, -15), {70, 110, 90}) && near(at(-90, 10), {200, 170, 140}), "T52 sky above and ground below the horizon");
    bool background = false;
    for (const auto& n : m.nodes) background = background || n.geometry == "infinite_direction_background";
    expect(background, "T52 a direction background node");
}

} // namespace

#ifdef __APPLE__
// A HEIC of w x h stored pixels: the left half red, the right half blue, a white band along the top; with an
// orientation and, when focal35 > 0, an EXIF 35 mm focal length.
void writeHeic(const fs::path& path, int w, int h, int orientation, int focal35) {
    CGColorSpaceRef srgb = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
    CGContextRef ctx = CGBitmapContextCreate(nullptr, size_t(w), size_t(h), 8, size_t(w) * 4, srgb, kCGImageAlphaNoneSkipLast);
    CGContextSetRGBFillColor(ctx, 0.9, 0.1, 0.1, 1);
    CGContextFillRect(ctx, CGRectMake(0, 0, w / 2, h));
    CGContextSetRGBFillColor(ctx, 0.1, 0.1, 0.9, 1);
    CGContextFillRect(ctx, CGRectMake(w / 2, 0, w - w / 2, h));
    CGContextSetRGBFillColor(ctx, 1, 1, 1, 1);
    CGContextFillRect(ctx, CGRectMake(0, h - h / 8, w, h / 8)); // Core Graphics' y is up: the top rows
    CGImageRef image = CGBitmapContextCreateImage(ctx);
    const std::string p = path.string();
    CFURLRef url = CFURLCreateFromFileSystemRepresentation(nullptr, reinterpret_cast<const UInt8*>(p.c_str()), CFIndex(p.size()), false);
    CGImageDestinationRef dest = CGImageDestinationCreateWithURL(url, CFSTR("public.heic"), 1, nullptr);
    CFMutableDictionaryRef props = CFDictionaryCreateMutable(nullptr, 0, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
    CFNumberRef o = CFNumberCreate(nullptr, kCFNumberIntType, &orientation);
    CFDictionarySetValue(props, kCGImagePropertyOrientation, o);
    CFMutableDictionaryRef exif = CFDictionaryCreateMutable(nullptr, 0, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
    CFNumberRef f = CFNumberCreate(nullptr, kCFNumberIntType, &focal35);
    if (focal35 > 0) {
        CFDictionarySetValue(exif, kCGImagePropertyExifFocalLenIn35mmFilm, f);
        CFDictionarySetValue(props, kCGImagePropertyExifDictionary, exif);
    }
    CGImageDestinationAddImage(dest, image, props);
    const bool ok = CGImageDestinationFinalize(dest);
    for (CFTypeRef r : {CFTypeRef(f), CFTypeRef(exif), CFTypeRef(o), CFTypeRef(props), CFTypeRef(dest), CFTypeRef(url), CFTypeRef(image), CFTypeRef(ctx), CFTypeRef(srgb)})
        if (r) CFRelease(r);
    if (!ok) throw std::runtime_error("cannot write the HEIC fixture");
}
#endif

// HEIC photos (2026-10-27): an iPhone's photos as the import's sources.
void heicPhotos() {
    const double long26 = 2 * std::atan(18.0 / 26) * 180 / M_PI;               // 69.39 degrees across the long side
    const double short26 = 2 * std::atan(18.0 / 26 * 300.0 / 400) * 180 / M_PI; // 54.88 across the short side
    expect(isImagePath("IMG_0001.HEIC") && isImagePath("x.heif") && isHeifPath("a.HeIc") && !isHeifPath("a.jpg"), "heic: a photo extension");
#ifdef __APPLE__
    expect(heifReadable(), "heic: readable on macOS");
    writeHeic(work / "turned.heic", 400, 300, 6, 26);
    writeHeic(work / "level.heic", 400, 300, 1, 26);
    writeHeic(work / "plain.heic", 400, 300, 1, 0);
    const SourceSurvey turned = surveySource((work / "turned.heic").string());
    expect(turned.problems.empty() && turned.kind == "image", "heic: surveyed as a photo");
    expect(turned.width == 300 && turned.height == 400, "heic: upright (orientation 6 turns 400 x 300 into 300 x 400)");
    expect(turned.focal35mm && std::abs(*turned.focal35mm - 26) < 1e-9, "heic: the 35 mm focal length through the system");
    expect(turned.hfovFromMetadata && std::abs(*turned.hfovFromMetadata - short26) < 1e-6, "heic: a portrait photo's view across its short side");
    const SourceSurvey level = surveySource((work / "level.heic").string());
    expect(level.width == 400 && level.height == 300 && level.hfovFromMetadata && std::abs(*level.hfovFromMetadata - long26) < 1e-6,
           "heic: a landscape photo's view across its long side");
    expect(!surveySource((work / "plain.heic").string()).hfovFromMetadata, "heic: no focal length, no view from metadata");
    // Upright: the stored top band is now on the right, the stored left half (red) at the top.
    const cv::Mat bgr = readImageFile((work / "turned.heic").string(), cv::IMREAD_COLOR);
    expect(bgr.cols == 300 && bgr.rows == 400, "heic: decoded upright");
    const cv::Vec3b top = bgr.at<cv::Vec3b>(60, 100), bottom = bgr.at<cv::Vec3b>(340, 100), right = bgr.at<cv::Vec3b>(200, 296);
    expect(top[2] > 180 && top[0] < 80, "heic: red at the top");
    expect(bottom[0] > 180 && bottom[2] < 80, "heic: blue at the bottom");
    expect(right[0] > 230 && right[1] > 230 && right[2] > 230, "heic: the white band on the right");
    expect(readImageFile((work / "turned.heic").string(), cv::IMREAD_GRAYSCALE).channels() == 1, "heic: read grey");
    // As it is, far away: the pack's photo is a JPEG, upright.
    FlatPhotoOptions o;
    o.imagePath = (work / "turned.heic").string();
    o.outputDir = (work / "heic_pack").string();
    o.packId = "heic_pack";
    o.screensPath = "config/sample/madoverse/screens-one.json";
    o.hfovDeg = short26;
    o.hfovSource = "metadata";
    writeFlatPhotoPack(o);
    const cv::Mat written = cv::imread((work / "heic_pack/media/photo.jpg").string(), cv::IMREAD_COLOR);
    expect(written.cols == 300 && written.rows == 400, "heic: the flat photo's JPEG upright");
    expect(loadPackManifest((work / "heic_pack").string()).representation == "planar_image", "heic: a planar_image pack");
#else
    std::ofstream(work / "x.heic") << "not decoded here";
    std::string why;
    expect(readImageFile((work / "x.heic").string(), cv::IMREAD_COLOR, &why).empty() && why.find("macOS") != std::string::npos,
           "heic: refused with the reason off macOS");
    const SourceSurvey s = surveySource((work / "x.heic").string());
    expect(!s.problems.empty() && s.problems[0].find("macOS") != std::string::npos, "heic: the survey says why");
#endif
}

int main() {
    av_log_set_level(AV_LOG_FATAL); // the unreadable-file case would print decoder errors
    work = fs::temp_directory_path() / ("madoverse-import-test-" + std::to_string(::getpid()));
    try {
        fs::create_directories(work);
        motion();
        normalisation();
        coverage();
        reconstruction();
        imageChecks();
        tiledDepth();
        photoMotion();
        cylindricalPanorama();
        heicPhotos();
        if (!std::getenv("MADOVERSE_KEEP_TEST_WORK")) fs::remove_all(work);
        else std::cerr << "work directory kept: " << work << "\n";
    } catch (const std::exception& e) {
        std::cerr << "FAIL after " << checks << " checks: " << e.what() << "\n";
        std::cerr << "(work directory kept: " << work << ")\n";
        return 1;
    }
    std::cout << "madoverse import: " << checks << " checks passed (motion/cuts/segments/loops, normalisation, coverage vs rays, reconstruction, 360, image checks, tiled depth, photo motion, levelling, cylindrical, HEIC)\n";
    return 0;
}
