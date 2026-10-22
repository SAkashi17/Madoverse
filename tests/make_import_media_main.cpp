// Writes the synthetic sources for the Studio checks (M6; no ffmpeg command, nothing downloaded):
//   DIR/landscape.mkv    640x360, 24 fps, 14 s: a 2 s pan, then a still camera with moving water
//                        and sensor noise for 12 s; a 440/660 Hz tone track
//   DIR/panorama360.mkv  1024x512 equirectangular (spherical metadata), 24 fps, 12 s, still, the
//                        ground scrolling near the horizon; azimuth and horizon marks
//   DIR/photo.jpg        1920x1080 landscape for 65 degrees (passes the image checks, SPEC 5.4)
//   DIR/photo_tilted.jpg the same with the horizon rising 1.5 degrees to the right
//   DIR/photo_small.jpg  the same at 960x540 (too few pixels per degree)
//   DIR/panorama_cyl.jpg 1800x600 cylindrical panorama of 180 x 60 degrees (10 px/deg)
//   DIR/photo360.jpg     2048x1024 360x180 panorama, continuous across 0/360 degrees
//   DIR/pan.mkv          640x360, 24 fps, 8 s, the camera panning throughout (no still segment)
// With --hd also DIR/landscape1080.mkv: 1920x1080, 30 fps, 40 s (a 2 s pan, then still), for
// load measurements of a realistic import (about 0.4 GB; written only when asked).
#include "import_fixture.hpp"

extern "C" {
#include <libavutil/log.h>
}

#include <opencv2/imgcodecs.hpp>
#include <opencv2/imgproc.hpp>
#include "portal/opencv_compat.hpp"

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <iostream>
#include <string>
#include <vector>

using namespace madoverse::importfx;

int main(int argc, char** argv) {
    const bool hd = argc == 3 && std::string(argv[2]) == "--hd";
    if (argc != 2 && !hd) {
        std::cerr << "usage: madoverse-make-import-media DIR [--hd]\n";
        return 1;
    }
    av_log_set_level(AV_LOG_ERROR);
    try {
        const std::filesystem::path dir = argv[1];
        std::filesystem::create_directories(dir);
        const cv::Mat land = texture(800, 500, 31), water = texture(640, 360, 32);
        ClipSpec clip((dir / "landscape.mkv").string(), 640, 360, 14 * 24);
        clip.audio = true;
        clip.frame = [&](int i) {
            const double x = i < 48 ? (i - 48) * 1.0 : 0.0; // pan into place, then hold
            return noisy(withWater(shifted(land, x, 0, 1, 640, 360), water, 270, i * 2.5), unsigned(i));
        };
        writeClip(clip);
        ClipSpec pano((dir / "panorama360.mkv").string(), 1024, 512, 12 * 24);
        pano.equirectangular = true;
        pano.frame = [&](int i) { return noisy(panorama(1024, 512, i * 1.5), unsigned(i), 1.0); };
        writeClip(pano);
        const std::vector<int> jpeg{cv::IMWRITE_JPEG_QUALITY, 95};
        const cv::Mat photo = noisy(landscape(), 1);
        cv::imwrite((dir / "photo.jpg").string(), photo, jpeg);
        cv::Mat tilted, small;
        cv::warpAffine(photo, tilted, cv::getRotationMatrix2D({photo.cols / 2.f, photo.rows / 2.f}, 1.5, 1.1), photo.size(), cv::INTER_LINEAR, cv::BORDER_REFLECT);
        cv::imwrite((dir / "photo_tilted.jpg").string(), tilted, jpeg);
        cv::resize(photo, small, {960, 540}, 0, 0, cv::INTER_AREA);
        cv::imwrite((dir / "photo_small.jpg").string(), small, jpeg);
        // Cylindrical: x proportional to the azimuth, y to the tangent of the elevation.
        const cv::Mat sphere = seamlessPanorama(3600, 1800);
        cv::Mat cylinder(600, 1800, CV_8UC3);
        const double fy = 300 / std::tan(30 * 3.14159265358979323846 / 180);
        for (int y = 0; y < 600; ++y)
            for (int x = 0; x < 1800; ++x) {
                const double az = ((x + 0.5) / 1800 - 0.5) * 180, el = std::atan((300 - y - 0.5) / fy) * 180 / 3.14159265358979323846;
                cylinder.at<cv::Vec3b>(y, x) = sphere.at<cv::Vec3b>(std::clamp(int((0.5 - el / 180) * 1800), 0, 1799), (int((az / 360 + 0.5) * 3600) + 3600) % 3600);
            }
        cv::imwrite((dir / "panorama_cyl.jpg").string(), noisy(cylinder, 2), jpeg);
        cv::imwrite((dir / "photo360.jpg").string(), noisy(seamlessPanorama(2048, 1024), 3), jpeg);
        ClipSpec pan((dir / "pan.mkv").string(), 640, 360, 8 * 24);
        pan.frame = [&](int i) { return noisy(shifted(land, i * 1.5 - 140, 0, 1, 640, 360), unsigned(i)); };
        writeClip(pan);
        if (hd) {
            const cv::Mat bigLand = texture(2400, 1500, 41), bigWater = texture(1920, 1080, 42);
            ClipSpec big((dir / "landscape1080.mkv").string(), 1920, 1080, 40 * 30);
            big.fpsNum = 30;
            big.audio = true;
            big.frame = [&](int i) {
                const double x = i < 60 ? (i - 60) * 2.0 : 0.0;
                return noisy(withWater(shifted(bigLand, x, 0, 1, 1920, 1080), bigWater, 800, i * 4.0), unsigned(i));
            };
            writeClip(big);
        }
    } catch (const std::exception& e) {
        std::cerr << "madoverse-make-import-media: " << e.what() << "\n";
        return 1;
    }
    return 0;
}
