// I3 normalisation (SPEC 5.0): segment, constant frame rate, loop seam crossfade, optional
// stabilisation, H.264 through libavcodec (libx264) and a 48 kHz WAV. No ffmpeg command.
#include "madoverse/import.hpp"

#include "madoverse/audio.hpp"
#include "madoverse/http.hpp"
#include "madoverse/media_time.hpp"
#include "madoverse/video.hpp"

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/opt.h>
#include <libswscale/swscale.h>
}

#include <opencv2/calib3d.hpp>
#include <opencv2/imgproc.hpp>
#include <opencv2/video/tracking.hpp>
#include "portal/opencv_compat.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <sstream>
#include <stdexcept>

namespace madoverse {
namespace fs = std::filesystem;
namespace {

constexpr double kPi = 3.14159265358979323846;

void check(int code, const std::string& what) {
    if (code < 0) {
        char text[256];
        av_strerror(code, text, sizeof(text));
        throw std::runtime_error(what + ": " + text);
    }
}

// Whether the source has audio, and where its audio starts (ns on the container clock).
bool audioStart(const std::string& path, int64_t& firstAudioNs) {
    AVFormatContext* f = nullptr;
    check(avformat_open_input(&f, path.c_str(), nullptr, nullptr), "cannot open " + path);
    struct Close {
        AVFormatContext** f;
        ~Close() { avformat_close_input(f); }
    } close{&f};
    check(avformat_find_stream_info(f, nullptr), "cannot read " + path);
    const int a = av_find_best_stream(f, AVMEDIA_TYPE_AUDIO, -1, -1, nullptr, 0);
    firstAudioNs = 0;
    if (a < 0) return false;
    if (f->streams[a]->start_time != AV_NOPTS_VALUE)
        firstAudioNs = rescaleToNs(f->streams[a]->start_time, f->streams[a]->time_base.num, f->streams[a]->time_base.den);
    return true;
}

// Sample-and-hold over a FrameReader: the frame shown at a time on the source timeline.
class Sampler {
public:
    Sampler(const std::string& path, int w, int h) : reader_(path, w, h) {}
    const cv::Mat& at(int64_t t) {
        if (current_.empty() && !reader_.next(current_, currentT_)) throw std::runtime_error("no frames");
        for (;;) {
            if (next_.empty() && !ended_) {
                if (!reader_.next(next_, nextT_)) ended_ = true;
            }
            if (ended_ || nextT_ > t + 1'000'000) break; // 1 ms tolerance for rounded timestamps
            std::swap(current_, next_);
            currentT_ = nextT_;
            next_.release();
        }
        if (ended_ && t > currentT_ + 200'000'000) pastEnd_ = true;
        return current_;
    }
    bool pastEnd() const { return pastEnd_; }
private:
    FrameReader reader_;
    cv::Mat current_, next_;
    int64_t currentT_ = 0, nextT_ = 0;
    bool ended_ = false, pastEnd_ = false;
};

// Warps frames onto the first one (global similarity transform from the static majority).
class Stabilizer {
public:
    Stabilizer(int w, int h) : w_(w), h_(h) {}
    cv::Mat apply(const cv::Mat& frame) {
        const double scale = 480.0 / w_;
        cv::Mat grey;
        cv::cvtColor(frame, grey, cv::COLOR_BGR2GRAY);
        cv::resize(grey, grey, {480, std::max(2, int(std::lround(h_ * scale)))}, 0, 0, cv::INTER_AREA);
        cv::Mat toReference = cv::Mat::eye(2, 3, CV_64F);
        if (reference_.empty()) {
            reference_ = grey.clone();
            cv::goodFeaturesToTrack(reference_, points_, 400, 0.01, 8);
        } else if (points_.size() >= 12) {
            std::vector<cv::Point2f> moved;
            std::vector<uchar> status;
            std::vector<float> err;
            cv::calcOpticalFlowPyrLK(reference_, grey, points_, moved, status, err);
            std::vector<cv::Point2f> a, b;
            for (size_t i = 0; i < moved.size(); ++i)
                if (status[i]) {
                    a.push_back(moved[i]);
                    b.push_back(points_[i]);
                }
            if (a.size() >= 12) {
                const cv::Mat m = cv::estimateAffinePartial2D(a, b, cv::noArray(), cv::RANSAC, 1.0);
                if (!m.empty()) toReference = m;
            }
        }
        // To output pixels, then the 2 % crop around the centre.
        toReference.at<double>(0, 2) /= scale;
        toReference.at<double>(1, 2) /= scale;
        maxShift = std::max({maxShift, std::abs(toReference.at<double>(0, 2)), std::abs(toReference.at<double>(1, 2))});
        const double zoom = 1 / (1 - 2 * kCrop);
        cv::Mat crop(cv::Matx33d(zoom, 0, w_ / 2.0 * (1 - zoom), 0, zoom, h_ / 2.0 * (1 - zoom), 0, 0, 1));
        cv::Mat full = cv::Mat::eye(3, 3, CV_64F);
        toReference.copyTo(full(cv::Rect(0, 0, 3, 2)));
        const cv::Mat m = (crop * full)(cv::Rect(0, 0, 3, 2));
        cv::Mat out;
        cv::warpAffine(frame, out, m, frame.size(), cv::INTER_LINEAR, cv::BORDER_REPLICATE);
        return out;
    }
    static constexpr double kCrop = 0.02;
    double maxShift = 0;
private:
    int w_, h_;
    cv::Mat reference_;
    std::vector<cv::Point2f> points_;
};

class H264Writer {
public:
    H264Writer(const std::string& path, int w, int h, AVRational fps, int crf, const std::string& preset) : fps_(fps) {
        check(avformat_alloc_output_context2(&oc_, nullptr, "mp4", path.c_str()), "output context");
        const AVCodec* codec = avcodec_find_encoder_by_name("libx264");
        if (!codec) throw std::runtime_error("libavcodec has no libx264 encoder");
        stream_ = avformat_new_stream(oc_, nullptr);
        c_ = avcodec_alloc_context3(codec);
        c_->width = w;
        c_->height = h;
        c_->pix_fmt = AV_PIX_FMT_YUV420P;
        c_->time_base = av_inv_q(fps);
        c_->framerate = fps;
        const int gop = std::max(1, int(std::lround(av_q2d(fps))));
        c_->gop_size = gop;
        c_->keyint_min = gop;
        c_->sample_aspect_ratio = {1, 1};
        c_->color_range = AVCOL_RANGE_MPEG;
        c_->colorspace = AVCOL_SPC_BT709;
        c_->color_primaries = AVCOL_PRI_BT709;
        c_->color_trc = AVCOL_TRC_BT709;
        if (oc_->oformat->flags & AVFMT_GLOBALHEADER) c_->flags |= AV_CODEC_FLAG_GLOBAL_HEADER;
        AVDictionary* opts = nullptr;
        av_dict_set(&opts, "profile", "high", 0);
        av_dict_set(&opts, "preset", preset.c_str(), 0);
        av_dict_set(&opts, "crf", std::to_string(crf).c_str(), 0);
        // A key frame exactly every second, none in between (seeks and loops land on them).
        av_dict_set(&opts, "x264-params", ("keyint=" + std::to_string(gop) + ":min-keyint=" + std::to_string(gop) + ":scenecut=0").c_str(), 0);
        const int opened = avcodec_open2(c_, codec, &opts);
        av_dict_free(&opts);
        check(opened, "open libx264");
        check(avcodec_parameters_from_context(stream_->codecpar, c_), "codec parameters");
        stream_->time_base = c_->time_base;
        stream_->avg_frame_rate = fps;
        check(avio_open(&oc_->pb, path.c_str(), AVIO_FLAG_WRITE), "open " + path);
        AVDictionary* mux = nullptr;
        av_dict_set(&mux, "movflags", "+faststart", 0);
        const int header = avformat_write_header(oc_, &mux);
        av_dict_free(&mux);
        check(header, "write header");
        frame_ = av_frame_alloc();
        frame_->format = c_->pix_fmt;
        frame_->width = w;
        frame_->height = h;
        check(av_frame_get_buffer(frame_, 0), "frame buffer");
        packet_ = av_packet_alloc();
        sws_ = sws_getContext(w, h, AV_PIX_FMT_BGR24, w, h, AV_PIX_FMT_YUV420P, SWS_BICUBIC | SWS_ACCURATE_RND | SWS_FULL_CHR_H_INP, nullptr, nullptr, nullptr);
        // Full-range BGR to BT.709 limited range.
        sws_setColorspaceDetails(sws_, sws_getCoefficients(SWS_CS_ITU709), 1, sws_getCoefficients(SWS_CS_ITU709), 0, 0, 1 << 16, 1 << 16);
    }
    ~H264Writer() {
        sws_freeContext(sws_);
        av_packet_free(&packet_);
        av_frame_free(&frame_);
        avcodec_free_context(&c_);
        if (oc_) {
            if (oc_->pb) avio_closep(&oc_->pb);
            avformat_free_context(oc_);
        }
    }
    void write(const cv::Mat& bgr) {
        check(av_frame_make_writable(frame_), "writable frame");
        const uint8_t* src[4] = {bgr.data, nullptr, nullptr, nullptr};
        const int stride[4] = {int(bgr.step), 0, 0, 0};
        sws_scale(sws_, src, stride, 0, bgr.rows, frame_->data, frame_->linesize);
        frame_->pts = next_++;
        frame_->duration = 1;
        check(avcodec_send_frame(c_, frame_), "send frame");
        drain();
    }
    void finish() {
        check(avcodec_send_frame(c_, nullptr), "flush");
        drain();
        check(av_write_trailer(oc_), "trailer");
    }
private:
    void drain() {
        for (;;) {
            const int r = avcodec_receive_packet(c_, packet_);
            if (r == AVERROR(EAGAIN) || r == AVERROR_EOF) return;
            check(r, "receive packet");
            if (packet_->duration <= 0) packet_->duration = 1; // the last frame's duration is the clip's end
            av_packet_rescale_ts(packet_, c_->time_base, stream_->time_base);
            packet_->stream_index = stream_->index;
            check(av_interleaved_write_frame(oc_, packet_), "write packet");
        }
    }
    AVRational fps_;
    AVFormatContext* oc_ = nullptr;
    AVStream* stream_ = nullptr;
    AVCodecContext* c_ = nullptr;
    AVFrame* frame_ = nullptr;
    AVPacket* packet_ = nullptr;
    SwsContext* sws_ = nullptr;
    int64_t next_ = 0;
};

void writeWav(const std::string& path, const std::vector<float>& stereo) {
    std::ofstream out(path, std::ios::binary);
    auto u32 = [&](uint32_t v) { out.write(reinterpret_cast<const char*>(&v), 4); };
    auto u16 = [&](uint16_t v) { out.write(reinterpret_cast<const char*>(&v), 2); };
    const uint32_t bytes = uint32_t(stereo.size() * 2);
    out.write("RIFF", 4);
    u32(36 + bytes);
    out.write("WAVEfmt ", 8);
    u32(16);
    u16(1);
    u16(2);
    u32(48000);
    u32(48000 * 4);
    u16(4);
    u16(16);
    out.write("data", 4);
    u32(bytes);
    std::vector<int16_t> pcm(stereo.size());
    for (size_t i = 0; i < stereo.size(); ++i) pcm[i] = int16_t(std::lround(std::clamp(stereo[i], -1.0f, 1.0f) * 32767));
    out.write(reinterpret_cast<const char*>(pcm.data()), std::streamsize(pcm.size() * 2));
    if (!out) throw std::runtime_error("cannot write " + path);
}

cv::Mat smallGrey(const cv::Mat& bgr) {
    cv::Mat g;
    cv::cvtColor(bgr, g, cv::COLOR_BGR2GRAY);
    cv::resize(g, g, {160, std::max(2, int(std::lround(160.0 * bgr.rows / bgr.cols)))}, 0, 0, cv::INTER_AREA);
    return g;
}

} // namespace

NormalizeReport normalizeClip(const NormalizeOptions& o) {
    using clock = std::chrono::steady_clock;
    const auto t0 = clock::now();
    NormalizeReport report;
    if (o.outputPath.empty() || fs::exists(o.outputPath)) throw std::invalid_argument("output must be a new file: " + o.outputPath);
    if (o.crossfadeNs != 0 && (o.crossfadeNs < 500'000'000 || o.crossfadeNs > 2'000'000'000)) throw std::invalid_argument("crossfade must be 0 or 0.5..2 s");
    if (o.stabilize && o.equirectangular) throw std::invalid_argument("360x180 clips are not stabilised");
    if (o.longEdge < 64) throw std::invalid_argument("long edge too small");
    // ultrafast and superfast leave out CABAC and 8x8 transforms and come out Baseline, not High.
    const std::vector<std::string> presets = {"veryfast", "faster", "fast", "medium", "slow", "slower", "veryslow"};
    if (std::find(presets.begin(), presets.end(), o.preset) == presets.end()) throw std::invalid_argument("preset must be veryfast..veryslow (High profile)");
    const VideoInfo info = probeVideo(o.inputPath);
    int64_t firstAudioNs = 0;
    const bool hasAudio = audioStart(o.inputPath, firstAudioNs);
    AVRational fps{0, 1};
    // Displayed size (rotation and sample aspect applied) and the nominal rate.
    int srcW = 0, srcH = 0;
    {
        FrameReader displayed(o.inputPath);
        srcW = displayed.width();
        srcH = displayed.height();
        const auto rate = displayed.nominalRate();
        fps = {rate[0], rate[1]};
    }
    if (fps.num <= 0) throw std::runtime_error("no frame rate in " + o.inputPath);
    // The source timeline starts at the first video frame (smallest PTS), as in the Window.
    const int64_t firstVideoNs = rescaleToNs(info.firstPts, info.timeBaseNum, info.timeBaseDen);
    report.fpsNum = fps.num;
    report.fpsDen = fps.den;
    const int64_t end = o.endNs > 0 ? std::min(o.endNs, info.endNs) : info.endNs;
    if (o.startNs < 0 || end - o.startNs <= 0) throw std::invalid_argument("empty segment");
    // Frame k of the output shows the source at start + k / fps.
    auto timeOf = [&](int64_t k) { return o.startNs + rescaleToNs(k, fps.den, fps.num); };
    // Whole frames in the segment; a container's millisecond rounding (3.999 s for 96 frames at
    // 24 fps) does not cost a frame.
    const double frameCount = double(end - o.startNs) * fps.num / fps.den / 1e9;
    const int64_t segmentFrames = int64_t(frameCount - std::floor(frameCount) > 0.9 ? std::ceil(frameCount) : std::floor(frameCount + 1e-6));
    report.crossfadeFrames = int(std::lround(double(o.crossfadeNs) * fps.num / fps.den / 1e9));
    report.frames = segmentFrames - report.crossfadeFrames;
    if (report.frames < 2 * std::max(1, report.crossfadeFrames)) throw std::invalid_argument("segment too short for the crossfade");
    report.durationNs = rescaleToNs(report.frames, fps.den, fps.num);

    // Output size: even, the long edge at most longEdge; 360x180 exactly 2:1.

    int w = srcW, h = srcH;
    if (o.equirectangular) {
        w = std::min(srcW, o.longEdge) & ~3;
        h = w / 2;
    } else if (w >= h) {
        w = std::min(w, o.longEdge) & ~1;
        h = std::max(2, int(std::lround(double(w) * srcH / srcW)) & ~1);
    } else {
        h = std::min(h, o.longEdge) & ~1;
        w = std::max(2, int(std::lround(double(h) * srcW / srcH)) & ~1);
    }
    report.width = w;
    report.height = h;

    Sampler head(o.inputPath, w, h);
    std::unique_ptr<Sampler> tail;
    if (report.crossfadeFrames > 0) tail = std::make_unique<Sampler>(o.inputPath, w, h);
    std::unique_ptr<Stabilizer> stabilizer;
    if (o.stabilize) {
        stabilizer = std::make_unique<Stabilizer>(w, h);
        report.fovScale = 1 - 2 * Stabilizer::kCrop;
    }
    auto prepare = [&](const cv::Mat& f) { return stabilizer ? stabilizer->apply(f) : f.clone(); };
    H264Writer writer(o.outputPath, w, h, fps, o.crf, o.preset);
    cv::Mat firstGrey, lastGrey;
    for (int64_t k = 0; k < report.frames; ++k) {
        cv::Mat out = prepare(head.at(timeOf(k)));
        if (k < report.crossfadeFrames) {
            // The tail continues from the clip's last frame and gives way to the head.
            const cv::Mat t = prepare(tail->at(timeOf(report.frames + k)));
            const double wHead = (k + 0.5) / report.crossfadeFrames;
            cv::addWeighted(out, wHead, t, 1 - wHead, 0, out);
        }
        if (k == 0) firstGrey = smallGrey(out);
        if (k == report.frames - 1) lastGrey = smallGrey(out);
        writer.write(out);
    }
    writer.finish();
    if (head.pastEnd() || (tail && tail->pastEnd())) report.warnings.push_back("the source ended before the segment; its last frame was held");
    if (stabilizer) {
        report.stabilizeMaxShiftPx = stabilizer->maxShift;
        if (stabilizer->maxShift > Stabilizer::kCrop * std::min(w, h))
            report.warnings.push_back("stabilisation needed more than the 2 % crop; the border shows repeated edge pixels");
    }
    report.seamSsim = frameSsim(lastGrey, firstGrey);
    report.timingsMs["video"] = std::chrono::duration<double, std::milli>(clock::now() - t0).count();

    // Audio: the same segment at 48 kHz, exactly as long as the clip, the seam crossfaded.
    if (!o.audioOutputPath.empty() && hasAudio) {
        const auto ta = clock::now();
        const AudioClip clip = loadAudioClip(o.inputPath, 48000, 3ull << 30);
        report.audioSamples = int64_t(std::llround(double(report.durationNs) * 48000 / 1e9));
        // Source sample of a source-timeline time (time 0 = the first video frame).
        const int64_t offset = int64_t(std::llround(double(firstVideoNs - firstAudioNs) * 48000 / 1e9));
        const int64_t startSample = int64_t(std::llround(double(o.startNs) * 48000 / 1e9)) + offset;
        auto sample = [&](int64_t i, int ch) -> float {
            return i >= 0 && i < clip.frames() ? clip.samples[size_t(i) * 2 + size_t(ch)] : 0.0f;
        };
        const int64_t fade = report.crossfadeFrames > 0 ? int64_t(std::llround(double(o.crossfadeNs) * 48000 / 1e9)) : 480;
        std::vector<float> out(size_t(report.audioSamples) * 2);
        bool missing = false;
        for (int64_t i = 0; i < report.audioSamples; ++i)
            for (int ch = 0; ch < 2; ++ch) {
                const int64_t si = startSample + i;
                float v = sample(si, ch);
                if (si < 0 || si >= clip.frames()) missing = true;
                if (i < fade) {
                    // Equal power: the head rises as sin, the tail (continuing the end) falls as cos.
                    const double x = (i + 0.5) / fade * kPi / 2;
                    const int64_t ti = startSample + report.audioSamples + i;
                    if (ti >= clip.frames()) missing = true;
                    v = float(v * std::sin(x) + sample(ti, ch) * std::cos(x));
                }
                out[size_t(i) * 2 + size_t(ch)] = v;
            }
        if (missing) report.warnings.push_back("the source audio does not cover the whole segment; silence was used");
        writeWav(o.audioOutputPath, out);
        report.timingsMs["audio"] = std::chrono::duration<double, std::milli>(clock::now() - ta).count();
    }
    return report;
}

std::string normalizeJson(const NormalizeReport& r) {
    std::ostringstream o;
    o << std::setprecision(8) << "{\"width\":" << r.width << ",\"height\":" << r.height << ",\"fps\":[" << r.fpsNum << ',' << r.fpsDen << "],\"frames\":" << r.frames
      << ",\"duration_ns\":\"" << r.durationNs << "\",\"audio_samples\":" << r.audioSamples << ",\"crossfade_frames\":" << r.crossfadeFrames
      << ",\"seam_ssim\":" << r.seamSsim << ",\"stabilize_max_shift_px\":" << r.stabilizeMaxShiftPx << ",\"fov_scale\":" << r.fovScale << ",\"timings_ms\":{";
    bool first = true;
    for (const auto& [k, v] : r.timingsMs) {
        o << (first ? "" : ",") << jsonQuote(k) << ':' << v;
        first = false;
    }
    o << "},\"warnings\":[";
    for (size_t i = 0; i < r.warnings.size(); ++i) o << (i ? "," : "") << jsonQuote(r.warnings[i]);
    o << "]}";
    return o.str();
}

} // namespace madoverse
