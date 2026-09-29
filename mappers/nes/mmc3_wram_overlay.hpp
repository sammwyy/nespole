#pragma once

#include "nes/mmc3.hpp"

namespace nespole::nes {

// Pirate MMC3 boards that decode an outer register in place of WRAM at $6000-$7FFF.
template<class Board>
class Mmc3WramOverlay : public CloneableMapper<Board, Mmc3> {
public:
    using CloneableMapper<Board, Mmc3>::CloneableMapper;
    bool legacy_work_ram() const override { return false; }
    MemoryMapping cpu_mapping(std::uint16_t a, const CartridgeMemory& memory, MemoryOperation op) const override {
        return a < 0x8000 ? MemoryMapping{} : Mmc3::cpu_mapping(a, memory, op);
    }

protected:
    bool overlay_writable() const { return this->ram_enabled() && !this->ram_write_protected(); }
    // GNROM-like mode: MMC3 CPU A14 held low, PRG A14 taken from CPU A14.
    unsigned gnrom_prg_bank(std::uint16_t a) const {
        return (this->prg_bank(a & ~0x4000, 0x3f) & 0x0d) | ((a >> 13) & 2);
    }
};

}
