#include "nes/rom_header.hpp"
#include "common/rom_size.hpp"

#include <algorithm>
#include <limits>
#include <optional>

namespace nespole::nes {
namespace {
std::optional<std::size_t> rom_size(unsigned low, unsigned high, std::size_t unit) {
    constexpr auto max = std::numeric_limits<std::size_t>::max();
    if (high != 15) {
        const auto banks = low | (high << 8);
        if (banks > max / unit) return std::nullopt;
        return banks * unit;
    }
    const auto exponent = low >> 2;
    const auto multiplier = (low & 3) * 2 + 1;
    if (exponent >= std::numeric_limits<std::size_t>::digits || multiplier > (max >> exponent))
        return std::nullopt;
    return std::size_t(multiplier) << exponent;
}

std::size_t ram_size(unsigned shift) { return shift ? 64u << shift : 0; }
}

std::variant<RomHeader, RomHeaderError> parse_rom_header(std::span<const std::uint8_t> image) {
    if (image.size() < RomHeader::header_size) return RomHeaderError::TruncatedHeader;
    if (image[0] != 'N' || image[1] != 'E' || image[2] != 'S' || image[3] != 0x1a)
        return RomHeaderError::BadMagic;
    if (image.size() > max_rom_file_size) return RomHeaderError::Oversize;

    RomHeader header;
    const unsigned flags6 = image[6], flags7 = image[7];
    const bool nes2 = (flags7 & 0x0c) == 8;
    const bool ines = (flags7 & 0x0c) == 0 &&
        std::all_of(image.begin() + 12, image.begin() + RomHeader::header_size,
                    [](auto byte) { return byte == 0; });
    header.format = nes2 ? RomFormat::Nes2 : ines ? RomFormat::INes : RomFormat::ArchaicINes;
    header.mapper = (flags6 >> 4) | (nes2 || ines ? flags7 & 0xf0 : 0);
    header.trainer = (flags6 & 4) != 0;
    header.battery = (flags6 & 2) != 0;
    header.nametable_vertical_bit = (flags6 & 1) != 0;
    header.nametable_layout = (flags6 & 8) ? (nes2 ? NametableLayout::Alternative : NametableLayout::FourScreen) :
        header.nametable_vertical_bit ? NametableLayout::Vertical : NametableLayout::Horizontal;

    const auto prg = rom_size(image[4], nes2 ? image[9] & 15 : 0, 16384);
    const auto chr = rom_size(image[5], nes2 ? image[9] >> 4 : 0, 8192);
    const auto offset = header.prg_rom_offset();
    constexpr auto max = std::numeric_limits<std::size_t>::max();
    if (!prg || !chr || *prg > max - offset || *chr > max - offset - *prg)
        return RomHeaderError::Oversize;
    if (image.size() < offset + *prg + *chr) return RomHeaderError::TruncatedPayload;
    header.prg_rom_size = *prg;
    header.chr_rom_size = *chr;

    if (nes2) {
        header.mapper |= (image[8] & 15) << 8;
        header.submapper = image[8] >> 4;
        header.console = static_cast<RomConsole>(flags7 & 3);
        header.timing = static_cast<RomTiming>(image[12] & 3);
        if (header.console == RomConsole::VsSystem) {
            header.vs_ppu_type = image[13] & 15;
            header.vs_hardware_type = image[13] >> 4;
        } else if (header.console == RomConsole::Extended) {
            header.extended_console_type = image[13] & 15;
        }
        header.prg_ram_size = ram_size(image[10] & 15);
        header.prg_nvram_size = ram_size(image[10] >> 4);
        header.chr_ram_size = ram_size(image[11] & 15);
        header.chr_nvram_size = ram_size(image[11] >> 4);
        header.misc_rom_count = image[14] & 3;
        header.default_expansion_device = image[15] & 0x3f;
    } else {
        if (ines) {
            if (flags7 & 1) header.console = RomConsole::VsSystem;
            else if (flags7 & 2) header.console = RomConsole::PlayChoice10;
            header.timing = (image[9] & 1) ? RomTiming::Pal : RomTiming::Ntsc;
            (header.battery ? header.prg_nvram_size : header.prg_ram_size) = image[8] * 8192u;
        }
        if (*chr == 0) header.chr_ram_size = 8192;
    }
    return header;
}

}
