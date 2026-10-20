#include "madoverse/import.hpp"

#include "madoverse/http.hpp"
#include "madoverse/media_time.hpp"
#include "madoverse/pack.hpp"
#include "madoverse/video.hpp"

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/display.h>
#include <libavutil/spherical.h>
#include <libswscale/swscale.h>
}

#include <opencv2/imgcodecs.hpp>
#include <opencv2/imgproc.hpp>
#include <opencv2/video/tracking.hpp>
#include <opencv2/calib3d.hpp>

#include <algorithm>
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

std::string lower(std::string s) {
    for (char& c : s) c = char(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

bool isImagePath(const std::string& path) {
    const std::string ext = lower(fs::path(path).extension().string());
    return ext == ".jpg" || ext == ".jpeg" || ext == ".png" || ext == ".tif" || ext == ".tiff" || ext == ".webp" || ext == ".bmp";
}

// EXIF FocalLengthIn35mmFilm (0xA405) from a JPEG's APP1 segment; nullopt when absent.
std::optional<double> exifFocal35(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    std::vector<unsigned char> d((std::istreambuf_iterator<char>(in)), {});
    if (d.size() < 4 || d[0] != 0xFF || d[1] != 0xD8) return std::nullopt;
    size_t p = 2;
    while (p + 4 <= d.size() && d[p] == 0xFF) {
        const int marker = d[p + 1];
        const size_t len = size_t(d[p + 2]) << 8 | d[p + 3];
        if (marker == 0xE1 && p + 4 + len <= d.size() + 2 && std::memcmp(&d[p + 4], "Exif\0\0", 6) == 0) {
            const size_t tiff = p + 10;
            if (tiff + 8 > d.size()) return std::nullopt;
            const bool le = d[tiff] == 'I';
            auto u16 = [&](size_t at) -> unsigned {
                if (at + 2 > d.size()) return 0;
                return le ? d[at] | d[at + 1] << 8 : d[at] << 8 | d[at + 1];
            };
            auto u32 = [&](size_t at) -> uint32_t {
                if (at + 4 > d.size()) return 0;
                return le ? uint32_t(d[at]) | uint32_t(d[at + 1]) << 8 | uint32_t(d[at + 2]) << 16 | uint32_t(d[at + 3]) << 24
                          : uint32_t(d[at]) << 24 | uint32_t(d[at + 1]) << 16 | uint32_t(d[at + 2]) << 8 | uint32_t(d[at + 3]);
            };
            auto findTag = [&](size_t ifd, unsigned tag) -> std::optional<size_t> {
                const unsigned n = u16(tiff + ifd);
                for (unsigned i = 0; i < n; ++i) {
                    const size_t e = tiff + ifd + 2 + i * 12;
                    if (e + 12 > d.size()) break;
                    if (u16(e) == tag) return e;
                }
                return std::nullopt;
            };
            const auto exifPointer = findTag(u32(tiff + 4), 0x8769);
            if (!exifPointer) return std::nullopt;
            const auto focal = findTag(u32(*exifPointer + 8), 0xA405);
            if (!focal) return std::nullopt;
            const unsigned v = u16(*focal + 8);
            return v > 0 ? std::optional<double>(v) : std::nullopt;
        }
        p += 2 + len;
    }
    return std::nullopt;
}

double hfovFrom35(double focal) { return 2 * std::atan(18.0 / focal) * 180 / kPi; }

std::string q(const std::string& s) { return jsonQuote(s); }

} // namespace

// ---- FrameReader ----------------------------------------------------------------------------

struct FrameReader::Impl {
    AVFormatContext* format = nullptr;
    AVCodecContext* decoder = nullptr;
    SwsContext* sws = nullptr;
    AVPacket* packet = nullptr;
    AVFrame* frame = nullptr;
    int stream = -1, outW = 0, outH = 0, rotation = 0;
    AVRational timeBase{1, 1};
    int64_t firstPts = AV_NOPTS_VALUE;
    bool draining = false, done = false;
    double fps = 0;
    AVRational rate{0, 1};
    ~Impl() {
        sws_freeContext(sws);
        av_frame_free(&frame);
        av_packet_free(&packet);
        avcodec_free_context(&decoder);
        avformat_close_input(&format);
    }
};

FrameReader::FrameReader(const std::string& path, int width, int height) : impl_(std::make_unique<Impl>()) {
    auto& p = *impl_;
    check(avformat_open_input(&p.format, path.c_str(), nullptr, nullptr), "cannot open " + path);
    check(avformat_find_stream_info(p.format, nullptr), "cannot read " + path);
    const AVCodec* codec = nullptr;
    p.stream = av_find_best_stream(p.format, AVMEDIA_TYPE_VIDEO, -1, -1, &codec, 0);
    check(p.stream, "no video stream in " + path);
    AVStream* st = p.format->streams[p.stream];
    p.decoder = avcodec_alloc_context3(codec);
    check(avcodec_parameters_to_context(p.decoder, st->codecpar), "decoder parameters");
    p.decoder->thread_count = 4;
    check(avcodec_open2(p.decoder, codec, nullptr), "cannot open the decoder");
    p.timeBase = st->time_base;
    // Nominal rate: the stream's base rate when the average agrees with it within 2 % (Matroska's
    // millisecond timestamps blur the average), otherwise the average (VFR phone clips report a
    // fine base rate); common rates exactly.
    const AVRational avg = st->avg_frame_rate, base = st->r_frame_rate;
    AVRational r = avg;
    if (base.num > 0 && base.den > 0 && (!(avg.num > 0 && avg.den > 0) || std::abs(av_q2d(avg) / av_q2d(base) - 1) < 0.02)) r = base;
    if (r.num > 0 && r.den > 0) {
        const AVRational common[] = {{24000, 1001}, {24, 1}, {25, 1}, {30000, 1001}, {30, 1}, {48, 1}, {50, 1}, {60000, 1001}, {60, 1}};
        for (const AVRational c : common)
            if (std::abs(av_q2d(r) / av_q2d(c) - 1) < 0.002) r = c;
        p.rate = r;
        p.fps = av_q2d(r);
    }
    if (const AVPacketSideData* sd = av_packet_side_data_get(st->codecpar->coded_side_data, st->codecpar->nb_coded_side_data, AV_PKT_DATA_DISPLAYMATRIX)) {
        double cw = -av_display_rotation_get(reinterpret_cast<const int32_t*>(sd->data));
        cw -= 360 * std::floor(cw / 360);
        p.rotation = (int(std::lround(cw / 90)) * 90) % 360;
    }
    const AVRational sar = av_guess_sample_aspect_ratio(p.format, st, nullptr);
    double dw = st->codecpar->width * (sar.num > 0 ? av_q2d(sar) : 1.0), dh = st->codecpar->height;
    if (p.rotation % 180) std::swap(dw, dh);
    p.outW = width > 0 ? width : int(std::lround(dw));
    p.outH = height > 0 ? height : std::max(2, int(std::lround(p.outW * dh / dw)) & ~1);
    p.packet = av_packet_alloc();
    p.frame = av_frame_alloc();
}

FrameReader::~FrameReader() = default;
double FrameReader::nominalFps() const { return impl_->fps; }
std::array<int, 2> FrameReader::nominalRate() const { return {impl_->rate.num, impl_->rate.den}; }
int FrameReader::width() const { return impl_->outW; }
int FrameReader::height() const { return impl_->outH; }

bool FrameReader::next(cv::Mat& bgr, int64_t& timeNs) {
    auto& p = *impl_;
    for (;;) {
        const int r = avcodec_receive_frame(p.decoder, p.frame);
        if (r == 0) {
            int64_t pts = p.frame->best_effort_timestamp;
            if (pts == AV_NOPTS_VALUE) pts = p.frame->pts;
            if (p.firstPts == AV_NOPTS_VALUE) p.firstPts = pts;
            timeNs = rescaleToNs(pts - p.firstPts, p.timeBase.num, p.timeBase.den);
            // Scaled in coded orientation, then turned to the displayed one.
            const bool turned = p.rotation % 180 != 0;
            const int sw = turned ? p.outH : p.outW, sh = turned ? p.outW : p.outH;
            p.sws = sws_getCachedContext(p.sws, p.frame->width, p.frame->height, AVPixelFormat(p.frame->format), sw, sh, AV_PIX_FMT_BGR24, SWS_AREA,
                                         nullptr, nullptr, nullptr);
            // The stream's matrix and range (untagged: BT.709 from 720 lines up, BT.601 below),
            // to full-range BGR. swscale's own default would be BT.601 limited for everything.
            int matrix = SWS_CS_ITU709;
            switch (p.frame->colorspace) {
            case AVCOL_SPC_BT470BG:
            case AVCOL_SPC_SMPTE170M: matrix = SWS_CS_ITU601; break;
            case AVCOL_SPC_BT2020_NCL:
            case AVCOL_SPC_BT2020_CL: matrix = SWS_CS_BT2020; break;
            case AVCOL_SPC_BT709: break;
            default: matrix = p.frame->height >= 720 ? SWS_CS_ITU709 : SWS_CS_ITU601;
            }
            const int fullIn = p.frame->color_range == AVCOL_RANGE_JPEG || p.frame->format == AV_PIX_FMT_YUVJ420P;
            sws_setColorspaceDetails(p.sws, sws_getCoefficients(matrix), fullIn, sws_getCoefficients(SWS_CS_ITU709), 1, 0, 1 << 16, 1 << 16);
            // Tightly packed rows with a tail: swscale's SIMD paths may write past a row's end.
            cv::Mat buffer(1, sh * sw * 3 + 256, CV_8U);
            cv::Mat coded = buffer.colRange(0, sh * sw * 3).reshape(3, sh);
            uint8_t* dst[4] = {coded.data, nullptr, nullptr, nullptr};
            int stride[4] = {int(coded.step), 0, 0, 0};
            sws_scale(p.sws, p.frame->data, p.frame->linesize, 0, p.frame->height, dst, stride);
            av_frame_unref(p.frame);
            if (p.rotation == 90) cv::rotate(coded, bgr, cv::ROTATE_90_CLOCKWISE);
            else if (p.rotation == 180) cv::rotate(coded, bgr, cv::ROTATE_180);
            else if (p.rotation == 270) cv::rotate(coded, bgr, cv::ROTATE_90_COUNTERCLOCKWISE);
            else bgr = coded;
            return true;
        }
        if (r == AVERROR_EOF) return false;
        if (p.draining) return false;
        const int read = av_read_frame(p.format, p.packet);
        if (read < 0) {
            avcodec_send_packet(p.decoder, nullptr);
            p.draining = true;
            continue;
        }
        if (p.packet->stream_index == p.stream) avcodec_send_packet(p.decoder, p.packet);
        av_packet_unref(p.packet);
    }
}

// ---- I1 survey --------------------------------------------------------------------------------

SourceSurvey surveySource(const std::string& path) {
    SourceSurvey s;
    s.path = path;
    if (!fs::is_regular_file(path)) {
        s.problems.push_back("not a file");
        return s;
    }
    s.sizeBytes = fs::file_size(path);
    s.sha256 = sha256File(path);
    if (isImagePath(path)) {
        s.kind = "image";
        const cv::Mat img = cv::imread(path, cv::IMREAD_COLOR);
        if (img.empty()) {
            s.problems.push_back("the image cannot be decoded");
            return s;
        }
        s.width = img.cols;
        s.height = img.rows;
        s.container = lower(fs::path(path).extension().string().substr(1));
        s.focal35mm = exifFocal35(path);
        s.equirectangular = std::abs(double(s.width) / s.height - 2.0) < 0.01;
        s.sphericalMetadata = "none";
    } else {
        s.kind = "video";
        AVFormatContext* f = nullptr;
        if (avformat_open_input(&f, path.c_str(), nullptr, nullptr) < 0) {
            s.problems.push_back("unreadable or protected container");
            return s;
        }
        struct Close {
            AVFormatContext** f;
            ~Close() { avformat_close_input(f); }
        } close{&f};
        if (avformat_find_stream_info(f, nullptr) < 0) {
            s.problems.push_back("cannot read stream information");
            return s;
        }
        s.container = f->iformat->name;
        const int v = av_find_best_stream(f, AVMEDIA_TYPE_VIDEO, -1, -1, nullptr, 0);
        if (v < 0) {
            s.problems.push_back("no video stream");
            return s;
        }
        const int a = av_find_best_stream(f, AVMEDIA_TYPE_AUDIO, -1, -1, nullptr, 0);
        if (a >= 0) {
            const AVCodecParameters* ap = f->streams[a]->codecpar;
            s.hasAudio = true;
            s.audioCodec = avcodec_get_name(ap->codec_id);
            s.audioRate = ap->sample_rate;
            s.audioChannels = ap->ch_layout.nb_channels;
        }
        // Focal length as written by phones and cameras (QuickTime keys, mdta).
        for (AVDictionary* dict : {f->metadata, f->streams[v]->metadata}) {
            const AVDictionaryEntry* e = nullptr;
            while ((e = av_dict_get(dict, "", e, AV_DICT_IGNORE_SUFFIX))) {
                const std::string key = lower(e->key);
                if (key.find("focal_length") != std::string::npos && key.find("35") != std::string::npos) {
                    try {
                        s.focal35mm = std::stod(e->value);
                    } catch (...) {
                    }
                }
            }
        }
        const AVCodecParameters* vp = f->streams[v]->codecpar;
        s.sphericalMetadata = "none";
        if (const AVPacketSideData* sd = av_packet_side_data_get(vp->coded_side_data, vp->nb_coded_side_data, AV_PKT_DATA_SPHERICAL)) {
            const auto* m = reinterpret_cast<const AVSphericalMapping*>(sd->data);
            s.sphericalMetadata = m->projection == AV_SPHERICAL_EQUIRECTANGULAR ? "equirectangular" : std::string("other:") + av_spherical_projection_name(m->projection);
            if (m->projection != AV_SPHERICAL_EQUIRECTANGULAR) s.problems.push_back("unsupported 360 projection " + s.sphericalMetadata);
        }
        try {
            const VideoInfo info = probeVideo(path);
            s.videoCodec = info.codec;
            s.rotationDegrees = info.rotationDegrees;
            s.width = info.rotationDegrees % 180 ? info.height : info.width;
            s.height = info.rotationDegrees % 180 ? info.width : info.height;
            s.width = int(std::lround(s.height * info.displayAspect));
            s.durationNs = info.endNs;
            s.fps = info.averageFps;
            s.variableFrameRate = info.variableFrameRate;
            s.matrix = info.matrix;
            s.range = info.range;
            s.primaries = info.primaries;
            s.transfer = info.transfer;
            s.timestampRule = info.timestampRule;
            for (const auto& w : info.warnings) s.warnings.push_back(w);
            // Extreme VFR (SPEC 5.0 I1): the 95th percentile interval over the 5th above 2.
            std::vector<int64_t> gaps;
            for (size_t i = 1; i < info.startsNs.size(); ++i) gaps.push_back(info.startsNs[i] - info.startsNs[i - 1]);
            if (gaps.size() > 10) {
                std::sort(gaps.begin(), gaps.end());
                const double lo = double(gaps[gaps.size() / 20]), hi = double(gaps[gaps.size() * 19 / 20]);
                if (lo > 0 && hi / lo > 2) s.problems.push_back("extreme variable frame rate");
            }
            const double aspect = info.displayAspect;
            s.equirectangular = std::abs(aspect - 2.0) < 0.01 && (s.sphericalMetadata == "none" || s.sphericalMetadata == "equirectangular");
        } catch (const std::exception& e) {
            s.problems.push_back(e.what());
        }
    }
    if (s.focal35mm && *s.focal35mm > 1) s.hfovFromMetadata = hfovFrom35(*s.focal35mm);
    return s;
}

std::string surveyJson(const SourceSurvey& s) {
    std::ostringstream o;
    o << std::setprecision(10) << "{\"path\":" << q(s.path) << ",\"kind\":" << q(s.kind) << ",\"container\":" << q(s.container)
      << ",\"sha256\":" << q(s.sha256) << ",\"size_bytes\":" << s.sizeBytes << ",\"duration_ns\":\"" << s.durationNs << "\",\"width\":" << s.width
      << ",\"height\":" << s.height << ",\"fps\":" << s.fps << ",\"variable_frame_rate\":" << (s.variableFrameRate ? "true" : "false")
      << ",\"rotation_degrees\":" << s.rotationDegrees << ",\"video_codec\":" << q(s.videoCodec) << ",\"matrix\":" << q(s.matrix)
      << ",\"range\":" << q(s.range) << ",\"primaries\":" << q(s.primaries) << ",\"transfer\":" << q(s.transfer)
      << ",\"timestamp_rule\":" << q(s.timestampRule) << ",\"audio\":";
    if (s.hasAudio) o << "{\"codec\":" << q(s.audioCodec) << ",\"rate\":" << s.audioRate << ",\"channels\":" << s.audioChannels << '}';
    else o << "null";
    o << ",\"equirectangular\":" << (s.equirectangular ? "true" : "false") << ",\"spherical_metadata\":" << q(s.sphericalMetadata)
      << ",\"focal_35mm\":";
    if (s.focal35mm) o << *s.focal35mm;
    else o << "null";
    o << ",\"hfov_from_metadata\":";
    if (s.hfovFromMetadata) o << *s.hfovFromMetadata;
    else o << "null";
    o << ",\"warnings\":[";
    for (size_t i = 0; i < s.warnings.size(); ++i) o << (i ? "," : "") << q(s.warnings[i]);
    o << "],\"problems\":[";
    for (size_t i = 0; i < s.problems.size(); ++i) o << (i ? "," : "") << q(s.problems[i]);
    o << "]}";
    return o.str();
}

// ---- I2 motion, cuts, static segments, loop seams ---------------------------------------------

namespace {

} // namespace

double frameSsim(const cv::Mat& a, const cv::Mat& b) {
    cv::Mat x, y;
    a.convertTo(x, CV_32F);
    b.convertTo(y, CV_32F);
    const double c1 = 6.5025, c2 = 58.5225;
    cv::Mat mx, my, sxx, syy, sxy;
    cv::GaussianBlur(x, mx, {11, 11}, 1.5);
    cv::GaussianBlur(y, my, {11, 11}, 1.5);
    cv::GaussianBlur(x.mul(x), sxx, {11, 11}, 1.5);
    cv::GaussianBlur(y.mul(y), syy, {11, 11}, 1.5);
    cv::GaussianBlur(x.mul(y), sxy, {11, 11}, 1.5);
    sxx -= mx.mul(mx);
    syy -= my.mul(my);
    sxy -= mx.mul(my);
    cv::Mat num = (2 * mx.mul(my) + c1).mul(2 * sxy + c2), den = (mx.mul(mx) + my.mul(my) + c1).mul(sxx + syy + c2);
    cv::Mat map;
    cv::divide(num, den, map);
    return cv::mean(map)[0];
}

namespace {

cv::Mat histogram(const cv::Mat& bgr) {
    cv::Mat hsv, hist;
    cv::cvtColor(bgr, hsv, cv::COLOR_BGR2HSV);
    const int channels[] = {0, 1};
    const int bins[] = {30, 32};
    const float h[] = {0, 180}, sat[] = {0, 256};
    const float* ranges[] = {h, sat};
    cv::calcHist(&hsv, 1, channels, cv::Mat(), hist, 2, bins, ranges);
    cv::normalize(hist, hist, 1, 0, cv::NORM_L1);
    return hist;
}

// RMS displacement of a grid of points under a 2x3 transform.
double gridRms(const cv::Mat& transform, int w, int h) {
    double sum = 0;
    int n = 0;
    for (int i = 0; i <= 8; ++i)
        for (int j = 0; j <= 8; ++j) {
            const double x = w * i / 8.0, y = h * j / 8.0;
            const double tx = transform.at<double>(0, 0) * x + transform.at<double>(0, 1) * y + transform.at<double>(0, 2);
            const double ty = transform.at<double>(1, 0) * x + transform.at<double>(1, 1) * y + transform.at<double>(1, 2);
            sum += (tx - x) * (tx - x) + (ty - y) * (ty - y);
            ++n;
        }
    return std::sqrt(sum / n);
}

// The camera's motion between two grey frames from the static regions' features (SPEC 5.4).
// A still camera is tested first: when enough tracked features stay within 0.15 px, the transform
// is fitted to those alone, so water or leaves drifting by less than a pixel never pass for camera
// motion. Otherwise the consensus of all features with a 0.3 px tolerance (groups moving
// differently are not blended); a pan moves every feature and is measured in full. Identity when
// too few features are tracked.
cv::Mat cameraMotion(const cv::Mat& from, const std::vector<cv::Point2f>& points, const cv::Mat& to) {
    cv::Mat step = cv::Mat::eye(2, 3, CV_64F);
    if (points.size() < 12) return step;
    std::vector<cv::Point2f> moved;
    std::vector<uchar> status;
    std::vector<float> err;
    cv::calcOpticalFlowPyrLK(from, to, points, moved, status, err);
    std::vector<cv::Point2f> a, b, sa, sb;
    for (size_t i = 0; i < points.size(); ++i)
        if (status[i]) {
            a.push_back(points[i]);
            b.push_back(moved[i]);
            if (cv::norm(moved[i] - points[i]) < 0.15) {
                sa.push_back(points[i]);
                sb.push_back(moved[i]);
            }
        }
    if (a.size() < 12) return step;
    const bool still = sa.size() >= std::max<size_t>(12, a.size() / 5);
    const cv::Mat estimated = still ? cv::estimateAffinePartial2D(sa, sb, cv::noArray(), cv::RANSAC, 0.15)
                                    : cv::estimateAffinePartial2D(a, b, cv::noArray(), cv::RANSAC, 0.3);
    if (!estimated.empty()) step = estimated;
    return step;
}

} // namespace

MotionReport analyzeMotion(const std::string& path, const MotionOptions& o) {
    FrameReader reader(path, o.analysisWidth);
    MotionReport report;
    report.fps = reader.nominalFps();
    const double toPx1080 = 1080.0 / reader.height();
    cv::Mat frame, gray, prevGray, prevHist, firstSmall;
    std::vector<cv::Mat> small; // 160 px grey frames for loop seams
    std::vector<int64_t> times;
    int64_t t = 0;
    cv::Mat referenceGray;
    std::vector<cv::Point2f> referencePoints;
    std::vector<double> recentDifferences;
    StaticSegment current;
    bool open = false;
    double currentMax = 0, currentDrift = 0;
    auto close = [&](int64_t end) {
        if (open && end - current.startNs >= o.minSegmentNs) {
            current.endNs = end;
            current.maxRmsPx = currentMax;
            current.driftPx = currentDrift;
            report.segments.push_back(current);
        }
        open = false;
    };
    cv::Mat lastSmall;
    while (reader.next(frame, t)) {
        if (o.endNs > 0 && t >= o.endNs) break;
        if (t < o.startNs) continue;
        cv::cvtColor(frame, gray, cv::COLOR_BGR2GRAY);
        MotionSample sample;
        sample.timeNs = t;
        cv::Mat lap;
        cv::Laplacian(gray, lap, CV_64F);
        cv::Scalar mean, stddev;
        cv::meanStdDev(lap, mean, stddev);
        sample.sharpness = stddev[0] * stddev[0];
        const cv::Mat hist = histogram(frame);
        cv::Mat step = cv::Mat::eye(2, 3, CV_64F);
        if (!prevGray.empty()) {
            // Scene cut: the colour histogram changes abruptly, or the frame difference jumps far
            // above its recent level (same palette, different picture).
            const double difference = cv::mean(cv::abs(gray - prevGray))[0];
            std::vector<double> recentSorted(recentDifferences.begin(), recentDifferences.end());
            std::sort(recentSorted.begin(), recentSorted.end());
            const double typical = recentSorted.empty() ? difference : recentSorted[recentSorted.size() / 2];
            if (cv::compareHist(prevHist, hist, cv::HISTCMP_CORREL) < o.cutCorrelation || (difference > 12 && difference > 4 * typical)) sample.cut = true;
            recentDifferences.push_back(difference);
            if (recentDifferences.size() > 12) recentDifferences.erase(recentDifferences.begin());
            std::vector<cv::Point2f> from;
            cv::goodFeaturesToTrack(prevGray, from, 600, 0.01, 10);
            step = cameraMotion(prevGray, from, gray);
            sample.rmsPx = gridRms(step, gray.cols, gray.rows) * toPx1080;
        }
        if (sample.cut) ++report.cuts;
        // Drift: this frame against the segment's first one, measured directly (composing the
        // per-frame steps would add up their estimation noise).
        double drift = 0;
        if (!referenceGray.empty()) drift = gridRms(cameraMotion(referenceGray, referencePoints, gray), gray.cols, gray.rows) * toPx1080;
        const bool still = !sample.cut && sample.rmsPx <= o.rmsLimit1080 && drift <= o.driftLimit1080;
        if (!still) {
            close(t);
            currentMax = 0;
            currentDrift = 0;
        }
        bool opened = false;
        if (!open) {
            open = true;
            opened = true; // this frame's step came from before the segment
            current = StaticSegment{};
            current.startNs = t;
            referenceGray = gray.clone();
            cv::goodFeaturesToTrack(referenceGray, referencePoints, 600, 0.01, 10);
            drift = 0;
        }
        if (!opened) currentMax = std::max(currentMax, sample.rmsPx);
        currentDrift = std::max(currentDrift, still ? drift : 0.0);
        report.samples.push_back(sample);
        cv::Mat s;
        cv::resize(gray, s, {160, std::max(2, int(std::lround(160.0 * gray.rows / gray.cols)))}, 0, 0, cv::INTER_AREA);
        if (firstSmall.empty()) firstSmall = s.clone();
        lastSmall = s;
        small.push_back(s);
        times.push_back(t);
        prevGray = gray.clone();
        prevHist = hist;
    }
    const int64_t frameNs = report.fps > 0 ? int64_t(1e9 / report.fps) : 33'333'333;
    close(t + frameNs);
    std::sort(report.segments.begin(), report.segments.end(), [](const auto& a, const auto& b) { return a.endNs - a.startNs > b.endNs - b.startNs; });
    if (!firstSmall.empty() && !lastSmall.empty()) report.lastFrameRepeatsFirst = cv::norm(firstSmall, lastSmall, cv::NORM_L1) / double(firstSmall.total()) < 0.5;
    // Loop seams inside the longest segment: the frame one loop after the start should look like
    // the start (SPEC 5.0 I2, 5.4).
    if (!report.segments.empty()) {
        const auto& seg = report.segments.front();
        auto indexAt = [&](int64_t time) { return size_t(std::lower_bound(times.begin(), times.end(), time) - times.begin()); };
        for (int64_t offset : {int64_t(0), int64_t(500'000'000), int64_t(1'000'000'000)}) {
            const int64_t start = seg.startNs + offset;
            const size_t si = indexAt(start);
            if (si >= small.size()) continue;
            for (size_t ei = si + 1; ei < small.size(); ++ei) {
                const int64_t length = times[ei] - times[si];
                if (length < o.loopMinNs || times[ei] >= seg.endNs) continue;
                if (length > o.loopMaxNs) break;
                report.loops.push_back({times[si], length, frameSsim(small[si], small[ei])});
            }
        }
        // Seams that pass (SSIM 0.95, SPEC 5.4) first, the longest of them first; then the most similar.
        std::sort(report.loops.begin(), report.loops.end(), [](const auto& a, const auto& b) {
            const bool pa = a.similarity >= 0.95, pb = b.similarity >= 0.95;
            if (pa != pb) return pa;
            if (pa && a.lengthNs != b.lengthNs) return a.lengthNs > b.lengthNs;
            return a.similarity > b.similarity;
        });
        if (report.loops.size() > 5) report.loops.resize(5);
    }
    return report;
}

std::string motionJson(const MotionReport& r) {
    std::ostringstream o;
    o << std::setprecision(6) << "{\"fps\":" << r.fps << ",\"frames\":" << r.samples.size() << ",\"cuts\":" << r.cuts
      << ",\"last_frame_repeats_first\":" << (r.lastFrameRepeatsFirst ? "true" : "false") << ",\"max_rms_px\":";
    double maxRms = 0;
    for (const auto& s : r.samples) maxRms = std::max(maxRms, s.rmsPx);
    o << maxRms << ",\"segments\":[";
    for (size_t i = 0; i < r.segments.size(); ++i) {
        const auto& s = r.segments[i];
        o << (i ? "," : "") << "{\"start_ns\":\"" << s.startNs << "\",\"end_ns\":\"" << s.endNs << "\",\"max_rms_px\":" << s.maxRmsPx
          << ",\"drift_px\":" << s.driftPx << '}';
    }
    o << "],\"loops\":[";
    for (size_t i = 0; i < r.loops.size(); ++i) {
        const auto& l = r.loops[i];
        o << (i ? "," : "") << "{\"start_ns\":\"" << l.startNs << "\",\"length_ns\":\"" << l.lengthNs << "\",\"similarity\":" << l.similarity << '}';
    }
    o << "],\"cut_times_ns\":[";
    bool first = true;
    for (const auto& s : r.samples)
        if (s.cut) {
            o << (first ? "" : ",") << '"' << s.timeNs << '"';
            first = false;
        }
    o << "]}";
    return o.str();
}

} // namespace madoverse
