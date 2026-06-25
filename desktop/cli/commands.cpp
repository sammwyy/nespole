#include "cli/commands.hpp"
#include "cli/png.hpp"
#include "common/rom_id.hpp"
#include "common/rom_size.hpp"
#include "files/battery_file.hpp"
#include "files/mods.hpp"
#include "files/patch_file.hpp"
#include "nes/nes.hpp"
#include "nes/rom_header.hpp"

#include <charconv>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <optional>
#include <span>
#include <string_view>

namespace {
namespace fs = std::filesystem;

std::string utf8(const fs::path& path) {
    const auto text = path.u8string();
    return {text.begin(), text.end()};
}

bool number(std::string_view str, unsigned& v) {
    if (str.empty()) return false;
    const auto end = str.data() + str.size();
    const auto res = std::from_chars(str.data(), end, v, 10);
    return res.ec == std::errc{} && res.ptr == end;
}

bool load_rom_bytes(const fs::path& path, std::vector<std::uint8_t>& rom) {
    std::error_code ec;
    const auto size = fs::file_size(path, ec);
    if (ec || !size || size > nespole::max_rom_file_size) {
        std::cerr << "Could not open ROM: " << utf8(path) << '\n';
        return false;
    }
    std::ifstream in(path, std::ios::binary);
    rom.resize(static_cast<std::size_t>(size));
    if (!in.read(reinterpret_cast<char*>(rom.data()), static_cast<std::streamsize>(size))) {
        std::cerr << "Could not read ROM: " << utf8(path) << '\n';
        return false;
    }
    return true;
}

}

namespace nespole::cli {

void usage(std::ostream& out) {
    out << "Usage:\n"
        << "  nespole [rom.nes] [--fullscreen] [--paused] [--null-audio] [--patch file]\n"
        << "  nespole run <rom.nes> --frames <n> [--png out.png] [--patch file] [--dip n]\n"
        << "  nespole inspect <rom.nes>\n";
}

bool is_headless_command(std::span<const fs::path> args) {
    if (args.empty()) return false;
    const auto first = utf8(args[0]);
    return first == "run" || first == "inspect";
}

int run_headless(std::span<const fs::path> args) {
    if (args.size() < 2) {
        usage(std::cerr);
        return 2;
    }
    const auto cmd = utf8(args[0]);
    const auto& rom_path = args[1];

    std::vector<std::uint8_t> raw;
    if (!load_rom_bytes(rom_path, raw)) return 1;

    if (cmd == "inspect") {
        const auto parsed = nes::parse_rom_header(raw);
        const auto* hdr = std::get_if<nes::RomHeader>(&parsed);
        if (!hdr) {
            std::cerr << "Unsupported NES header\n";
            return 1;
        }
        std::cout << "Format: " << (hdr->format == nes::RomFormat::Nes2 ? "NES 2.0" : "iNES")
                  << "\nMapper: " << hdr->mapper << "." << hdr->submapper
                  << "\nPRG ROM: " << (hdr->prg_rom_size / 1024) << " KiB"
                  << "\nCHR ROM: " << (hdr->chr_rom_size / 1024) << " KiB\n";
        return 0;
    }

    unsigned frames = 0;
    fs::path png_out;
    std::vector<fs::path> patches;
    std::optional<unsigned> dip;

    if (args.size() % 2 != 0) {
        usage(std::cerr);
        return 2;
    }
    for (std::size_t i = 2; i < args.size(); i += 2) {
        const auto flag = utf8(args[i]);
        const auto& val = args[i + 1];
        if (flag == "--frames") {
            if (!number(utf8(val), frames) || !frames) { usage(std::cerr); return 2; }
        } else if (flag == "--png") {
            png_out = val;
        } else if (flag == "--patch") {
            patches.push_back(val);
        } else if (flag == "--dip") {
            if (!number(utf8(val), dip.emplace())) { usage(std::cerr); return 2; }
        } else {
            usage(std::cerr);
            return 2;
        }
    }
    if (!frames) {
        usage(std::cerr);
        return 2;
    }

    auto working = raw;
    std::string err;
    for (const auto& p : patches) {
        auto patched = apply_patch_file(working, p, err);
        if (!patched) {
            std::cerr << err << '\n';
            return 1;
        }
        working = std::move(*patched);
    }

    nes::Nes system;
    const std::span<const std::uint8_t> orig_span = working != raw ? std::span<const std::uint8_t>(raw) : std::span<const std::uint8_t>{};
    if (!system.load_patched_rom(working, orig_span, err)) {
        std::cerr << err << '\n';
        return 1;
    }
    if (dip) {
        if (!system.dip_count()) { std::cerr << "Cartridge has no DIP switches\n"; return 1; }
        if (!system.set_dip(*dip)) { std::cerr << "DIP value is out of range for this cartridge\n"; return 1; }
        system.power();
    }

    for (unsigned f = 0; f < frames; ++f) system.run_frame();
    if (!png_out.empty() && !write_png(png_out, system.width(), system.height(), system.framebuffer())) {
        std::cerr << "Could not write PNG: " << utf8(png_out) << '\n';
        return 1;
    }

    const auto d = system.debug_state();
    std::cout << frames << " frames, PC=$" << std::hex << std::uppercase << std::setw(4) << std::setfill('0') << d.pc << std::dec << '\n';
    return 0;
}

std::optional<desktop::DesktopLaunchRequest> parse_desktop_args(std::span<const fs::path> args, std::ostream& err) {
    desktop::DesktopLaunchRequest req;
    for (std::size_t i = 0; i < args.size(); ++i) {
        const auto s = utf8(args[i]);
        if (s == "--fullscreen") req.fullscreen = true;
        else if (s == "--paused") req.start_paused = true;
        else if (s == "--null-audio") req.null_audio = true;
        else if (s == "--patch" && i + 1 < args.size()) req.patches.push_back(args[++i]);
        else if (!s.empty() && s[0] == '-') {
            err << "Unknown option: " << s << '\n';
            return std::nullopt;
        } else if (req.rom.empty()) {
            req.rom = args[i];
        } else {
            err << "Unexpected argument: " << s << '\n';
            return std::nullopt;
        }
    }
    return req;
}

}
