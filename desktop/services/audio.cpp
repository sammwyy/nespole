#include "audio.hpp"

#include <miniaudio.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>

namespace nespole::gui {
struct Audio::Device {
    static constexpr unsigned capacity = 8192, target = 2048;
    ma_context context{};
    ma_device device{};
    std::array<std::array<float,2>, capacity> ring{};
    std::atomic<std::uint64_t> read{}, write{}, discard{};
    std::atomic<float> gain{1.f}, speed{1.f};
    bool prefer_null{}, open_attempted{}, have_context{}, ready{}, primed{};
    float fraction{}, rate_adjust{};
    std::array<float,2> level{};

    void ensure_open() {
        if (open_attempted) return;
        open_attempted = true;
        if (!open(prefer_null) && !prefer_null) open(true);
    }
    void close() {
        if (ready) ma_device_uninit(&device);
        if (have_context) ma_context_uninit(&context);
        ready = have_context = false;
    }
    bool open(bool use_null) {
        const ma_backend null_backend = ma_backend_null;
        if (ma_context_init(use_null ? &null_backend : nullptr, use_null ? 1 : 0, nullptr, &context) != MA_SUCCESS)
            return false;
        have_context = true;
        auto config = ma_device_config_init(ma_device_type_playback);
        config.playback.format = ma_format_f32;
        config.playback.channels = 2;
        config.sampleRate = 48000;
        config.periodSizeInFrames = 256;
        config.pUserData = this;
        config.dataCallback = [](ma_device* device, void* output, const void*, ma_uint32 frames) {
            static_cast<Device*>(device->pUserData)->render(static_cast<float*>(output), frames);
        };
        if (ma_device_init(&context, &config, &device) != MA_SUCCESS) { close(); return false; }
        ready = true;
        if (ma_device_start(&device) != MA_SUCCESS) { close(); return false; }
        return true;
    }
    void render(float* out, unsigned count) {
        auto r = read.load(std::memory_order_relaxed);
        const auto w = write.load(std::memory_order_acquire);
        const auto dropped = std::min(w, discard.load(std::memory_order_acquire));
        if (dropped > r) { r = dropped; primed = false; fraction = rate_adjust = 0; }
        const auto pace = speed.load(std::memory_order_relaxed);
        const auto desired = std::clamp((float(w - r) - target) / (target * 20.f), -.025f, .025f);
        rate_adjust += (desired - rate_adjust) * .1f;
        const float rate = pace * (1 + rate_adjust);
        if (!primed && w - r >= target) primed = true;
        const auto volume = gain.load(std::memory_order_relaxed);
        for (unsigned i = 0; i < count; ++i) {
            std::array<float,2> sample{};
            if (primed && w - r > std::max<std::uint64_t>(1, static_cast<unsigned>(fraction + rate))) {
                const auto a = ring[r % capacity], b = ring[(r + 1) % capacity];
                for (unsigned ch = 0; ch < 2; ++ch) sample[ch] = a[ch] + (b[ch] - a[ch]) * fraction;
                fraction += rate;
                const auto advance = static_cast<unsigned>(fraction);
                r += advance;
                fraction -= advance;
            } else primed = false;
            for (unsigned ch = 0; ch < 2; ++ch) {
                level[ch] += (sample[ch] * volume - level[ch]) * (primed ? .75f : .03f);
                out[i * 2 + ch] = level[ch];
            }
        }
        read.store(r, std::memory_order_release);
    }
    ~Device() { close(); }
};

Audio::Audio(bool null_device) : device_(std::make_unique<Device>()) {
    device_->prefer_null = null_device;
}
Audio::~Audio() = default;

void Audio::push(std::span<const float> samples, unsigned channels) {
    auto& d = *device_;
    d.ensure_open();
    if (!d.ready) return;
    const auto r = d.read.load(std::memory_order_acquire);
    auto w = d.write.load(std::memory_order_relaxed);
    for (std::size_t i = 0; i + channels <= samples.size(); i += channels) {
        if (w - r == Device::capacity) break;
        d.ring[w++ % Device::capacity] = {samples[i],samples[i + channels - 1]};
    }
    d.write.store(w, std::memory_order_release);
}
void Audio::flush() { device_->discard.store(device_->write.load(), std::memory_order_release); }
void Audio::control(float volume, float speed, unsigned sample_rate) {
    device_->ensure_open();
    device_->gain.store(volume, std::memory_order_relaxed);
    device_->speed.store(speed * sample_rate / 48000.f, std::memory_order_relaxed);
}
float Audio::fill() const {
    const auto r = device_->read.load(std::memory_order_acquire);
    return float(device_->write.load(std::memory_order_acquire) - r) / Device::capacity;
}
const char* Audio::backend() const {
    if (!device_->open_attempted) return device_->prefer_null ? "null" : "Auto";
    return device_->ready ? ma_get_backend_name(device_->context.backend) : "Unavailable";
}
}
