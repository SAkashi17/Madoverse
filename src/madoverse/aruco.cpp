// ArUco through OpenCV: objdetect in 4.7+, opencv_contrib's aruco in 4.6 (aruco.hpp).
#include "madoverse/aruco.hpp"

#include "madoverse/marker_pose.hpp"

#include <opencv2/core/version.hpp>
#include <opencv2/imgproc.hpp>

#include <stdexcept>

#if CV_VERSION_MAJOR > 4 || (CV_VERSION_MAJOR == 4 && CV_VERSION_MINOR >= 7)
#include <opencv2/objdetect/aruco_detector.hpp>
#define MADOVERSE_ARUCO 2
#elif defined(__has_include)
#if __has_include(<opencv2/aruco.hpp>)
#include <opencv2/aruco.hpp>
#define MADOVERSE_ARUCO 1
#endif
#endif
#ifndef MADOVERSE_ARUCO
#define MADOVERSE_ARUCO 0
#endif

namespace madoverse {
namespace {

#if MADOVERSE_ARUCO
int predefined(const std::string& dictionary) {
    if (dictionary == "aruco_4x4_50") return cv::aruco::DICT_4X4_50;
    if (dictionary == "aruco_4x4_100") return cv::aruco::DICT_4X4_100;
    if (dictionary == "aruco_5x5_100") return cv::aruco::DICT_5X5_100;
    if (dictionary == "aruco_6x6_250") return cv::aruco::DICT_6X6_250;
    if (dictionary == "apriltag_36h11") return cv::aruco::DICT_APRILTAG_36h11;
    throw std::runtime_error("unknown marker dictionary: " + dictionary);
}
#endif

void checkId(const std::string& dictionary, int id) {
    const int size = markerDictionarySize(dictionary);
    if (size == 0) throw std::runtime_error("unknown marker dictionary: " + dictionary);
    if (id < 0 || id >= size) throw std::runtime_error("marker id " + std::to_string(id) + " outside " + dictionary);
}

} // namespace

bool arucoAvailable() { return MADOVERSE_ARUCO != 0; }

cv::Mat arucoCells(const std::string& dictionary, int id) {
    checkId(dictionary, id);
#if MADOVERSE_ARUCO == 2
    const cv::aruco::Dictionary d = cv::aruco::getPredefinedDictionary(predefined(dictionary));
    const int cells = d.markerSize + 2;
    cv::Mat image;
    cv::aruco::generateImageMarker(d, id, cells, image, 1);
#elif MADOVERSE_ARUCO == 1
    const cv::Ptr<cv::aruco::Dictionary> d = cv::aruco::getPredefinedDictionary(predefined(dictionary));
    const int cells = d->markerSize + 2;
    cv::Mat image;
    cv::aruco::drawMarker(d, id, cells, image, 1);
#else
    throw std::runtime_error("this OpenCV has no ArUco (OpenCV 4.7+, or opencv_contrib's aruco with 4.6)");
#endif
#if MADOVERSE_ARUCO
    cv::Mat out;
    cv::threshold(image, out, 127, 255, cv::THRESH_BINARY);
    return out;
#endif
}

std::vector<ArucoFound> arucoDetect(const cv::Mat& grey, const std::string& dictionary) {
    if (grey.type() != CV_8UC1) throw std::runtime_error("arucoDetect needs an 8-bit grey image");
    std::vector<std::vector<cv::Point2f>> corners;
    std::vector<int> ids;
#if MADOVERSE_ARUCO == 2
    cv::aruco::DetectorParameters parameters;
    parameters.cornerRefinementMethod = cv::aruco::CORNER_REFINE_SUBPIX;
    const cv::aruco::ArucoDetector detector(cv::aruco::getPredefinedDictionary(predefined(dictionary)), parameters);
    detector.detectMarkers(grey, corners, ids);
#elif MADOVERSE_ARUCO == 1
    const cv::Ptr<cv::aruco::DetectorParameters> parameters = cv::aruco::DetectorParameters::create();
    parameters->cornerRefinementMethod = cv::aruco::CORNER_REFINE_SUBPIX;
    cv::aruco::detectMarkers(grey, cv::aruco::getPredefinedDictionary(predefined(dictionary)), corners, ids, parameters);
#else
    (void)dictionary;
    throw std::runtime_error("this OpenCV has no ArUco (OpenCV 4.7+, or opencv_contrib's aruco with 4.6)");
#endif
    std::vector<ArucoFound> out;
    for (size_t i = 0; i < ids.size() && i < corners.size(); ++i) {
        if (corners[i].size() != 4) continue;
        ArucoFound f;
        f.id = ids[i];
        for (int j = 0; j < 4; ++j) f.corners[j] = corners[i][j];
        out.push_back(f);
    }
    return out;
}

} // namespace madoverse
