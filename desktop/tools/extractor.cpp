#include "tools/extractor.hpp"
#include "nes/fds_disk.hpp"
#include "nes/mapper_registry.hpp"
#include "nes/nsf.hpp"
#include "nes/rom_header.hpp"
#include "snes/cartridge.hpp"

#include <algorithm>
#include <cstdio>
#include <iomanip>
#include <map>
#include <set>
#include <sstream>

namespace nespole::desktop {
namespace {

void write_rgba(std::vector<std::uint8_t>& out, std::size_t pixel_index, std::uint32_t rgb) {
    const auto base = pixel_index * 4;
    out[base + 0] = static_cast<std::uint8_t>((rgb >> 16) & 0xffu);
    out[base + 1] = static_cast<std::uint8_t>((rgb >> 8) & 0xffu);
    out[base + 2] = static_cast<std::uint8_t>(rgb & 0xffu);
    out[base + 3] = 255;
}

unsigned nes_pattern_color(const System& s, unsigned tile_addr, unsigned x, unsigned y) {
    const auto lo = s.debug_read(MemorySpace::Ppu, tile_addr + y);
    const auto hi = s.debug_read(MemorySpace::Ppu, tile_addr + y + 8);
    return ((lo >> (7 - x)) & 1u) | (((hi >> (7 - x)) & 1u) << 1u);
}

std::uint32_t nes_palette_pixel(const System& s, unsigned palette_bank, unsigned color_idx) {
    const auto pal_entry = s.debug_read(MemorySpace::Palette, color_idx ? palette_bank * 4 + color_idx : 0);
    return s.palette_color(pal_entry);
}

unsigned snes_tile_pixel(const System& s, unsigned start, unsigned bpp, unsigned x, unsigned y) {
    unsigned out = 0;
    for (unsigned k = 0; k < bpp; ++k) {
        const auto row = s.debug_read(MemorySpace::Ppu, (start + (k / 2) * 16 + y * 2 + (k % 2)) & 0xffffu);
        out |= ((row >> (7 - x)) & 1u) << k;
    }
    return out;
}

std::string lower_ext(const std::filesystem::path& path) {
    auto u8 = path.extension().u8string();
    std::string out(u8.begin(), u8.end());
    for (auto& ch : out) if (ch >= 'A' && ch <= 'Z') ch = static_cast<char>(ch - 'A' + 'a');
    return out;
}

}

RomInspection inspect_rom_image(std::span<const std::uint8_t> image, const std::filesystem::path& path) {
    RomInspection info;
    const auto ext = lower_ext(path);
    if (ext == ".sfc" || ext == ".smc") {
        info.is_snes = true;
        const auto header = snes::inspect_rom(image);
        info.format = "SNES Cartridge";
        info.mapper_id = static_cast<unsigned>(header.mapping);
        info.mapper_name = snes::mapping_name(info.mapper_id);
        info.prg_rom_bytes = image.size() > header.offset ? image.size() - header.offset : 0;
        info.ram_bytes = header.ram_size;
        info.battery = header.battery;
        std::ostringstream ss;
        ss << "SNES (" << info.mapper_name << (header.pal ? ", PAL" : ", NTSC") << ") - "
           << (info.prg_rom_bytes / 1024) << " KiB ROM";
        if (info.ram_bytes) ss << ", " << (info.ram_bytes / 1024) << " KiB SRAM";
        if (header.unsupported) ss << " [Unsupported chip: " << header.unsupported << "]";
        info.summary = ss.str();
        return info;
    }

    if (ext == ".nsf" || ext == ".nsfe" || nes::is_nsf_image(image)) {
        info.format = "NES Sound Format";
        info.mapper_id = 31;
        info.mapper_name = "NSF Audio Driver";
        std::string err;
        if (auto nsf = nes::parse_nsf_image(image, err)) {
            info.prg_rom_bytes = nsf->rom_data.size();
            std::ostringstream ss;
            ss << (nsf->version >= 2 ? "NSF2" : "NSF") << " - ";
            if (!nsf->title.empty()) ss << "\"" << nsf->title << "\" ";
            if (!nsf->artist.empty()) ss << "by " << nsf->artist << " - ";
            ss << nsf->total_songs << " track(s)";
            if (nsf->sound_chips) ss << ", chips=0x" << std::hex << unsigned(nsf->sound_chips) << std::dec;
            info.summary = ss.str();
        } else {
            info.summary = "NSF Audio (" + err + ")";
        }
        return info;
    }

    if (ext == ".fds" || ext == ".qd" || nes::is_fds_image(image)) {
        info.is_fds = true;
        info.format = "Famicom Disk System";
        info.mapper_id = 20;
        info.mapper_name = "FDS RAM Adapter";
        std::string err;
        if (auto disk = nes::FdsDisk::load(image, err)) {
            std::ostringstream ss;
            ss << "FDS Disk Image - " << disk->side_count() << " side(s)";
            info.summary = ss.str();
        } else {
            info.summary = "FDS Disk Image (" + err + ")";
        }
        return info;
    }

    const auto parsed = nes::parse_rom_header(image);
    if (const auto* hdr = std::get_if<nes::RomHeader>(&parsed)) {
        info.format = hdr->format == nes::RomFormat::Nes2 ? "NES 2.0" : "iNES";
        info.mapper_id = hdr->mapper;
        info.submapper_id = hdr->format == nes::RomFormat::Nes2 ? hdr->submapper : 0;
        if (const auto* reg = nes::find_mapper({info.mapper_id, info.submapper_id})) {
            info.mapper_name = std::string(reg->name);
        } else if (const auto* base_reg = nes::find_mapper({info.mapper_id, 0})) {
            info.mapper_name = std::string(base_reg->name);
        }
        if (info.mapper_name.empty()) {
            info.mapper_name = "Mapper " + std::to_string(info.mapper_id);
        }
        info.prg_rom_bytes = hdr->prg_rom_size;
        info.chr_rom_bytes = hdr->chr_rom_size;
        info.ram_bytes = hdr->prg_ram_size + hdr->prg_nvram_size;
        info.battery = hdr->battery;

        std::ostringstream ss;
        ss << info.format << " - Mapper " << info.mapper_id;
        if (info.submapper_id) ss << "." << info.submapper_id;
        ss << " (" << info.mapper_name << ") - PRG " << (info.prg_rom_bytes / 1024) << " KiB, CHR "
           << (info.chr_rom_bytes ? std::to_string(info.chr_rom_bytes / 1024) + " KiB ROM" : "RAM");
        if (info.battery) ss << ", Battery";
        info.summary = ss.str();
    } else {
        info.format = "Unknown";
        info.summary = "Unrecognized ROM header";
    }
    return info;
}

std::string generate_disassembly_listing(const System& system, std::uint32_t start_addr, std::uint32_t end_addr,
                                         bool pseudo_c) {
    const std::uint32_t max_bus = system.is_snes() ? 0xffffffu : 0xffffu;
    start_addr = std::min(start_addr, max_bus);
    end_addr = std::min(std::max(start_addr, end_addr), max_bus);
    if (end_addr - start_addr > 0x10000u) end_addr = start_addr + 0x10000u;

    struct DecodedLine {
        std::uint32_t addr;
        unsigned size;
        std::string text;
        std::array<std::uint8_t, 4> bytes{};
    };

    const auto dstate = system.debug_state();
    CpuWidths widths{dstate.accumulator8, dstate.index8, dstate.emulation};

    std::vector<DecodedLine> lines;
    std::map<std::uint32_t, std::string> labels;

    // Seed hardware vectors for NES / SNES bank 0
    if (!system.is_snes() && start_addr <= 0xfffau && end_addr >= 0xffffu) {
        const auto vec = [&](std::uint16_t a) {
            return static_cast<std::uint32_t>(system.peek(a) | (system.peek(a + 1) << 8));
        };
        labels.emplace(vec(0xfffa), "vec_nmi");
        labels.emplace(vec(0xfffc), "vec_reset");
        labels.emplace(vec(0xfffe), "vec_irq");
    }

    for (std::uint32_t pc = start_addr; pc <= end_addr;) {
        const auto dis = system.disassemble(pc, &widths);
        widths = dis.next_widths;
        const unsigned step = std::max(1u, dis.size);
        DecodedLine dl{pc, step, dis.text, {}};
        for (unsigned i = 0; i < step && i < 4; ++i) {
            dl.bytes[i] = system.peek((pc + i) & max_bus);
        }

        // Detect jump / branch targets of the form "... $XXXX"
        const auto dollar = dis.text.find('$');
        if (dollar != std::string::npos &&
            (dis.text.starts_with("JSR ") || dis.text.starts_with("JMP ") ||
             dis.text.starts_with("BPL ") || dis.text.starts_with("BMI ") ||
             dis.text.starts_with("BVC ") || dis.text.starts_with("BVS ") ||
             dis.text.starts_with("BCC ") || dis.text.starts_with("BCS ") ||
             dis.text.starts_with("BNE ") || dis.text.starts_with("BEQ ") ||
             dis.text.starts_with("BRA ") || dis.text.starts_with("BRL "))) {
            if (dis.text.find('(') == std::string::npos && dis.text.find(',') == std::string::npos) {
                char* endptr = nullptr;
                const unsigned long target = std::strtoul(dis.text.c_str() + dollar + 1, &endptr, 16);
                if (endptr != dis.text.c_str() + dollar + 1) {
                    const std::uint32_t full_target = system.is_snes()
                        ? ((pc & 0xff0000u) | (static_cast<std::uint32_t>(target) & 0xffffu))
                        : static_cast<std::uint32_t>(target & 0xffffu);
                    if (full_target >= start_addr && full_target <= end_addr && !labels.contains(full_target)) {
                        char name[24]{};
                        std::snprintf(name, sizeof name, dis.text.starts_with("JSR") ? "sub_%04X" : "loc_%04X",
                                      full_target & 0xffffu);
                        labels.emplace(full_target, name);
                    }
                }
            }
        }

        lines.push_back(std::move(dl));
        if (pc > max_bus - step) break;
        pc += step;
    }

    std::ostringstream out;
    out << "; Nespole Static Disassembly / Decompilation View\n"
        << "; Range: $" << std::hex << std::uppercase << start_addr << " - $" << end_addr << std::dec << "\n\n";

    for (const auto& line : lines) {
        if (const auto it = labels.find(line.addr); it != labels.end()) {
            out << "\n" << it->second << ":\n";
        }
        char row[160]{};
        std::string hex_bytes;
        for (unsigned i = 0; i < line.size && i < 4; ++i) {
            char b[4]{};
            std::snprintf(b, sizeof b, "%02X ", line.bytes[i]);
            hex_bytes += b;
        }
        while (hex_bytes.size() < 12) hex_bytes.push_back(' ');

        if (!pseudo_c) {
            std::snprintf(row, sizeof row, system.is_snes() ? "  $%06X:  %s  %-24s" : "  $%04X:  %s  %-24s",
                          line.addr, hex_bytes.c_str(), line.text.c_str());
            out << row << '\n';
        } else {
            // Structured pseudo-C translation for reverse engineering inspection
            std::string pseudo = "/* " + line.text + " */";
            const auto sp = line.text.find(' ');
            const auto op = line.text.substr(0, sp);
            const auto arg = sp == std::string::npos ? std::string{} : line.text.substr(sp + 1);
            if (op == "LDA") pseudo = "A = read(" + arg + ");";
            else if (op == "LDX") pseudo = "X = read(" + arg + ");";
            else if (op == "LDY") pseudo = "Y = read(" + arg + ");";
            else if (op == "STA") pseudo = "write(" + arg + ", A);";
            else if (op == "STX") pseudo = "write(" + arg + ", X);";
            else if (op == "STY") pseudo = "write(" + arg + ", Y);";
            else if (op == "TAX") pseudo = "X = A;";
            else if (op == "TAY") pseudo = "Y = A;";
            else if (op == "TXA") pseudo = "A = X;";
            else if (op == "TYA") pseudo = "A = Y;";
            else if (op == "INX") pseudo = "++X;";
            else if (op == "INY") pseudo = "++Y;";
            else if (op == "DEX") pseudo = "--X;";
            else if (op == "DEY") pseudo = "--Y;";
            else if (op == "INC") pseudo = "++mem[" + arg + "];";
            else if (op == "DEC") pseudo = "--mem[" + arg + "];";
            else if (op == "ADC") pseudo = "A = adc(A, " + arg + ");";
            else if (op == "SBC") pseudo = "A = sbc(A, " + arg + ");";
            else if (op == "AND") pseudo = "A &= " + arg + ";";
            else if (op == "ORA") pseudo = "A |= " + arg + ";";
            else if (op == "EOR") pseudo = "A ^= " + arg + ";";
            else if (op == "CMP") pseudo = "cmp(A, " + arg + ");";
            else if (op == "CPX") pseudo = "cmp(X, " + arg + ");";
            else if (op == "CPY") pseudo = "cmp(Y, " + arg + ");";
            else if (op == "JSR") pseudo = "call(" + arg + ");";
            else if (op == "JMP") pseudo = "goto " + arg + ";";
            else if (op == "RTS" || op == "RTL") pseudo = "return;";
            else if (op == "RTI") pseudo = "return_from_interrupt();";
            else if (op == "BEQ") pseudo = "if (Z) goto " + arg + ";";
            else if (op == "BNE") pseudo = "if (!Z) goto " + arg + ";";
            else if (op == "BCC") pseudo = "if (!C) goto " + arg + ";";
            else if (op == "BCS") pseudo = "if (C) goto " + arg + ";";
            else if (op == "BMI") pseudo = "if (N) goto " + arg + ";";
            else if (op == "BPL") pseudo = "if (!N) goto " + arg + ";";
            else if (op == "NOP") pseudo = ";";

            std::snprintf(row, sizeof row, system.is_snes() ? "  /* $%06X */  %-34s  // %s" : "  /* $%04X */  %-34s  // %s",
                          line.addr, pseudo.c_str(), line.text.c_str());
            out << row << '\n';
        }
    }
    return out.str();
}

RgbaImage render_nes_pattern_tables(const System& system, unsigned palette_bank) {
    RgbaImage img{256, 128, std::vector<std::uint8_t>(256 * 128 * 4)};
    palette_bank &= 7u;
    for (unsigned y = 0; y < 128; ++y) {
        for (unsigned x = 0; x < 256; ++x) {
            const unsigned tile = (x / 128) * 256 + (y / 8) * 16 + (x / 8) % 16;
            const auto color = nes_palette_pixel(system, palette_bank, nes_pattern_color(system, tile * 16, x % 8, y % 8));
            write_rgba(img.rgba, y * 256 + x, color);
        }
    }
    return img;
}

RgbaImage render_nes_nametables(const System& system) {
    RgbaImage img{512, 480, std::vector<std::uint8_t>(512 * 480 * 4)};
    const auto video = system.video_debug();
    for (unsigned y = 0; y < 480; y += 8) {
        for (unsigned x = 0; x < 512; x += 8) {
            const unsigned base = 0x2000 + 0x400 * ((x / 256) + 2 * (y / 240));
            const unsigned tx = (x / 8) % 32, ty = (y / 8) % 30;
            const auto tile = system.debug_read(MemorySpace::Ppu, base + ty * 32 + tx);
            const auto attribute = system.debug_read(MemorySpace::Ppu, base + 960 + (ty / 4) * 8 + tx / 4);
            const auto bank = (attribute >> ((ty & 2) * 2 + (tx & 2))) & 3u;
            for (unsigned row = 0; row < 8; ++row) {
                for (unsigned col = 0; col < 8; ++col) {
                    const auto color = nes_palette_pixel(
                        system, bank, nes_pattern_color(system, video.background_pattern + tile * 16, col, row));
                    write_rgba(img.rgba, (y + row) * 512 + (x + col), color);
                }
            }
        }
    }
    return img;
}

RgbaImage render_snes_tiles(const System& system, unsigned bg_layer, unsigned palette_bank) {
    const auto v = system.video_debug();
    bg_layer &= 3u;
    palette_bank &= 7u;
    const auto& layer = v.layers[bg_layer];
    if (!layer.bpp || (v.mode == 7 && bg_layer != 0)) return {};

    RgbaImage img{128, 128, std::vector<std::uint8_t>(128 * 128 * 4)};
    for (unsigned y = 0; y < 128; ++y) {
        for (unsigned x = 0; x < 128; ++x) {
            const unsigned tile = (y / 8) * 16 + x / 8;
            std::uint32_t rgb = 0;
            if (v.mode == 7) {
                rgb = system.palette_color(system.debug_read(MemorySpace::Ppu, (tile * 64 + (y % 8) * 8 + (x % 8)) * 2 + 1));
            } else {
                const auto index = snes_tile_pixel(system, layer.tiles + tile * 8 * layer.bpp, layer.bpp, x % 8, y % 8);
                const auto base = v.mode == 0 ? bg_layer * 32 : 0;
                rgb = system.palette_color(static_cast<std::uint8_t>(
                    index + (layer.bpp == 8 ? 0 : base + (palette_bank << layer.bpp))));
            }
            write_rgba(img.rgba, y * 128 + x, rgb);
        }
    }
    return img;
}

RgbaImage render_snes_tilemap(const System& system, unsigned bg_layer) {
    const auto v = system.video_debug();
    bg_layer &= 3u;
    const auto& layer = v.layers[bg_layer];
    if (!layer.bpp || (v.mode != 7 && (!layer.width || !layer.height)) || (v.mode == 7 && bg_layer != 0)) return {};

    const unsigned columns = v.mode == 7 ? 128u : layer.width;
    const unsigned rows = v.mode == 7 ? 128u : layer.height;
    const unsigned tile_size = (layer.large_tiles && v.mode != 7) ? 16u : 8u;
    const unsigned map_w = columns * tile_size;
    const unsigned map_h = rows * tile_size;

    RgbaImage img{static_cast<int>(map_w), static_cast<int>(map_h),
                  std::vector<std::uint8_t>(static_cast<std::size_t>(map_w) * map_h * 4)};

    const auto tile_color = [&](unsigned tile, unsigned x, unsigned y, unsigned bank) -> std::uint32_t {
        if (v.mode == 7) {
            return system.palette_color(system.debug_read(MemorySpace::Ppu, (tile * 64 + y * 8 + x) * 2 + 1));
        }
        const auto index = snes_tile_pixel(system, layer.tiles + tile * 8 * layer.bpp, layer.bpp, x, y);
        const auto base = v.mode == 0 ? bg_layer * 32 : 0;
        return system.palette_color(static_cast<std::uint8_t>(
            index + (layer.bpp == 8 ? 0 : base + (bank << layer.bpp))));
    };

    for (unsigned y = 0; y < rows; ++y) {
        for (unsigned x = 0; x < columns; ++x) {
            unsigned tile = 0;
            if (v.mode == 7) {
                tile = system.debug_read(MemorySpace::Ppu, (y * 128 + x) * 2);
            } else {
                const auto map = layer.map + 2 * ((y % 32) * 32 + (x % 32) +
                    1024 * ((x / 32) + (columns / 32) * (y / 32)));
                tile = system.debug_read(MemorySpace::Ppu, map & 0xffffu) |
                       (system.debug_read(MemorySpace::Ppu, (map + 1) & 0xffffu) << 8);
            }
            for (unsigned j = 0; j < tile_size; ++j) {
                for (unsigned i = 0; i < tile_size; ++i) {
                    const auto px = (tile & 0x4000u) ? (tile_size - 1 - i) : i;
                    const auto py = (tile & 0x8000u) ? (tile_size - 1 - j) : j;
                    const auto idx = ((tile & 1023u) + px / 8 + 16 * (py / 8)) & 1023u;
                    write_rgba(img.rgba, (y * tile_size + j) * map_w + (x * tile_size + i),
                               tile_color(idx, px % 8, py % 8, (tile >> 10) & 7u));
                }
            }
        }
    }
    return img;
}

RgbaImage render_palette_swatches(const System& system) {
    const unsigned cols = system.is_snes() ? 16u : 16u;
    const unsigned rows = system.is_snes() ? 16u : 2u;
    constexpr unsigned cell = 16u;
    const unsigned w = cols * cell;
    const unsigned h = rows * cell;
    RgbaImage img{static_cast<int>(w), static_cast<int>(h), std::vector<std::uint8_t>(w * h * 4)};

    for (unsigned r = 0; r < rows; ++r) {
        for (unsigned c = 0; c < cols; ++c) {
            const unsigned idx = r * cols + c;
            const auto pal_val = system.is_snes()
                ? static_cast<std::uint8_t>(idx)
                : system.debug_read(MemorySpace::Palette, idx);
            const auto rgb = system.palette_color(pal_val);
            for (unsigned py = 0; py < cell; ++py) {
                for (unsigned px = 0; px < cell; ++px) {
                    write_rgba(img.rgba, (r * cell + py) * w + (c * cell + px), rgb);
                }
            }
        }
    }
    return img;
}

std::vector<std::uint8_t> extract_prg_rom(std::span<const std::uint8_t> rom_bytes, bool is_snes) {
    if (is_snes) {
        const auto hdr = snes::inspect_rom(rom_bytes);
        if (hdr.offset >= rom_bytes.size()) return {};
        return {rom_bytes.begin() + hdr.offset, rom_bytes.end()};
    }
    const auto parsed = nes::parse_rom_header(rom_bytes);
    const auto* hdr = std::get_if<nes::RomHeader>(&parsed);
    if (!hdr) return {};
    const auto start = hdr->prg_rom_offset();
    if (start + hdr->prg_rom_size > rom_bytes.size()) return {};
    const auto sub = rom_bytes.subspan(start, hdr->prg_rom_size);
    return {sub.begin(), sub.end()};
}

std::vector<std::uint8_t> extract_chr_rom(std::span<const std::uint8_t> rom_bytes) {
    const auto parsed = nes::parse_rom_header(rom_bytes);
    const auto* hdr = std::get_if<nes::RomHeader>(&parsed);
    if (!hdr || !hdr->chr_rom_size) return {};
    const auto start = hdr->prg_rom_offset() + hdr->prg_rom_size;
    if (start + hdr->chr_rom_size > rom_bytes.size()) return {};
    const auto sub = rom_bytes.subspan(start, hdr->chr_rom_size);
    return {sub.begin(), sub.end()};
}

std::vector<std::uint8_t> dump_memory_space(const System& system, MemorySpace space) {
    std::uint32_t size = 0;
    if (system.is_snes()) {
        switch (space) {
        case MemorySpace::Cpu: size = 0x10000u; break; // Bank 00 snapshot
        case MemorySpace::Ppu: size = 0x10000u; break;
        case MemorySpace::Oam: size = 0x220u; break;
        case MemorySpace::Palette: size = 0x200u; break;
        case MemorySpace::Wram: size = 0x20000u; break;
        case MemorySpace::Aram: size = 0x10000u; break;
        }
    } else {
        switch (space) {
        case MemorySpace::Cpu: size = 0x10000u; break;
        case MemorySpace::Ppu: size = 0x4000u; break;
        case MemorySpace::Oam: size = 0x100u; break;
        case MemorySpace::Palette: size = 0x20u; break;
        case MemorySpace::Wram: size = 0x800u; break;
        case MemorySpace::Aram: size = 0u; break;
        }
    }
    std::vector<std::uint8_t> out(size);
    for (std::uint32_t i = 0; i < size; ++i) {
        out[i] = system.debug_read(space, i);
    }
    return out;
}

}
