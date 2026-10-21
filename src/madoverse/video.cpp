#include "madoverse/video.hpp"

#include "madoverse/media_time.hpp"

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/display.h>
#include <libavutil/pixdesc.h>
#include <libswscale/swscale.h>
}

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <thread>

namespace madoverse {
namespace {

std::atomic<int> gLiveDecoders{0};

std::string avError(int code) {
    char text[256];
    av_strerror(code, text, sizeof(text));
    return text;
}

void check(int code, const std::string& what) {
    if (code < 0) throw std::runtime_error(what + ": " + avError(code));
}

std::string nameOr(const char* name) { return name ? name : "unspecified"; }

struct Input {
    AVFormatContext* format = nullptr;
    AVCodecContext* decoder = nullptr;
    int stream = -1;
    Input() = default;
    Input(const Input&) = delete;
    Input& operator=(const Input&) = delete;
    ~Input() {
        if (decoder) avcodec_free_context(&decoder);
        if (format) avformat_close_input(&format);
    }
    AVStream* st() const { return format->streams[stream]; }
};

void openInput(Input& in, const std::string& path, bool withDecoder, int threads) {
    check(avformat_open_input(&in.format, path.c_str(), nullptr, nullptr), "cannot open video " + path);
    check(avformat_find_stream_info(in.format, nullptr), "cannot read stream information of " + path);
    const AVCodec* codec = nullptr;
    in.stream = av_find_best_stream(in.format, AVMEDIA_TYPE_VIDEO, -1, -1, &codec, 0);
    check(in.stream, "no video stream in " + path);
    if (!withDecoder) return;
    if (!codec) throw std::runtime_error("no decoder for the video stream of " + path);
    in.decoder = avcodec_alloc_context3(codec);
    if (!in.decoder) throw std::runtime_error("cannot allocate a decoder");
    check(avcodec_parameters_to_context(in.decoder, in.st()->codecpar), "decoder parameters");
    in.decoder->pkt_timebase = in.st()->time_base;
    in.decoder->thread_count = std::max(1, threads);
    check(avcodec_open2(in.decoder, codec, nullptr), "cannot open the decoder for " + path);
}

int64_t median(std::vector<int64_t> v) {
    if (v.empty()) return 0;
    std::nth_element(v.begin(), v.begin() + v.size() / 2, v.end());
    return v[v.size() / 2];
}

// Colour handling decided once per asset from the stream tags (SPEC 12.3).
struct ColourChoice {
    int swsMatrix = SWS_CS_ITU709;
    bool fullRange = false;
};

ColourChoice chooseColour(VideoInfo& info, const AVCodecParameters* par) {
    ColourChoice c;
    info.matrix = nameOr(av_color_space_name(par->color_space));
    info.range = nameOr(av_color_range_name(par->color_range));
    info.primaries = nameOr(av_color_primaries_name(par->color_primaries));
    info.transfer = nameOr(av_color_transfer_name(par->color_trc));
    switch (par->color_space) {
    case AVCOL_SPC_BT709: c.swsMatrix = SWS_CS_ITU709; info.matrixUsed = "bt709"; break;
    case AVCOL_SPC_BT470BG:
    case AVCOL_SPC_SMPTE170M: c.swsMatrix = SWS_CS_ITU601; info.matrixUsed = "bt601"; break;
    case AVCOL_SPC_SMPTE240M: c.swsMatrix = SWS_CS_SMPTE240M; info.matrixUsed = "smpte240m"; break;
    case AVCOL_SPC_FCC: c.swsMatrix = SWS_CS_FCC; info.matrixUsed = "fcc"; break;
    case AVCOL_SPC_BT2020_NCL:
    case AVCOL_SPC_BT2020_CL: c.swsMatrix = SWS_CS_BT2020; info.matrixUsed = "bt2020nc"; break;
    default:
        c.swsMatrix = info.height >= 720 ? SWS_CS_ITU709 : SWS_CS_ITU601;
        info.matrixUsed = info.height >= 720 ? "bt709" : "bt601";
        info.warnings.push_back("YUV matrix not tagged: assumed " + info.matrixUsed + " from the picture height");
    }
    const auto fmt = AVPixelFormat(par->format);
    const bool jpegFormat = fmt == AV_PIX_FMT_YUVJ420P || fmt == AV_PIX_FMT_YUVJ422P || fmt == AV_PIX_FMT_YUVJ444P;
    if (par->color_range == AVCOL_RANGE_JPEG || jpegFormat) c.fullRange = true;
    else if (par->color_range != AVCOL_RANGE_MPEG) info.warnings.push_back("range not tagged: assumed limited (16-235)");
    info.rangeUsed = c.fullRange ? "full" : "limited";
    if (par->color_primaries != AVCOL_PRI_BT709 && par->color_primaries != AVCOL_PRI_UNSPECIFIED)
        info.warnings.push_back("primaries " + info.primaries + " shown as BT.709/sRGB (no gamut conversion)");
    switch (par->color_trc) {
    case AVCOL_TRC_SMPTE2084:
    case AVCOL_TRC_ARIB_STD_B67: throw std::runtime_error("HDR transfer " + info.transfer + " is not supported (SDR only, SPEC 12.3)");
    case AVCOL_TRC_IEC61966_2_1: info.transferUsed = "srgb"; break;
    default: break;
    }
    return c;
}

void readRotation(VideoInfo& info, const AVCodecParameters* par) {
    const AVPacketSideData* sd = av_packet_side_data_get(par->coded_side_data, par->nb_coded_side_data, AV_PKT_DATA_DISPLAYMATRIX);
    if (!sd || sd->size < int(9 * sizeof(int32_t))) return;
    const auto* m = reinterpret_cast<const int32_t*>(sd->data);
    const double angle = av_display_rotation_get(m);
    if (std::isnan(angle)) throw std::runtime_error("display matrix is not a rotation");
    if (double(m[0]) * m[4] - double(m[1]) * m[3] < 0) throw std::runtime_error("mirrored display matrix is not supported");
    double clockwise = -angle;
    clockwise -= 360 * std::floor(clockwise / 360);
    const double rounded = 90 * std::round(clockwise / 90);
    if (std::abs(clockwise - rounded) > 1) throw std::runtime_error("display rotation that is not a multiple of 90 degrees");
    info.rotationDegrees = int(rounded) % 360;
}

struct PacketTimes {
    int64_t pts, dts, duration;
};

// Fallback when packets lack PTS: decode once and use best_effort_timestamp (recorded).
void decodeScan(const std::string& path, VideoInfo& info, std::vector<int64_t>& pts, int64_t& lastDuration) {
    Input in;
    openInput(in, path, true, 1);
    AVPacket* packet = av_packet_alloc();
    AVFrame* frame = av_frame_alloc();
    bool missing = false;
    auto drain = [&] {
        while (avcodec_receive_frame(in.decoder, frame) >= 0) {
            if (frame->best_effort_timestamp == AV_NOPTS_VALUE) missing = true;
            else {
                if (!pts.empty() && frame->best_effort_timestamp <= pts.back()) missing = true;
                pts.push_back(frame->best_effort_timestamp);
                lastDuration = frame->duration;
            }
            av_frame_unref(frame);
        }
    };
    while (av_read_frame(in.format, packet) >= 0) {
        if (packet->stream_index == in.stream && avcodec_send_packet(in.decoder, packet) >= 0) drain();
        av_packet_unref(packet);
    }
    avcodec_send_packet(in.decoder, nullptr);
    drain();
    av_frame_free(&frame);
    av_packet_free(&packet);
    if (missing) throw std::runtime_error("video timestamps are missing or go backwards even after decoding: " + path);
    info.timestampRule = "best_effort_timestamp";
    info.warnings.push_back("packets without PTS: frame times from best_effort_timestamp after a decode pass");
}

} // namespace

VideoInfo probeVideo(const std::string& path, const VideoOptions& options) {
    if (options.transferPolicy != "bt1886" && options.transferPolicy != "as_srgb")
        throw std::invalid_argument("video transfer policy must be bt1886 or as_srgb");
    VideoInfo info;
    info.path = path;
    info.loopTrimLastFrame = options.loopTrimLastFrame;
    Input in;
    openInput(in, path, false, 1);
    const AVStream* st = in.st();
    const AVCodecParameters* par = st->codecpar;
    info.container = in.format->iformat->name;
    info.codec = nameOr(avcodec_get_name(par->codec_id));
    info.pixelFormat = nameOr(av_get_pix_fmt_name(AVPixelFormat(par->format)));
    info.width = par->width;
    info.height = par->height;
    if (info.width <= 0 || info.height <= 0) throw std::runtime_error("video has no picture size: " + path);
    info.timeBaseNum = st->time_base.num;
    info.timeBaseDen = st->time_base.den;
    if (info.timeBaseNum <= 0 || info.timeBaseDen <= 0) throw std::runtime_error("video stream has no time base: " + path);
    const AVRational sar = av_guess_sample_aspect_ratio(in.format, const_cast<AVStream*>(st), nullptr);
    if (sar.num > 0 && sar.den > 0) {
        info.sarNum = sar.num;
        info.sarDen = sar.den;
    }
    readRotation(info, par);
    const double aspect = double(info.width) * info.sarNum / info.sarDen / info.height;
    info.displayAspect = info.rotationDegrees % 180 ? 1.0 / aspect : aspect;
    chooseColour(info, par);
    if (info.transferUsed.empty()) {
        info.transferUsed = options.transferPolicy == "as_srgb" ? "srgb" : "bt1886";
        if (options.transferPolicy == "as_srgb") info.warnings.push_back("transfer " + info.transfer + " displayed as sRGB (policy as_srgb)");
    }

    // Packet scan: PTS, DTS and durations in decode order.
    std::vector<PacketTimes> packets;
    AVPacket* packet = av_packet_alloc();
    while (av_read_frame(in.format, packet) >= 0) {
        if (packet->stream_index == in.stream) packets.push_back({packet->pts, packet->dts, packet->duration});
        av_packet_unref(packet);
    }
    av_packet_free(&packet);
    if (packets.empty()) throw std::runtime_error("video stream has no packets: " + path);
    bool ptsMissing = false;
    int64_t previousDts = AV_NOPTS_VALUE;
    for (size_t i = 0; i < packets.size(); ++i) {
        const auto& p = packets[i];
        if (p.pts == AV_NOPTS_VALUE) ptsMissing = true;
        if (p.dts != AV_NOPTS_VALUE) {
            // Containers without stored DTS (Matroska) get DTS guessed by libavformat, which may
            // repeat a value; only a DTS that goes backwards is an error.
            if (previousDts != AV_NOPTS_VALUE && p.dts < previousDts)
                throw std::runtime_error("decode timestamps go backwards at packet " + std::to_string(i) + " of " + path);
            previousDts = p.dts;
            if (p.pts != AV_NOPTS_VALUE) {
                if (p.pts < p.dts) throw std::runtime_error("packet " + std::to_string(i) + " is presented before it is decoded: " + path);
                info.maxReorderTicks = std::max(info.maxReorderTicks, p.pts - p.dts);
            }
        }
    }
    std::vector<int64_t> pts;
    int64_t lastDuration = 0;
    if (!ptsMissing) {
        info.timestampRule = "packet_pts";
        for (const auto& p : packets) pts.push_back(p.pts);
        std::sort(pts.begin(), pts.end());
        const auto last = std::max_element(packets.begin(), packets.end(), [](const auto& a, const auto& b) { return a.pts < b.pts; });
        lastDuration = last->duration;
    } else decodeScan(path, info, pts, lastDuration);
    for (size_t i = 1; i < pts.size(); ++i)
        if (pts[i] == pts[i - 1]) throw std::runtime_error("duplicate presentation timestamp " + std::to_string(pts[i]) + " in " + path);
    info.framePts = pts;
    info.firstPts = pts.front();
    std::vector<int64_t> intervals;
    for (size_t i = 1; i < pts.size(); ++i) intervals.push_back(pts[i] - pts[i - 1]);
    const int64_t typical = median(intervals);
    if (lastDuration <= 0 && in.format->duration != AV_NOPTS_VALUE && in.format->duration > 0 && typical > 0) {
        // Matroska stores no per-frame duration for video, but the segment duration gives the end.
        // Demuxers disagree whether the duration counts from 0 or from the first frame, so both
        // readings are tried and used only when exactly one ends within 4 median intervals.
        const AVRational tb = st->time_base;
        const int64_t span = av_rescale_q(in.format->duration, AV_TIME_BASE_Q, tb);
        const int64_t start = in.format->start_time == AV_NOPTS_VALUE ? 0 : av_rescale_q(in.format->start_time, AV_TIME_BASE_Q, tb);
        std::vector<int64_t> plausible;
        for (int64_t end : {span, start + span})
            if (end > pts.back() && end - pts.back() <= 4 * typical &&
                std::find(plausible.begin(), plausible.end(), end) == plausible.end())
                plausible.push_back(end);
        if (plausible.size() == 1) {
            lastDuration = plausible.front() - pts.back();
            info.lastFrameDuration = "container_duration";
        }
    }
    if (lastDuration > 0) {
        if (info.lastFrameDuration.empty()) info.lastFrameDuration = "packet_duration";
    } else if (typical > 0) {
        lastDuration = typical;
        info.lastFrameDuration = "median_interval";
        info.warnings.push_back("last frame has no duration: its interval uses the median frame interval");
    } else throw std::runtime_error("single-frame video without a duration: " + path);
    for (int64_t p : pts) info.startsNs.push_back(rescaleToNs(p - info.firstPts, info.timeBaseNum, info.timeBaseDen));
    info.endNs = rescaleToNs(pts.back() + lastDuration - info.firstPts, info.timeBaseNum, info.timeBaseDen);
    if (options.loopTrimLastFrame) {
        if (pts.size() < 2) throw std::runtime_error("loop_trim_last_frame needs at least two frames");
        info.loopLengthNs = info.startsNs.back();
        info.lastFrameDuration = "trimmed";
    } else info.loopLengthNs = info.endNs;
    if (!intervals.empty()) {
        const auto [lo, hi] = std::minmax_element(intervals.begin(), intervals.end());
        info.variableFrameRate = *hi - *lo > 1;
        size_t gaps = 0;
        for (int64_t d : intervals)
            if (d > 4 * typical) ++gaps;
        if (gaps) info.warnings.push_back(std::to_string(gaps) + " frame interval(s) longer than 4x the median (kept as authored)");
    }
    info.averageFps = double(pts.size()) * 1e9 / double(info.endNs);
    if (st->duration != AV_NOPTS_VALUE && st->duration > 0 && typical > 0) {
        const int64_t containerNs = rescaleToNs(st->duration, info.timeBaseNum, info.timeBaseDen);
        if (std::abs(containerNs - info.endNs) > rescaleToNs(typical, info.timeBaseNum, info.timeBaseDen))
            info.warnings.push_back("container duration " + std::to_string(containerNs) + " ns differs from the frame table end " +
                                    std::to_string(info.endNs) + " ns by more than one frame");
    }
    return info;
}

namespace {

constexpr size_t kSwsTailPadding = 256;

class FramePool {
public:
    std::vector<uint8_t> take(size_t bytes) {
        std::lock_guard<std::mutex> lock(mutex_);
        for (auto it = free_.begin(); it != free_.end(); ++it)
            if (it->size() == bytes) {
                auto out = std::move(*it);
                free_.erase(it);
                return out;
            }
        return std::vector<uint8_t>(bytes);
    }
    void give(std::vector<uint8_t>&& buffer) {
        std::lock_guard<std::mutex> lock(mutex_);
        if (free_.size() < 6) free_.push_back(std::move(buffer));
    }
private:
    std::mutex mutex_;
    std::vector<std::vector<uint8_t>> free_;
};

} // namespace

struct VideoAsset::Impl {
    VideoOptions options;
    VideoInfo info;
    ColourChoice colour;
    Input in;
    SwsContext* sws = nullptr;
    AVPacket* packet = nullptr;
    AVFrame* frame = nullptr;
    std::shared_ptr<FramePool> pool = std::make_shared<FramePool>();
    uint64_t frameBytes = 0;

    mutable std::mutex mutex;
    std::condition_variable wake, arrived;
    std::deque<std::shared_ptr<const VideoFrame>> queue;
    uint64_t queueBytes = 0;
    bool stopping = false;
    struct Seek {
        uint64_t loop;
        int64_t t;
        uint64_t generation;
    };
    std::optional<Seek> pendingSeek;
    VideoCounters counters;
    const VideoFrame* lastReturned = nullptr; // identity only, for counting unshown frames
    std::thread thread;

    // Decoder-thread position.
    uint64_t loopIndex = 0, generation = 0;
    size_t nextIndex = 0;
    std::optional<size_t> seekTarget;  // the first frame after a seek must not be later than this
    int64_t seekBackoffTicks = 0;

    bool hasSpace() const { return queue.size() < size_t(options.maxCandidates) && queueBytes + frameBytes <= options.maxCandidateBytes; }

    void run() {
        for (;;) {
            try {
                std::optional<Seek> seek;
                {
                    std::unique_lock<std::mutex> lock(mutex);
                    wake.wait(lock, [&] { return stopping || pendingSeek || (!counters.endOfStream && hasSpace()); });
                    if (stopping) return;
                    if (pendingSeek) {
                        seek = pendingSeek;
                        pendingSeek.reset();
                        counters.endOfStream = false;
                    }
                }
                if (seek) applySeek(*seek);
                else step();
            } catch (const std::exception& e) {
                // Recorded and held at the end until a seek asks for another position.
                std::lock_guard<std::mutex> lock(mutex);
                counters.lastError = e.what();
                ++counters.decodeErrors;
                counters.endOfStream = true;
                arrived.notify_all();
            }
        }
    }

    void seekFile(int64_t ticks) {
        int r = av_seek_frame(in.format, in.stream, ticks, AVSEEK_FLAG_BACKWARD);
        if (r < 0) r = av_seek_frame(in.format, in.stream, info.framePts.front() - info.maxReorderTicks, AVSEEK_FLAG_BACKWARD);
        check(r, "seek failed in " + info.path);
        avcodec_flush_buffers(in.decoder);
    }

    void applySeek(const Seek& s) {
        const int64_t t = std::clamp<int64_t>(s.t, 0, info.loopLengthNs - 1);
        const size_t index = selectFrame(info.startsNs, info.loopLengthNs, t).value_or(0);
        generation = s.generation;
        loopIndex = s.loop;
        nextIndex = index;
        seekTarget = index;
        seekBackoffTicks = info.maxReorderTicks;
        // Start early enough that the decoder sees the references of the target (SPEC 11.5).
        seekFile(info.framePts[index] - seekBackoffTicks);
        std::lock_guard<std::mutex> lock(mutex);
        ++counters.seeks;
    }

    void step() {
        if (options.beforeDecode) options.beforeDecode();
        const int r = av_read_frame(in.format, packet);
        if (r < 0) {
            if (r != AVERROR_EOF) {
                std::lock_guard<std::mutex> lock(mutex);
                ++counters.decodeErrors;
                counters.lastError = "read: " + avError(r);
            }
            avcodec_send_packet(in.decoder, nullptr);
            if (!receiveAll()) return;
            finishPass();
            return;
        }
        if (packet->stream_index != in.stream) {
            av_packet_unref(packet);
            return;
        }
        const int sent = avcodec_send_packet(in.decoder, packet);
        av_packet_unref(packet);
        if (sent < 0 && sent != AVERROR(EAGAIN)) {
            std::lock_guard<std::mutex> lock(mutex);
            ++counters.decodeErrors;
            counters.lastError = "decode: " + avError(sent);
            return;
        }
        receiveAll();
    }

    // Returns false when a seek or stop interrupted the pass.
    bool receiveAll() {
        for (;;) {
            const int r = avcodec_receive_frame(in.decoder, frame);
            if (r == AVERROR(EAGAIN) || r == AVERROR_EOF) return true;
            if (r < 0) {
                std::lock_guard<std::mutex> lock(mutex);
                ++counters.decodeErrors;
                return true;
            }
            const int outcome = handleFrame();
            av_frame_unref(frame);
            if (outcome < 0) return false;
            if (outcome == 2) return false; // re-seeked earlier: the decoder was flushed
        }
    }

    // 0: consumed, 1: queued, 2: re-seek issued, -1: interrupted.
    int handleFrame() {
        int64_t pts = frame->pts;
        bool bestEffort = false;
        if (pts == AV_NOPTS_VALUE) {
            pts = frame->best_effort_timestamp;
            bestEffort = true;
        }
        {
            std::lock_guard<std::mutex> lock(mutex);
            ++counters.decodedFrames;
            if (bestEffort) ++counters.bestEffortFrames;
        }
        const auto it = std::lower_bound(info.framePts.begin(), info.framePts.end(), pts);
        if (it == info.framePts.end() || *it != pts) {
            std::lock_guard<std::mutex> lock(mutex);
            ++counters.unknownPtsFrames;
            return 0;
        }
        const size_t index = size_t(it - info.framePts.begin());
        if (seekTarget) {
            const bool fromStart = seekBackoffTicks >= info.framePts[*seekTarget] - info.firstPts + info.maxReorderTicks;
            if (index > *seekTarget && !fromStart) {
                // The seek landed after the target: start earlier, doubling the margin (one
                // second at least) until decoding starts at the beginning of the file.
                seekBackoffTicks = std::max<int64_t>({2 * seekBackoffTicks, info.timeBaseDen / std::max(1, info.timeBaseNum), 1});
                seekFile(info.framePts[*seekTarget] - seekBackoffTicks);
                return 2;
            }
            seekTarget.reset(); // reached, or not decodable even from the start (counted missing)
        }
        if (index < nextIndex) {
            std::lock_guard<std::mutex> lock(mutex);
            ++counters.prerollFrames;
            return 0;
        }
        if (info.loopTrimLastFrame && index + 1 == info.framePts.size()) return 0; // never shown
        {
            std::unique_lock<std::mutex> lock(mutex);
            if (index > nextIndex) counters.missingFrames += index - nextIndex;
            wake.wait(lock, [&] { return stopping || pendingSeek || hasSpace(); });
            if (stopping || pendingSeek) return -1;
        }
        auto out = convert(index, pts, bestEffort);
        nextIndex = index + 1;
        {
            std::lock_guard<std::mutex> lock(mutex);
            if (stopping || pendingSeek) return -1;
            queue.push_back(std::move(out));
            queueBytes += frameBytes;
            ++counters.queuedFrames;
        }
        arrived.notify_all();
        return 1;
    }

    void finishPass() {
        const size_t last = info.framePts.size() - (info.loopTrimLastFrame ? 1 : 0);
        {
            std::lock_guard<std::mutex> lock(mutex);
            if (nextIndex < last) counters.missingFrames += last - nextIndex;
            if (!options.loop) {
                counters.endOfStream = true;
                return;
            }
            ++counters.loopRestarts;
        }
        ++loopIndex; // prefetch the next loop while the current one plays out (SPEC 11.4)
        nextIndex = 0;
        seekTarget = 0;
        seekBackoffTicks = info.maxReorderTicks;
        seekFile(info.framePts.front() - seekBackoffTicks);
    }

    std::shared_ptr<const VideoFrame> convert(size_t index, int64_t pts, bool bestEffort) {
        SwsContext* next = sws_getCachedContext(sws, frame->width, frame->height, AVPixelFormat(frame->format), info.width, info.height,
                                                AV_PIX_FMT_RGBA, SWS_BICUBIC | SWS_ACCURATE_RND | SWS_FULL_CHR_H_INT, nullptr, nullptr, nullptr);
        if (!next) throw std::runtime_error("cannot convert pixel format " + nameOr(av_get_pix_fmt_name(AVPixelFormat(frame->format))));
        if (next != sws) {
            // The stream's matrix and range, decided once (SPEC 12.3); output is full-range R'G'B'.
            sws_setColorspaceDetails(next, sws_getCoefficients(colour.swsMatrix), colour.fullRange ? 1 : 0,
                                     sws_getCoefficients(SWS_CS_DEFAULT), 1, 0, 1 << 16, 1 << 16);
            sws = next;
        }
        auto* f = new VideoFrame;
        f->index = index;
        f->pts = pts;
        f->startNs = info.startsNs[index];
        f->endNs = index + 1 < info.startsNs.size() ? info.startsNs[index + 1] : info.endNs;
        f->loopIndex = loopIndex;
        f->seekGeneration = generation;
        f->width = info.width;
        f->height = info.height;
        f->bestEffortTimestamp = bestEffort;
        // swscale's SIMD paths may write up to a vector past the end of a row; on the last row
        // that is past the buffer (widths that are not a multiple of 16, e.g. 1080 portrait).
        f->rgba = pool->take(size_t(frameBytes) + kSwsTailPadding);
        uint8_t* dst[4] = {f->rgba.data(), nullptr, nullptr, nullptr};
        int stride[4] = {info.width * 4, 0, 0, 0};
        // sws_scale follows each plane's linesize, negative (bottom-up) ones included; the
        // output is always top row first with a positive stride.
        sws_scale(sws, frame->data, frame->linesize, 0, frame->height, dst, stride);
        std::weak_ptr<FramePool> weak = pool;
        return std::shared_ptr<const VideoFrame>(f, [weak](const VideoFrame* p) {
            if (auto owner = weak.lock()) owner->give(std::move(const_cast<VideoFrame*>(p)->rgba));
            delete p;
        });
    }
};

VideoAsset::VideoAsset(const std::string& path, VideoOptions options) : impl_(std::make_unique<Impl>()) {
    auto& p = *impl_;
    if (options.maxCandidates < 1 || options.maxCandidates > 16) throw std::invalid_argument("max decoded candidates must be 1..16");
    p.options = std::move(options);
    p.info = probeVideo(path, p.options);
    openInput(p.in, path, true, p.options.decoderThreads);
    p.colour = chooseColour(p.info, p.in.st()->codecpar);
    p.frameBytes = uint64_t(p.info.width) * p.info.height * 4;
    if (p.frameBytes > p.options.maxCandidateBytes)
        throw std::runtime_error("one decoded frame exceeds the media byte budget: " + path);
    p.packet = av_packet_alloc();
    p.frame = av_frame_alloc();
    ++gLiveDecoders; // decoding starts at the beginning of the file: loop 0, generation 0
    p.thread = std::thread([this] { impl_->run(); });
}

VideoAsset::~VideoAsset() {
    {
        std::lock_guard<std::mutex> lock(impl_->mutex);
        impl_->stopping = true;
    }
    impl_->wake.notify_all();
    if (impl_->thread.joinable()) impl_->thread.join();
    sws_freeContext(impl_->sws);
    av_frame_free(&impl_->frame);
    av_packet_free(&impl_->packet);
    --gLiveDecoders;
}

const VideoInfo& VideoAsset::info() const { return impl_->info; }

std::shared_ptr<const VideoFrame> VideoAsset::frameAt(uint64_t loopIndex, int64_t t, uint64_t generation) {
    auto& p = *impl_;
    // The timeline may be up to 1 ms longer than this video's loop (SPEC 2.4): a time in that gap
    // shows the last picture. Without this a clock held there (loop switched on at the end) would
    // wait for a frame that no pass produces.
    t = std::min<int64_t>(t, std::max<int64_t>(0, p.info.loopLengthNs - 1));
    std::shared_ptr<const VideoFrame> found;
    bool freed = false;
    {
        std::lock_guard<std::mutex> lock(p.mutex);
        while (!p.queue.empty()) {
            const auto& f = *p.queue.front();
            if (f.seekGeneration > generation) break; // the caller is behind the decoder
            const bool old = f.seekGeneration < generation || f.loopIndex < loopIndex || (f.loopIndex == loopIndex && f.endNs <= t);
            if (!old) break;
            if (p.queue.front().get() != p.lastReturned) ++p.counters.discardedFrames; // decoded, never shown
            p.queue.pop_front();
            p.queueBytes -= p.frameBytes;
            freed = true;
        }
        if (!p.queue.empty()) {
            const auto& f = p.queue.front();
            if (f->seekGeneration == generation && f->loopIndex == loopIndex) {
                if (f->startNs <= t && t < f->endNs) found = f;
                else if (f->startNs > t) {
                    // The decoder only moves forward: the frame valid at t was never produced
                    // (counted missing), so the next one is the closest that will exist.
                    found = f;
                    if (f.get() != p.lastReturned) ++p.counters.earlyFrames;
                }
            }
        }
        if (found) p.lastReturned = found.get();
    }
    if (freed) p.wake.notify_all();
    return found;
}

std::shared_ptr<const VideoFrame> VideoAsset::waitFrameAt(uint64_t loopIndex, int64_t t, uint64_t generation, int timeoutMs) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
    for (;;) {
        if (auto f = frameAt(loopIndex, t, generation)) return f;
        if (std::chrono::steady_clock::now() >= deadline) return nullptr;
        std::unique_lock<std::mutex> lock(impl_->mutex);
        impl_->arrived.wait_for(lock, std::chrono::milliseconds(2));
    }
}

void VideoAsset::seek(uint64_t loopIndex, int64_t t, uint64_t generation) {
    {
        std::lock_guard<std::mutex> lock(impl_->mutex);
        impl_->pendingSeek = Impl::Seek{loopIndex, t, generation};
        impl_->counters.discardedFrames += impl_->queue.size();
        impl_->queue.clear();
        impl_->queueBytes = 0;
    }
    impl_->wake.notify_all();
}

VideoCounters VideoAsset::counters() const {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    VideoCounters c = impl_->counters;
    c.candidates = impl_->queue.size();
    c.candidateBytes = impl_->queueBytes;
    return c;
}

int VideoAsset::liveDecoders() { return gLiveDecoders.load(); }

} // namespace madoverse
