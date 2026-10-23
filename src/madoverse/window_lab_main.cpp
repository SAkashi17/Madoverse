// madoverse-make-window-lab: writes the synthetic reference pack window_lab (SPEC 12.5, F20) into
// <library>/window_lab/1/. Everything is generated here with known geometry and timing, so the
// tests can predict what each surface must show:
//   sky        infinite_direction_background, 2048x1024 equirectangular: gradient, horizon line,
//              azimuth bars every 30 degrees (red at 0 = straight ahead along -Z, blue at +90 = right)
//   far        plane at z = -6 m, the time-code video with a matte video (soft border)
//   mid        plane at z = -2 m, image plate with soft silhouettes and water; a dynamic region of
//              the water shows the video
//   near       plane at z = -0.3 m, a frame of two posts and a beam with colour patches
//   marker     GLB pyramid with vertex colours at (-0.12, -0.1, -0.9)
//   ambience   48 kHz stereo: 221.3 Hz tone and a 2 kHz beep at every n + 0.5 s
// The video (640x360, 24 fps, 4 s) carries its frame index as 12 blocks and the frame number.
//
// With "motion_lab" (or "all") it also writes motion_lab (SPEC 12.5, F55): an image-based D2
// pack (manifest v3) without media whose regions move procedurally with known amplitudes:
//   sky        equirectangular sky with clouds; sky_drift on the sky above the horizon
//   far        plane at z = -30 m: hills and a sea band; water_ripple on the sea, cloud_shadow on
//              the hills; soft alpha at the top and the borders (the sky shows above)
//   mid        textured GLB (two triangles, UV-mapped image) at z = -6 m: three trees with a sway
//              weight map (root 0 .. tip 1); foliage_sway
//   near       plane at z = -1.2 m: a shared plate cut by an alpha_mask (a wooden frame)
//   haze       mist between far and mid; gulls: 8 birds 15..40 m; day: light_drift (2 min)
// With "sound_lab" (or "all") also sound_lab (SPEC 6.8, F56, T58): motion_lab with sound.json: a
// bed (220 + 330 Hz, 3.3 s, louder with the gust), a chime fixed at azimuth +60 every 2-4 s, and
// calls linked to the gulls every 1-3 s while one is in the window.
// With "rain_lab" (or "all") also rain_lab (SPEC 6.7, 12.8, F58, T59): motion_lab in the rain: rain
// particles, raindrops on the glass (glass_drops, 0.6-5 mm, at most 300 a surface) and a rain bed
// (filtered noise), the three linked by rain_link.
#include "madoverse/pack.hpp"
#include "madoverse/sound_library.hpp"

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/channel_layout.h>
}

#include <opencv2/imgcodecs.hpp>
#include <opencv2/imgproc.hpp>

#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <sstream>
#include <stdexcept>

namespace fs = std::filesystem;
using madoverse::MeshData;

namespace {

constexpr int kWidth = 640, kHeight = 360, kFps = 24, kFrames = 96;
constexpr double kPi = 3.14159265358979323846;

void check(int code, const char* what) {
    if (code < 0) {
        char text[256];
        av_strerror(code, text, sizeof(text));
        throw std::runtime_error(std::string(what) + ": " + text);
    }
}

// Encodes frames (BGR, BT.709 limited range, 24 fps, PTS = index / 24 s) with mpeg4 into Matroska.
void writeVideo(const std::string& path, const std::function<cv::Mat(int)>& frameAt) {
    AVFormatContext* oc = nullptr;
    check(avformat_alloc_output_context2(&oc, nullptr, nullptr, path.c_str()), "output context");
    const AVCodec* codec = avcodec_find_encoder(AV_CODEC_ID_MPEG4);
    AVStream* stream = avformat_new_stream(oc, nullptr);
    AVCodecContext* c = avcodec_alloc_context3(codec);
    c->width = kWidth;
    c->height = kHeight;
    c->pix_fmt = AV_PIX_FMT_YUV420P;
    c->time_base = {1, kFps};
    c->framerate = {kFps, 1};
    c->gop_size = kFps;
    c->max_b_frames = 2;
    c->flags |= AV_CODEC_FLAG_QSCALE;
    c->global_quality = FF_QP2LAMBDA * 2;
    c->color_range = AVCOL_RANGE_MPEG;
    c->colorspace = AVCOL_SPC_BT709;
    c->color_primaries = AVCOL_PRI_BT709;
    c->color_trc = AVCOL_TRC_BT709;
    if (oc->oformat->flags & AVFMT_GLOBALHEADER) c->flags |= AV_CODEC_FLAG_GLOBAL_HEADER;
    check(avcodec_open2(c, codec, nullptr), "open encoder");
    check(avcodec_parameters_from_context(stream->codecpar, c), "parameters");
    stream->time_base = c->time_base;
    check(avio_open(&oc->pb, path.c_str(), AVIO_FLAG_WRITE), "open output");
    check(avformat_write_header(oc, nullptr), "header");
    AVFrame* frame = av_frame_alloc();
    frame->format = c->pix_fmt;
    frame->width = kWidth;
    frame->height = kHeight;
    check(av_frame_get_buffer(frame, 0), "frame buffer");
    AVPacket* packet = av_packet_alloc();
    auto drain = [&] {
        while (avcodec_receive_packet(c, packet) >= 0) {
            if (packet->duration <= 0) packet->duration = 1;
            av_packet_rescale_ts(packet, c->time_base, stream->time_base);
            packet->stream_index = 0;
            check(av_interleaved_write_frame(oc, packet), "write packet");
        }
    };
    auto code = [](double v) { return uint8_t(std::lround(std::clamp(v, 0.0, 255.0))); };
    for (int i = 0; i < kFrames; ++i) {
        const cv::Mat bgr = frameAt(i);
        check(av_frame_make_writable(frame), "writable");
        for (int y = 0; y < kHeight; ++y)
            for (int x = 0; x < kWidth; ++x) {
                const auto p = bgr.at<cv::Vec3b>(y, x);
                const double r = p[2] / 255.0, g = p[1] / 255.0, b = p[0] / 255.0;
                const double luma = 0.2126 * r + 0.7152 * g + 0.0722 * b;
                frame->data[0][y * frame->linesize[0] + x] = code(16 + 219 * luma);
            }
        for (int y = 0; y < kHeight / 2; ++y)
            for (int x = 0; x < kWidth / 2; ++x) {
                double r = 0, g = 0, b = 0;
                for (int k = 0; k < 4; ++k) {
                    const auto p = bgr.at<cv::Vec3b>(2 * y + k / 2, 2 * x + k % 2);
                    r += p[2] / 1020.0;
                    g += p[1] / 1020.0;
                    b += p[0] / 1020.0;
                }
                const double luma = 0.2126 * r + 0.7152 * g + 0.0722 * b;
                frame->data[1][y * frame->linesize[1] + x] = code(128 + 224 * (b - luma) / 1.8556);
                frame->data[2][y * frame->linesize[2] + x] = code(128 + 224 * (r - luma) / 1.5748);
            }
        frame->pts = i;
        frame->duration = 1;
        check(avcodec_send_frame(c, frame), "send frame");
        drain();
    }
    check(avcodec_send_frame(c, nullptr), "flush");
    drain();
    check(av_write_trailer(oc), "trailer");
    av_packet_free(&packet);
    av_frame_free(&frame);
    avcodec_free_context(&c);
    avio_closep(&oc->pb);
    avformat_free_context(oc);
}

// The time-code video: a sunset sky gradient, a sun moving left to right, waves in the lower
// third, and the frame index as 12 white/black blocks (bit 0 left) on a black band above them.
cv::Mat videoFrame(int index) {
    cv::Mat m(kHeight, kWidth, CV_8UC3);
    for (int y = 0; y < kHeight; ++y) {
        const double t = double(y) / kHeight;
        const cv::Vec3b sky(uint8_t(180 - 120 * t), uint8_t(120 + 60 * t), uint8_t(60 + 180 * t)); // BGR
        for (int x = 0; x < kWidth; ++x) m.at<cv::Vec3b>(y, x) = sky;
    }
    const double phase = double(index) / kFrames;
    cv::circle(m, {int(80 + 480 * phase), 120}, 28, cv::Scalar(120, 230, 255), cv::FILLED, cv::LINE_AA);
    for (int y = 240; y < kHeight; ++y)
        for (int x = 0; x < kWidth; ++x) {
            const double w = 0.5 + 0.5 * std::sin(x * 0.06 + y * 0.25 - 2 * kPi * phase * 3);
            m.at<cv::Vec3b>(y, x) = cv::Vec3b(uint8_t(120 + 80 * w), uint8_t(70 + 50 * w), uint8_t(30 + 20 * w));
        }
    // The code band sits at rows 200..223, which the reference eye sees through surface A.
    cv::rectangle(m, {0, 200}, {kWidth - 1, 223}, cv::Scalar(0, 0, 0), cv::FILLED);
    for (int bit = 0; bit < 12; ++bit)
        if ((index >> bit) & 1) cv::rectangle(m, {8 + bit * 24, 204}, {8 + bit * 24 + 15, 219}, cv::Scalar(255, 255, 255), cv::FILLED);
    cv::putText(m, "window_lab " + std::to_string(index), {320, 218}, cv::FONT_HERSHEY_SIMPLEX, 0.5, cv::Scalar(255, 255, 255), 1, cv::LINE_AA);
    return m;
}

// Coverage of the far layer: 1 inside, falling smoothly to 0 over the outer 12 % of each side.
cv::Mat matteFrame(int) {
    cv::Mat m(kHeight, kWidth, CV_8UC3);
    for (int y = 0; y < kHeight; ++y)
        for (int x = 0; x < kWidth; ++x) {
            auto ramp = [](double d) { return std::clamp(d / 0.12, 0.0, 1.0); };
            const double u = double(x) / (kWidth - 1), v = double(y) / (kHeight - 1);
            const double a = ramp(u) * ramp(1 - u) * ramp(v) * ramp(1 - v);
            const uint8_t c = uint8_t(std::lround(255 * a * a * (3 - 2 * a)));
            m.at<cv::Vec3b>(y, x) = cv::Vec3b(c, c, c);
        }
    return m;
}

void writePng(const fs::path& path, const cv::Mat& image) {
    if (!cv::imwrite(path.string(), image)) throw std::runtime_error("cannot write " + path.string());
}

// The sky: azimuth 0 (u = 0.5) straight ahead along -Z, +90 degrees to the right (+X).
cv::Mat skyImage() {
    const int w = 2048, h = 1024;
    cv::Mat m(h, w, CV_8UC3);
    for (int y = 0; y < h; ++y) {
        const double lat = 90.0 - 180.0 * (y + 0.5) / h;
        cv::Vec3b c;
        if (lat >= 0) {
            const double t = std::pow(lat / 90.0, 0.6);
            c = cv::Vec3b(uint8_t(230 - 60 * t), uint8_t(200 - 110 * t), uint8_t(170 - 140 * t));
        } else {
            const double t = std::min(1.0, -lat / 30.0);
            c = cv::Vec3b(uint8_t(70 - 30 * t), uint8_t(90 - 40 * t), uint8_t(80 - 30 * t));
        }
        for (int x = 0; x < w; ++x) m.at<cv::Vec3b>(y, x) = c;
    }
    cv::line(m, {0, h / 2}, {w - 1, h / 2}, cv::Scalar(255, 255, 255), 2);
    for (int deg = -180; deg < 180; deg += 30) {
        const int x = int(std::lround((0.5 + deg / 360.0) * w)) % w;
        const cv::Scalar colour = deg == 0 ? cv::Scalar(40, 40, 230) : deg == 90 ? cv::Scalar(230, 80, 40) : cv::Scalar(240, 240, 240);
        cv::rectangle(m, {x - 6, h / 2 - 120}, {x + 6, h / 2 - 10}, colour, cv::FILLED);
    }
    return m;
}

// Straight-alpha BGRA from a colour and a shape mask: soft shape edges, and a fade to zero over
// the outer `fadePx` of the image, so no layer ends in a hard edge (T20 flags those).
cv::Mat withSoftAlpha(const cv::Mat& bgr, const cv::Mat& shape, double blurPx, int fadePx = 24) {
    cv::Mat alpha;
    cv::GaussianBlur(shape, alpha, cv::Size(0, 0), blurPx);
    for (int y = 0; y < alpha.rows; ++y)
        for (int x = 0; x < alpha.cols; ++x) {
            const int d = std::min({x, y, alpha.cols - 1 - x, alpha.rows - 1 - y});
            const double k = std::clamp((d - 2.0) / fadePx, 0.0, 1.0);
            alpha.at<uint8_t>(y, x) = uint8_t(std::lround(alpha.at<uint8_t>(y, x) * k * k * (3 - 2 * k)));
        }
    std::vector<cv::Mat> channels;
    cv::split(bgr, channels);
    channels.push_back(alpha);
    cv::Mat out;
    cv::merge(channels, out);
    return out;
}

void writeGlbPyramid(const fs::path& path) {
    // Base square 0.08 m, apex 0.1 m up, vertex colours; counter-clockwise seen from outside.
    MeshData m;
    const float s = 0.04f, h = 0.10f;
    m.positions = {-s, 0, -s, s, 0, -s, s, 0, s, -s, 0, s, 0, h, 0};
    m.colours = {1, 0.2f, 0.2f, 1, 0.2f, 1, 0.2f, 1, 0.2f, 0.4f, 1, 1, 1, 1, 0.2f, 1, 1, 1, 1, 1};
    m.indices = {0, 1, 2, 0, 2, 3, 3, 2, 4, 2, 1, 4, 1, 0, 4, 0, 3, 4};
    madoverse::writeGlb(path.string(), m, {-0.12, -0.1, -0.9});
}

void writeAudio(const fs::path& path, double seconds) {
    AVFormatContext* oc = nullptr;
    check(avformat_alloc_output_context2(&oc, nullptr, nullptr, path.string().c_str()), "audio context");
    const AVCodec* codec = avcodec_find_encoder(AV_CODEC_ID_PCM_S16LE);
    AVStream* stream = avformat_new_stream(oc, nullptr);
    AVCodecContext* c = avcodec_alloc_context3(codec);
    c->sample_rate = 48000;
    c->sample_fmt = AV_SAMPLE_FMT_S16;
    av_channel_layout_default(&c->ch_layout, 2);
    c->time_base = {1, 48000};
    check(avcodec_open2(c, codec, nullptr), "audio encoder");
    check(avcodec_parameters_from_context(stream->codecpar, c), "audio parameters");
    stream->time_base = c->time_base;
    check(avio_open(&oc->pb, path.string().c_str(), AVIO_FLAG_WRITE), "audio output");
    check(avformat_write_header(oc, nullptr), "audio header");
    AVFrame* frame = av_frame_alloc();
    frame->format = c->sample_fmt;
    frame->nb_samples = 1024;
    av_channel_layout_copy(&frame->ch_layout, &c->ch_layout);
    frame->sample_rate = 48000;
    check(av_frame_get_buffer(frame, 0), "audio buffer");
    AVPacket* packet = av_packet_alloc();
    auto drain = [&] {
        while (avcodec_receive_packet(c, packet) >= 0) {
            av_packet_rescale_ts(packet, c->time_base, stream->time_base);
            packet->stream_index = 0;
            check(av_interleaved_write_frame(oc, packet), "audio packet");
        }
    };
    const int64_t total = int64_t(seconds * 48000);
    for (int64_t start = 0; start < total; start += 1024) {
        check(av_frame_make_writable(frame), "audio writable");
        const int n = int(std::min<int64_t>(1024, total - start));
        frame->nb_samples = n;
        for (int i = 0; i < n; ++i) {
            const double t = double(start + i) / 48000;
            double v = 0.1 * std::sin(2 * kPi * 221.3 * t);
            const double since = t - (std::floor(t - 0.5) + 0.5);
            if (t >= 0.5 && since < 0.03) v += 0.4 * (0.5 - 0.5 * std::cos(2 * kPi * since / 0.03)) * std::sin(2 * kPi * 2000 * since);
            const int16_t s = int16_t(std::lround(v * 32767));
            reinterpret_cast<int16_t*>(frame->data[0])[2 * i] = s;
            reinterpret_cast<int16_t*>(frame->data[0])[2 * i + 1] = s;
        }
        frame->pts = start;
        check(avcodec_send_frame(c, frame), "send audio");
        drain();
    }
    check(avcodec_send_frame(c, nullptr), "flush audio");
    drain();
    check(av_write_trailer(oc), "audio trailer");
    av_packet_free(&packet);
    av_frame_free(&frame);
    avcodec_free_context(&c);
    avio_closep(&oc->pb);
    avformat_free_context(oc);
}

std::string plane(const char* id, const char* asset, double x0, double x1, double y0, double y1, double z, const std::string& extra);

// A smooth, deterministic texture of value noise (clouds, foliage) in [0, 1].
cv::Mat noiseImage(int w, int h, double cell, uint32_t seed) {
    cv::Mat small(std::max(2, int(h / cell)), std::max(2, int(w / cell)), CV_32F);
    uint32_t state = seed;
    for (int y = 0; y < small.rows; ++y)
        for (int x = 0; x < small.cols; ++x) {
            state = state * 1664525u + 1013904223u;
            small.at<float>(y, x) = float(state >> 8) / float(1 << 24);
        }
    cv::Mat big;
    cv::resize(small, big, cv::Size(w, h), 0, 0, cv::INTER_CUBIC);
    return big;
}

void writeMotionLab(const fs::path& libraryDir, const std::string& id) {
    const bool withRain = id == "rain_lab", withSound = id == "sound_lab";
    const fs::path root = libraryDir / id / "1";
    const fs::path staging = libraryDir / ".staging" / id;
    fs::remove_all(staging);
    for (const char* d : {"media", "layers", "masks"}) fs::create_directories(staging / d);
    // Sky: blue gradient with white clouds above the horizon, darker ground below; mask = sky.
    {
        const int w = 2048, h = 1024;
        cv::Mat sky(h, w, CV_8UC3), mask(h, w, CV_8U);
        const cv::Mat clouds = noiseImage(w, h, 48, 11), detail = noiseImage(w, h, 12, 12);
        for (int y = 0; y < h; ++y) {
            const double lat = 90.0 - 180.0 * (y + 0.5) / h;
            for (int x = 0; x < w; ++x) {
                cv::Vec3b c;
                if (lat >= 0) {
                    const double t = std::pow(lat / 90.0, 0.5);
                    const double cloud = std::clamp((0.7 * clouds.at<float>(y, x) + 0.3 * detail.at<float>(y, x) - 0.5) * 3.0, 0.0, 1.0);
                    const double k = cloud * std::clamp(lat / 6.0, 0.0, 1.0);
                    const cv::Vec3d blue(235 - 40 * t, 185 - 70 * t, 140 - 90 * t), white(245, 245, 245);
                    const cv::Vec3d v = blue * (1 - k) + white * k;
                    c = cv::Vec3b(uint8_t(v[0]), uint8_t(v[1]), uint8_t(v[2]));
                } else c = cv::Vec3b(70, 95, 80);
                sky.at<cv::Vec3b>(y, x) = c;
                mask.at<uint8_t>(y, x) = uint8_t(std::lround(255 * std::clamp((lat - 1.0) / 3.0, 0.0, 1.0)));
            }
        }
        writePng(staging / "media/sky.png", sky);
        writePng(staging / "masks/sky.png", mask);
    }
    // Far plate 2048x768 for 80 m x 30 m (y -6 .. 24 m at z -30): sea below y -1, hills above,
    // transparent sky above the hills; soft alpha at the borders.
    {
        const int w = 2048, h = 768;
        cv::Mat bgr(h, w, CV_8UC3), shape(h, w, CV_8U, cv::Scalar(0)), sea(h, w, CV_8U, cv::Scalar(0)), land(h, w, CV_8U, cv::Scalar(0));
        const cv::Mat waves = noiseImage(w, h, 10, 21), grass = noiseImage(w, h, 6, 22);
        auto rowOfY = [&](double y) { return int(std::lround((24.0 - y) / 30.0 * h)); };
        const int seaTop = rowOfY(-1.0);
        for (int x = 0; x < w; ++x) {
            const double hill = 4.0 + 3.0 * std::sin(x * 0.006) + 1.5 * std::sin(x * 0.017 + 1.3);
            const int hillTop = rowOfY(hill);
            for (int y = 0; y < h; ++y) {
                if (y >= seaTop) {
                    const double v = waves.at<float>(y, x);
                    bgr.at<cv::Vec3b>(y, x) = cv::Vec3b(uint8_t(120 + 50 * v), uint8_t(90 + 30 * v), uint8_t(40 + 20 * v));
                    shape.at<uint8_t>(y, x) = 255;
                    sea.at<uint8_t>(y, x) = 255;
                } else if (y >= hillTop) {
                    const double v = grass.at<float>(y, x);
                    bgr.at<cv::Vec3b>(y, x) = cv::Vec3b(uint8_t(50 + 20 * v), uint8_t(110 + 40 * v), uint8_t(70 + 20 * v));
                    shape.at<uint8_t>(y, x) = 255;
                    land.at<uint8_t>(y, x) = 255;
                } else bgr.at<cv::Vec3b>(y, x) = cv::Vec3b(200, 180, 160);
            }
        }
        cv::GaussianBlur(sea, sea, cv::Size(0, 0), 3);
        writePng(staging / "layers/far_plate.png", withSoftAlpha(bgr, shape, 2, 48));
        writePng(staging / "masks/sea.png", sea);
        writePng(staging / "masks/land.png", land);
    }
    // Trees 1024x512 for 8 m x 4 m (x -4 .. 4, y -3 .. 1 at z -6): three crowns on trunks with
    // a weight map 0 at the trunk base .. 1 at the crown top.
    {
        const int w = 1024, h = 512;
        cv::Mat bgr(h, w, CV_8UC3, cv::Scalar(40, 90, 50)), shape(h, w, CV_8U, cv::Scalar(0)), weight(h, w, CV_8U, cv::Scalar(0));
        const cv::Mat leaves = noiseImage(w, h, 5, 31);
        for (int k = 0; k < 3; ++k) {
            const int cx = 200 + k * 310, base = 470, top = 90 + 40 * k;
            cv::rectangle(shape, {cx - 12, (top + base) / 2}, {cx + 12, base}, cv::Scalar(255), cv::FILLED);
            cv::rectangle(bgr, {cx - 12, (top + base) / 2}, {cx + 12, base}, cv::Scalar(40, 60, 90), cv::FILLED);
            cv::ellipse(shape, {cx, top + 110}, {110, 120}, 0, 0, 360, cv::Scalar(255), cv::FILLED);
            for (int y = std::max(0, top - 20); y < base; ++y)
                for (int x = std::max(0, cx - 130); x < std::min(w, cx + 130); ++x) {
                    const double dx = (x - cx) / 110.0, dy = (y - (top + 110)) / 120.0;
                    if (dx * dx + dy * dy <= 1) {
                        const double v = leaves.at<float>(y, x);
                        bgr.at<cv::Vec3b>(y, x) = cv::Vec3b(uint8_t(40 + 30 * v), uint8_t(100 + 70 * v), uint8_t(50 + 30 * v));
                    }
                    const double up = std::clamp(double(base - y) / double(base - top), 0.0, 1.0);
                    weight.at<uint8_t>(y, x) = std::max(weight.at<uint8_t>(y, x), uint8_t(std::lround(255 * up * up)));
                }
        }
        // The weight reaches past the silhouette by the amplitude, so the crown's edge moves too.
        cv::Mat near;
        cv::dilate(shape, near, cv::getStructuringElement(cv::MORPH_ELLIPSE, {15, 15}));
        cv::Mat weighted;
        cv::bitwise_and(weight, near, weighted);
        cv::GaussianBlur(weighted, weighted, cv::Size(0, 0), 3);
        writePng(staging / "layers/trees.png", withSoftAlpha(bgr, shape, 2, 16));
        writePng(staging / "masks/trees_weight.png", weighted);
        MeshData m;
        m.positions = {-4, -3, -6, 4, -3, -6, -4, 1, -6, 4, 1, -6};
        m.uvs = {0, 1, 1, 1, 0, 0, 1, 0};
        m.indices = {0, 1, 3, 0, 3, 2};
        madoverse::writeGlb((staging / "layers/trees.glb").string(), m, {0, 0, 0});
    }
    // Near: a shared plate (1200x600, brown wood) and the frame's alpha mask.
    {
        cv::Mat bgr(600, 1200, CV_8UC3), frame(600, 1200, CV_8U, cv::Scalar(0));
        const cv::Mat grain = noiseImage(1200, 600, 4, 41);
        for (int y = 0; y < 600; ++y)
            for (int x = 0; x < 1200; ++x) {
                const double v = grain.at<float>(y, x);
                bgr.at<cv::Vec3b>(y, x) = cv::Vec3b(uint8_t(40 + 20 * v), uint8_t(70 + 25 * v), uint8_t(110 + 30 * v));
            }
        cv::rectangle(frame, {30, 30}, {110, 570}, cv::Scalar(255), cv::FILLED);
        cv::rectangle(frame, {1090, 30}, {1170, 570}, cv::Scalar(255), cv::FILLED);
        cv::rectangle(frame, {30, 500}, {1170, 570}, cv::Scalar(255), cv::FILLED);
        cv::GaussianBlur(frame, frame, cv::Size(0, 0), 2);
        for (int y = 0; y < 600; ++y)
            for (int x = 0; x < 1200; ++x) {
                const int d = std::min({x, y, 1199 - x, 599 - y});
                frame.at<uint8_t>(y, x) = uint8_t(frame.at<uint8_t>(y, x) * std::clamp((d - 2.0) / 24.0, 0.0, 1.0));
            }
        writePng(staging / "layers/near_plate.png", bgr);
        writePng(staging / "masks/near_frame.png", frame);
    }
    std::ofstream(staging / "motion.json")
        << "{\"schema_version\":1,\"wind\":{\"direction_deg\":80,\"speed\":0.4,\"gust_strength\":0.3,\"seed\":1729},\"effects\":[\n"
           " {\"id\":\"clouds\",\"type\":\"sky_drift\",\"node\":\"sky\",\"mask\":\"masks/sky.png\",\"speed_deg_per_min\":6},\n"
           " {\"id\":\"sea\",\"type\":\"water_ripple\",\"node\":\"far\",\"mask\":\"masks/sea.png\",\"amplitude_px\":2,\"wavelength_px\":20,\"glint\":0.6},\n"
           " {\"id\":\"hill_shade\",\"type\":\"cloud_shadow\",\"node\":\"far\",\"mask\":\"masks/land.png\",\"strength\":0.2},\n"
           " {\"id\":\"trees\",\"type\":\"foliage_sway\",\"node\":\"mid\",\"mask\":\"masks/trees_weight.png\",\"amplitude_px\":4,\"frequency_hz\":0.5},\n"
           " {\"id\":\"haze\",\"type\":\"mist\",\"between\":[\"far\",\"mid\"],\"density\":0.15},\n"
           " {\"id\":\"gulls\",\"type\":\"particles\",\"kind\":\"birds\",\"count\":8,\"depth_m\":[15,40]},\n"
           " {\"id\":\"day\",\"type\":\"light_drift\",\"period_min\":2,\"amplitude\":0.06}"
        << (withRain ? ",\n {\"id\":\"rain\",\"type\":\"particles\",\"kind\":\"rain\",\"count\":150,\"depth_m\":[2,30]},\n"
                       " {\"id\":\"drops\",\"type\":\"glass_drops\",\"intensity\":0.8,\"size_mm\":[0.6,5],\"max_drops\":300,\"flow\":true,"
                       "\"rain_link\":[\"rain\",\"rain_bed\"]}"
                     : "")
        << "\n]}\n";
    std::ofstream(staging / "provenance.json") << "{\"schema_version\":1,\"origin\":\"authored\",\"sources\":[{\"origin\":\"authored\","
                                                  "\"tool\":\"madoverse-make-window-lab\",\"license\":\"same as the repository\"}]}\n";
    std::string soundAssets;
    if (withRain) {
        // Rain: white noise through two one-pole low-passes (a soft hiss), 4 s, looping.
        fs::create_directories(staging / "media/sounds");
        const int rate = 48000;
        std::vector<float> rain(size_t(2 * 4 * rate));
        uint32_t state = 2026;
        double l1 = 0, l2 = 0, r1 = 0, r2 = 0;
        for (size_t i = 0; i < rain.size() / 2; ++i) {
            auto noise = [&] {
                state = state * 1664525u + 1013904223u;
                return double(state >> 8) / double(1 << 24) * 2 - 1;
            };
            l1 += 0.35 * (noise() - l1), l2 += 0.35 * (l1 - l2);
            r1 += 0.35 * (noise() - r1), r2 += 0.35 * (r1 - r2);
            rain[2 * i] = float(0.5 * l2), rain[2 * i + 1] = float(0.5 * r2);
        }
        madoverse::writeWav((staging / "media/sounds/rain.wav").string(), rain, 2, rate);
        std::ofstream(staging / "sound.json") << "{\"schema_version\":1,\"seed\":1729,\n"
                                                 "\"beds\":[{\"id\":\"rain_bed\",\"asset_id\":\"rain\",\"gain_db\":-14,\"wind_gain_db\":3}],\n"
                                                 "\"point_sources\":[]}\n";
        soundAssets = ",\n {\"id\":\"rain\",\"kind\":\"audio\",\"path\":\"media/sounds/rain.wav\"}";
    }
    if (withSound) {
        fs::create_directories(staging / "media/sounds");
        const int rate = 48000;
        std::vector<float> hum(size_t(2 * 3.3 * rate)), chime(size_t(0.4 * rate)), call(size_t(0.5 * rate));
        for (size_t i = 0; i < hum.size() / 2; ++i) {
            const double t = double(i) / rate;
            hum[2 * i] = hum[2 * i + 1] = float(0.2 * std::sin(2 * M_PI * 220 * t) + 0.1 * std::sin(2 * M_PI * 330 * t));
        }
        for (size_t i = 0; i < chime.size(); ++i) {
            const double t = double(i) / rate;
            chime[i] = float(0.5 * std::sin(2 * M_PI * 880 * t) * std::exp(-t / 0.12));
        }
        double phase = 0;
        for (size_t i = 0; i < call.size(); ++i) {
            const double t = double(i) / rate;
            phase += 2 * M_PI * (1400 - 800 * t) / rate;
            call[i] = float(0.5 * std::sin(phase) * std::sin(M_PI * t / 0.5));
        }
        madoverse::writeWav((staging / "media/sounds/hum.wav").string(), hum, 2, rate);
        madoverse::writeWav((staging / "media/sounds/chime.wav").string(), chime, 1, rate);
        madoverse::writeWav((staging / "media/sounds/call.wav").string(), call, 1, rate);
        std::ofstream(staging / "sound.json")
            << "{\"schema_version\":1,\"seed\":1729,\n"
               "\"beds\":[{\"id\":\"hum_bed\",\"asset_id\":\"hum\",\"gain_db\":-12,\"wind_gain_db\":6}],\n"
               "\"point_sources\":[\n"
               " {\"id\":\"chime\",\"asset_ids\":[\"chime\"],\"azimuth_deg\":60,\"elevation_deg\":10,\"distance_m\":20,\"gain_db\":-10,\"interval_s\":[2,4]},\n"
               " {\"id\":\"gull_calls\",\"asset_ids\":[\"call\"],\"link\":{\"effect\":\"gulls\"},\"gain_db\":-12,\"interval_s\":[1,3]}]}\n";
        soundAssets = ",\n {\"id\":\"hum\",\"kind\":\"audio\",\"path\":\"media/sounds/hum.wav\"},\n"
                      " {\"id\":\"chime\",\"kind\":\"audio\",\"path\":\"media/sounds/chime.wav\"},\n"
                      " {\"id\":\"call\",\"kind\":\"audio\",\"path\":\"media/sounds/call.wav\"}";
    }
    std::ostringstream m;
    m << "{\n\"schema_version\":3,\"id\":\"" << id << "\",\"version\":1,\"title\":\"" << id
      << (withSound ? " (synthetic sound reference)" : withRain ? " (synthetic rain reference)" : " (synthetic motion reference)") << "\","
         "\"representation\":\"layered_scene_image\",\"depth_level\":\"D2\",\"origin\":\"authored\",\"world_units\":\"meters\",\n"
         "\"eye_z_mode\":\"fixed\",\"T_W_S\":[[1,0,0,0],[0,1,0,0],[0,0,1,0],[0,0,0,1]],\n"
         "\"supported_eye_volume\":{\"min_m\":[-0.2,-0.15,0.6],\"max_m\":[0.2,0.15,1.2]},\n"
         "\"assets\":[\n"
         " {\"id\":\"sky\",\"kind\":\"image\",\"path\":\"media/sky.png\",\"projection\":\"equirectangular_360x180\",\"transfer\":\"srgb\"},\n"
         " {\"id\":\"far_plate\",\"kind\":\"image\",\"path\":\"layers/far_plate.png\",\"alpha\":\"straight\",\"transfer\":\"srgb\"},\n"
         " {\"id\":\"trees\",\"kind\":\"image\",\"path\":\"layers/trees.png\",\"alpha\":\"straight\",\"transfer\":\"srgb\"},\n"
         " {\"id\":\"near_plate\",\"kind\":\"image\",\"path\":\"layers/near_plate.png\",\"transfer\":\"srgb\"}"
      << soundAssets << "\n],\n\"nodes\":[\n"
         " {\"id\":\"sky\",\"geometry\":\"infinite_direction_background\",\"asset_id\":\"sky\"},\n "
      << plane("far", "far_plate", -40, 40, -6, 24, -30, ",\"opaque\":false") << ",\n"
      << " {\"id\":\"mid\",\"geometry\":\"mesh\",\"mesh\":\"layers/trees.glb\",\"asset_id\":\"trees\",\"opaque\":false},\n "
      << plane("near", "near_plate", -0.6, 0.6, -0.3, 0.3, -1.2, ",\"alpha_mask\":\"masks/near_frame.png\",\"opaque\":false") << "\n],\n"
      << "\"motion_file\":\"motion.json\",\n" << (withSound || withRain ? "\"sound_file\":\"sound.json\",\n" : "")
      << "\"quality\":{\"coverage_ratio\":1.0,\"scale_source\":\"authored\",\"approximations\":[\"procedural_motion\"]},\n"
         "\"provenance_file\":\"provenance.json\"\n}\n";
    std::ofstream(staging / "manifest.json") << m.str();
    madoverse::loadPackManifest(staging.string()); // refuse to publish a manifest this code cannot read
    fs::remove_all(root);
    fs::create_directories(root.parent_path());
    fs::rename(staging, root);
    std::cout << root.string() << "\n";
}

std::string plane(const char* id, const char* asset, double x0, double x1, double y0, double y1, double z, const std::string& extra) {
    std::ostringstream o;
    o << "{\"id\":\"" << id << "\",\"geometry\":\"plane\",\"asset_id\":\"" << asset << "\",\"corners_m\":{\"bottom_left\":[" << x0 << ',' << y0 << ','
      << z << "],\"bottom_right\":[" << x1 << ',' << y0 << ',' << z << "],\"top_left\":[" << x0 << ',' << y1 << ',' << z << "]}" << extra << '}';
    return o.str();
}

} // namespace

int main(int argc, char** argv) {
    const std::string which = argc == 3 ? argv[2] : "window_lab";
    if ((argc != 2 && argc != 3) || (which != "window_lab" && which != "motion_lab" && which != "sound_lab" && which != "rain_lab" && which != "all")) {
        std::cerr << "usage: madoverse-make-window-lab LIBRARY_DIR [window_lab|motion_lab|sound_lab|rain_lab|all]   (writes LIBRARY_DIR/<pack>/1/)\n";
        return 1;
    }
    try {
        if (which == "motion_lab" || which == "all") writeMotionLab(argv[1], "motion_lab");
        if (which == "sound_lab" || which == "all") writeMotionLab(argv[1], "sound_lab");
        if (which == "rain_lab" || which == "all") writeMotionLab(argv[1], "rain_lab");
        if (which == "motion_lab" || which == "sound_lab" || which == "rain_lab") return 0;
        const fs::path root = fs::path(argv[1]) / "window_lab" / "1";
        const fs::path staging = fs::path(argv[1]) / ".staging" / "window_lab";
        fs::remove_all(staging);
        fs::create_directories(staging / "media");
        fs::create_directories(staging / "layers");
        writeVideo((staging / "media/timecode.mkv").string(), videoFrame);
        writeVideo((staging / "media/timecode_matte.mkv").string(), matteFrame);
        writeAudio(staging / "media/ambience.wav", 4.0);
        writePng(staging / "media/sky.png", skyImage());
        // Mid plate: 1280x480 covering video pixels [-320, -120] .. [960, 360]; silhouettes of
        // posts and round crowns in front of the sky; a water band whose centre shows the video.
        {
            cv::Mat bgr(640, 1280, CV_8UC3, cv::Scalar(60, 110, 70)), shape(640, 1280, CV_8U, cv::Scalar(0)), mask(640, 1280, CV_8U, cv::Scalar(0));
            for (int k = 0; k < 6; ++k) {
                const int x = 120 + k * 210;
                cv::rectangle(shape, {x - 10, 200}, {x + 10, 470}, cv::Scalar(255), cv::FILLED);
                cv::circle(shape, {x, 200}, 70, cv::Scalar(255), cv::FILLED);
                cv::circle(bgr, {x, 200}, 70, cv::Scalar(50 + 15 * k, 140, 60), cv::FILLED);
            }
            cv::rectangle(shape, {0, 360}, {1279, 639}, cv::Scalar(255), cv::FILLED); // the water (fades out at the plate border)
            cv::rectangle(bgr, {0, 360}, {1279, 639}, cv::Scalar(110, 80, 40), cv::FILLED);
            // Dynamic region: where the plate lies over video rows 250..350 (the waves).
            cv::Mat dyn(640, 1280, CV_8U, cv::Scalar(0));
            cv::rectangle(dyn, {360, 370}, {900, 470}, cv::Scalar(255), cv::FILLED);
            cv::GaussianBlur(dyn, mask, cv::Size(0, 0), 8);
            writePng(staging / "layers/mid_plate.png", withSoftAlpha(bgr, shape, 4, 48));
            writePng(staging / "layers/mid_dynamic.png", mask);
        }
        // Near frame: 1200x600 for a 1.2 m x 0.6 m plane; two posts, a beam, colour patches.
        {
            cv::Mat bgr(600, 1200, CV_8UC3, cv::Scalar(40, 60, 90)), shape(600, 1200, CV_8U, cv::Scalar(0));
            cv::rectangle(shape, {40, 40}, {130, 560}, cv::Scalar(255), cv::FILLED);
            cv::rectangle(shape, {1070, 40}, {1160, 560}, cv::Scalar(255), cv::FILLED);
            cv::rectangle(shape, {40, 40}, {1160, 110}, cv::Scalar(255), cv::FILLED);
            const std::vector<cv::Scalar> patches{cv::Scalar(64, 64, 64),    cv::Scalar(128, 128, 128), cv::Scalar(191, 191, 191),
                                                  cv::Scalar(0, 0, 255),     cv::Scalar(0, 255, 0),     cv::Scalar(255, 0, 0)};
            for (size_t i = 0; i < patches.size(); ++i) {
                const int y = 140 + int(i) * 64;
                cv::rectangle(bgr, {55, y}, {115, y + 50}, patches[i], cv::FILLED);
            }
            writePng(staging / "layers/near_frame.png", withSoftAlpha(bgr, shape, 2));
        }
        writeGlbPyramid(staging / "layers/marker.glb");
        std::ofstream(staging / "provenance.json") << "{\"schema_version\":1,\"origin\":\"authored\",\"sources\":[{\"origin\":\"authored\","
                                                      "\"tool\":\"madoverse-make-window-lab\",\"license\":\"same as the repository\"}]}\n";
        std::ostringstream m;
        m << "{\n\"schema_version\":2,\"id\":\"window_lab\",\"version\":1,\"title\":\"window_lab (synthetic reference)\","
             "\"representation\":\"layered_scene_video\",\"depth_level\":\"D2\",\"origin\":\"authored\",\"world_units\":\"meters\",\n"
             "\"T_W_S\":[[1,0,0,0],[0,1,0,0],[0,0,1,0],[0,0,0,1]],\n"
             "\"supported_eye_volume\":{\"min_m\":[-0.2,-0.15,0.6],\"max_m\":[0.2,0.15,1.2]},\n"
             "\"timeline\":{\"duration_ns\":\"4000000000\",\"loop\":true,\"loop_trim_last_frame\":false,\"loop_crossfade_ns\":\"0\"},\n"
             "\"assets\":[\n"
             " {\"id\":\"timecode\",\"kind\":\"video\",\"path\":\"media/timecode.mkv\",\"timeline_offset_ns\":\"0\",\"matrix\":\"bt709\",\"range\":\"limited\",\"color_primaries\":\"bt709\",\"transfer\":\"bt709\"},\n"
             " {\"id\":\"timecode_matte\",\"kind\":\"video\",\"path\":\"media/timecode_matte.mkv\",\"timeline_offset_ns\":\"0\"},\n"
             " {\"id\":\"ambience\",\"kind\":\"audio\",\"path\":\"media/ambience.wav\"},\n"
             " {\"id\":\"sky\",\"kind\":\"image\",\"path\":\"media/sky.png\",\"projection\":\"equirectangular_360x180\",\"transfer\":\"srgb\"},\n"
             " {\"id\":\"mid_plate\",\"kind\":\"image\",\"path\":\"layers/mid_plate.png\",\"alpha\":\"straight\",\"transfer\":\"srgb\"},\n"
             " {\"id\":\"near_frame\",\"kind\":\"image\",\"path\":\"layers/near_frame.png\",\"alpha\":\"straight\",\"transfer\":\"srgb\"}\n"
             "],\n\"nodes\":[\n"
             " {\"id\":\"sky\",\"geometry\":\"infinite_direction_background\",\"asset_id\":\"sky\"},\n "
          << plane("far", "timecode", -6.4, 6.4, -1.8, 5.4, -6.0, ",\"matte_asset_id\":\"timecode_matte\",\"opaque\":false") << ",\n "
          << plane("mid", "mid_plate", -2.4, 2.4, -1.8, 0.6, -2.0,
                   ",\"uv_space\":\"video\",\"uv_rect\":[-320,-120,960,520],\"plate_rect_px\":[-320,-120,960,520],"
                   "\"dynamic_mask\":\"layers/mid_dynamic.png\",\"dynamic_asset_id\":\"timecode\",\"opaque\":false")
          << ",\n "
          << plane("near", "near_frame", -0.6, 0.6, -0.3, 0.3, -0.3, ",\"opaque\":false") << ",\n"
          << " {\"id\":\"marker\",\"geometry\":\"mesh\",\"mesh\":\"layers/marker.glb\"}\n],\n"
             "\"quality\":{\"coverage_ratio\":1.0,\"scale_source\":\"authored\",\"approximations\":[]},\n"
             "\"provenance_file\":\"provenance.json\"\n}\n";
        std::ofstream(staging / "manifest.json") << m.str();
        madoverse::loadPackManifest(staging.string()); // refuse to publish a manifest this code cannot read
        fs::remove_all(root);
        fs::create_directories(root.parent_path());
        fs::rename(staging, root); // the library only ever sees complete versions (SPEC 7.2)
        std::cout << root.string() << "\n";
    } catch (const std::exception& e) {
        std::cerr << "madoverse-make-window-lab: " << e.what() << "\n";
        return 1;
    }
    return 0;
}
