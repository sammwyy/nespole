#pragma once

#include "nes/cartridge_memory.hpp"

namespace nespole::nes::waixing {

inline constexpr auto extra_chr_ram = static_cast<MemoryRegion>(0x101);
inline constexpr std::array chr_ram_regions{MemoryRegion::ChrRam, MemoryRegion::ChrNvram,
                                            MemoryRegion::ChrCompatRam, extra_chr_ram};
inline constexpr std::array prg_ram_regions{MemoryRegion::PrgNvram, MemoryRegion::PrgRam,
                                            MemoryRegion::TrainerRam};

template<std::size_t N>
std::size_t capacity(const CartridgeMemory& memory, const std::array<MemoryRegion, N>& regions) {
    std::size_t size{};
    for (auto region : regions) size += memory.bytes(region).size();
    return size;
}

template<std::size_t N>
MemoryMapping map(const CartridgeMemory& memory, const std::array<MemoryRegion, N>& regions,
                  std::size_t offset, MemoryAccess access = MemoryAccess::ReadWrite) {
    const auto size = capacity(memory, regions);
    if (!size) return {};
    offset %= size;
    for (auto region : regions) {
        const auto length = memory.bytes(region).size();
        if (offset < length) return {region, offset, access};
        offset -= length;
    }
    return {};
}

}
