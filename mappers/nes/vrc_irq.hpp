#pragma once

#include "nes/state_archive.hpp"

namespace nespole::nes {

class VrcIrq {
public:
    void set_latch(std::uint8_t value) { latch_ = value; }
    void set_latch_low(std::uint8_t value) { latch_ = (latch_ & 0xf0) | (value & 0x0f); }
    void set_latch_high(std::uint8_t value) { latch_ = (latch_ & 0x0f) | ((value & 0x0f) << 4); }

    void control(std::uint8_t value) {
        enabled_after_ack_ = value & 1;
        enabled_ = value & 2;
        cycle_mode_ = value & 4;
        prescaler_ = 341;
        if (enabled_) counter_ = latch_;
        pending_ = false;
    }

    void acknowledge(bool apply_enable = true) {
        if (apply_enable) enabled_ = enabled_after_ack_;
        pending_ = false;
    }

    void clock() {
        if (!enabled_) return;
        if (!cycle_mode_) {
            prescaler_ -= 3;
            if (prescaler_ > 0) return;
            prescaler_ += 341;
        }
        if (counter_ == 0xff) {
            counter_ = latch_;
            pending_ = true;
        } else ++counter_;
    }

    bool pending() const { return pending_; }

    void sync_state(StateArchive& state) {
        state.fields(latch_, counter_, prescaler_, enabled_, enabled_after_ack_, cycle_mode_, pending_);
        state.valid &= prescaler_ > 0 && prescaler_ <= 341;
    }

private:
    std::uint8_t latch_{}, counter_{};
    std::int16_t prescaler_{341};
    bool enabled_{}, enabled_after_ack_{}, cycle_mode_{}, pending_{};
};

}
