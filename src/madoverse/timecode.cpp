// The display timecode (timecode.hpp).
#include "madoverse/timecode.hpp"

#include <opencv2/imgproc.hpp>

#include <algorithm>
#include <cmath>
#include <stdexcept>
#include <string>

namespace madoverse {
namespace {

// aruco_5x5_100 ids 0..7, the inner 5x5 cells row by row from the top, 1 = white (OpenCV's
// generateImageMarker; tests/madoverse_display_test.cpp compares them with OpenCV where it has ArUco).
// Built in so the Window draws the panel without OpenCV's ArUco.
constexpr uint8_t kMarkers[8][5] = {
    {0x14, 0x0b, 0x0c, 0x15, 0x1c}, {0x01, 0x18, 0x01, 0x17, 0x06}, {0x1a, 0x1e, 0x03, 0x16, 0x1d}, {0x10, 0x07, 0x05, 0x0f, 0x17},
    {0x1a, 0x1d, 0x0d, 0x09, 0x04}, {0x1d, 0x08, 0x02, 0x01, 0x0d}, {0x0d, 0x07, 0x15, 0x1f, 0x0c}, {0x0e, 0x04, 0x05, 0x03, 0x0b},
};
constexpr double kMarkerLeft[2] = {1, 24}, kMarkerTop = 1;

// Seven-segment digits: a b c d e f g (bit 0 = a).
constexpr uint8_t kSegments[10] = {0x3f, 0x06, 0x5b, 0x4f, 0x66, 0x6d, 0x7d, 0x07, 0x7f, 0x6f};

int parity(uint32_t v) {
    int p = 0;
    for (; v; v &= v - 1) p ^= 1;
    return p;
}

// Bilinear grey level at continuous pixel coordinates (pixel centres at i + 0.5).
double sample(const cv::Mat& grey, double x, double y) {
    const double fx = x - 0.5, fy = y - 0.5;
    const int x0 = int(std::floor(fx)), y0 = int(std::floor(fy));
    if (x0 < 0 || y0 < 0 || x0 + 1 >= grey.cols || y0 + 1 >= grey.rows) return -1;
    const double ax = fx - x0, ay = fy - y0;
    auto at = [&](int xx, int yy) { return double(grey.at<uint8_t>(yy, xx)); };
    return (1 - ay) * ((1 - ax) * at(x0, y0) + ax * at(x0 + 1, y0)) + ay * ((1 - ax) * at(x0, y0 + 1) + ax * at(x0 + 1, y0 + 1));
}

} // namespace

std::optional<uint32_t> readTimecodePanel(const cv::Mat& grey, const std::function<cv::Point2d(double, double)>& toPixel, double* contrastOut) {
    auto mean = [&](double cx, double cy, double half, int n) {
        double sum = 0;
        int count = 0;
        for (int j = 0; j < n; ++j)
            for (int i = 0; i < n; ++i) {
                const double ox = n == 1 ? 0 : -half + 2 * half * i / (n - 1), oy = n == 1 ? 0 : -half + 2 * half * j / (n - 1);
                const cv::Point2d p = toPixel(cx + ox, cy + oy);
                const double v = sample(grey, p.x, p.y);
                if (v < 0) return -1.0;
                sum += v;
                ++count;
            }
        return sum / count;
    };
    // Black: the markers' border cells; white: the ground beside and between the markers.
    double black = 0, white = 0;
    for (int side = 0; side < 2; ++side) {
        const double l = kMarkerLeft[side];
        for (const auto& c : {cv::Point2d{l + 0.5, kMarkerTop + 0.5}, {l + 6.5, kMarkerTop + 0.5}, {l + 0.5, kMarkerTop + 6.5}, {l + 6.5, kMarkerTop + 6.5}}) {
            const double v = mean(c.x, c.y, 0.2, 3);
            if (v < 0) return std::nullopt;
            black += v / 8;
        }
    }
    for (const auto& c : {cv::Point2d{0.5, 4.5}, {9, 4.5}, {23, 4.5}, {31.5, 4.5}, {16, 0.6}, {16, 8.0}}) {
        const double v = mean(c.x, c.y, 0.2, 3);
        if (v < 0) return std::nullopt;
        white += v / 6;
    }
    const double contrast = white - black;
    if (contrastOut) *contrastOut = contrast;
    if (contrast < 40) return std::nullopt;
    const double threshold = (white + black) / 2;
    uint32_t bits = 0;
    for (int i = 0; i < kTimecodeBits; ++i) {
        const cv::Point2d c = timecodeBitCentre(i);
        const double v = mean(c.x, c.y, 0.5, 3);
        if (v < 0) return std::nullopt;
        // A cell between dark and white (a picture taken while the screen changed) is not read.
        if (std::abs(v - threshold) < 0.15 * contrast) return std::nullopt;
        if (v < threshold) bits |= 1u << i;
    }
    return timecodeFromBits(bits);
}

std::array<cv::Point2d, 4> timecodeMarkerCorners(int side) {
    const double l = kMarkerLeft[side == 0 ? 0 : 1], t = kMarkerTop;
    return {cv::Point2d{l, t}, {l + 7, t}, {l + 7, t + 7}, {l, t + 7}};
}

cv::Point2d timecodeBitCentre(int bit) { return {10.0 + 2 * (bit % 6) + 1, 1.5 + 2 * (bit / 6) + 1}; }

std::vector<TimecodeRect> timecodeRects(int surfaceIndex, uint32_t code) {
    if (surfaceIndex < 0 || surfaceIndex >= kTimecodeMaxSurfaces) throw std::runtime_error("timecode: surface index must be 0..3");
    std::vector<TimecodeRect> r;
    r.push_back({0, 0, kTimecodePanelWidth, kTimecodePanelHeight, false});
    for (int side = 0; side < 2; ++side) {
        const double l = kMarkerLeft[side], t = kMarkerTop;
        const uint8_t* pattern = kMarkers[2 * surfaceIndex + side];
        r.push_back({l, t, l + 7, t + 1, true});
        r.push_back({l, t + 6, l + 7, t + 7, true});
        r.push_back({l, t + 1, l + 1, t + 6, true});
        r.push_back({l + 6, t + 1, l + 7, t + 6, true});
        for (int row = 0; row < 5; ++row)
            for (int col = 0; col < 5; ++col)
                if (!((pattern[row] >> (4 - col)) & 1)) r.push_back({l + 1 + col, t + 1 + row, l + 2 + col, t + 2 + row, true});
    }
    const uint32_t bits = timecodeBits(code);
    for (int i = 0; i < kTimecodeBits; ++i)
        if ((bits >> i) & 1u) {
            const cv::Point2d c = timecodeBitCentre(i);
            r.push_back({c.x - 1, c.y - 1, c.x + 1, c.y + 1, true});
        }
    // The code in digits (for people), 3 x 5 cells each.
    uint32_t value = code & 0xffffu;
    for (int d = 4; d >= 0; --d, value /= 10) {
        const double x = 6.5 + 4 * d, y = 9, w = 0.6;
        const uint8_t s = kSegments[value % 10];
        if (s & 0x01) r.push_back({x, y, x + 3, y + w, true});
        if (s & 0x02) r.push_back({x + 3 - w, y, x + 3, y + 2.8, true});
        if (s & 0x04) r.push_back({x + 3 - w, y + 2.2, x + 3, y + 5, true});
        if (s & 0x08) r.push_back({x, y + 5 - w, x + 3, y + 5, true});
        if (s & 0x10) r.push_back({x, y + 2.2, x + w, y + 5, true});
        if (s & 0x20) r.push_back({x, y, x + w, y + 2.8, true});
        if (s & 0x40) r.push_back({x, y + 2.2, x + 3, y + 2.8, true});
    }
    return r;
}

uint32_t timecodeBits(uint32_t code) {
    const uint32_t g = (code & 0xffffu) ^ ((code & 0xffffu) >> 1);
    // Parities over the even and the odd bits; the even one inverted, so a blank (all white) or
    // covered (all dark) panel never reads as a code.
    const uint32_t even = uint32_t(1 ^ parity(g & 0x5555u)), odd = uint32_t(parity(g & 0xaaaau));
    return g | (even << 16) | (odd << 17);
}

std::optional<uint32_t> timecodeFromBits(uint32_t bits) {
    if (bits >> kTimecodeBits) return std::nullopt;
    const uint32_t g = bits & 0xffffu;
    if (((bits >> 16) & 1u) != uint32_t(1 ^ parity(g & 0x5555u)) || ((bits >> 17) & 1u) != uint32_t(parity(g & 0xaaaau))) return std::nullopt;
    uint32_t v = g;
    for (uint32_t shift = g >> 1; shift; shift >>= 1) v ^= shift;
    return v;
}

int timecodeDifference(uint32_t later, uint32_t earlier) {
    int d = int((later - earlier) & 0xffffu);
    return d >= 32768 ? d - 65536 : d;
}

TimecodePlacement timecodePlacement(int width, int height) {
    TimecodePlacement p;
    p.cell = std::min(width * 0.9 / kTimecodePanelWidth, height * 0.6 / kTimecodePanelHeight);
    p.left = (width - kTimecodePanelWidth * p.cell) / 2;
    p.top = (height - kTimecodePanelHeight * p.cell) / 2;
    return p;
}

void drawTimecode(cv::Mat& image, int surfaceIndex, uint32_t code) {
    if (image.depth() != CV_8U) throw std::runtime_error("drawTimecode needs an 8-bit image");
    const TimecodePlacement p = timecodePlacement(image.cols, image.rows);
    // The pixels whose centres lie inside, as OpenGL fills a quad.
    auto edge = [](double v) { return int(std::ceil(v - 0.5)); };
    for (const auto& r : timecodeRects(surfaceIndex, code)) {
        const int x0 = std::max(0, edge(p.left + r.x0 * p.cell)), x1 = std::min(image.cols, edge(p.left + r.x1 * p.cell));
        const int y0 = std::max(0, edge(p.top + r.y0 * p.cell)), y1 = std::min(image.rows, edge(p.top + r.y1 * p.cell));
        if (x1 > x0 && y1 > y0) image(cv::Rect(x0, y0, x1 - x0, y1 - y0)).setTo(cv::Scalar::all(r.dark ? 0 : 255));
    }
}

std::optional<uint32_t> readTimecodeStraight(const cv::Mat& grey) {
    if (grey.type() != CV_8UC1) throw std::runtime_error("readTimecodeStraight needs an 8-bit grey image");
    const TimecodePlacement p = timecodePlacement(grey.cols, grey.rows);
    return readTimecodePanel(grey, [&](double x, double y) { return cv::Point2d{p.left + x * p.cell, p.top + y * p.cell}; });
}

} // namespace madoverse
