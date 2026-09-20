#pragma once

#include "nes/state_archive.hpp"

#include <cstdint>

namespace nespole::nes {

// TXC 05-00002-010 latch/adder/inverter ASIC shared by mappers 36, 132, 173, and later TXC boards.
// Callers map board-specific CPU data pins to chip D0..D3 (D0..D2 = PPP/RRR, D3 = S).
class Txc0500002010 {
public:
    void power() {
        staging_ = accumulator_ = output_ = 0;
        s_ = invert_ = increment_ = false;
    }

    void write_register(unsigned reg, std::uint8_t data) {
        switch (reg & 3) {
        case 0:
            if (increment_) accumulator_ = (accumulator_ + 1) & 7;
            else accumulator_ = (invert_ ? ~staging_ : staging_) & 7;
            break;
        case 1: invert_ = (data & 1) != 0; break;
        case 2:
            staging_ = data & 7;
            s_ = (data & 8) != 0;
            break;
        case 3: increment_ = (data & 1) != 0; break;
        }
    }

    void latch_output() { output_ = accumulator_; }

    std::uint8_t read() const {
        return static_cast<std::uint8_t>(((s_ ^ invert_) ? 8 : 0) | (accumulator_ & 7));
    }

    std::uint8_t output() const { return output_; }
    bool invert() const { return invert_; }

    void sync_state(StateArchive& state) {
        state.fields(staging_, accumulator_, output_, s_, invert_, increment_);
        state.valid &= staging_ < 8 && accumulator_ < 8 && output_ < 8;
    }

private:
    std::uint8_t staging_{}, accumulator_{}, output_{};
    bool s_{}, invert_{}, increment_{};
};

// Super Mega JV001 latch/adder/inverter ASIC (mapper 172 and compatible boards).
// Internal 6-bit registers store chip bit order (CPU D0..D5 reversed).
class TxcJv001 {
public:
    static constexpr std::uint8_t reverse6(std::uint8_t v) {
        return static_cast<std::uint8_t>(
            ((v & 0x01) << 5) | ((v & 0x02) << 3) | ((v & 0x04) << 1) |
            ((v & 0x08) >> 1) | ((v & 0x10) >> 3) | ((v & 0x20) >> 5));
    }

    void power() {
        input_ = reg_ = output_ = 0;
        invert_ = increment_ = false;
    }

    void write_register(unsigned reg, std::uint8_t cpu_value) {
        switch (reg & 3) {
        case 0:
            if (increment_) reg_ = static_cast<std::uint8_t>((reg_ & 0x30) | ((reg_ + 1) & 0x0f));
            else reg_ = static_cast<std::uint8_t>((input_ & 0x30) | ((invert_ ? ~input_ : input_) & 0x0f));
            break;
        case 1: invert_ = (cpu_value & 0x20) != 0; break;
        case 2: input_ = reverse6(cpu_value); break;
        case 3: increment_ = (cpu_value & 0x20) != 0; break;
        }
    }

    void latch_output() { output_ = reg_; }

    std::uint8_t read() const {
        return reverse6(static_cast<std::uint8_t>(reg_ ^ (invert_ ? 0x30 : 0x00)));
    }

    std::uint8_t output() const { return output_; }
    bool invert() const { return invert_; }

    void sync_state(StateArchive& state) {
        state.fields(input_, reg_, output_, invert_, increment_);
        state.valid &= input_ < 64 && reg_ < 64 && output_ < 64;
    }

private:
    std::uint8_t input_{}, reg_{}, output_{};
    bool invert_{}, increment_{};
};

}
