#pragma once

#include "nes/waixing_memory.hpp"
#include "nes/state_archive.hpp"

namespace nespole::nes::waixing {

template<unsigned C8Bank, std::size_t RamSize>
class ChrGal {
public:
    void configure_memory(CartridgeMemory& memory) const {
        const auto size = capacity(memory, chr_ram_regions);
        if (size < RamSize) memory.add_board_region(extra_chr_ram, RamSize - size, false);
    }

    void observe_write(unsigned bank) {
        if (bank & 0x80) select_ = bank & 0x5a;
    }

    bool selects_ram(unsigned bank) const {
        constexpr unsigned first[]{0x28, 0x00, 0x4c, 0x64, 0x46, 0x7c, C8Bank, 0xff};
        const auto index = ((select_ >> 1) & 1) | ((select_ >> 2) & 2) | ((select_ >> 4) & 4);
        const auto mask = (select_ & 0x40) ? 0xfe : 0xfc;
        return !(select_ & 0x10) && (bank & mask) == first[index];
    }

    MemoryMapping ram_mapping(const CartridgeMemory& memory, std::size_t chr_index) const {
        return map(memory, chr_ram_regions, chr_index % RamSize);
    }

    void sync_state(StateArchive& state) {
        state.field(select_);
        state.valid &= !(select_ & ~0x5a);
    }

private:
    std::uint8_t select_{};
};

}
