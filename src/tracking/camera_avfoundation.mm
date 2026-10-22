// AVFoundation capture for macOS (docs/madoverse/macos-port.md, step 4). Compiled with ARC.
#include "camera_avfoundation.hpp"
#include "portal/tracking.hpp"

#include <opencv2/core.hpp>
#include <opencv2/imgproc.hpp>

#import <AVFoundation/AVFoundation.h>
#import <CoreMedia/CoreMedia.h>
#import <CoreVideo/CoreVideo.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdlib>
#include <mutex>
#include <sstream>
#include <stdexcept>
#include <vector>

namespace portal::avfoundation {
namespace {

// The newest delivered frame, shared by the capture queue and the reader.
struct Slot {
    std::mutex mutex;
    std::condition_variable ready;
    CVPixelBufferRef newest = nullptr; // retained; converted by the reader, as V4L2 decodes in next()
    int64_t receivedNs = 0; // the frame's time: its capture time stamp when the camera gives one
    bool stamped = false;   // receivedNs came from the capture time stamp, not from the delivery
    uint64_t delivered = 0; // frames received since the last take (the replaced ones included)
    uint64_t dropped = 0;   // frames AVFoundation dropped since the last take (the reader was late)
    std::string error;      // the session failed or the camera went away
    int scale = 1;
    int width = 0, height = 0;      // the requested mode; frames of another size are dropped
    uint64_t mismatched = 0;        // consecutive dropped frames (the format still switching)
    // Capture (presentation time stamp, host clock) to delivery: the camera's own lag.
    std::vector<double> delayMs;
    void replace(CVPixelBufferRef buffer) {
        if (newest) CVPixelBufferRelease(newest);
        newest = buffer;
    }
};

NSArray<AVCaptureDevice*>* videoDevices() {
    NSArray<AVCaptureDeviceType>* types = @[ AVCaptureDeviceTypeBuiltInWideAngleCamera, AVCaptureDeviceTypeExternal ];
    AVCaptureDeviceDiscoverySession* discovery =
        [AVCaptureDeviceDiscoverySession discoverySessionWithDeviceTypes:types
                                                               mediaType:AVMediaTypeVideo
                                                                position:AVCaptureDevicePositionUnspecified];
    return discovery.devices;
}

std::string text(NSString* s) { return s ? std::string(s.UTF8String) : std::string(); }

AVCaptureDevice* findDevice(const std::string& name) {
    NSArray<AVCaptureDevice*>* all = videoDevices();
    if (name.empty() || name == "default") {
        AVCaptureDevice* d = [AVCaptureDevice defaultDeviceWithMediaType:AVMediaTypeVideo];
        return d ? d : all.firstObject;
    }
    std::string index = name;
    if (index.rfind("/dev/video", 0) == 0) index = index.substr(10); // the Linux default setting
    if (!index.empty() && index.find_first_not_of("0123456789") == std::string::npos) {
        const unsigned long i = std::strtoul(index.c_str(), nullptr, 10);
        return i < all.count ? all[i] : nil;
    }
    for (AVCaptureDevice* d in all)
        if (text(d.uniqueID) == name) return d;
    for (AVCaptureDevice* d in all)
        if (text(d.localizedName).find(name) != std::string::npos) return d;
    return nil;
}

std::string modeText(AVCaptureDeviceFormat* f) {
    const CMVideoDimensions dim = CMVideoFormatDescriptionGetDimensions(f.formatDescription);
    double lo = 1e9, hi = 0;
    for (AVFrameRateRange* r in f.videoSupportedFrameRateRanges) {
        lo = std::min(lo, r.minFrameRate);
        hi = std::max(hi, r.maxFrameRate);
    }
    std::ostringstream out;
    out << dim.width << "x" << dim.height << "@" << lo << "-" << hi << "fps";
    return out.str();
}

void requireAccess() {
    switch ([AVCaptureDevice authorizationStatusForMediaType:AVMediaTypeVideo]) {
    case AVAuthorizationStatusAuthorized: return;
    case AVAuthorizationStatusNotDetermined: {
        // macOS asks once, on behalf of the app that started this process (Terminal, ...).
        auto done = std::make_shared<std::pair<std::mutex, std::condition_variable>>();
        auto decided = std::make_shared<std::atomic<int>>(-1);
        [AVCaptureDevice requestAccessForMediaType:AVMediaTypeVideo
                                 completionHandler:^(BOOL granted) {
                                     std::lock_guard<std::mutex> lock(done->first);
                                     decided->store(granted ? 1 : 0);
                                     done->second.notify_all();
                                 }];
        std::unique_lock<std::mutex> lock(done->first);
        done->second.wait_for(lock, std::chrono::minutes(2), [&] { return decided->load() >= 0; });
        if (decided->load() == 1) return;
        throw std::runtime_error("camera access was not granted (System Settings > Privacy & Security > Camera)");
    }
    default:
        throw std::runtime_error("camera access is denied or restricted for this app (System Settings > Privacy & Security > Camera)");
    }
}

} // namespace
} // namespace portal::avfoundation

@interface MadoverseFrameReceiver : NSObject <AVCaptureVideoDataOutputSampleBufferDelegate>
@property(nonatomic, assign) portal::avfoundation::Slot* slot;
@end

@implementation MadoverseFrameReceiver
// Only keeps the newest buffer: the conversion runs on the reader's thread, so the camera queue is
// never late and AVFoundation drops nothing it would not drop for a slow reader.
- (void)captureOutput:(AVCaptureOutput*)output
    didOutputSampleBuffer:(CMSampleBufferRef)sampleBuffer
           fromConnection:(AVCaptureConnection*)connection {
    (void)output;
    (void)connection;
    const int64_t received = portal::monotonicNowNs();
    const CMTime hostNow = CMClockGetTime(CMClockGetHostTimeClock());
    const CMTime pts = CMSampleBufferGetPresentationTimeStamp(sampleBuffer);
    CVImageBufferRef image = CMSampleBufferGetImageBuffer(sampleBuffer);
    if (!image) return;
    auto* slot = self.slot;
    const int width = static_cast<int>(CVPixelBufferGetWidth(image));
    const int height = static_cast<int>(CVPixelBufferGetHeight(image));
    {
        std::lock_guard<std::mutex> lock(slot->mutex);
        if (width != slot->width || height != slot->height) {
            ++slot->mismatched; // frames from before the requested format took effect
            return;
        }
        slot->mismatched = 0;
        // The capture time stamp is on the host clock; the window's clock is steady_clock. The
        // capture-to-delivery lag measured on the host clock moves it onto the delivery time.
        const bool stamped = CMTIME_IS_VALID(pts) && CMTIME_IS_VALID(hostNow);
        const double lagSeconds = stamped ? CMTimeGetSeconds(CMTimeSubtract(hostNow, pts)) : 0;
        const bool plausible = stamped && lagSeconds >= 0 && lagSeconds < 1;
        if (plausible && slot->delayMs.size() < 100000) slot->delayMs.push_back(lagSeconds * 1e3);
        slot->replace(CVPixelBufferRetain(image));
        slot->receivedNs = plausible ? received - static_cast<int64_t>(std::llround(lagSeconds * 1e9)) : received;
        slot->stamped = plausible;
        ++slot->delivered;
    }
    slot->ready.notify_one();
}
- (void)captureOutput:(AVCaptureOutput*)output
    didDropSampleBuffer:(CMSampleBufferRef)sampleBuffer
         fromConnection:(AVCaptureConnection*)connection {
    (void)output;
    (void)sampleBuffer;
    (void)connection;
    std::lock_guard<std::mutex> lock(self.slot->mutex);
    ++self.slot->dropped;
}
@end

namespace portal::avfoundation {

struct Capture::Impl {
    AVCaptureSession* session = nil;
    AVCaptureDevice* device = nil;
    MadoverseFrameReceiver* receiver = nil;
    dispatch_queue_t queue = nil;
    NSMutableArray* observers = nil;
    Slot slot;
    int width = 0, height = 0;
    bool locked = false; // the device configuration lock, held while capturing
    bool lastStamped = false; // the last frame next() returned had a capture time stamp
    std::string controls;

    void fail(const std::string& message) {
        {
            std::lock_guard<std::mutex> lock(slot.mutex);
            if (slot.error.empty()) slot.error = message;
        }
        slot.ready.notify_all();
    }
};

Capture::Capture() : impl_(std::make_unique<Impl>()) {}
Capture::~Capture() { close(); }

void Capture::open(const CaptureRequest& request) {
    close();
    auto& p = *impl_;
    @autoreleasepool {
        // Listing devices needs no permission: a missing camera is reported without asking for access.
        p.device = findDevice(request.device);
        if (!p.device) throw std::runtime_error("cannot open camera " + request.device + ": no such AVFoundation video device");
        requireAccess();

        // The capture mode must be offered exactly (the calibration is of that mode).
        AVCaptureDeviceFormat* chosen = nil;
        std::ostringstream offered;
        for (AVCaptureDeviceFormat* f in p.device.formats) {
            const CMVideoDimensions dim = CMVideoFormatDescriptionGetDimensions(f.formatDescription);
            offered << (offered.tellp() > 0 ? ", " : "") << modeText(f);
            if (dim.width != request.width || dim.height != request.height) continue;
            for (AVFrameRateRange* r in f.videoSupportedFrameRateRanges)
                if (request.fps >= r.minFrameRate - 0.01 && request.fps <= r.maxFrameRate + 0.01) chosen = f;
            if (!chosen) chosen = f; // the rate is a request; the measured capture rate is reported
            break;
        }
        if (!chosen)
            throw std::runtime_error("camera does not offer " + std::to_string(request.width) + "x" + std::to_string(request.height) +
                                     "; recalibrate an offered capture mode (" + offered.str() + ")");

        NSError* error = nil;
        AVCaptureDeviceInput* input = [AVCaptureDeviceInput deviceInputWithDevice:p.device error:&error];
        if (!input) throw std::runtime_error("cannot open camera " + request.device + ": " + text(error.localizedDescription));
        p.session = [[AVCaptureSession alloc] init];
        [p.session beginConfiguration];
        if (![p.session canAddInput:input]) throw std::runtime_error("camera input cannot be added to the capture session");
        [p.session addInput:input];

        AVCaptureVideoDataOutput* output = [[AVCaptureVideoDataOutput alloc] init];
        output.alwaysDiscardsLateVideoFrames = YES; // only the newest frame matters
        output.videoSettings = @{(id)kCVPixelBufferPixelFormatTypeKey : @(kCVPixelFormatType_32BGRA)};
        p.queue = dispatch_queue_create("madoverse.camera", DISPATCH_QUEUE_SERIAL);
        p.receiver = [[MadoverseFrameReceiver alloc] init];
        p.slot.scale = request.decodeScale;
        p.slot.width = request.width;
        p.slot.height = request.height;
        p.receiver.slot = &p.slot;
        [output setSampleBufferDelegate:p.receiver queue:p.queue];
        if (![p.session canAddOutput:output]) throw std::runtime_error("camera output cannot be added to the capture session");
        [p.session addOutput:output];

        [p.session commitConfiguration];

        p.observers = [NSMutableArray array];
        Impl* impl = &p;
        NSNotificationCenter* centre = [NSNotificationCenter defaultCenter];
        [p.observers addObject:[centre addObserverForName:AVCaptureSessionRuntimeErrorNotification
                                                   object:p.session
                                                    queue:nil
                                               usingBlock:^(NSNotification* note) {
                                                   NSError* e = note.userInfo[AVCaptureSessionErrorKey];
                                                   impl->fail("camera session failed: " + text(e.localizedDescription));
                                               }]];
        [p.observers addObject:[centre addObserverForName:AVCaptureDeviceWasDisconnectedNotification
                                                   object:p.device
                                                    queue:nil
                                               usingBlock:^(NSNotification*) { impl->fail("camera disconnected"); }]];
        [p.session startRunning];
        if (!p.session.running) throw std::runtime_error("camera capture session did not start");
        // macOS has no input-priority preset: the running session applies its own preset, so the mode
        // is set once it runs, and the device lock is held until close() so the session keeps it.
        std::ostringstream ctl;
        if ([p.device lockForConfiguration:&error]) {
            p.device.activeFormat = chosen;
            const CMTime duration = CMTimeMake(1000, static_cast<int32_t>(std::llround(request.fps * 1000)));
            bool rateOk = false;
            for (AVFrameRateRange* r in chosen.videoSupportedFrameRateRanges)
                if (request.fps >= r.minFrameRate - 0.01 && request.fps <= r.maxFrameRate + 0.01) rateOk = true;
            if (rateOk) {
                p.device.activeVideoMinFrameDuration = duration;
                if (request.keepFrameRate) p.device.activeVideoMaxFrameDuration = duration;
            }
            if (request.exposureMode == "auto") {
                const bool ok = [p.device isExposureModeSupported:AVCaptureExposureModeContinuousAutoExposure];
                if (ok) p.device.exposureMode = AVCaptureExposureModeContinuousAutoExposure;
                ctl << "exposure=auto:" << (ok ? "accepted" : "rejected");
            } else if (request.exposureMode == "manual") {
                ctl << "exposure=manual:rejected"; // custom exposure is not offered by AVFoundation on macOS
            } else {
                ctl << "exposure=unchanged";
            }
            if (request.keepFrameRate) ctl << "; fixed_frame_duration:" << (rateOk ? "accepted" : "rejected");
            p.locked = true;
        } else {
            ctl << "configuration=rejected:" << text(error.localizedDescription);
        }
        p.controls = ctl.str();
        const CMVideoDimensions dim = CMVideoFormatDescriptionGetDimensions(p.device.activeFormat.formatDescription);
        p.width = dim.width;
        p.height = dim.height;
        if (p.width != request.width || p.height != request.height)
            throw std::runtime_error("camera negotiated a different resolution (" + std::to_string(p.width) + "x" + std::to_string(p.height) +
                                     "); recalibrate that exact capture mode");
    }
}

void Capture::close() {
    auto& p = *impl_;
    @autoreleasepool {
        for (id o in p.observers) [[NSNotificationCenter defaultCenter] removeObserver:o];
        p.observers = nil;
        if (p.session) {
            [p.session stopRunning];
            if (p.locked) [p.device unlockForConfiguration];
            p.locked = false;
            for (AVCaptureOutput* o in p.session.outputs) [p.session removeOutput:o];
            for (AVCaptureInput* i in p.session.inputs) [p.session removeInput:i];
        }
        if (p.queue) dispatch_sync(p.queue, ^{}); // no callback still uses the slot
        p.session = nil;
        p.receiver = nil;
        p.queue = nil;
        p.device = nil;
    }
    std::lock_guard<std::mutex> lock(p.slot.mutex);
    p.slot.replace(nullptr);
    p.slot.delivered = p.slot.dropped = 0;
    p.slot.mismatched = 0;
    p.slot.delayMs.clear();
    p.slot.error.clear();
}

bool Capture::next(cv::Mat& frame, int64_t& receivedNs, uint64_t& drained) {
    auto& p = *impl_;
    drained = 0;
    CVPixelBufferRef image = nullptr;
    {
        std::unique_lock<std::mutex> lock(p.slot.mutex);
        p.slot.ready.wait_for(lock, std::chrono::milliseconds(100), [&] { return p.slot.delivered > 0 || !p.slot.error.empty(); });
        if (!p.slot.error.empty()) throw std::runtime_error(p.slot.error);
        if (p.slot.mismatched > 90) // about 3 s of frames in another size: the mode did not take
            throw std::runtime_error("camera delivers frames of another size than " + std::to_string(p.slot.width) + "x" +
                                     std::to_string(p.slot.height));
        if (p.slot.delivered == 0) return false;
        // As V4L2's dequeued buffers: every frame the camera delivered since the last take.
        drained = p.slot.delivered + p.slot.dropped;
        p.slot.delivered = p.slot.dropped = 0;
        image = p.slot.newest;
        p.slot.newest = nullptr;
        receivedNs = p.slot.receivedNs;
        p.lastStamped = p.slot.stamped;
    }
    const int scale = p.slot.scale;
    CVPixelBufferLockBaseAddress(image, kCVPixelBufferLock_ReadOnly);
    try {
        const int width = static_cast<int>(CVPixelBufferGetWidth(image)), height = static_cast<int>(CVPixelBufferGetHeight(image));
        const cv::Mat bgra(height, width, CV_8UC4, CVPixelBufferGetBaseAddress(image), CVPixelBufferGetBytesPerRow(image));
        if (scale > 1) {
            cv::Mat small;
            cv::resize(bgra, small, cv::Size(width / scale, height / scale), 0, 0, cv::INTER_AREA);
            cv::cvtColor(small, frame, cv::COLOR_BGRA2BGR);
        } else {
            cv::cvtColor(bgra, frame, cv::COLOR_BGRA2BGR);
        }
    } catch (...) {
        CVPixelBufferUnlockBaseAddress(image, kCVPixelBufferLock_ReadOnly);
        CVPixelBufferRelease(image);
        throw;
    }
    CVPixelBufferUnlockBaseAddress(image, kCVPixelBufferLock_ReadOnly);
    CVPixelBufferRelease(image);
    if (!frame.empty() && (frame.cols != p.width / scale || frame.rows != p.height / scale))
        throw std::runtime_error("decoded camera dimensions differ from calibration");
    return !frame.empty();
}

std::string Capture::timing() const {
    std::vector<double> d;
    {
        std::lock_guard<std::mutex> lock(impl_->slot.mutex);
        d = impl_->slot.delayMs;
    }
    if (d.empty()) return "";
    std::sort(d.begin(), d.end());
    std::ostringstream out;
    out.setf(std::ios::fixed);
    out.precision(1);
    out << "capture_to_delivery_ms p50 " << d[d.size() / 2] << " p95 " << d[d.size() * 95 / 100] << " max " << d.back();
    return out.str();
}

bool Capture::captureTimeKnown() const { return impl_->lastStamped; }
std::string Capture::pixelFormat() const { return "BGRA"; }
std::string Capture::controls() const { return impl_->controls; }

std::vector<DeviceInfo> devices() {
    std::vector<DeviceInfo> out;
    @autoreleasepool {
        for (AVCaptureDevice* d in videoDevices()) {
            DeviceInfo info;
            info.uniqueId = text(d.uniqueID);
            info.name = text(d.localizedName);
            for (AVCaptureDeviceFormat* f in d.formats) info.modes.push_back(modeText(f));
            out.push_back(std::move(info));
        }
    }
    return out;
}

bool devicePresent(const std::string& device) {
    @autoreleasepool {
        return findDevice(device) != nil;
    }
}

} // namespace portal::avfoundation
