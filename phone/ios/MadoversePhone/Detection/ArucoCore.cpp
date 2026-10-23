// ArUco detection with OpenCV's objdetect (4.7+, 5.x), the same detector and refinement as the Mac's tests
// (src/madoverse/aruco.cpp: CORNER_REFINE_SUBPIX). Only core, imgproc and objdetect are used.
#include "ArucoCore.hpp"

#include <stdexcept>

#if defined(__has_include)
#if __has_include(<opencv2/objdetect/aruco_detector.hpp>)
#define MDV_HAVE_ARUCO 1
#endif
#endif

#ifdef MDV_HAVE_ARUCO
#include <opencv2/core.hpp>
#include <opencv2/core/version.hpp>
#include <opencv2/objdetect/aruco_detector.hpp>
#endif

namespace mdvphone {

namespace {

const char* const kDictionaries[] = {"aruco_4x4_50", "aruco_4x4_100", "aruco_5x5_100", "aruco_6x6_250", "apriltag_36h11"};

}  // namespace

bool ArucoCore::knownDictionary(const std::string& dictionary) {
    for (const char* name : kDictionaries) {
        if (dictionary == name) return true;
    }
    return false;
}

#ifdef MDV_HAVE_ARUCO

namespace {

cv::aruco::PredefinedDictionaryType predefined(const std::string& dictionary) {
    if (dictionary == "aruco_4x4_50") return cv::aruco::DICT_4X4_50;
    if (dictionary == "aruco_4x4_100") return cv::aruco::DICT_4X4_100;
    if (dictionary == "aruco_5x5_100") return cv::aruco::DICT_5X5_100;
    if (dictionary == "aruco_6x6_250") return cv::aruco::DICT_6X6_250;
    if (dictionary == "apriltag_36h11") return cv::aruco::DICT_APRILTAG_36h11;
    throw std::invalid_argument("unknown marker dictionary: " + dictionary);
}

}  // namespace

struct ArucoCore::Impl {
    cv::aruco::ArucoDetector detector;
    std::vector<std::vector<cv::Point2f>> corners;
    std::vector<int> ids;

    Impl(const std::string& dictionary, const ArucoOptions& options)
        : detector(cv::aruco::getPredefinedDictionary(predefined(dictionary)), parameters(options)) {}

    static cv::aruco::DetectorParameters parameters(const ArucoOptions& options) {
        cv::aruco::DetectorParameters p;
        p.cornerRefinementMethod = cv::aruco::CORNER_REFINE_SUBPIX;
        if (options.fast) {
            p.useAruco3Detection = true;
            p.minSideLengthCanonicalImg = 32;
            // Markers of about 20 px and more in a 1920-pixel image (the Window needs 12 px at least).
            p.minMarkerLengthRatioOriginalImg = 0.01f;
        }
        return p;
    }
};

ArucoCore::ArucoCore(const std::string& dictionary, ArucoOptions options) : impl_(new Impl(dictionary, options)) {}

ArucoCore::~ArucoCore() = default;

std::vector<FoundMarker> ArucoCore::detect(const std::uint8_t* grey, int width, int height, std::size_t stride) {
    std::vector<FoundMarker> found;
    if (!grey || width <= 0 || height <= 0 || stride < static_cast<std::size_t>(width)) return found;
    // A header over the caller's buffer: no copy, and nothing of the image is kept after the call.
    const cv::Mat image(height, width, CV_8UC1, const_cast<std::uint8_t*>(grey), stride);
    impl_->corners.clear();
    impl_->ids.clear();
    impl_->detector.detectMarkers(image, impl_->corners, impl_->ids);
    found.reserve(impl_->ids.size());
    for (std::size_t i = 0; i < impl_->ids.size() && i < impl_->corners.size(); ++i) {
        if (impl_->corners[i].size() != 4) continue;
        FoundMarker m;
        m.id = impl_->ids[i];
        for (int k = 0; k < 4; ++k) {
            m.x[k] = impl_->corners[i][k].x;
            m.y[k] = impl_->corners[i][k].y;
        }
        found.push_back(m);
    }
    return found;
}

bool ArucoCore::available() { return true; }

std::string ArucoCore::openCVVersion() { return CV_VERSION; }

#else  // no OpenCV: the app runs without marker detection

struct ArucoCore::Impl {};

ArucoCore::ArucoCore(const std::string& dictionary, ArucoOptions) : impl_(new Impl) {
    if (!knownDictionary(dictionary)) throw std::invalid_argument("unknown marker dictionary: " + dictionary);
}

ArucoCore::~ArucoCore() = default;

std::vector<FoundMarker> ArucoCore::detect(const std::uint8_t*, int, int, std::size_t) { return {}; }

bool ArucoCore::available() { return false; }

std::string ArucoCore::openCVVersion() { return ""; }

#endif

}  // namespace mdvphone
