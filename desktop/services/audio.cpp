#include "audio.hpp"

#include <miniaudio.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <numbers>

namespace nespole::gui {
namespace {

float soft_limit(float x) {
    const float ax = std::fabs(x);
    if (ax <= 0.85f) return x;
    const float over = ax - 0.85f;
    const float compressed = 0.85f + 0.15f * (over / (0.15f + over));
    return std::copysign(std::min(1.0f, compressed), x);
}

struct Biquad {
    float b0{1.f}, b1{}, b2{}, a1{}, a2{};
    std::array<float, 2> z1{}, z2{};

    void configure_lowpass(float cutoff_hz, float sample_rate) {
        const float fc = std::clamp(cutoff_hz / sample_rate, 0.01f, 0.45f);
        const float k = std::tan(std::numbers::pi_v<float> * fc);
        const float k2 = k * k;
        const float q = std::numbers::sqrt2_v<float> * 0.5f;
        const float norm = 1.0f / (1.0f + k / q + k2);
        b0 = k2 * norm;
        b1 = 2.0f * b0;
        b2 = b0;
        a1 = 2.0f * (k2 - 1.0f) * norm;
        a2 = (1.0f - k / q + k2) * norm;
    }

    void reset() {
        z1 = {};
        z2 = {};
    }

    float process(unsigned ch, float in) {
        const float out = b0 * in + z1[ch];
        z1[ch] = b1 * in - a1 * out + z2[ch];
        z2[ch] = b2 * in - a2 * out;
        return out;
    }
};

float hermite(float xm1, float x0, float x1, float x2, float t) {
    const float c0 = x0;
    const float c1 = 0.5f * (x1 - xm1);
    const float c2 = xm1 - 2.5f * x0 + 2.0f * x1 - 0.5f * x2;
    const float c3 = 0.5f * (x2 - xm1) + 1.5f * (x0 - x1);
    return ((c3 * t + c2) * t + c1) * t + c0;
}

}

struct Audio::Device {
    static constexpr unsigned capacity = 16384;
    static constexpr unsigned mask = capacity - 1;
    static constexpr unsigned target = 1600;
    static constexpr unsigned start_threshold = 960;

    ma_context context{};
    ma_device device{};
    std::array<std::array<float, 2>, capacity> ring{};
    std::atomic<std::uint64_t> read{}, write{}, discard{};
    std::atomic<float> gain{1.f}, src_rate_ratio{1.f};
    std::atomic<unsigned> host_rate{48000};
    bool have_context{}, ready{}, streaming{};
    float fraction{}, avg_fill{float(target)}, fade_in{1.f}, smooth_gain{1.f};
    std::array<float, 2> held{};
    Biquad lpf{};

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
        config.performanceProfile = ma_performance_profile_low_latency;
        config.pUserData = this;
        config.dataCallback = [](ma_device* dev, void* output, const void*, ma_uint32 frames) {
            static_cast<Device*>(dev->pUserData)->render(static_cast<float*>(output), frames);
        };
        if (ma_device_init(&context, &config, &device) != MA_SUCCESS) { close(); return false; }
        ready = true;
        const unsigned actual_rate = device.sampleRate ? device.sampleRate : 48000u;
        host_rate.store(actual_rate, std::memory_order_relaxed);
        lpf.configure_lowpass(16500.f, static_cast<float>(actual_rate));
        smooth_gain = gain.load(std::memory_order_relaxed);
        if (ma_device_start(&device) != MA_SUCCESS) { close(); return false; }
        return true;
    }

    void render(float* out, unsigned count) {
        auto r = read.load(std::memory_order_relaxed);
        const auto w = write.load(std::memory_order_acquire);
        const auto dropped = std::min(w, discard.load(std::memory_order_acquire));
        if (dropped > r) {
            r = dropped;
            streaming = false;
            fraction = 0.f;
            avg_fill = float(target);
            fade_in = 0.f;
        }

        auto avail = w - r;
        if (avail > capacity - 512) {
            r = w - target;
            avail = target;
            fraction = 0.f;
            fade_in = 0.f;
        }

        if (!streaming && avail >= start_threshold) {
            streaming = true;
            avg_fill = static_cast<float>(avail);
            fade_in = 0.f;
        }

        const float base_rate = src_rate_ratio.load(std::memory_order_relaxed);
        avg_fill += (static_cast<float>(avail) - avg_fill) * 0.004f;
        const float err = (avg_fill - static_cast<float>(target)) / static_cast<float>(target);
        const float trim = std::clamp(err * 0.0025f, -0.005f, 0.005f);
        const float rate = std::max(0.05f, base_rate * (1.0f + trim));
        const float target_vol = gain.load(std::memory_order_relaxed);

        for (unsigned i = 0; i < count; ++i) {
            smooth_gain += (target_vol - smooth_gain) * 0.015f;
            std::array<float, 2> sample{};
            const auto needed = static_cast<std::uint64_t>(fraction + rate) + 2u;
            if (streaming && w - r > needed) {
                const auto i0 = r > 0 ? (r - 1) & mask : r & mask;
                const auto i1 = r & mask;
                const auto i2 = (r + 1) & mask;
                const auto i3 = (r + 2) & mask;
                for (unsigned ch = 0; ch < 2; ++ch) {
                    sample[ch] = hermite(ring[i0][ch], ring[i1][ch], ring[i2][ch], ring[i3][ch], fraction);
                }
                if (fade_in < 1.f) {
                    fade_in = std::min(1.f, fade_in + (1.f / 64.f));
                    for (unsigned ch = 0; ch < 2; ++ch) {
                        sample[ch] = held[ch] * (1.f - fade_in) + sample[ch] * fade_in;
                    }
                }
                held = sample;
                fraction += rate;
                const auto advance = static_cast<unsigned>(fraction);
                r += advance;
                fraction -= static_cast<float>(advance);
            } else {
                streaming = false;
                held[0] *= 0.992f;
                held[1] *= 0.992f;
                sample = held;
            }

            for (unsigned ch = 0; ch < 2; ++ch) {
                const float filtered = lpf.process(ch, sample[ch] * smooth_gain);
                out[i * 2 + ch] = soft_limit(filtered);
            }
        }
        read.store(r, std::memory_order_release);
    }

    ~Device() { close(); }
};

Audio::Audio(bool null_device) : device_(std::make_unique<Device>()) {
    if (!device_->open(null_device) && !null_device) device_->open(true);
}
Audio::~Audio() = default;

void Audio::push(std::span<const float> samples, unsigned channels) {
    auto& d = *device_;
    if (!d.ready || channels == 0 || samples.size() < channels) return;
    const auto r = d.read.load(std::memory_order_acquire);
    auto w = d.write.load(std::memory_order_relaxed);
    const std::size_t frames = samples.size() / channels;
    if (w - r + frames >= Device::capacity) {
        const auto keep = std::min<std::uint64_t>(w - r, Device::target);
        d.discard.store(w - keep, std::memory_order_release);
    }
    const float console_boost = channels == 1 ? 1.65f : 1.0f;
    for (std::size_t i = 0; i + channels <= samples.size(); i += channels) {
        const float left = samples[i] * console_boost;
        const float right = samples[i + channels - 1] * console_boost;
        d.ring[w++ & Device::mask] = {left, right};
    }
    d.write.store(w, std::memory_order_release);
}

void Audio::flush() {
    device_->discard.store(device_->write.load(std::memory_order_relaxed), std::memory_order_release);
}

void Audio::control(float volume, float speed, unsigned sample_rate) {
    device_->gain.store(std::clamp(volume, 0.f, 2.f), std::memory_order_relaxed);
    const float out_hz = static_cast<float>(std::max(8000u, device_->host_rate.load(std::memory_order_relaxed)));
    device_->src_rate_ratio.store(speed * static_cast<float>(sample_rate) / out_hz, std::memory_order_relaxed);
}

float Audio::fill() const {
    const auto r = device_->read.load(std::memory_order_acquire);
    const auto w = device_->write.load(std::memory_order_acquire);
    const auto avail = w >= r ? w - r : 0;
    return std::min(1.0f, static_cast<float>(avail) / static_cast<float>(Device::target * 2u));
}

const char* Audio::backend() const {
    return device_->ready ? ma_get_backend_name(device_->context.backend) : "Unavailable";
}
}
