#pragma once

#include "nes/board.hpp"

namespace nespole::nes {

class Nrom final : public CloneableMapper<Nrom> {
public:
    using CloneableMapper::CloneableMapper;
    bool accepts_memory_layout(const RomHeader& header) const override {
        return header.prg_rom_size == 0x2000 || header.prg_rom_size == 0x4000 ||
               header.prg_rom_size == 0x8000 || header.prg_rom_size == 0xc000;
    }
    MemoryMapping cpu_mapping(std::uint16_t a, const CartridgeMemory& memory, MemoryOperation op) const override {
        if (prg_size_ == 0xc000) {
            if (a >= 0x4800) return {MemoryRegion::PrgRom, static_cast<std::size_t>(a - 0x4000), MemoryAccess::Read};
            return {};
        }
        return CloneableMapper::cpu_mapping(a, memory, op);
    }
};

}
