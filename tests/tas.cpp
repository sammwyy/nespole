#include "files/battery_file.hpp"
#include "files/tas_file.hpp"
#include "nes/nes.hpp"
#include "snes/snes.hpp"

#include <miniz.h>

#include <algorithm>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <iterator>
#include <utility>

namespace {
using namespace nespole;
namespace fs = std::filesystem;

void require(bool ok, std::string_view reason) {
    if (!ok) { std::cerr << reason << '\n'; std::exit(1); }
}

void write(const fs::path& path, std::string_view bytes) {
    std::ofstream out(path, std::ios::binary);
    out.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    out.close();
    require(bool(out), "Write test fixture");
}

void bk2(const fs::path& path, std::string_view header, std::string_view log, bool anchored = false) {
    mz_zip_archive zip{};
    require(mz_zip_writer_init_heap(&zip, 0, 0), "Initialize BK2 fixture");
    const auto add = [&](const char* name, std::string_view text) {
        require(mz_zip_writer_add_mem(&zip, name, text.data(), text.size(), MZ_BEST_SPEED), "Write BK2 member");
    };
    add("Header.txt", header);
    add("Input Log.txt", log);
    if (anchored) add("Core.bin", "Unsupported emulator state");
    void* bytes{};
    size_t size{};
    require(mz_zip_writer_finalize_heap_archive(&zip, &bytes, &size), "Finalize BK2 fixture");
    require(mz_zip_writer_end(&zip), "Close test archive");
    write(path, {static_cast<const char*>(bytes), size});
    mz_free(bytes);
}

// Poll both controllers continuously and store the bits in wire order in low RAM.
std::vector<std::uint8_t> cartridge(bool snes) {
    const unsigned base = snes ? 0 : 16;
    std::vector<std::uint8_t> rom(base + 32768);
    const std::uint8_t poll_low[]{
        0xa9,0x01,0x8d,0x16,0x40,0xa9,0x00,0x8d,0x16,0x40, // strobe
        0x85,0x14,0x85,0x15,0x85,0x16,0x85,0x17,0xa2,0x08, // clear and read first 8 bits
        0xad,0x16,0x40,0x4a,0x66,0x14,
        0xad,0x17,0x40,0x4a,0x66,0x15,0xca,0xd0,0xf1
    };
    const std::uint8_t poll_high[]{
        0xa2,0x04, // SNES has 4 more bits on each port
        0xad,0x16,0x40,0x4a,0x66,0x16,
        0xad,0x17,0x40,0x4a,0x66,0x17,0xca,0xd0,0xf1
    };
    const std::uint8_t publish_low[]{0xa5,0x14,0x85,0x10,0xa5,0x15,0x85,0x11};
    const std::uint8_t publish_high[]{0xa5,0x16,0x85,0x12,0xa5,0x17,0x85,0x13};
    const std::uint8_t loop[]{0x4c,0x00,0x80};
    auto out = std::copy(std::begin(poll_low), std::end(poll_low), rom.begin() + base);
    if (snes) out = std::copy(std::begin(poll_high), std::end(poll_high), out);
    out = std::copy(std::begin(publish_low), std::end(publish_low), out);
    if (snes) out = std::copy(std::begin(publish_high), std::end(publish_high), out);
    std::copy(std::begin(loop), std::end(loop), out);
    if (snes) {
        auto* h = rom.data() + 0x7fc0;
        std::fill_n(h, 21, 'A');
        h[21] = 0x20; h[22] = 2; h[23] = 5; h[24] = 1;
        h[28] = h[29] = 255;
    } else {
        rom[0] = 'N'; rom[1] = 'E'; rom[2] = 'S'; rom[3] = 0x1a; rom[4] = 2;
    }
    rom[base + 0x7ffd] = 0x80;
    return rom;
}

void write_rom(const fs::path& path, std::span<const std::uint8_t> rom) {
    write(path, {reinterpret_cast<const char*>(rom.data()), rom.size()});
}

void verify_battery_migration(const fs::path& dir) {
    auto rom = cartridge(false);
    rom[6] = 2;
    rom[7] = 8;
    rom[10] = 0x10;
    rom[11] = 0x10;
    nes::Nes system;
    std::string error;
    require(system.load_rom(rom, error), "Load NES battery migration fixture");
    auto raw = system.save_battery_file();
    raw.resize(system.battery_ram().size());
    const auto path = dir / "migration.nes.sav";
    const auto backup = dir / "migration.nes.sav.raw.bak";
    write_rom(path, raw);
    write(backup, "partial backup from an earlier attempt");
    const auto read = [](const fs::path& file) {
        std::ifstream in(file, std::ios::binary);
        return std::vector<std::uint8_t>{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
    };
    const auto existing_backup = read(backup);
    BatteryFile battery(path);
    require(battery.load(system) && system.debug_write(MemorySpace::Cpu, 0x6000, 0x5a),
            "Load an NSV1 file truncated to raw SRAM size and modify live memory");
    require(battery.save(system) && read(path) == system.save_battery_file() && read(backup) == existing_backup,
            "An existing different or partial backup is kept without blocking battery writes");
    fs::remove(backup);
    const auto backup_temp = dir / "migration.nes.sav.raw.bak.tmp";
    fs::create_directory(backup_temp);
    write_rom(path, raw);
    require(battery.load(system) && system.debug_write(MemorySpace::Cpu, 0x6000, 0x6b) &&
            battery.save(system) && read(path) == system.save_battery_file() && !fs::exists(backup),
            "A failed backup write leaves no partial backup and does not block saving progress");
    fs::remove(backup_temp);
    write_rom(path, raw);
    require(battery.load(system), "Reload raw data after a failed backup attempt");
    require(battery.save(system) && read(backup) == raw && read(path) == system.save_battery_file(),
            "Migration preserves the exact original bytes, then saves updated memory");
    require(battery.save(system) && read(backup) == raw, "Subsequent writes leave the backup unchanged");

    rom = cartridge(false);
    rom[6] = 0x52;
    require(system.load_rom(rom, error), "Load legacy iNES MMC5 battery migration fixture");
    for (const auto size : {0x2000u, 0x4000u, 0x8000u, 0x10000u}) {
        const auto filename = "mmc5-" + std::to_string(size) + ".sav";
        const auto mmc5_path = dir / filename;
        const auto mmc5_backup = dir / (filename + ".raw.bak");
        const std::vector<std::uint8_t> mmc5_raw(size, 0x5a);
        write_rom(mmc5_path, mmc5_raw);
        BatteryFile mmc5(mmc5_path);
        require(mmc5.load(system) && system.peek(0x6000) == 0x5a, "Load legacy MMC5 raw SRAM");
        require(mmc5.save(system) && read(mmc5_backup) == mmc5_raw && read(mmc5_path) == system.save_battery_file(),
                "Back up raw MMC5 SRAM byte-for-byte before replacing it with a structured save");
    }

    for (const auto mapper : {80u, 82u}) {
        rom[6] = ((mapper & 0x0f) << 4) | 2;
        rom[7] = mapper & 0xf0;
        require(system.load_rom(rom, error), "Load Taito battery migration fixture");
        const std::size_t prg_size = mapper == 80 ? 0x80 : 0x1400;
        const std::size_t legacy_size = mapper == 80 ? 0x100 : 0x2000;
        std::vector<std::uint8_t> taito_raw(legacy_size, 0xff);
        std::fill_n(taito_raw.begin(), prg_size, 0x5a);
        taito_raw[prg_size - 1] = 0x6b;
        const auto taito_path = dir / ("taito-" + std::to_string(mapper) + ".sav");
        auto taito_backup = taito_path;
        taito_backup += ".raw.bak";
        BatteryFile taito(taito_path);
        write_rom(taito_path, std::span(taito_raw).first(legacy_size - 1));
        require(!taito.load(system), "Reject a Taito raw file of an unknown size");
        write_rom(taito_path, taito_raw);
        require(taito.load(system) && system.battery_ram().size() == prg_size &&
                std::ranges::equal(system.battery_ram(), std::span(taito_raw).first(prg_size)),
                "Import only the physical Taito SRAM from a legacy raw save");
        require(taito.save(system) && read(taito_backup) == taito_raw &&
                read(taito_path) == system.save_battery_file() && taito.load(system),
                "Back up the complete Taito raw save and reload the structured replacement");
    }
}

std::optional<tas::Playback> start(System& system, const fs::path& path,
                                   std::span<const std::uint8_t> rom) {
    std::string error;
    auto movie = tas::load_movie_file(path, error);
    require(movie.has_value(), error);
    auto player = tas::Playback::start(system, std::move(*movie), rom, error);
    require(player.has_value(), error);
    return player;
}

constexpr std::string_view fm2_header = "version 3\r\nromFilename TAS Test\r\nport0 1\r\nport1 1\r\nport2 0\r\n";
constexpr std::string_view bk2_header = "MovieVersion BizHawk v2.0.0\r\nPlatform SNES\r\nGameName TAS Test\r\n";
constexpr std::string_view bk2_log =
    "\xef\xbb\xbf[Input]\r\n"
    "LogKey:#Reset|Power|#P1 Up|P1 Down|P1 Left|P1 Right|P1 Select|P1 Start|P1 Y|P1 B|P1 X|P1 A|P1 L|P1 R|"
    "#P2 Up|P2 Down|P2 Left|P2 Right|P2 Select|P2 Start|P2 Y|P2 B|P2 X|P2 A|P2 L|P2 R|\r\n"
    "|..|U......B.A..|...R.......R|\r\n"
    "|.P|......Y...L.|....s....A..|\r\n"
    "|R.|............|............|\r\n"
    "[/Input]\r\n";

void verify_nes(const fs::path& dir) {
    const auto rom = cartridge(false);
    write_rom(dir / "pad.nes", rom);
    write(dir / "pad.fm2", std::string(fm2_header) + "|0|R......A|.....S..||\r\n|2|......B.|....T...||\r\n|1|........|........||");
    nes::Nes nes;
    auto player = start(nes, dir / "pad.fm2", rom);
    require(player->movie().game_name() == "TAS Test" && player->movie().frame_count() == 3, "Read FM2 metadata");
    require(player->run_frame() && player->position() == 1, "Play first FM2 input");
    require(nes.peek(0x10) == (Right | A) && nes.peek(0x11) == Select, "NES ROM sees both movie ports");
    const auto interrupted = [](const DebugState& s) { return s.cycles < 100; };
    require(!player->run_frame(interrupted) && player->position() == 1 &&
            nes.debug_state().cycles >= 100 && nes.debug_state().cycles < 110,
            "Break mid-FM2 frame after power");
    require(nes.debug_write(MemorySpace::Wram, 0x30, 0x42), "Write reset sentinel");
    require(player->run_frame() && nes.peek(0x10) == B && nes.peek(0x11) == Start && nes.peek(0x30) == 0x42,
            "Resume the same FM2 frame without reapplying power");
    require(player->run_frame() && player->finished() && !player->run_frame() &&
            nes.peek(0x10) == 0 && nes.peek(0x11) == 0 && nes.peek(0x30) == 0x42,
            "FM2 soft reset, release buttons and stop at EOF");
    std::cout << "NES FM2: both ports, reset, breakpoint resume and EOF verified in ROM\n";

    auto binary = std::string(fm2_header) + "RAMInitOption 2\r\nbinary 1\r\nlength 1\r\n|";
    binary.append("\0\x81\x04", 3);
    std::string error;
    const auto parsed = tas::Movie::parse(tas::MovieFormat::FM2, binary, error);
    require(parsed && parsed->frame_count() == 1 && parsed->game_name() == "TAS Test",
            "Parse binary FM2 directly from memory");
    write(dir / "pad-binary.fm2", binary);
    player = start(nes, dir / "pad-binary.fm2", rom);
    require(nes.peek(4) == 0, "FM2 Fill $00 starts with zeroed RAM");
    require(player->run_frame() && player->finished() && nes.peek(0x10) == (Right | A) && nes.peek(0x11) == Select,
            "Binary FM2 uses the same button masks");
    nes.run_frame();
    require(nes.peek(0x10) == 0 && nes.peek(0x11) == 0, "Movie releases pressed buttons after the final frame");
}

void verify_snes(const fs::path& dir) {
    const auto rom = cartridge(true);
    write_rom(dir / "pad.sfc", rom);
    bk2(dir / "pad.bk2", bk2_header, bk2_log);
    snes::Snes snes;
    auto player = start(snes, dir / "pad.bk2", rom);
    require(player->movie().is_snes() && player->movie().frame_count() == 3, "Read BK2 metadata");
    require(player->run_frame() && snes.peek(0x10) == 0x11 && snes.peek(0x11) == 0x80 &&
            snes.peek(0x12) == 0x10 && snes.peek(0x13) == 0x80, "SNES ROM sees BK2 directions and face/shoulder buttons");
    require(player->run_frame() && snes.peek(0x10) == 0x02 && snes.peek(0x11) == 0x04 &&
            snes.peek(0x12) == 0x40 && snes.peek(0x13) == 0x10, "BK2 power frame does not skip recorded input");
    require(player->run_frame() && player->finished() && !player->run_frame() && snes.peek(0x10) == 0 &&
            snes.peek(0x11) == 0 && snes.peek(0x12) == 0 && snes.peek(0x13) == 0, "BK2 reset and EOF");
    require(!snes.battery_ram().empty(), "Test cartridge has battery RAM for CLI checks");
    std::cout << "SNES BK2: both ports, face/shoulder buttons, power/reset and EOF verified in ROM\n";
}

void verify_rejections(const fs::path& dir) {
    std::string error;
    const auto reject = [&](const fs::path& file, std::string_view expected) {
        const auto movie = tas::load_movie_file(file, error);
        require(!movie && error.find(expected) != std::string::npos, error);
    };
    const auto fm2 = dir / "bad.fm2";
    write(fm2, std::string(fm2_header) + "savestate base64:AAAA\n|0|........|........||\n");
    reject(fm2, "savestate");
    write(fm2, std::string(fm2_header) + "palFlag 2\n|0|........|........||\n");
    reject(fm2, "palFlag");

    // Verify FM2 palFlag=1 works on PAL NES and rejects NTSC NES
    const auto pal_fm2 = dir / "pal.fm2";
    write(pal_fm2, std::string(fm2_header) + "palFlag 1\n|0|R......A|..S.....||\n");
    auto pal_movie = tas::load_movie_file(pal_fm2, error);
    require(pal_movie && pal_movie->is_pal(), "Parse FM2 palFlag 1");
    nes::Nes ntsc_nes(ConsoleModel::NES_NTSC);
    require(!tas::Playback::start(ntsc_nes, *pal_movie, cartridge(false), error) &&
            error.find("palFlag") != std::string::npos, "Reject PAL FM2 on NTSC NES");
    nes::Nes pal_nes(ConsoleModel::NES_PAL);
    auto pal_player = tas::Playback::start(pal_nes, std::move(*pal_movie), cartridge(false), error);
    require(pal_player && pal_player->run_frame() && pal_nes.peek(0x10) == (Right | A),
            "Play PAL FM2 on PAL NES");
    write(fm2, std::string(fm2_header) + "RAMInitOption 1\n|0|........|........||\n");
    reject(fm2, "RAMInitOption");
    write(fm2, std::string(fm2_header) + "binary 1\n|0");
    reject(fm2, "binary input length");
    write(fm2, std::string(fm2_header) + "|4|........|........||\n");
    reject(fm2, "command");
    write(fm2, std::string(fm2_header) + "|0|.......|........||\n");
    reject(fm2, "frame 1");
    const auto bk = dir / "bad.bk2";
    write(bk, "Not a ZIP");
    reject(bk, "ZIP");
    bk2(bk, bk2_header, bk2_log, true);
    reject(bk, "savestate");
    bk2(bk, "Platform NES\n", bk2_log);
    reject(bk, "Only SNES");
    bk2(bk, bk2_header, "LogKey:#P3 A|\n|A|\n");
    reject(bk, "controller layout");
    bk2(bk, bk2_header, "LogKey:#Unknown\tButton|\n|A|\n");
    reject(bk, "controller layout");
    require(error.find('\t') == error.npos, "BK2 diagnostics do not echo controller names");
    bk2(bk, bk2_header, std::string(bk2_log.substr(0, bk2_log.find("|..|"))) + "|A|\n");
    reject(bk, "frame 1");
    auto movie = tas::load_movie_file(dir / "pad.fm2", error);
    snes::Snes snes;
    require(movie && !tas::Playback::start(snes, std::move(*movie), {}, error) &&
            error.find("console") != std::string::npos, "Reject a cross-console movie");
    std::cout << "Invalid, anchored, unsupported and wrong-console movies rejected\n";
}
}

int main(int argc, char** argv) {
    require(argc == 2, "Pass a fixture output directory");
    const fs::path dir(argv[1]);
    fs::create_directories(dir);
    verify_nes(dir);
    verify_snes(dir);
    verify_rejections(dir);
    verify_battery_migration(dir);
}
