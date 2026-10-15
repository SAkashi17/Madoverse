#pragma once

#include "portal/tracking.hpp"
#include <opencv2/core.hpp>
#include <string>
#include <vector>

namespace portal {
struct ChessboardSpec { int cols=0,rows=0; double squareM=0; };
struct CameraCalibrationResult {
    int width=0,height=0;
    cv::Matx33d cameraMatrix=cv::Matx33d::eye();
    std::vector<double> distortion;
    double rmsPx=0;
    std::vector<double> perViewRmsPx;
};
struct ExtrinsicCalibrationResult {
    Mat4 worldFromCamera=Mat4::identity();
    cv::Vec3d rotationCameraFromBoard{},translationCameraFromBoard{};
    double rmsPx=0;
};
std::vector<cv::Point3f> chessboardPoints(const ChessboardSpec&);
CameraCalibrationResult calibrateCameraObservations(const ChessboardSpec&,cv::Size imageSize,
                                                    const std::vector<std::vector<cv::Point2f>>& observations);
ExtrinsicCalibrationResult calibrateCameraExtrinsic(const ChessboardSpec&,
                                                   const std::vector<cv::Point2f>& imagePoints,
                                                   const CameraCalibrationResult&,
                                                   const Mat4& worldFromBoard);
int calibrationMain(int argc,char** argv);
} // namespace portal
