#pragma once

// Photos as the import reads them (SPEC 5.1 I1; the user, 2026-10-27): OpenCV's decoder for the formats it reads (a
// JPEG's orientation applied), and on macOS the system's ImageIO for HEIC and HEIF - an iPhone's photos - also upright,
// converted to sRGB (an iPhone's Display P3 included). Elsewhere a HEIC photo is refused with the reason.
#include <opencv2/core.hpp>

#include <optional>
#include <string>

namespace madoverse {

bool isImagePath(const std::string& path); // the import's photo extensions, HEIC and HEIF included
bool isHeifPath(const std::string& path);  // .heic, .heif
bool heifReadable();                       // HEIC and HEIF can be decoded here (macOS)

// BGR (cv::IMREAD_COLOR) or grey (cv::IMREAD_GRAYSCALE), upright; empty when it cannot be read, with the reason.
cv::Mat readImageFile(const std::string& path, int flags, std::string* reason = nullptr);

// The 35 mm equivalent focal length recorded with the photo (EXIF FocalLengthIn35mmFilm, 0xA405): read from a
// JPEG's APP1 segment, or through ImageIO on macOS for any format (HEIC, PNG, TIFF); nullopt when absent.
std::optional<double> photoFocal35(const std::string& path);

} // namespace madoverse
