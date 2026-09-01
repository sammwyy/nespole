#pragma once
#include <cstdint>
#include <span>

namespace nespole::snes {
enum class Mapping : unsigned { LoROM = 1, HiROM, ExHiROM };
struct RomHeader {
    Mapping mapping{};
    unsigned offset{}, ram_size{};
    bool battery{}, pal{};
    const char* unsupported{};
};
RomHeader inspect_rom(std::span<const std::uint8_t>);
const char* mapping_name(unsigned);
}
