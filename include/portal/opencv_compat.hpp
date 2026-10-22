#pragma once

// OpenCV 5 (Homebrew on macOS, docs/madoverse/macos-port.md) moved functions out of calib3d and
// imgproc: chessboards to objdetect, feature tracking to features, 2-D/3-D geometry to geometry.
// With OpenCV 4.6 (the Ubuntu Window) this header adds nothing.
#include <opencv2/core/version.hpp>
#if CV_VERSION_MAJOR >= 5
#include <opencv2/calib.hpp>
#include <opencv2/features.hpp>
#include <opencv2/geometry.hpp>
#include <opencv2/objdetect.hpp>
#endif
