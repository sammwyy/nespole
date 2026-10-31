#include "files/battery_file.hpp"
#include "nes/expansion_audio.hpp"
#include "nes/fds_board.hpp"
#include "nes/fds_disk.hpp"
#include "nes/nes.hpp"

#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <span>
#include <string>
#include <vector>

namespace {

using namespace nespole;
using namespace nespole::nes;

int fail(const std::string& message) {
    std::cerr << "FAIL: " << message << '\n';
    return 1;
}

int require(bool condition, const std::string& message) {
    return condition ? 0 : fail(message);
}

std::vector<std::uint8_t> make_bios() {
    std::vector<std::uint8_t> bios(fds_bios_size, 0xEA);
    // Minimal 6502 loop at $E000:
    //   LDA #$42
    //   STA $6000
    //   LDA #$A5
    //   STA $DFFF
    //   JMP $E00A
    const std::uint8_t code[]{
        0xA9, 0x42,       // LDA #$42
        0x8D, 0x00, 0x60, // STA $6000
        0xA9, 0xA5,       // LDA #$A5
        0x8D, 0xFF, 0xDF, // STA $DFFF
        0x4C, 0x0A, 0xE0, // JMP $E00A
    };
    std::memcpy(bios.data(), code, sizeof(code));
    // NMI / RESET / IRQ vectors at $FFFA-$FFFF -> $E000
    bios[0x1FFA] = 0x00;
    bios[0x1FFB] = 0xE0;
    bios[0x1FFC] = 0x00;
    bios[0x1FFD] = 0xE0;
    bios[0x1FFE] = 0x00;
    bios[0x1FFF] = 0xE0;
    return bios;
}

std::vector<std::uint8_t> make_fds_side(unsigned side_index) {
    std::vector<std::uint8_t> side(fds_side_size, 0);
    // Block 1: disk info block (56 bytes)
    side[0] = 0x01;
    static constexpr char magic[] = "*NINTENDO-HVC*";
    std::memcpy(side.data() + 1, magic, 14);
    side[15] = 0x01;                                // manufacturer
    side[16] = 'T';
    side[17] = 'S';
    side[18] = 'T';
    side[21] = static_cast<std::uint8_t>(side_index); // side number
    side[22] = static_cast<std::uint8_t>(side_index / 2);

    // Block 2: file amount block (2 bytes: type 0x02, count 1)
    side[56] = 0x02;
    side[57] = 0x01;

    // Block 3: file header block (16 bytes)
    side[58] = 0x03;
    side[59] = 0x00; // file number
    side[60] = 0x01; // file id
    std::memcpy(side.data() + 61, "TESTFILE", 8);
    side[69] = 0x00; // load address lo
    side[70] = 0x60; // load address hi
    side[71] = 0x10; // file size lo (16 bytes)
    side[72] = 0x00; // file size hi
    side[73] = 0x00; // PRG

    // Block 4: file data block (1 + 16 bytes)
    side[74] = 0x04;
    for (std::size_t i = 0; i < 16; ++i) {
        side[75 + i] = static_cast<std::uint8_t>(0x10 * (side_index + 1) + i);
    }
    return side;
}

std::vector<std::uint8_t> make_fds_headered(unsigned sides) {
    std::vector<std::uint8_t> out(fds_header_size + sides * fds_side_size, 0);
    out[0] = 'F';
    out[1] = 'D';
    out[2] = 'S';
    out[3] = 0x1A;
    out[4] = static_cast<std::uint8_t>(sides);
    for (unsigned s = 0; s < sides; ++s) {
        const auto side = make_fds_side(s);
        std::memcpy(out.data() + fds_header_size + s * fds_side_size, side.data(), fds_side_size);
    }
    return out;
}

std::vector<std::uint8_t> make_fds_headerless(unsigned sides) {
    std::vector<std::uint8_t> out(sides * fds_side_size, 0);
    for (unsigned s = 0; s < sides; ++s) {
        const auto side = make_fds_side(s);
        std::memcpy(out.data() + s * fds_side_size, side.data(), fds_side_size);
    }
    return out;
}

std::vector<std::uint8_t> make_qd_image(unsigned sides) {
    std::vector<std::uint8_t> out(sides * qd_side_size, 0);
    for (unsigned s = 0; s < sides; ++s) {
        const auto fds = make_fds_side(s);
        auto* dst = out.data() + s * qd_side_size;
        std::size_t pos = 0;
        // Block 1 (56 bytes + 2 CRC bytes)
        std::memcpy(dst + pos, fds.data() + 0, 56);
        pos += 56;
        dst[pos++] = 0x12;
        dst[pos++] = 0x34;
        // Block 2 (2 bytes + 2 CRC bytes)
        std::memcpy(dst + pos, fds.data() + 56, 2);
        pos += 2;
        dst[pos++] = 0x56;
        dst[pos++] = 0x78;
        // Block 3 (16 bytes + 2 CRC bytes)
        std::memcpy(dst + pos, fds.data() + 58, 16);
        pos += 16;
        dst[pos++] = 0x9A;
        dst[pos++] = 0xBC;
        // Block 4 (1 + 16 bytes + 2 CRC bytes)
        std::memcpy(dst + pos, fds.data() + 74, 17);
        pos += 17;
        dst[pos++] = 0xDE;
        dst[pos++] = 0xF0;
    }
    return out;
}

bool write_file(const std::filesystem::path& path, std::span<const std::uint8_t> bytes) {
    std::ofstream out(path, std::ios::binary);
    return out && out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
}

int test_parsing() {
    int result = 0;
    std::string error;

    // Headered .fds
    const auto headered = make_fds_headered(2);
    result |= require(is_fds_image(headered), "headered .fds is detected");
    const auto parsed_headered = FdsDisk::load(headered, error);
    result |= require(parsed_headered.has_value(), "headered .fds loads: " + error);
    if (parsed_headered) {
        result |= require(parsed_headered->format() == FdsImageFormat::FdsHeadered, "format is FdsHeadered");
        result |= require(parsed_headered->side_count() == 2, "headered .fds has 2 sides");
        result |= require(parsed_headered->inserted_side() == std::optional<unsigned>(0), "initial side is 0");
        result |= require(parsed_headered->side_data(1)[75] == 0x20, "side 1 payload matches");
    }

    // Headerless .fds
    const auto headerless = make_fds_headerless(2);
    result |= require(is_fds_image(headerless), "headerless .fds is detected");
    const auto parsed_headerless = FdsDisk::load(headerless, error);
    result |= require(parsed_headerless.has_value(), "headerless .fds loads: " + error);
    if (parsed_headerless && parsed_headered) {
        result |= require(parsed_headerless->format() == FdsImageFormat::FdsHeaderless, "format is FdsHeaderless");
        result |= require(parsed_headerless->side_count() == 2, "headerless .fds has 2 sides");
        result |= require(parsed_headerless->base_identity() == parsed_headered->base_identity(),
                          "headered and headerless images with identical sides share base identity");
    }

    // Quick Disk .qd
    const auto qd = make_qd_image(2);
    result |= require(is_fds_image(qd), "Quick Disk .qd is detected");
    const auto parsed_qd = FdsDisk::load(qd, error);
    result |= require(parsed_qd.has_value(), "Quick Disk .qd loads: " + error);
    if (parsed_qd && parsed_headered) {
        result |= require(parsed_qd->format() == FdsImageFormat::QuickDisk, "format is QuickDisk");
        result |= require(parsed_qd->side_count() == 2, "Quick Disk has 2 sides");
        result |= require(parsed_qd->side_data(0).size() == fds_side_size, "Quick Disk normalizes to 65500-byte sides");
        result |= require(parsed_qd->side_data(0)[75] == 0x10 && parsed_qd->side_data(1)[75] == 0x20,
                          "Quick Disk strips block CRCs cleanly");
        result |= require(parsed_qd->base_identity() == parsed_headered->base_identity(),
                          "Quick Disk normalizes to same canonical side bytes as .fds");
    }

    // Invalid images
    auto bad_truncated = headered;
    bad_truncated.pop_back();
    result |= require(!FdsDisk::load(bad_truncated, error).has_value(), "truncated headered .fds is rejected");

    auto bad_zero_sides = make_fds_headered(1);
    bad_zero_sides[4] = 0;
    result |= require(!FdsDisk::load(bad_zero_sides, error).has_value(), "0-side headered .fds is rejected");

    auto bad_magic = headerless;
    bad_magic[1] = 'X';
    result |= require(!is_fds_image(bad_magic), "corrupt headerless magic is not detected as FDS");
    result |= require(!FdsDisk::load(bad_magic, error).has_value(), "corrupt headerless .fds is rejected");

    std::vector<std::uint8_t> ines{'N', 'E', 'S', 0x1A, 1, 1, 0, 0};
    ines.resize(16 + 16384 + 8192, 0);
    result |= require(!is_fds_image(ines), "iNES ROM is not detected as FDS");

    return result;
}

int test_bios_validation() {
    int result = 0;
    std::string error;

    const auto bios = make_bios();
    result |= require(validate_fds_bios(bios, error), "valid 8 KiB BIOS passes: " + error);

    std::vector<std::uint8_t> empty;
    result |= require(!validate_fds_bios(empty, error), "empty BIOS is rejected");

    std::vector<std::uint8_t> short_bios(4096, 0xEA);
    result |= require(!validate_fds_bios(short_bios, error), "4 KiB BIOS is rejected");

    std::vector<std::uint8_t> long_bios(16384, 0xEA);
    result |= require(!validate_fds_bios(long_bios, error), "16 KiB BIOS is rejected");

    std::vector<std::uint8_t> all_zero(fds_bios_size, 0);
    result |= require(!validate_fds_bios(all_zero, error), "all-zero BIOS is rejected");

    auto bad_reset = bios;
    bad_reset[0x1FFC] = 0x00;
    bad_reset[0x1FFD] = 0x80; // < $E000
    result |= require(!validate_fds_bios(bad_reset, error), "BIOS with reset vector below $E000 is rejected");

    auto ines_bios = bios;
    ines_bios[0] = 'N';
    ines_bios[1] = 'E';
    ines_bios[2] = 'S';
    ines_bios[3] = 0x1A;
    result |= require(!validate_fds_bios(ines_bios, error), "iNES-headered BIOS is rejected");

    return result;
}

int test_labels_and_drive_controls() {
    int result = 0;
    std::string error;

    result |= require(fds_side_label(0) == "Disk 1 Side A", "side 0 label");
    result |= require(fds_side_label(1) == "Disk 1 Side B", "side 1 label");
    result |= require(fds_side_label(2) == "Disk 2 Side A", "side 2 label");
    result |= require(parse_fds_side_label("1") == std::optional<unsigned>(0), "parse numeric 1 -> side 0");
    result |= require(parse_fds_side_label("2") == std::optional<unsigned>(1), "parse numeric 2 -> side 1");
    result |= require(!parse_fds_side_label("0").has_value(), "reject numeric 0");
    result |= require(parse_fds_side_label("1A") == std::optional<unsigned>(0), "parse 1A");
    result |= require(parse_fds_side_label("1b") == std::optional<unsigned>(1), "parse 1b");
    result |= require(parse_fds_side_label("2A") == std::optional<unsigned>(2), "parse 2A");
    result |= require(parse_fds_side_label("Disk 2 Side B") == std::optional<unsigned>(3), "parse Disk 2 Side B");
    result |= require(parse_fds_side_label(fds_side_label(5)) == std::optional<unsigned>(5), "label roundtrip");
    result |= require(!parse_fds_side_label("0A").has_value(), "reject 0A");
    result |= require(!parse_fds_side_label("1C").has_value(), "reject 1C");
    result |= require(!parse_fds_side_label("bogus").has_value(), "reject bogus");

    auto disk = FdsDisk::load(make_fds_headered(3), error);
    result |= require(disk.has_value(), "3-side disk loads");
    if (!disk) return result;

    result |= require(disk->is_inserted() && disk->inserted_side() == std::optional<unsigned>(0), "starts on side 0");
    result |= require(disk->next_side() && disk->inserted_side() == std::optional<unsigned>(1), "next_side -> 1");
    result |= require(disk->next_side() && disk->inserted_side() == std::optional<unsigned>(2), "next_side -> 2");
    result |= require(disk->next_side() && disk->inserted_side() == std::optional<unsigned>(0), "next_side wraps -> 0");
    result |= require(!disk->insert_side(3), "out-of-range side is rejected");
    result |= require(disk->insert_side(2) && disk->inserted_side() == std::optional<unsigned>(2), "insert_side(2)");
    result |= require(disk->eject() && !disk->is_inserted() && !disk->inserted_side().has_value(), "eject works");
    result |= require(disk->last_side() == 2, "last_side remembers side 2");
    result |= require(disk->insert() && disk->inserted_side() == std::optional<unsigned>(2), "re-insert restores side 2");

    return result;
}

int test_delta_storage() {
    int result = 0;
    std::string error;

    const auto image = make_fds_headered(2);
    auto disk = FdsDisk::load(image, error);
    result |= require(disk.has_value(), "2-side disk loads for delta test");
    if (!disk) return result;

    result |= require(!disk->dirty(), "fresh disk is clean");
    result |= require(disk->save_delta().empty(), "clean disk produces empty delta");

    const auto orig0 = disk->base_side_data(0)[100];
    const auto orig1 = disk->base_side_data(1)[500];
    result |= require(disk->write_byte(0, 100, static_cast<std::uint8_t>(orig0 ^ 0xFF)), "write side 0 byte");
    result |= require(disk->write_byte(0, 101, 0x77), "write adjacent side 0 byte");
    result |= require(disk->write_byte(1, 500, static_cast<std::uint8_t>(orig1 ^ 0x55)), "write side 1 byte");
    result |= require(disk->dirty(), "disk is dirty after writes");
    result |= require(disk->base_side_data(0)[100] == orig0 && disk->base_side_data(1)[500] == orig1,
                      "base side data is never mutated");

    const auto delta = disk->save_delta();
    result |= require(!delta.empty() && delta.size() < 256, "delta is compact");

    // Load delta onto a fresh instance
    auto fresh = FdsDisk::load(image, error);
    result |= require(fresh.has_value(), "fresh disk loads");
    if (fresh) {
        result |= require(fresh->load_delta(delta), "delta loads onto fresh disk");
        result |= require(fresh->dirty(), "loaded delta marks disk dirty");
        result |= require(fresh->side_data(0)[100] == static_cast<std::uint8_t>(orig0 ^ 0xFF), "side 0 byte 100 restored");
        result |= require(fresh->side_data(0)[101] == 0x77, "side 0 byte 101 restored");
        result |= require(fresh->side_data(1)[500] == static_cast<std::uint8_t>(orig1 ^ 0x55), "side 1 byte 500 restored");

        // Corrupt checksum is rejected without losing existing state
        auto bad_checksum = delta;
        bad_checksum.back() ^= 0x01;
        result |= require(!fresh->load_delta(bad_checksum), "corrupt delta checksum is rejected");
        result |= require(fresh->side_data(0)[101] == 0x77, "rejected delta preserves current disk state");

        // Wrong base image rejects delta
        auto other_image = make_fds_headered(2);
        other_image[fds_header_size + 75] ^= 0xFF;
        auto other = FdsDisk::load(other_image, error);
        result |= require(other && !other->load_delta(delta), "delta from different disk image is rejected");
    }

    // Writing back original bytes makes disk clean again
    result |= require(disk->write_byte(0, 100, orig0), "revert side 0 byte 100");
    result |= require(disk->write_byte(0, 101, disk->base_side_data(0)[101]), "revert side 0 byte 101");
    result |= require(disk->write_byte(1, 500, orig1), "revert side 1 byte 500");
    result |= require(!disk->dirty(), "disk is clean once all bytes match base");
    result |= require(disk->save_delta().empty(), "reverted disk produces empty delta");

    return result;
}

int test_nes_integration_and_state() {
    int result = 0;
    std::string error;

    const auto image = make_fds_headered(2);
    const auto bios = make_bios();

    // Missing BIOS fails cleanly
    Nes no_bios;
    result |= require(!no_bios.load_rom(image, error), "loading .fds without BIOS fails");
    result |= require(error.find("BIOS") != std::string::npos, "missing BIOS error mentions BIOS");

    // With BIOS: loads, boots BIOS, runs frames, supports disk controls + save states + delta battery file
    Nes nes;
    result |= require(nes.set_fds_bios(bios, error), "set_fds_bios succeeds: " + error);
    result |= require(nes.has_fds_bios(), "has_fds_bios is true");
    result |= require(nes.load_rom(image, error), "Nes::load_rom(.fds) succeeds: " + error);
    result |= require(nes.is_fds(), "Nes::is_fds is true");
    result |= require(nes.disk_side_count() == 2, "Nes::disk_side_count is 2");
    result |= require(nes.inserted_disk_side() == std::optional<unsigned>(0), "initial side is 0");

    // Step one frame so BIOS writes $42 to $6000 and $A5 to $DFFF
    nes.step(Step::Frame);
    result |= require(nes.peek(0x6000) == 0x42 && nes.peek(0xDFFF) == 0xA5,
                      "FDS BIOS boots from $E000 and writes 32 KiB PRG RAM ($6000-$DFFF)");

    // Mutate disk, switch to side 1, save state
    result |= require(nes.fds_disk() && nes.fds_disk()->write_byte(1, 200, 0xCD), "write byte to side 1");
    result |= require(nes.insert_disk_side(1) && nes.inserted_disk_side() == std::optional<unsigned>(1), "switch to side 1");
    result |= require(nes.disk_dirty(), "Nes::disk_dirty is true");
    const auto state = nes.save_state();
    result |= require(!state.empty(), "save_state succeeds for FDS");

    // Mutate further & eject, save ejected state, switch to side 0, then reload ejected state
    result |= require(nes.fds_disk()->write_byte(1, 200, 0x11), "overwrite side 1 byte");
    result |= require(nes.eject_disk() && !nes.inserted_disk_side().has_value(), "eject disk");
    const auto ejected_state = nes.save_state();
    result |= require(nes.insert_disk_side(0) && nes.inserted_disk_side() == std::optional<unsigned>(0), "insert side 0");
    result |= require(nes.load_state(ejected_state, error), "load ejected state: " + error);
    result |= require(!nes.inserted_disk_side().has_value(), "ejected state has no inserted side");
    result |= require(nes.insert_disk() && nes.inserted_disk_side() == std::optional<unsigned>(1),
                      "insert_disk after loading ejected state restores saved last side (1)");

    result |= require(nes.load_state(state, error), "load_state restores FDS disk state: " + error);
    result |= require(nes.inserted_disk_side() == std::optional<unsigned>(1), "load_state restores inserted side 1");
    result |= require(nes.fds_disk()->side_data(1)[200] == 0xCD, "load_state restores disk delta bytes");

    // Corrupt save state rolls back cleanly
    auto corrupt = state;
    corrupt.back() ^= 0xFF;
    result |= require(!nes.load_state(corrupt, error), "corrupt save state is rejected");
    result |= require(nes.inserted_disk_side() == std::optional<unsigned>(1), "rollback keeps inserted side");
    result |= require(nes.fds_disk()->side_data(1)[200] == 0xCD, "rollback keeps disk delta bytes");

    // BatteryFile delta roundtrip without touching original .fds
    const auto temp_dir = std::filesystem::temp_directory_path() / "nespole-fds-test";
    std::error_code ec;
    std::filesystem::create_directories(temp_dir, ec);
    const auto fds_path = temp_dir / "game.fds";
    const auto sav_path = temp_dir / "game.sav";
    std::filesystem::remove(sav_path, ec);
    result |= require(write_file(fds_path, image), "write temporary .fds file");

    BatteryFile battery(sav_path);
    result |= require(battery.save(nes), "BatteryFile saves FDS delta");
    result |= require(std::filesystem::exists(sav_path), "delta .sav file exists");

    Nes reloaded;
    result |= require(reloaded.set_fds_bios(bios, error) && reloaded.load_rom(image, error), "reloaded Nes loads .fds");
    result |= require(battery.load(reloaded), "BatteryFile loads FDS delta into fresh Nes");
    result |= require(reloaded.fds_disk()->side_data(1)[200] == 0xCD, "delta persisted across BatteryFile roundtrip");

    // Verify original .fds file on disk was untouched
    std::ifstream in(fds_path, std::ios::binary);
    std::vector<std::uint8_t> on_disk((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    result |= require(on_disk == image, "original .fds image on disk is untouched");

    std::filesystem::remove_all(temp_dir, ec);
    return result;
}

int test_fds_hardware_timer_control_mirroring() {
    int result = 0;
    std::string error;

    auto disk = FdsDisk::load(make_fds_headered(2), error);
    result |= require(disk.has_value(), "load disk for hardware tests");
    if (!disk) return result;

    RomHeader header{};
    header.mapper = 20;
    header.prg_rom_size = fds_bios_size;
    header.prg_ram_size = 32768;
    header.chr_ram_size = 8192;
    FdsBoard board(header, std::move(*disk));

    // External connector + battery bit ($4026 / $4033)
    board.cpu_write(0x4026, 0x55, 0);
    const auto ext = board.cpu_read(0x4033, {});
    result |= require(ext.mask == 0xff && ext.value == 0xd5, "$4033 returns battery-good bit 7 + $4026 low 7 bits");

    // Mirroring ($4025 bit 3: 0 = Vertical, 1 = Horizontal; readable in $4030 bit 3)
    board.cpu_write(0x4025, 0x08, 0);
    result |= require(board.mirror() == Mirror::Horizontal && (board.cpu_peek(0x4030, {}).value & 0x08) == 0x08,
                      "$4025 bit 3 = 1 selects Horizontal mirroring and sets $4030.3");
    board.cpu_write(0x4025, 0x00, 0);
    result |= require(board.mirror() == Mirror::Vertical && (board.cpu_peek(0x4030, {}).value & 0x08) == 0x00,
                      "$4025 bit 3 = 0 selects Vertical mirroring and clears $4030.3");

    // Timer IRQ one-shot ($4020-$4022)
    board.cpu_write(0x4020, 4, 0);
    board.cpu_write(0x4021, 0, 0);
    board.cpu_write(0x4022, 0x02, 0); // enable, no repeat
    for (int i = 0; i < 4; ++i) {
        board.clock_m2(static_cast<std::uint64_t>(i));
        result |= require(!board.irq(), "timer IRQ does not fire before counter reaches 0");
    }
    board.clock_m2(4);
    result |= require(board.irq(), "timer IRQ fires on counter == 0");
    // cpu_peek must NOT acknowledge IRQ
    const auto peek4030 = board.cpu_peek(0x4030, {});
    result |= require((peek4030.value & 0x01) != 0 && peek4030.mask == 0xdb, "$4030 peek shows timer IRQ and open-bus mask");
    result |= require(board.irq(), "cpu_peek($4030) does not clear timer IRQ");
    // cpu_read($4030) acknowledges timer IRQ
    const auto read4030 = board.cpu_read(0x4030, {});
    result |= require((read4030.value & 0x01) != 0 && !board.irq(), "cpu_read($4030) returns timer IRQ and clears it");
    // One-shot does not refire
    for (int i = 0; i < 20; ++i) board.clock_m2(static_cast<std::uint64_t>(10 + i));
    result |= require(!board.irq(), "one-shot timer IRQ does not refire");

    // Repeat mode
    board.cpu_write(0x4020, 2, 0);
    board.cpu_write(0x4021, 0, 0);
    board.cpu_write(0x4022, 0x03, 0); // enable + repeat
    for (int i = 0; i < 3; ++i) board.clock_m2(static_cast<std::uint64_t>(i));
    result |= require(board.irq(), "repeat timer fires first time");
    board.cpu_read(0x4030, {});
    result |= require(!board.irq(), "repeat timer cleared by $4030 read");
    for (int i = 0; i < 3; ++i) board.clock_m2(static_cast<std::uint64_t>(i));
    result |= require(board.irq(), "repeat timer fires second time");
    board.cpu_write(0x4022, 0x00, 0);
    result |= require(!board.irq(), "disabling $4022 clears timer IRQ");

    // $4023 bit 0 = 0 resets mirroring to Vertical while keeping read-only $4030 readable
    board.cpu_write(0x4025, 0x08, 0);
    board.cpu_write(0x4023, 0x02, 0); // disable disk I/O, keep sound enabled
    result |= require(board.mirror() == Mirror::Vertical && board.cpu_peek(0x4030, {}).mask == 0xdb &&
                      (board.cpu_peek(0x4030, {}).value & 0x08) == 0,
                      "clearing $4023.0 resets mirroring to Vertical and keeps $4030 readable");
    board.cpu_write(0x4020, 1, 0);
    board.cpu_write(0x4022, 0x02, 0);
    for (int i = 0; i < 10; ++i) board.clock_m2(static_cast<std::uint64_t>(i));
    result |= require(!board.irq(), "$4022 cannot start timer IRQ while $4023.0 == 0");

    // RP2C33 DRAM refresh watchdog ($4023.7 & $4030.1)
    board.cpu_write(0x4023, 0x83, 0); // enable disk I/O + sound + watchdog IRQ
    CartridgeMemory dummy_mem;
    for (int i = 0; i < 4095; ++i) {
        board.clock_m2(static_cast<std::uint64_t>(i), dummy_mem, 0x6000); // pure DRAM execution starves refresh
        result |= require(!board.irq(), "DRAM watchdog does not assert before 4096 starved cycles");
    }
    board.clock_m2(4095, dummy_mem, 0x6000);
    result |= require(board.irq() && (board.cpu_peek(0x4030, {}).value & 0x02) != 0,
                      "DRAM watchdog asserts IRQ and sets $4030.1 on underflow");
    result |= require((board.cpu_read(0x4030, {}).value & 0x02) != 0 && !board.irq(),
                      "reading $4030 acknowledges DRAM watchdog IRQ");
    // Regular non-DRAM accesses keep refreshing and prevent watchdog underflow
    for (int i = 0; i < 10000; ++i) {
        board.clock_m2(static_cast<std::uint64_t>(i), dummy_mem, (i % 6 == 0) ? 0x0000 : 0x6000);
    }
    result |= require(!board.irq(), "periodic system RAM reads refresh DRAM rows and prevent watchdog IRQ");
    board.cpu_write(0x4023, 0x03, 0); // re-enable disk + sound without watchdog IRQ

    return result;
}

int test_fds_drive_read_write_crc() {
    int result = 0;
    std::string error;

    auto disk = FdsDisk::load(make_fds_headered(2), error);
    result |= require(disk.has_value(), "load disk for drive tests");
    if (!disk) return result;

    RomHeader header{};
    header.mapper = 20;
    header.prg_rom_size = fds_bios_size;
    header.prg_ram_size = 32768;
    header.chr_ram_size = 8192;
    FdsBoard board(header, std::move(*disk));

    const auto clock_until_byte = [&](int max_cycles) -> std::optional<std::uint8_t> {
        for (int c = 0; c < max_cycles; ++c) {
            board.clock_m2(static_cast<std::uint64_t>(c));
            if (board.irq()) {
                return board.cpu_read(0x4031, {}).value;
            }
        }
        return std::nullopt;
    };

    // Start motor in read mode with drive_ready and disk IRQ enabled ($4025 = 0xC5)
    result |= require((board.cpu_peek(0x4032, {}).value & 0x02) != 0, "drive starts not-ready");
    board.cpu_write(0x4025, 0xC5, 0); // motor=1, reset=0, read=1, ready=1, irq=1

    // Read Block 1 (56 bytes)
    std::vector<std::uint8_t> block1;
    for (int i = 0; i < 56; ++i) {
        const auto b = clock_until_byte(5000);
        if (!b) break;
        block1.push_back(*b);
    }
    result |= require(block1.size() == 56 && block1[0] == 0x01 &&
                      std::memcmp(block1.data() + 1, "*NINTENDO-HVC*", 14) == 0,
                      "drive reads 56-byte Block 1 with *NINTENDO-HVC* signature");
    // Verify CRC at end of Block 1
    board.cpu_write(0x4025, 0xD5, 0); // assert crc_control ($4025.4)
    result |= require((board.cpu_peek(0x4030, {}).value & 0x10) == 0, "Block 1 CRC passes ($4030.4 == 0)");
    // Advance past 2 CRC bytes
    result |= require(clock_until_byte(500).has_value() && clock_until_byte(500).has_value(), "2 CRC bytes transfer");

    // Clear crc_control and read Block 2 (2 bytes) + Block 3 (16 bytes) + Block 4 (17 bytes)
    board.cpu_write(0x4025, 0xC5, 0);
    const auto b2_type = clock_until_byte(500);
    const auto b2_cnt = clock_until_byte(500);
    result |= require(b2_type == std::optional<std::uint8_t>(0x02) && b2_cnt == std::optional<std::uint8_t>(0x01),
                      "drive reads Block 2 file count");
    board.cpu_write(0x4025, 0xD5, 0);
    result |= require((board.cpu_peek(0x4030, {}).value & 0x10) == 0, "Block 2 CRC passes");
    clock_until_byte(500);
    clock_until_byte(500);

    board.cpu_write(0x4025, 0xC5, 0);
    std::vector<std::uint8_t> block3;
    for (int i = 0; i < 16; ++i) {
        if (const auto b = clock_until_byte(500)) block3.push_back(*b);
    }
    result |= require(block3.size() == 16 && block3[0] == 0x03 && block3[13] == 0x10 && block3[14] == 0x00,
                      "drive reads 16-byte Block 3 header");
    board.cpu_write(0x4025, 0xD5, 0);
    result |= require((board.cpu_peek(0x4030, {}).value & 0x10) == 0, "Block 3 CRC passes");
    clock_until_byte(500);
    clock_until_byte(500);

    board.cpu_write(0x4025, 0xC5, 0);
    std::vector<std::uint8_t> block4;
    for (int i = 0; i < 17; ++i) {
        if (const auto b = clock_until_byte(500)) block4.push_back(*b);
    }
    result |= require(block4.size() == 17 && block4[0] == 0x04 && block4[1] == 0x10 && block4[16] == 0x1f,
                      "drive reads 17-byte Block 4 file payload");
    board.cpu_write(0x4025, 0xD5, 0);
    result |= require((board.cpu_peek(0x4030, {}).value & 0x10) == 0, "Block 4 CRC passes");

    // Early CRC assertion mid-block must flag crc_error_
    board.cpu_write(0x4025, 0x02, 0); // transfer_reset
    board.cpu_write(0x4025, 0xC5, 0);
    result |= require((board.cpu_peek(0x4030, {}).value & 0x80) == 0, "$4030.7 is 0 before a byte arrives");
    result |= require(clock_until_byte(5000) == std::optional<std::uint8_t>(0x01), "restart read at Block 1");
    board.cpu_write(0x4025, 0xD5, 0); // assert CRC after only 1 byte
    result |= require((board.cpu_peek(0x4030, {}).value & 0x10) != 0, "early CRC assertion flags $4030.4 CRC error");

    // $4030.7 stays set across $4030 read and clears on $4031 read; $4025.4 after 1st CRC byte passes
    board.cpu_write(0x4025, 0x02, 0);
    board.cpu_write(0x4025, 0xC5, 0);
    // Read all 56 bytes of Block 1, checking $4030.7 polling semantics on byte 0
    bool got_b0 = false;
    for (int c = 0; c < 5000; ++c) {
        board.clock_m2(static_cast<std::uint64_t>(c));
        if ((board.cpu_read(0x4030, {}).value & 0x80) != 0) {
            // Reading $4030 must NOT clear $4030.7 before $4031 is read
            result |= require((board.cpu_peek(0x4030, {}).value & 0x80) != 0, "$4030 read preserves $4030.7 byte-ready");
            const auto b0 = board.cpu_read(0x4031, {}).value;
            result |= require(b0 == 0x01 && (board.cpu_peek(0x4030, {}).value & 0x80) == 0,
                              "$4031 read returns byte and clears $4030.7");
            got_b0 = true;
            break;
        }
    }
    result |= require(got_b0, "polling $4030.7 receives Block 1 byte 0");
    for (int i = 1; i < 56; ++i) (void)clock_until_byte(500);
    // Read 1st CRC byte BEFORE asserting $4025.4 (real BIOS timing)
    result |= require(clock_until_byte(500).has_value(), "read 1st CRC byte before asserting $4025.4");
    board.cpu_write(0x4025, 0xD5, 0);
    result |= require((board.cpu_peek(0x4030, {}).value & 0x10) == 0,
                      "asserting $4025.4 after 1st CRC byte validates without false error");
    result |= require(clock_until_byte(500).has_value(), "read 2nd CRC byte after $4025.4");
    // Next byte must be Block 2 (0x02), proving CRC emission did not restart at byte 1
    board.cpu_write(0x4025, 0xC5, 0);
    result |= require(clock_until_byte(500) == std::optional<std::uint8_t>(0x02),
                      "drive advances cleanly to Block 2 after late $4025.4");

    // Clearing $4023.0 mid-transfer halts drive and prevents disk IRQs from returning
    board.cpu_write(0x4023, 0x02, 0);
    bool irq_while_disabled = false;
    for (int c = 0; c < 1000; ++c) {
        board.clock_m2(static_cast<std::uint64_t>(c));
        if (board.irq()) irq_while_disabled = true;
    }
    result |= require(!irq_while_disabled, "clearing $4023.0 halts drive transfers and suppresses disk IRQ");
    board.cpu_write(0x4023, 0x03, 0);

    // Reaching end of disk sets end_of_head_ ($4030.6) and stays halted until transfer_reset
    board.cpu_write(0x4025, 0x02, 0);
    board.cpu_write(0x4025, 0xC5, 0);
    bool saw_end_of_head = false;
    for (int c = 0; c < 60000; ++c) {
        board.clock_m2(static_cast<std::uint64_t>(c));
        if (board.irq()) (void)board.cpu_read(0x4031, {});
        if ((board.cpu_peek(0x4030, {}).value & 0x40) != 0 && c > 2000) {
            saw_end_of_head = true;
            break;
        }
    }
    result |= require(saw_end_of_head, "drive reaches end-of-head after final block");
    bool restarted_without_reset = false;
    for (int c = 0; c < 5000; ++c) {
        board.clock_m2(static_cast<std::uint64_t>(c));
        if (board.irq() || (board.cpu_peek(0x4030, {}).value & 0x40) == 0) {
            restarted_without_reset = true;
            break;
        }
    }
    result |= require(!restarted_without_reset, "drive stays at end-of-head without looping back to Block 1");

    // Write mode: overwrite Block 1 byte 0..3 into delta without altering base_side_data
    const auto orig_b0 = board.fds_disk()->base_side_data(0)[0];
    board.cpu_write(0x4025, 0x02, 0); // reset head
    board.cpu_write(0x4025, 0xC1, 0); // motor=1, read=0 (write), ready=1, irq=1
    board.cpu_write(0x4024, 0x80, 0); // start mark
    result |= require(clock_until_byte(5000).has_value(), "write start mark");
    board.cpu_write(0x4024, 0x01, 0);
    result |= require(clock_until_byte(500).has_value(), "write byte 0");
    board.cpu_write(0x4024, 0x5A, 0);
    result |= require(clock_until_byte(500).has_value(), "write byte 1");
    board.cpu_write(0x4025, 0xD1, 0); // write CRC
    result |= require(clock_until_byte(500).has_value() && clock_until_byte(500).has_value(), "write 2 CRC bytes");
    result |= require(board.fds_disk()->dirty(), "disk write marks FdsDisk dirty");
    result |= require(board.fds_disk()->side_data(0)[1] == 0x5A, "written byte is present in side_data");
    result |= require(board.fds_disk()->base_side_data(0)[0] == orig_b0 && board.fds_disk()->base_side_data(0)[1] == '*',
                      "write mode never mutates base_side_data");

    // Direct side-to-side swap triggers brief eject pulse in $4032
    result |= require(board.fds_disk()->insert_side(1), "swap directly from side 0 to side 1");
    board.clock_m2(0);
    result |= require((board.cpu_peek(0x4032, {}).value & 0x01) != 0, "direct side swap pulses $4032 ejected bit");
    for (int i = 0; i < 160000; ++i) board.clock_m2(static_cast<std::uint64_t>(i));
    result |= require((board.cpu_peek(0x4032, {}).value & 0x01) == 0, "direct side swap clears ejected bit after delay");

    // Paused side swap saved and restored via Nes state preserves pending swap eject pulse
    Nes nes;
    result |= require(nes.set_fds_bios(make_bios(), error) && nes.load_rom(make_fds_headered(2), error),
                      "load 2-side FDS into Nes for paused swap state test");
    result |= require(nes.insert_disk_side(1), "paused swap from side 0 to side 1 before stepping");
    const auto swap_state = nes.save_state();
    Nes restored;
    result |= require(restored.set_fds_bios(make_bios(), error) && restored.load_rom(make_fds_headered(2), error),
                      "load 2-side FDS into second Nes");
    result |= require(restored.load_state(swap_state, error), "restore state with pending paused side swap");
    restored.step(Step::Instruction);
    result |= require((restored.peek(0x4032) & 0x01) != 0,
                      "restored paused side swap still triggers $4032 eject pulse");

    return result;
}

int test_fds_audio_unit() {
    int result = 0;
    std::string error;

    auto disk = FdsDisk::load(make_fds_headered(1), error);
    result |= require(disk.has_value(), "load disk for audio tests");
    if (!disk) return result;

    RomHeader header{};
    header.mapper = 20;
    header.prg_rom_size = fds_bios_size;
    header.prg_ram_size = 32768;
    header.chr_ram_size = 8192;
    FdsBoard board(header, std::move(*disk));

    // Wave RAM writes require $4089 bit 7 = 1
    board.cpu_write(0x4040, 0x3f, 0);
    board.cpu_write(0x4089, 0x80, 0); // enable wave write, master vol = 0 (100%)
    result |= require((board.cpu_peek(0x4040, {}).value & 0x3f) == 0, "wave RAM ignores writes when $4089.7 == 0");
    for (std::uint16_t i = 0; i < 64; ++i) {
        board.cpu_write(static_cast<std::uint16_t>(0x4040 + i), 63, 0);
    }
    result |= require(board.cpu_peek(0x4040, {}).value == 63 && board.cpu_peek(0x4040, {}).mask == 0x3f,
                      "wave RAM reads/writes 6-bit samples with 0x3f mask");
    board.cpu_write(0x4089, 0x00, 0); // disable wave write, master vol = 0 (100%)

    // Full-scale DC tone -> settles to expansion_audio::fds.gain (2.4f)
    board.cpu_write(0x4080, 0x80 | 32, 0); // vol_gain = 32 (max)
    board.cpu_write(0x4082, 0x00, 0);
    board.cpu_write(0x4083, 0x01, 0);      // wave_freq = 0x100, unhalt
    for (int i = 0; i < 2000; ++i) board.clock_m2(static_cast<std::uint64_t>(i));
    result |= require(std::fabs(board.audio() - expansion_audio::fds.gain) < 0.02f,
                      "full-scale FDS wave settles to expansion_audio::fds gain (2.4)");

    // Master volume 2 (50% = 1.2)
    board.cpu_write(0x4089, 0x02, 0);
    for (int i = 0; i < 2000; ++i) board.clock_m2(static_cast<std::uint64_t>(i));
    result |= require(std::fabs(board.audio() - expansion_audio::fds.gain * 0.5f) < 0.02f,
                      "master volume level 2 scales output to 50%");

    // Envelope ramp & $4090 / $4092 readback
    board.cpu_write(0x408a, 1, 0);        // master envelope speed = 1
    board.cpu_write(0x4080, 0x40 | 0, 0); // volume envelope increase, speed 0 -> 8 cycles/step
    board.cpu_write(0x4080, 0x80 | 10, 0);
    board.cpu_write(0x4080, 0x40 | 0, 0);
    board.cpu_write(0x4084, 0x80 | 5, 0);
    board.cpu_write(0x4084, 0x40 | 0, 0);
    for (int i = 0; i < 40; ++i) board.clock_m2(static_cast<std::uint64_t>(i));
    result |= require(board.cpu_peek(0x4090, {}).value > 10 && board.cpu_peek(0x4090, {}).mask == 0x3f,
                      "$4090 reflects increasing volume envelope gain");
    result |= require(board.cpu_peek(0x4092, {}).value > 5 && board.cpu_peek(0x4092, {}).mask == 0x3f,
                      "$4092 reflects increasing modulation envelope gain");

    // Modulation table + pitch modulation ($4085-$4088)
    board.cpu_write(0x4087, 0x80, 0); // disable mod to write table
    for (int i = 0; i < 32; ++i) board.cpu_write(0x4088, 2, 0); // +2 per step
    board.cpu_write(0x4085, 16, 0);
    board.cpu_write(0x4084, 0x80 | 32, 0); // mod_gain = 32
    board.cpu_write(0x4086, 0x00, 0);
    board.cpu_write(0x4087, 0x08, 0); // enable mod, mod_freq = 0x800
    // Write a ramp wave so wave_pos advances visibly
    board.cpu_write(0x4089, 0x80, 0);
    for (std::uint16_t i = 0; i < 64; ++i) board.cpu_write(static_cast<std::uint16_t>(0x4040 + i), static_cast<std::uint8_t>(i), 0);
    board.cpu_write(0x4089, 0x00, 0);
    board.cpu_write(0x4080, 0x80 | 32, 0);
    float min_sample = 1e9f, max_sample = -1e9f;
    for (int i = 0; i < 4000; ++i) {
        board.clock_m2(static_cast<std::uint64_t>(i));
        min_sample = std::min(min_sample, board.audio());
        max_sample = std::max(max_sample, board.audio());
    }
    result |= require(max_sample - min_sample > 0.5f, "modulated ramp wave oscillates in audio output");

    // $4023 bit 1 = 0 disables sound I/O registers
    board.cpu_write(0x4023, 0x01, 0);
    result |= require(board.cpu_peek(0x4090, {}).mask == 0 && board.cpu_peek(0x4092, {}).mask == 0,
                      "$4090/$4092 are open bus when $4023.1 == 0");

    // End-to-end Nes integration: BIOS triggers FDS timer IRQ and produces FDS expansion audio
    auto bios = make_bios();
    // Reset handler at $E000:
    //   CLI
    //   LDA #$03 ; STA $4023 (enable disk + sound I/O)
    //   LDA #$80 ; STA $4089 (enable wave write)
    //   LDA #$3F ; STA $4040 (max wave sample at index 0)
    //   LDA #$00 ; STA $4089 (disable wave write, master vol 100%)
    //   LDA #$A0 ; STA $4080 (vol_gain = 32, halted)
    //   LDA #$00 ; STA $4082 ; LDA #$00 ; STA $4083 (wave_pos = 0, unhalt)
    //   LDA #$20 ; STA $4020 ; LDA #$00 ; STA $4021 ; LDA #$02 ; STA $4022 (one-shot timer IRQ)
    //   JMP $E02E (spin)
    // IRQ handler at $E040:
    //   LDA $4030 ; INC $6010 ; RTI
    const std::uint8_t prog[]{
        0x58,                   // CLI
        0xA9, 0x03, 0x8D, 0x23, 0x40, // STA $4023
        0xA9, 0x80, 0x8D, 0x89, 0x40, // STA $4089
        0xA9, 0x3F, 0x8D, 0x40, 0x40, // STA $4040
        0xA9, 0x00, 0x8D, 0x89, 0x40, // STA $4089
        0xA9, 0xA0, 0x8D, 0x80, 0x40, // STA $4080
        0xA9, 0x00, 0x8D, 0x82, 0x40, // STA $4082
        0xA9, 0x00, 0x8D, 0x83, 0x40, // STA $4083
        0xA9, 0x20, 0x8D, 0x20, 0x40, // STA $4020
        0xA9, 0x00, 0x8D, 0x21, 0x40, // STA $4021
        0xA9, 0x02, 0x8D, 0x22, 0x40, // STA $4022
        0x4C, 0x33, 0xE0,             // JMP self ($E033)
    };
    std::memcpy(bios.data(), prog, sizeof(prog));
    const std::uint8_t irq_handler[]{
        0xAD, 0x30, 0x40, // LDA $4030 (ack IRQ)
        0xEE, 0x10, 0x60, // INC $6010
        0x40,             // RTI
    };
    std::memcpy(bios.data() + 0x40, irq_handler, sizeof(irq_handler));
    bios[0x1FFE] = 0x40;
    bios[0x1FFF] = 0xE0;

    Nes nes;
    result |= require(nes.set_fds_bios(bios, error) && nes.load_rom(make_fds_headered(1), error),
                      "load FDS into Nes for end-to-end IRQ + audio test");
    nes.step(Step::Frame);
    result |= require(nes.peek(0x6010) == 1, "6502 CPU serviced FDS timer IRQ exactly once");
    float peak_audio = 0.f;
    for (float s : nes.audio_samples()) peak_audio = std::max(peak_audio, std::fabs(s));
    result |= require(peak_audio > 0.05f, "Nes APU mixer receives non-zero FDS expansion audio");

    return result;
}

int write_cli_fixtures(const std::filesystem::path& dir) {
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    if (ec) return fail("could not create fixture directory: " + ec.message());
    if (!write_file(dir / "disksys.rom", make_bios())) return fail("could not write disksys.rom");
    if (!write_file(dir / "game.fds", make_fds_headered(2))) return fail("could not write game.fds");
    if (!write_file(dir / "game-headerless.fds", make_fds_headerless(2))) return fail("could not write game-headerless.fds");
    if (!write_file(dir / "game.qd", make_qd_image(2))) return fail("could not write game.qd");
    const std::string script = "1 disk 1B\n2 disk eject\n3 disk 1A\n";
    if (!write_file(dir / "swap.txt", std::span<const std::uint8_t>(
            reinterpret_cast<const std::uint8_t*>(script.data()), script.size())))
        return fail("could not write swap.txt");
    return 0;
}

}

int main(int argc, char** argv) {
    int result = 0;
    result |= test_parsing();
    result |= test_bios_validation();
    result |= test_labels_and_drive_controls();
    result |= test_delta_storage();
    result |= test_fds_hardware_timer_control_mirroring();
    result |= test_fds_drive_read_write_crc();
    result |= test_fds_audio_unit();
    result |= test_nes_integration_and_state();
    if (argc > 1) result |= write_cli_fixtures(argv[1]);
    return result;
}
