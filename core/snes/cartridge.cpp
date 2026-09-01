#include "snes/cartridge.hpp"

#include <array>

namespace nespole::snes {
namespace {
const char* chip(unsigned mode, unsigned type) {
    if ((type & 15) < 3) return nullptr;
    switch (type >> 4) {
    case 0: return "DSP-1 family";
    case 1: return "Super FX";
    case 2: return "OBC1";
    case 3: return "SA-1";
    case 4: return "SDD-1";
    case 5: return "S-RTC";
    case 14: return "Super Game Boy";
    case 15: return (mode & 15) == 0xa ? "SPC7110" : "cartridge coprocessor";
    default: return "cartridge coprocessor";
    }
}
}
const char* mapping_name(unsigned mapping) {
    switch (static_cast<Mapping>(mapping)) {
    case Mapping::LoROM: return "LoROM";
    case Mapping::HiROM: return "HiROM";
    case Mapping::ExHiROM: return "ExHiROM";
    default: return "Unknown mapping";
    }
}

RomHeader inspect_rom(std::span<const std::uint8_t> image) {
    if (image.size() < 0x8000 || image.size() > 0x800200) return {};
    const unsigned offset = image.size() % 0x8000 == 512 ? 512 : 0;
    const auto rom = image.subspan(offset);
    RomHeader best{};
    int best_score = 9;
    constexpr std::array bases{0x7fc0u, 0xffc0u, 0x40ffc0u};
    for (unsigned i = 0; i < bases.size(); ++i) {
        const auto base = bases[i];
        if (base + 64 > rom.size()) continue;
        const auto h = rom.subspan(base, 64);
        const unsigned reset = h[60] | (h[61] << 8);
        if (reset < 0x8000) continue;
        const unsigned bank_base = i == 0 ? 0 : i == 1 ? 0x8000 : 0x408000;
        const unsigned opcode = rom[bank_base + (reset & 0x7fff)];
        const auto mode = h[21], type = h[22];
        const unsigned layout = mode & 15;
        int score = 8;
        if ((mode & 0xe0) == 0x20) score += 4;
        if ((i == 0 && (layout == 0 || layout == 2 || layout == 3)) ||
            (i == 1 && (layout == 1 || layout == 0xa)) || (i == 2 && layout == 5)) score += 10;
        else score -= 5;
        if ((h[28] | (h[29] << 8)) + (h[30] | (h[31] << 8)) == 0xffff) score += 8;
        if (opcode == 0x78 || opcode == 0x18 || opcode == 0x38 || opcode == 0x4c || opcode == 0x5c) score += 6;
        if (opcode == 0 || opcode == 0xff || opcode == 0xdb) score -= 7;
        int printable = 0;
        for (auto c : h.first(21)) if (c >= 0x20 && c <= 0x7e) ++printable;
        if (printable >= 16) score += 4;
        if (h[23] >= 5 && h[23] <= 13) score += 2;
        if (i == 2) ++score;
        if (score <= best_score) continue;
        best_score = score;
        const auto ram = h[24] && h[24] <= 10 ? 1024u << h[24] : 0;
        best = {static_cast<Mapping>(i + 1), offset, type ? ram : 0, (type & 15) == 2,
                (h[25] >= 2 && h[25] <= 12) || h[25] == 17, chip(mode, type)};
    }
    return best;
}
}
