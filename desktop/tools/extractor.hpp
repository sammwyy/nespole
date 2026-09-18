#pragma once

#include "common/system.hpp"

#include <cstdint>
#include <filesystem>
#include <span>
#include <string>
#include <vector>

namespace nespole::desktop {

struct RomInspection {
    std::string summary;
    std::string format;
    std::string mapper_name;
    unsigned mapper_id{};
    unsigned submapper_id{};
    std::size_t prg_rom_bytes{};
    std::size_t chr_rom_bytes{};
    std::size_t ram_bytes{};
    bool battery{};
    bool is_snes{};
    bool is_fds{};
};

struct RgbaImage {
    int width{};
    int height{};
    std::vector<std::uint8_t> rgba;
};

RomInspection inspect_rom_image(std::span<const std::uint8_t> image, const std::filesystem::path& path);

// Static disassembly / decompilation listing of mapped CPU space or PRG ROM with automatic branch/jump label detection
std::string generate_disassembly_listing(const System& system, std::uint32_t start_addr, std::uint32_t end_addr,
                                         bool pseudo_c = false);

// Live graphic renderers for both UI panels and PNG asset extraction
RgbaImage render_nes_pattern_tables(const System& system, unsigned palette_bank);
RgbaImage render_nes_nametables(const System& system);
RgbaImage render_snes_tiles(const System& system, unsigned bg_layer, unsigned palette_bank);
RgbaImage render_snes_tilemap(const System& system, unsigned bg_layer);
RgbaImage render_palette_swatches(const System& system);

// Binary extractors from raw ROM image or live system memory
std::vector<std::uint8_t> extract_prg_rom(std::span<const std::uint8_t> rom_bytes, bool is_snes);
std::vector<std::uint8_t> extract_chr_rom(std::span<const std::uint8_t> rom_bytes);
std::vector<std::uint8_t> dump_memory_space(const System& system, MemorySpace space);

}
