#include "madoverse/lid_angle.hpp"

#include <chrono>
#include <cmath>
#include <limits>

#if defined(__APPLE__)
#include <CoreFoundation/CoreFoundation.h>
#include <IOKit/hid/IOHIDDevice.h>
#include <IOKit/hid/IOHIDManager.h>
#endif

namespace madoverse {

#if defined(__APPLE__)
struct LidAngleSensor::Impl {
    IOHIDManagerRef manager = nullptr;
    CFSetRef set = nullptr;
    IOHIDDeviceRef device = nullptr;
    bool open = false;
};

LidAngleSensor::LidAngleSensor() : impl_(std::make_unique<Impl>()) {
    auto& p = *impl_;
    p.manager = IOHIDManagerCreate(kCFAllocatorDefault, kIOHIDOptionsTypeNone);
    const int values[] = {0x05AC, 0x8104, 0x20, 0x8A};
    const CFStringRef keys[] = {CFSTR(kIOHIDVendorIDKey), CFSTR(kIOHIDProductIDKey), CFSTR(kIOHIDPrimaryUsagePageKey), CFSTR(kIOHIDPrimaryUsageKey)};
    CFMutableDictionaryRef match = CFDictionaryCreateMutable(kCFAllocatorDefault, 4, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
    for (int i = 0; i < 4; ++i) {
        CFNumberRef n = CFNumberCreate(kCFAllocatorDefault, kCFNumberIntType, &values[i]);
        CFDictionarySetValue(match, keys[i], n);
        CFRelease(n);
    }
    IOHIDManagerSetDeviceMatching(p.manager, match);
    CFRelease(match);
    p.set = IOHIDManagerCopyDevices(p.manager);
    if (!p.set || CFSetGetCount(p.set) == 0) {
        error_ = "no lid angle sensor (0x05AC:0x8104, usage page 0x20, usage 0x8A)";
        return;
    }
    std::vector<const void*> devices(static_cast<size_t>(CFSetGetCount(p.set)));
    CFSetGetValues(p.set, devices.data());
    p.device = static_cast<IOHIDDeviceRef>(const_cast<void*>(devices.front()));
    const IOReturn opened = IOHIDDeviceOpen(p.device, kIOHIDOptionsTypeNone);
    if (opened != kIOReturnSuccess) {
        char text[64];
        std::snprintf(text, sizeof(text), "cannot open the lid angle sensor (IOReturn 0x%08x)", opened);
        error_ = text;
        return;
    }
    p.open = true;
}

LidAngleSensor::~LidAngleSensor() {
    auto& p = *impl_;
    if (p.open) IOHIDDeviceClose(p.device, kIOHIDOptionsTypeNone);
    if (p.set) CFRelease(p.set);
    if (p.manager) CFRelease(p.manager);
}

bool LidAngleSensor::available() const { return impl_->open; }

std::optional<int> LidAngleSensor::read(std::vector<uint8_t>* raw) {
    if (!impl_->open) return std::nullopt;
    uint8_t report[8] = {1};
    CFIndex length = sizeof(report);
    if (IOHIDDeviceGetReport(impl_->device, kIOHIDReportTypeInput, 1, report, &length) != kIOReturnSuccess || length < 3) return std::nullopt;
    if (raw) raw->assign(report, report + length);
    // Byte 0 is the report ID; the 9-bit angle follows, least significant bit first.
    return report[1] | ((report[2] & 0x01) << 8);
}
#else
struct LidAngleSensor::Impl {};
LidAngleSensor::LidAngleSensor() : impl_(std::make_unique<Impl>()), error_("the lid angle sensor is read on macOS only") {}
LidAngleSensor::~LidAngleSensor() = default;
bool LidAngleSensor::available() const { return false; }
std::optional<int> LidAngleSensor::read(std::vector<uint8_t>*) { return std::nullopt; }
#endif

double LidAngleMonitor::step(double& steadied, double& target, int& pending, double& pendingSinceS, double& lastS, int reading, double tS) {
    if (std::isnan(steadied)) {
        steadied = target = reading;
        pending = reading;
        pendingSinceS = lastS = tS;
        return steadied;
    }
    if (std::abs(reading - target) >= 2) target = reading;
    else if (reading != int(std::lround(target))) {
        if (reading != pending) pending = reading, pendingSinceS = tS;
        else if (tS - pendingSinceS >= 0.3) target = reading;
    } else pending = reading, pendingSinceS = tS;
    const double dt = std::max(0.0, tS - lastS);
    lastS = tS;
    steadied += (target - steadied) * (1 - std::exp(-dt / 0.25));
    return steadied;
}

LidAngleMonitor::LidAngleMonitor(int intervalMs) : angle_(std::numeric_limits<double>::quiet_NaN()) {
    auto sensor = std::make_shared<LidAngleSensor>();
    available_ = sensor->available();
    error_ = sensor->error();
    if (!available_) return;
    thread_ = std::thread([this, sensor, intervalMs] {
        double steadied = std::numeric_limits<double>::quiet_NaN(), target = 0, pendingSince = 0, last = 0;
        int pending = -1;
        const auto start = std::chrono::steady_clock::now();
        while (!stopping_.load()) {
            if (const auto r = sensor->read()) {
                raw_.store(*r);
                const double t = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
                angle_.store(step(steadied, target, pending, pendingSince, last, *r, t));
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(intervalMs));
        }
    });
}

LidAngleMonitor::~LidAngleMonitor() {
    stopping_.store(true);
    if (thread_.joinable()) thread_.join();
}

} // namespace madoverse
