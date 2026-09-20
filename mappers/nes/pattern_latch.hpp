#pragma once

#include "nes/state_archive.hpp"

namespace nespole::nes {

class PatternLatch {
public:
    void observe(std::uint16_t address) {
        const bool a13 = address & 0x2000;
        if (!a13_ && a13) {
            a9_ = address & 0x0200;
            a0_ = address & 1;
        }
        a13_ = a13;
    }

    std::uint16_t pattern(std::uint16_t address, bool one_bit) const {
        address = (address & 0xfff) | (a9_ ? 0x1000 : 0);
        if (one_bit) address = (address & ~8) | (a0_ ? 8 : 0);
        return address;
    }

    void sync_state(StateArchive& state) { state.fields(a13_, a9_, a0_); }

private:
    bool a13_{}, a9_{}, a0_{};
};

}
