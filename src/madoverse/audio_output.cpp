// The playback device through miniaudio (implementation compiled once in miniaudio_impl.c).
#include "madoverse/audio.hpp"

#include "miniaudio.h"

#include <chrono>
#include <stdexcept>

namespace madoverse {
namespace {

int64_t steadyNs() {
    return std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

} // namespace

struct AudioOutput::Impl {
    std::shared_ptr<AudioRenderer> renderer;
    ma_context context{};
    ma_device device{};
    bool contextReady = false, deviceReady = false;
    int64_t latency = 0;

    static void onData(ma_device* device, void* output, const void*, ma_uint32 frames) {
        auto* self = static_cast<Impl*>(device->pUserData);
        self->renderer->render(static_cast<float*>(output), frames, steadyNs());
    }

    ~Impl() {
        if (deviceReady) ma_device_uninit(&device);
        if (contextReady) ma_context_uninit(&context);
    }
};

AudioOutput::AudioOutput(std::shared_ptr<AudioRenderer> renderer, const std::string& backend, int sampleRate) : impl_(std::make_unique<Impl>()) {
    auto& p = *impl_;
    p.renderer = std::move(renderer);
    if (backend != "default" && backend != "null") throw std::invalid_argument("audio backend must be default or null");
    const ma_backend nullBackend[] = {ma_backend_null};
    ma_result r = backend == "null" ? ma_context_init(nullBackend, 1, nullptr, &p.context) : ma_context_init(nullptr, 0, nullptr, &p.context);
    if (r != MA_SUCCESS) throw std::runtime_error(std::string("audio context: ") + ma_result_description(r));
    p.contextReady = true;
    ma_device_config config = ma_device_config_init(ma_device_type_playback);
    config.playback.format = ma_format_f32;
    config.playback.channels = 2;
    config.sampleRate = ma_uint32(sampleRate);
    config.periodSizeInMilliseconds = 10;
    config.periods = 3;
    config.dataCallback = &Impl::onData;
    config.pUserData = &p;
    r = ma_device_init(&p.context, &config, &p.device);
    if (r != MA_SUCCESS) throw std::runtime_error(std::string("audio device: ") + ma_result_description(r));
    p.deviceReady = true;
    const auto& pb = p.device.playback;
    if (pb.internalSampleRate > 0)
        p.latency = int64_t(pb.internalPeriodSizeInFrames) * pb.internalPeriods * 1'000'000'000 / pb.internalSampleRate;
    p.renderer->setOutputLatency(p.latency);
    r = ma_device_start(&p.device);
    if (r != MA_SUCCESS) throw std::runtime_error(std::string("audio start: ") + ma_result_description(r));
}

AudioOutput::~AudioOutput() = default;

std::string AudioOutput::backendName() const { return ma_get_backend_name(impl_->context.backend); }
std::string AudioOutput::deviceName() const { return impl_->device.playback.name; }
int64_t AudioOutput::latencyNs() const { return impl_->latency; }

} // namespace madoverse
