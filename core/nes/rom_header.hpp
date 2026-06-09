#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <variant>

namespace nespole::nes {

enum class RomFormat { ArchaicINes, INes, Nes2 };
enum class RomConsole { NesFamicom, VsSystem, PlayChoice10, Extended };
enum class RomTiming { Ntsc, Pal, MultiRegion, Dendy };
enum class NametableLayout { Horizontal, Vertical, FourScreen, Alternative };
enum class RomHeaderError { TruncatedHeader, BadMagic, Oversize, TruncatedPayload };

struct RomHeader {
    static constexpr std::size_t header_size = 16;
    static constexpr std::size_t trainer_size = 512;

    RomFormat format{};
    unsigned mapper{}, submapper{};
    std::size_t prg_rom_size{}, chr_rom_size{};
    bool trainer{}, battery{};
    NametableLayout nametable_layout{};
    bool nametable_vertical_bit{};
    RomConsole console{};
    RomTiming timing{};
    unsigned vs_ppu_type{}, vs_hardware_type{}, extended_console_type{};
    // Legacy iNES PRG memory may be unspecified (zero) and is inferred by the board.
    std::size_t prg_ram_size{}, prg_nvram_size{}, chr_ram_size{}, chr_nvram_size{};
    unsigned misc_rom_count{}, default_expansion_device{};

    std::size_t prg_rom_offset() const { return header_size + (trainer ? trainer_size : 0); }
};

std::variant<RomHeader, RomHeaderError> parse_rom_header(std::span<const std::uint8_t> image);

}
