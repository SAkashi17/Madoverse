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
        // Stop before uninit: ma_device_uninit (0.11.21) joins the device thread without waking it
        // from its poll (PulseAudio, ALSA), which then returns only when the server asks for data.
        // A stream the server no longer asks (stalled) left the join, and the window's shutdown,
        // waiting forever (M12). ma_device_stop wakes the thread first.
        if (deviceReady) {
            ma_device_stop(&device);
            ma_device_uninit(&device);
        }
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
    if (p.context.backend == ma_backend_pulseaudio) {
        // PulseAudio here is PipeWire's server, which runs the whole graph at the smallest
        // node.latency of its streams (about a quarter of the period asked for, rounded down to a
        // power of two). 10 ms gave a 128-frame quantum, and the built-in SOF speaker of the M12
        // host never came back from an underrun at that quantum: PipeWire restarts the device with
        // one quantum written, the DSP takes 192-240 frames at once, and it underruns again,
        // endlessly; no stream on that sink got data any more (playback.audio.callbacks stayed at
        // 1). 4096 frames give PipeWire's default quantum of 1024; 2048 (quantum 512) still
        // underran a few times a minute under load (M12). With 2 periods the latency below
        // (171 ms) is near the server's own figure for the stream (148 ms, pa_stream_get_latency).
        config.periodSizeInFrames = ma_uint32(int64_t(sampleRate) * 4096 / 48000);
        config.periods = 2;
    } else {
        config.periodSizeInMilliseconds = 10;
        config.periods = 3;
    }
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
