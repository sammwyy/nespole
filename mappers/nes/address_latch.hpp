#pragma once

#include "nes/mapper.hpp"
#include "nes/state_archive.hpp"

namespace nespole::nes {

// Discrete multicarts that latch CPU A0-A14 on any $8000-$FFFF write; the data bus is ignored.
template<class Board>
class AddressLatch : public CloneableMapper<Board> {
public:
    using CloneableMapper<Board>::CloneableMapper;
    void power() override { latch_ = 0; }
    bool ram_enabled() const override { return false; }
    void write_prg(std::uint16_t a, std::uint8_t, std::uint64_t) override { latch_ = a & 0x7fff; }

protected:
    void sync_state(StateArchive& state) override { state.fields(latch_); }
    std::uint16_t latch_{};
};

}
