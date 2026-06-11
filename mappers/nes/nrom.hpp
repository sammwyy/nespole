#pragma once

#include "nes/board.hpp"

namespace nespole::nes {

class Nrom final : public CloneableMapper<Nrom> {
public:
    using CloneableMapper::CloneableMapper;
    bool accepts_memory_layout(const RomHeader& header) const override {
        return header.prg_rom_size == 0x2000 || header.prg_rom_size == 0x4000 || header.prg_rom_size == 0x8000;
    }
};

}
