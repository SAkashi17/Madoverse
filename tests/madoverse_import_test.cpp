// Import path checks without a GPU or the depth model (SPEC 5.0, 5.4-5.6; T40, T41 mesh part,
// T42, T43, T52 geometry part, I3): synthetic clips with known pan, zoom, shake, scene cuts,
// static segments and loop periods; normalisation (constant rate, key frames, colour tags, seam
// crossfade, audio length and seam, rotation, stabilisation); the coverage plan against an
// independent brute-force ray computation for 1-4 surfaces and several eye volumes; reconstruction
// of a synthetic scene with known depth (layer depths and boundaries, fill and extrapolation
// masks, quality numbers, meshes in S, no triangles across depth steps) and of a 360x180 source.
#include "madoverse/import.hpp"
#include "madoverse/audio.hpp"
#include "madoverse/pack.hpp"
#include "madoverse/video.hpp"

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

#include <cmath>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <limits>
#include <random>
#include <sstream>
#include <stdexcept>
#include <string>

#include <unistd.h>

using namespace madoverse;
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

// ---- synthetic clips ---------------------------------------------------------------------------

struct ClipSpec {
    explicit ClipSpec(std::string p, int w = 640, int h = 360, int n = 192) : path(std::move(p)), width(w), height(h), frames(n) {}
    std::string path;                // .mkv
    int width, height, frames, fpsNum = 24, fpsDen = 1;
    int rotationDegrees = 0;         // display matrix (clockwise)
    bool audio = false;              // stereo s16 48 kHz: 440 Hz left, 660 Hz right, phase from t = 0
    std::function<cv::Mat(int)> frame;
};

// libx264 at near-lossless quality in Matroska, BT.709 limited; PCM audio when asked.
void writeClip(const ClipSpec& s) {
    AVFormatContext* oc = nullptr;
    check(avformat_alloc_output_context2(&oc, nullptr, nullptr, s.path.c_str()), "output context");
    const AVCodec* codec = avcodec_find_encoder_by_name("libx264");
    AVStream* vs = avformat_new_stream(oc, nullptr);
    AVCodecContext* c = avcodec_alloc_context3(codec);
    c->width = s.width;
    c->height = s.height;
    c->pix_fmt = AV_PIX_FMT_YUV420P;
    c->time_base = {s.fpsDen, s.fpsNum};
    c->framerate = {s.fpsNum, s.fpsDen};
    c->color_range = AVCOL_RANGE_MPEG;
    c->colorspace = AVCOL_SPC_BT709;
    c->color_primaries = AVCOL_PRI_BT709;
    c->color_trc = AVCOL_TRC_BT709;
    if (oc->oformat->flags & AVFMT_GLOBALHEADER) c->flags |= AV_CODEC_FLAG_GLOBAL_HEADER;
    AVDictionary* opts = nullptr;
    av_dict_set(&opts, "preset", "ultrafast", 0);
    av_dict_set(&opts, "crf", "8", 0);
    check(avcodec_open2(c, codec, &opts), "open libx264");
    av_dict_free(&opts);
    check(avcodec_parameters_from_context(vs->codecpar, c), "parameters");
    vs->time_base = c->time_base;
    if (s.rotationDegrees) {
        AVPacketSideData* sd = av_packet_side_data_new(&vs->codecpar->coded_side_data, &vs->codecpar->nb_coded_side_data, AV_PKT_DATA_DISPLAYMATRIX,
                                                       sizeof(int32_t) * 9, 0);
        av_display_rotation_set(reinterpret_cast<int32_t*>(sd->data), double(s.rotationDegrees));
    }
    AVStream* as = nullptr;
    AVCodecContext* ac = nullptr;
    if (s.audio) {
        const AVCodec* pcm = avcodec_find_encoder(AV_CODEC_ID_PCM_S16LE);
        as = avformat_new_stream(oc, nullptr);
        ac = avcodec_alloc_context3(pcm);
        ac->sample_rate = 48000;
        ac->sample_fmt = AV_SAMPLE_FMT_S16;
        av_channel_layout_default(&ac->ch_layout, 2);
        ac->time_base = {1, 48000};
        check(avcodec_open2(ac, pcm, nullptr), "open pcm");
        check(avcodec_parameters_from_context(as->codecpar, ac), "audio parameters");
        as->time_base = ac->time_base;
    }
    check(avio_open(&oc->pb, s.path.c_str(), AVIO_FLAG_WRITE), "open output");
    check(avformat_write_header(oc, nullptr), "header");
    AVFrame* f = av_frame_alloc();
    f->format = AV_PIX_FMT_YUV420P;
    f->width = s.width;
    f->height = s.height;
    check(av_frame_get_buffer(f, 0), "frame buffer");
    AVPacket* p = av_packet_alloc();
    SwsContext* sws = sws_getContext(s.width, s.height, AV_PIX_FMT_BGR24, s.width, s.height, AV_PIX_FMT_YUV420P, SWS_BICUBIC | SWS_ACCURATE_RND, nullptr,
                                     nullptr, nullptr);
    sws_setColorspaceDetails(sws, sws_getCoefficients(SWS_CS_ITU709), 1, sws_getCoefficients(SWS_CS_ITU709), 0, 0, 1 << 16, 1 << 16);
    auto drain = [&](AVCodecContext* cc, AVStream* st) {
        for (;;) {
            const int r = avcodec_receive_packet(cc, p);
            if (r == AVERROR(EAGAIN) || r == AVERROR_EOF) return;
            check(r, "receive");
            if (p->duration <= 0 && cc == c) p->duration = 1;
            av_packet_rescale_ts(p, cc->time_base, st->time_base);
            p->stream_index = st->index;
            check(av_interleaved_write_frame(oc, p), "write");
        }
    };
    int64_t audioWritten = 0;
    for (int i = 0; i < s.frames; ++i) {
        const cv::Mat bgr = s.frame(i);
        check(av_frame_make_writable(f), "writable");
        const uint8_t* src[4] = {bgr.data, nullptr, nullptr, nullptr};
        const int stride[4] = {int(bgr.step), 0, 0, 0};
        sws_scale(sws, src, stride, 0, s.height, f->data, f->linesize);
        f->pts = i;
        f->duration = 1;
        check(avcodec_send_frame(c, f), "send");
        drain(c, vs);
        if (ac) {
            // Audio up to the end of this frame, in 1024-sample packets.
            const int64_t until = int64_t((i + 1) * 48000LL * s.fpsDen / s.fpsNum);
            while (audioWritten < until) {
                const int n = int(std::min<int64_t>(1024, until - audioWritten));
                AVFrame* af = av_frame_alloc();
                af->format = AV_SAMPLE_FMT_S16;
                af->nb_samples = n;
                av_channel_layout_copy(&af->ch_layout, &ac->ch_layout);
                af->sample_rate = 48000;
                check(av_frame_get_buffer(af, 0), "audio buffer");
                auto* d = reinterpret_cast<int16_t*>(af->data[0]);
                for (int k = 0; k < n; ++k) {
                    const double t = double(audioWritten + k) / 48000;
                    d[2 * k] = int16_t(std::lround(8000 * std::sin(2 * kPi * 440 * t)));
                    d[2 * k + 1] = int16_t(std::lround(8000 * std::sin(2 * kPi * 660 * t)));
                }
                af->pts = audioWritten;
                audioWritten += n;
                check(avcodec_send_frame(ac, af), "send audio");
                av_frame_free(&af);
                drain(ac, as);
            }
        }
    }
    check(avcodec_send_frame(c, nullptr), "flush");
    drain(c, vs);
    if (ac) {
        avcodec_send_frame(ac, nullptr);
        drain(ac, as);
    }
    check(av_write_trailer(oc), "trailer");
    sws_freeContext(sws);
    av_packet_free(&p);
    av_frame_free(&f);
    avcodec_free_context(&c);
    if (ac) avcodec_free_context(&ac);
    avio_closep(&oc->pb);
    avformat_free_context(oc);
}

// A textured landscape-like still: smooth noise, blocks and lines (trackable corners).
cv::Mat texture(int w, int h, unsigned seed) {
    cv::RNG rng(seed);
    cv::Mat small(h / 8 + 2, w / 8 + 2, CV_8UC3);
    rng.fill(small, cv::RNG::UNIFORM, 40, 220);
    cv::Mat t;
    cv::resize(small, t, {w, h}, 0, 0, cv::INTER_CUBIC);
    for (int i = 0; i < 160; ++i) {
        const cv::Point a(rng.uniform(0, w), rng.uniform(0, h));
        const cv::Scalar colour(rng.uniform(0, 255), rng.uniform(0, 255), rng.uniform(0, 255));
        if (i % 2) cv::rectangle(t, a, a + cv::Point(rng.uniform(6, 30), rng.uniform(6, 30)), colour, cv::FILLED);
        else cv::line(t, a, a + cv::Point(rng.uniform(-40, 40), rng.uniform(-40, 40)), colour, 2);
    }
    return t;
}

cv::Mat noisy(const cv::Mat& m, unsigned seed, double sigma = 1.5) {
    cv::Mat noise(m.size(), CV_16SC3);
    cv::RNG(seed).fill(noise, cv::RNG::NORMAL, 0, sigma);
    cv::Mat out;
    m.convertTo(out, CV_16SC3);
    out += noise;
    out.convertTo(out, CV_8UC3);
    return out;
}

// Moving water in rows [y0, h): a horizontally scrolling texture (period frames: wraps exactly).
cv::Mat withWater(const cv::Mat& base, const cv::Mat& water, int y0, double offsetPx) {
    cv::Mat out = base.clone();
    const int w = base.cols, shift = int(std::lround(offsetPx)) % w;
    for (int y = y0; y < base.rows; ++y)
        for (int x = 0; x < w; ++x) out.at<cv::Vec3b>(y, x) = water.at<cv::Vec3b>(y, (x + shift + w) % w);
    return out;
}

cv::Mat shifted(const cv::Mat& big, double dx, double dy, double scale, int w, int h) {
    // A w x h view of big's centre, moved by (dx, dy) and zoomed by scale.
    const double cx = big.cols / 2.0 + dx, cy = big.rows / 2.0 + dy;
    cv::Mat m = (cv::Mat_<double>(2, 3) << scale, 0, w / 2.0 - scale * cx, 0, scale, h / 2.0 - scale * cy);
    cv::Mat out;
    cv::warpAffine(big, out, m, {w, h}, cv::INTER_CUBIC, cv::BORDER_REFLECT);
    return out;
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

double meanAbs(const cv::Mat& a, const cv::Mat& b) {
    cv::Mat d;
    cv::absdiff(a, b, d);
    return cv::mean(d)[0] / 3 + cv::mean(d)[1] / 3 + cv::mean(d)[2] / 3;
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
        if (std::getenv("MADOVERSE_IMPORT_TEST_DUMP")) {
            cv::imwrite((work / "out60.png").string(), out[60]);
            cv::imwrite((work / "src84.png").string(), src[84]);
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
                                        if (d.z >= -1e-9) continue;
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
    const ReconstructReport r = reconstructPack(o);
    expect(r.layerDepthsM.size() == 3 && std::abs(r.layerDepthsM[0] - 4) < 0.04 && std::abs(r.layerDepthsM[1] - 12) < 0.12 && std::abs(r.layerDepthsM[2] - 40) < 0.4,
           "reconstruct: layer depths 4, 12, 40 m");
    const PackManifest m = loadPackManifest(o.outputDir);
    expect(m.depthLevel == "D2" && m.nodes.size() == 4, "reconstruct: D2 with a background and three layers");
    {
        const Screens l2 = loadScreens(screens);
        const PackCheck c = checkPackContent(m, &l2);
        std::string first;
        for (const auto& i : c.issues)
            if (i.severity == "error" && first.empty()) first = i.where + ": " + i.message;
        expect(c.ok(), "reconstruct: the pack passes the content check (" + first + ")");
    }
    // Layer boundaries: alpha inside the regions (unit uv, plates in C pixels plus margins).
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
        const MeshData mesh = loadMeshFile((fs::path(o.outputDir) / ("layers/layer" + std::to_string(k) + ".mesh")).string());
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
        int across = 0;
        for (size_t t = 0; t < mesh.indices.size(); t += 3) {
            double lo = 1e9, hi = 0;
            for (int i = 0; i < 3; ++i) {
                const double z = -mesh.positions[3 * mesh.indices[t + i] + 2];
                lo = std::min(lo, z);
                hi = std::max(hi, z);
            }
            if (hi > lo * 1.08 + 1e-6) ++across;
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
    const Screens l2 = loadScreens(screens);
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
            const MeshData mesh = loadMeshFile((fs::path(p.outputDir) / "layers/layer2.mesh").string());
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

} // namespace

int main() {
    av_log_set_level(AV_LOG_FATAL); // the unreadable-file case would print decoder errors
    work = fs::temp_directory_path() / ("madoverse-import-test-" + std::to_string(::getpid()));
    try {
        fs::create_directories(work);
        motion();
        normalisation();
        coverage();
        reconstruction();
        fs::remove_all(work);
    } catch (const std::exception& e) {
        std::cerr << "FAIL after " << checks << " checks: " << e.what() << "\n";
        std::cerr << "(work directory kept: " << work << ")\n";
        return 1;
    }
    std::cout << "madoverse import: " << checks << " checks passed (motion/cuts/segments/loops, normalisation, coverage vs rays, reconstruction, 360)\n";
    return 0;
}
