#pragma once

// The display timecode (SPEC 13.5, 18.3; docs/madoverse/stereo-displays.md, chapter 5): with
// madoverse-window --timecode every surface shows, in the middle, a panel with the render cycle's
// code: two ArUco markers (5x5, not the box markers' 4x4), 18 cells (the code's low 16 bits as a Gray
// code and two parity bits) and the code in seven-segment digits. All surfaces of a cycle show the
// same code, so a camera that films the screens together reads each screen's lag behind the others
// (the skew) and, with the Window's timecode log, in milliseconds (madoverse-display-timing).
#include <opencv2/core.hpp>

#include <array>
#include <cstdint>
#include <functional>
#include <optional>
#include <vector>

namespace madoverse {

// The markers' dictionary; surface k (configuration order) shows ids 2k (left) and 2k+1 (right).
constexpr const char* kTimecodeDictionary = "aruco_5x5_100";
constexpr int kTimecodeMaxSurfaces = 4;
constexpr int kTimecodeBits = 18;

// The panel in cells, x right and y down from its top-left corner.
constexpr double kTimecodePanelWidth = 32, kTimecodePanelHeight = 15;
struct TimecodeRect {
    double x0, y0, x1, y1; // cells
    bool dark;
};
// Everything drawn, in order: the white ground first, then the dark cells.
std::vector<TimecodeRect> timecodeRects(int surfaceIndex, uint32_t code);
// A marker's corners in cells: top-left, top-right, bottom-right, bottom-left (ArUco's order).
std::array<cv::Point2d, 4> timecodeMarkerCorners(int side); // 0 left, 1 right
cv::Point2d timecodeBitCentre(int bit);

uint32_t timecodeBits(uint32_t code);                        // the 18 cells (bit i: cell i dark)
std::optional<uint32_t> timecodeFromBits(uint32_t bits);     // the 16-bit code; nullopt on a parity error
int timecodeDifference(uint32_t later, uint32_t earlier);    // later - earlier in -32768..32767 (codes wrap)

// The panel on a surface image of width x height pixels (y down): the cell size and its top-left corner.
struct TimecodePlacement {
    double cell = 0, left = 0, top = 0;
};
TimecodePlacement timecodePlacement(int width, int height);

// Draws the panel into an 8-bit image (grey or BGR, y down), as the Window does (tests, offline).
void drawTimecode(cv::Mat& image, int surfaceIndex, uint32_t code);
// The panel read through a mapping from its cells to picture pixels (pixel centres at i + 0.5): the
// markers' borders give the black level, the ground the white; nullopt when the contrast is low, a
// cell is between the two (a picture taken while the screen changed) or the parity is wrong.
std::optional<uint32_t> readTimecodePanel(const cv::Mat& grey, const std::function<cv::Point2d(double, double)>& cellToPixel,
                                          double* contrast = nullptr);
// A surface image as drawn (y down, grey): the code at the known cells; nullopt when unreadable.
std::optional<uint32_t> readTimecodeStraight(const cv::Mat& grey);

// A camera picture (8-bit grey): every panel found by its markers (timecode_camera.cpp, with ArUco).
struct TimecodeReading {
    int surface = 0;                 // configuration index (marker id / 2)
    int markers = 0;                 // 1 or 2 markers found
    std::optional<uint32_t> code;    // none: unreadable (low contrast, parity, between two pictures)
    double contrast = 0;             // white - black, grey levels
    cv::Point2d centre;              // the panel's centre in the picture
};
// Needs ArUco (aruco.hpp); throws when this OpenCV has none.
std::vector<TimecodeReading> readTimecodes(const cv::Mat& grey);

} // namespace madoverse
