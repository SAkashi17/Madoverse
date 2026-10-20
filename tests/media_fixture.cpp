#include "media_fixture.hpp"

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/channel_layout.h>
#include <libavutil/display.h>
#include <libavutil/opt.h>
}

#include <cmath>
#include <map>
#include <stdexcept>

namespace madoverse::fixture {
namespace {

void check(int code, const char* what) {
    if (code < 0) {
        char text[256];
        av_strerror(code, text, sizeof(text));
        throw std::runtime_error(std::string(what) + ": " + text);
    }
}

constexpr int kBlock = 16;

struct Yuv {
    double y, cb, cr;
};

// R'G'B' to Y'CbCr with Kr/Kb of BT.709 (0.2126/0.0722) or BT.601 (0.299/0.114).
Yuv toYuv(const std::array<double, 3>& rgb, bool bt601 = false) {
    const double kr = bt601 ? 0.299 : 0.2126, kb = bt601 ? 0.114 : 0.0722, kg = 1 - kr - kb;
    const double y = kr * rgb[0] + kg * rgb[1] + kb * rgb[2];
    return {y, (rgb[2] - y) / (2 * (1 - kb)), (rgb[0] - y) / (2 * (1 - kr))};
}

uint8_t clamp8(double v) { return uint8_t(std::lround(std::clamp(v, 0.0, 255.0))); }

} // namespace

double backgroundLevel(int index);
std::vector<Patch> patches(int width, int height);

namespace {

// R'G'B' of the pattern at a pixel (top-left origin).
std::array<double, 3> pattern(int x, int y, int width, int height, int index) {
    if (y < kBlock && x >= kBlock && x < kBlock * 13) { // frame code: bit 0 at the left
        const int bit = (x - kBlock) / kBlock;
        const bool on = (index >> bit) & 1;
        return on ? std::array<double, 3>{1, 1, 1} : std::array<double, 3>{0, 0, 0};
    }
    if (x < kBlock && y < kBlock) return {1, 0, 0}; // orientation marker, top left
    for (const auto& p : patches(width, height))
        if (x >= p.x && x < p.x + p.w && y >= p.y && y < p.y + p.h) return p.rgb;
    const double level = backgroundLevel(index);
    return {level, level, level};
}

} // namespace

double backgroundLevel(int index) { return 0.2 + 0.04 * (index % 16); }

std::vector<Patch> patches(int width, int height) {
    const int size = 32, y = height - 2 * size;
    const std::vector<std::array<double, 3>> colours{{0.25, 0.25, 0.25}, {0.5, 0.5, 0.5}, {0.75, 0.75, 0.75}, {1, 0, 0}, {0, 1, 0}, {0, 0, 1}};
    std::vector<Patch> out;
    for (size_t i = 0; i < colours.size(); ++i) {
        const int x = size + int(i) * (size + 16);
        if (x + size <= width) out.push_back({x, y, size, size, colours[i]});
    }
    return out;
}

int readFrameCode(const uint8_t* rgba, int width, int height) {
    if (width < kBlock * 13 || height < kBlock) return -1;
    int code = 0;
    for (int bit = 0; bit < 12; ++bit) {
        const int x = kBlock + bit * kBlock + kBlock / 2, y = kBlock / 2;
        const uint8_t* p = rgba + (size_t(y) * width + x) * 4;
        const int lum = (p[0] + p[1] + p[2]) / 3;
        if (lum > 160) code |= 1 << bit;
        else if (lum > 90) return -1; // neither black nor white: not the pattern
    }
    return code;
}

WrittenVideo writeVideo(const VideoSpec& s) {
    AVFormatContext* oc = nullptr;
    check(avformat_alloc_output_context2(&oc, nullptr, nullptr, s.path.c_str()), "output context");
    const AVCodec* codec = avcodec_find_encoder(AV_CODEC_ID_MPEG4);
    if (!codec) throw std::runtime_error("mpeg4 encoder missing");
    AVStream* stream = avformat_new_stream(oc, nullptr);
    AVCodecContext* c = avcodec_alloc_context3(codec);
    c->width = s.width;
    c->height = s.height;
    c->pix_fmt = AV_PIX_FMT_YUV420P;
    c->time_base = {1, s.timeBaseDen};
    c->framerate = {s.fpsNum, s.fpsDen};
    c->gop_size = 12;
    c->max_b_frames = s.maxBFrames;
    c->flags |= AV_CODEC_FLAG_QSCALE;
    c->global_quality = FF_QP2LAMBDA * 2;
    c->sample_aspect_ratio = {s.sarNum, s.sarDen};
    c->color_range = s.fullRange ? AVCOL_RANGE_JPEG : AVCOL_RANGE_MPEG;
    c->colorspace = s.bt601 ? AVCOL_SPC_SMPTE170M : AVCOL_SPC_BT709;
    c->color_primaries = AVCOL_PRI_BT709;
    c->color_trc = AVCOL_TRC_BT709;
    if (oc->oformat->flags & AVFMT_GLOBALHEADER) c->flags |= AV_CODEC_FLAG_GLOBAL_HEADER;
    check(avcodec_open2(c, codec, nullptr), "open encoder");
    check(avcodec_parameters_from_context(stream->codecpar, c), "codec parameters");
    stream->time_base = c->time_base;
    stream->sample_aspect_ratio = c->sample_aspect_ratio;
    if (s.rotationDegrees) {
        AVPacketSideData* sd = av_packet_side_data_new(&stream->codecpar->coded_side_data, &stream->codecpar->nb_coded_side_data,
                                                       AV_PKT_DATA_DISPLAYMATRIX, sizeof(int32_t) * 9, 0);
        if (!sd) throw std::runtime_error("display matrix side data");
        // av_display_rotation_set(m, a) describes a clockwise rotation by a for display (ffmpeg's
        // autorotate then applies transpose=clock for 90); av_display_rotation_get returns -a.
        av_display_rotation_set(reinterpret_cast<int32_t*>(sd->data), double(s.rotationDegrees));
    }
    check(avio_open(&oc->pb, s.path.c_str(), AVIO_FLAG_WRITE), "open output");
    check(avformat_write_header(oc, nullptr), "write header");
    AVFrame* frame = av_frame_alloc();
    frame->format = c->pix_fmt;
    frame->width = s.width;
    frame->height = s.height;
    check(av_frame_get_buffer(frame, 0), "frame buffer");
    AVPacket* packet = av_packet_alloc();
    std::map<int64_t, int64_t> durationOf; // pts -> duration in the encoder time base
    auto drain = [&] {
        for (;;) {
            const int r = avcodec_receive_packet(c, packet);
            if (r == AVERROR(EAGAIN) || r == AVERROR_EOF) return;
            check(r, "receive packet");
            // The mpeg4 encoder leaves durations empty with B-frames; a real file carries them.
            if (packet->duration <= 0 && durationOf.count(packet->pts)) packet->duration = durationOf[packet->pts];
            av_packet_rescale_ts(packet, c->time_base, stream->time_base);
            packet->stream_index = stream->index;
            check(av_interleaved_write_frame(oc, packet), "write packet");
        }
    };
    // Frame times in ticks of 1/timeBaseDen: per-frame durations (VFR) or i * fpsDen / fpsNum s.
    std::vector<int64_t> ticks{0};
    for (int i = 0; i < s.frames; ++i) {
        if (!s.durationsMs.empty())
            ticks.push_back(ticks.back() + int64_t(s.durationsMs[size_t(i) % s.durationsMs.size()]) * s.timeBaseDen / 1000);
        else
            ticks.push_back(int64_t(std::llround(double(i + 1) * s.timeBaseDen * s.fpsDen / s.fpsNum)));
    }
    const int64_t first = s.firstPtsMs * s.timeBaseDen / 1000;
    auto toNs = [&](int64_t t) { return (t * 1'000'000'000 + s.timeBaseDen / 2) / s.timeBaseDen; };
    WrittenVideo written;
    const double yScale = s.fullRange ? 255 : 219, yOffset = s.fullRange ? 0 : 16, cScale = s.fullRange ? 255 : 224;
    for (int i = 0; i < s.frames; ++i) {
        check(av_frame_make_writable(frame), "writable frame");
        for (int y = 0; y < s.height; ++y)
            for (int x = 0; x < s.width; ++x) {
                const auto rgb = s.uniform ? s.uniformColour : pattern(x, y, s.width, s.height, i);
                frame->data[0][y * frame->linesize[0] + x] = clamp8(yOffset + yScale * toYuv(rgb, s.bt601).y);
            }
        for (int y = 0; y < s.height / 2; ++y)
            for (int x = 0; x < s.width / 2; ++x) {
                const auto rgb = s.uniform ? s.uniformColour : pattern(2 * x, 2 * y, s.width, s.height, i);
                const Yuv v = toYuv(rgb, s.bt601);
                frame->data[1][y * frame->linesize[1] + x] = clamp8(128 + cScale * v.cb);
                frame->data[2][y * frame->linesize[2] + x] = clamp8(128 + cScale * v.cr);
            }
        frame->pts = first + ticks[size_t(i)];
        frame->duration = ticks[size_t(i) + 1] - ticks[size_t(i)];
        if (s.writeDurations) durationOf[frame->pts] = frame->duration;
        written.startsNs.push_back(toNs(ticks[size_t(i)]));
        check(avcodec_send_frame(c, frame), "send frame");
        drain();
    }
    written.endNs = toNs(ticks.back());
    check(avcodec_send_frame(c, nullptr), "flush");
    drain();
    check(av_write_trailer(oc), "trailer");
    av_packet_free(&packet);
    av_frame_free(&frame);
    avcodec_free_context(&c);
    avio_closep(&oc->pb);
    avformat_free_context(oc);
    return written;
}

void writeAudio(const AudioSpec& s) {
    AVFormatContext* oc = nullptr;
    check(avformat_alloc_output_context2(&oc, nullptr, nullptr, s.path.c_str()), "audio output context");
    const bool wav = s.path.size() > 4 && s.path.substr(s.path.size() - 4) == ".wav";
    const AVCodec* codec = avcodec_find_encoder(wav ? AV_CODEC_ID_PCM_S16LE : AV_CODEC_ID_AAC);
    if (!codec) throw std::runtime_error("audio encoder missing");
    AVStream* stream = avformat_new_stream(oc, nullptr);
    AVCodecContext* c = avcodec_alloc_context3(codec);
    c->sample_rate = s.sampleRate;
    c->sample_fmt = wav ? AV_SAMPLE_FMT_S16 : AV_SAMPLE_FMT_FLTP;
    av_channel_layout_default(&c->ch_layout, s.channels);
    c->bit_rate = 192000;
    c->time_base = {1, s.sampleRate};
    if (oc->oformat->flags & AVFMT_GLOBALHEADER) c->flags |= AV_CODEC_FLAG_GLOBAL_HEADER;
    check(avcodec_open2(c, codec, nullptr), "open audio encoder");
    check(avcodec_parameters_from_context(stream->codecpar, c), "audio parameters");
    stream->time_base = c->time_base;
    check(avio_open(&oc->pb, s.path.c_str(), AVIO_FLAG_WRITE), "open audio output");
    check(avformat_write_header(oc, nullptr), "audio header");
    const int frameSize = c->frame_size > 0 ? c->frame_size : 1024;
    AVFrame* frame = av_frame_alloc();
    frame->format = c->sample_fmt;
    frame->nb_samples = frameSize;
    av_channel_layout_copy(&frame->ch_layout, &c->ch_layout);
    frame->sample_rate = c->sample_rate;
    check(av_frame_get_buffer(frame, 0), "audio buffer");
    AVPacket* packet = av_packet_alloc();
    auto drain = [&] {
        for (;;) {
            const int r = avcodec_receive_packet(c, packet);
            if (r == AVERROR(EAGAIN) || r == AVERROR_EOF) return;
            check(r, "receive audio packet");
            av_packet_rescale_ts(packet, c->time_base, stream->time_base);
            packet->stream_index = stream->index;
            check(av_interleaved_write_frame(oc, packet), "write audio packet");
        }
    };
    const int64_t total = int64_t(std::llround(s.seconds * s.sampleRate));
    for (int64_t start = 0; start < total; start += frameSize) {
        check(av_frame_make_writable(frame), "writable audio");
        const int n = int(std::min<int64_t>(frameSize, total - start));
        frame->nb_samples = n;
        for (int i = 0; i < n; ++i) {
            const double v = 0.25 * std::sin(2 * M_PI * s.toneHz * double(start + i) / s.sampleRate);
            for (int ch = 0; ch < s.channels; ++ch) {
                if (wav) reinterpret_cast<int16_t*>(frame->data[0])[i * s.channels + ch] = int16_t(std::lround(v * 32767));
                else reinterpret_cast<float*>(frame->data[ch])[i] = float(v);
            }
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

} // namespace madoverse::fixture
