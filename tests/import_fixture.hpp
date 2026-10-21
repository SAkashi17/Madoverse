#pragma once

// Synthetic footage for the import checks (M6), written with libavcodec's libx264 (no ffmpeg
// command): textured landscape-like stills, moving water, sensor noise, camera moves, a tone
// track, and a 360x180 panorama with azimuth and horizon marks.
#include <opencv2/core.hpp>

#include <functional>
#include <string>

namespace madoverse::importfx {

struct ClipSpec {
    explicit ClipSpec(std::string p, int w = 640, int h = 360, int n = 192) : path(std::move(p)), width(w), height(h), frames(n) {}
    std::string path;                // .mkv (PCM audio allowed) or .mp4
    int width, height, frames, fpsNum = 24, fpsDen = 1;
    int rotationDegrees = 0;         // display matrix (clockwise)
    bool audio = false;              // stereo s16 48 kHz: 440 Hz left, 660 Hz right, phase from t = 0, amplitude 8000
    bool equirectangular = false;    // spherical metadata: equirectangular
    std::function<cv::Mat(int)> frame;
};
// libx264 near-lossless (crf 8), BT.709 limited.
void writeClip(const ClipSpec& spec);

cv::Mat texture(int w, int h, unsigned seed);                     // smooth noise, blocks and lines
cv::Mat noisy(const cv::Mat& m, unsigned seed, double sigma = 1.5); // sensor noise
// Rows [y0, h) replaced by `water` scrolled horizontally by offsetPx (wraps at the width).
cv::Mat withWater(const cv::Mat& base, const cv::Mat& water, int y0, double offsetPx);
// A w x h view of big's centre moved by (dx, dy) and zoomed by scale.
cv::Mat shifted(const cv::Mat& big, double dx, double dy, double scale, int w, int h);
// 360x180 panorama: hue wheel by azimuth (continuous across +-180), white horizon line, a red
// bar at azimuth 0, a blue bar at +90 (right), textured ground below the horizon.
cv::Mat panorama(int w, int h, double waterOffsetPx);
// M9 photos: a 1920x1080 landscape for 65 degrees (29.5 px/deg; level horizon with a light skyline,
// a dark sea with level swell lines, textured ground), and a 360x180 panorama that continues across
// 0/360 degrees (periodic colours, wrapped blocks).
cv::Mat landscape();
cv::Mat seamlessPanorama(int w, int h);

} // namespace madoverse::importfx
