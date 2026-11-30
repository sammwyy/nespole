#include "cli/commands.hpp"
#include "cli/png.hpp"
#include "common/cheat.hpp"
#include "common/rom_id.hpp"
#include "common/rom_size.hpp"
#include "files/battery_file.hpp"
#include "files/mods.hpp"
#include "files/patch_file.hpp"
#include "files/rom_registry.hpp"
#include "files/tas_file.hpp"
#include "nes/datach.hpp"
#include "nes/nes.hpp"
#include "nes/sunsoft.hpp"
#include "snes/snes.hpp"
#include "tools/extractor.hpp"
#include "ui/video_filters.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <iterator>
#include <map>
#include <optional>
#include <span>
#include <sstream>
#include <string_view>
#include <utility>

namespace {
using nespole::nes::Nes;
namespace fs = std::filesystem;

struct Options {
    std::string command;
    std::optional<std::string> barcode;
    fs::path rom, png, input, movie, json, bios, subcart, out_dir;
    std::vector<fs::path> patches;
    std::vector<std::string> cheats;
    unsigned frames{};
    std::optional<unsigned> dip;
    std::optional<std::optional<unsigned>> disk_side;
    std::uint32_t start_addr{0x8000}, end_addr{0x81ff};
    bool pseudo_c{};
    bool explicit_model{};
    bool famicom_mic{};
    nespole::nes::ControllerType port1{nespole::nes::ControllerType::Standard};
    nespole::nes::ControllerType port2{nespole::nes::ControllerType::Standard};
    nespole::nes::NesQuirks quirks{};
    nespole::ConsoleModel model{nespole::ConsoleModel::NES_NTSC};
};
struct Entry { std::string name; std::uint16_t address; };

std::string utf8(const fs::path& path) {
    const auto text = path.u8string();
    return {text.begin(), text.end()};
}

std::string lower_ascii(std::string s) {
    for (auto& c : s) if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    return s;
}

bool number(std::string_view str, unsigned& v, int base = 10) {
    if (base == 16) {
        if (str.starts_with("0x") || str.starts_with("0X")) str.remove_prefix(2);
        else if (str.starts_with('$')) str.remove_prefix(1);
    }
    if (str.empty()) return false;
    const auto end = str.data() + str.size();
    const auto result = std::from_chars(str.data(), end, v, base);
    return result.ec == std::errc{} && result.ptr == end;
}

bool load_rom_bytes(const fs::path& path, std::vector<std::uint8_t>& rom) {
    std::ifstream file(path, std::ios::binary);
    if (!file) {
        std::cerr << "Could not open ROM: " << utf8(path) << '\n';
        return false;
    }
    const auto oversized = [&] {
        std::cerr << "ROM exceeds file size limit: " << utf8(path) << '\n';
        return false;
    };
    std::error_code size_error;
    const auto size = fs::file_size(path, size_error);
    if (!size_error) {
        if (size > nespole::max_rom_file_size) return oversized();
        rom.reserve(static_cast<std::size_t>(size));
    }
    std::array<std::uint8_t, 64 * 1024> block{};
    do {
        const auto remaining = nespole::max_rom_file_size - rom.size();
        file.read(reinterpret_cast<char*>(block.data()), std::min(block.size(), remaining + 1));
        const auto count = static_cast<std::size_t>(file.gcount());
        if (count > remaining) return oversized();
        const auto total = rom.size() + count;
        if (total > rom.capacity())
            rom.reserve(std::min(nespole::max_rom_file_size, std::max(total, 2 * rom.capacity())));
        rom.insert(rom.end(), block.begin(), block.begin() + count);
    } while (file);
    if (!file.eof() || file.bad()) {
        std::cerr << "Could not read ROM: " << utf8(path) << '\n';
        return false;
    }
    return true;
}

std::optional<Options> parse_headless_options(std::span<const fs::path> args) {
    if (args.size() < 2) return {};
    Options o{};
    o.command = utf8(args[0]);
    o.rom = args[1];

    if (o.command == "inspect") {
        if (args.size() != 2) return {};
        return o;
    }
    if (o.command == "extract") {
        for (std::size_t i = 2; i < args.size(); ++i) {
            const auto flag = utf8(args[i]);
            if (flag == "--out" && i + 1 < args.size()) o.out_dir = args[++i];
            else if (flag == "--frames" && i + 1 < args.size()) {
                if (!number(utf8(args[++i]), o.frames)) return {};
            } else if (flag == "--bios" && i + 1 < args.size()) {
                o.bios = args[++i];
            } else return {};
        }
        if (o.out_dir.empty()) o.out_dir = "extracted";
        return o;
    }
    if (o.command == "disasm") {
        for (std::size_t i = 2; i < args.size(); ++i) {
            const auto flag = utf8(args[i]);
            if (flag == "--pseudo-c") o.pseudo_c = true;
            else if (flag == "--start" && i + 1 < args.size()) {
                unsigned v{};
                if (!number(utf8(args[++i]), v, 16)) return {};
                o.start_addr = v;
            } else if (flag == "--end" && i + 1 < args.size()) {
                unsigned v{};
                if (!number(utf8(args[++i]), v, 16)) return {};
                o.end_addr = v;
            } else return {};
        }
        return o;
    }

    if (o.command != "run" && o.command != "accuracycoin") return {};
    if (args.size() % 2) return {};
    for (std::size_t i = 2; i < args.size(); i += 2) {
        const auto flag = utf8(args[i]);
        const auto& arg = args[i + 1];
        if (flag == "--png") o.png = arg;
        else if (flag == "--patch") o.patches.emplace_back(arg);
        else if (flag == "--cheat" && o.command == "run") o.cheats.emplace_back(utf8(arg));
        else if (flag == "--input" && o.command == "run") o.input = arg;
        else if (flag == "--movie" && o.command == "run" && !arg.empty()) o.movie = arg;
        else if (flag == "--barcode" && o.command == "run") o.barcode = utf8(arg);
        else if (flag == "--json" && o.command == "accuracycoin") o.json = arg;
        else if (flag == "--dip" && o.command == "run") {
            if (!number(utf8(arg), o.dip.emplace())) return {};
        } else if (flag == "--bios" && o.command == "run" && !arg.empty()) {
            o.bios = arg;
        } else if (flag == "--subcart" && o.command == "run" && !arg.empty()) {
            o.subcart = arg;
        } else if (flag == "--disk-side" && o.command == "run") {
            auto text = utf8(arg);
            auto lower_text = lower_ascii(text);
            if (lower_text == "eject" || lower_text == "ejected") {
                o.disk_side = std::optional<unsigned>{};
            } else if (const auto side = nespole::nes::parse_fds_side_label(text)) {
                o.disk_side = side;
            } else return {};
        } else if (flag == "--frames" && o.command == "run") {
            if (!number(utf8(arg), o.frames) || !o.frames) return {};
        } else if ((flag == "--port1" || flag == "--port2") && o.command == "run") {
            const auto v = lower_ascii(utf8(arg));
            nespole::nes::ControllerType ct{};
            if (v == "pad" || v == "standard") ct = nespole::nes::ControllerType::Standard;
            else if (v == "fourscore") ct = nespole::nes::ControllerType::FourScore;
            else if (v == "zapper") ct = nespole::nes::ControllerType::Zapper;
            else if (v == "vaus" || v == "paddle") ct = nespole::nes::ControllerType::Vaus;
            else if (v == "powerpad") ct = nespole::nes::ControllerType::PowerPad;
            else if (v == "snespad") ct = nespole::nes::ControllerType::SnesPad;
            else if (v == "snesmouse") ct = nespole::nes::ControllerType::SnesMouse;
            else return {};
            if (flag == "--port1") o.port1 = ct;
            else o.port2 = ct;
        } else if (flag == "--mic" && o.command == "run") {
            unsigned v{};
            if (!number(utf8(arg), v) || v > 1) return {};
            o.famicom_mic = v != 0;
        } else if (flag == "--dmc-duplication" && o.command == "run") {
            unsigned v{};
            if (!number(utf8(arg), v) || v > 1) return {};
            o.quirks.dmc_sample_duplication = v != 0;
        } else if (flag == "--oam-decay" && o.command == "run") {
            unsigned v{};
            if (!number(utf8(arg), v) || v > 1) return {};
            o.quirks.oam_decay = v != 0;
        } else if (flag == "--ppu-2000-glitch" && o.command == "run") {
            unsigned v{};
            if (!number(utf8(arg), v) || v > 1) return {};
            o.quirks.ppu_2000_scroll_glitch = v != 0;
        } else if (flag == "--ram-init" && o.command == "run") {
            const auto v = lower_ascii(utf8(arg));
            if (v == "zero" || v == "00") o.quirks.ram_init = nespole::nes::RamInitPattern::Zeros;
            else if (v == "ff" || v == "ones") o.quirks.ram_init = nespole::nes::RamInitPattern::Ones;
            else if (v == "stripe" || v == "hardware") o.quirks.ram_init = nespole::nes::RamInitPattern::HardwareStripe;
            else return {};
        } else if (flag == "--ppu-phase" && o.command == "run") {
            unsigned v{};
            if (!number(utf8(arg), v) || v > 3) return {};
            o.quirks.ppu_phase = static_cast<std::uint8_t>(v);
        } else if (flag == "--model" && o.command == "run") {
            const auto v = lower_ascii(utf8(arg));
            o.explicit_model = true;
            if (v == "auto") o.explicit_model = false;
            else if (v == "famicom" || v == "fc") o.model = nespole::ConsoleModel::Famicom;
            else if (v == "pal") o.model = nespole::ConsoleModel::NES_PAL;
            else if (v == "dendy") o.model = nespole::ConsoleModel::Dendy;
            else if (v == "nes" || v == "ntsc") o.model = nespole::ConsoleModel::NES_NTSC;
            else return {};
        } else return {};
    }
    if ((o.command == "run" && !o.frames && o.movie.empty()) ||
        ((!o.input.empty() || !o.subcart.empty() || o.barcode) && !o.movie.empty())) return {};
    if (o.command == "accuracycoin" && o.png.empty()) o.png = "accuracycoin.png";
    return o;
}

bool draw(nespole::System& nes, const fs::path& path) {
    if (path.empty() || write_png(path, nes.width(), nes.height(), nes.framebuffer())) return true;
    std::cerr << "Could not write PNG: " << utf8(path) << '\n';
    return false;
}

bool apply_dip(nespole::System& system, const Options& o) {
    if (!o.dip) return true;
    if (system.set_dip(*o.dip)) {
        system.power();
        return true;
    }
    if (!system.dip_count()) std::cerr << "Cartridge has no DIP switches\n";
    else std::cerr << "DIP value is out of range for this cartridge\n";
    return false;
}

bool apply_disk_side(nespole::System& system, const Options& o) {
    if (!o.disk_side) return true;
    if (!system.is_fds()) {
        std::cerr << "Disk side option requires an FDS disk image\n";
        return false;
    }
    if (*o.disk_side) {
        if (system.insert_disk_side(**o.disk_side)) return true;
        std::cerr << "Disk side is out of range for this FDS image\n";
        return false;
    }
    return system.eject_disk();
}

bool apply_cli_cheats(nespole::System& system, const std::vector<std::string>& codes) {
    if (codes.empty()) return true;
    std::vector<nespole::CheatRule> rules;
    for (const auto& code : codes) {
        std::string err;
        auto dec = nespole::decode_cheat_code(code, system.is_snes(), err);
        if (!dec) {
            std::cerr << "Invalid cheat '" << code << "': " << err << '\n';
            return false;
        }
        rules.insert(rules.end(), dec->rules.begin(), dec->rules.end());
    }
    system.set_cheats(rules);
    return true;
}

bool run(nespole::System& nes, const Options& o) {
    std::map<unsigned, std::array<std::uint16_t, 2>> script;
    std::map<unsigned, std::optional<unsigned>> disk_script;
    const unsigned max = nes.is_snes() ? 0xfff : 0xff;
    if (!o.input.empty()) {
        std::ifstream in(o.input);
        if (!in) { std::cerr << "Could not open input script: " << utf8(o.input) << '\n'; return false; }
        std::string line;
        for (unsigned lineno = 1; std::getline(in, line); ++lineno) {
            if (const auto comment = line.find('#'); comment != std::string::npos) line.resize(comment);
            std::istringstream tokens(line);
            std::string first, p1, p2, extra;
            if (!(tokens >> first)) continue;
            unsigned frame{};
            if (!number(first, frame) || !(tokens >> p1 >> p2) || (tokens >> extra)) {
                std::cerr << "Invalid input script at line " << lineno << '\n';
                return false;
            }
            if (p1 == "disk") {
                const auto lower_arg = lower_ascii(p2);
                std::optional<unsigned> side;
                if (lower_arg != "eject" && lower_arg != "ejected") {
                    side = nespole::nes::parse_fds_side_label(p2);
                    if (!side) {
                        std::cerr << "Invalid disk action in input script at line " << lineno << '\n';
                        return false;
                    }
                }
                if (!disk_script.emplace(frame, side).second) {
                    std::cerr << "Duplicate disk action in input script at line " << lineno << '\n';
                    return false;
                }
                continue;
            }
            unsigned a{}, b{};
            if (!number(p1, a, 16) || !number(p2, b, 16) || a > max || b > max ||
                !script.emplace(frame, std::array{std::uint16_t(a), std::uint16_t(b)}).second) {
                std::cerr << "Invalid input script at line " << lineno << '\n';
                return false;
            }
        }
    }
    for (unsigned i = 0; i < o.frames; ++i) {
        if (const auto it = disk_script.find(i); it != disk_script.end()) {
            const bool ok = it->second ? nes.insert_disk_side(*it->second) : nes.eject_disk();
            if (!ok) {
                std::cerr << "Disk action failed at frame " << i << '\n';
                return false;
            }
        }
        if (const auto it = script.find(i); it != script.end()) {
            for (unsigned port = 0; port < 2; ++port) nes.set_input(port, it->second[port]);
        }
        nes.run_frame();
    }
    const auto debug = nes.debug_state();
    std::cout << debug.frames << " frames, " << debug.cycles << (nes.is_snes() ? " master clocks, PC=$" : " CPU cycles, PC=$")
              << std::hex << std::uppercase << debug.pc << std::dec << '\n';
    return draw(nes, o.png);
}

bool run_movie(nespole::System& system, std::span<const std::uint8_t> rom, const Options& o,
               std::span<const std::uint8_t> original = {}) {
    std::string error;
    auto movie = nespole::tas::load_movie_file(o.movie, error);
    if (!movie) { std::cerr << error << '\n'; return false; }
    auto playback = nespole::tas::Playback::start(system, std::move(*movie), rom, error, original);
    if (!playback) { std::cerr << error << '\n'; return false; }
    if (!apply_dip(system, o) || !apply_disk_side(system, o) || !apply_cli_cheats(system, o.cheats)) return false;
    const auto total = playback->movie().frame_count();
    const auto frames = o.frames ? std::min<std::size_t>(total, o.frames) : total;
    while (playback->position() < frames) {
        if (!playback->run_frame()) { std::cerr << "TAS playback did not complete a frame\n"; return false; }
    }
    std::cout << "Played " << playback->position() << " / " << total << " TAS frames\n";
    return draw(system, o.png);
}

bool run_cartridge(nespole::System& system, const Options& o, const std::string& original_id,
                   std::span<const std::uint8_t> rom) {
    if (!apply_dip(system, o) || !apply_disk_side(system, o) || !apply_cli_cheats(system, o.cheats)) return false;
    if (o.barcode) {
        auto* nes = dynamic_cast<Nes*>(&system);
        auto* reader = nes ? dynamic_cast<nespole::nes::BarcodeReader*>(
            nes->peripheral(nespole::nes::PeripheralKind::BarcodeReader)) : nullptr;
        if (!reader) { std::cerr << "Barcode option requires a Datach cartridge\n"; return false; }
        if (!reader->scan(*o.barcode)) {
            std::cerr << "Expected 7, 8, 12 or 13 barcode digits\n";
            return false;
        }
    }
    auto save = o.rom;
    save += ".sav";
    const auto effective_id = original_id.empty() ? original_id : nespole::rom_id(rom);
    if (effective_id != original_id) save = nespole::ModLibrary(nespole::config_dir(), original_id).battery_path(effective_id);
    nespole::BatteryFile battery(std::move(save), system, nespole::config_dir() / "datach.eeprom");
    if (!battery.load(system)) {
        std::cerr << "Incorrect SRAM size or unreadable file: " << utf8(battery.path()) << '\n';
        return false;
    }
    if (!run(system, o)) return false;
    if (!battery.save(system)) {
        std::cerr << "Could not write SRAM: " << utf8(battery.path()) << '\n';
        return false;
    }
    return true;
}

std::vector<Entry> catalog(std::span<const std::uint8_t> rom) {
    if (rom.size() < 16 + 32768 || rom[4] != 2 || (rom[6] & 0xf4) || (rom[7] & 0xf0)) return {};
    const auto prg = rom.subspan(16, 32768);
    constexpr std::string_view first = "CPU Behavior";
    const auto it = std::search(prg.begin(), prg.end(), first.begin(), first.end());
    if (it == prg.end()) return {};
    std::size_t page = it - prg.begin();
    auto cursor = page;
    while (cursor < prg.size() && prg[cursor++] != 255) {}
    constexpr std::string_view entry = "ROM is not writable";
    if (cursor + entry.size() > prg.size() ||
        !std::equal(entry.begin(), entry.end(), prg.begin() + cursor)) return {};
    const auto word = [&](std::size_t pos) { return prg[pos] | (prg[pos + 1] << 8); };
    std::optional<std::size_t> table;
    for (std::size_t i = 0; i < page; ++i) {
        if (word(i) != 0x8000 + int(page)) continue;
        const auto size = page - i;
        if (!(size % 2) && size >= 20 && size <= 80) { table = i; break; }
    }
    if (!table) return {};
    const auto read_name = [&](std::size_t& pos, std::string& name) {
        constexpr std::array expanded{" indirect", " zeropage", " absolute", " immediate", "Unofficial Instructions: "};
        while (pos < prg.size()) {
            const auto v = prg[pos++];
            if (v == 255) return true;
            if (v >= 0xf0 && v <= 0xf4) name += expanded[v - 0xf0];
            else if (v >= 32 && v <= 126) name += char(v);
            else return false;
        }
        return false;
    };
    std::vector<Entry> list;
    for (std::size_t i = *table; i < page; i += 2) {
        const int addr = word(i);
        if (addr < 0x8000 || std::size_t(addr - 0x8000) < page) return {};
        std::size_t offset = addr - 0x8000;
        std::string title;
        if (!read_name(offset, title) || title.empty()) return {};
        for (;;) {
            std::string name;
            if (!read_name(offset, name)) return {};
            if (name.empty()) break;
            if (offset + 4 > prg.size()) return {};
            const auto result = word(offset);
            if (result != 0x3ff && (result < 0x400 || result > 0x4ff)) return {};
            list.push_back({std::move(name), std::uint16_t(result)});
            offset += 4;
        }
    }
    return list;
}

std::string json_string(std::string_view value) {
    std::string result = "\"";
    for (const char c : value) {
        if (c == '"' || c == '\\') result += '\\';
        result += c;
    }
    return result + '"';
}

bool accuracy(Nes& nes, const Options& o, std::span<const std::uint8_t> rom) {
    const auto tests = catalog(rom);
    if (tests.empty()) { std::cerr << "Unrecognized AccuracyCoin test table\n"; return false; }

    for (unsigned i = 0; i < 60; ++i) nes.run_frame();
    nes.set_input(0, nespole::Start);
    for (unsigned i = 0; i < 2; ++i) nes.run_frame();
    nes.set_input(0, 0);
    bool started = nes.peek(0x35) != 0, completed = false;
    const auto total = std::count_if(tests.begin(), tests.end(), [](const Entry& e) { return e.address >= 0x400; });
    for (unsigned i = 0; i < 12000; ++i) {
        nes.run_frame();
        started = started || nes.peek(0x35) != 0;
        if (started && !nes.peek(0x35) && nes.peek(0x37) == total) {
            for (unsigned fill = 0; fill < 8; ++fill) nes.run_frame();
            completed = true;
            break;
        }
        if (!started && i == 120) break;
    }
    std::ofstream json;
    if (!o.json.empty()) {
        json.open(o.json);
        if (!json) { std::cerr << "Could not write JSON: " << utf8(o.json) << '\n'; return false; }
        json << "{\n  \"complete\": " << (completed ? "true" : "false") << ",\n  \"tests\": [\n";
    }
    unsigned passed = 0;
    for (std::size_t i = 0; i < tests.size(); ++i) {
        const auto& test = tests[i];
        const auto value = nes.peek(test.address);
        const auto status = test.address < 0x400 ? "DRAW" : value == 0xff ? "SKIPPED" :
                            (value & 3) == 1 ? "PASS" : (value & 3) == 2 ? "FAIL" : "NOT RUN";
        const auto code = value >> 2;
        passed += std::string_view(status) == "PASS";
        std::cout << std::left << std::setw(29) << test.name << ' ' << status;
        if ((std::string_view(status) == "PASS" || std::string_view(status) == "FAIL") && code)
            std::cout << " (" << code << ')';
        std::cout << '\n';
        if (json.is_open()) {
            json << "    {\"name\": " << json_string(test.name) << ", \"address\": " << test.address
                 << ", \"status\": " << json_string(status);
            if (std::string_view(status) == "FAIL" || (std::string_view(status) == "PASS" && code))
                json << ", \"code\": " << code;
            json << '}' << (i + 1 == tests.size() ? "\n" : ",\n");
        }
    }
    std::cout << passed << '/' << total << " passed\n";
    if (json.is_open()) {
        json << "  ],\n  \"passed\": " << passed << ", \"total\": " << total << "\n}\n";
        json.close();
        if (!json) { std::cerr << "Could not write JSON: " << utf8(o.json) << '\n'; return false; }
    }
    if (!completed) {
        const auto state = nes.debug_state();
        std::cout << (started ? "Timed out during AccuracyCoin" : "AccuracyCoin did not start")
                  << " after " << state.frames << " frames (PC=$" << std::hex << state.pc << std::dec << ")\n";
    }
    const auto rendered = draw(nes, o.png);
    return rendered && completed && passed == total && total > 0;
}

int execute_inspect(const Options& o, std::span<const std::uint8_t> rom) {
    const auto info = nespole::desktop::inspect_rom_image(rom, o.rom);
    std::cout << "File:     " << utf8(o.rom) << '\n'
              << "ROM ID:   " << nespole::rom_id(rom) << '\n'
              << "Format:   " << info.format << '\n'
              << "Summary:  " << info.summary << '\n';
    return 0;
}

int execute_extract_or_disasm(const Options& o, std::span<const std::uint8_t> rom) {
    const auto ext = lower_ascii(utf8(o.rom.extension()));
    const bool is_snes = ext == ".sfc" || ext == ".smc";
    std::unique_ptr<nespole::System> sys;
    if (is_snes) sys = std::make_unique<nespole::snes::Snes>();
    else sys = std::make_unique<Nes>(nespole::ConsoleModel::NES_NTSC);

    if (!is_snes && nespole::nes::is_fds_image(rom)) {
        fs::path bios_path = o.bios.empty() ? (nespole::config_dir() / "disksys.rom") : o.bios;
        std::ifstream bf(bios_path, std::ios::binary);
        if (!bf) { std::cerr << "Could not open FDS BIOS: " << utf8(bios_path) << '\n'; return 1; }
        std::vector<std::uint8_t> bios((std::istreambuf_iterator<char>(bf)), {});
        std::string berr;
        if (!sys->set_fds_bios(bios, berr)) { std::cerr << berr << '\n'; return 1; }
    }

    std::string error;
    if (!sys->load_rom(rom, error)) { std::cerr << error << '\n'; return 1; }
    for (unsigned i = 0; i < o.frames; ++i) sys->run_frame();

    if (o.command == "disasm") {
        std::cout << nespole::desktop::generate_disassembly_listing(*sys, o.start_addr, o.end_addr, o.pseudo_c);
        return 0;
    }

    std::error_code ec;
    fs::create_directories(o.out_dir, ec);
    if (ec) { std::cerr << "Could not create output directory: " << utf8(o.out_dir) << '\n'; return 1; }

    if (const auto prg = nespole::desktop::extract_prg_rom(rom, is_snes); !prg.empty()) {
        nespole::write_battery_file(o.out_dir / "prg_rom.bin", prg);
    }
    if (!is_snes) {
        if (const auto chr = nespole::desktop::extract_chr_rom(rom); !chr.empty()) {
            nespole::write_battery_file(o.out_dir / "chr_rom.bin", chr);
        }
        const auto pat = nespole::desktop::render_nes_pattern_tables(*sys, 0);
        write_png(o.out_dir / "pattern_tables.png", pat.width, pat.height, pat.rgba);
        const auto nt = nespole::desktop::render_nes_nametables(*sys);
        write_png(o.out_dir / "nametables.png", nt.width, nt.height, nt.rgba);
    } else {
        const auto tiles = nespole::desktop::render_snes_tiles(*sys, 0, 0);
        if (tiles.width > 0) write_png(o.out_dir / "bg1_tiles.png", tiles.width, tiles.height, tiles.rgba);
    }
    const auto pal = nespole::desktop::render_palette_swatches(*sys);
    write_png(o.out_dir / "palettes.png", pal.width, pal.height, pal.rgba);
    write_png(o.out_dir / "screen.png", sys->width(), sys->height(), sys->framebuffer());

    const auto disasm = nespole::desktop::generate_disassembly_listing(*sys, 0x8000, 0xffff, false);
    nespole::write_battery_file(o.out_dir / "disassembly.asm",
                                {reinterpret_cast<const std::uint8_t*>(disasm.data()), disasm.size()});
    std::cout << "Extracted ROM assets to " << utf8(o.out_dir) << '\n';
    return 0;
}

}

void nespole::cli::usage(std::ostream& out) {
    out << "Usage:\n"
#ifdef NESPOLE_BUILD_DESKTOP
           "  nespole [options] [cartridge.nes|disk.fds|disk.qd|cartridge.sfc|cartridge.smc]\n"
           "    Desktop launch options:\n"
           "      --fullscreen              Start gameplay in fullscreen\n"
           "      --paused                  Start emulation paused\n"
           "      --null-audio              Use silent null audio backend\n"
           "      --mute / --unmute         Override audio mute state\n"
           "      --volume <0-100>          Override audio volume percentage\n"
           "      --speed <25-400>          Override emulation speed percentage\n"
           "      --scale <1-6|auto>        Override viewport scale factor\n"
           "      --filter <mode>           Video filter (nearest|sharp-bilinear|bilinear|scanlines|crt|ntsc|scale2x|scale3x|eagle|hq2x)\n"
           "      --integer-scale | --no-integer-scale\n"
           "      --crop | --no-crop        Toggle 8-scanline overscan crop\n"
           "      --aspect | --no-aspect    Toggle 8:7 NTSC pixel aspect ratio\n"
           "      --model <auto|nes|famicom|pal|dendy> Select 8-bit hardware model\n"
           "      --bios <disksys.rom>      Specify FDS BIOS path\n"
           "      --disk-side <1A|eject>    Select initial FDS disk side\n"
           "      --dip <N>                 Set cartridge/VS DIP switch value\n"
           "      --patch <file.ips|bps|ups> Apply soft-patch on launch (repeatable)\n"
           "      --movie <file.fm2|bk2>    Start TAS movie playback in GUI\n"
           "      --state <file.nsp>        Load save state immediately after boot\n"
           "      --cheat <CODE>            Activate cheat code on launch (repeatable)\n"
           "      --library <folder>        Add ROM folder to gallery (repeatable)\n"
           "      --view <grid|list>        Initial gallery view mode\n"
           "      --debugger | --ppu-viewer | --memory-viewer | --cheats | --extractor\n"
           "      --settings <render|input|audio|emulation|directories|interface>\n\n"
#endif
           "  Headless CLI subcommands:\n"
           "  nespole run <rom> --frames N [--png out.png] [--input script] [--model auto|nes|famicom|pal|dendy] [--dip N] [--barcode digits] [--bios disksys.rom] [--disk-side 1A|eject] [--subcart option.prg] [--patch file ...] [--cheat CODE ...]\n"
           "  nespole run <rom> --movie movie.fm2|movie.bk2 [--frames N] [--png out.png] [--model auto|nes|famicom|pal|dendy] [--dip N] [--bios disksys.rom] [--disk-side 1A|eject] [--patch file ...] [--cheat CODE ...]\n"
           "  nespole accuracycoin <rom> [--json out.json] [--png accuracycoin.png] [--patch file ...]\n"
           "  nespole inspect <rom>\n"
           "  nespole disasm <rom> [--start HEX] [--end HEX] [--pseudo-c]\n"
           "  nespole extract <rom> [--out dir] [--frames N] [--bios disksys.rom]\n"
           "  nespole --help | --version\n";
}

bool nespole::cli::is_headless_command(std::span<const fs::path> args) {
    if (args.empty()) return false;
    const auto cmd = utf8(args.front());
    return cmd == "run" || cmd == "accuracycoin" || cmd == "inspect" || cmd == "disasm" || cmd == "extract";
}

int nespole::cli::run_headless(std::span<const fs::path> args) {
    const auto o = parse_headless_options(args);
    if (!o) {
        usage(std::cerr);
        return 2;
    }
    std::vector<std::uint8_t> rom;
    if (!load_rom_bytes(o->rom, rom)) return 1;

    if (o->command == "inspect") return execute_inspect(*o, rom);
    if (o->command == "extract" || o->command == "disasm") return execute_extract_or_disasm(*o, rom);

    const auto original_id = o->patches.empty() ? std::string{} : nespole::rom_id(rom);
    std::vector<std::uint8_t> original;
    for (std::size_t i = 0; i < o->patches.size(); ++i) {
        const auto& patch = o->patches[i];
        std::string error;
        auto patched = nespole::apply_patch_file(rom, patch, error);
        if (!patched) { std::cerr << utf8(patch) << ": " << error << '\n'; return 1; }
        if (i == 0) original = std::move(rom);
        rom = std::move(*patched);
    }
    const auto extension = lower_ascii(utf8(o->rom.extension()));
    if (o->command == "run" && (extension == ".sfc" || extension == ".smc")) {
        if (!o->subcart.empty()) { std::cerr << "Option ROM requires NES mapper 68 submapper 1\n"; return 1; }
        nespole::snes::Snes system;
        if (!o->movie.empty()) return run_movie(system, rom, *o) ? 0 : 1;
        std::string error;
        if (!system.load_rom(rom, error)) { std::cerr << error << '\n'; return 1; }
        return run_cartridge(system, *o, original_id, rom) ? 0 : 1;
    }
    nespole::ConsoleModel chosen_model = o->model;
    if (!o->explicit_model && o->command == "run") {
        if (!o->movie.empty()) {
            std::string movie_err;
            if (auto peek_movie = nespole::tas::load_movie_file(o->movie, movie_err); peek_movie && !peek_movie->is_snes())
                chosen_model = peek_movie->is_pal() ? nespole::ConsoleModel::NES_PAL : nespole::ConsoleModel::NES_NTSC;
        } else {
            chosen_model = nespole::nes::recommended_nes_model(rom, nespole::ConsoleModel::NES_NTSC);
        }
    }
    Nes nes(chosen_model);
    nes.set_quirks(o->quirks);
    nes.controllers().set_port_type(0, o->port1);
    if (o->port1 != nespole::nes::ControllerType::FourScore)
        nes.controllers().set_port_type(1, o->port2);
    nes.controllers().set_famicom_mic(o->famicom_mic);
    fs::path bios_path = o->bios;
    if (bios_path.empty() && nespole::nes::is_fds_image(rom)) {
        const auto fallback = nespole::config_dir() / "disksys.rom";
        std::error_code ec;
        if (fs::is_regular_file(fallback, ec)) bios_path = fallback;
    }
    if (!bios_path.empty()) {
        std::ifstream bios_file(bios_path, std::ios::binary);
        if (!bios_file) { std::cerr << "Could not open FDS BIOS: " << utf8(bios_path) << '\n'; return 1; }
        std::vector<std::uint8_t> bios((std::istreambuf_iterator<char>(bios_file)), {});
        std::string bios_error;
        if (!nes.set_fds_bios(bios, bios_error)) { std::cerr << bios_error << '\n'; return 1; }
    }
    if (!o->movie.empty()) return run_movie(nes, rom, *o, original) ? 0 : 1;
    std::string error;
    if (!nes.load_patched_rom(rom, original, error)) { std::cerr << error << '\n'; return 1; }
    if (!o->subcart.empty()) {
        using namespace nespole::nes;
        auto* slot = dynamic_cast<Sunsoft4SubCartridge*>(nes.peripheral(PeripheralKind::SubCartridge));
        if (!slot) { std::cerr << "Option ROM requires NES mapper 68 submapper 1\n"; return 1; }
        std::error_code ec;
        if (!fs::is_regular_file(o->subcart, ec)) {
            std::cerr << "Could not open option ROM: " << utf8(o->subcart) << '\n';
            return 1;
        }
        std::ifstream option(o->subcart, std::ios::binary);
        if (!option) { std::cerr << "Could not open option ROM: " << utf8(o->subcart) << '\n'; return 1; }
        const std::vector<std::uint8_t> prg((std::istreambuf_iterator<char>(option)), {});
        if (!slot->insert(prg)) {
            std::cerr << "Expected a raw 16, 32, 64 or 128 KiB option PRG ROM\n";
            return 1;
        }
    }
    return (o->command == "run" ? run_cartridge(nes, *o, original_id, rom) : accuracy(nes, *o, rom)) ? 0 : 1;
}

std::optional<nespole::desktop::DesktopLaunchRequest> nespole::cli::parse_desktop_args(
    std::span<const fs::path> args, std::ostream& err) {
    nespole::desktop::DesktopLaunchRequest req;
    for (std::size_t i = 0; i < args.size(); ++i) {
        const auto token = utf8(args[i]);
        auto need_next = [&](const char* name) -> const fs::path* {
            if (i + 1 >= args.size()) {
                err << "Missing value for " << name << '\n';
                return nullptr;
            }
            return &args[++i];
        };

        if (token == "--null-audio") req.null_audio = true;
        else if (token == "--fullscreen" || token == "-f") req.fullscreen = true;
        else if (token == "--paused") req.start_paused = true;
        else if (token == "--mute") req.mute = true;
        else if (token == "--unmute") req.mute = false;
        else if (token == "--integer-scale") req.integer_scale = true;
        else if (token == "--no-integer-scale") req.integer_scale = false;
        else if (token == "--crop") req.crop_overscan = true;
        else if (token == "--no-crop") req.crop_overscan = false;
        else if (token == "--aspect") req.aspect_ratio = true;
        else if (token == "--no-aspect") req.aspect_ratio = false;
        else if (token == "--debugger") req.open_debugger = true;
        else if (token == "--ppu-viewer") req.open_ppu_viewer = true;
        else if (token == "--memory-viewer") req.open_memory_viewer = true;
        else if (token == "--cheats") req.open_cheats = true;
        else if (token == "--extractor") req.open_extractor = true;
        else if (token == "--library") {
            const auto* val = need_next("--library");
            if (!val) return std::nullopt;
            req.extra_library_folders.push_back(*val);
        } else if (token == "--patch") {
            const auto* val = need_next("--patch");
            if (!val) return std::nullopt;
            req.patches.push_back(*val);
        } else if (token == "--movie") {
            const auto* val = need_next("--movie");
            if (!val) return std::nullopt;
            req.movie = *val;
        } else if (token == "--state") {
            const auto* val = need_next("--state");
            if (!val) return std::nullopt;
            req.state_file = *val;
        } else if (token == "--bios") {
            const auto* val = need_next("--bios");
            if (!val) return std::nullopt;
            req.bios = *val;
        } else if (token == "--cheat") {
            const auto* val = need_next("--cheat");
            if (!val) return std::nullopt;
            req.cheats.push_back(utf8(*val));
        } else if (token == "--settings") {
            const auto* val = need_next("--settings");
            if (!val) return std::nullopt;
            req.open_settings_category = lower_ascii(utf8(*val));
        } else if (token == "--view") {
            const auto* val = need_next("--view");
            if (!val) return std::nullopt;
            const auto v = lower_ascii(utf8(*val));
            if (v == "grid" || v == "cards") req.gallery_mode = nespole::desktop::GalleryViewMode::GridCards;
            else if (v == "list") req.gallery_mode = nespole::desktop::GalleryViewMode::ListView;
            else { err << "Invalid --view mode: " << v << '\n'; return std::nullopt; }
        } else if (token == "--filter") {
            const auto* val = need_next("--filter");
            if (!val) return std::nullopt;
            const auto v = lower_ascii(utf8(*val));
            if (const auto vf = nespole::desktop::parse_video_filter(v)) {
                req.video_filter = static_cast<int>(*vf);
                req.smooth_filter = (*vf == nespole::desktop::VideoFilter::Bilinear);
            } else {
                err << "Invalid --filter mode: " << v << '\n';
                return std::nullopt;
            }
        } else if (token == "--model") {
            const auto* val = need_next("--model");
            if (!val) return std::nullopt;
            const auto v = lower_ascii(utf8(*val));
            if (v == "auto") req.nes_model = 0;
            else if (v == "nes" || v == "ntsc") { req.famicom = false; req.nes_model = 1; }
            else if (v == "famicom" || v == "fc") { req.famicom = true; req.nes_model = 2; }
            else if (v == "pal") req.nes_model = 3;
            else if (v == "dendy") req.nes_model = 4;
            else { err << "Invalid --model: " << v << '\n'; return std::nullopt; }
        } else if (token == "--volume") {
            const auto* val = need_next("--volume");
            if (!val) return std::nullopt;
            unsigned pct{};
            if (!number(utf8(*val), pct) || pct > 100) { err << "Expected --volume 0..100\n"; return std::nullopt; }
            req.volume = pct / 100.0;
        } else if (token == "--speed") {
            const auto* val = need_next("--speed");
            if (!val) return std::nullopt;
            unsigned pct{};
            if (!number(utf8(*val), pct) || pct < 25 || pct > 400) {
                err << "Expected --speed 25..400\n";
                return std::nullopt;
            }
            req.speed = static_cast<int>(pct);
        } else if (token == "--scale") {
            const auto* val = need_next("--scale");
            if (!val) return std::nullopt;
            const auto s = lower_ascii(utf8(*val));
            if (s == "auto" || s == "0") req.scale = 0;
            else {
                unsigned sc{};
                if (!number(s, sc) || sc < 1 || sc > 6) {
                    err << "Expected --scale auto or 1..6\n";
                    return std::nullopt;
                }
                req.scale = static_cast<int>(sc);
            }
        } else if (token == "--dip") {
            const auto* val = need_next("--dip");
            if (!val) return std::nullopt;
            unsigned d{};
            if (!number(utf8(*val), d)) { err << "Invalid --dip value\n"; return std::nullopt; }
            req.dip = d;
        } else if (token == "--disk-side") {
            const auto* val = need_next("--disk-side");
            if (!val) return std::nullopt;
            const auto s = utf8(*val);
            const auto ls = lower_ascii(s);
            if (ls == "eject" || ls == "ejected") req.disk_side = std::optional<unsigned>{};
            else if (const auto side = nespole::nes::parse_fds_side_label(s)) req.disk_side = side;
            else { err << "Invalid --disk-side value: " << s << '\n'; return std::nullopt; }
        } else if (!token.starts_with('-') && req.rom.empty()) {
            req.rom = args[i];
        } else {
            err << "Unrecognized argument: " << token << '\n';
            return std::nullopt;
        }
    }
    return req;
}
