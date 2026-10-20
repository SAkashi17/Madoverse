#pragma once

// Synthetic media for the M4 tests, written with FFmpeg's own encoders (no ffmpeg command).
// Every video frame carries its index as 12 black/white blocks along the top, a red orientation
// marker in the top-left corner, colour patches with known BT.709-coded R'G'B' values, and a
// background grey that changes with the index.
#include <algorithm>
#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace madoverse::fixture {

struct VideoSpec {
    std::string path;                   // container from the extension (.mkv, .mp4, .mov)
    int width = 320, height = 240, frames = 48;
    int fpsNum = 24, fpsDen = 1;
    std::vector<int> durationsMs;       // per-frame durations (VFR); empty: constant fps
    int64_t firstPtsMs = 0;             // non-zero start
    int maxBFrames = 2;
    int timeBaseDen = 1000;             // encoder and stream time base 1/timeBaseDen (the muxer may change it)
    int sarNum = 1, sarDen = 1;
    int rotationDegrees = 0;            // display rotation metadata (clockwise)
    bool fullRange = false;
    bool bt601 = false;                 // encode and tag with the BT.601 matrix instead of BT.709
    bool writeDurations = true;         // packet durations (false: the reader must infer the last one)
    // Optional: every frame one uniform R'G'B' colour (0..1, BT.709-coded) instead of the pattern.
    bool uniform = false;
    std::array<double, 3> uniformColour{0.5, 0.5, 0.5};
};

// What was written: frame starts and the end of the last frame, in ns from the first frame
// (computed here from the written ticks, independently of the code under test).
struct WrittenVideo {
    std::vector<int64_t> startsNs;
    int64_t endNs = 0;
};
WrittenVideo writeVideo(const VideoSpec& spec);

// Reads the 12-bit frame code from a decoded top-row-first RGBA image of the pattern; -1 if absent.
int readFrameCode(const uint8_t* rgba, int width, int height);

// Patch rectangles and their R'G'B' values (0..1): gray 25/50/75 %, red, green, blue.
struct Patch {
    int x, y, w, h;
    std::array<double, 3> rgb;
};
std::vector<Patch> patches(int width, int height);
// Background grey (R'=G'=B') of frame index: 0.2 + 0.04 * (index % 16), so neighbouring frames differ.
double backgroundLevel(int index);

struct AudioSpec {
    std::string path;                   // .wav (PCM s16) or .m4a (AAC)
    double seconds = 4;
    int sampleRate = 48000;
    int channels = 2;
    double toneHz = 440;                // continuous sine at -12 dBFS
};
void writeAudio(const AudioSpec& spec);

} // namespace madoverse::fixture
