#pragma once

#include <cstdint>

namespace nespole::nes {

constexpr unsigned mmc3_chr_slot(std::uint16_t address, std::uint8_t select) {
    return (address >> 10) ^ ((select & 0x80) ? 4 : 0);
}

constexpr unsigned mmc3_chr_pair_bank(unsigned bank, unsigned slot) {
    return (bank & ~1u) | (slot & 1);
}

}
