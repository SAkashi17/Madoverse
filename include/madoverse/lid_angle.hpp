#pragma once

// The lid (hinge) angle sensor of Apple Silicon MacBook Pros (macOS, IOKit HID, read-only; Apple's
// 0x05AC:0x8104, usage page 0x20, usage 0x8A, input report 1 with a 9-bit angle in degrees:
// 0 closed, about 90 upright, larger when tilted back; docs/madoverse/macos-port.md, chapter 5).
// Elsewhere it is unavailable. Used by madoverse-lid-angle and, with runtime screen_tilt
// "lid_sensor", by the Window to keep a level scene level as the lid moves.
#include <atomic>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <thread>
#include <vector>

namespace madoverse {

class LidAngleSensor {
public:
    LidAngleSensor();
    ~LidAngleSensor();
    LidAngleSensor(const LidAngleSensor&) = delete;
    LidAngleSensor& operator=(const LidAngleSensor&) = delete;
    bool available() const;
    const std::string& error() const { return error_; }
    // One reading in whole degrees; raw: the report bytes (report ID first).
    std::optional<int> read(std::vector<uint8_t>* raw = nullptr);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
    std::string error_;
};

// The sensor's angle followed on a thread (every intervalMs), steadied: a change of 2 degrees or more
// is taken at once, a 1-degree change only after it lasts 0.3 s (the sensor flickers between
// neighbours), and the angle moves to it with a time constant of 0.25 s.
class LidAngleMonitor {
public:
    explicit LidAngleMonitor(int intervalMs = 50);
    ~LidAngleMonitor();
    bool available() const { return available_; }
    const std::string& error() const { return error_; }
    double angleDeg() const { return angle_.load(); } // steadied (NaN until the first reading)
    int rawDeg() const { return raw_.load(); }        // the last reading (-1 before)
    // The steadying, one reading at a time (for tests): the steadied angle after a reading at t seconds.
    static double step(double& steadied, double& target, int& pending, double& pendingSinceS, double& lastS, int reading, double tS);

private:
    bool available_ = false;
    std::string error_;
    std::atomic<double> angle_;
    std::atomic<int> raw_{-1};
    std::atomic<bool> stopping_{false};
    std::thread thread_;
};

} // namespace madoverse
