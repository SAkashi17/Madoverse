#include "import_fixture.hpp"

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/channel_layout.h>
#include <libavutil/display.h>
#include <libavutil/spherical.h>
#include <libswscale/swscale.h>
}

#include <opencv2/imgproc.hpp>

#include <cmath>
#include <cstring>
#include <stdexcept>

namespace madoverse::importfx {
namespace {

constexpr double kPi = 3.14159265358979323846;

void check(int code, const char* what) {
    if (code < 0) {
        char text[256];
        av_strerror(code, text, sizeof(text));
        throw std::runtime_error(std::string(what) + ": " + text);
    }
}

} // namespace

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
    if (s.equirectangular) {
        size_t size = 0;
        AVSphericalMapping* m = av_spherical_alloc(&size);
        m->projection = AV_SPHERICAL_EQUIRECTANGULAR;
        AVPacketSideData* sd = av_packet_side_data_new(&vs->codecpar->coded_side_data, &vs->codecpar->nb_coded_side_data, AV_PKT_DATA_SPHERICAL, size, 0);
        std::memcpy(sd->data, m, size);
        av_free(m);
    }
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

cv::Mat noisy(const cv::Mat& m, unsigned seed, double sigma) {
#if CV_VERSION_MAJOR >= 5
    // OpenCV 5.0 (Homebrew, macOS) fills CV_16S with garbage for RNG::NORMAL: draw in float.
    cv::Mat noise(m.size(), CV_32FC3);
    cv::RNG(seed).fill(noise, cv::RNG::NORMAL, 0, sigma);
    cv::Mat out;
    m.convertTo(out, CV_32FC3);
    out += noise;
    out.convertTo(out, CV_8UC3);
#else
    cv::Mat noise(m.size(), CV_16SC3);
    cv::RNG(seed).fill(noise, cv::RNG::NORMAL, 0, sigma);
    cv::Mat out;
    m.convertTo(out, CV_16SC3);
    out += noise;
    out.convertTo(out, CV_8UC3);
#endif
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
    cv::Mat m(cv::Matx23d(scale, 0, w / 2.0 - scale * cx, 0, scale, h / 2.0 - scale * cy));
    cv::Mat out;
    cv::warpAffine(big, out, m, {w, h}, cv::INTER_CUBIC, cv::BORDER_REFLECT);
    return out;
}


cv::Mat panorama(int w, int h, double waterOffsetPx) {
    static const cv::Mat ground = texture(1024, 256, 77);
    cv::Mat out(h, w, CV_8UC3);
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            const double az = ((x + 0.5) / w - 0.5) * 360, el = (0.5 - (y + 0.5) / h) * 180;
            cv::Vec3b c;
            if (el > 0) c = cv::Vec3b(uint8_t(150 + 80 * std::sin(az * kPi / 180)), uint8_t(150 + 80 * std::cos(az * kPi / 180)), uint8_t(120 + el));
            else {
                const int gx = (int(std::lround(x * 1024.0 / w + (el > -20 ? waterOffsetPx : 0))) % 1024 + 1024) % 1024;
                c = ground.at<cv::Vec3b>(std::min(255, int(-el / 90 * 255)), gx);
            }
            if (std::abs(el) < 180.0 / h) c = cv::Vec3b(255, 255, 255);                                     // horizon
            if (std::abs(az) < 2 && el > 2 && el < 30) c = cv::Vec3b(0, 0, 255);                           // red at 0
            if (std::abs(az - 90) < 2 && el > 2 && el < 30) c = cv::Vec3b(255, 0, 0);                      // blue at +90
            out.at<cv::Vec3b>(y, x) = c;
        }
    return out;
}

// A 1920x1080 landscape for 65 degrees (29.5 px/deg): a sky gradient, a level sea horizon at 42 %
// with a skyline of light blocks, a dark sea with level swell lines, textured ground in front.
cv::Mat landscape() {
    const int w = 1920, h = 1080, horizon = 454;
    cv::Mat img(h, w, CV_8UC3);
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x)
            img.at<cv::Vec3b>(y, x) = y < horizon ? cv::Vec3b(uint8_t(235 - y / 6), uint8_t(200 - y / 8), uint8_t(150 - y / 6)) : cv::Vec3b(70, 50, 25);
    cv::RNG rng(5);
    for (int x = 0; x < w;) {
        const int bw = rng.uniform(30, 120), bh = rng.uniform(20, 140);
        cv::rectangle(img, {x, horizon - bh}, {x + bw - 1, horizon - 1}, cv::Scalar(rng.uniform(150, 220), rng.uniform(150, 220), rng.uniform(150, 220)), cv::FILLED);
        x += bw + rng.uniform(0, 60);
    }
    for (int y = horizon + 12; y < 700; y += 18) cv::line(img, {0, y}, {w - 1, y}, cv::Scalar(100, 80, 50), 1);
    cv::Mat ground;
    cv::resize(texture(960, 190, 31), ground, {w, h - 700}, 0, 0, cv::INTER_NEAREST);
    ground.copyTo(img.rowRange(700, h));
    return img;
}

// A 360x180 panorama that continues across 0/360 degrees: periodic sky and ground, wrapped blocks.
cv::Mat seamlessPanorama(int w, int h) {
    cv::Mat img(h, w, CV_8UC3);
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            const double az = 2 * kPi * (x + 0.5) / w, el = (0.5 - (y + 0.5) / h) * 180;
            double g = 0;
            for (int f = 1; f <= 24; ++f) g += std::sin(f * az + f * f * 0.7 + y * 0.03 * (f % 3)) / f;
            img.at<cv::Vec3b>(y, x) = el > 0 ? cv::Vec3b(uint8_t(170 + 40 * std::sin(az)), uint8_t(150 + 40 * std::cos(az)), uint8_t(110 + el / 2))
                                             : cv::Vec3b(uint8_t(90 + 30 * g), uint8_t(110 + 30 * g), uint8_t(80 + 20 * g));
        }
    cv::RNG rng(9);
    for (int i = 0; i < 30; ++i) {
        const int x = rng.uniform(0, w), y = rng.uniform(h / 2 - 60, h / 2 + 120), bw = rng.uniform(10, 60), bh = rng.uniform(10, 50);
        const cv::Scalar c(rng.uniform(0, 255), rng.uniform(0, 255), rng.uniform(0, 255));
        for (int shift : {0, -w}) cv::rectangle(img, {x + shift, y}, {x + shift + bw, y + bh}, c, cv::FILLED); // wraps
    }
    return img;
}

} // namespace madoverse::importfx
