#pragma once

#include "nes/board.hpp"
#include "nes/state_archive.hpp"

namespace nespole::nes {

template<unsigned AssertAt, unsigned Period = 0>
class M2Irq {
public:
    void enable(bool enabled) {
        enabled_ = enabled;
        if (!enabled) counter_ = 0;
    }

    void clock() {
        if (!enabled_) return;
        if constexpr (Period) counter_ = (counter_ + 1) & (Period - 1);
        else if (counter_ < AssertAt) ++counter_;
    }

    bool pending() const { return enabled_ && counter_ >= AssertAt; }

    void sync(StateArchive& state) {
        state.fields(enabled_, counter_);
        state.valid &= (Period ? counter_ < Period : counter_ <= AssertAt) && (enabled_ || counter_ == 0);
    }

private:
    bool enabled_{};
    std::uint16_t counter_{};
};

class FdsPrg : public Mapper {
public:
    using Mapper::Mapper;

    MemoryMapping cpu_mapping(std::uint16_t address, const CartridgeMemory&, MemoryOperation) const override {
        if (address < 0x6000) return {};
        return {MemoryRegion::PrgRom, prg_index(address) % prg_size_, MemoryAccess::Read};
    }
};

}
