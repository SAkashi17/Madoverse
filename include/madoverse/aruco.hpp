#pragma once

// ArUco markers through OpenCV for the marker tool (madoverse-make-markers) and the synthetic checks.
// The Window never detects markers: the phone does, and the Window solves the pose from the corners
// (marker_pose.hpp). OpenCV 4.7+ has ArUco in objdetect; Ubuntu's 4.6 has it in opencv_contrib.
#include <opencv2/core.hpp>

#include <array>
#include <string>
#include <vector>

namespace madoverse {

bool arucoAvailable(); // false when this OpenCV has no ArUco (the functions below then throw)

// The marker's cells including its one-cell black border, (bits + 2) x (bits + 2): 0 black, 255 white.
// Row 0 is the top of the printed marker.
cv::Mat arucoCells(const std::string& dictionary, int id);

struct ArucoFound {
    int id = 0;
    std::array<cv::Point2d, 4> corners{}; // top-left, top-right, bottom-right, bottom-left; sub-pixel
};
// OpenCV's detector with sub-pixel corner refinement, on an 8-bit grey image.
std::vector<ArucoFound> arucoDetect(const cv::Mat& grey, const std::string& dictionary);

} // namespace madoverse
