// madoverse-lid-angle (macOS only): reads the lid (hinge) angle sensor of Apple Silicon MacBook Pros
// through IOKit HID, read-only (docs/madoverse/macos-port.md, chapter 5). The device is Apple's
// 0x05AC:0x8104 with the sensor usage page 0x20 and usage 0x8A; its report descriptor declares
// report 1 as an input report with one 9-bit field, logical 0..360, in degrees. The raw report is
// printed with the decoded value so a different machine or macOS version shows what it returns.
#include "madoverse/lid_angle.hpp"

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <thread>
#include <vector>

namespace {

void usage() {
    std::puts("madoverse-lid-angle [--samples N] [--interval-ms M]\n"
              "  Reads the lid angle sensor (0x05AC:0x8104, usage page 0x20, usage 0x8A) N times (default 1)\n"
              "  and prints one JSON object per sample: the raw input report 1 and the angle in degrees\n"
              "  (0 closed, about 90 upright, larger when tilted back). Opens no camera or window.\n"
              "Exit codes: 0 ok, 1 usage, 3 no sensor or no report.");
}

} // namespace

int main(int argc, char** argv) {
    int samples = 1, intervalMs = 200;
    for (int i = 1; i < argc; ++i) {
        const std::string key = argv[i];
        if (key == "--help") {
            usage();
            return 0;
        }
        if (i + 1 >= argc) {
            usage();
            return 1;
        }
        const int value = std::atoi(argv[++i]);
        if (key == "--samples" && value >= 1 && value <= 100000) samples = value;
        else if (key == "--interval-ms" && value >= 10 && value <= 60000) intervalMs = value;
        else {
            usage();
            return 1;
        }
    }
    madoverse::LidAngleSensor sensor;
    if (!sensor.available()) {
        std::printf("{\"ok\": false, \"error\": \"%s\"}\n", sensor.error().c_str());
        return 3;
    }
    int failures = 0;
    for (int s = 0; s < samples; ++s) {
        std::vector<uint8_t> report;
        const auto angle = sensor.read(&report);
        const auto t = std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
        if (!angle) {
            std::printf("{\"ok\": false, \"t_s\": %.3f, \"error\": \"no report 1\"}\n", t);
            ++failures;
        } else {
            std::string hex;
            char byte[4];
            for (uint8_t v : report) {
                std::snprintf(byte, sizeof(byte), "%02x", v);
                hex += byte;
            }
            std::printf("{\"ok\": true, \"t_s\": %.3f, \"report_hex\": \"%s\", \"angle_deg\": %d, \"screen_tilt_back_deg\": %d}\n", t,
                        hex.c_str(), *angle, *angle - 90);
        }
        std::fflush(stdout);
        if (s + 1 < samples) std::this_thread::sleep_for(std::chrono::milliseconds(intervalMs));
    }
    return failures == samples ? 3 : 0;
}
