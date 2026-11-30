#include "nes/nes.hpp"
#include "nes/mapper_registry.hpp"
#include "nes/rom_header.hpp"
#include "nes/state_archive.hpp"
#include "mapper_harness.hpp"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <iterator>
#include <limits>
#include <optional>
#include <utility>
#include <vector>

namespace nespole::nes {
struct MapperBusTestAccess {
    static void replace_mapper(Cartridge& cart, std::unique_ptr<Mapper> mapper) {
        cart.board_ = std::move(mapper);
    }
    static void replace_mapper(Nes& nes, std::unique_ptr<Mapper> mapper) {
        replace_mapper(nes.cart_, std::move(mapper));
    }
    static std::uint8_t read(Nes& nes, std::uint16_t address) { return nes.read(address); }
    static void write(Nes& nes, std::uint16_t address, std::uint8_t value) { nes.write(address, value); }
    static Ppu& ppu(Nes& nes) { return nes.ppu_; }
    static void tick_ppu(Nes& nes) { nes.tick_ppu(); }
};
}

namespace {
void require(bool ok, const char* reason) {
    if (!ok) { std::cerr << reason << '\n'; std::exit(1); }
}

std::vector<std::uint8_t> cartridge() {
    std::vector<std::uint8_t> rom(16 + 16384);
    rom[0] = 'N'; rom[1] = 'E'; rom[2] = 'S'; rom[3] = 0x1a; rom[4] = 1;
    const std::array<std::uint8_t, 34> program{
        0xa9,0x41, 0x85,0x10, 0xe6,0x10, 0xa5,0x10, 0x8d,0x03,0x08,
        0xa9,0x01, 0x8d,0x16,0x40, 0xa9,0x00, 0x8d,0x16,0x40,
        0xad,0x16,0x40, 0x29,0x01, 0x85,0x04, 0x02, 0xea,0xea,0xea,0xea,0xea
    };
    std::copy(program.begin(), program.end(), rom.begin() + 16);
    rom[16 + 0x3ffd] = 0x80;
    return rom;
}

void rehash_state(std::vector<std::uint8_t>& bytes) {
    std::uint64_t hash = 14695981039346656037ull;
    for (auto byte : std::span(bytes).first(bytes.size() - 8)) hash = (hash ^ byte) * 1099511628211ull;
    for (unsigned i = 0; i < 8; ++i) bytes[bytes.size() - 8 + i] = static_cast<std::uint8_t>(hash >> (i * 8));
}

void test_decimal_cpu() {
    using namespace nespole;
    using namespace nespole::nes;
    struct Arithmetic {
        std::uint8_t a, op, operand;
        bool carry, decimal;
        std::uint8_t bcd_a, bcd_flags, binary_a, binary_flags;
    };
    constexpr Arithmetic cases[]{
        {0x45, 0x69, 0x55, false, true, 0x00, 0xc1, 0x9a, 0xc0},
        {0x79, 0x69, 0x00, true,  true, 0x80, 0xc0, 0x7a, 0x00},
        {0x80, 0x69, 0x80, false, true, 0x60, 0x43, 0x00, 0x43},
        {0x00, 0xe9, 0x01, true,  true, 0x99, 0x80, 0xff, 0x80},
        {0x00, 0xe9, 0x80, true,  true, 0x20, 0xc0, 0x80, 0xc0},
        {0x50, 0xe9, 0x01, false, true, 0x48, 0x01, 0x4e, 0x01},
        {0x42, 0xe9, 0x42, true,  true, 0x00, 0x03, 0x00, 0x03},
        {0x79, 0x69, 0x01, false, false, 0x7a, 0x00, 0x7a, 0x00},
        {0x00, 0xe9, 0x01, true,  false, 0xff, 0x80, 0xff, 0x80},
        {0x0f, 0x6b, 0x05, false, true,  0x08, 0x00, 0x02, 0x00},
        {0x1f, 0x6b, 0xff, false, true,  0x05, 0x00, 0x0f, 0x00},
        {0x50, 0x6b, 0xff, false, true,  0x88, 0x41, 0x28, 0x40},
        {0x55, 0x6b, 0xff, true,  true,  0x00, 0xc1, 0xaa, 0xc0},
        {0x50, 0x6b, 0xff, false, false, 0x28, 0x40, 0x28, 0x40},
        {0x08, 0x67, 0x03, false, true,  0x10, 0x00, 0x0a, 0x00},
        {0x00, 0xe7, 0x00, true,  true,  0x99, 0x80, 0xff, 0x80},
    };
    const auto rmw = [](const Arithmetic& test) { return test.op == 0x67 || test.op == 0xe7; };
    auto rom = mapper_test::make_rom({.console = RomConsole::Extended});
    auto program = rom.prg().begin();
    for (const auto& test : cases) {
        if (rmw(test)) {
            const std::uint8_t init[]{0xa2, test.operand, 0x86, 0x10};
            program = std::ranges::copy(init, program).out;
        }
        const std::uint8_t bytes[]{std::uint8_t(test.decimal ? 0xf8 : 0xd8),
                                   std::uint8_t(test.carry ? 0x38 : 0x18), 0xa9, test.a, test.op,
                                   rmw(test) ? std::uint8_t{0x10} : test.operand};
        program = std::ranges::copy(bytes, program).out;
    }
    rom.prg()[0x7ffc] = 0;
    rom.prg()[0x7ffd] = 0x80;
    Nes nes;
    std::string error;
    const auto check = [&](bool bcd) {
        for (const auto& test : cases) {
            for (unsigned i = 0; i < (rmw(test) ? 6u : 4u); ++i) nes.step(Step::Instruction);
            const auto state = nes.debug_state();
            require(state.a == (bcd ? test.bcd_a : test.binary_a) &&
                    (state.status & 0xc3) == (bcd ? test.bcd_flags : test.binary_flags),
                    bcd ? "Decimal CPU produces NMOS arithmetic results and flags"
                        : "Regular NES CPU performs binary arithmetic even with D set");
        }
    };
    rom.bytes[13] = 3;
    require(nes.load_rom(rom.bytes, error), "Decimal Famiclone ROM loads");
    check(true);
    nes.power();
    check(true);
    rom.bytes[13] = 2;
    require(nes.swap_cartridge(rom.bytes, error), "Other extended console ROM loads");
    nes.reset();
    check(false);
    rom.bytes[7] = 8;
    rom.bytes[13] = 3;
    require(nes.load_rom(rom.bytes, error), "Plain NES ROM loads");
    check(false);
}

mapper_test::RomImage vs_rom(unsigned type, unsigned expansion = 0) {
    using namespace nespole::nes;
    auto image = mapper_test::make_rom({.console = RomConsole::VsSystem, .vs_type = type, .expansion_device = expansion});
    image.prg()[0] = 0x02;
    image.prg()[0x7ffc] = 0x00;
    image.prg()[0x7ffd] = 0x80;
    return image;
}

void test_vs_ppu() {
    using namespace nespole;
    using namespace nespole::nes;
    Nes nes;
    std::string error;
    constexpr std::array colors{0x6d6d6d, 0x6d6d6d, 0xffb6b6, 0x000000, 0xb600ff, 0x916d00,
                                0x6d6d6d, 0x6d6d6d, 0x6d6d6d, 0x6d6d6d, 0x6d6d6d, 0x6d6d6d, 0x6d6d6d};
    constexpr std::array ids{0x1b, 0x3d, 0x1c, 0x1b, 0x00};
    for (unsigned type = 0; type < colors.size(); ++type) {
        require(nes.load_rom(vs_rom(type).bytes, error) && nes.palette_color(0) == unsigned(colors[type]),
                "VS PPU uses the NES 2.0 palette profile");
        MapperBusTestAccess::write(nes, 0x2003, 0xff);
        const unsigned mask = type == 9 ? 0x3f : 0x1f;
        const unsigned id = type < 8 ? 0x1f : ids[type - 8];
        require((nes.peek(0x2002) & mask) == id && (MapperBusTestAccess::read(nes, 0x3ffa) & mask) == id,
                "VS status peeks and CPU reads respect fixed identification bits");
    }
    require(nes.load_rom(vs_rom(9).bytes, error), "Load RC2C05-02");
    nes.run_frame();
    nes.run_frame();
    MapperBusTestAccess::write(nes, 0x2008, 0x20);
    require(nes.video_debug().background_pattern == 0, "RC2C05 mirror of $2000 is PPUMASK");
    MapperBusTestAccess::write(nes, 0x2009, 0x10);
    require(nes.video_debug().background_pattern == 0x1000, "RC2C05 mirror of $2001 is PPUCTRL");
    require(nes.debug_write(MemorySpace::Palette, 0, 1), "Set the VS backdrop color");
    nes.run_frame();
    const auto pixels = nes.framebuffer();
    require(pixels[0] == 255 && pixels[1] == 36 && pixels[2] == 145,
            "VS renders the RGB backdrop with full red emphasis");

    auto legacy = cartridge();
    legacy[7] = 1;
    require(nes.load_rom(legacy, error) && nes.dip_count() == 8 && nes.palette_color(0) == 0x6d6d6d,
            "Legacy iNES VS defaults to the 2C03 profile");
    require(nes.swap_cartridge(cartridge(), error) && nes.dip_count() == 0 &&
            nes.palette_color(0) == 0x626262 && !nes.set_dip(1), "Home NES swap clears VS configuration");
    nes.set_arcade_input(0xff);
    MapperBusTestAccess::write(nes, 0x2003, 0xff);
    MapperBusTestAccess::write(nes, 0x4016, 0x04);
    MapperBusTestAccess::write(nes, 0x4020, 0x01);
    require(!nes.vs_chr_bank() && !nes.vs_coin_counter_line() && (nes.peek(0x2002) & 31) == 31 &&
            (nes.peek(0x4016) & 0x1e) == 0, "VS I/O and status identification do not affect home NES");
}

std::array<std::uint8_t, 2> read_vs_pads(nespole::nes::Nes& nes) {
    using nespole::nes::MapperBusTestAccess;
    MapperBusTestAccess::write(nes, 0x4016, 1);
    MapperBusTestAccess::read(nes, 0);
    MapperBusTestAccess::write(nes, 0x4016, 0);
    std::array<std::uint8_t, 2> result{};
    for (unsigned bit = 0; bit < 8; ++bit) {
        for (unsigned port = 0; port < 2; ++port)
            result[port] |= (MapperBusTestAccess::read(nes, 0x4016 + port) & 1) << bit;
    }
    return result;
}

void test_vs_controls() {
    using namespace nespole;
    using namespace nespole::nes;
    Nes nes;
    System& system = nes;
    std::string error;
    for (const unsigned expansion : {4, 5}) {
        require(system.load_rom(vs_rom(0, expansion).bytes, error) && system.dip_count() == 8 &&
                system.dip_value() == 0 && nes.peek(0x4016) == 0 && nes.peek(0x4017) == 0,
                "New VS unit has eight switches and no inputs asserted");
        require(system.set_dip(0xa7) && !system.set_dip(0x100) && system.dip_value() == 0xa7,
                "VS DIP values are limited to eight bits");
        for (const unsigned input : {ArcadeCoin1, ArcadeCoin2, ArcadeService}) {
            system.set_arcade_input(input | 0x82);
            require(MapperBusTestAccess::read(nes, 0x4016) == (input | 0x18) &&
                    MapperBusTestAccess::read(nes, 0x4017) == 0xa4, "DIP, coin and service bits do not overlap");
        }
        system.set_input(0, Button::A | Button::Start);
        system.set_input(1, Button::B | Button::Right | Button::Select);
        const std::array<std::uint8_t, 2> normal{0x05, 0x8a}, swapped{0x86, 0x09};
        require(read_vs_pads(nes) == (expansion == 5 ? swapped : normal),
                "VS routes each stick separately from the cabinet start buttons");
        MapperBusTestAccess::write(nes, 0x4016, 4);
        MapperBusTestAccess::write(nes, 0x403f, 1);
        require(nes.vs_chr_bank() && nes.vs_coin_counter_line(), "VS latches CHR and mirrored coin counter outputs");
        system.reset();
        require(!nes.vs_chr_bank() && !nes.vs_coin_counter_line() && system.dip_value() == 0xa7,
                "VS warm reset clears output latches but preserves DIP settings");
        system.power();
        require(nes.peek(0x4016) == 0x18 && system.dip_value() == 0xa7,
                "VS power clears transient inputs but preserves DIP settings");
    }
    for (const unsigned dual : {0x50, 0x60}) {
        auto image = vs_rom(dual);
        image.bytes[6] = 0x30;
        image.bytes[7] |= 0x60;
        require(!system.load_rom(image.bytes, error) && error.find("DualSystem") != std::string::npos &&
                system.dip_value() == 0xa7, "Truncated DualSystem fails before mapper setup and preserves the current machine");
    }
}

void test_vs_frame_timing() {
    using namespace nespole::nes;
    Nes nes;
    std::string error;
    const auto measure = [&](std::uint16_t mask_register, std::uint8_t mask) {
        auto& ppu = MapperBusTestAccess::ppu(nes);
        nes.run_frame();
        nes.run_frame();
        MapperBusTestAccess::write(nes, mask_register, mask);
        const auto advance = [&](std::uint64_t frames) {
            const auto end = ppu.frames + frames;
            while (ppu.frames < end) MapperBusTestAccess::tick_ppu(nes);
        };
        advance(1);
        const auto start = ppu.dots;
        advance(2);
        return ppu.dots - start;
    };
    constexpr auto two_frames = 2 * 89342;
    for (const unsigned type : {0, 2, 9}) {
        require(nes.load_rom(vs_rom(type).bytes, error) &&
                measure(type == 9 ? 0x2000 : 0x2001, 0x08) == two_frames,
                "RGB VS PPUs keep the full odd pre-render line while rendering");
    }
    auto home = vs_rom(0);
    home.bytes[7] &= ~1;
    require(nes.load_rom(home.bytes, error) && measure(0x2001, 0x08) == two_frames - 1,
            "Home NES skips one PPU dot every other frame while rendering");
    require(nes.load_rom(home.bytes, error) && measure(0x2001, 0) == two_frames,
            "Home NES only skips a dot when rendering is enabled");
}

void test_vs_protection_and_state() {
    using namespace nespole;
    using namespace nespole::nes;
    Nes nes;
    std::string error;
    const auto read = [&](std::uint16_t address) { return MapperBusTestAccess::read(nes, address); };
    require(nes.load_rom(vs_rom(0x10).bytes, error) && read(0x5e00) == 0 && read(0x5e01) == 0xff &&
            read(0x5e01) == 0xfd && read(0x5600) == 0 && read(0x5601) == 0xff,
            "RBI protection has its own sequence and reset/read mirror");
    require(nes.load_rom(vs_rom(0x20).bytes, error) && read(0x5e00) == 0 && read(0x5e01) == 0xff &&
            nes.peek(0x5e01) == 0xbf && nes.peek(0x5e01) == 0xbf, "TKO debugger reads do not advance protection");
    require(nes.set_dip(3), "Set VS DIP state");
    nes.set_arcade_input(ArcadeCoin2);
    MapperBusTestAccess::write(nes, 0x4016, 4);
    MapperBusTestAccess::write(nes, 0x4020, 1);
    const auto state = nes.save_state();
    nes.set_dip(0);
    nes.power();
    require(nes.load_state(state, error) && nes.vs_chr_bank() && nes.vs_coin_counter_line() &&
            nes.peek(0x4016) == 0x58 && read(0x5e01) == 0xbf, "NSP6 restores VS DIP, I/O and protection state");
    auto damaged = state;
    damaged[damaged.size() - 9] = 2;
    rehash_state(damaged);
    require(!nes.load_state(damaged, error) && nes.peek(0x5e01) == 0xb7 && nes.vs_chr_bank(),
            "Invalid VS state is rejected without changing the machine");
    auto legacy = state;
    legacy[3] = '5';
    legacy.erase(legacy.end() - 13, legacy.end() - 8);
    rehash_state(legacy);
    require(nes.load_state(legacy, error) && !nes.vs_chr_bank() && !nes.vs_coin_counter_line() &&
            nes.peek(0x4016) == 0x18 && read(0x5e01) == 0xff, "NSP5 restores without the VS extension");
    require(nes.load_rom(vs_rom(0x30).bytes, error) && nes.peek(0x54ff) == 5 && read(0x5678) == 0 &&
            read(0x54ff) == 5 && read(0x5678) == 1 && read(0x578f) == 0x89 && read(0x5567) == 0x37 &&
            read(0x54ff) == 5 && read(0x578f) == 0xd1 && read(0x5567) == 0x3e,
            "Super Xevious decodes four addresses and toggles on $54FF reads only");
    require(nes.load_rom(vs_rom(0x40).bytes, error) &&
            read_vs_pads(nes) == std::array<std::uint8_t, 2>{8, 8},
            "Ice Climber Japan forces serial bit three on both controller ports");
}

class TestSensor : public nespole::nes::Peripheral {
public:
    std::string_view name() const override { return "Test sensor"; }
    std::uint8_t peek() const { return value; }
    std::uint8_t read() { return value++; }
    std::uint8_t value{};

protected:
    void sync_state(nespole::nes::StateArchive& archive) override { archive.field(value); }
};

class ControlBoard : public nespole::nes::CloneableMapper<ControlBoard> {
    using CpuBusValue = nespole::nes::CpuBusValue;
    using PeripheralKind = nespole::nes::PeripheralKind;
    TestSensor sensor_;

public:
    using CloneableMapper::CloneableMapper;
    void power() override { sensor_.value = 0x20; }
    void reset() override { sensor_.value = 0x40; }
    unsigned dip_count() const override { return 3; }
    const nespole::nes::Peripheral* peripheral(PeripheralKind kind) const override {
        return kind == PeripheralKind::Sensor ? &sensor_ : nullptr;
    }
    CpuBusValue cpu_peek(std::uint16_t address, CpuBusValue mapped) const override {
        if (address == 0x5000) return {sensor_.peek(), 0xff};
        if (address == 0x5001) return {static_cast<std::uint8_t>(dip_value()), 0xff};
        return mapped;
    }
    CpuBusValue cpu_read(std::uint16_t address, CpuBusValue mapped) override {
        if (address == 0x5000) return {sensor_.read(), 0xff};
        return cpu_peek(address, mapped);
    }
};

void test_mapper_controls() {
    using namespace nespole;
    using namespace nespole::nes;
    Nes nes;
    System& system = nes;
    std::string error;
    const auto kind = PeripheralKind::Sensor;
    const auto no_controls = [&] {
        return system.dip_count() == 0 && system.dip_value() == 0 && !system.set_dip(0) && !nes.peripheral(kind);
    };
    require(no_controls(), "No controls are available without a cartridge");
    auto rom = cartridge();
    constexpr std::array<std::uint8_t, 3> program{0xad, 0x00, 0x50}; // LDA $5000
    std::copy(program.begin(), program.end(), rom.begin() + 16);
    require(system.load_rom(rom, error) && no_controls(), "NROM exposes no controls");
    MapperBusTestAccess::replace_mapper(nes, std::make_unique<ControlBoard>(RomHeader{}));
    require(system.dip_count() == 3 && system.dip_value() == 0 && system.set_dip(7) &&
            !system.set_dip(8) && system.dip_value() == 7 && nes.peek(0x5001) == 7,
            "DIP reads are live, and invalid values leave the setting intact");

    system.power();
    require(nes.peek(0x5000) == 0x20 && nes.peek(0x5001) == 7, "Power reaches the mapper and preserves DIP settings");
    system.reset();
    require(nes.peek(0x5000) == 0x40 && nes.peek(0x5001) == 7, "Warm reset reaches the separate mapper hook");
    const auto& view = std::as_const(nes);
    const auto* sensor = view.peripheral(kind);
    require(sensor && sensor->name() == "Test sensor" && !view.peripheral(PeripheralKind::Keyboard),
            "Peripheral lookup works on const machines and missing kinds return null");
    require(view.peek(0x5000) == 0x40 && view.debug_read(MemorySpace::Cpu, 0x5000) == 0x40,
            "Peeks never consume a peripheral read");
    nes.step(Step::Instruction);
    require(nes.debug_state().a == 0x40 && view.peek(0x5000) == 0x41, "CPU reads advance the peripheral");

    const auto saved = system.save_state();
    system.power();
    require(system.set_dip(3) && system.load_state(saved, error) &&
            view.peek(0x5001) == 7 && view.peek(0x5000) == 0x41 && system.save_state() == saved,
            "DIP and peripheral state round-trip together");

    constexpr auto controls_offset = 16 + 11 + 2048 + 4 + 8 + 8 + 8 + 6 + 8192;
    for (const auto offset : {0, 4, 5, 7}) {
        auto invalid = saved;
        ++invalid[controls_offset + offset];
        rehash_state(invalid);
        require(!system.load_state(invalid, error) && !error.empty() && system.save_state() == saved,
                "An invalid DIP value, peripheral kind, version or length rolls back the state");
    }
    auto legacy = saved;
    legacy[3] = '4';
    legacy.erase(legacy.begin() + controls_offset, legacy.begin() + controls_offset + 12);
    rehash_state(legacy);
    system.power();
    require(system.set_dip(3) && system.load_state(legacy, error) &&
            view.peek(0x5001) == 3 && view.peek(0x5000) == 0x20 && nes.debug_state().a == 0x40,
            "NSP4 restores machine state without changing unrecorded controls");
}

void test_cartridge_swap() {
    using namespace nespole;
    nes::Nes nes;
    System& system = nes;
    std::string error;
    auto rom = cartridge();
    require(!system.swap_cartridge({}, error) && !error.empty() && system.save_state().empty(),
            "A failed swap on an empty console leaves it empty");
    require(system.load_rom(rom, error), "Load the first cartridge");
    system.run_frame();
    require(system.debug_write(MemorySpace::Cpu, 3, 0x42) && system.debug_write(MemorySpace::Oam, 0, 0x34),
            "Seed console RAM and OAM before swapping");
    const auto before = system.debug_state();
    const auto saved = system.save_state();
    auto other = rom;
    other[4] = 2;
    other[6] = 0x20;
    other.resize(16 + 0x8000);
    other[16] = 0x90;
    other[16 + 0x4000] = 0x91;
    auto unsupported = other;
    unsupported[6] = 0xf0;
    unsupported[7] = 0xf8;
    unsupported[8] = 0x0f;
    require(!system.swap_cartridge(unsupported, error) && !error.empty() && system.save_state() == saved,
            "A failed swap preserves the old cartridge and machine state");
    require(system.swap_cartridge(other, error) && error.empty() && system.mapper() == 2 &&
            system.peek(0x8000) == 0x90 && system.peek(0xc000) == 0x91,
            "A successful swap installs the new cartridge at its power-on banks");
    const auto after = system.debug_state();
    require(after.pc == before.pc && after.a == before.a && after.sp == before.sp &&
            after.cycles == before.cycles && after.frames == before.frames && after.dot == before.dot &&
            system.peek(3) == 0x42 && system.debug_read(MemorySpace::Oam, 0) == 0x34,
            "Hot swap does not power-cycle the console");
    require(!system.load_state(saved, error), "States from the removed cartridge no longer match");
}

void test_mapper_registry() {
    using namespace nespole::nes;
    constexpr std::array expected{
        MapperKey{0, 0}, MapperKey{1, 0}, MapperKey{1, 1}, MapperKey{1, 5},
        MapperKey{2, 0}, MapperKey{2, 1}, MapperKey{2, 2},
        MapperKey{3, 0}, MapperKey{3, 1}, MapperKey{3, 2}, MapperKey{4, 0}, MapperKey{4, 1},
        MapperKey{7, 0}, MapperKey{7, 1}, MapperKey{7, 2}, MapperKey{9, 0}, MapperKey{10, 0},
        MapperKey{66, 0}, MapperKey{66, 2},
    };
    for (const auto& entry : mapper_registry())
        require(find_mapper(entry.key) == &entry, "Mapper registration keys are unique");
    RomHeader header{.format = RomFormat::Nes2, .prg_rom_size = 0x8000};
    std::string error;
    for (auto key : expected) {
        const auto* entry = find_mapper(key);
        require(entry && !entry->name.empty() && entry->factory, "Every migrated key has metadata and a factory");
        header.mapper = key.mapper;
        header.submapper = key.submapper;
        require(create_mapper(header, error) != nullptr && error.empty(), "Every migrated key can be constructed");
    }

    header.mapper = 0xabc;
    header.submapper = 14;
    require(!find_mapper({0xabc, 14}) && !create_mapper(header, error) &&
            error == "Unsupported NES mapper 2748 submapper 14", "An unknown mapper reports both ID components");
    header.mapper = 2;
    require(!find_mapper({2, 14}) && !create_mapper(header, error) &&
            error == "Unsupported NES mapper 2 submapper 14", "An unknown NES 2.0 submapper does not use submapper 0");
    header.format = RomFormat::INes;
    require(create_mapper(header, error) != nullptr && error.empty(), "Legacy iNES selects submapper 0");

    auto rom = cartridge();
    rom[4] = 2;
    rom[6] = 0x20;
    rom[7] = 8;
    rom.resize(16 + 2 * 0x4000);
    rom[16] = 0;
    rom[16 + 0x4000] = 0x42;
    Cartridge cart;
    for (unsigned sub : {0u, 1u, 2u}) {
        rom[8] = sub << 4;
        require(cart.load(rom, error), "Load each UxROM submapper");
        cart.write_cpu(0x8000, 1, 0);
        require(cart.peek_cpu(0x8000).resolve(0xff) == (sub == 2 ? 0 : 0x42),
                "Only the registered bus-conflict variant masks the bank write");
    }
    rom[8] = 0xf0;
    require(!cart.load(rom, error) && error == "Unsupported NES mapper 2 submapper 15" &&
            cart.peek_cpu(0xc000).resolve(0xff) == 0x42, "Reject the unsupported variant without replacing the loaded board");
}

void test_memory_windows() {
    using namespace nespole::nes;
    CartridgeMemory memory;
    constexpr auto eeprom = MemoryRegion::Board;
    constexpr auto exram = static_cast<MemoryRegion>(0x101);
    constexpr auto flash = static_cast<MemoryRegion>(0x102);
    require(memory.add_board_region(eeprom, 384, true) && memory.add_board_region(exram, 1024, false) &&
            memory.add_board_region(flash, 512, true) && !memory.add_board_region(eeprom, 1, true),
            "Board memory supports separately sized persistent and volatile regions with unique IDs");
    constexpr BankWindow bank{eeprom, 0x5050, 128, 2, 128, MemoryAccess::ReadWrite};
    require(memory.write(bank.map(0x5051), 0x12) && memory.bytes(eeprom)[257] == 0x12 &&
            !memory.write(bank.map(0x50d0), 0xff) && memory.read(bank.map(0x504f), 0xcc) == 0xcc,
            "An unaligned bank window uses its base and leaves unmapped addresses on open bus");
    constexpr BankWindow small{flash, 0x7000, 96, 1, 96, MemoryAccess::Write};
    require(memory.write(small.map(0x7020), 0x34) && memory.bytes(flash)[128] == 0x34 &&
            memory.read(small.map(0x7020), 0xcc) == 0xcc, "Bank granularity is independent of read/write permissions");
    constexpr MemoryMapping attribute{MemoryRegion::Fill, 0xaa};
    constexpr MemoryMapping tile{exram, 0x18, MemoryAccess::ReadWrite};
    require(memory.read(attribute, 0) == 0xaa && !memory.write(attribute, 0) &&
            memory.write(tile, 0x56) && memory.read(tile, 0) == 0x56,
            "A nametable may map tile bytes to board RAM and synthesize attribute bytes");
    const auto file = memory.save_battery();
    require(file.size() == 8 + 8 + 384 + 8 + 512 + 8 && file.size() == memory.battery_file_size(),
            "Versioned battery size includes only persistent regions and metadata");
    require(memory.write(bank.map(0x5051), 1) && memory.write(small.map(0x7020), 2) && memory.write(tile, 3),
            "Change all memory before reloading");
    auto damaged = file;
    ++damaged[8 + 8 + 384 + 4];
    std::uint64_t hash = 14695981039346656037ull;
    for (auto byte : std::span(damaged).first(damaged.size() - 8)) hash = (hash ^ byte) * 1099511628211ull;
    for (unsigned i = 0; i < 8; ++i) damaged[damaged.size() - 8 + i] = hash >> (i * 8);
    require(!memory.load_battery(damaged) && memory.bytes(eeprom)[257] == 1 && memory.bytes(flash)[128] == 2,
            "A structurally invalid second record rolls back even a valid first record");
    require(memory.load_battery(file) && memory.bytes(eeprom)[257] == 0x12 &&
            memory.bytes(flash)[128] == 0x34 && memory.read(tile, 0) == 3,
            "Persistent board memory restores without touching volatile data");
}

void test_legacy_chr_state() {
    using namespace nespole;
    using namespace nespole::nes;
    auto rom = cartridge();
    rom[7] = 8;
    rom[11] = 7;
    Nes nes;
    std::string error;
    require(nes.load_rom(rom, error) && nes.debug_write(MemorySpace::Ppu, 0, 0x11) &&
            nes.debug_write(MemorySpace::Ppu, 0x1fff, 0x22), "Make a legacy 8 KiB CHR pattern image");
    auto legacy = nes.save_state();
    legacy[3] = '3';
    rom[11] = 0x21;
    require(nes.load_rom(rom, error), "Load the small CHR RAM/NVRAM cartridge");
    const auto state = nes.save_state();
    std::copy_n(state.begin() + 4, 8, legacy.begin() + 4);
    std::uint64_t hash = 14695981039346656037ull;
    for (auto byte : std::span(legacy).first(legacy.size() - 8)) hash = (hash ^ byte) * 1099511628211ull;
    for (unsigned i = 0; i < 8; ++i) legacy[legacy.size() - 8 + i] = hash >> (i * 8);
    require(nes.load_state(legacy, error) && nes.debug_read(MemorySpace::Ppu, 0) == 0x11 &&
            nes.debug_read(MemorySpace::Ppu, 0x1fff) == 0x22,
            "NSP3 restores writable pattern bytes beyond the small NES 2.0 CHR declaration");
    const auto upgraded = nes.save_state();
    require(nes.debug_write(MemorySpace::Ppu, 0x1fff, 0x33) && nes.load_state(upgraded, error) &&
            nes.debug_read(MemorySpace::Ppu, 0x1fff) == 0x22, "NSP4 retains the restored pattern bytes");
}

void test_cartridge_memory() {
    using namespace nespole;
    using namespace nespole::nes;
    auto rom = cartridge();
    rom[6] = 0x0a;
    rom[7] = 8;
    rom[10] = 0x12; // 128 bytes PRG NVRAM and 256 bytes PRG RAM
    rom[11] = 0x21; // 256 bytes CHR NVRAM and 128 bytes CHR RAM
    Nes nes;
    std::string error;
    require(nes.load_rom(rom, error) && nes.battery_ram().size() == 128, "Load exact-size NES 2.0 memory regions");
    require(nes.debug_write(MemorySpace::Cpu, 0x6000, 0x11) &&
            nes.debug_write(MemorySpace::Cpu, 0x6080, 0x22) &&
            nes.debug_write(MemorySpace::Ppu, 0, 0x33) && nes.debug_write(MemorySpace::Ppu, 128, 0x44) &&
            nes.peek(0x6180) == 0x11 && nes.debug_read(MemorySpace::Ppu, 384) == 0,
            "Declared RAM stays distinct from NVRAM and the historic 8 KiB pattern backing");
    for (unsigned page = 0; page < 4; ++page)
        require(nes.debug_write(MemorySpace::Ppu, 0x23cf + page * 1024, page + 1), "Write four nametable pages");
    for (unsigned page = 0; page < 4; ++page)
        require(nes.debug_read(MemorySpace::Ppu, 0x23cf + page * 1024) == page + 1,
                "Four-screen routing keeps CIRAM and cartridge VRAM pages distinct");
    require(nes.debug_read(MemorySpace::Ppu, 0x3bcf) == 3, "The $3000 mirror routes to cartridge VRAM too");
    const auto file = nes.save_battery_file();
    require(file.size() == 416 && file.size() == nes.battery_file_size(), "Only NVRAM regions enter the battery file");
    const auto state = nes.save_state();
    nes.power();
    require(nes.debug_read(MemorySpace::Ppu, 0x2bcf) == 0, "Power clears cartridge nametable VRAM with CIRAM");
    require(nes.load_state(state, error) && nes.debug_read(MemorySpace::Ppu, 0x2bcf) == 3,
            "Save states restore board VRAM alongside CIRAM");
    require(nes.load_rom(rom, error) && nes.load_battery_file(file) &&
            nes.peek(0x6000) == 0x11 && nes.peek(0x6080) == 0 &&
            nes.debug_read(MemorySpace::Ppu, 128) == 0x44 && nes.debug_read(MemorySpace::Ppu, 0) == 0,
            "Battery restore loads PRG and CHR NVRAM without restoring volatile RAM");
    const std::vector<std::uint8_t> raw(128, 0x55);
    require(nes.load_battery_file(raw) && nes.peek(0x6000) == 0x55 &&
            nes.debug_read(MemorySpace::Ppu, 128) == 0x44, "Legacy raw PRG saves still load without replacing CHR NVRAM");
    require(!nes.load_battery_file(std::span(file).first(file.size() - 1)) && nes.peek(0x6000) == 0x55,
            "Truncated battery files leave live memory unchanged");
    auto raw_with_signature = raw;
    constexpr std::array<std::uint8_t, 4> signature{'N', 'S', 'V', '1'};
    std::copy(signature.begin(), signature.end(), raw_with_signature.begin());
    require(nes.load_battery_file(raw_with_signature) && nes.peek(0x6000) == 'N' && nes.peek(0x6003) == '1' &&
            nes.debug_read(MemorySpace::Ppu, 128) == 0x44,
            "Exact-size raw SRAM may start with the versioned battery signature");

    rom[5] = 1;
    rom[10] = 0;
    rom.resize(rom.size() + 8192, 0x66);
    require(nes.load_rom(rom, error) && nes.battery_ram().empty() && nes.battery_file_size() == 280 &&
            nes.debug_read(MemorySpace::Ppu, 128) == 0x66 && !nes.debug_write(MemorySpace::Ppu, 128, 0xff),
            "CHR ROM coexists with independently persistent CHR NVRAM and is read-only by default");

    Cartridge mmc3;
    rom[6] = 0x40;
    rom[10] = 7;
    require(mmc3.load(rom, error), "Load MMC3 WRAM fixture");
    mmc3.write_cpu(0x6000, 0x77, 0);
    mmc3.write_cpu(0xa001, 0xc0, 1);
    mmc3.write_cpu(0x6000, 0xff, 2);
    require(mmc3.read_cpu(0x6000).resolve(0xaa) == 0x77, "MMC3 write protection does not block reads");
    mmc3.write_cpu(0xa001, 0, 3);
    mmc3.write_cpu(0x6000, 0xff, 4);
    require(mmc3.read_cpu(0x6000).mask == 0, "Disabled WRAM leaves the CPU bus undriven");
    mmc3.write_cpu(0xa001, 0x80, 5);
    require(mmc3.read_cpu(0x6000).resolve(0xaa) == 0x77, "Writes while disabled have no effect");
}

void test_mmc1_submappers() {
    using namespace nespole::nes;
    Cartridge cart;
    std::string error;
    std::uint64_t cycle{};
    const auto serial = [&](std::uint16_t reg, unsigned value) {
        for (unsigned i = 0; i < 5; ++i) {
            cart.write_cpu(reg, (value >> i) & 1, cycle);
            cycle += 2;
        }
    };

    auto rom = cartridge();
    rom[4] = 32;
    rom[6] = 0x10;
    rom[7] = 8;
    rom[8] = 0x10;
    rom[11] = 7;
    rom.resize(16 + 32 * 0x4000);
    for (unsigned bank = 0; bank < 32; ++bank) rom[16 + bank * 0x4000] = bank;
    require(cart.load(rom, error), "Load NES 2.0 MMC1 submapper 1 (SUROM)");
    serial(0xe000, 5);
    serial(0xa000, 16);
    require(cart.peek_cpu(0x8000).value == 21 && cart.peek_cpu(0xc000).value == 31,
            "SUROM submapper uses the existing MMC1 outer bank");

    rom = cartridge();
    rom[4] = 2;
    rom[5] = 2;
    rom[6] = 0x10;
    rom[7] = 8;
    rom[8] = 0x50;
    rom.resize(16 + 2 * 0x4000 + 2 * 0x2000);
    rom[16] = 0;
    rom[16 + 0x4000] = 1;
    rom[16 + 2 * 0x4000 + 0x2000] = 0x42;
    require(cart.load(rom, error), "Load NES 2.0 MMC1 submapper 5 (fixed 32 KiB PRG)");
    serial(0xe000, 1);
    require(cart.peek_cpu(0x8000).value == 0 && cart.peek_cpu(0xc000).value == 1,
            "Fixed-PRG MMC1 ignores the PRG bank register");
    serial(0xa000, 2);
    require(cart.read_chr(0) == 0x42, "Fixed-PRG MMC1 still banks CHR");
}

void test_mapper_snapshots() {
    using namespace nespole;
    auto rom = cartridge();
    rom[4] = 2;
    rom[6] = 0x22;
    rom.resize(16 + 2 * 0x4000);
    const std::array<std::uint8_t, 6> program{0xa9, 1, 0x8d, 0, 0x80, 0x02};
    for (unsigned bank = 0; bank < 2; ++bank) {
        const auto start = rom.begin() + 16 + bank * 0x4000;
        std::copy(program.begin(), program.end(), start);
        start[0x100] = bank;
        start[0x3ffd] = 0x80;
    }
    nes::Nes nes;
    std::string error;
    require(nes.load_rom(rom, error) && nes.peek(0x8100) == 0, "UxROM starts on bank zero");
    nes.step(Step::Instruction);
    nes.step(Step::Instruction);
    require(nes.peek(0x8100) == 1 && nes.debug_write(MemorySpace::Cpu, 0x6000, 0x42),
            "Bank and battery RAM differ from power-on state");
    const auto saved = nes.save_state();
    nes.power();
    require(nes.peek(0x8100) == 0 && nes.debug_write(MemorySpace::Cpu, 0x6000, 0x99),
            "Power resets the mapper without clearing battery RAM");
    const auto changed = nes.save_state();

    constexpr auto mapper_offset = 16 + 11 + 2048 + 4 + 8 + 8 + 8 + 8192;
    constexpr auto mapper_length = 2;
    constexpr auto mapper_data = 2 + 4;
    const auto rehash = [](auto& bytes) {
        std::uint64_t hash = 14695981039346656037ull;
        for (auto byte : std::span(bytes).first(bytes.size() - 8)) hash = (hash ^ byte) * 1099511628211ull;
        for (unsigned i = 0; i < 8; ++i)
            bytes[bytes.size() - 8 + i] = static_cast<std::uint8_t>(hash >> (i * 8));
    };
    for (auto offset : {0, mapper_length}) {
        auto invalid = saved;
        ++invalid[mapper_offset + offset];
        rehash(invalid);
        require(!nes.load_state(invalid, error) && nes.save_state() == changed,
                "An invalid mapper version or record length rolls back the entire load");
    }
    require(nes.load_state(saved, error) && nes.peek(0x8100) == 1 && nes.battery_ram().front() == 0x42,
            "The mapper snapshot restores both the active bank and battery RAM");

    // NSP2 used one fixed, 84-byte register block for every mapper.
    std::array<std::uint8_t, 84> legacy_registers{};
    legacy_registers[4] = 1; // UxROM bank
    legacy_registers[12] = 0x10; // MMC1 shift register
    legacy_registers[16] = 0x0c; // MMC1 control
    std::fill_n(legacy_registers.begin() + 52, 8, 0xff);
    legacy_registers[52] = 0xfe;
    legacy_registers[70] = legacy_registers[71] = 1; // CHR latch 1, PRG RAM enabled
    auto legacy = saved;
    legacy[3] = '2';
    const auto start = legacy.begin() + mapper_offset;
    legacy.erase(start, start + mapper_data + 4);
    legacy.insert(legacy.begin() + mapper_offset, legacy_registers.begin(), legacy_registers.end());
    rehash(legacy);
    nes.power();
    require(nes.load_state(legacy, error) && nes.save_state() == saved,
            "Legacy NSP2 restores the same UxROM state as NSP3");
}

void test_rom_headers() {
    using namespace nespole::nes;
    auto rom = cartridge();
    const auto check_error = [&](std::span<const std::uint8_t> image, RomHeaderError error, const char* reason) {
        const auto parsed = parse_rom_header(image);
        require(std::get_if<RomHeaderError>(&parsed) && std::get<RomHeaderError>(parsed) == error, reason);
    };
    const auto parse = [&] {
        const auto parsed = parse_rom_header(rom);
        const auto* header = std::get_if<RomHeader>(&parsed);
        require(header != nullptr, "Expected a valid ROM header");
        return *header;
    };
    check_error(std::span(rom).first(15), RomHeaderError::TruncatedHeader, "Short header is rejected");
    rom[3] = 0;
    check_error(rom, RomHeaderError::BadMagic, "Bad magic is rejected");
    rom[3] = 0x1a;
    rom[6] = 0x2b;
    rom[7] = 0x41;
    rom[8] = 2;
    rom[9] = 1;
    const auto ines = parse();
    require(ines.format == RomFormat::INes && ines.mapper == 66 && ines.submapper == 0 &&
            ines.prg_rom_size == 16384 && ines.chr_rom_size == 0 && ines.prg_rom_offset() == 16 &&
            ines.chr_ram_size == 8192 && ines.prg_ram_size == 0 && ines.prg_nvram_size == 16384 &&
            ines.battery && ines.console == RomConsole::VsSystem && ines.timing == RomTiming::Pal &&
            ines.nametable_layout == NametableLayout::FourScreen && ines.nametable_vertical_bit,
            "Clean iNES header preserves mapper, layout, battery, and TV system");

    rom[15] = 1;
    require(parse().format == RomFormat::ArchaicINes && parse().mapper == 2,
            "Reserved legacy tail bytes invalidate the upper mapper nibble");
    const std::array<std::uint8_t, 9> diskdude{'D', 'i', 's', 'k', 'D', 'u', 'd', 'e', '!'};
    std::copy(diskdude.begin(), diskdude.end(), rom.begin() + 7);
    const auto dirty = parse();
    require(dirty.format == RomFormat::ArchaicINes && dirty.mapper == 2 && dirty.submapper == 0 &&
            dirty.prg_nvram_size == 0 && dirty.console == RomConsole::NesFamicom &&
            dirty.timing == RomTiming::Ntsc, "DiskDude signature is ignored");
    Cartridge cart;
    std::string error;
    require(cart.load(rom, error), "Cartridge must use the corrected mapper for dirty iNES");

    rom = cartridge();
    rom[6] = 0xcf;
    rom[7] = 0xb9;
    rom[8] = 0xea;
    rom[9] = 0x11;
    rom[10] = 0x71;
    rom[11] = 0x20;
    rom[12] = 0xff;
    rom[13] = 0x52;
    rom[14] = 0xfe;
    rom[15] = 0xd2;
    const auto prg_size = 257 * 16384;
    const auto chr_size = 256 * 8192;
    rom.resize(528 + prg_size + chr_size + 2);
    const auto nes2 = parse();
    require(nes2.format == RomFormat::Nes2 && nes2.mapper == 0xabc && nes2.submapper == 14 &&
            nes2.trainer && nes2.prg_rom_offset() == 528 && nes2.battery &&
            nes2.prg_rom_size == prg_size && nes2.chr_rom_size == chr_size &&
            nes2.nametable_layout == NametableLayout::Alternative && nes2.nametable_vertical_bit,
            "NES 2.0 preserves 12+4 mapper bits, trainer, linear sizes, and layout");
    require(nes2.console == RomConsole::VsSystem && nes2.timing == RomTiming::Dendy &&
            nes2.vs_ppu_type == 2 && nes2.vs_hardware_type == 5 && nes2.extended_console_type == 0 &&
            nes2.misc_rom_count == 2 && nes2.default_expansion_device == 0x12,
            "NES 2.0 preserves console, timing, Vs. hardware, and peripheral metadata");
    require(nes2.prg_ram_size == 128 && nes2.prg_nvram_size == 8192 &&
            nes2.chr_ram_size == 0 && nes2.chr_nvram_size == 256,
            "NES 2.0 RAM and NVRAM descriptors are independent, even with CHR ROM");
    rom[6] &= 0xf7;
    rom[7] = 0xbb;
    rom[12] = 2;
    const auto extended = parse();
    require(extended.console == RomConsole::Extended && extended.extended_console_type == 2 &&
            extended.vs_ppu_type == 0 && extended.vs_hardware_type == 0 &&
            extended.timing == RomTiming::MultiRegion && extended.nametable_layout == NametableLayout::Vertical,
            "Extended console interprets byte 13 independently from Vs. System");
    rom[7] = 0xba;
    require(parse().console == RomConsole::PlayChoice10, "PlayChoice-10 has its own console type");
    check_error(std::span(rom).first(527), RomHeaderError::TruncatedPayload, "Short trainer is rejected");
    check_error(std::span(rom).first(528 + prg_size - 1), RomHeaderError::TruncatedPayload,
                "Short PRG ROM is rejected");
    check_error(std::span(rom).first(528 + prg_size + chr_size - 1), RomHeaderError::TruncatedPayload,
                "Short CHR ROM is rejected");

    rom = cartridge();
    rom[7] = 8;
    rom[4] = (11 << 2) | 1;
    rom[5] = (8 << 2) | 2;
    rom[9] = 0xff;
    rom.resize(16 + 6144 + 1280);
    const auto exponent = parse();
    require(exponent.prg_rom_size == 6144 && exponent.chr_rom_size == 1280 &&
            exponent.nametable_layout == NametableLayout::Horizontal,
            "Exponent sizes are decoded to exact bytes without cartridge bank constraints");
    require(!cart.load(rom, error), "Cartridge still requires PRG banks to be multiples of 8 KiB");
    rom[4] = 0xff;
    check_error(rom, RomHeaderError::Oversize, "Exponent multiplication overflow is rejected");
    rom[4] = rom[5] = (std::numeric_limits<std::size_t>::digits - 1) << 2;
    check_error(rom, RomHeaderError::Oversize, "Overflow adding PRG and CHR sizes is rejected");
}

class BusProbe : public nespole::nes::CloneableMapper<BusProbe> {
public:
    using CloneableMapper::CloneableMapper;

    nespole::nes::CpuBusValue cpu_peek(std::uint16_t a, nespole::nes::CpuBusValue mapped) const override {
        return a == 0x5000 ? nespole::nes::CpuBusValue{expansion, 0x0f} : mapped;
    }

    nespole::nes::CpuBusValue cpu_read(std::uint16_t a, nespole::nes::CpuBusValue mapped) override {
        if (a == 0xc000) ++dmc_reads;
        const auto result = cpu_peek(a, mapped);
        if (a == 0x5000) ++expansion;
        return result;
    }

    bool cpu_write(std::uint16_t a, std::uint8_t value, std::uint64_t) override {
        if (a == 0x5000) expansion_write = value;
        if (a == 0x2004) ++oam_writes;
        return a == 0x5000;
    }

    void clock_m2(std::uint64_t cycle) override {
        require(cycle == next_cycle++, "The mapper must see each M2 cycle in order");
    }
    void ppu_bus(const nespole::nes::PpuBusEvent& event) override { ppu_events.push_back(event); }
    void chr_read(std::uint16_t) override { ++chr_reads; }

    std::uint64_t next_cycle{};
    unsigned dmc_reads{}, oam_writes{}, chr_reads{};
    std::uint8_t expansion{3}, expansion_write{};
    std::vector<nespole::nes::PpuBusEvent> ppu_events;
};

void test_mapper_cpu_bus() {
    using namespace nespole;
    auto rom = cartridge();
    constexpr std::uint8_t program[]{
        0xa9,0xa0, 0x8d,0x00,0x50,                    // Write expansion register and seed open bus.
        0xad,0x00,0x50, 0x85,0x00, 0xad,0x00,0x50, 0x85,0x01,
        0xa9,0x80, 0x8d,0x14,0x40, 0xea,             // OAM DMA from $8000.
        0xa9,0x00, 0x8d,0x12,0x40, 0x8d,0x13,0x40,   // DMC sample at $C000, one byte.
        0xa9,0x10, 0x8d,0x15,0x40, 0x4c,0x22,0x80,   // Enable DMC and wait in place.
    };
    std::copy(std::begin(program), std::end(program), rom.begin() + 16);
    nes::Nes machine;
    std::string error;
    require(machine.load_rom(rom, error), "Load mapper CPU bus fixture");
    auto board = std::make_unique<BusProbe>(nes::RomHeader{});
    auto& probe = *board;
    probe.next_cycle = machine.debug_state().cycles;
    nes::MapperBusTestAccess::replace_mapper(machine, std::move(board));
    machine.set_cycle_hook([&](auto cycle, auto, auto) {
        require(probe.next_cycle == cycle + 1, "Cycle tracing samples after the mapper's M2 tick");
    });
    const auto step = [&] { machine.step(Step::Instruction); };
    step();
    step();
    require(probe.expansion_write == 0xa0 && machine.peek(0x5000) == 0xa3 &&
            machine.peek(0x5000) == 0xa3 && probe.expansion == 3,
            "Expansion writes reach the board; peeks merge driven bits without read side effects");
    for (int i = 0; i < 6; ++i) step();
    require(machine.peek(0x00) == 0x53 && machine.peek(0x01) == 0x54 && probe.expansion == 5,
            "Real CPU reads trigger side effects once and leave undriven bits on open bus");
    const auto before_dma = probe.next_cycle;
    step();
    require(probe.oam_writes == 256 && machine.debug_read(MemorySpace::Oam, 0) == program[0] &&
            probe.next_cycle - before_dma >= 515 && probe.next_cycle - before_dma <= 516,
            "OAM DMA preserves the transfer and clocks M2 on halt, alignment, get and put cycles");
    for (int i = 0; i < 20; ++i) step();
    require(probe.dmc_reads == 1 && probe.next_cycle == machine.debug_state().cycles,
            "DMC DMA reads the mapper and clocks M2 without gaps");
}

class DacProbe final : public nespole::nes::CloneableMapper<DacProbe> {
public:
    DacProbe(nespole::nes::ExpansionAudioLevel level)
        : CloneableMapper(nespole::nes::RomHeader{}), level_(level) {}
    bool cpu_write(std::uint16_t address, std::uint8_t value, std::uint64_t) override {
        if (address == 0x5000) dac_ = value & 15;
        return false;
    }
    void clock_m2(std::uint64_t) override { ++m2_; }
    // A square wave at M2/128 makes the output depend on the board's clock phase.
    float audio() const override { return level_.apply((m2_ & 64) ? dac_ / 15.f : 0.f); }

private:
    std::uint16_t state_version() const override { return 1; }
    void sync_state(nespole::nes::StateArchive& archive) override { archive.fields(m2_, dac_); }

    nespole::nes::ExpansionAudioLevel level_;
    std::uint64_t m2_{};
    unsigned dac_{};
};

void test_expansion_audio() {
    using namespace nespole;
    auto rom = cartridge();
    constexpr std::uint8_t program[]{
        0xa9,0x0f, 0x8d,0x00,0x50,  // Full-scale DAC write.
        0x4c,0x05,0x80,             // Loop without touching the APU.
    };
    std::copy(std::begin(program), std::end(program), rom.begin() + 16);
    const auto run = [&](std::optional<nes::ExpansionAudioLevel> level, std::uint8_t mute = 0) {
        auto machine = std::make_unique<nes::Nes>();
        std::string error;
        require(machine->load_rom(rom, error), "Load expansion audio fixture");
        if (level) nes::MapperBusTestAccess::replace_mapper(*machine, std::make_unique<DacProbe>(*level));
        machine->set_audio_mute(mute);
        return machine;
    };
    const auto frames = [](nes::Nes& machine, int count) {
        std::vector<float> samples;
        for (int i = 0; i < count; ++i) {
            machine.run_frame();
            samples.insert(samples.end(), machine.audio_samples().begin(), machine.audio_samples().end());
        }
        return samples;
    };
    const auto native = frames(*run(std::nullopt), 3);
    require(frames(*run(nes::ExpansionAudioLevel{}), 3) == native, "Boards without output leave native audio intact");

    const auto unit = 95.88f / (8128.0f / 15 + 100);
    const auto first_step = [&](nes::ExpansionAudioLevel level) {
        const auto samples = frames(*run(level), 3);
        const auto [step, base] = std::ranges::mismatch(samples, native);
        require(step != samples.end(), "Expansion output reaches the mix");
        return *step - *base;
    };
    require(std::abs(first_step(nes::expansion_audio::fds) - 0.996f * 2.4f * unit) < 1e-5f,
            "Full-scale FDS mixes at 2.4 APU pulses before the high-pass filter");
    require(std::abs(first_step(nes::expansion_audio::vrc6) + 0.996f * unit) < 1e-5f,
            "VRC6 mixes one pulse with inverted polarity");
    require(std::abs(nes::expansion_audio::namco163(20).gain - 10) < 1e-5f, "Namco 163 gain follows its dB level");

    require(frames(*run(nes::expansion_audio::fds, nes::Apu::expansion_mute), 3) == native,
            "Expansion mute removes only the cartridge signal");
    constexpr std::uint8_t native_mute = nes::Apu::expansion_mute - 1;
    require(frames(*run(nes::expansion_audio::fds, native_mute), 3) != frames(*run(std::nullopt, native_mute), 3),
            "Native channel mutes leave expansion audio playing");

    auto machine = run(nes::expansion_audio::fds);
    frames(*machine, 2);
    machine->step(Step::Instruction);
    const auto state = machine->save_state();
    const auto continued = frames(*machine, 3);
    std::string error;
    require(machine->load_state(state, error) && frames(*machine, 3) == continued,
            "Restore keeps the expansion clock and resampler phase");
}

void test_mapper_ppu_bus() {
    using namespace nespole::nes;
    Cartridge cart;
    std::string error;
    auto rom = cartridge();
    require(cart.load(rom, error), "Load mapper PPU bus fixture");
    auto board = std::make_unique<BusProbe>(RomHeader{});
    auto& probe = *board;
    MapperBusTestAccess::replace_mapper(cart, std::move(board));
    Ppu ppu;
    ppu.dots = 88974;
    ppu.scanline = 241;
    ppu.write(cart, 6, 0x0f);
    ppu.write(cart, 6, 0xd8);
    for (int i = 0; i < 3; ++i) ppu.tick(cart);
    require(probe.ppu_events.size() == 1 && probe.ppu_events[0].address == 0x0fd8 &&
            probe.ppu_events[0].phase == PpuBusPhase::Address && probe.chr_reads == 0,
            "PPUADDR drives pins without a CHR read");
    ppu.peek(7);
    require(probe.ppu_events.size() == 1, "PPU peek does not generate a bus event");
    ppu.read(7);
    for (int i = 0; i < 4; ++i) ppu.tick(cart);
    require(probe.ppu_events.size() == 2 && probe.ppu_events[1].fetch == PpuFetch::CpuData &&
            probe.ppu_events[1].phase == PpuBusPhase::Address && probe.chr_reads == 0,
            "PPUDATA announces the address phase before the actual CHR read");
    ppu.tick(cart);
    require(probe.ppu_events.size() == 4, "PPUDATA reads once and then exposes the incremented address");
    const auto& read = probe.ppu_events[2];
    require(read.address == 0x0fd8 && read.phase == PpuBusPhase::Read && read.fetch == PpuFetch::CpuData &&
            read.dots == 88982 && read.scanline == 241 && read.dot == 7 && probe.chr_reads == 1,
            "PPUDATA reports one real CHR read with the exact PPU coordinates");
    ppu.write(cart, 7, 0x42);
    require(probe.ppu_events.size() == 6 && probe.ppu_events[4].phase == PpuBusPhase::Write &&
            probe.ppu_events[4].address == 0x0fd9 &&
            probe.ppu_events[4].fetch == PpuFetch::CpuData && probe.chr_reads == 1,
            "PPUDATA writes have a distinct strobe and do not trigger the read latch");

    probe.ppu_events.clear();
    ppu.write(cart, 1, 0x18);
    for (int i = 0; i < 3; ++i) ppu.tick(cart);
    ppu.scanline = ppu.dot = 0;
    for (int i = 0; i <= 338; ++i) ppu.tick(cart);
    const auto events_at = [&](int dot, PpuFetch fetch) {
        return std::any_of(probe.ppu_events.begin(), probe.ppu_events.end(), [&](const auto& event) {
            return event.dot == dot && event.phase == PpuBusPhase::Address && event.fetch == fetch;
        }) && std::any_of(probe.ppu_events.begin(), probe.ppu_events.end(), [&](const auto& event) {
            return event.dot == dot + 1 && event.phase == PpuBusPhase::Read && event.fetch == fetch;
        });
    };
    require(events_at(1, PpuFetch::BackgroundNametable) && events_at(3, PpuFetch::BackgroundAttribute) &&
            events_at(5, PpuFetch::BackgroundPattern) && events_at(257, PpuFetch::SpriteDummy) &&
            events_at(261, PpuFetch::SpritePattern) && events_at(337, PpuFetch::DummyNametable),
            "Rendering reports the fetch kind on both the address dot and the following read dot");

    probe.ppu_events.clear();
    ppu.dot = 340;
    ppu.read(7);
    for (int i = 0; i < 5; ++i) ppu.tick(cart);
    require(probe.ppu_events.size() >= 2, "Overlapping reads must report both bus phases");
    const auto& overlap_read = probe.ppu_events.back();
    const auto& overlap_address = probe.ppu_events[probe.ppu_events.size() - 2];
    require(overlap_address.dot == 3 && overlap_address.phase == PpuBusPhase::Address &&
            overlap_address.fetch == PpuFetch::BackgroundAttribute && overlap_read.dot == 3 &&
            overlap_read.phase == PpuBusPhase::Read && overlap_read.fetch == PpuFetch::CpuData &&
            (overlap_read.address & 0xff) == 0 && overlap_address.address == overlap_read.address,
            "When PPUDATA overlaps the attribute address phase, both events use the latched low byte");
}

void test_mmc3_irq_timing() {
    using namespace nespole::nes;
    auto rom = cartridge();
    rom[6] = 0x40;
    Cartridge cart;
    std::string error;
    require(cart.load(rom, error), "Load MMC3 IRQ timing fixture");
    cart.write_cpu(0xc000, 1, 0);
    cart.write_cpu(0xc001, 0, 1);
    cart.write_cpu(0xe001, 0, 2);
    Ppu ppu;
    ppu.dots = 88974;
    ppu.scanline = 0;
    ppu.write(cart, 0, 0x08);  // Sprite pattern table high, background pattern table low.
    ppu.write(cart, 1, 0x18);
    while (ppu.scanline == 0 || ppu.dot < 261) {
        ppu.tick(cart);
        if (ppu.dots % 3 == 0) cart.clock_m2(ppu.dots / 3);
        require(!cart.irq(), "Short A12 pulses between sprite fetches must not clock MMC3 IRQ");
    }
    ppu.tick(cart);
    require(cart.irq(), "MMC3 IRQ asserts on the second qualified sprite A12 rise at dot 261");
    cart.write_cpu(0xe000, 0, 3);
    require(!cart.irq(), "MMC3 IRQ line clears on acknowledge");
}

void test_mmc3_background_irq_timing() {
    using namespace nespole::nes;
    auto rom = cartridge();
    rom[6] = 0x40;
    for (unsigned phase = 0; phase < 3; ++phase) {
        Cartridge cart;
        std::string error;
        require(cart.load(rom, error), "Load MMC3 background IRQ timing fixture");
        cart.write_cpu(0xc000, 1, 0);
        cart.write_cpu(0xc001, 0, 1);
        cart.write_cpu(0xe001, 0, 2);
        Ppu ppu;
        ppu.dots = 88974 + phase;
        ppu.scanline = 238;
        ppu.dot = 300;
        ppu.write(cart, 0, 0x10);  // Background pattern table high, sprite pattern table low.
        ppu.write(cart, 1, 0x18);
        while (ppu.scanline == 238 || ppu.dot < 325) {
            ppu.tick(cart);
            if (ppu.dots % 3 == 0) cart.clock_m2(ppu.dots / 3);
            require(!cart.irq(), "MMC3 must not clock an extra IRQ at the start of scanline 239 ($2000=$10)");
        }
        ppu.tick(cart);
        require(cart.irq(), "MMC3 asserts at scanline 239 dot 325 with the high background pattern table");
    }
}

void test_ppu_fetch() {
    using namespace nespole::nes;
    Cartridge cart;
    std::string error;
    require(cart.load(cartridge(), error), "PPU test cartridge must load");
    Ppu ppu;
    ppu.dots = 88974;
    ppu.scanline = 241;
    const auto tick = [&](int count) { while (count--) ppu.tick(cart); };
    const auto address = [&](unsigned value) {
        ppu.write(cart, 6, value >> 8);
        ppu.write(cart, 6, value & 255);
        tick(3);
    };
    address(0x2419);
    ppu.write(cart, 7, 0x11);
    address(0x2819);
    ppu.write(cart, 7, 0x52);
    address(0x2800);
    ppu.write(cart, 7, 0x23);
    address(0x2419);
    require(ppu.read(7) == 0, "PPUDATA returns the old buffer");
    tick(4);
    require(ppu.peek(7) == 0, "PPUDATA must not fill the buffer on the address phase");
    tick(1);
    require(ppu.peek(7) == 0x11, "PPUDATA fills the buffer from VRAM on the read phase");

    address(0x2419);
    ppu.write(cart, 1, 8);
    tick(3);
    ppu.scanline = 0;
    ppu.dot = 339;
    ppu.write(cart, 6, 0x28);
    ppu.read(7);
    tick(2);
    ppu.write(cart, 6, 0);
    tick(3);
    require(ppu.peek(7) == 0x52, "Rendering fetch uses new high address bits and previously latched low bits");
}

void test_ppudata_indexed_store() {
    using namespace nespole;
    auto rom = cartridge();
    const std::array<std::uint8_t, 22> program{
        0xa5,0x00, 0xf0,0xfc,             // Wait for PPU warmup.
        0xa9,0x00, 0x8d,0x06,0x20,        // Set PPUADDR to $0010.
        0xa9,0x10, 0x8d,0x06,0x20,
        0xa2,0x00, 0xa9,0x56,
        0x9d,0x07,0x20, 0x02             // STA $2007,X; jam
    };
    std::copy(program.begin(), program.end(), rom.begin() + 16);
    nes::Nes nes;
    std::string error;
    require(nes.load_rom(rom, error), "PPUDATA store test cartridge must load");
    nes.run_frame();
    nes.run_frame();
    require(nes.debug_write(MemorySpace::Ppu, 0x10, 0x12) &&
            nes.debug_write(MemorySpace::Ppu, 0x11, 0x34) &&
            nes.debug_write(MemorySpace::Cpu, 0, 1), "Initialize PPUDATA store test");
    nes.run_frame();
    require(nes.debug_read(MemorySpace::Ppu, 0x10) == 0x12 &&
            nes.debug_read(MemorySpace::Ppu, 0x11) == 0x56 && nes.peek(0x2007) == 0x12,
            "STA $2007,X writes after its dummy PPUDATA read increments the address");
}

void test_dmc_reload() {
    using nespole::nes::Apu;
    for (bool loop : {false, true}) {
        Apu apu;
        apu.write(0x4010, loop ? 0x4f : 0x0f, 0);
        for (unsigned cycle = 0; cycle <= 1400; ++cycle) {
            if (cycle == 1392) apu.write(0x4015, 0x10, cycle);
            apu.tick(cycle);
            if (cycle == 1398) {
                require(apu.dma(), "DMC load must be pending before completion");
                apu.dma_complete(0);
            }
        }
        require(apu.dma() && apu.implicit_dma() == !loop,
                "The next DMC reload halts once for an exhausted sample, or loads normally for a loop");
        apu.cancel_implicit_dma();
        require(apu.dma() == loop, "A CPU write cancels an implicit DMC halt, but not a normal reload");
    }
}

void test_vblank_suppression_and_odd_skip() {
    using namespace nespole::nes;
    Cartridge cart;
    std::string error;
    require(cart.load(cartridge(), error), "Load VBlank/odd-skip test cartridge");

    Ppu ppu;
    ppu.dots = 88974;
    ppu.scanline = 241;
    ppu.dot = 0;
    require((ppu.read(2) & 0x80) == 0, "Reading $2002 at 241:0 sees VBlank clear");
    ppu.tick(cart);
    ppu.tick(cart);
    require((ppu.read(2) & 0x80) != 0, "Reading $2002 at 241:0 must not suppress VBlank at 241:1");

    ppu.scanline = 241;
    ppu.dot = 1;
    require((ppu.read(2) & 0x80) == 0, "Reading $2002 right before 241:1 tick sees VBlank clear");
    ppu.tick(cart);
    require((ppu.read(2) & 0x80) == 0, "Reading $2002 at 241:1 suppresses VBlank flag setting");

    Ppu skip;
    skip.dots = 88974;
    skip.scanline = 261;
    skip.dot = 340;
    skip.tick(cart); // End of even pre-render line -> odd_ becomes true.
    skip.scanline = 261;
    skip.dot = 337;
    skip.write(cart, 1, 0x08); // mask_ updates on dot 340 (dots + 3).
    skip.tick(cart); // 337 -> 338
    skip.tick(cart); // 338 -> 339
    skip.tick(cart); // 339 -> 340
    require(skip.scanline == 261 && skip.dot == 340, "Odd-frame skip does not jump from 261:339");
    skip.tick(cart); // 340 -> 0:1 (skips 0:0)
    require(skip.scanline == 0 && skip.dot == 1, "Odd-frame skip jumps from 261:340 to 0:1 when BG enables on 340");
}

void test_midscanline_mask_and_dac_pipeline() {
    using namespace nespole::nes;
    Cartridge cart;
    std::string error;
    auto rom = cartridge();
    rom[5] = 0; // 8 KiB CHR-RAM so we can write solid tile 0.
    require(cart.load(rom, error), "Load mid-scanline PPUMASK test cartridge");

    Ppu ppu;
    ppu.dots = 88974;
    ppu.scanline = 241;
    const auto set_addr = [&](unsigned addr) {
        ppu.write(cart, 6, addr >> 8);
        ppu.write(cart, 6, addr & 0xff);
        for (int i = 0; i < 3; ++i) ppu.tick(cart);
    };
    set_addr(0x0000);
    ppu.write(cart, 7, 0xff); // Tile 0 row 0 low plane all 1s.
    set_addr(0x3f00);
    ppu.write(cart, 7, 0x0f); // Backdrop black ($0F).
    ppu.write(cart, 7, 0x21); // BG color 1 blue ($21 -> greyscale $20 = white 0xffffff).
    set_addr(0x0000);

    // Pre-fill BG shift registers on pre-render line with rendering enabled.
    ppu.write(cart, 1, 0x0a);
    ppu.scanline = 261;
    ppu.dot = 254;
    while (ppu.scanline == 261 || ppu.dot == 0) ppu.tick(cart);

    // Render dots 1..4 (x = 0..3) on scanline 0 with blue ($21), then toggle D3 off and greyscale on.
    for (int i = 0; i < 4; ++i) ppu.tick(cart); // Now at dot = 5, x = 0..3 drawn.
    ppu.write(cart, 1, 0x03); // Disable BG mux immediately, enable greyscale for the 2 in-flight DAC pixels (x=2,3).
    ppu.tick(cart); // Dot 5 draws x = 4 with BG mux already disabled (backdrop $0F & $30 = $00 grey 0x626262).

    const auto px = [&](unsigned x) {
        return (unsigned(ppu.pixels[x * 4]) << 16) | (unsigned(ppu.pixels[x * 4 + 1]) << 8) | ppu.pixels[x * 4 + 2];
    };
    require(px(0) == 0x53aeff && px(1) == 0x53aeff, "Earlier pixels keep pre-write non-greyscale color");
    require(px(2) == 0xffffff && px(3) == 0xffffff, "2-dot DAC pipeline applies new greyscale bit to dot-3 and dot-2");
    require(px(4) == 0x626262, "Clearing $2001 D3 masks background output immediately on the next pixel");
}

void test_apu_reset_and_frame_counter_block() {
    using nespole::nes::Apu;
    Apu apu;
    apu.write(0x4015, 0x05, 0);
    apu.write(0x4000, 0x00, 1);
    apu.write(0x4003, 0x18, 2); // Pulse 1 length = 2
    apu.write(0x4008, 0xff, 3); // Triangle halt = 1
    apu.write(0x400b, 0x18, 4); // Triangle length = 2
    apu.write(0x4017, 0x80, 5); // 5-step mode
    for (unsigned c = 6; c <= 10; ++c) apu.tick(c);
    require((apu.status(0) & 0x05) == 0x05, "Pulse 1 and triangle load length counters before reset");

    apu.reset(false);
    for (unsigned c = 0; c < 4; ++c) apu.tick(c);
    require((apu.status(0) & 0x01) == 0 && (apu.status(0) & 0x04) == 0x04,
            "Soft reset clears pulse length counter while leaving triangle length and halt intact");

    // Verify 5-step mode survived reset (no 4-step frame IRQ at 29829).
    for (unsigned c = 4; c <= 30000; ++c) apu.tick(c);
    require((apu.status(0) & 0x40) == 0, "Soft reset preserves 5-step $4017 mode");

    // Verify $4017 bit-7 write right after a natural half-frame does not double-clock length.
    Apu jitter;
    jitter.write(0x4017, 0x00, 0);
    for (unsigned c = 0; c < 4; ++c) jitter.tick(c);
    jitter.write(0x4015, 0x01, 4);
    jitter.write(0x4003, 0x18, 5); // Pulse 1 length = 2
    jitter.tick(5);
    for (unsigned c = 6; c <= 14914; ++c) {
        if (c == 14912) jitter.write(0x4017, 0x80, c); // Expires on 14915, 1 cycle after natural 14914 half-frame.
        jitter.tick(c);
    }
    jitter.tick(14915);
    jitter.tick(14916);
    require((jitter.status(0) & 0x01) != 0, "Adjacent natural and $4017 half-frame clocks do not double-decrement length");
}

void test_ppuaddr_scroll_collision() {
    using namespace nespole::nes;
    Cartridge cart;
    std::string error;
    require(cart.load(cartridge(), error), "Load PPUADDR scroll collision fixture");

    Ppu ppu;
    ppu.dots = 88974;
    ppu.scanline = 241;
    ppu.write(cart, 6, 0x00);
    ppu.write(cart, 6, 0x05); // v_ = 0x0005 (coarse X = 5)
    for (int i = 0; i < 3; ++i) ppu.tick(cart);

    ppu.write(cart, 1, 0x08);
    for (int i = 0; i < 3; ++i) ppu.tick(cart);
    ppu.scanline = 0;
    ppu.dot = 6;
    ppu.write(cart, 6, 0x12);
    ppu.write(cart, 6, 0x03); // address_copy_ = dots + 3 -> lands on dot 8 (coarse-X increment: 5 -> 6, 6 & 3 = 2)
    for (int i = 0; i < 3; ++i) ppu.tick(cart);
    ppu.write(cart, 1, 0x00);
    for (int i = 0; i < 3; ++i) ppu.tick(cart);
    ppu.write(cart, 7, 0x77); // Writes at corrupted v_ = 0x1202
    require(cart.read_ppu({0x1202, PpuBusPhase::Read, PpuFetch::CpuData, 0, 0, 0}, {}, 0) == 0x77,
            "Second $2006 write colliding with dot 8 coarse-X increment wired-ANDs coarse-X bits");
}

void test_pal_timing_and_state() {
    using namespace nespole;
    using namespace nespole::nes;
    Nes pal(ConsoleModel::NES_PAL);
    std::string error;
    require(pal.load_rom(cartridge(), error) && error.empty(), "PAL NES loads cartridge");
    require(std::fabs(pal.frame_rate() - 50.006978) < 1e-5, "PAL NES reports ~50.007 Hz frame rate");
    const auto c0 = pal.debug_state().cycles;
    pal.run_frame();
    const auto c1 = pal.debug_state().cycles;
    pal.run_frame();
    const auto c2 = pal.debug_state().cycles;
    // 312 * 341 * 5 / 16 = 33247.5 CPU cycles per PAL frame (+/-1 instruction boundary).
    const auto f2 = c2 - c1;
    require(f2 >= 33246 && f2 <= 33249 && (c2 - c0 > 58000), "PAL frame runs 312 scanlines at 16:5 CPU:PPU ratio");
    const auto saved = pal.save_state();
    pal.run_frame();
    require(pal.load_state(saved, error) && pal.debug_state().cycles == c2, "PAL save state round-trips cleanly");

    while (pal.debug_state().scanline != 245) pal.step(Step::Scanline);
    MapperBusTestAccess::write(pal, 0x2003, 0x10);
    MapperBusTestAccess::write(pal, 0x2004, 0x77);
    require(pal.debug_read(MemorySpace::Oam, 0x10) == 0x77, "RP2C07 allows OAM writes during early VBlank");
    while (pal.debug_state().scanline != 270) pal.step(Step::Scanline);
    MapperBusTestAccess::write(pal, 0x2003, 0x10);
    MapperBusTestAccess::write(pal, 0x2004, 0x22);
    require(pal.debug_read(MemorySpace::Oam, 0x10) == 0x77, "RP2C07 forced OAM refresh blocks late VBlank OAM writes");

    // Dendy hybrid model (312 scanlines, 15:5 = 3.0 dots/cycle, VBlank on scanline 291)
    Nes dendy(ConsoleModel::Dendy);
    require(dendy.load_rom(cartridge(), error), "Dendy NES loads cartridge");
    dendy.run_frame();
    require(dendy.debug_state().scanline == 291, "Dendy enters VBlank at scanline 291");
    const auto dc1 = dendy.debug_state().cycles;
    dendy.run_frame();
    const auto dc2 = dendy.debug_state().cycles;
    require(dc2 - dc1 == 312 * 341 / 3, "Dendy frame is 312 * 341 / 3 = 35464 CPU cycles");

    // Auto-region detection from NES 2.0 RomTiming
    auto nes2_pal = cartridge();
    nes2_pal[7] = 0x08;
    nes2_pal[12] = 0x01; // RomTiming::Pal
    require(recommended_nes_model(nes2_pal) == ConsoleModel::NES_PAL, "NES 2.0 PAL header selects NES_PAL");
    nes2_pal[12] = 0x03; // RomTiming::Dendy
    require(recommended_nes_model(nes2_pal) == ConsoleModel::Dendy, "NES 2.0 Dendy header selects Dendy");
}

void test_nsf_and_nsfe_playback() {
    using namespace nespole;
    using namespace nespole::nes;

    // Build a minimal NSF2 image with $401B-$401D IRQ timer + $FFFE vector overlay + Pulse 1 output
    std::vector<std::uint8_t> nsf(128 + 128, 0);
    std::copy_n("NESM\x1a", 5, nsf.begin());
    nsf[5] = 2;    // NSF2
    nsf[6] = 2;    // 2 songs
    nsf[7] = 1;    // start song 1
    nsf[8] = 0x00; nsf[9] = 0x80;   // load = $8000
    nsf[10] = 0x00; nsf[11] = 0x80; // init = $8000
    nsf[12] = 0x40; nsf[13] = 0x80; // play = $8040
    std::copy_n("Unit Test NSF2", 14, nsf.begin() + 14);
    nsf[110] = 0x1a; nsf[111] = 0x41; // 16666 us
    nsf[124] = 0x10;                  // NSF2 IRQ timer enabled
    // INIT at $8000: install IRQ handler $8050 into $FFFE/$FFFF, arm $401B-$401D = 200 cycles, enable Pulse 1
    const std::uint8_t code[]{
        0xa9, 0x50, 0x8d, 0xfe, 0xff, // LDA #$50; STA $FFFE
        0xa9, 0x80, 0x8d, 0xff, 0xff, // LDA #$80; STA $FFFF
        0xa9, 0xc8, 0x8d, 0x1b, 0x40, // LDA #200; STA $401B
        0xa9, 0x00, 0x8d, 0x1c, 0x40, // LDA #0;   STA $401C
        0xa9, 0x01, 0x8d, 0x1d, 0x40, // LDA #1;   STA $401D
        0xa9, 0xbf, 0x8d, 0x00, 0x40, // LDA #$BF; STA $4000
        0xa9, 0x40, 0x8d, 0x02, 0x40, // LDA #$40; STA $4002
        0xa9, 0x08, 0x8d, 0x03, 0x40, // LDA #$08; STA $4003
        0x60,                         // RTS
    };
    std::copy_n(code, sizeof(code), nsf.begin() + 128);
    // PLAY at $8040: INC $6000; RTS
    const std::uint8_t play_code[]{0xee, 0x00, 0x60, 0x60};
    std::copy_n(play_code, sizeof(play_code), nsf.begin() + 128 + 0x40);
    // IRQ at $8050: PHA; LDA $401D; INC $6001; PLA; RTI
    const std::uint8_t irq_code[]{0x48, 0xad, 0x1d, 0x40, 0xee, 0x01, 0x60, 0x68, 0x40};
    std::copy_n(irq_code, sizeof(irq_code), nsf.begin() + 128 + 0x50);

    Nes nes;
    std::string error;
    require(nes.load_rom(nsf, error) && error.empty(), "Load NSF2 image into Nes");
    for (int i = 0; i < 6; ++i) nes.run_frame();
    float peak = 0.f;
    for (float s : nes.audio_samples()) peak = std::max(peak, std::fabs(s));
    require(nes.peek(0x6000) >= 4, "NSF2 executes NMI-driven PLAY");
    require(nes.peek(0x6001) > 10, "NSF2 executes $401D IRQ handler");
    require(peak > 0.01f, "NSF2 synthesizes non-zero audio");
    const auto saved = nes.save_state();
    nes.run_frame();
    require(nes.load_state(saved, error), "NSF2 save state round-trips cleanly");

    // Minimal NSFE chunked image check
    std::vector<std::uint8_t> nsfe;
    auto append_chunk = [&](const char tag[4], std::span<const std::uint8_t> body) {
        const auto len = static_cast<std::uint32_t>(body.size());
        for (int i = 0; i < 4; ++i) nsfe.push_back(static_cast<std::uint8_t>(len >> (i * 8)));
        nsfe.insert(nsfe.end(), tag, tag + 4);
        nsfe.insert(nsfe.end(), body.begin(), body.end());
    };
    nsfe.insert(nsfe.end(), {'N', 'S', 'F', 'E'});
    const std::uint8_t info_body[]{0x00, 0x80, 0x00, 0x80, 0x01, 0x80, 0x00, 0x01, 0x01, 0x00}; // VRC6 chip bit 0x01
    const std::uint8_t data_body[]{0x60, 0x60}; // RTS for INIT and PLAY
    append_chunk("INFO", info_body);
    append_chunk("DATA", data_body);
    append_chunk("NEND", {});
    require(nes.load_rom(nsfe, error) && nes.console_model() == ConsoleModel::Famicom,
            "NSFE chunked image loads and enables Famicom expansion audio");
}

void test_input_peripherals() {
    using namespace nespole;
    using namespace nespole::nes;
    std::string error;

    Nes fc(ConsoleModel::Famicom);
    require(fc.load_rom(cartridge(), error), "Load Famicom mic test ROM");
    fc.controllers().set_famicom_mic(true);
    require((MapperBusTestAccess::read(fc, 0x4016) & 0x04) == 0x04, "Famicom microphone drives $4016 bit 2");
    fc.controllers().set_famicom_mic(false);
    require((MapperBusTestAccess::read(fc, 0x4016) & 0x04) == 0x00, "Silent Famicom microphone clears $4016 bit 2");

    Nes fs;
    require(fs.load_rom(cartridge(), error), "Load Four Score test ROM");
    fs.controllers().set_port_type(0, ControllerType::FourScore);
    fs.set_input(0, A | Start);
    fs.set_input(1, B);
    fs.set_input(2, Left);
    fs.set_input(3, Right);
    MapperBusTestAccess::write(fs, 0x4016, 1);
    MapperBusTestAccess::read(fs, 0);
    MapperBusTestAccess::write(fs, 0x4016, 0);
    auto read_byte_lsb = [&](std::uint16_t reg) {
        std::uint8_t v = 0;
        for (unsigned i = 0; i < 8; ++i) {
            v |= static_cast<std::uint8_t>((MapperBusTestAccess::read(fs, reg) & 1u) << i);
            MapperBusTestAccess::read(fs, 0); // let shift_delay complete
        }
        return v;
    };
    const auto p1 = read_byte_lsb(0x4016);
    const auto p3 = read_byte_lsb(0x4016);
    const auto sig1 = read_byte_lsb(0x4016);
    const auto p2 = read_byte_lsb(0x4017);
    const auto p4 = read_byte_lsb(0x4017);
    const auto sig2 = read_byte_lsb(0x4017);
    require(p1 == (A | Start) && p3 == Left && sig1 == 0x08 && p2 == B && p4 == Right && sig2 == 0x04,
            "Four Score shifts P1/P3/$10 and P2/P4/$20 signatures");

    Nes zap;
    require(zap.load_rom(cartridge(), error), "Load Zapper test ROM");
    zap.controllers().set_port_type(1, ControllerType::Zapper);
    zap.debug_write(MemorySpace::Palette, 0, 0x30); // White backdrop
    zap.run_frame();
    zap.controllers().set_pointer({10, 10, 0, 0, true, false});
    // Advance into scanline 12 so beam is within phosphor window of (10, 10)
    while (zap.debug_state().scanline != 12) zap.step(Step::Scanline);
    const auto zval = MapperBusTestAccess::read(zap, 0x4017);
    require((zval & 0x18) == 0x10, "Zapper reports trigger=1 (bit 4) and light detected=0 (bit 3) over bright pixel");
    zap.controllers().set_pointer({-1, -1, 0, 0, false, false});
    require((MapperBusTestAccess::read(zap, 0x4017) & 0x18) == 0x08, "Offscreen Zapper reports no light (bit 3 = 1)");

    Nes sm;
    require(sm.load_rom(cartridge(), error), "Load SNES Mouse test ROM");
    sm.controllers().set_port_type(0, ControllerType::SnesMouse);
    sm.controllers().set_pointer({50, 50, 5, -3, true, false});
    MapperBusTestAccess::write(sm, 0x4016, 1);
    MapperBusTestAccess::read(sm, 0x4016); // Cycle sensitivity 0 -> 1 while strobe=1
    MapperBusTestAccess::write(sm, 0x4016, 0);
    auto read_byte_msb = [&](std::uint16_t reg) {
        std::uint8_t v = 0;
        for (unsigned i = 0; i < 8; ++i) {
            v = static_cast<std::uint8_t>((v << 1) | (MapperBusTestAccess::read(sm, reg) & 1u));
            MapperBusTestAccess::read(sm, 0);
        }
        return v;
    };
    const auto mb0 = read_byte_msb(0x4016);
    const auto mb1 = read_byte_msb(0x4016);
    const auto mdy = read_byte_msb(0x4016);
    const auto mdx = read_byte_msb(0x4016);
    require(mb0 == 0x00 && mb1 == 0x51 && mdy == 0x83 && mdx == 0x05,
            "SNES Mouse shifts button+sensitivity+signature (0x51) and signed dy/dx deltas");

    Nes fcexp(ConsoleModel::Famicom);
    require(fcexp.load_rom(cartridge(), error), "Load Famicom expansion test ROM");
    fcexp.controllers().set_expansion(ExpansionDevice::HoriFourPlayers);
    fcexp.set_input(2, Button::A);
    fcexp.set_input(3, Button::B);
    MapperBusTestAccess::write(fcexp, 0x4016, 1);
    MapperBusTestAccess::read(fcexp, 0);
    MapperBusTestAccess::write(fcexp, 0x4016, 0);
    require((MapperBusTestAccess::read(fcexp, 0x4016) & 0x02) == 0x02, "Hori 4P shifts P3 A on $4016 D1");
    require((MapperBusTestAccess::read(fcexp, 0x4017) & 0x02) == 0x00, "Hori 4P shifts P4 A=0 on $4017 D1");
    MapperBusTestAccess::read(fcexp, 0);
    require((MapperBusTestAccess::read(fcexp, 0x4017) & 0x02) == 0x02, "Hori 4P shifts P4 B=1 on 2nd $4017 D1 read");

    fcexp.controllers().set_expansion(ExpansionDevice::FamilyBasicKeyboard);
    fcexp.controllers().set_family_basic_key(0, 2, true); // Row 0, Col 2 pressed -> clears bit 2 (D3)
    MapperBusTestAccess::write(fcexp, 0x4016, 0x05); // Reset row=0 + enable
    MapperBusTestAccess::write(fcexp, 0x4016, 0x04); // Col 0 (low nibble) + enable
    require(((MapperBusTestAccess::read(fcexp, 0x4017) >> 1) & 0x0f) == 0x0b,
            "Family BASIC Keyboard scans 9x8 matrix active-low on $4017 D1-D4");
}

void test_hardware_quirks() {
    using namespace nespole;
    using namespace nespole::nes;
    std::string error;

    Nes n;
    n.set_quirks({.ram_init = RamInitPattern::HardwareStripe});
    require(n.load_rom(cartridge(), error), "Load RAM stripe test ROM");
    require(n.peek(0x0000) == 0x00 && n.peek(0x0004) == 0xff && n.peek(0x07fc) == 0xff,
            "HardwareStripe initializes 6116 4-byte alternating $00/$FF RAM stripes");

    Nes decay;
    decay.set_quirks({.oam_decay = true});
    require(decay.load_rom(cartridge(), error), "Load OAM decay test ROM");
    MapperBusTestAccess::write(decay, 0x2003, 0x00);
    MapperBusTestAccess::write(decay, 0x2004, 0x12);
    MapperBusTestAccess::write(decay, 0x2003, 0x00);
    require(MapperBusTestAccess::read(decay, 0x2004) == 0x12, "Freshly written OAM byte is retained before decay");
    decay.run_frame(); // Rendering stays disabled (> 89,000 dots > 9,000-dot decay threshold)
    MapperBusTestAccess::write(decay, 0x2003, 0x00);
    require(MapperBusTestAccess::read(decay, 0x2004) == 0xff, "Unrefreshed OAM row decays to $FF after forced blanking");
}

void test_vs_dualsystem() {
    using namespace nespole;
    using namespace nespole::nes;
    // Build a valid 64 KiB PRG + 32 KiB CHR NES 2.0 Mapper 99 VS DualSystem (hardware 5) image.
    std::vector<std::uint8_t> rom(16 + 0x10000 + 0x8000, 0);
    rom[0] = 'N'; rom[1] = 'E'; rom[2] = 'S'; rom[3] = 0x1a;
    rom[4] = 4; // 64 KiB PRG (32K Main + 32K Sub)
    rom[5] = 4; // 32 KiB CHR (16K Main + 16K Sub)
    rom[6] = 0x30;
    rom[7] = 0x69; // Mapper 99, NES 2.0, VsSystem
    rom[13] = 0x50; // vs_hardware_type = 5 (VS DualSystem normal)

    // Main CPU program at $8000 (offset 16):
    //   LDA #$42; STA $6000 (write shared WRAM while OUT1=1)
    //   LDA #$00; STA $4016 (clear OUT1 -> hand shared WRAM to Sub & assert Sub IRQ)
    //   JMP $800A (spin)
    const std::uint8_t main_prog[]{0xa9, 0x42, 0x8d, 0x00, 0x60, 0xa9, 0x00, 0x8d, 0x16, 0x40, 0x4c, 0x0a, 0x80};
    std::copy_n(main_prog, sizeof(main_prog), rom.begin() + 16);
    rom[16 + 0x7ffc] = 0x00; rom[16 + 0x7ffd] = 0x80; // Main RESET = $8000

    // Sub CPU program at $8000 (offset 16 + 0x8000):
    //   CLI; JMP $8001 (spin waiting for Main's OUT1=0 IRQ)
    // Sub IRQ at $8020: if $6000 == $42, write $43 to shared WRAM; RTI
    const std::uint8_t sub_prog[]{0x58, 0x4c, 0x01, 0x80};
    const std::uint8_t sub_irq[]{
        0xad, 0x00, 0x60,       // LDA $6000
        0xc9, 0x42,             // CMP #$42
        0xd0, 0x05,             // BNE +5
        0xa9, 0x43,             // LDA #$43
        0x8d, 0x00, 0x60,       // STA $6000
        0x40,                   // RTI
    };
    std::copy_n(sub_prog, sizeof(sub_prog), rom.begin() + 16 + 0x8000);
    std::copy_n(sub_irq, sizeof(sub_irq), rom.begin() + 16 + 0x8020);
    rom[16 + 0xfffc] = 0x00; rom[16 + 0xfffd] = 0x80; // Sub RESET = $8000
    rom[16 + 0xfffe] = 0x20; rom[16 + 0xffff] = 0x80; // Sub IRQ = $8020

    Nes nes;
    std::string error;
    require(nes.load_rom(rom, error) && error.empty(), "Load VS DualSystem 64K/32K image");
    require(nes.width() == 512 && nes.height() == 240 && nes.dip_count() == 16,
            "VS DualSystem exposes 512x240 dual-screen framebuffer and 16 DIP switches");
    require(nes.set_dip(0x5aa5) && nes.dip_value() == 0x5aa5, "VS DualSystem stores independent Main and Sub DIP bytes");
    nes.run_frame();
    // Now switch Main OUT1 back to 1 so Main can read shared WRAM $6000 modified by Sub's IRQ!
    MapperBusTestAccess::write(nes, 0x4016, 0x02);
    require(nes.peek(0x6000) == 0x43 && nes.framebuffer().size() == 512 * 240 * 4,
            "VS DualSystem arbitrates shared 2 KiB WRAM and triggers cross-CPU IRQ via $4016 bit 1");
    const auto saved = nes.save_state();
    nes.debug_write(MemorySpace::Cpu, 0x0000, 0x99);
    require(nes.load_state(saved, error) && nes.peek(0x6000) == 0x43, "VS DualSystem save state round-trips cleanly");
}
}

int main() {
    test_rom_headers();
    test_decimal_cpu();
    test_mapper_registry();
    test_memory_windows();
    test_legacy_chr_state();
    test_cartridge_memory();
    test_mmc1_submappers();
    test_mapper_snapshots();
    test_mapper_controls();
    test_vs_ppu();
    test_vs_frame_timing();
    test_vs_controls();
    test_vs_protection_and_state();
    test_cartridge_swap();
    test_mapper_cpu_bus();
    test_mapper_ppu_bus();
    test_expansion_audio();
    test_mmc3_irq_timing();
    test_mmc3_background_irq_timing();
    using namespace nespole;
    nes::Nes nes(ConsoleModel::Famicom);
    nes.run_frame();
    require(nes.debug_state().cycles == 0, "Empty machine must not advance");
    std::string error;
    require(!nes.load_rom({}, error) && !error.empty(), "Empty ROM must fail");
    auto rom = cartridge();
    require(nes.load_rom(rom, error) && error.empty(), "NROM must load");
    require(nes.debug_state().pc == 0x8000 && nes.debug_state().cycles == 7, "Reset vector timing");
    rom[6] = 0xf0;
    rom[7] = 0xf8;
    rom[8] = 0x0f;
    require(!nes.load_rom(rom, error) && error == "Unsupported NES mapper 4095", "Unsupported mapper must fail");
    nes.set_input(0, Button::A);
    nes.run_frame();
    require(nes.peek(0x0003) == 0x42 && nes.peek(0x1003) == 0x42, "Instruction execution and RAM mirroring");
    require(nes.peek(4) == 1, "Controller strobe must latch port 1");
    require(nes.debug_state().frames == 1 && !nes.audio_samples().empty(), "Frame and audio advance");
    require(nes.framebuffer().size() == 256u * 240u * 4u && nes.framebuffer()[3] == 255, "RGBA video output");
    const auto saved = nes.save_state();
    const auto saved_cycles = nes.debug_state().cycles;
    nes.set_video_layers(false,false);
    require(nes.save_state() == saved, "Display layer preferences are not part of NES state");
    nes.set_video_layers(true,true);
    require(nes.debug_write(MemorySpace::Cpu, 3, 0x99) && nes.peek(3) == 0x99, "RAM editing");
    require(!nes.debug_write(MemorySpace::Cpu, 0x8000, 0), "ROM editing must be rejected");
    require(nes.debug_write(MemorySpace::Palette, 0x10, 0xff) &&
            nes.debug_read(MemorySpace::Ppu, 0x3f00) == 63, "Palette mirrors and clamps writes");
    nes.step(Step::Scanline);
    require(nes.debug_state().cycles > saved_cycles, "Scanline step advances the clock");
    require(nes.load_state(saved, error) && nes.debug_state().cycles == saved_cycles && nes.peek(3) == 0x42 &&
            nes.debug_read(MemorySpace::Oam, 0) == 0 && nes.save_state() == saved, "State round trip");
    auto corrupt = saved;
    corrupt.back() ^= 1;
    require(!nes.load_state(corrupt, error) && !error.empty() && nes.save_state() == saved,
            "Reject damaged state without mutation");
    require(!nes.load_state({}, error), "Reject an empty state");
    auto invalid = saved;
    constexpr unsigned noise_period_from_end = 2 * 4 + 1 + 5 * 4 + 2 * 2 + 4 + 2 + 2 * 4 + 8 + 3 * 4 + 8;
    invalid[invalid.size() - noise_period_from_end] = 16;
    std::uint64_t hash = 14695981039346656037ull;
    for (std::size_t i = 0; i < invalid.size() - 8; ++i)
        hash = (hash ^ invalid[i]) * 1099511628211ull;
    for (unsigned i = 0; i < 8; ++i)
        invalid[invalid.size() - 8 + i] = static_cast<std::uint8_t>(hash >> (i * 8));
    require(!nes.load_state(invalid, error) && nes.save_state() == saved,
            "Reject an invalid noise period even with a valid checksum");
    require(nes.disassemble(0x8000).text == "LDA #$41", "Disassemble at an arbitrary address");
    nes.run_frame([](const DebugState&) { return false; });
    require(nes.debug_state().cycles == saved_cycles, "Break before executing the instruction");
    nes.reset();
    require(nes.debug_state().pc == 0x8000 && nes.peek(3) == 0x42, "Soft reset preserves RAM");
    nes.power();
    require(nes.peek(3) == 0 && nes.debug_state().frames == 0, "Power initializes the machine");
    auto other_rom = cartridge();
    other_rom[16 + 1] ^= 1;
    require(nes.load_rom(other_rom, error) && !nes.load_state(saved, error), "State is bound to its ROM");
    require(nes.battery_ram().empty() && !nes.load_battery({}), "Non-battery ROM has no persistent RAM");
    other_rom[6] |= 2;
    require(nes.load_rom(other_rom, error) && nes.battery_ram().size() == 8192 &&
            !nes.load_battery({}), "Battery iNES defaults to 8 KiB, rejects incorrect save size");
    const std::vector<std::uint8_t> sram(8192, 0x5a);
    require(nes.load_battery(sram) && nes.peek(0x6000) == 0x5a, "Battery save reaches CPU PRG RAM");
    nes.power();
    require(nes.battery_ram().front() == 0x5a, "Battery RAM survives power cycle");

    auto mixed_ram = cartridge();
    mixed_ram[6] = 2;
    mixed_ram[7] = 8;
    mixed_ram[10] = 0x77; // 8 KiB each of volatile and nonvolatile PRG-RAM.
    const std::array<std::uint8_t, 5> store{0xa9, 0x42, 0x8d, 0x00, 0x60};
    std::copy(store.begin(), store.end(), mixed_ram.begin() + 16);
    require(nes.load_rom(mixed_ram, error) && nes.battery_ram().size() == 8192,
            "NES 2.0 persists only the declared nonvolatile RAM size");
    require(nes.load_battery(sram) && nes.peek(0x6000) == 0x5a, "Mixed RAM save loads into the CPU window");
    nes.step(Step::Instruction);
    nes.step(Step::Instruction);
    require(nes.peek(0x6000) == 0x42 && nes.battery_ram().front() == 0x42,
            "Mixed RAM CPU writes reach the battery save");

    auto mmc1_rom = cartridge();
    mmc1_rom[4] = 32;
    mmc1_rom[6] = 0x12;
    mmc1_rom.resize(16 + 32 * 0x4000);
    for (unsigned bank = 0; bank < 32; ++bank)
        mmc1_rom[16 + bank * 0x4000] = static_cast<std::uint8_t>(bank);
    nes::Cartridge mmc1;
    require(mmc1.load(mmc1_rom, error), "Load 512 KiB MMC1 cartridge");
    std::uint64_t cycle = 0;
    const auto serial = [&](std::uint16_t reg, unsigned value) {
        for (unsigned i = 0; i < 5; ++i) {
            mmc1.write_cpu(reg, (value >> i) & 1, cycle);
            cycle += 2;
        }
    };
    const auto banks = [&](unsigned lo, unsigned hi) {
        return mmc1.peek_cpu(0x8000).value == lo && mmc1.peek_cpu(0xc000).value == hi;
    };
    serial(0xe000, 5);
    require(banks(5, 15), "Reset selects first MMC1 half, including fixed bank");
    serial(0xa000, 16);
    require(banks(21, 31), "CHR bit 4 selects second MMC1 half, including fixed bank");
    serial(0x8000, 8);
    require(banks(16, 21), "Fixed low MMC1 bank follows outer selection");
    for (auto mode : {0u, 4u}) {
        serial(0x8000, mode);
        require(banks(20, 21), "32 KiB MMC1 mode follows outer selection and ignores PRG bit 0");
    }
    serial(0x8000, 28);
    mmc1.ppu_bus({0x0000, nes::PpuBusPhase::Address, nes::PpuFetch::None, 0, 0, 0});
    require(banks(21, 31), "4 KiB CHR mode uses CHR register 0 when A12 is low");
    mmc1.ppu_bus({0x1000, nes::PpuBusPhase::Address, nes::PpuFetch::None, 1, 0, 1});
    require(banks(5, 15), "4 KiB CHR mode uses CHR register 1 when A12 is high");
    test_ppu_fetch();
    test_ppudata_indexed_store();
    test_dmc_reload();
    test_vblank_suppression_and_odd_skip();
    test_midscanline_mask_and_dac_pipeline();
    test_apu_reset_and_frame_counter_block();
    test_ppuaddr_scroll_collision();
    test_pal_timing_and_state();
    test_nsf_and_nsfe_playback();
    test_input_peripherals();
    test_hardware_quirks();
    test_vs_dualsystem();
}
