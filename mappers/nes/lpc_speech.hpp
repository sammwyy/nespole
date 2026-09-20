#pragma once

#include "nes/state_archive.hpp"

#include <type_traits>

namespace nespole::nes {

template<unsigned PeriodNumerator, unsigned PeriodDenominator = 1>
class LpcSpeech {
    static_assert(PeriodDenominator > 0 && PeriodDenominator <= PeriodNumerator);

public:
    bool ready() const { return queued_ <= capacity - 4; }
    float sample() const { return pcm_ / 4096.f; }

    void write(std::uint8_t value) {
        switch (value & 0x50) {
        case 0:
            *this = {};
            break;
        case 0x50:
            if (ready()) {
                const auto nibble = ((head_ + queued_) % capacity) / 4;
                fifo_[nibble] = value & 15;
                queued_ += 4;
            }
            break;
        }
    }

    void clock() {
        const auto phase = clocks_ + PeriodDenominator;
        clocks_ = phase < PeriodNumerator ? phase : phase - PeriodNumerator;
        if (phase < PeriodNumerator) return;
        if (!position_ && !frame()) {
            pcm_ = 0;
            return;
        }

        if (position_ % 25 == 0) {
            static constexpr std::array shifts{3, 3, 3, 2, 2, 1, 1, 0};
            const auto shift = shifts[position_ / 25];
            for (unsigned i = 0; i < current_.size(); ++i) {
                const auto target = i >= 6 && !target_[1] ? 0 : target_[i];
                current_[i] += (target - current_[i]) >> shift;
            }
        }

        int excitation;
        if (current_[1]) {
            excitation = pitch_position_ < chirp_.size() ? chirp_[pitch_position_] : 0;
            if (++pitch_position_ >= current_[1]) pitch_position_ = 0;
        } else {
            const auto feedback = (noise_ ^ (noise_ >> 1) ^ (noise_ >> 3) ^ (noise_ >> 4)) & 1;
            noise_ = (noise_ >> 1) | (feedback << 12);
            excitation = (noise_ & 1) ? 64 : -64;
            pitch_position_ = 0;
        }

        std::array<int, 11> forward;
        forward[10] = excitation * current_[0] / 2;
        for (int i = 9; i >= 0; --i)
            forward[i] = std::clamp(forward[i + 1] - current_[i + 2] * delay_[i] / 512, -16384, 16383);
        for (int i = 9; i > 0; --i)
            delay_[i] = std::clamp(delay_[i - 1] + current_[i + 1] * forward[i - 1] / 512, -16384, 16383);
        delay_[0] = forward[0];
        pcm_ = std::clamp(forward[0], -4096, 4095);
        position_ = (position_ + 1) % samples_per_frame;
    }

    void sync_state(StateArchive& state) {
        state.fields(fifo_, head_, queued_, clocks_, position_, pitch_position_, noise_, pcm_,
                     current_, target_, delay_);
        state.valid &= head_ < capacity && queued_ <= capacity && (head_ + queued_) % 4 == 0 &&
                       clocks_ < PeriodNumerator && position_ < samples_per_frame &&
                       pitch_position_ < 160 && noise_ && noise_ < 8192 && pcm_ >= -4096 && pcm_ <= 4095;
        for (auto nibble : fifo_) state.valid &= nibble < 16;
        for (const auto& values : {current_, target_}) {
            state.valid &= values[0] >= 0 && values[0] <= 114 && values[1] >= 0 && values[1] <= 159;
            for (unsigned i = 2; i < values.size(); ++i) state.valid &= values[i] >= -512 && values[i] <= 511;
        }
        for (auto value : delay_) state.valid &= value >= -16384 && value <= 16383;
    }

private:
    using ClockPhase = std::conditional_t<PeriodNumerator <= 0xffff, std::uint16_t, std::uint32_t>;
    static constexpr unsigned capacity = 128, samples_per_frame = 200;
    static constexpr std::array widths_{5, 5, 4, 4, 4, 4, 4, 3, 3, 3};
    // TMS5220 energy, pitch, reflection coefficients and voiced excitation (MAME tms5110r.hxx).
    static constexpr std::array energy_{0, 1, 2, 3, 4, 6, 8, 11, 16, 23, 33, 47, 63, 85, 114, 0};
    static constexpr std::array pitch_{
        0, 15, 16, 17, 18, 19, 20, 21, 22, 23, 24, 25, 26, 27, 28, 29,
        30, 31, 32, 33, 34, 35, 36, 37, 38, 39, 40, 41, 42, 44, 46, 48,
        50, 52, 53, 56, 58, 60, 62, 65, 68, 70, 72, 76, 78, 80, 84, 86,
        91, 94, 98, 101, 105, 109, 114, 118, 122, 127, 132, 137, 142, 148, 153, 159,
    };
    static constexpr std::array chirp_{
        0, 3, 15, 40, 76, 108, 113, 80, 37, 38, 76, 68, 26, 50, 59, 19, 55, 26, 37, 31, 29,
    };
    static constexpr std::int16_t reflection_[10][32]{
        {-501, -498, -497, -495, -493, -491, -488, -482, -478, -474, -469, -464, -459, -452, -445, -437,
         -412, -380, -339, -288, -227, -158, -81, -1, 80, 157, 226, 287, 337, 379, 411, 436},
        {-328, -303, -274, -244, -211, -175, -138, -99, -59, -18, 24, 64, 105, 143, 180, 215,
         248, 278, 306, 331, 354, 374, 392, 408, 422, 435, 445, 455, 463, 470, 476, 506},
        {-441, -387, -333, -279, -225, -171, -117, -63, -9, 45, 98, 152, 206, 260, 314, 368},
        {-328, -273, -217, -161, -106, -50, 5, 61, 116, 172, 228, 283, 339, 394, 450, 506},
        {-328, -282, -235, -189, -142, -96, -50, -3, 43, 90, 136, 182, 229, 275, 322, 368},
        {-256, -212, -168, -123, -79, -35, 10, 54, 98, 143, 187, 232, 276, 320, 365, 409},
        {-308, -260, -212, -164, -117, -69, -21, 27, 75, 122, 170, 218, 266, 314, 361, 409},
        {-256, -161, -66, 29, 124, 219, 314, 409},
        {-256, -176, -96, -15, 65, 146, 226, 307},
        {-205, -132, -59, 14, 87, 160, 234, 307},
    };

    unsigned bits(unsigned offset, unsigned width) const {
        unsigned value{};
        for (unsigned i = 0; i < width; ++i) {
            const auto index = (head_ + offset + i) % capacity;
            value = (value << 1) | ((fifo_[index / 4] >> (index % 4)) & 1);
        }
        return value;
    }

    bool frame() {
        if (queued_ < 4) return false;
        const auto energy = bits(0, 4);
        unsigned size = 4;
        if (energy == 15) {
            current_ = target_ = {};
            delay_ = {};
            pitch_position_ = 0;
            head_ = queued_ = 0;
            return false;
        } else if (energy) {
            if (queued_ < 11) return false;
            const auto repeat = bits(4, 1);
            const auto pitch = bits(5, 6);
            size = repeat ? 11 : pitch ? 50 : 29;
            if (queued_ < size) return false;
            target_[1] = pitch_[pitch];
            if (!repeat) {
                unsigned offset = 11;
                for (unsigned i = 0; i < (pitch ? widths_.size() : 4); ++i) {
                    const auto width = widths_[i];
                    target_[i + 2] = reflection_[i][bits(offset, width)];
                    offset += width;
                }
            }
        }
        target_[0] = energy_[energy];
        head_ = (head_ + size) % capacity;
        queued_ -= size;
        return true;
    }

    std::array<std::uint8_t, capacity / 4> fifo_{};
    std::uint16_t head_{}, queued_{}, position_{}, pitch_position_{}, noise_{0x1fff};
    ClockPhase clocks_{};
    std::int16_t pcm_{};
    std::array<std::int16_t, 12> current_{}, target_{};
    std::array<std::int16_t, 10> delay_{};
};

}
