// Writes the synthetic sources for the Studio checks (M6; no ffmpeg command, nothing downloaded):
//   DIR/landscape.mkv    640x360, 24 fps, 14 s: a 2 s pan, then a still camera with moving water
//                        and sensor noise for 12 s; a 440/660 Hz tone track
//   DIR/panorama360.mkv  1024x512 equirectangular (spherical metadata), 24 fps, 12 s, still, the
//                        ground scrolling near the horizon; azimuth and horizon marks
//   DIR/photo.jpg        960x540 still landscape
// With --hd also DIR/landscape1080.mkv: 1920x1080, 30 fps, 40 s (a 2 s pan, then still), for
// load measurements of a realistic import (about 0.4 GB; written only when asked).
#include "import_fixture.hpp"

extern "C" {
#include <libavutil/log.h>
}

#include <opencv2/imgcodecs.hpp>

#include <filesystem>
#include <iostream>
#include <string>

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
        cv::imwrite((dir / "photo.jpg").string(), noisy(shifted(texture(1200, 700, 33), 0, 0, 1, 960, 540), 1), {cv::IMWRITE_JPEG_QUALITY, 95});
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
