#pragma once

#include "nes/mapper.hpp"

#include <algorithm>

namespace nespole::nes {

inline std::size_t bank_index(std::size_t bank, std::size_t size, std::uint16_t address) {
    return bank * size + (address & (size - 1));
}

inline std::size_t chr_ram_size(const RomHeader& header) {
    return header.chr_rom_size ? 0 : std::max<std::size_t>(8192, header.chr_ram_size + header.chr_nvram_size);
}

inline Mirror header_mirror(NametableLayout layout) {
    if (layout == NametableLayout::Horizontal) return Mirror::Horizontal;
    if (layout == NametableLayout::Vertical) return Mirror::Vertical;
    return Mirror::Four;
}

inline Mirror hv_mirror(std::uint8_t value) {
    return (value & 1) ? Mirror::Horizontal : Mirror::Vertical;
}

inline unsigned nametable_index(Mirror mirror, std::uint16_t address) {
    unsigned page = (address >> 10) & 3;
    switch (mirror) {
    case Mirror::Horizontal: page >>= 1; break;
    case Mirror::Vertical: page &= 1; break;
    case Mirror::Lower: page = 0; break;
    case Mirror::Upper: page = 1; break;
    case Mirror::Four: break;
    }
    return page * 1024 + (address & 0x3ff);
}

class DiscreteMapper : public Mapper {
public:
    using Mapper::Mapper;
    bool bus_conflicts() const override { return submapper_ == 2; }
};

}
