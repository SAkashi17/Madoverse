// The display timecode in a camera picture (timecode.hpp): the panels found by their ArUco markers.
// Not part of the Window, which only draws the panels (madoverse-display-timing and the tests).
#include "madoverse/aruco.hpp"
#include "madoverse/timecode.hpp"

#include <opencv2/calib3d.hpp>
#include <opencv2/imgproc.hpp>

#include <map>
#include <stdexcept>

namespace madoverse {

std::vector<TimecodeReading> readTimecodes(const cv::Mat& grey) {
    if (grey.type() != CV_8UC1) throw std::runtime_error("readTimecodes needs an 8-bit grey image");
    std::map<int, std::array<std::optional<std::array<cv::Point2d, 4>>, 2>> panels;
    for (const auto& f : arucoDetect(grey, kTimecodeDictionary))
        if (f.id >= 0 && f.id < 2 * kTimecodeMaxSurfaces) panels[f.id / 2][f.id % 2] = f.corners;
    std::vector<TimecodeReading> out;
    for (const auto& [surface, sides] : panels) {
        std::vector<cv::Point2f> from, to;
        for (int side = 0; side < 2; ++side)
            if (sides[side]) {
                const auto cells = timecodeMarkerCorners(side);
                for (int k = 0; k < 4; ++k) {
                    from.emplace_back(float(cells[k].x), float(cells[k].y));
                    // ArUco's corners have the first pixel's centre at 0; the reader's at 0.5.
                    to.emplace_back(float((*sides[side])[k].x + 0.5), float((*sides[side])[k].y + 0.5));
                }
            }
        const cv::Mat h = from.size() == 8 ? cv::findHomography(from, to, 0) : cv::getPerspectiveTransform(from, to);
        if (h.empty()) continue;
        auto toPixel = [&](double x, double y) {
            const double* m = h.ptr<double>();
            const double w = m[6] * x + m[7] * y + m[8];
            return cv::Point2d{(m[0] * x + m[1] * y + m[2]) / w, (m[3] * x + m[4] * y + m[5]) / w};
        };
        TimecodeReading r;
        r.surface = surface;
        r.markers = int(from.size() / 4);
        r.code = readTimecodePanel(grey, toPixel, &r.contrast);
        r.centre = toPixel(kTimecodePanelWidth / 2, kTimecodePanelHeight / 2);
        out.push_back(r);
    }
    return out;
}

} // namespace madoverse
