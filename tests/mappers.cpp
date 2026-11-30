#include "mapper_harness.hpp"
#include "common/patch.hpp"
#include "nes/bandai_peripherals.hpp"
#include "nes/educational_peripherals.hpp"
#include "nes/kkachi_microphone.hpp"
#include "nes/mapper_registry.hpp"
#include "nes/sunsoft.hpp"
#include "nes/onebus.hpp"
#include "nes/state_archive.hpp"
#include "nes/waixing_peripherals.hpp"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <numbers>
#include <tuple>

namespace nespole::nes {
struct MapperBusTestAccess {
    static Cartridge& cartridge(Nes& nes) { return nes.cart_; }
    static std::uint8_t read(Nes& nes, std::uint16_t address) { return nes.read(address); }
    static void write(Nes& nes, std::uint16_t address, std::uint8_t value) { nes.write(address, value); }
    static bool write_pattern(Cartridge& cart, std::uint16_t address, std::uint8_t value) {
        return cart.write_pattern(address, value, {});
    }
    static std::uint8_t peek_pattern(const Cartridge& cart, std::uint16_t address) {
        return cart.peek_chr(address, {});
    }
};
}

namespace {
using namespace mapper_test;
using nespole::nes::MapperBusTestAccess;
namespace fs = std::filesystem;
constexpr std::uint8_t ppu_ready = 0x7f;

struct Program : Bytes {
    using Bytes::Bytes;

    void store(std::uint16_t address, std::uint8_t value) {
        insert(end(), {0xa9, value, 0x8d, std::uint8_t(address), std::uint8_t(address >> 8)});
    }
    void load(std::uint16_t address) {
        insert(end(), {0xad, std::uint8_t(address), std::uint8_t(address >> 8)});
    }
    void ppu_address(std::uint16_t address) {
        store(0x2006, address >> 8);
        store(0x2006, address & 255);
    }
    void serial(std::uint16_t address, std::uint8_t value) {
        for (unsigned bit = 0; bit < 5; ++bit) store(address, (value >> bit) & 1);
    }
    void wait_for(std::uint8_t address) {
        insert(end(), {0xa5, address, 0xf0, 0xfc});
    }
};

void warm_ppu(Runner& run) {
    run.frames(3);
    require(run.nes.debug_write(MemorySpace::Wram, ppu_ready, 1), "Release the program after PPU warmup");
}

void boot(RomImage& image, std::span<const std::uint8_t> program, bool switch_32k = false) {
    require(program.size() <= 0x1efa, "Synthetic program overlaps interrupt vectors");
    const auto install = [&](std::span<std::uint8_t> tail) {
        std::copy(program.begin(), program.end(), tail.begin() + 0x100);
        tail[0x1ffc] = 0x00;
        tail[0x1ffd] = 0xe1;
    };
    if (switch_32k) {
        for (std::size_t end = 0x8000; end <= image.prg_size; end += 0x8000)
            install(image.prg().subspan(end - 0x2000, 0x2000));
    } else {
        install(image.prg().last(0x2000));
    }
}

void gryzor_bootleg() {
    const auto image = make_rom({.mapper = 326, .prg_size = 0x20000, .chr_size = 0x20000, .prg_ram = 7});
    Runner run(image.bytes);
    auto& cart = nespole::nes::MapperBusTestAccess::cartridge(run.nes);
    require(run.cpu(0xe000) == 15 && cart.peek_cpu(0x6000).mask == 0,
            "326 fixes the last PRG bank and leaves $6000 open");
    cart.write_cpu(0x8f01, 0x94, 0);
    cart.write_cpu(0xa004, 0x95, 1);
    cart.write_cpu(0xc003, 0x96, 2);
    cart.write_cpu(0xe003, 0, 3);
    require(run.cpu(0x8000) == 4 && run.cpu(0xa000) == 5 && run.cpu(0xc000) == 6 && run.cpu(0xe000) == 15,
            "326 decodes PRG mirrors and ignores writes to the fixed register slot");
    cart.write_cpu(0xbff7, 0xa6, 4);
    cart.write_cpu(0xf018, 0xff, 5);
    cart.write_cpu(0xd019, 0xfe, 6);
    cart.write_cpu(0xe01a, 3, 7);
    cart.write_cpu(0xe01b, 0, 8);
    cart.write_cpu(0xf01c, 0, 9);
    require(run.ppu(0x1c00) == 0x26 && run.ppu(0x1800) == 6 && run.cpu(0xa000) == 5,
            "326 CHR writes do not also select PRG");
    require(cart.nametable(0x2000) == 0x400 && cart.nametable(0x2400) == 0 &&
            cart.nametable(0x2800) == 0x400 && cart.nametable(0x2c00) == 0,
            "326 independently selects each CIRAM page via data bit zero");
}

void rt01_weak_bits() {
    const auto image = make_rom({.mapper = 328, .prg_size = 0x4000, .chr_size = 0x800, .flags = 1});
    Runner run(image.bytes);
    auto& cart = nespole::nes::MapperBusTestAccess::cartridge(run.nes);
    cart.write_cpu(0x8000, 0xff, 0);
    require(run.cpu(0x8000) == run.cpu(0xc000) && run.cpu(0xbfff) == run.cpu(0xffff) &&
            run.ppu(0x0400) == 1 && run.ppu(0x0c00) == 1 && cart.nametable(0x2400) == 0x400,
            "328 mirrors the small ROMs and uses hard-wired mirroring");
    for (const auto a : {0x8e80, 0xbeff, 0xce7f, 0xcf00, 0xde80, 0xee80, 0xfe7f, 0xff00})
        require(cart.read_cpu(a).value == unsigned((a & 0x3fff) >> 13),
                "328 only overrides reads in the two protected windows");
    const auto state = run.save();
    const auto first = cart.peek_cpu(0xce80).value;
    require(cart.peek_cpu(0xfeff).value == first && cart.peek_cpu(0xce80).value == first,
            "328 debugger peeks do not advance the weak-bit generator");
    std::array<std::uint8_t, 16> reads{};
    bool varied = false;
    for (unsigned i = 0; i < reads.size(); ++i) {
        const auto bus = cart.read_cpu(i & 1 ? 0xfeff : 0xce80);
        require(bus.mask == 0xff && (bus.value & 0xf2) == 0xf2, "328 only randomizes D0, D2 and D3");
        reads[i] = bus.value;
        varied |= bus.value != first;
    }
    require(varied, "328 weak-bit reads vary");
    run.restore(state);
    for (const auto value : reads) require(cart.read_cpu(0xce80).value == value, "328 restores the weak-bit sequence");
}

void sangokushi_bootleg() {
    const auto image = make_rom({.mapper = 330, .prg_size = 0x40000, .chr_size = 0x40000});
    Runner run(image.bytes);
    auto& cart = nespole::nes::MapperBusTestAccess::cartridge(run.nes);
    cart.write_cpu(0x607f, 0x73, 0);
    cart.write_cpu(0xe012, 0x36, 1);
    cart.write_cpu(0xe9ff, 0x1a, 2);
    cart.write_cpu(0xf002, 0x15, 3);
    cart.write_cpu(0xf400, 0, 4);
    cart.write_cpu(0x9855, 0x79, 5);
    cart.write_cpu(0xb8ff, 0x85, 6);
    cart.write_cpu(0xc811, 0x91, 7);
    cart.write_cpu(0xd811, 0x90, 8);
    require(run.cpu(0x607f) == 0x73 && cart.peek_cpu(0x5fff).mask == 0 &&
            run.cpu(0x8000) == 0x16 && run.cpu(0xa000) == 0x1a &&
            run.cpu(0xc000) == 0x15 && run.cpu(0xe000) == 0x1f, "330 PRG and work-RAM windows");
    require(run.ppu(0x0c00) == 0x79 && run.ppu(0x1c00) == 0x85 &&
            cart.nametable(0x2400) == 0x400 && cart.nametable(0x2c00) == 0,
            "330 mirrored CHR and CIRAM register decodes");
    cart.write_cpu(0x8c12, 0xfe, 9);
    cart.write_cpu(0xbc12, 0xff, 10);
    cart.clock_m2(11);
    require(!cart.irq() && run.ppu(0x0c00) == 0x79 && run.ppu(0x1c00) == 0x85,
            "330 IRQ register mirrors take priority over CHR and wait for overflow");
    const auto state = run.save();
    cart.clock_m2(12);
    require(cart.irq(), "330 overflow asserts IRQ");
    cart.write_cpu(0x8400, 0xff, 13);
    require(cart.irq(), "330 low-byte write does not acknowledge");
    cart.write_cpu(0xa400, 0x7f, 14);
    cart.clock_m2(15);
    require(!cart.irq(), "330 high-byte write acknowledges and can disable IRQ");
    run.restore(state);
    cart.clock_m2(12);
    require(cart.irq(), "330 restores a partially elapsed IRQ countdown");
}

void block3d_pic_required() {
    auto image = make_rom({.mapper = 355, .chr_size = 0, .chr_ram = 7});
    const auto program = image.bytes.size();
    constexpr std::pair<unsigned, std::size_t> invalid[]{{0, 0}, {0, 1024}, {1, 0}, {1, 1023}, {1, 1025},
                                                       {2, 1024}, {3, 1024}};
    Nes nes;
    std::string error;
    for (const auto& [count, size] : invalid) {
        image.bytes[14] = count;
        image.bytes.resize(program + size);
        require(!nes.load_rom(image.bytes, error) &&
                error == "NES mapper 355 requires one 1024-byte PIC16C54 program declared as a Misc ROM",
                "355 rejects a missing, undeclared or incorrectly sized PIC program");
    }
}

void block3d_pic() {
    using nespole::nes::MapperBusTestAccess;
    auto image = make_rom({.mapper = 355, .chr_size = 0, .flags = 1, .chr_ram = 7});
    image.bytes[14] = 1;
    const auto program = image.bytes.size();
    image.bytes.resize(program + 1024);
    const auto word = [&](unsigned address, std::uint16_t op) {
        image.bytes[program + address * 2] = op & 255;
        image.bytes[program + address * 2 + 1] = op >> 8;
    };
    word(511, 0xa00); // GOTO 0
    word(0, 0xc01); word(1, 0x025); // Set RA0 high before enabling output.
    word(2, 0xc0e); word(3, 0x005); // TRIS PORTA
    word(4, 0x7a6); word(5, 0x405); // Clear RA0 when RB5 (CPU A8) is low.
    word(6, 0x6a6); word(7, 0x505); // Set RA0 when RB5 is high.
    word(8, 0xa04);
    Runner run(image.bytes);
    auto& cart = MapperBusTestAccess::cartridge(run.nes);
    cart.power();
    const auto read_cycles = [&](unsigned count, std::uint16_t address) {
        for (unsigned i = 0; i < count; ++i) MapperBusTestAccess::read(run.nes, address);
    };
    require(run.cpu(0xe000) == 3 && cart.nametable(0x2400) == 0x400 && cart.peek_cpu(0x6000).mask == 0,
            "355 uses fixed 32 KiB PRG, hard-wired mirroring and no PRG RAM");
    cart.write_chr(0x1fff, 0x95);
    require(run.ppu(0x1fff) == 0x95, "355 has writable CHR RAM");
    require(!cart.irq(), "355 IRQ is inactive when RA0 is an input");
    read_cycles(31, 0x0000);
    require(!cart.irq(), "355 PIC retires one instruction per four M2 cycles and flushes a branch");
    read_cycles(1, 0x0000);
    require(cart.irq(), "355 PIC samples CPU RAM reads and asserts active-low IRQ");
    const auto state = run.save();
    for (unsigned i = 0; i < 48; ++i) MapperBusTestAccess::write(run.nes, 0x0100, 0);
    require(!cart.irq(), "355 PIC samples CPU A8 during writes independent of data");
    run.restore(state);
    require(cart.irq(), "355 restores PIC ports and IRQ level");
}

void fine_studio(unsigned submapper) {
    const auto image = make_rom({.mapper = 417, .submapper = submapper, .prg_size = 0x40000, .chr_size = 0x40000});
    Runner run(image.bytes);
    auto& cart = nespole::nes::MapperBusTestAccess::cartridge(run.nes);
    cart.write_cpu(0xff8c, 5, 0);
    cart.write_cpu(0x9f8d, 6, 1);
    cart.write_cpu(0xe00e, 7, 2);
    cart.write_cpu(0xe00f, 0, 3);
    cart.write_cpu(0xdf9e, 0x91, 4);
    cart.write_cpu(0xd7af, 0x62, 5);
    require(run.cpu(0x8000) == 5 && run.cpu(0xa000) == 6 && run.cpu(0xc000) == 7 &&
            run.cpu(0xe000) == 31 && run.ppu(0x0800) == 0x91 && run.ppu(0x1c00) == 0x62 &&
            cart.peek_cpu(0x6000).mask == 0, "417 PRG/CHR register mirrors and fixed ROM/open-bus windows");
    cart.write_cpu(0xcfdd, 1, 6);
    require(cart.nametable(0x2400) == (submapper ? 0 : 0x400) &&
            cart.nametable(0x2800) == (submapper ? 0x400 : 0),
            "417 each submapper routes CIRAM through its own independent register decode");
    cart.write_cpu(0xafbf, 0, 7);
    const unsigned period = submapper ? 4096 : 1024;
    for (unsigned i = 1; i < period; ++i) cart.clock_m2(i + 7);
    require(!cart.irq(), "417 IRQ stays inactive before its submapper's counter overflows");
    cart.clock_m2(period + 7);
    require(cart.irq(), "417 IRQ asserts on its submapper's counter overflow");
    cart.write_cpu(0x9fcb, 0xff, period + 8);
    require(!cart.irq(), "417 mirrored disable write acknowledges IRQ");
}

void croaky_karaoke() {
    const auto image = make_rom({.mapper = 476, .prg_size = 0x80000, .chr_size = 0, .chr_ram = 7});
    Runner run(image.bytes);
    auto& cart = nespole::nes::MapperBusTestAccess::cartridge(run.nes);
    require(run.cpu(0x8000) == 0 && run.cpu(0xc000) == 0 && cart.nametable(0x2400) == 0x400,
            "476 starts in mirrored 16 KiB mode with vertical mirroring");
    cart.write_cpu(0x5c0f, 5, 0);
    cart.write_cpu(0x5900, 7, 1);
    cart.write_cpu(0x5b00, 7, 2);
    cart.write_cpu(0x4000, 7, 3);
    cart.write_cpu(0x8000, 7, 4);
    require(run.cpu(0x8000) == 10 && run.cpu(0xc000) == 10 && cart.nametable(0x2400) == 0x400,
            "476 bank latch mirrors within $5xxx but ignores other registers and PRG writes");
    cart.write_chr(0x1234, 0x88);
    cart.write_cpu(0x56ff, 5, 5);
    require(run.cpu(0x8000) == 20 && run.cpu(0xc000) == 22 && cart.nametable(0x2400) == 0 &&
            run.ppu(0x1234) == 0x88 && cart.peek_cpu(0x5000).resolve(0xaf) == 0xaf &&
            cart.peek_cpu(0x6000).mask == 0, "476 mode switches PRG size and mirroring, not CHR RAM or open bus");
    const auto state = run.save();
    cart.reset();
    require(run.cpu(0xc000) == 0 && cart.nametable(0x2400) == 0x400, "476 clears its latches on reset");
    run.restore(state);
    require(run.cpu(0xc000) == 22 && cart.nametable(0x2400) == 0, "476 restores PRG and mirroring latches");
}

void daou_dis23c01() {
    using nespole::nes::MapperBusTestAccess;
    auto image = make_rom({.mapper = 156, .prg_size = 0x200000, .chr_size = 0x100000,
                           .format = RomFormat::INes, .flags = 1});
    auto chr = image.chr();
    for (unsigned bank = 0; bank < 1024; ++bank) chr[bank * 0x400 + 1] = bank >> 8;
    Runner koko(image.bytes);
    auto& fixed = MapperBusTestAccess::cartridge(koko.nes);
    require(fixed.peek_cpu(0x6000).mask == 0 && fixed.nametable(0x2c00) == 0,
            "156 without RAM or mirroring writes behaves as the fixed-CIRAM Koko Adventure board");

    image.bytes[8] = 1;
    Runner run(image.bytes);
    auto& cart = MapperBusTestAccess::cartridge(run.nes);
    require(run.cpu(0x8000) == 0 && run.cpu(0xc000) == 254 && cart.nametable(0x2c00) == 0,
            "156 starts with PRG bank zero, the last fixed bank, and lower CIRAM");
    cart.write_cpu(0x7fff, 0x5a, 0);
    cart.write_cpu(0xbff0, 0xff, 1);
    cart.write_cpu(0xfff0, 0xc1, 2);
    cart.write_cpu(0xfff4, 0xfe, 3);
    require(run.cpu(0x7fff) == 0x5a && run.cpu(0x8000) == 130 && run.cpu(0xfff0) == 255 &&
            cart.nametable(0x2400) == 0x400 && cart.nametable(0x2800) == 0,
            "156 has optional WRAM, mirrored write-only PRG/mirroring latches, and vertical mirroring on D0=0");
    cart.write_cpu(0xdf14, 0xff, 4);
    require(cart.nametable(0x2400) == 0 && cart.nametable(0x2800) == 0x400,
            "156 selects horizontal mirroring on D0=1");

    for (unsigned slot = 0; slot < 8; ++slot) {
        const auto reg = 0xef20 + (slot & 3) + (slot & 4) * 2;
        const unsigned high = (slot + 1) & 3;
        cart.write_cpu(reg + 4, 0xfc | high, 5 + slot * 2);
        cart.write_cpu(reg, 0x10 + slot, 6 + slot * 2);
        require(run.ppu(slot * 0x400) == 0x10 + slot && run.ppu(slot * 0x400 + 1) == high,
                "156 independently sets both halves of every ten-bit CHR register");
    }
    cart.write_chr(0x1400, 0xcc);
    require(run.ppu(0x1400) == 0x15, "156 does not write through to CHR ROM");
    const auto state = run.save();
    cart.reset();
    require(run.cpu(0x8000) == 130 && run.ppu(0x1400) == 0x15 && cart.nametable(0x2800) == 0x400,
            "156 has no mapper reset input");
    cart.power();
    require(run.cpu(0x8000) == 0 && run.ppu(0x1400) == 0 && cart.nametable(0x2400) == 0,
            "156 resets PRG, CHR, and CIRAM latches at power-on");
    run.restore(state);
    require(run.cpu(0x8000) == 130 && run.ppu(0x1400) == 0x15 && cart.nametable(0x2800) == 0x400,
            "156 restores its bank and mirroring latches");
}

void generals_son_mirroring() {
    const auto image = make_rom({.mapper = 156, .format = RomFormat::INes});
    Runner run(image.bytes);
    auto& cart = nespole::nes::MapperBusTestAccess::cartridge(run.nes);
    const auto nametables = [&] {
        return std::array{cart.nametable(0x2000), cart.nametable(0x2400),
                          cart.nametable(0x2800), cart.nametable(0x2c00)};
    };
    cart.write_cpu(0xc014, 0, 0);
    require(nametables() == std::array{0u, 0x400u, 0u, 0x400u},
            "General's Son $C014 D0=0 routes PPU A10 to CIRAM A10");
    cart.write_cpu(0xc014, 1, 1);
    require(nametables() == std::array{0u, 0u, 0x400u, 0x400u},
            "General's Son $C014 D0=1 routes PPU A11 to CIRAM A10");
}

void family_noraebang() {
    using nespole::nes::MapperBusTestAccess;
    const auto bare = make_rom({.mapper = 515, .prg_size = 0x100000, .chr_size = 0, .chr_ram = 7});
    Runner main_cart(bare.bytes);
    auto& bare_cart = MapperBusTestAccess::cartridge(main_cart.nes);
    require(bare_cart.peek_cpu(0x8000).mask == 0 && main_cart.cpu(0xc000) == 126,
            "515 leaves the absent expansion chip's window floating and fixes the last internal bank");
    bare_cart.write_cpu(0x8000, 0x81, 0);
    require(main_cart.cpu(0x8000) == 2, "515 D7 selects the internal chip even without an expansion");

    auto image = make_rom({.mapper = 515, .prg_size = 0x120000, .chr_size = 0, .flags = 1, .chr_ram = 7});
    boot(image, Program{0x4c, 0x00, 0xe1});
    Runner run(image.bytes);
    auto& cart = MapperBusTestAccess::cartridge(run.nes);
    const auto select = [&](std::uint16_t a, std::uint8_t v) { cart.write_cpu(a, v, 0); };
    require(run.cpu(0x8000) == 0 && run.cpu(0xc000) == 142 && cart.nametable(0x2400) == 0x400,
            "515 powers on in expansion bank zero with header mirroring");
    cart.write_chr(0x1234, 0x97);
    select(0x9ff0, 0x0b);
    select(0x9ff1, 0x83);
    select(0xc000, 0x83);
    require(run.cpu(0x8000) == 6, "515 mirrors expansion banks within their chip and decodes only $8000/$E00F");
    select(0x8000, 0xc3);
    require(run.cpu(0x8000) == 22 && run.cpu(0xc000) == 142 && run.ppu(0x1234) == 0x97,
            "515 mirrors internal banks within the last MiB and leaves CHR RAM unbanked");
    require(cart.peek_cpu(0x7ffe).mask == 0 && cart.read_cpu(0x7fff, 0xff).resolve(0xff) == 0x7f,
            "515 drives only D7 with quiet ADC data");

    std::uint64_t cycle = 0;
    const auto tick = [&](unsigned count) { for (unsigned i = 0; i < count; ++i) cart.clock_m2(++cycle); };
    const auto fm = [&](std::uint8_t reg, std::uint8_t value) {
        cart.write_cpu(0x7ffc, reg, cycle);
        tick(80);
        cart.write_cpu(0x7ffd, value, cycle);
        tick(80);
    };
    fm(0x0f, 0xa5);
    cart.write_cpu(0x7fff, 0, cycle);
    tick(80);
    require(cart.peek_cpu(0x6000).value == 5 && cart.read_cpu(0x7ffc, 0xff).resolve(0xff) == 5,
            "515 returns the YM2413 test register through its mirrored index port");

    fm(0x0f, 0);
    fm(0x30, 0x10);
    fm(0x10, 0x90);
    fm(0x20, 0x19);
    const auto state = run.save();
    const auto samples = [&] {
        std::array<float, 128> trace{};
        for (auto& sample : trace) {
            tick(36);
            sample = cart.sample_audio();
        }
        return trace;
    };
    const auto audio = samples();
    require(std::ranges::any_of(audio, [&](float sample) { return sample != audio.front(); }),
            "515 clocks melodic YM2413 output from CPU cycles");
    cart.reset();
    require(run.cpu(0x8000) == 22, "515 warm reset does not clear the bank latch");
    cart.power();
    require(run.cpu(0x8000) == 0 && cart.audio() == 0 && cart.peek_cpu(0x6000).value == 0,
            "515 power-on clears the bank latch and FM state");
    run.restore(state);
    require(run.cpu(0x8000) == 22 && samples() == audio, "515 restores bank and cycle-exact FM state");

    const auto mixed = [&](std::uint8_t dmc) {
        run.restore(state);
        MapperBusTestAccess::write(run.nes, 0x4011, dmc);
        std::vector<float> trace;
        for (unsigned i = 0; i < 1600; ++i) {
            run.nes.step(Step::Instruction);
            const auto samples = run.nes.audio_samples();
            trace.insert(trace.end(), samples.begin(), samples.end());
        }
        return trace;
    };
    const auto fm_only = mixed(0);
    require(std::ranges::any_of(fm_only, [](float sample) { return sample != 0; }),
            "515 routes FM output through the console mixer");
    require(mixed(127) == fm_only, "515 does not mix native APU audio into the FM output");
}

void daou_unsupported_submappers() {
    for (const auto mapper : {156u, 515u}) {
        require(!nespole::nes::find_mapper({mapper, 1}), "Daou has no assigned nonzero submappers");
    }
}

void bootleg_asic_unsupported_submappers() {
    for (const unsigned mapper : {326, 328, 330, 355, 417, 476}) {
        const unsigned submapper = mapper == 417 ? 2 : 1;
        const auto image = make_rom({.mapper = mapper, .submapper = submapper});
        nespole::nes::Cartridge cart;
        std::string error;
        require(!cart.load(image.bytes, error) && error == "Unsupported NES mapper " + std::to_string(mapper) +
                " submapper " + std::to_string(submapper), "Bootleg ASIC boards do not fall back for unknown submappers");
    }
}

void magic_card_latches() {
    using namespace nespole::nes;
    const auto check_mode = [](unsigned mapper, unsigned submapper, RomFormat format, unsigned mode) {
        const auto image = make_rom({.mapper = mapper, .submapper = submapper, .prg_size = 0x40000,
                                     .chr_size = 0x8000, .format = format, .flags = 3});
        Cartridge cart;
        std::string error;
        const auto loaded = cart.load(image.bytes, error);
        require(loaded, error);
        require(cart.nametable(0x2400) == 0x400 && cart.nametable(0x2800) == 0,
                "Magic Card starts with header mirroring");
        cart.write_cpu(0x8000, 0x36, 0);
        constexpr unsigned prg[][2]{{12, 14}, {26, 14}, {12, 30}, {30, 12},
                                    {12, 14}, {12, 14}, {12, 14}, {12, 14}};
        constexpr unsigned chr[]{0, 16, 0, 24, 16, 16, 0, 0};
        require(cart.peek_cpu(0x8000).value == prg[mode][0] &&
                cart.peek_cpu(0xc000).value == prg[mode][1] && cart.read_chr(0) == chr[mode],
                "Magic Card latch selects mode-specific PRG and preloaded CHR banks");
        cart.write_chr(0, 0x56);
        require(cart.read_chr(0) == (mode < 4 ? 0x56 : chr[mode]),
                "Magic Card latch modes select CHR write protection, not ROM vs RAM");
        cart.write_cpu(0x42fe, 0x10, 0);
        require(cart.nametable(0x2000) == 0x400 && cart.nametable(0x2800) == 0x400,
                "Magic Card can select one-screen page one");
        cart.write_cpu(0x6000, 0x12, 0);
        cart.write_cpu(0x4500, 0x52, 0);
        cart.write_cpu(0x6000, 0x34, 0);
        cart.write_cpu(0x4500, 0x42, 0);
        require(cart.peek_cpu(0x6000).value == 0x12 && cart.peek_cpu(0x8000).mask == 0xff,
                "Magic Card switches WRAM independently of PRG");
    };
    for (unsigned mode = 0; mode < 8; ++mode) check_mode(6, mode, RomFormat::Nes2, mode);
    check_mode(6, 0, RomFormat::INes, 1);
    check_mode(8, 0, RomFormat::INes, 4);
    require(!find_mapper({6, 8}) && !find_mapper({8, 4}) && !find_mapper({12, 2}) && !find_mapper({17, 4}),
            "Unassigned Magic Card submappers remain unsupported");
}

void magic_card_trainers() {
    using namespace nespole::nes;
    const auto test = [](unsigned mapper, unsigned submapper, std::uint16_t base) {
        auto image = make_rom({.mapper = mapper, .submapper = submapper, .prg_size = 0x8000,
                               .chr_size = 0, .flags = 2, .prg_ram = 0x70, .chr_ram = 0x70});
        Program game;
        game.store(0x21, 0x89);
        game.push_back(0x02);
        boot(image, game);
        Bytes trainer(RomHeader::trainer_size, 0);
        const bool returns = mapper != 17;
        Program init;
        init.store(0x20, 0x34);
        if (returns) init.push_back(0x60);
        else init.insert(init.end(), {0x4c, 0x00, 0xe1});
        std::ranges::copy(init, trainer.begin() + (returns ? 3 : 0));
        trainer.back() = 0x56;
        image.bytes[6] |= 4;
        image.bytes.insert(image.bytes.begin() + RomHeader::header_size, trainer.begin(), trainer.end());

        Runner run(image.bytes);
        require(run.cpu(base + 511) == 0x56, "Trainer is preloaded at the submapper's CPU address");
        require(run.nes.battery_file_size() == 0, "Magic Card RAM is volatile despite the header battery flag");
        run.cycles(50);
        require(run.cpu(0x20) == 0x34 && run.cpu(0x21) == 0x89,
                "Cold boot runs the trainer by its prescribed call/jump, then reaches the game");

        require(run.nes.debug_write(MemorySpace::Cpu, base + 511, 0x78), "Write trainer RAM");
        require(run.cpu(base + 511) == 0x78, "Trainer bytes can be written");
        require(run.nes.debug_write(MemorySpace::Wram, 0x20, 0), "Clear the trainer marker");
        run.nes.reset();
        run.cycles(30);
        require(run.cpu(base + 511) == 0x78 && run.cpu(0x20) == 0,
                "Warm reset neither reloads nor reruns the trainer");
        run.nes.power();
        require(run.cpu(base + 511) == 0x56, "Cold power reloads trainer data");
    };
    test(6, 1, 0x7000);
    test(12, 1, 0x7000);
    constexpr std::uint16_t trainer_bases[]{0x7000, 0x5d00, 0x5e00, 0x5f00};
    for (unsigned i = 0; i < std::size(trainer_bases); ++i) test(17, i, trainer_bases[i]);
}

void magic_card_windows() {
    using namespace nespole::nes;
    Cartridge cart;
    std::string error;
    const auto load = [&](const RomImage& image) {
        const auto loaded = cart.load(image.bytes, error);
        require(loaded, error);
    };
    const auto write = [&](std::uint16_t a, std::uint8_t v) { cart.write_cpu(a, v, 0); };
    const auto read = [&](std::uint16_t a) { return cart.peek_cpu(a).resolve(0xff); };
    const auto magic4 = make_rom({.mapper = 12, .submapper = 1, .prg_size = 0x20000, .chr_size = 0x40000});
    load(magic4);
    require(read(0x8000) == 12 && read(0xe000) == 15, "Magic Card 4M boots the last four advertised PRG banks");
    write(0x4504, 33);
    require(read(0x8000) == 8 && cart.read_chr(0x400) == 0,
            "The 4M card preloads CHR bytes into the PRG bank at $40000, not into PPU space");
    write(0x8000, 0x7e);
    require(read(0x8000) == 8, "PRG DRAM starts write protected");
    write(0x42fd, 0x20);
    write(0x8000, 0x7e);
    require(read(0x8000) == 0x7e, "The PRG window can be written when unprotected");
    cart.power();
    write(0x4504, 33);
    require(read(0x8000) == 8, "Cold power restores the original PRG preload");
    write(0x43fe, 3);
    write(0xa000, 0x16);
    require(read(0xa000) == 5, "2M mode uses the cartridge latch and the four 8 KiB windows");
    write(0x4504, 0x24);
    require(read(0x8000) == 9, "The register aliases the 2M window when 4M mode is disabled");

    const auto super = make_rom({.mapper = 17, .prg_size = 0x10000, .chr_size = 0x40000});
    load(super);
    require(read(0x8000) == 4 && read(0xe000) == 7 && cart.read_chr(0x1c00) == 7,
            "Super Magic Card starts with four PRG and eight sequential CHR windows");
    write(0x4517, 0xfa);
    require(cart.read_chr(0x1c00) == 0xfa, "1 KiB CHR mapping reaches the last 8 KiB of Super Magic Card RAM");
    write(0x4500, 0x45);
    write(0x4518, 0xfa);
    cart.write_nametable(0x2000, 0xbc, {});
    require(cart.read_chr(0x1c00) == 0xbc, "A CHR-backed nametable aliases the selected pattern bank");
    write(0x4500, 0x43);
    write(0x4510, 0x31);
    write(0x4511, 0x31);
    write(0x4512, 0x42);
    write(0x4513, 0x42);
    require(cart.read_chr(0x0400) == 0x31 && cart.read_chr(0x0fe8) == 0x33 &&
            cart.read_chr(0x0400) == 0x41,
            "MMC4-style PPU reads switch the 4 KiB page after the trigger fetch");
}

void magic_card_irqs() {
    using namespace nespole::nes;
    auto image = make_rom({.mapper = 17, .chr_size = 0});
    Program program;
    program.store(0x4502, 0xf8);
    program.store(0x4503, 0xff);
    program.insert(program.end(), {0xea, 0xea});
    program.store(0x4501, 0);
    program.push_back(0x02);
    boot(image, program);

    Runner run(image.bytes);
    const auto setup = run.cycles(12);
    const auto saved = run.save();
    const auto trace = run.cycles(30);
    require(setup.writes.size() == 2 && setup.writes.back().address == 0x4503 &&
            trace.irq_edges == std::vector{IrqEdge{setup.writes.back().cycle + 7, true},
                                          IrqEdge{setup.writes.back().cycle + 10, false}},
            "Super Magic Card asserts on the M2 overflow cycle and acknowledges on $4501");
    run.restore(saved);
    require(run.cycles(30) == trace, "Super Magic Card state preserves the pending M2 timer");

    Cartridge cart;
    std::string error;
    const auto load = [&](const RomImage& rom) {
        const auto loaded = cart.load(rom.bytes, error);
        require(loaded, error);
    };
    const auto write = [&](std::uint16_t a, std::uint8_t v) { cart.write_cpu(a, v, 0); };
    const auto ppu_address = [&](std::uint16_t a) {
        cart.ppu_bus({a, PpuBusPhase::Address, PpuFetch::BackgroundPattern, 0, 0, 0});
    };
    load(image);
    write(0x4500, 0x4f);
    write(0x4502, 0xfe);
    write(0x4503, 0xff);
    for (unsigned i = 0; i < 8; ++i) cart.clock_m2(i);
    ppu_address(0x1000);
    ppu_address(0x1000);
    require(!cart.irq(), "A12 mode ignores M2 and a held-high A12");
    ppu_address(0);
    ppu_address(0x1000);
    require(cart.irq(), "A12 mode clocks an unfiltered rising edge");
    write(0x4502, 0);
    require(!cart.irq(), "Writing the IRQ low byte acknowledges the pending interrupt");

    load(make_rom({.mapper = 6, .submapper = 1, .chr_size = 0}));
    write(0x4025, 0x80);
    for (unsigned i = 0; i < 149; ++i) cart.clock_m2(i);
    require(!cart.irq(), "Magic Card FDS data cadence is longer than 149 CPU cycles");
    cart.clock_m2(149);
    require(cart.irq(), "Magic Card raises the first FDS data IRQ at cycle 150");
    write(0x4024, 0);
    require(!cart.irq(), "Magic Card acknowledges its FDS data IRQ at $4024");
    for (unsigned i = 0; i < 148; ++i) cart.clock_m2(150 + i);
    require(!cart.irq(), "FDS data IRQ acknowledgement keeps the fractional timing phase");
    cart.clock_m2(298);
    require(cart.irq(), "Magic Card raises the next FDS data IRQ at cycle 299");
}

void sl5020b() {
    using namespace nespole::nes;
    auto image = make_rom({.mapper = 12, .chr_size = 0x80000, .format = RomFormat::INes});
    for (auto& value : image.chr().last(0x40000)) value ^= 0x80;
    Cartridge cart;
    std::string error;
    const auto loaded = cart.load(image.bytes, error);
    require(loaded, error);
    const auto write = [&](std::uint16_t a, std::uint8_t v) { cart.write_cpu(a, v, 0); };
    require(cart.peek_cpu(0x4132).resolve(0xff) == 0xfe && cart.peek_cpu(0x4032).mask == 0,
            "SL-5020B drives only the language bit at the GAL's mirrored address");
    write(0x5f00, 1);
    require(cart.read_chr(0) == 0x80 && cart.read_chr(0x1000) == 0,
            "SL-5020B GAL changes CHR A18 immediately, even through an address mirror");
    write(0x8000, 0x82);
    write(0x8001, 0x19);
    require(cart.read_chr(0) == 0x99 && cart.read_chr(0x1000) == 0,
            "SL-5020B outer CHR lines are tied to PPU A12, not MMC3 inversion");
    write(0x4132, 0x10);
    require(cart.read_chr(0) == 0x19 && cart.read_chr(0x1000) == 0x80,
            "SL-5020B independently drives the upper pattern table's CHR A18");

    const auto edge = [&] {
        cart.ppu_bus({0, PpuBusPhase::Address, PpuFetch::None, 0, 0, 0});
        for (unsigned i = 0; i < 3; ++i) cart.clock_m2(i);
        cart.ppu_bus({0x1000, PpuBusPhase::Address, PpuFetch::None, 0, 0, 0});
    };
    write(0xc000, 0);
    write(0xe001, 0);
    edge();
    require(!cart.irq(), "The SL-5020B MMC3A clone does not assert on an automatic zero reload");
    write(0xc001, 0);
    edge();
    require(cart.irq(), "An explicit MMC3A reload to zero interrupts");
    write(0xe000, 0);
    write(0xe001, 0);
    edge();
    require(!cart.irq(), "A steady zero does not reassert the MMC3A IRQ");
}

void builder() {
    using namespace nespole::nes;
    const auto image = make_rom({.mapper = 0xabc, .submapper = 14, .prg_size = 0xa000,
                                 .chr_size = 0x800, .flags = 2, .prg_ram = 0x70, .chr_ram = 5});
    const auto header = std::get<RomHeader>(parse_rom_header(image.bytes));
    require(header.mapper == 0xabc && header.submapper == 14 && header.prg_rom_size == 0xa000 &&
            header.chr_rom_size == 0x800 && header.prg_nvram_size == 0x2000 && header.chr_ram_size == 0x800,
            "NES 2.0 preserves 12+4-bit identity, exponent sizes, and RAM descriptors");
    const auto legacy = make_rom({.mapper = 66, .format = RomFormat::INes});
    require(std::get<RomHeader>(parse_rom_header(legacy.bytes)).mapper == 66,
            "iNES preserves both mapper nibbles");
}

void nrom() {
    auto image = make_rom({.prg_size = 0x4000, .chr_size = 0, .format = RomFormat::INes, .flags = 3});
    Program program;
    program.wait_for(ppu_ready);
    program.store(0x6000, 0x64);
    program.ppu_address(0x0020);
    program.store(0x2007, 0x25);
    program.ppu_address(0x2000);
    program.store(0x2007, 0x35);
    program.store(0x4015, 1);
    program.store(0x4000, 0xbf);
    program.store(0x4002, 0x40);
    program.store(0x4003, 0x08);
    const auto loop = 0xe100 + program.size();
    program.insert(program.end(), {0xe6, 0x00, 0x4c, std::uint8_t(loop), std::uint8_t(loop >> 8)});
    boot(image, program);
    Runner run(image.bytes);
    require(run.cpu(0x8100) == 0 && run.cpu(0xa100) == run.cpu(0xe100), "NROM-128 mirrors PRG");
    warm_ppu(run);
    const auto before = run.nes.debug_state();
    const auto init = run.cycles(80);
    const auto elapsed = run.nes.debug_state().cycles - before.cycles;
    require(elapsed >= 80 && elapsed < 85 && run.nes.debug_state().dot - before.dot == int(3 * elapsed),
            "CPU cycle budget stops at an instruction boundary and advances three PPU dots per cycle");
    require(!init.writes.empty() && init.writes.front().address == 0x6000 && init.writes.front().value == 0x64,
            "Trace records the first CPU write address and value");
    require(run.cpu(0x6000) == 0x64 && run.ppu(0x0020) == 0x25 &&
            run.ppu(0x2800) == 0x35 && run.ppu(0x2400) != 0x35, "PRG RAM, CHR RAM and vertical nametables");

    const auto checkpoint = run.save();
    const auto frame = run.nes.debug_state().frames;
    const auto trace = run.frames(2);
    const auto end = run.save();
    require(run.nes.debug_state().frames == frame + 2 && trace.samples > 1000 &&
            !trace.writes.empty() && trace.irq_edges.empty(), "Frame budget spans two frames, with audio and writes");
    run.restore(checkpoint);
    require(run.save() == checkpoint && run.frames(2) == trace && run.save() == end,
            "Restore reproduces bus writes, IRQ, audio sample hash and full state");
    run.restore(checkpoint);
    run.nes.set_audio_mute(1);
    const auto muted = run.frames(2);
    require(muted.samples == trace.samples && muted.audio_hash != trace.audio_hash,
            "Audio hash distinguishes muted pulse output");

    const Runner galaxian(make_rom({.prg_size = 0x2000}).bytes);
    require(galaxian.cpu(0x8000) == galaxian.cpu(0xa000) &&
            galaxian.cpu(0xa000) == galaxian.cpu(0xe000), "8 KiB NROM mirrors PRG in all four slots");
    Runner family_basic(make_rom({.flags = 2, .prg_ram = 0x50}).bytes);
    require(family_basic.cpu(0x8000) == 0 && family_basic.cpu(0xc000) == 2 &&
            family_basic.nes.debug_write(MemorySpace::Cpu, 0x6000, 0x37) &&
            family_basic.cpu(0x6800) == 0x37 && family_basic.cpu(0x7000) == 0x37,
            "NROM-256 keeps both PRG halves and mirrors Family BASIC's declared 2 KiB of NVRAM");
    auto nrom368_img = make_rom({.prg_size = 0xc000});
    nrom368_img.bytes[16 + 0x0800] = 0xa5;
    nrom368_img.bytes[16 + 0xbfff] = 0x5a;
    Runner nrom368(nrom368_img.bytes);
    require(nespole::nes::MapperBusTestAccess::cartridge(nrom368.nes).peek_cpu(0x47ff).mask == 0 &&
            nrom368.cpu(0x4800) == 0xa5 && nrom368.cpu(0xffff) == 0x5a,
            "NROM-368 maps 46 KiB of PRG-ROM at $4800-$FFFF and leaves $4020-$47FF unmapped");
}

void mmc1() {
    auto image = make_rom({.mapper = 1, .prg_size = 0x10000, .prg_ram = 7});
    Program program;
    program.wait_for(ppu_ready);
    program.serial(0xe000, 2);
    program.serial(0x8000, 0x0e);
    program.store(0x6000, 0xa6);
    program.ppu_address(0x2000);
    program.store(0x2007, 0x42);
    program.push_back(0x02);
    boot(image, program);
    Runner run(image.bytes);
    require(run.cpu(0x8000) == 0, "MMC1 starts at PRG bank zero");
    warm_ppu(run);
    run.cycles(100);
    require(run.cpu(0x8000) == 4 && run.cpu(0xc000) == 6, "MMC1 serial PRG and fixed-last slot");
    require(run.cpu(0x6000) == 0xa6 && run.ppu(0x2800) == 0x42 && run.ppu(0x2400) != 0x42,
            "MMC1 work RAM and vertical nametables");
    const auto state = run.save();
    run.nes.power();
    require(run.cpu(0x8000) == 0, "Power resets MMC1 bank select");
    run.restore(state);
    require(run.cpu(0x8000) == 4 && run.ppu(0x2800) == 0x42, "State restores MMC1 bank and nametable");
}

struct Mmc1Board : nespole::nes::Cartridge {
    explicit Mmc1Board(const RomSpec& spec) : Mmc1Board(make_rom(spec).bytes) {}
    explicit Mmc1Board(std::span<const std::uint8_t> image) {
        std::string error;
        const auto loaded = load(image, error);
        require(loaded, error);
    }

    void write(std::uint16_t address, std::uint8_t value) { write_cpu(address, value, cycle += 2); }
    void serial(std::uint16_t address, unsigned value) {
        for (unsigned bit = 0; bit < 5; ++bit) write(address, (value >> bit) & 1);
    }
    void a12(bool high) {
        using namespace nespole::nes;
        ppu_bus({std::uint16_t(high ? 0x1000 : 0), PpuBusPhase::Address, PpuFetch::None, 0, 0, 0});
    }

    std::uint64_t cycle{};
};

void reset_slrom_374() {
    using nespole::nes::MapperBusTestAccess;
    constexpr unsigned game_size = 0x20000;
    auto image = make_rom({.mapper = 374, .prg_size = 4 * game_size, .chr_size = 4 * game_size,
                           .flags = 2, .prg_ram = 0x70});
    for (unsigned game = 0; game < 4; ++game) {
        const auto entry = 0x100 * (game + 1);
        auto last = image.prg().subspan((game + 1) * game_size - 0x4000, 0x4000);
        Program program;
        program.store(0x0010, game + 1);
        program.push_back(0x02);
        std::copy(program.begin(), program.end(), last.begin() + entry);
        last[0x3ffc] = entry & 0xff;
        last[0x3ffd] = 0xc0 | (entry >> 8);
    }
    for (unsigned bank = 0; bank < 128; ++bank) image.chr()[bank * 0x1000] = bank;

    Runner run(image.bytes);
    auto& cart = MapperBusTestAccess::cartridge(run.nes);
    const auto boot_game = [&](unsigned game) {
        require(run.nes.debug_state().pc == 0xc100 + game * 0x100 &&
                run.cpu(0x8000) == game * 16 && run.cpu(0xc000) == game * 16 + 14 &&
                run.ppu(0) == game * 32 && run.ppu(0x1000) == game * 32 + 1 &&
                cart.nametable(0x2400) == 0, "374 reset boots in the selected 128 KiB MMC1 windows");
        run.cycles(20);
        require(run.cpu(0x0010) == game + 1, "374 executes the selected slot's reset program");
    };
    const auto serial = [&](std::uint16_t address, unsigned value) {
        for (unsigned bit = 0; bit < 5; ++bit) {
            MapperBusTestAccess::read(run.nes, 0x0010);
            MapperBusTestAccess::write(run.nes, address, (value >> bit) & 1);
        }
    };

    boot_game(0);
    MapperBusTestAccess::write(run.nes, 0x6000, 0x5a);
    for (unsigned game = 1; game <= 4; ++game) {
        serial(0x8000, 0x1e);
        serial(0xe000, 0x1d);
        serial(0xa000, 31);
        serial(0xc000, 18);
        const auto prg = (game - 1) * 16;
        const auto chr = (game - 1) * 32;
        require(run.cpu(0x8000) == prg + 10 && run.cpu(0xc000) == prg + 14,
                "374 masks the MMC1A PRG banks to the selected slot");
        require(run.ppu(0) == chr + 31 && run.ppu(0x1000) == chr + 18 && cart.nametable(0x2400) == 0x400,
                "374 banks the selected slot's CHR and honors MMC1 mirroring");
        require(run.cpu(0x6000) == 0x5a, "374 MMC1A leaves WRAM mapped with PRG bit 4 set");
        const auto saved = run.save();
        run.nes.reset();
        boot_game(game % 4);
        require(run.cpu(0x6000) == 0x5a, "374 warm reset preserves battery SRAM across slots");
        if (game == 3) {
            run.nes.power();
            boot_game(0);
            run.restore(saved);
            require(run.cpu(0x8000) == prg + 10 && run.ppu(0x1000) == chr + 18 && run.cpu(0x6000) == 0x5a,
                    "374 save states restore the game selector, MMC1 banks and SRAM");
            run.nes.reset();
            boot_game(3);
        }
    }
}

void sxrom() {
    for (const unsigned sub : {0u, 2u}) {
        Mmc1Board cart({.mapper = 1, .submapper = sub, .prg_size = 0x40000, .chr_size = 0, .prg_ram = 0x77});
        cart.write(0x6000, 0x31);
        cart.serial(0xa000, 8);
        cart.write(0x6000, 0x72);
        cart.serial(0xa000, 4);
        require(cart.peek_cpu(0x6000).value == 0x31, "SOROM uses CHR bit 3 for its two WRAM chips");
        cart.serial(0xa000, 8);
        require(cart.peek_cpu(0x6000).value == 0x72, "SOROM selects battery-backed RAM in bank one");
    }
    for (const unsigned sub : {0u, 4u}) {
        Mmc1Board cart({.mapper = 1, .submapper = sub, .prg_size = 0x80000, .chr_size = 0, .prg_ram = 9});
        for (unsigned bank = 0; bank < 4; ++bank) {
            cart.serial(0xa000, bank << 2);
            cart.write(0x6000, 0x41 + bank);
        }
        cart.serial(0xa000, 4);
        cart.serial(0xc000, 28);
        cart.serial(0x8000, 0x1c);
        cart.serial(0xe000, 3);
        require(cart.peek_cpu(0x6000).value == 0x42 && cart.peek_cpu(0x8000).value == 6 &&
                cart.peek_cpu(0xc000).value == 30, "SXROM uses the low CHR register when A12 is low");
        cart.a12(true);
        require(cart.peek_cpu(0x6000).value == 0x44 && cart.peek_cpu(0x8000).value == 38 &&
                cart.peek_cpu(0xc000).value == 62, "SXROM high CHR register selects WRAM and both PRG windows");
        cart.reset();
        require(cart.peek_cpu(0x8000).value == 38, "MMC1 preserves banks on warm reset");
    }
    Mmc1Board snrom({.mapper = 1, .prg_size = 0x40000, .chr_size = 0, .prg_ram = 7});
    snrom.write(0x6000, 0x19);
    snrom.serial(0xa000, 16);
    snrom.write(0x6000, 0x28);
    require(snrom.peek_cpu(0x6000).mask == 0, "SNROM's CHR bit 4 gates WRAM");
    snrom.serial(0xa000, 0);
    require(snrom.peek_cpu(0x6000).value == 0x19, "SNROM ignores writes with WRAM deselected");
    snrom.serial(0x8000, 8);
    snrom.serial(0xe000, 3);
    snrom.write_cpu(0xe000, 0, ++snrom.cycle);
    snrom.write_cpu(0xe000, 0x80, ++snrom.cycle);
    require(snrom.peek_cpu(0x8000).value == 6 && snrom.peek_cpu(0xc000).value == 30,
            "A bit-7 MMC1 reset is still honored on the second write of a consecutive pair");

    Mmc1Board szrom({.mapper = 1, .prg_size = 0x40000, .chr_size = 0x10000, .prg_ram = 0x77});
    szrom.write(0x6000, 0x33);
    szrom.serial(0xa000, 16);
    szrom.write(0x6000, 0x66);
    szrom.serial(0xa000, 8);
    require(szrom.peek_cpu(0x6000).value == 0x33 && szrom.read_chr(0) == 32,
            "SZROM uses CHR bit 4, not bit 3, to select WRAM");

    Mmc1Board kaiser({.mapper = 1, .submapper = 7, .flags = 1});
    kaiser.serial(0x8000, 0x0f);
    require(kaiser.nametable(0x2400) == 1024 && kaiser.nametable(0x2800) == 0,
            "KS-7058 keeps its hard-wired nametable arrangement");
}

void mmc1_trainer() {
    constexpr auto start = nespole::nes::RomHeader::header_size;
    constexpr auto size = nespole::nes::RomHeader::trainer_size;
    auto image = make_rom({.mapper = 1, .submapper = 2, .prg_size = 0x40000, .chr_size = 0,
                           .flags = 2, .prg_ram = 0x77});
    image.bytes[6] |= 4;
    image.bytes.insert(image.bytes.begin() + start, size, 0x9a);
    image.bytes[start + size - 1] = 0xb7;
    Mmc1Board cart(image.bytes);
    require(cart.peek_cpu(0x7000).value == 0x9a && cart.peek_cpu(0x71ff).value == 0xb7,
            "MMC1 trainer occupies $7000-$71FF in the boot WRAM bank");
    cart.serial(0xa000, 8);
    require(cart.peek_cpu(0x7000).value == 0 && cart.peek_cpu(0x71ff).value == 0,
            "MMC1 trainer does not seed the unselected battery RAM bank");
}

void mmc1a() {
    for (const auto& [mapper, sub] : {std::pair{155u, 0u}, std::pair{1u, 3u}, std::pair{1u, 0u}}) {
        Mmc1Board cart({.mapper = mapper, .submapper = sub, .prg_size = 0x40000, .prg_ram = 7});
        cart.serial(0xe000, 0x12);
        cart.write(0x6000, 0x75);
        const bool early = mapper == 155 || sub == 3;
        require(cart.peek_cpu(0x6000).resolve(0xab) == (early ? 0x75 : 0xab),
                "PRG bit 4 does not disable MMC1A WRAM");
        require(cart.peek_cpu(0x8000).value == 4 && cart.peek_cpu(0xc000).value == (early ? 14 : 30),
                "Only MMC1A routes PRG bit 3 directly to A17 when PRG bit 4 is set");
        cart.serial(0x8000, 8);
        cart.serial(0xe000, 0x1a);
        require(cart.peek_cpu(0x8000).value == (early ? 16 : 0) && cart.peek_cpu(0xc000).value == 20,
                "MMC1A's PRG A17 override applies to the fixed first bank too");
    }
}

void network_2me() {
    Mmc1Board cart({.mapper = 1, .submapper = 6, .chr_size = 0, .flags = 2, .prg_ram = 0x90});
    cart.write(0x6000, 0x37);
    cart.serial(0xa000, 4);
    cart.write(0x6000, 0x72);
    cart.a12(true);
    cart.serial(0xc000, 0);
    require(cart.peek_cpu(0x6000).value == 0x72, "2ME always uses CHR register zero for WRAM");

    const auto clock = [&](bool bit) {
        cart.serial(0xa000, 16 | unsigned(bit));
        cart.serial(0xa000, 18 | unsigned(bit));
    };
    const auto send = [&](unsigned bits, unsigned count) {
        while (count) clock((bits >> --count) & 1);
    };
    const auto select = [&](bool enabled) { cart.serial(0x8000, enabled ? 0x1d : 0x1c); };
    select(true);
    require(cart.peek_cpu(0x6000).mask == 0xff, "2ME EEPROM output is deselected by CHR bit 4");
    send(0x130, 9); // EWEN.
    select(false);
    select(true);
    send(0x145, 9); // WRITE word 5.
    send(0x946b, 16);
    select(false);
    select(true);
    send(0x185, 9); // READ word 5.
    require(cart.peek_cpu(0x6000).mask == 1 && cart.peek_cpu(0x6000).value == 0,
            "2ME READ starts with one driven dummy zero");
    unsigned value{};
    for (unsigned i = 0; i < 16; ++i) {
        clock(false);
        value = (value << 1) | cart.read_cpu(0x6000).value;
    }
    require(value == 0x946b, "2ME clocks a complete EEPROM word out MSB first");
    cart.serial(0xe000, 16);
    require(cart.peek_cpu(0x6000).mask == 0, "2ME PRG bit 4 gates EEPROM output");
    cart.serial(0xe000, 0);
    select(false);
    require(cart.peek_cpu(0x6000).mask == 0, "2ME EEPROM output floats when chip select is low");

    auto image = make_rom({.mapper = 1, .submapper = 6, .chr_size = 0, .flags = 2, .prg_ram = 0x90});
    Program program;
    const auto emit = [&](unsigned data, unsigned length) {
        while (length) {
            const auto bit = (data >> --length) & 1;
            program.serial(0xa000, 16 | bit);
            program.serial(0xa000, 18 | bit);
        }
    };
    program.serial(0x8000, 0x1d);
    emit(0x130, 9);
    program.serial(0x8000, 0x1c);
    program.serial(0x8000, 0x1d);
    emit(0x145, 9);
    emit(0x946b, 16);
    program.serial(0x8000, 0x1c);
    program.push_back(0x02);
    boot(image, program);
    Runner run(image.bytes);
    const auto erased = run.nes.save_battery_file();
    run.cycles(3000);
    const auto programmed = run.nes.save_battery_file();
    const auto snapshot = run.save();
    require(erased != programmed, "2ME EEPROM is included in the battery file");
    run.nes.power();
    require(run.nes.save_battery_file() == programmed, "2ME EEPROM survives a power cycle");
    require(run.nes.load_battery_file(erased) && run.nes.save_battery_file() == erased,
            "2ME EEPROM can be restored from a battery file");
    run.restore(snapshot);
    require(run.nes.save_battery_file() == programmed, "2ME EEPROM round-trips through save states");
}

void nes_event() {
    Mmc1Board cart({.mapper = 105, .prg_size = 0x40000, .chr_size = 0, .format = RomFormat::INes});
    require(cart.dip_value() == 4, "NES-EVENT defaults to the NWC tournament DIP setting");
    require(cart.dip_count() == 4 && cart.set_dip(0) && !cart.set_dip(16), "NES-EVENT exposes four DIP switches");
    cart.serial(0xa000, 0x18);
    cart.write(0x6000, 0x7a);
    require(cart.peek_cpu(0x6000).value == 0x7a, "NES-EVENT timer reset does not disable WRAM");
    require(cart.peek_cpu(0x8000).value == 0 && cart.peek_cpu(0xc000).value == 2,
            "NES-EVENT stays locked if bit 4 has never been written low");
    cart.serial(0xe000, 1);
    require(cart.peek_cpu(0x8000).value == 2 && cart.peek_cpu(0xc000).value == 2,
            "NES-EVENT lock only fixes the outer bank, not the MMC1's PRG A14");
    cart.serial(0xe000, 0);
    cart.serial(0xa000, 0);
    cart.serial(0xa000, 0x14);
    require(cart.peek_cpu(0x8000).value == 8 && cart.peek_cpu(0xc000).value == 10,
            "NES-EVENT unlocks lower-chip 32 KiB banking on a low-to-high initialization");
    cart.serial(0xa000, 0x18);
    cart.serial(0xe000, 3);
    require(cart.peek_cpu(0x8000).value == 22 && cart.peek_cpu(0xc000).value == 30,
            "NES-EVENT upper chip uses MMC1 banking relative to its own 128 KiB");
    cart.serial(0xa000, 8);
    for (unsigned i = 0; i < 0x1fffffff; ++i) cart.clock_m2(++cart.cycle);
    require(!cart.irq(), "NES-EVENT has not yet reached the first DIP threshold");
    require(cart.set_dip(1), "Change the NES-EVENT DIP setting");
    for (unsigned i = 0; i < 0x02000000; ++i) cart.clock_m2(++cart.cycle);
    require(!cart.irq(), "NES-EVENT DIP raises the IRQ threshold by 2^25 cycles");
    cart.clock_m2(++cart.cycle);
    require(cart.irq(), "NES-EVENT asserts IRQ on the exact M2 count");
    cart.serial(0xa000, 0x18);
    require(!cart.irq(), "NES-EVENT acknowledges IRQ on timer reset");
    cart.serial(0xe000, 0x13);
    require(cart.peek_cpu(0x6000).mask == 0, "NES-EVENT PRG bit 4 disables WRAM");
    cart.reset();
    require(cart.peek_cpu(0x8000).value == 0 && cart.dip_value() == 1,
            "NES-EVENT warm reset locks PRG banking but preserves DIP settings");
}

struct HomebrewBoard : nespole::nes::Cartridge {
    explicit HomebrewBoard(const RomSpec& spec) {
        std::string error;
        const auto loaded = load(make_rom(spec).bytes, error);
        require(loaded, error);
    }

    void write(std::uint16_t a, std::uint8_t v) { write_cpu(a, v, ++cycle); }
    unsigned prg(std::uint16_t a) const { return peek_cpu(a).resolve(0xff); }

    std::uint64_t cycle{};
};

void cne_240() {
    for (const bool sheng_huo : {false, true}) {
        auto image = make_rom({.mapper = 240, .prg_size = 0x20000, .chr_size = 0x20000,
                               .format = RomFormat::INes, .flags = 1});
        if (sheng_huo) {
            // No-Intro's Taiwan payload CRC, with no original ROM bytes.
            constexpr std::uint8_t suffix[]{0xa5, 0xa6, 0xc1, 0x0d};
            std::ranges::copy(suffix, image.bytes.end() - std::size(suffix));
            require(nespole::crc32(std::span(image.bytes).subspan(16)) == 0xdddc56b8u, "240 fixture CRC");
        }
        Runner run(image.bytes);
        auto& cart = nespole::nes::MapperBusTestAccess::cartridge(run.nes);
        const std::uint16_t latch = sheng_huo ? 0x4100 : 0x4800;
        const std::uint16_t other = sheng_huo ? 0x4800 : 0x4100;
        cart.write_cpu(other, 0x34, 1);
        cart.write_cpu(0x8000, 0x34, 2);
        require(run.cpu(0x8000) == 0 && run.ppu(0) == 0, "240 ignores writes outside its PCB decode");
        cart.write_cpu(latch, 0x23, 3);
        require(run.cpu(0x8000) == 8 && run.cpu(0xffff) == 11 && run.ppu(0) == 24 &&
                run.ppu(0x1fff) == 31 && cart.peek_cpu(latch).mask == 0,
                "240 switches 32 KiB PRG and 8 KiB CHR with a write-only latch");
        cart.write_cpu(sheng_huo ? 0x5f00 : 0x5fff, 0x32, 4);
        cart.write_cpu(0x6000, 0x5a, 5);
        cart.write_cpu(0x7fff, 0xa5, 6);
        cart.reset();
        require(run.cpu(0x8000) == 12 && run.ppu(0) == 16 && run.cpu(0x6000) == 0x5a &&
                run.cpu(0x7fff) == 0xa5 && cart.nametable(0x2800) == 0,
                "240 decodes mirrored writes and preserves banking, WRAM and header mirroring on reset");
        cart.power();
        require(run.cpu(0x8000) == 0 && run.ppu(0) == 0, "240 clears banking on power-on");
    }
}

void cne_240_patched() {
    using nespole::nes::MapperBusTestAccess;
    using nespole::nes::Nes;
    auto image = make_rom({.mapper = 240, .prg_size = 0x20000, .chr_size = 0x20000,
                           .format = RomFormat::INes, .flags = 1});
    constexpr std::uint8_t suffix[]{0xa5, 0xa6, 0xc1, 0x0d};
    std::ranges::copy(suffix, image.bytes.end() - std::size(suffix));
    require(nespole::crc32(std::span(image.bytes).subspan(16)) == 0xdddc56b8u, "240 fixture CRC");
    const Bytes ips{'P', 'A', 'T', 'C', 'H', 1, 0, 0x10, 0, 1, 0x96, 'E', 'O', 'F'};
    std::string error;
    const auto patched = nespole::apply_patch(image.bytes, ips, error);
    require(patched.has_value(), error);
    require(nespole::crc32(std::span(*patched).subspan(16)) != 0xdddc56b8u, "IPS changes the mapper 240 CRC");

    Nes nes;
    nespole::System& system = nes;
    require(system.load_patched_rom(*patched, image.bytes, error), error);
    auto& cart = MapperBusTestAccess::cartridge(nes);
    cart.write_cpu(0x4100, 0x23, 1);
    require(nes.peek(0x8000) == 0x96 && nes.debug_read(MemorySpace::Ppu, 0) == 24,
            "Patched Sheng Huo must keep the $4100 decode and expose the patched PRG bank");
    cart.write_cpu(0x4800, 0x11, 2);
    require(nes.peek(0x8000) == 0x96, "Patched Sheng Huo must not also enable the Jing Ke decode");

    auto restore_ips = ips;
    restore_ips[10] = image.bytes[0x10010];
    const auto restored = nespole::apply_patch(*patched, restore_ips, error);
    require(restored && *restored == image.bytes, "IPS restores the known Sheng Huo payload");
    require(system.load_patched_rom(*restored, *patched, error), error);
    cart.write_cpu(0x4100, 0x23, 1);
    require(nes.peek(0x8000) == 8 && nes.debug_read(MemorySpace::Ppu, 0) == 24,
            "A patch that produces the known Sheng Huo payload must enable the $4100 decode");
    cart.write_cpu(0x4800, 0x11, 2);
    require(nes.peek(0x8000) == 8, "A patch that produces Sheng Huo must not enable the Jing Ke decode");
}

void cne_244() {
    HomebrewBoard cart({.mapper = 244, .prg_size = 0x20000, .chr_size = 0x10000});
    require(cart.prg(0x8000) == 0 && cart.read_chr(0) == 0, "244 starts at bank zero");
    cart.write(0xffff, 0x11);
    require(cart.prg(0x8000) == 8 && cart.read_chr(0) == 0, "244 permutes PRG independently");
    cart.write(0x8000, 0x4b);
    require(cart.prg(0x8000) == 8 && cart.read_chr(0) == 48, "244 permutes CHR independently");
    cart.write(0xc000, 0xfe);
    cart.write(0x7fff, 0x03);
    cart.reset();
    require(cart.prg(0x8000) == 8 && cart.read_chr(0) == 8 && cart.peek_cpu(0x7fff).mask == 0 &&
            cart.nametable(0x2400) == 0 && cart.nametable(0x2800) == 0x400,
            "244 preserves banks on reset, ignores D7 and has no WRAM or mirroring control");
    cart.power();
    require(cart.prg(0x8000) == 0 && cart.read_chr(0) == 0, "244 clears banking on power-on");
}

void cne_246() {
    auto image = make_rom({.mapper = 246, .prg_size = 0x80000, .chr_size = 0x80000,
                           .format = RomFormat::INes, .flags = 3});
    Program program;
    program.store(0x6018, 0xc5);
    program.store(0x601d, 0x85);
    program.push_back(0x02);
    boot(image, program);
    image.chr()[0x85 * 0x800] = 0x95;
    Runner run(image.bytes);
    auto& cart = nespole::nes::MapperBusTestAccess::cartridge(run.nes);
    require(run.cpu(0xe000) == 63 && run.nes.debug_state().pc == 0xe100 &&
            run.nes.battery_ram().size() == 0x800, "246 boots from the last bank with 2 KiB of battery RAM");
    run.cycles(12);
    require(run.cpu(0x8000) == 5 && run.ppu(0x0800) == 0x95,
            "246 switches an 8 KiB PRG and a 2 KiB CHR slot via CPU writes to mirrored registers");
    cart.write_cpu(0x6001, 0x21, 1);
    cart.write_cpu(0x6002, 0x22, 2);
    cart.write_cpu(0x6003, 0x03, 3);
    cart.write_cpu(0x6004, 0x22, 4);
    cart.write_cpu(0x6006, 0x23, 5);
    cart.write_cpu(0x6007, 0x24, 6);
    cart.write_cpu(0x6023, 0x12, 7);
    cart.write_cpu(0x67ff, 0x12, 8);
    cart.write_cpu(0x6800, 0x5a, 9);
    cart.write_cpu(0x6fff, 0xa5, 10);
    cart.write_cpu(0x7000, 0xff, 11);
    require(run.cpu(0xa000) == 33 && run.cpu(0xc000) == 34 && run.cpu(0xe000) == 3 &&
            run.ppu(0) == 0x44 && run.ppu(0x1000) == 0x46 && run.ppu(0x1800) == 0x48,
            "246 decodes independent banks without aliasing registers beyond $601F");
    for (std::uint16_t address : {0xffe4, 0xffec, 0xfff4, 0xfffc}) {
        require(cart.peek_cpu(address - 1).value == 3 && cart.peek_cpu(address).value == 19 &&
                cart.read_cpu(address + 3).value == 19, "246 forces PRG A17 only in vector ranges");
    }
    require(cart.read_cpu(0x6000).mask == 0 && cart.read_cpu(0x67ff).mask == 0 &&
            cart.read_cpu(0x7000).mask == 0 && run.cpu(0x6800) == 0x5a && run.cpu(0x6fff) == 0xa5 &&
            cart.nametable(0x2800) == 0,
            "246 restricts RAM readback to $6800-$6FFF, with header mirroring");
    const auto saved = run.save();
    cart.reset();
    require(run.cpu(0xe000) == 3 && run.cpu(0xfffc) == 19, "246 warm reset does not reset the final bank latch");
    cart.power();
    require(run.cpu(0xe000) == 63 && run.cpu(0x6800) == 0x5a, "246 power initializes banking but preserves NVRAM");
    run.restore(saved);
    require(run.cpu(0xe000) == 3 && run.ppu(0x1800) == 0x48 && run.cpu(0x6fff) == 0xa5,
            "246 restores bank registers and RAM");
}

void impact_soft_mmc3_banking() {
    using namespace nespole::nes;
    const auto rise = [](HomebrewBoard& cart) {
        cart.ppu_bus({0, PpuBusPhase::Address, PpuFetch::None, 0, 0, 0});
        for (unsigned i = 0; i < 3; ++i) cart.clock_m2(++cart.cycle);
        cart.ppu_bus({0x1000, PpuBusPhase::Address, PpuFetch::None, 0, 0, 0});
    };
    for (unsigned submapper : {0u, 1u}) {
        HomebrewBoard cart({.mapper = 406, .submapper = submapper, .prg_size = 0x80000,
                            .chr_size = 0x40000, .flags = 2, .prg_ram = 0x70});
        const std::uint16_t select = submapper ? 0xe000 : 0x8000;
        const std::uint16_t data = select + (submapper ? 1 : 2);
        cart.write(select, 6);
        cart.write(data, 9);
        require(cart.prg(0x8000) == 9 && cart.prg(0xc000) == 62 && cart.prg(0xe000) == 63,
                "Haradius PRG bank data follows the submapper wiring");
        cart.write(select, 0x46);
        require(cart.prg(0x8000) == 62 && cart.prg(0xc000) == 9, "Haradius preserves the MMC3 PRG flip");
        cart.write(select, 0x80);
        cart.write(data, 0x19);
        require(cart.read_chr(0x1000) == 0x18 && cart.read_chr(0x1400) == 0x19,
                "Haradius preserves MMC3 CHR pairs and the CHR flip");
        cart.write(0xa000, 1);
        require(cart.nametable(0x2400) == 0, "Haradius retains MMC3 mirroring control");
        const std::uint16_t irq_disable = submapper ? 0x8000 : 0xe000;
        const std::uint16_t irq_enable = irq_disable + (submapper ? 1 : 2);
        cart.write(0xc000, 1);
        cart.write(submapper ? 0xc001 : 0xc002, 0);
        cart.write(irq_enable, 0);
        rise(cart);
        require(!cart.irq(), "Haradius first qualified rising edge reloads the counter");
        rise(cart);
        require(cart.irq(), "Haradius asserts MMC3 IRQ on the second qualified rising edge");
        cart.write(irq_disable, 0);
        require(!cart.irq(), "Haradius acknowledges IRQ through the variant register");
        cart.write(0x6000, 0x5a);
        require(cart.peek_cpu(0x6000).mask == 0, "Haradius has no WRAM even with a RAM declaration");
    }

    HomebrewBoard cart({.mapper = 451, .prg_size = 0x80000, .chr_size = 0, .chr_ram = 7});
    require(cart.prg(0xa000) == 0x10 && cart.prg(0xc000) == 0x20, "Haratyler powers up in bank zero");
    for (unsigned a = 0; a < 4; ++a) {
        const unsigned bank = ((a & 2) << 2) | (a & 1);
        cart.write(0xfabc + a, 0xff);
        require(cart.prg(0x8000) == 0 && cart.prg(0xa000) == 0x10 + bank &&
                    cart.prg(0xc000) == 0x20 + bank && cart.prg(0xe000) == 0x30,
                "Haratyler decodes the two address bits into its fixed and switchable PRG slots");
    }
    cart.write_chr(0x1234, 0x92);
    cart.write(0xe002, 1);
    require(cart.read_chr(0x1234) == 0, "Haratyler's two CHR RAM banks are distinct");
    cart.write_chr(0x1234, 0x48);
    cart.write(0xe001, 0);
    require(cart.read_chr(0x1234) == 0x92, "PRG A16 does not select the Haratyler CHR RAM bank");
    cart.write(0xe000, 0);
    require(cart.read_chr(0x1234) == 0x48, "Haratyler retains both 8 KiB CHR RAM banks");
    cart.write(0xb001, 0);
    require(cart.nametable(0x2400) == 0, "Haratyler A0 selects horizontal mirroring");
    cart.write(0xb000, 1);
    require(cart.nametable(0x2400) == 0x400, "Haratyler A0 selects vertical mirroring");
    cart.write(0xd002, 0xff);
    rise(cart);
    require(!cart.irq(), "Haratyler IRQ address $02 reloads the counter to one");
    rise(cart);
    require(cart.irq(), "Haratyler's second qualified edge drives IRQ");
    cart.write(0xcaff, 2);
    require(!cart.irq(), "Haratyler IRQ address $FF acknowledges IRQ");
    rise(cart);
    rise(cart);
    require(!cart.irq(), "Haratyler IRQ address $FF also disables IRQ");
}

void impact_soft_flash() {
    using namespace nespole::nes;
    for (const auto& [mapper, submapper] : std::array{std::pair{406u, 0u}, std::pair{406u, 1u},
                                                    std::pair{451u, 0u}}) {
        const bool haradius = mapper == 406;
        const RomSpec spec{.mapper = mapper, .submapper = submapper, .prg_size = 0x80000,
                           .chr_size = haradius ? 0x40000u : 0u};
        const auto image = make_rom(spec);
        Runner run(image.bytes);
        auto& cart = MapperBusTestAccess::cartridge(run.nes);
        std::uint64_t cycle{};
        const auto bank = [&](Cartridge& target) {
            if (haradius) {
                target.write_cpu(submapper ? 0xe000 : 0x8000, 7, ++cycle);
                target.write_cpu(submapper ? 0xe001 : 0x8002, 5, ++cycle);
            } else target.write_cpu(0xe003, 0, ++cycle);
        };
        const auto write = [&](std::uint16_t a, std::uint8_t v) { cart.write_cpu(a, v, ++cycle); };
        const std::uint16_t first = haradius ? 0xd555 : 0x9555;
        const std::uint16_t second = haradius ? 0xaaaa : 0x92aa;
        const auto unlock = [&] { write(first, 0xaa); write(second, 0x55); };
        const auto command = [&](std::uint8_t value) { unlock(); write(first, value); };
        const auto clock = [&](unsigned cycles) {
            for (unsigned i = 0; i < cycles; ++i) cart.clock_m2(++cycle);
        };

        write(first, 0xaa);
        write(second ^ 1, 0x55);
        write(first, 0x90);
        require(run.cpu(0x8000) == 0, "Impact Soft flash rejects a malformed unlock sequence");
        if (haradius) {
            command(0x90);
            require(run.cpu(0x8000) == 0, "Haradius unlock needs the mapped physical flash address");
        }
        bank(cart);
        command(0x90);
        const unsigned manufacturer = haradius ? (submapper ? 0x01 : 0xc2) : 0x37;
        const unsigned device = haradius ? 0xa4 : 0x86;
        require(run.cpu(0x8000) == manufacturer && cart.read_cpu(0xe001).value == device,
                "Each Impact Soft flash chip returns its software ID on reads and peeks");
        write(0xa000, 0xf0);
        require(run.cpu(0x8000) == 0 && cart.peek_cpu(0x6000).mask == 0 &&
                    run.nes.battery_ram().empty(), "Flash reset returns to the array without exposing WRAM");

        command(0x80);
        unlock();
        write(0xa123, 0x30);
        const auto busy = run.cpu(0xa123);
        clock(1);
        require((busy ^ run.cpu(0xa123)) == 0x40 && !(busy & 0x80),
                "Erase reports a busy status before completion");
        clock(0xffff);
        require(run.cpu(0xa123) == 0xff && run.cpu(0xc000) == (haradius ? 62 : 0x29) &&
                    run.cpu(0x8000) == (haradius ? 0xff : 0),
                "Only the selected 64 KiB flash sector is erased");

        unlock();
        const auto checkpoint = run.save();
        const auto erased = run.nes.save_battery_file();
        require(!erased.empty(), "Impact Soft flash persists without the iNES battery flag");
        const auto program = [&] {
            write(first, 0xa0);
            write(0xa123, 0xf0);
            command(0xa0);
            write(0xa123, 0x5f);
            require(run.cpu(0xa123) == 0x50, "Flash programming only clears bits, including a data byte of $F0");
            return run.nes.save_battery_file();
        };
        const auto programmed = program();
        run.restore(checkpoint);
        require(run.cpu(0xa123) == 0xff && program() == programmed && programmed != erased,
                "Savestate restores the selected bank, flash contents and partial unlock");
        run.nes.power();
        require(run.nes.save_battery_file() == programmed, "Power preserves programmed flash");
        Runner restored(image.bytes);
        require(restored.nes.load_battery_file(programmed), "Reload an Impact Soft flash sidecar");
        bank(MapperBusTestAccess::cartridge(restored.nes));
        require(restored.cpu(0xa123) == 0x50, "Reloaded flash is visible in the selected bank");

        bank(cart);
        command(0x80);
        unlock();
        write(first, 0x10);
        clock(0x80000);
        require(run.cpu(0x8000) == 0xff && run.cpu(0xa123) == 0xff && run.cpu(0xffff) == 0xff,
                "Chip erase spans all Impact Soft flash banks");
    }
}

void impact_soft_im1() {
    using namespace nespole::nes;
    Runner run(make_rom({.mapper = 471, .prg_size = 0x10000, .chr_size = 0x4000, .flags = 1}).bytes);
    auto& cart = MapperBusTestAccess::cartridge(run.nes);
    const auto address = [&](std::uint16_t a) {
        cart.ppu_bus({a, PpuBusPhase::Address, PpuFetch::None, 0, 0, 0});
    };
    require(run.cpu(0x8000) == 0 && cart.read_chr(0) == 0 && run.nes.save_battery_file().empty(),
            "Impact Soft IM1 starts in bank zero and has no flash");
    address(0x1000);
    require(!cart.irq(), "IM1 does not fire on a rising edge");
    address(0x0000);
    require(cart.irq(), "IM1 fires on an unfiltered falling edge");
    cart.write_cpu(0xe003, 0, 0);
    require(!cart.irq() && run.cpu(0x8000) == 4 && cart.read_chr(0) == 8 &&
                cart.nametable(0x2400) == 0x400, "IM1 latches A0, acknowledges IRQ, and leaves mirroring hardwired");
    address(0x1000);
    const auto checkpoint = run.save();
    address(0x2000);
    require(cart.irq(), "IM1 detects a falling A12 even on a nametable address");
    cart.write_cpu(0xfffe, 1, 0);
    address(0);
    require(!cart.irq() && run.cpu(0x8000) == 0 && cart.read_chr(0) == 0,
            "An even write selects bank zero; a steady low A12 does not retrigger IRQ");
    run.restore(checkpoint);
    address(0);
    require(cart.irq() && run.cpu(0x8000) == 4, "Savestate restores IM1 banking and the previous A12 level");
}

void impact_soft_invalid_headers() {
    nespole::nes::Cartridge cart;
    for (const auto& [mapper, submapper] : std::array{std::pair{406u, 2u}, std::pair{451u, 1u},
                                                    std::pair{471u, 1u}}) {
        std::string error;
        require(!cart.load(make_rom({.mapper = mapper, .submapper = submapper}).bytes, error) &&
                    error == "Unsupported NES mapper " + std::to_string(mapper) +
                                 " submapper " + std::to_string(submapper),
                "Unregistered Impact Soft submappers are rejected");
    }
    for (unsigned mapper : {406u, 451u}) {
        std::string error;
        require(!cart.load(make_rom({.mapper = mapper, .chr_size = 0}).bytes, error) &&
                    error == "Truncated or unsupported NES ROM layout", "Reject an undersized flash image");
    }
}

void sl1632() {
    using namespace nespole::nes;
    auto image = make_rom({.mapper = 14, .prg_size = 0x40000, .chr_size = 0x80000, .format = RomFormat::INes});
    for (unsigned i = 256; i < 512; ++i) image.chr()[i * 0x400] ^= 0x80;
    Runner run(image.bytes);
    auto& cart = MapperBusTestAccess::cartridge(run.nes);
    const auto write = [&](auto a, auto v) { cart.write_cpu(a, v, 0); };
    write(0x8fff, 0xe5);
    write(0xbffc, 3);
    write(0xbffd, 1);
    write(0xa130, 7);
    require(cart.peek_cpu(0x8000).value == 5 && cart.peek_cpu(0xa000).value == 7 &&
            cart.peek_cpu(0xe000).value == 31 && cart.read_chr(0) == 0x13,
            "SL-1632 powers on in VRC2 mode with mirrored PRG and split CHR latches");
    write(0xa131, 0xaa);
    write(0x8000, 0x46);
    write(0x8001, 9);
    require(cart.peek_cpu(0x8000).value == 30 && cart.peek_cpu(0xc000).value == 9 &&
            cart.read_chr(0) == 0x80 && cart.read_chr(0x1000) == 0x84 && cart.read_chr(0x1800) == 0x86,
            "SL-1632 selects MMC3 PRG inversion and three CHR A18 outputs");
    const auto state = run.save();
    write(0xa131, 0x20);
    require(cart.peek_cpu(0xa000).value == 7 && cart.read_chr(0) == 0x13 &&
            cart.read_chr(0x1000) == 0x84 && cart.read_chr(0x1800) == 6,
            "SL-1632 supervisor does not overwrite VRC2 PRG and drives CHR A18 in VRC2 mode");
    run.restore(state);
    cart.reset();
    require(cart.peek_cpu(0xc000).value == 9 && cart.read_chr(0x1800) == 0x86,
            "SL-1632 save state restores the selected ASIC and warm reset preserves it");
    cart.power();
    require(cart.peek_cpu(0x8000).value == 0 && cart.read_chr(0x1800) == 6,
            "SL-1632 power restores its initial VRC2 mode and latches");
    require(!find_mapper({14, 1}), "SL-1632 does not fall back for unknown NES 2.0 submappers");
}

void somari() {
    using namespace nespole::nes;
    for (unsigned sub : {0u, 1u, 2u}) {
        auto image = make_rom({.mapper = 116, .submapper = sub, .prg_size = 0x40000, .chr_size = 0x80000});
        image.chr()[0x40000 + 0x3fc00] = 0xc9;
        Runner run(image.bytes);
        auto& cart = MapperBusTestAccess::cartridge(run.nes);
        std::uint64_t cycle = 0;
        const auto write = [&](auto a, auto v) { cart.write_cpu(a, v, cycle += 2); };
        const auto serial = [&](auto a, unsigned v) {
            for (unsigned bit = 0; bit < 5; ++bit) write(a, (v >> bit) & 1);
        };
        require(cart.peek_cpu(0xa000).value == 1 && cart.read_chr(0x1800) == 6,
                "SOMARI powers on in MMC3 mode");
        write(0x8000, 6);
        write(0x8001, 11);
        write(0xa000, 1);
        write(0x4000, 0);
        write(0x6100, 0);
        require(cart.peek_cpu(0x8000).value == 11 && cart.nametable(0x2400) == 0,
                "SOMARI supervisor ignores writes outside its expansion range");
        write(0x5fff, 4);
        require(cart.read_chr(0) == 0xc9 && cart.read_chr(0x1c00) == 0xc9,
                "SOMARI VRC2 starts with all CHR registers at FF, with supervisor-controlled CHR A18");
        write(0x8abc, 5);
        write(0x9abc, 0);
        write(0xaabc, 7);
        require(cart.peek_cpu(0x8000).value == 5 && cart.peek_cpu(0xa000).value == 7 &&
                cart.nametable(0x2400) == 0x400,
                "SOMARI decodes VRC2 PRG and mirror register mirrors independently of MMC3");
        write(0x4100, 1);
        require(cart.peek_cpu(0x8000).value == 11 && cart.nametable(0x2400) == 0,
                "SOMARI restores the independent MMC3 PRG and mirror latches");
        write(0xc000, 0);
        write(0xe001, 0);
        for (unsigned i = 0; i < 3; ++i) cart.clock_m2(i);
        cart.ppu_bus({0x1000, PpuBusPhase::Address, PpuFetch::None, 9, 0, 9});
        require(cart.irq(), "SOMARI routes the IRQ from the active MMC3 chip");
        write(0x4100, 3);
        require(!cart.irq(), "SOMARI disconnects the MMC3 IRQ in MMC1 mode");
        serial(0xe000, 6);
        serial(0xa000, 2);
        require(cart.peek_cpu(0x8000).value == (sub == 2 ? 6 : 12) &&
                cart.peek_cpu(0xc000).value == (sub == 2 ? 14 : 30) && cart.read_chr(0) == 8,
                "SOMARI selects MMC1 banks, with Huang-2 dropping the low PRG bank bit");
        write(0xe000, 0);
        write(0xe000, 1);
        write(0x4100, 1);
        write(0x4100, 2);
        for (unsigned i = 0; i < 3; ++i) write(0xe000, 0);
        require(cart.peek_cpu(0x8000).value == (sub == 1 ? 4 : sub == 2 ? 6 : 12),
                "Only the SOMARI-P Huang-1 PAL retains a partial MMC1 serial load across mode changes");
    }

    HomebrewBoard legacy({.mapper = 116, .prg_size = 0x20000, .chr_size = 0x20000, .format = RomFormat::INes});
    legacy.write(0x4100, 2);
    for (unsigned bit = 0; bit < 5; ++bit) {
        ++legacy.cycle;
        legacy.write(0xe000, (6 >> bit) & 1);
    }
    require(legacy.prg(0x8000) == 6, "Legacy 128 KiB/128 KiB SOMARI identifies the Huang-2 PCB");

    constexpr std::array prg_bases{0u, 32u, 48u, 64u, 80u};
    auto image = make_rom({.mapper = 116, .submapper = 3, .prg_size = 0xc0000, .chr_size = 0xc0000});
    for (unsigned i = 0; i < 768; ++i) image.chr()[i * 0x400] = i / 128;
    Runner run(image.bytes);
    auto& cart = MapperBusTestAccess::cartridge(run.nes);
    for (unsigned game = 0; game < prg_bases.size(); ++game) {
        require(cart.peek_cpu(0x8000).value == prg_bases[game] &&
                cart.peek_cpu(0xe000).value == prg_bases[game] + (game ? 15 : 31) &&
                cart.read_chr(0) == (game ? game + 1 : 0),
                "SL-FC5-1 reset selects the next game's PRG/CHR windows and starts in MMC3 mode");
        cart.write_cpu(0x4100, 2, 0);
        require(cart.peek_cpu(0xc000).value == prg_bases[game] + (game ? 14 : 30) &&
                cart.read_chr(0) == (game ? game + 1 : 0),
                "SL-FC5-1 applies its game windows in MMC1 mode too");
        cart.reset();
    }
    require(cart.peek_cpu(0xe000).value == 31, "SL-FC5-1 cycles back to the first game after five resets");
    cart.reset();
    const auto state = run.save();
    cart.power();
    require(cart.peek_cpu(0x8000).value == 0, "SL-FC5-1 power starts at the first game");
    run.restore(state);
    require(cart.peek_cpu(0x8000).value == 32, "SL-FC5-1 saves the reset-selected game");
    require(!find_mapper({116, 4}), "SOMARI rejects undefined NES 2.0 PCB variants");
}

void gouder37017() {
    using namespace nespole::nes;
    auto image = make_rom({.mapper = 208, .prg_size = 0x20000, .chr_size = 0x40000, .format = RomFormat::INes});
    Runner run(image.bytes);
    auto& cart = MapperBusTestAccess::cartridge(run.nes);
    const auto write = [&](auto a, auto v) { cart.write_cpu(a, v, 0); };
    require(cart.peek_cpu(0x8000).value == 12 && cart.peek_cpu(0xffff).value == 15 &&
            cart.nametable(0x2400) == 0x400 && cart.peek_cpu(0x5800).value == 0,
            "SL-37017 powers on in the last PRG page with vertical mirroring and cleared protection");
    write(0x4fff, 0x21);
    require(cart.peek_cpu(0x8000).value == 4 && cart.nametable(0x2400) == 0,
            "SL-37017 decodes the low PRG bank bit and horizontal mirroring");
    write(0x6fff, 0x10);
    write(0x8000, 0x80);
    write(0x8001, 7);
    write(0xa000, 1);
    require(cart.peek_cpu(0x8000).value == 8 && cart.peek_cpu(0xffff).value == 11 &&
            cart.read_chr(0x1000) == 6 && cart.nametable(0x2400) == 0x400,
            "SL-37017 mirrors the PRG latch at $6800 but takes CHR inversion from MMC3");
    write(0x57ff, 0x1a);
    write(0x5ff8, 0x5d);
    write(0x5801, 0x35);
    write(0x5000, 0xc2);
    write(0x5ffe, 0x93);
    require(cart.read_cpu(0x5800).resolve(0xff) == 0x4c && cart.peek_cpu(0x5ff9).value == 0x24 &&
            cart.read_cpu(0x5802).resolve(0xff) == 0xd2 && cart.peek_cpu(0x5803).value == 0 &&
            cart.peek_cpu(0x57ff).mask == 0,
            "SL-37017 XORs protection writes with the selected table entry and drives just the data range");
    write(0xc000, 0);
    write(0xe001, 0);
    for (unsigned i = 0; i < 3; ++i) cart.clock_m2(i);
    cart.ppu_bus({0x1000, PpuBusPhase::Address, PpuFetch::None, 9, 0, 9});
    require(cart.irq(), "SL-37017 uses the MMC3 A12 IRQ counter");
    const auto state = run.save();
    cart.power();
    require(cart.peek_cpu(0x8000).value == 12 && cart.peek_cpu(0x5802).value == 0 && !cart.irq(),
            "SL-37017 power reinitializes banking, protection and IRQ");
    run.restore(state);
    cart.reset();
    require(cart.peek_cpu(0x8000).value == 8 && cart.peek_cpu(0x5ffa).value == 0xd2,
            "SL-37017 saves its latches, which persist across CPU reset");

    HomebrewBoard variant({.mapper = 208, .submapper = 1, .prg_size = 0x20000});
    variant.write(0x4800, 0x11);
    variant.write(0x5800, 0x4c);
    require(variant.prg(0x8000) == 0 && variant.peek_cpu(0x5800).mask == 0,
            "208.1 has no extra PRG latch or readable protection registers");
    variant.write(0x8000, 0x46);
    variant.write(0x8001, 9);
    variant.write(0xa000, 1);
    require(variant.prg(0x8000) == 8 && variant.prg(0xffff) == 11 && variant.nametable(0x2400) == 0,
            "208.1 uses MMC3 R6 bits 2+ for its 32 KiB window and MMC3 mirroring");
    require(!find_mapper({208, 2}), "SL-37017 rejects undefined NES 2.0 PCB variants");
}

void sealie() {
    for (auto format : {RomFormat::INes, RomFormat::Nes2}) {
        HomebrewBoard cart({.mapper = 29, .prg_size = 0x20000, .chr_size = 0, .format = format});
        for (unsigned bank = 0; bank < 4; ++bank) {
            cart.write(0x8123, 0x10 | bank);
            cart.write_chr(0x1050, 0x40 + bank);
        }
        cart.write(0x6000, 0x38);
        cart.write(0xe555, 0x12);
        require(cart.prg(0x8000) == 8 && cart.prg(0xc000) == 14 &&
                cart.read_chr(0x1050) == 0x42 && cart.prg(0x6000) == 0x38,
                "RET-CUFROM splits its latch into PRG/CHR banks, has no bus conflicts, and maps WRAM");
        require(cart.nametable(0x2400) == 0x400 && cart.nametable(0x2800) == 0,
                "RET-CUFROM hardwires vertical mirroring");
        cart.reset();
        require(cart.prg(0x8000) == 8, "RET-CUFROM latch survives warm reset");
        cart.power();
        require(cart.prg(0x8000) == 0, "RET-CUFROM power selects bank zero");
    }
}

void unrom512() {
    for (unsigned sub = 0; sub <= 4; ++sub) {
        HomebrewBoard cart({.mapper = 30, .submapper = sub, .prg_size = 0x80000,
                            .chr_size = 0, .flags = sub == 4 ? 2u : 0u, .chr_ram = 9});
        const bool conflicts = sub == 0 || sub == 2;
        cart.write(0x8000, 0x23);
        require(cart.prg(0x8000) == 0, "UNROM 512 lower write conflicts, is ignored, or is an LED write");
        cart.write(0xc000, 0x63); // The ROM drives $3E in the fixed bank: the conflict leaves $22.
        require(cart.prg(0x8000) == (conflicts ? 4 : 6) && cart.prg(0xc000) == 62,
                "UNROM 512 switches the low PRG bank with the correct bus-conflict policy");
        cart.write_chr(0, 0x42);
        cart.write(0xc000, 0x00);
        require(cart.read_chr(0) == 0, "UNROM 512 has banked CHR RAM");
        cart.write(0xc000, 0x63);
        require(cart.read_chr(0) == 0x42 && cart.peek_cpu(0x6000).mask == 0,
                "UNROM 512 restores the CHR bank and does not map CPU RAM");
        if (conflicts) {
            cart.write(0x8000, 0x04); // The selected bank drives $04.
            require(cart.prg(0x8000) == 8, "Conflict boards also decode writes below $C000");
        }
        if (sub == 4) {
            require(cart.cartridge_leds() == 0xdc, "UNROM 512.4 decodes a separate active-low LED latch");
            cart.reset();
            require(cart.cartridge_leds() == 0xdc, "UNROM 512.4 LED register survives warm reset");
            cart.power();
            require(cart.cartridge_leds() == 0xff, "UNROM 512.4 clears LED register on power");
        }
    }
    HomebrewBoard horizontal({.mapper = 30, .submapper = 1, .chr_size = 0});
    HomebrewBoard vertical({.mapper = 30, .submapper = 1, .chr_size = 0, .flags = 1});
    require(horizontal.nametable(0x2400) == 0 && horizontal.nametable(0x2800) == 0x400 &&
            vertical.nametable(0x2400) == 0x400 && vertical.nametable(0x2800) == 0,
            "UNROM 512 fixed H/V wiring follows header bit 0");
    for (auto format : {RomFormat::INes, RomFormat::Nes2}) {
        HomebrewBoard single({.mapper = 30, .chr_size = 0, .format = format, .flags = 0x0a});
        require(single.nametable(0x2c00) == 0, "UNROM 512 starts on the lower one-screen page");
        single.write(0xc000, 0x80);
        require(single.nametable(0x2000) == 0x400 && single.nametable(0x2c00) == 0x400,
                "UNROM 512 bit 7 switches the one-screen page");
        HomebrewBoard four({.mapper = 30, .chr_size = 0, .format = format, .flags = 0x0b});
        for (unsigned i = 0; i < 4; ++i)
            require(four.write_nametable(0x2000 + i * 0x400, 0x10 + i, {}), "UNROM 512 has four writable screens");
        require(four.write_nametable(0x3000, 0x55, {}), "UNROM 512 four-screen scratch RAM is writable");
        four.write(0xc000, 0x60);
        require(four.read_chr(0) == 0x10 && four.read_chr(0x1000) == 0x55 &&
                four.read_nametable(0x2c00, {}) == 0x13 && four.read_nametable(0x3000, {}) == 0x55,
                "UNROM 512 four-screen and scratch RAM alias the last CHR bank");
    }
    HomebrewBoard hv({.mapper = 30, .submapper = 3, .chr_size = 0, .flags = 9});
    hv.write(0xc000, 0);
    require(hv.nametable(0x2400) == 0 && hv.nametable(0x2800) == 0x400,
            "UNROM 512.3 bit 7 low uses horizontal mirroring and ignores the header layout");
    hv.write(0xc000, 0x80);
    require(hv.nametable(0x2400) == 0x400 && hv.nametable(0x2800) == 0,
            "UNROM 512.3 bit 7 high uses vertical mirroring");
}

void gtrom() {
    for (auto format : {RomFormat::INes, RomFormat::Nes2}) {
        HomebrewBoard cart({.mapper = 111, .prg_size = 0x80000, .chr_size = 0, .format = format});
        cart.write(0x503f, 0x85);
        cart.write_chr(0x150, 0xc0);
        for (unsigned i = 0; i < 4; ++i)
            require(cart.write_nametable(0x2000 + i * 0x400, 0x40 + i, {}), "GTROM has four writable screens");
        require(cart.write_nametable(0x3000, 0x60, {}), "GTROM bonus RAM is writable");
        require(cart.prg(0x8000) == 20 && cart.prg(0xffff) == 23 && cart.cartridge_leds() == 1,
                "GTROM selects a whole 32 KiB bank and has active-low red/green LEDs");
        cart.write(0x7fff, 0x73);
        require(cart.read_chr(0x150) == 0 && cart.read_nametable(0x2000, {}) == 0 &&
                cart.prg(0x8000) == 12 && cart.cartridge_leds() == 2,
                "GTROM's second register window selects independent CHR and nametable banks");
        cart.write_chr(0x150, 0xc1);
        require(cart.write_nametable(0x3000, 0x61, {}), "GTROM second bonus RAM page is writable");
        require(cart.peek_cpu(0x5000).mask == 0 && cart.prg(0x8000) == 12,
                "GTROM debugger peeks float without clocking the latch");
        require(cart.read_cpu(0x5fff, 5).mask == 0 && cart.prg(0x8000) == 20 &&
                cart.read_chr(0x150) == 0xc0 && cart.read_nametable(0x2c00, {}) == 0x43 &&
                cart.read_nametable(0x3000, {}) == 0x60 && cart.read_nametable(0x2000, {}) == 0x40,
                "GTROM register reads latch open bus and restore four screens plus separate bonus RAM");
        cart.reset();
        require(cart.prg(0x8000) == 20, "GTROM bank survives warm reset");

        HomebrewBoard mmc1({.mapper = 111, .prg_size = 0x40000, .chr_size = 0x40000, .format = format});
        mmc1.write(0x5000, 0x23);
        mmc1.write(0x8000, 0x1e);
        mmc1.write(0xa000, 0x32);
        mmc1.write(0xc000, 0x24);
        mmc1.write(0xe000, 3);
        require(mmc1.prg(0x8000) == 6 && mmc1.prg(0xc000) == 30 &&
                mmc1.read_chr(0) == 0xc8 && mmc1.read_chr(0x1000) == 0x90 &&
                mmc1.nametable(0x2400) == 0x400,
                "CHR ROM metadata selects parallel MMC1 with direct six-bit CHR bank writes");
    }
}

template<class Write>
void flash_unlock(bool unrom, Write write) {
    if (unrom) write(0xc000, 1);
    write(unrom ? 0x9555 : 0xd555, 0xaa);
    if (unrom) write(0xc000, 0);
    write(0xaaaa, 0x55);
}

void homebrew_flash() {
    for (const auto& [mapper, submapper] : std::array{std::pair{30u, 0u}, std::pair{30u, 1u},
                                                    std::pair{30u, 4u}, std::pair{111u, 0u}}) {
        const bool unrom = mapper == 30;
        const auto command = unrom ? 0x9555 : 0xd555;
        const auto bank = unrom ? 0xc000 : 0x5000;
        const RomSpec spec{.mapper = mapper, .submapper = submapper, .prg_size = 0x80000,
                           .chr_size = 0, .format = submapper ? RomFormat::Nes2 : RomFormat::INes,
                           .flags = unrom ? 2u : 0u};
        HomebrewBoard cart(spec);
        const auto write = [&](std::uint16_t a, std::uint8_t v) { cart.write(a, v); };
        const auto cmd = [&](std::uint8_t v) {
            flash_unlock(unrom, write);
            if (unrom) write(bank, 1);
            write(command, v);
        };
        cmd(0x90);
        require(cart.peek_cpu(0x8000).value == 0xbf && cart.read_cpu(0x8001).value == 0xb7 &&
                cart.prg(0xc000) == 0xbf, "Software ID drives both PRG windows on peeks and reads");
        write(0x8000, 0xf0);
        require(cart.prg(0x8001) == (unrom ? 2 : 0), "Standalone flash reset restores array reads");
        if (submapper == 4)
            require(cart.cartridge_leds() == 0x0f, "Battery-backed UNROM 512.4 still clocks the LED latch on flash writes");
        write(bank, 3);
        write(command, 0xaa); // Incorrect first address on UNROM, valid first byte on GTROM.
        write(0xaaab, 0x55);
        write(command, 0x90);
        require(cart.prg(0x8000) == (unrom ? 6 : 12), "Flash rejects malformed unlock sequences");
        cmd(0x80);
        flash_unlock(unrom, write);
        write(bank, 3);
        write(0x9123, 0x30);
        require(cart.prg(0x9000) == 0xff && cart.read_cpu(0x9fff).value == 0xff &&
                cart.prg(0x8fff) == (unrom ? 6 : 12) && cart.prg(0xa000) == (unrom ? 7 : 13),
                "Flash sector erase affects exactly 4 KiB in the selected bank");
        cmd(0xa0);
        write(bank, 3);
        write(0x9123, 0xf0);
        cmd(0xa0);
        write(bank, 3);
        write(0x9123, 0x5f);
        require(cart.prg(0x9123) == 0x50, "Flash programming accepts $F0 as data and clears bits only");
        cmd(0x80);
        flash_unlock(unrom, write);
        if (unrom) write(bank, 1);
        write(command, 0x10);
        write(bank, 3);
        require(cart.prg(0x9123) == 0xff && cart.prg(0x8000) == 0xff && cart.prg(0xffff) == 0xff,
                "Flash chip erase covers all PRG banks");
        cmd(0x90);
        cart.power();
        require(cart.prg(0x8000) == 0xff, "Power exits flash ID without restoring the original PRG image");

        auto image = make_rom(spec);
        boot(image, Bytes{0x4c, 0x00, 0x02}, !unrom);
        Runner run(image.bytes);
        Program ram;
        flash_unlock(unrom, [&](std::uint16_t a, std::uint8_t v) { ram.store(a, v); });
        ram.wait_for(0);
        if (unrom) ram.store(bank, 1);
        ram.store(command, 0xa0);
        ram.store(bank, 3);
        ram.store(0x8123, 0x04);
        ram.push_back(0x02);
        for (unsigned i = 0; i < ram.size(); ++i)
            require(run.nes.debug_write(MemorySpace::Wram, 0x200 + i, ram[i]), "Install RAM flash writer");
        run.cycles(80);
        const auto checkpoint = run.save();
        const auto original = run.nes.save_battery_file();
        require(!original.empty() && run.nes.battery_ram().empty(), "Flash has structured NVRAM, not phantom SRAM");
        const auto program = [&] {
            require(run.nes.debug_write(MemorySpace::Wram, 0, 1), "Release the flash writer");
            run.cycles(80);
            require(run.cpu(0x8123) == 0x04, "RAM code programs the mapped byte");
            return run.nes.save_battery_file();
        };
        const auto saved = program();
        require(saved != original, "Flash writes change the saved battery payload");
        run.restore(checkpoint);
        require(run.nes.save_battery_file() == original && program() == saved,
                "Save states restore flash contents and an in-flight unlock sequence");
        run.nes.power();
        require(run.nes.save_battery_file() == saved, "Flash NVRAM survives power");
        Program check;
        check.store(bank, 3);
        check.push_back(0x02);
        Runner restored(image.bytes);
        require(restored.nes.load_battery_file(saved), "A fresh cartridge loads flash NVRAM");
        for (unsigned i = 0; i < check.size(); ++i)
            require(restored.nes.debug_write(MemorySpace::Wram, 0x200 + i, check[i]), "Install RAM bank selector");
        restored.cycles(30);
        require(restored.cpu(0x8123) == 0x04 &&
                restored.nes.prg_banks()[0] == (unrom ? 6 : 12), "Reloaded flash is CPU-visible in the correct bank");

        image.prg()[0x123] = 0x93;
        Runner updated(image.bytes);
        require(!updated.nes.load_battery_file(saved) && updated.cpu(0x8123) == 0x93,
                "A different PRG image of the same size rejects the old flash sidecar without altering the image");
        require(run.nes.battery_file_rom_key().has_value() &&
                run.nes.battery_file_rom_key() == restored.nes.battery_file_rom_key() &&
                run.nes.battery_file_rom_key() != updated.nes.battery_file_rom_key(),
                "Flash sidecar key is stable for the same ROM and distinct for an updated ROM");

        auto small_spec = spec;
        small_spec.prg_size = 0x10000;
        HomebrewBoard small(small_spec);
        const auto write_small = [&](std::uint16_t a, std::uint8_t v) { small.write(a, v); };
        const auto small_cmd = [&](std::uint8_t v) {
            flash_unlock(unrom, write_small);
            if (unrom) write_small(bank, 1);
            write_small(command, v);
        };
        const auto upper_bank = unrom ? 4 : 2;
        write_small(bank, upper_bank);
        require(small.prg(0x9000) == 0xff, "Flash space beyond the loaded PRG image starts erased");
        small_cmd(0xa0);
        write_small(bank, upper_bank);
        write_small(0x9123, 0x42);
        require(small.prg(0x9123) == 0x42, "Flash above the loaded image is independently programmable");
        small_cmd(0x80);
        flash_unlock(unrom, write_small);
        write_small(bank, upper_bank);
        write_small(0x9123, 0x30);
        require(small.prg(0x9123) == 0xff, "Flash above the loaded image is independently erasable");
        write_small(bank, 0);
        require(small.prg(0x9123) == 0, "Programming and erasing above the image does not modify the loaded PRG");
    }
}

void uxrom() {
    for (auto sub : {1u, 2u}) {
        auto image = make_rom({.mapper = 2, .submapper = sub, .prg_size = 0x10000,
                               .chr_size = 0, .chr_ram = 7});
        image.prg()[0] = 1;
        Program program;
        program.store(0x8000, 3);
        program.push_back(0x02);
        boot(image, program);
        Runner run(image.bytes);
        const auto trace = run.cycles(16);
        const auto selected = sub == 2 ? 2 : 6;
        require(trace.writes == std::vector{BusWrite{12, 0x8000, 3}},
                "UxROM trace captures original CPU value even when conflicts mask it");
        require(run.cpu(0x8001) == selected && run.cpu(0xc000) == 6, "UxROM submapper conflict policy and fixed bank");
        run.nes.reset();
        require(run.cpu(0x8001) == selected && run.nes.debug_state().pc == 0xe100,
                "CPU reset restarts the program without hard-resetting UxROM bank selection");
    }
}

void nichibutsu_180() {
    for (const auto format : {RomFormat::INes, RomFormat::Nes2}) {
        const bool vertical = format == RomFormat::Nes2;
        auto image = make_rom({.mapper = 180, .prg_size = 0x20000, .chr_size = 0,
                               .format = format, .flags = vertical ? 1u : 0u, .chr_ram = vertical ? 7u : 0u});
        image.prg()[0x3fff] = 0xa5;
        image.prg()[5 * 0x4000 + 0x3fff] = 0x82;
        image.prg()[2 * 0x4000 + 0x3ffc] = 0x23;
        image.prg()[2 * 0x4000 + 0x3ffd] = 0x81;
        Program program;
        program.store(0xbfff, 0xff);
        program.push_back(0x02);
        std::copy(program.begin(), program.end(), image.prg().begin() + 0x100);
        image.prg()[0x3ffc] = 0x00;
        image.prg()[0x3ffd] = 0x81;

        Runner run(image.bytes);
        auto& cart = nespole::nes::MapperBusTestAccess::cartridge(run.nes);
        require(run.nes.debug_state().pc == 0x8100 && run.cpu(0xc000) == 0,
                "Mapper 180 fetches the power-on vector from bank zero");
        cart.write_cpu(0x7fff, 7, 0);
        require(run.cpu(0xc000) == 0 && cart.peek_cpu(0x7fff).mask == 0,
                "Mapper 180 has no latch decode or RAM below $8000");
        require(run.nes.debug_write(MemorySpace::Ppu, 0x1fff, 0x5a), "Mapper 180 provides writable CHR RAM");
        run.cycles(16);
        require(run.cpu(0x8000) == 0 && run.cpu(0xc000) == 10,
                "Mapper 180 writes in the fixed window select the upper bank, masked by fixed-bank ROM");
        const auto state = run.save();
        cart.write_cpu(0xffff, 0xff, 0);
        require(run.cpu(0x8000) == 0 && run.cpu(0xc000) == 4,
                "Mapper 180 writes in the upper window conflict with the previously selected bank");
        require(run.ppu(0x1fff) == 0x5a && cart.nametable(0x2400) == (vertical ? 0x400 : 0),
                "Mapper 180 bank writes leave CHR RAM and hardwired mirroring alone");
        run.nes.reset();
        require(run.cpu(0xc000) == 4 && run.nes.debug_state().pc == 0x8123,
                "Mapper 180 warm reset preserves the latch and fetches the vector from the selected bank");
        run.restore(state);
        require(run.cpu(0xc000) == 10, "Mapper 180 save state restores the selected bank");
        run.nes.power();
        require(run.cpu(0xc000) == 0, "Mapper 180 power-on clears the latch");
    }
    require(!nespole::nes::find_mapper({180, 1}), "Mapper 180 does not fall back from undefined submappers");
}

void camamerica(unsigned submapper) {
    using namespace nespole::nes;
    auto image = make_rom({.mapper = 71, .submapper = submapper, .prg_size = 0x40000,
                           .chr_size = 0, .flags = 1, .chr_ram = 7});
    image.prg().back() = 0;
    Cartridge cart;
    std::string error;
    const auto loaded = cart.load(image.bytes, error);
    require(loaded, error);
    const auto check = [&](unsigned bank, unsigned page_2400, unsigned page_2800) {
        require(cart.peek_cpu(0x8000).value == bank * 2 && cart.peek_cpu(0xc000).value == 30,
                "BF909x switches only the lower PRG window");
        require(cart.nametable(0x2400) == page_2400 && cart.nametable(0x2800) == page_2800,
                "BF909x uses header mirroring until BF9097 control is enabled");
    };
    check(0, submapper ? 0 : 0x400, 0);
    cart.write_chr(0x1234, 0x5a);
    cart.write_cpu(0xffff, 0xfd, 0);
    cart.write_cpu(0x8000, 0x10, 1);
    check(submapper ? 5 : 13, 0x400, submapper ? 0x400 : 0);
    cart.write_cpu(0xa000, 0, 2);
    cart.reset();
    check(submapper ? 5 : 13, 0x400, submapper ? 0x400 : 0);
    require(cart.read_chr(0x1234) == 0x5a, "BF909x PRG and mirroring writes leave fixed CHR RAM alone");
    cart.write_cpu(0x9000, 0x10, 3);
    check(submapper ? 5 : 13, 0x400, submapper ? 0x400 : 0);
    cart.write_cpu(0x9fff, 0, 4);
    cart.reset();
    check(submapper ? 5 : 13, submapper ? 0 : 0x400, 0);
    cart.power();
    check(0, submapper ? 0 : 0x400, 0);
}

void golden_five() {
    using namespace nespole::nes;
    auto image = make_rom({.mapper = 104, .prg_size = 0x140000, .chr_size = 0, .chr_ram = 7});
    Cartridge cart;
    std::string error;
    const auto loaded = cart.load(image.bytes, error);
    require(loaded, error);
    const auto check = [&](unsigned outer, unsigned inner) {
        require(cart.peek_cpu(0x8000).value == (16 * outer + inner) * 2 &&
                cart.peek_cpu(0xc000).value == (16 * outer + 15) * 2,
                "Golden Five maps a switchable and a fixed 16 KiB bank within the selected 256 KiB block");
    };
    check(0, 0);
    for (unsigned cycle = 0; cycle < 101077; ++cycle) cart.clock_m2(cycle);
    cart.write_cpu(0x8927, 0x0c, 101077);
    check(0, 0);
    cart.reset();
    for (unsigned cycle = 101077; cycle < 110000; ++cycle) cart.clock_m2(cycle);
    cart.write_cpu(0x8000, 0xf2, 110000);
    cart.write_cpu(0xc000, 0xa5, 110001);
    check(2, 5);
    cart.write_cpu(0xbfff, 0x0c, 110002);
    check(4, 5);
    cart.write_cpu(0x8000, 1, 110003);
    cart.reset();
    cart.write_cpu(0xa000, 3, 110004);
    check(4, 5);
    cart.write_cpu(0xffff, 0xfe, 110005);
    check(4, 14);
    cart.power();
    cart.write_cpu(0x8000, 0x09, 0);
    check(0, 0);
    for (unsigned cycle = 0; cycle < 110000; ++cycle) cart.clock_m2(cycle);
    cart.write_cpu(0x8000, 1, 110000);
    check(1, 0);
}

void quattro(unsigned submapper) {
    using namespace nespole::nes;
    auto image = make_rom({.mapper = 232, .submapper = submapper, .prg_size = 0x40000,
                           .chr_size = 0, .chr_ram = 7});
    Cartridge cart;
    std::string error;
    const auto loaded = cart.load(image.bytes, error);
    require(loaded, error);
    const auto check = [&](unsigned outer, unsigned inner) {
        require(cart.peek_cpu(0x8000).value == (4 * outer + inner) * 2 &&
                cart.peek_cpu(0xc000).value == (4 * outer + 3) * 2,
                "Quattro maps the selected 16 KiB bank and the last bank of the same 64 KiB block");
    };
    check(0, 0);
    cart.write_cpu(0xc000, 0xfe, 0);
    cart.write_cpu(0x8000, 0xe8, 1);
    check(submapper ? 2 : 1, 2);
    cart.write_cpu(0xbfff, 0x10, 2);
    cart.reset();
    check(submapper ? 1 : 2, 2);
    cart.write_cpu(0xffff, 1, 3);
    check(submapper ? 1 : 2, 1);
    cart.power();
    check(0, 0);
}

void fire_hawk_state() {
    auto image = make_rom({.mapper = 71, .submapper = 1, .prg_size = 0x20000,
                           .chr_size = 0, .chr_ram = 7});
    Program program;
    program.store(0xc000, 6);
    program.store(0x9000, 0x10);
    program.wait_for(0);
    program.store(0xc000, 3);
    program.store(0x9000, 0);
    program.push_back(0x02);
    boot(image, program);
    Runner run(image.bytes);
    require(run.nes.debug_write(MemorySpace::Ppu, 0x2000, 0x5a), "Seed lower CIRAM before switching");
    run.cycles(40);
    require(run.nes.debug_write(MemorySpace::Ppu, 0x2000, 0xa5), "Seed upper CIRAM before saving");
    const auto state = run.save();
    require(run.nes.debug_write(MemorySpace::Wram, 0, 1), "Release the Fire Hawk test program");
    run.cycles(40);
    require(run.cpu(0x8000) == 6 && run.ppu(0x2400) == 0x5a, "Fire Hawk changes live PRG and CIRAM banks");
    run.restore(state);
    require(run.cpu(0x8000) == 12 && run.ppu(0x2c00) == 0xa5, "Fire Hawk state restores PRG and CIRAM banks");
}

void legacy_fire_hawk_mirroring() {
    auto image = make_rom({.mapper = 71, .prg_size = 0x20000, .chr_size = 0, .format = RomFormat::INes,
                           .flags = 1});
    Program program;
    program.store(0x8000, 0x10);
    program.wait_for(0);
    program.store(0x9000, 0x10);
    program.push_back(0x02);
    boot(image, program);
    Runner run(image.bytes);
    const auto check_vertical = [&] {
        require(run.nes.debug_write(MemorySpace::Ppu, 0x2000, 0x5a) &&
                run.ppu(0x2800) == 0x5a && run.ppu(0x2400) != 0x5a,
                "Legacy mapper 71 uses header mirroring before a $9xxx write");
    };
    run.cycles(40);
    check_vertical();
    const auto before_detection = run.save();
    require(run.nes.debug_write(MemorySpace::Wram, 0, 1), "Release the legacy Fire Hawk test program");
    run.cycles(40);
    require(run.nes.debug_write(MemorySpace::Ppu, 0x2400, 0xa5) && run.ppu(0x2800) == 0xa5,
            "A legacy Fire Hawk $9000 write enables single-screen mirroring");
    const auto after_detection = run.save();
    run.nes.reset();
    require(run.ppu(0x2800) == 0xa5, "Warm reset preserves legacy Fire Hawk single-screen control");
    run.nes.power();
    check_vertical();
    run.restore(after_detection);
    require(run.ppu(0x2800) == 0xa5, "Restoring a legacy Fire Hawk state restores single-screen control");
    run.restore(before_detection);
    check_vertical();
}

void cnrom() {
    auto image = make_rom({.mapper = 3, .chr_size = 0x8000});
    Program program;
    program.store(0x8000, 2);
    program.push_back(0x02);
    boot(image, program);
    Runner run(image.bytes);
    require(run.ppu(0x0000) == 0, "CNROM starts at CHR bank zero");
    run.cycles(12);
    require(run.ppu(0x0000) == 16 && run.ppu(0x1fff) == 23 && run.cpu(0xc000) == 2,
            "CNROM selects one 8 KiB CHR bank without remapping PRG");

    for (unsigned sub : {1u, 2u}) {
        auto variant = make_rom({.mapper = 3, .submapper = sub, .chr_size = 0x20000, .prg_ram = 5});
        variant.prg()[0] = 0x08;
        Program bank;
        bank.store(0x8000, 0x8a);
        bank.store(0x6000, 0x6c);
        bank.push_back(0x02);
        boot(variant, bank);
        Runner cnrom(variant.bytes);
        const auto initial = cnrom.save();
        cnrom.cycles(24);
        require(cnrom.ppu(0) == (sub == 2 ? 64 : 80) && cnrom.cpu(0x6800) == 0x6c,
                "CNROM selects an oversized CHR bank with the configured conflict policy and mirrors declared PRG RAM");
        cnrom.restore(initial);
        require(cnrom.ppu(0) == 0, "CNROM snapshot restores the CHR bank");
    }
}

void mmc3() {
    auto image = make_rom({.mapper = 4, .prg_size = 0x10000, .prg_ram = 7});
    Program program;
    program.wait_for(ppu_ready);
    program.store(0x8000, 6);
    program.store(0x8001, 3);
    program.store(0x6000, 0x42);
    program.store(0xa001, 0xc0);
    program.store(0x6000, 0x99);
    program.store(0xc000, 1);
    program.store(0xc001, 0);
    program.store(0xe001, 0);
    program.ppu_address(0x1000);
    program.ppu_address(0x0000);
    program.ppu_address(0x1000);
    program.wait_for(0);
    program.store(0xe000, 0);
    program.push_back(0x02);
    boot(image, program);
    Runner run(image.bytes);
    warm_ppu(run);
    const auto start = run.cycles(120);
    require(run.cpu(0x8000) == 3 && run.cpu(0xe000) == 7, "MMC3 switchable and fixed PRG");
    require(run.cpu(0x6000) == 0x42, "MMC3 write-protected RAM rejects CPU writes");
    require(!start.initial_irq && start.final_irq && start.irq_edges.size() == 1 && start.irq_edges[0].asserted,
            "Two qualified PPU A12 rises assert the MMC3 mapper IRQ");
    const auto state = run.save();
    require(run.nes.debug_write(MemorySpace::Wram, 0, 1), "Signal the CPU to acknowledge the IRQ");
    const auto ack = run.cycles(24);
    require(ack.initial_irq && !ack.final_irq && ack.irq_edges.size() == 1 && !ack.irq_edges[0].asserted &&
            ack.writes == std::vector{BusWrite{ack.irq_edges[0].cycle, 0xe000, 0}},
            "MMC3 acknowledges IRQ on the same CPU cycle as the register write");
    run.restore(state);
    require(run.nes.mapper_irq(), "MMC3 snapshot restores an asserted IRQ");
}

void taito_banking() {
    using nespole::nes::Cartridge;
    for (const auto mapper : {33u, 48u}) {
        auto image = make_rom({.mapper = mapper, .prg_size = 0x80000, .chr_size = 0x80000,
                               .format = RomFormat::INes, .flags = 1});
        std::ranges::fill(image.chr().subspan(0x40000, 0x800), 0xb6);
        Cartridge cart;
        std::string error;
        require(cart.load(image.bytes, error), error);
        const auto cpu = [&](auto address) { return cart.peek_cpu(address).resolve(0xff); };
        const auto write = [&](auto address, auto value) { cart.write_cpu(address, value, 0); };

        write(0x9ffc, 0xc5);
        write(0x9ffd, 0xc6);
        require(cpu(0x8000) == 5 && cpu(0xa000) == 6 && cpu(0xc000) == 62 && cpu(0xe000) == 63,
                "Taito switches two 6-bit PRG banks and fixes the final two banks");
        require(cart.nametable(0x2400) == (mapper == 33 ? 0 : 0x400),
                "Only mapper 33 takes horizontal mirroring from PRG register bit 6");
        write(0xfffc, mapper == 33 ? 0 : 0x40);
        require(cart.nametable(0x2400) == 0 && cpu(0x8000) == 5,
                "The mapper 48 PAL-style mirroring register leaves PRG unchanged; mapper 33 ignores it");
        write(mapper == 33 ? 0x8000 : 0xe000, 0x85);
        require(cart.nametable(0x2400) == 0x400 && cart.nametable(0x2800) == 0,
                "Bit 6 clear selects vertical mirroring regardless of bit 7");

        write(0x8002, 0x80);
        write(0x8003, 3);
        for (unsigned i = 0; i < 4; ++i) write(0xbffc + i, 0xfc + i);
        require(cart.read_chr(0) == 0xb6 && cart.read_chr(0x0400) == 0xb6 &&
                cart.read_chr(0x0800) == 6 && cart.read_chr(0x0c00) == 7,
                "Both 2 KiB CHR banks use all eight bits, including the LSB and CHR A18");
        for (unsigned i = 0; i < 4; ++i)
            require(cart.read_chr(0x1000 + i * 0x400) == 0xfc + i, "Taito has four independent 1 KiB CHR banks");

        cart.reset();
        require(cpu(0x8000) == 5 && cart.read_chr(0) == 0xb6 && cart.nametable(0x2400) == 0x400,
                "Warm reset preserves Taito bank and mirror registers");
        cart.power();
        require(cpu(0x8000) == 0 && cart.read_chr(0) == 0, "Power restores Taito bank defaults");

        require(!cart.load(make_rom({.mapper = mapper, .submapper = 2}).bytes, error) &&
                error == "Unsupported NES mapper " + std::to_string(mapper) + " submapper 2",
                "The registry rejects unrecognized Taito submappers");
    }
}

void taito_irq() {
    using namespace nespole::nes;
    for (const auto& [mapper, submapper] : {std::pair{33u, 0u}, std::pair{48u, 0u}, std::pair{48u, 1u}}) {
        const auto header = std::get<RomHeader>(parse_rom_header(make_rom({.mapper = mapper,
                                                                          .submapper = submapper}).bytes));
        std::string error;
        auto board = create_mapper(header, error);
        require(bool(board), error);
        std::uint64_t cycle{};
        const auto ticks = [&](unsigned count) { while (count--) board->clock_m2(cycle++); };
        const auto rise = [&](unsigned low_cycles) {
            board->ppu_bus({0, PpuBusPhase::Address, PpuFetch::BackgroundPattern, 0, 0, 0});
            ticks(low_cycles);
            board->ppu_bus({0x1000, PpuBusPhase::Address, PpuFetch::BackgroundPattern, 0, 0, 0});
        };
        const unsigned delay = submapper ? 6 : 22;
        board->write_prg(0xdffc, submapper ? 0xff : 0xfe, cycle);
        board->write_prg(0xdffd, 0, cycle);
        board->write_prg(0xdffe, 0, cycle);
        rise(2);
        ticks(delay + 1);
        rise(3);
        ticks(delay + 1);
        require(!board->irq(), "A12 rejects a short low pulse and the first qualified rise reloads the counter to one");
        rise(3);
        ticks(1);
        require(!board->irq(), "Counting down to zero does not assert IRQ on the A12 edge cycle");

        std::vector<std::uint8_t> checkpoint;
        StateArchive save{&checkpoint};
        save.device_record(*board);
        if (mapper == 33) {
            ticks(delay);
            require(!board->irq(), "Mapper 33 ignores all IRQ registers and PPU edges");
            continue;
        }
        board->reset();
        ticks(delay - 1);
        require(!board->irq(), "The IRQ stays low until the mapper-specific delay expires");
        ticks(1);
        require(board->irq(), "The scheduled IRQ asserts after a warm reset");
        board->write_prg(0xc000, submapper ? 0xff : 0xfe, cycle);
        require(!board->irq(), "Updating the latch can acknowledge a raised IRQ");

        StateArchive restore{nullptr, checkpoint};
        restore.device_record(*board);
        require(restore.valid && restore.input.empty() && !board->irq(), "Restore the pending mapper IRQ state");
        ticks(delay);
        require(board->irq(), "The restored IRQ fires after its saved remaining delay");
        board->write_prg(0xc001, 0, cycle);
        require(!board->irq(), "Requesting reload acknowledges a raised IRQ");
        rise(3);
        ticks(delay + 1);
        require(!board->irq(), "A reload request takes effect on the next qualified edge");
        rise(3);
        board->write_prg(0xc003, 0, cycle);
        ticks(delay + 1);
        require(!board->irq(), "Disabling IRQs cancels a scheduled assertion");
    }

    auto image = make_rom({.mapper = 48});
    Program program;
    program.wait_for(ppu_ready);
    program.store(0xc000, 0xfe);
    program.store(0xc001, 0);
    program.store(0xc002, 0);
    program.store(0x2000, 0x10);
    program.store(0x2001, 0x18);
    program.wait_for(0);
    program.store(0xc003, 0);
    program.push_back(0x02);
    boot(image, program);
    Runner run(image.bytes);
    warm_ppu(run);
    const auto checkpoint = run.save();
    const auto rendering = run.frames(1);
    require(rendering.irq_edges.size() == 1 && rendering.final_irq, "Live PPU rendering drives the Taito IRQ");
    require(run.nes.debug_write(MemorySpace::Wram, 0, 1), "Release the IRQ acknowledge write");
    const auto ack = run.cycles(24);
    require(ack.irq_edges.size() == 1 && !ack.final_irq, "The CPU write acknowledges the live PPU IRQ");
    run.restore(checkpoint);
    require(run.frames(1) == rendering, "A saved Taito state reproduces the rendering IRQ trace");
}

void taito_x1_banking() {
    using nespole::nes::Cartridge;
    for (const auto mapper : {80u, 82u, 207u, 552u}) {
        const bool x1017 = mapper == 82 || mapper == 552;
        const std::size_t prg_size = mapper == 82 ? 0x20000 : 0x80000;
        auto image = make_rom({.mapper = mapper, .prg_size = prg_size, .chr_size = 0x40000});
        Cartridge cart;
        std::string error;
        require(cart.load(image.bytes, error), error);
        const auto write = [&](auto address, auto value) { cart.write_cpu(address, value, 0); };
        const auto prg = [&](auto address) { return cart.peek_cpu(address).value; };
        const auto tables = [&] {
            return std::array{cart.nametable(0x2000), cart.nametable(0x2400),
                              cart.nametable(0x2800), cart.nametable(0x2c00)};
        };
        constexpr std::array vertical{0u, 0x400u, 0u, 0x400u};
        constexpr std::array horizontal{0u, 0u, 0x400u, 0x400u};

        if (x1017) {
            write(0x7efa, 0x65); write(0x7efb, 0x20); write(0x7efc, 0x06);
            require(mapper == 82 ? prg(0x8000) == 9 && prg(0xa000) == 8 && prg(0xc000) == 1
                                 : prg(0x8000) == 41 && prg(0xa000) == 1 && prg(0xc000) == 24,
                    "X1-017 decodes legacy and reversed PRG wiring independently");
        } else {
            write(0x7e7b, 0xc5); write(0x7efd, 0x26); write(0x7eff, 0x17);
            require(prg(0x8000) == 5 && prg(0xa000) == 38 && prg(0xc000) == 23,
                    "The X1-005 ignores A7 and mirrors each 6-bit PRG register at the next address");
        }
        require(prg(0xe000) == prg_size / 0x2000 - 1, "Taito X1 keeps the last PRG bank fixed");

        write(x1017 ? 0x7ef0 : 0x7e70, 0x85); write(0x7ef1, 0x17);
        for (unsigned i = 0; i < 4; ++i) write(0x7ef2 + i, 9 + i);
        require(cart.read_chr(0) == 0x84 && cart.read_chr(0x400) == 0x85 &&
                cart.read_chr(0x800) == 0x16 && cart.read_chr(0xc00) == 0x17,
                "Both 2 KiB CHR banks ignore the low register bit");
        for (unsigned i = 0; i < 4; ++i)
            require(cart.read_chr(0x1000 + 0x400 * i) == 9 + i, "Four 1 KiB CHR bank latches are independent");

        if (mapper == 207) {
            constexpr std::array reversed{0x400u, 0x400u, 0u, 0u};
            write(0x7ef6, 1);
            require(tables() == reversed && cart.nametable(0x3800) == 0,
                    "Mapper 207 routes CIRAM by the CHR bits, not the mirroring latch");
            write(0x7ef1, 0x97);
            require(tables() == std::array{0x400u, 0x400u, 0x400u, 0x400u},
                    "Mapper 207 can map all nametables to CIRAM page 1");
            write(0x7ef0, 5);
            require(tables() == horizontal, "The two mapper 207 CIRAM controls are independent");
        } else {
            write(x1017 ? 0x7ef6 : 0x7e76, x1017 ? 3 : 1);
            require(tables() == vertical, "Bit 0 set selects vertical mirroring");
            if (x1017) {
                require(cart.read_chr(0) == 9 && cart.read_chr(0xc00) == 12 &&
                        cart.read_chr(0x1000) == 0x84 && cart.read_chr(0x1c00) == 0x17,
                        "X1-017 control bit 1 swaps the CHR halves");
                write(0x7e76, 0);
                require(tables() == vertical, "X1-017 does not mirror its registers across A7");
            } else {
                write(0x7ef7, 0); write(0x7e77, 0);
                require(tables() == vertical, "X1-005 $7EF7 does not mirror the $7EF6 latch");
            }
            write(0x7ef6, 0);
            require(tables() == horizontal && cart.read_chr(0) == 0x84,
                    "Clearing the control latch selects horizontal mirroring and normal CHR order");
        }
        cart.reset();
        require(tables() == horizontal && cart.read_chr(0) == (mapper == 207 ? 4 : 0x84),
                "Warm reset preserves Taito X1 banking and CIRAM");
        require(!cart.load(make_rom({.mapper = mapper, .submapper = 1}).bytes, error) &&
                error == "Unsupported NES mapper " + std::to_string(mapper) + " submapper 1",
                "Undefined Taito X1 submappers are rejected");
    }
}

void taito_x1_ram() {
    for (const auto mapper : {80u, 82u, 207u, 552u}) {
        const bool x1017 = mapper == 82 || mapper == 552;
        auto image = make_rom({.mapper = mapper, .chr_size = 0x40000,
                               .format = mapper == 552 ? RomFormat::Nes2 : RomFormat::INes, .flags = 2});
        const std::array<unsigned, 3> bases = x1017 ? std::array{0x6000u, 0x6800u, 0x7000u}
                                                    : std::array{0x7f00u, 0u, 0u};
        const std::array<unsigned, 3> ends = x1017 ? std::array{0x67ffu, 0x6fffu, 0x73ffu}
                                                   : std::array{0x7f7fu, 0u, 0u};
        const std::array<unsigned, 3> passwords{x1017 ? 0xcau : 0xa3u, 0x69u, 0x84u};
        const unsigned permission = x1017 ? 0x7ef7 : 0x7e79;
        const unsigned regions = x1017 ? 3 : 1;
        const auto record = [](Program& program, unsigned address, std::uint8_t zp) {
            program.load(address);
            program.insert(program.end(), {0x85, zp});
        };

        Program program;
        for (unsigned i = 0; i < regions; ++i) {
            program.store(permission + i, passwords[i] ^ 1);
            program.store(bases[i], 0xee);
            record(program, bases[i], 0x10 + i);
        }
        record(program, 0x7ef6, 0x13);
        record(program, 0x4000, 0x14);
        record(program, 0x5000, 0x15);
        record(program, 0x4016, 0x16);
        for (unsigned i = 0; i < regions; ++i) {
            program.store(permission + i, passwords[i]);
            record(program, bases[i], 0x17 + i);
            program.store(bases[i], 0x30 + i);
        }
        program.store(0x7ef0, 0x85);
        program.store(0x7ef6, 3);
        program.wait_for(0);
        program.store(x1017 ? permission + 1 : 0x7ef8, 0);
        program.store(x1017 ? bases[1] : bases[0], 0xee);
        program.store(0x7ef0, 0);
        program.store(0x7ef6, 0);
        program.push_back(0x02);
        boot(image, program);

        Runner run(image.bytes);
        run.cycles(256);
        for (unsigned i = 0; i < regions; ++i) {
            require(run.cpu(0x10 + i) == (x1017 ? 0 : bases[i] >> 8) && run.cpu(0x17 + i) == 0,
                    "Wrong passwords block both writes and reads, with the correct CPU bus fallback");
            require(run.cpu(bases[i]) == 0x30 + i && run.nes.debug_write(MemorySpace::Cpu, ends[i], 0x40 + i),
                    "Each correct password opens its entire physical RAM window");
        }
        require(run.cpu(0x13) == (x1017 ? 0 : 0x7e) && run.cpu(0x14) == (x1017 ? 0 : 0x40) &&
                run.cpu(0x15) == (x1017 ? 0 : 0x50) && run.cpu(0x16) == (x1017 ? 0 : 0x40),
                "X1-017 pulls down undriven cartridge, CPU I/O and controller lines; X1-005 leaves them floating");
        if (x1017) {
            require(!run.nes.debug_write(MemorySpace::Cpu, 0x7400, 0xff) && run.cpu(0x7400) == 0,
                    "X1-017 RAM does not extend beyond $73FF");
        } else {
            require(run.cpu(0x7f80) == 0x30 && run.cpu(0x7fff) == 0x40 &&
                    !run.nes.debug_write(MemorySpace::Cpu, 0x7eff, 0xff),
                    "The X1-005 mirrors 128 bytes once within $7F00-$7FFF");
        }

        const auto save = run.nes.save_battery_file();
        const auto ram = run.nes.battery_ram();
        require(!save.empty() && ram.size() == (x1017 ? 0x1400 : 0x80) && ram.back() == 0x40 + regions - 1,
                "The battery file contains the physical size of the internal RAM");
        Runner fresh(image.bytes);
        require(fresh.nes.load_battery_file(save), "A fresh cartridge can load its battery file");
        fresh.cycles(256);
        require(fresh.cpu(ends[regions - 1]) == 0x40 + regions - 1, "A CPU read sees persisted RAM after unlocking");

        const auto checkpoint = run.save();
        require(run.nes.debug_write(MemorySpace::Wram, 0, 1), "Release the RAM locking program");
        run.cycles(64);
        require(!run.nes.debug_write(MemorySpace::Cpu, bases[x1017 ? 1 : 0], 0x99) &&
                (!x1017 || (run.cpu(bases[0]) == 0x30 && run.cpu(bases[2]) == 0x32)),
                "Relocking one RAM window does not relock its neighbors");
        run.restore(checkpoint);
        require(run.save() == checkpoint && run.nes.save_battery_file() == save &&
                run.cpu(bases[x1017 ? 1 : 0]) == (x1017 ? 0x31 : 0x30) &&
                run.ppu(x1017 ? 0x1000 : 0) == 0x84,
                "Save states restore RAM contents, permissions, and CHR banking");
        run.nes.power();
        require(!run.nes.debug_write(MemorySpace::Cpu, bases[0], 0xff) && run.nes.save_battery_file() == save,
                "Power relocks RAM without erasing the battery data");

        image.bytes[6] &= ~2u;
        Runner volatile_ram(image.bytes);
        volatile_ram.cycles(256);
        require(volatile_ram.cpu(bases[0]) == 0x30 && volatile_ram.nes.save_battery_file().empty(),
                "Cartridges without a battery still have internal RAM but do not persist it");
    }
}

void cony() {
    using namespace nespole::nes;
    for (const auto& [mapper, sub] : {std::pair{83u, 0u}, {83u, 1u}, {83u, 2u}, {83u, 3u}, {264u, 0u}}) {
        const bool yoko = mapper == 264;
        auto image = make_rom({.mapper = mapper, .submapper = sub, .prg_size = 0x100000,
                               .chr_size = 0x100000, .flags = sub == 2 ? 2u : 0u,
                               .prg_ram = sub == 2 ? 0x90u : 0u});
        for (unsigned i = 0; i < 4; ++i) image.chr()[i * 0x40000 + 3 * 0x400] = 0xf0 + i;
        Cartridge cart;
        std::string error;
        require(cart.load(image.bytes, error), error);
        const auto cpu = [&](auto a) { return cart.peek_cpu(a).resolve(0xff); };
        const auto write = [&](auto a, auto v) { cart.write_cpu(a, v, 0); };
        const unsigned scratch = yoko ? 0x5400 : 0x5100;
        const unsigned mode = yoko ? 0x8400 : 0x8100;
        const unsigned irq = yoko ? 0x8800 : 0x8200;
        const unsigned banks = yoko ? 0x8c00 : 0x8300;
        const unsigned mask = yoko || sub == 3 ? 15 : 31;
        require(cart.dip_count() == 2 && cart.set_dip(2) && cart.peek_cpu(0x5002).resolve(0xa9) == 0xaa,
                "Cony solder pads drive only the two low data pins");
        write(0x5002, 0x55); write(scratch + 2, 0x66);
        require(cpu(scratch + 2) == 0x66 && cpu(0x5002) == 0xfe, "Cony scratch does not alias the DIP window");
        write(0x8000, 0x12);
        require(cpu(0x8000) == 0x24 && cpu(0xe000) == (0x24 | mask), "Cony UxROM fixes the upper inner bank");
        write(mode, 8);
        require(cpu(0x8000) == 0x24 && cpu(0xc000) == 0x24, "Cony NROM-128 mirrors the selected 16 KiB bank");
        write(mode, 0x53); write(banks, 0x15); write(banks + 3, 0x16);
        require(cpu(0x8000) == (0x20 | (0x15 & mask)) && cart.nametable(0x2000) == 0x400,
                "Cony decodes inner PRG and single-screen mirroring");
        if (sub == 2) {
            write(0x6000, 0xa5); write(0x8000, 0x52); write(0x6000, 0xb6); write(mode, 0x10);
            require(cpu(0x6000) == 0xb6, "Cony 83.2 has banked NVRAM even with the ROM window disabled");
            write(0x8000, 0x12);
            require(cpu(0x6000) == 0xa5 && Runner(image.bytes).nes.battery_ram().size() == 0x8000,
                    "Cony 83.2 keeps separate persistent 8 KiB banks");
        } else {
            write(0x6000, 0xa5);
            require(cpu(0x6000) == (0x20 | (0x16 & mask)), "Cony enabled $6000 window selects read-only PRG");
            write(mode, 0x10);
            require(!cart.read_cpu(0x6000).mask, "Cony disabled $6000 window floats");
        }
        write(banks + 0x11, 7); write(banks + 0x16, 3);
        if (yoko || sub == 1) {
            require(cart.read_chr(0x0800) == 14 && cart.read_chr(0x0c00) == 15 &&
                    cart.read_chr(0x1000) == 6, "Large-CHR Cony uses 2 KiB banks and ASIC registers 0,1,6,7");
        } else {
            if (sub == 3) write(0x8000, 0x52);
            require(cart.read_chr(0x1800) == (sub >= 2 ? 0xf1 : 0xf0),
                    "Cony 1 KiB CHR banks honor board-specific outer-bank wiring");
        }
        const auto pin = [&](unsigned a) {
            cart.ppu_bus({std::uint16_t(a), PpuBusPhase::Address, PpuFetch::None, 0, 0, 0});
        };
        write(mode, 0xa0); write(irq, 2);
        cart.clock_m2(0);
        require(!cart.irq(), "Cony writing the low IRQ byte does not arm counting");
        write(irq + 1, 0); pin(0x1000); cart.clock_m2(1);
        require(!cart.irq(), "Cony M2 mode ignores an A12 rise and counts only one CPU cycle");
        cart.clock_m2(2);
        require(cart.irq(), "Cony downcounter asserts at zero");
        write(mode, 0x80); write(irq, 0xfe); write(irq + 1, 0xff); write(banks + 0x18, 0xff);
        cart.clock_m2(3); pin(0); pin(0x1000); pin(0x1000);
        require(!cart.irq(), "Cony A12 mode ignores CPU cycles and repeated high pins");
        pin(0); pin(0x1000);
        require(cart.irq(), "Cony A12 upcounter asserts on wrap after two unfiltered rises");
    }
}

void cony_legacy() {
    using namespace nespole::nes;
    for (const auto format : {RomFormat::INes, RomFormat::Nes2}) {
        for (const auto chr_size : {0x40000u, 0x80000u}) {
            auto image = make_rom({.mapper = 83, .prg_size = 0x40000, .chr_size = chr_size, .format = format});
            Cartridge cart;
            std::string error;
            require(cart.load(image.bytes, error), error);
            cart.write_cpu(0x8310, 3, 0);
            const bool nc24 = format == RomFormat::INes && chr_size == 0x80000;
            require(cart.read_chr(0) == (nc24 ? 6 : 3) && cart.read_chr(0x400) == (nc24 ? 7 : 0),
                    "Only legacy mapper 83 infers NC-24 from 512 KiB CHR");
            require(!cart.peek_cpu(0x6000).mask, "Non-battery 256 KiB and NC-24 images do not infer work RAM");
        }
    }
    for (bool padded : {false, true}) {
        auto image = make_rom({.mapper = 83, .prg_size = 0x40000, .chr_size = padded ? 0x100000u : 0x40000u,
                               .format = RomFormat::INes, .flags = padded ? 0u : 2u});
        Cartridge cart;
        std::string error;
        require(cart.load(image.bytes, error), error);
        for (unsigned bank = 0; bank < 4; ++bank) {
            cart.write_cpu(0x8000, bank << 6, 0);
            cart.write_cpu(0x6000, 0x50 + bank, 0);
        }
        for (unsigned bank = 0; bank < 4; ++bank) {
            cart.write_cpu(0x8000, bank << 6, 0);
            require(cart.read_cpu(0x6000).resolve(0xff) == 0x50 + bank, "Legacy N-C88 has four distinct RAM banks");
        }
        Runner run(image.bytes);
        require(run.nes.debug_write(MemorySpace::Cpu, 0x6000, 0xa5) && run.nes.battery_file_size() >= 0x8000,
                "Legacy N-C88 allocates persistent RAM even when the padded dump omits its battery flag");
        Runner fresh(image.bytes);
        require(fresh.nes.load_battery_file(run.nes.save_battery_file()) && fresh.cpu(0x6000) == 0xa5,
                "Legacy N-C88 restores the battery save on reload");

        image.bytes[7] |= 8;
        Runner nes2(image.bytes);
        require(!nes2.nes.debug_write(MemorySpace::Cpu, 0x6000, 0xa5) && nes2.nes.battery_file_size() == 0,
                "Explicit NES 2.0 mapper 83.0 ignores legacy N-C88 signatures");
    }
}

void super_fighter() {
    using namespace nespole::nes;
    for (unsigned sub : {0u, 1u}) {
        auto image = make_rom({.mapper = 91, .submapper = sub, .prg_size = 0x80000,
                               .chr_size = 0x100000, .flags = 1});
        image.chr()[0x80000 + 5 * 0x800] = 0x43;
        Cartridge cart;
        std::string error;
        require(cart.load(image.bytes, error), error);
        const auto cpu = [&](auto a) { return cart.peek_cpu(a).resolve(0xff); };
        const auto write = [&](auto a, auto v) { cart.write_cpu(a, v, 0); };
        write(0x8ff7, 0); write(0x7ff8, 3); write(0x7ff9, 5); write(0x6ffa, 5);
        require(cpu(0x8000) == (sub ? 3 : 51) && cpu(0xa000) == (sub ? 5 : 53) &&
                cpu(0xc000) == 62 && cpu(0xe000) == 63 && !cart.read_cpu(0x7000).mask,
                "Mapper 91 has two selectable and two fixed PRG banks with write-only registers");
        require(cart.read_chr(0x1000) == (sub ? 10 : 0x43), "Only mapper 91.0 latches outer CHR from the address");
        write(0x6004, 0);
        require(cart.nametable(0x2400) == (sub ? 0 : 0x400), "Only mapper 91.1 controls mirroring");
        const auto pin = [&](unsigned a) {
            cart.ppu_bus({std::uint16_t(a), PpuBusPhase::Address, PpuFetch::None, 0, 0, 0});
        };
        if (sub) {
            write(0x6006, 10); write(0x6007, 0); write(0x7007, 0);
            for (unsigned i = 0; i < 7; ++i) { pin(0); pin(0x1000); cart.clock_m2(i); }
            require(!cart.irq(), "Mapper 91.1 still counts after seven M2 cycles");
            cart.clock_m2(7);
        } else {
            write(0x7003, 0);
            for (unsigned i = 0; i < 63; ++i) { pin(0); pin(0x1000); pin(0x1000); cart.clock_m2(i); }
            require(!cart.irq(), "Mapper 91.0 requires distinct A12 edges, ignoring CPU clocks");
            pin(0); pin(0x1000);
        }
        require(cart.irq(), "Mapper 91 asserts after exactly 64 rises or eight M2 cycles at counter 10");
        write(0x7006, 0);
        require(!cart.irq(), "Mapper 91 stops and acknowledges IRQ");
    }
}

void zemina() {
    using namespace nespole::nes;
    for (const auto format : {RomFormat::INes, RomFormat::Nes2}) {
        auto image = make_rom({.mapper = 190, .prg_size = 0x40000, .chr_size = 0x80000, .format = format});
        for (unsigned bank = 0; bank < 256; ++bank)
            std::ranges::fill(image.chr().subspan(bank * 0x800, 0x800), bank);

        Program program;
        program.store(0xdfff, 0xfa);
        program.load(0x8000);
        program.insert(program.end(), {0x8d, 0x00, 0x60, 0x4c, 0x0b, 0xc0});
        std::ranges::copy(program, image.prg().begin());
        image.prg()[0x3ffc] = 0x00;
        image.prg()[0x3ffd] = 0xc0;

        Runner run(image.bytes);
        auto& cart = MapperBusTestAccess::cartridge(run.nes);
        const auto cpu = [&](auto address) { return cart.read_cpu(address).resolve(0xff); };
        const auto write = [&](auto address, auto value) { cart.write_cpu(address, value, 0); };
        const auto chr = [&](unsigned slot) { return cart.read_chr(slot * 0x800 + 0x7ff); };
        require(cpu(0xa000) == 1 && cpu(0xe000) == 1 &&
                chr(0) == 0 && chr(1) == 0 && chr(2) == 0 && chr(3) == 0,
                "190 powers up with both PRG windows and all four CHR windows on bank zero");

        run.frames(1);
        require(cpu(0x6000) == 20 && cpu(0xa000) == 21 && cpu(0xe000) == 1,
                "190 boots from fixed bank zero and writes bank-10 data to WRAM");
        write(0x9fff, 0xfd);
        write(0xffff, 0xff);
        require(cpu(0x8000) == 10 && cpu(0xa000) == 11 && cpu(0xe000) == 1,
                "190 selects the low PRG group at $8000-$9FFF and ignores $E000-$FFFF");

        write(0xa000, 0x81); write(0xbffd, 0x42); write(0xaff6, 0xff); write(0xbfff, 0x07);
        write(0xe002, 0x55);
        require(chr(0) == 0x81 && chr(1) == 0x42 && chr(2) == 0xff && chr(3) == 0x07,
                "190 uses only A1:A0 for CHR slots, latches all eight data bits and ignores $E000-$FFFF");
        require(!MapperBusTestAccess::write_pattern(cart, 0x17ff, 0x56) && chr(2) == 0xff,
                "190 CHR is read-only");
        require(cart.nametable(0x2000) == 0 && cart.nametable(0x2400) == 0x400 &&
                cart.nametable(0x2800) == 0 && cart.nametable(0x2c00) == 0x400,
                "190 uses fixed vertical mirroring regardless of the header or register writes");

        write(0x7fff, 0x5a);
        write(0x5fff, 0xa5);
        run.nes.reset();
        require(cpu(0x8000) == 10 && chr(2) == 0xff && cpu(0x6000) == 20 &&
                cpu(0x7fff) == 0x5a && !cart.read_cpu(0x5fff).mask,
                "190 warm reset keeps the banking and both ends of the 8 KiB WRAM window");
        const auto saved = run.save();
        run.nes.power();
        require(cpu(0xa000) == 1 && chr(0) == 0 && chr(1) == 0 && chr(2) == 0 && chr(3) == 0,
                "190 power cycle clears the bank latches");
        run.restore(saved);
        require(cpu(0x8000) == 10 && chr(0) == 0x81 && chr(1) == 0x42 &&
                chr(2) == 0xff && chr(3) == 0x07 && cpu(0x7fff) == 0x5a,
                "190 saves and restores all bank registers and WRAM");
    }
}

void sugar_softec() {
    using namespace nespole::nes;
    for (const auto& [mapper, sub] : {std::pair{114u, 0u}, {114u, 1u}, {215u, 0u}, {215u, 1u}}) {
        const bool unl8237 = mapper == 215;
        auto image = make_rom({.mapper = mapper, .submapper = sub,
                               .prg_size = unl8237 ? 0x200000u : 0x40000u,
                               .chr_size = unl8237 ? 0x200000u : 0x80000u});
        for (unsigned i = 0; i < image.chr().size() / 0x40000; ++i) {
            image.chr()[i * 0x40000 + 5 * 0x400] = 0x10 + i;
            image.chr()[i * 0x40000 + 0x8500 * 4] = 0x20 + i;
        }
        Cartridge cart;
        std::string error;
        require(cart.load(image.bytes, error), error);
        const auto cpu = [&](auto a) { return cart.peek_cpu(a).resolve(0xff); };
        const auto write = [&](auto a, auto v) { cart.write_cpu(a, v, 0); };
        const unsigned mode = unl8237 ? 0x5ff8 : 0x7ffe;
        const unsigned outer = mode + 1;
        require(!cart.peek_cpu(mode).mask && !cart.peek_cpu(outer).mask,
                "Sugar Softec control registers never drive the CPU bus");
        if (unl8237) {
            const unsigned initial = sub ? 7 : 3;
            require(cpu(0xe000) == initial * 32 + 31, "8237 outer latch powers up at $0F");
            write(outer, 0x39);
            write(mode, 0xc5);
            const unsigned bank = (sub ? 5 : 1) * 32 + 16 + 10;
            require(cpu(0x8000) == bank && cpu(0xc000) == bank, "8237 mirrors NROM and substitutes outer PRG A17");
            write(mode, 0xe5);
            require(cpu(0x8000) == bank - 2 && cpu(0xc000) == bank, "8237 NROM-256 selects the 16 KiB half via A14");
            write(0x8000, 2); write(0x8001, 5);
            require(cart.read_chr(0x1000) == 0x20 + (sub ? 4 : 2), "8237 substitutes outer CHR A17 and selects CHR A18+");
            cart.reset();
            require(cpu(0x8000) == initial * 32 + 8, "8237 warm reset only restores its outer latch");
            write(mode, 0); write(outer, 0);

            constexpr unsigned selects[]{0x8000, 0xa000, 0x8000, 0x8001, 0xa000, 0x8000, 0x8000, 0x8000};
            constexpr unsigned data[]{0x8001, 0xc000, 0x8001, 0xa000, 0x8001, 0x8001, 0x8001, 0x8001};
            constexpr unsigned indices[]{6, 2, 6, 1, 4, 6, 6, 6};
            for (unsigned pattern = 0; pattern < 8; ++pattern) {
                write(0x5fff, pattern | 0x80);
                write(selects[pattern] | 0x1ffe, indices[pattern] | 0xc0);
                write(data[pattern] | 0x1ffe, pattern + 12);
                require(cpu(0x8000) == 30 && cpu(0xc000) == pattern + 12,
                        "8237 translates each scrambling pattern and preserves the two MMC3 mode bits");
            }
            write(0x5007, 3);
            write(0xe001, 0); write(0x8000, 0); write(0xc001, 0);
        } else {
            write(0x8000, 0);
            write(mode, 0x85);
            require(cpu(0x8000) == 10 && cpu(0xc000) == 10, "114 NROM-128 works even with MMC3 WRAM disabled");
            write(mode, 0xa5);
            require(cpu(0x8000) == 8 && cpu(0xc000) == 10, "114 switches to NROM-256 instead of mirroring");
            write(mode, 0);
            write(0xbffe, 0xc4); write(sub ? 0x9fff : 0xdffe, 12);
            require(cpu(0x8000) == 30 && cpu(0xc000) == 12,
                    "114 unscrambles mirrored addresses and select index while preserving inversion");
            write(0xa000, sub ? 1 : 6); write(sub ? 0x8001 : 0xc000, 5);
            write(outer, 1);
            require(cart.read_chr(0x1000) == 0x11, "114 selects outer CHR A18 independently of MMC3 WRAM");
            write(sub ? 0xc001 : 0xa001, 0); write(sub ? 0xa001 : 0xc001, 0); write(0xe001, 0);
        }

        const auto edge = [&](unsigned m2) {
            cart.ppu_bus({0, PpuBusPhase::Address, PpuFetch::None, 0, 0, 0});
            for (unsigned i = 0; i < m2; ++i) cart.clock_m2(i);
            cart.ppu_bus({0x1000, PpuBusPhase::Address, PpuFetch::None, 0, 0, 0});
        };
        edge(2);
        require(!cart.irq(), "Sugar Softec uses MMC3 A12 low filtering");
        edge(3);
        require(cart.irq() == unl8237, "A zero IRQ latch triggers 8237 but not mapper 114");
        write(0xe000, 0);
        require(!cart.irq(), "Sugar Softec disables and acknowledges a pending IRQ");
        edge(3);
        write(unl8237 ? 0xe001 : sub ? 0xc001 : 0xa001, 1);
        write(unl8237 ? 0x8000 : sub ? 0xa001 : 0xc001, 0);
        write(unl8237 ? 0xc001 : 0xe001, 0);
        edge(3);
        require(!cart.irq(), "Sugar Softec reload edge with latch 1 is not itself an IRQ");
        edge(3);
        require(cart.irq(), "Sugar Softec scrambled IRQ writes reach the MMC3 counter");
    }
}

void realtec_432() {
    using namespace nespole::nes;
    for (unsigned submapper = 0; submapper <= 4; ++submapper) {
        auto image = make_rom({.mapper = 432, .submapper = submapper, .prg_size = 0x100000,
                               .chr_size = 0x100000});
        image.chr()[0x80000] = 0xcc;
        image.chr()[0x40c00] = 0xbd;
        Runner run(image.bytes);
        auto& cart = MapperBusTestAccess::cartridge(run.nes);
        const auto write = [&](auto a, auto v) { cart.write_cpu(a, v, 0); };
        const auto cpu = [&](auto a) { return cart.peek_cpu(a).resolve(0xd0); };

        write(0x8000, 6); write(0x8001, 0x1b);
        write(0x8000, 7); write(0x8001, 0x1e);
        write(0x6001, 0x17);
        require(cpu(0x8000) == 59 && cart.read_chr(0) == 128, "432 selects outer PRG and CHR independently");
        write(0xa001, 0);
        write(0x6001, 0);
        write(0xa001, 0xc0);
        write(0x6001, 0);
        require(cpu(0x8000) == 59 && cart.peek_cpu(0x6000).mask == 0,
                "432 writes are gated by MMC3 WRAM enable and protection");
        write(0xa001, 0x80);

        write(0x6001, 0x40);
        require(cpu(0x8000) == 26 && cpu(0xa000) == 31 && cpu(0xc000) == 26 && cpu(0xe000) == 31,
                "432 NROM-128 uses both inner PRG registers and mirrors the 16 KiB window");
        if (submapper == 0 || submapper == 1) {
            write(0x6001, 0xc0);
            require(cpu(0xc000) == 26 && cpu(0xe000) == 31 && cpu(0x8000) == 24 && cpu(0xa000) == 29,
                    "432.0/1 bit 7 forces CPU A14 in NROM-256 mode");
        }
        if (submapper == 0) {
            write(0x6001, 0x20);
            require(cpu(0x8000) == 91 && cart.read_chr(0) == 0xcc, "432.0 bit 5 selects PRG and CHR A19");
        }
        if (submapper == 2) {
            write(0x6001, 0x60);
            require(cpu(0x8000) == 24 && cpu(0xe000) == 31, "432.2 bit 5 enables NROM-256");
        }
        if (submapper == 3) {
            write(0x8000, 1); write(0x8001, 0x81);
            write(0x6001, 0x28);
            require(cart.read_chr(0) == 0 && cart.read_chr(0x0400) == 1 &&
                    cart.read_chr(0x0800) == 2 && cart.read_chr(0x0c00) == 0xbd,
                    "432.3 wide CHR mode expands MMC3 banks into 4/2 KiB slots");
        }

        const auto dip = submapper == 4 ? 1u : 9u;
        require(cart.dip_count() == (submapper == 4 ? 1u : 4u) && cart.set_dip(dip), "432 solder-pad widths");
        if (submapper == 1) {
            write(0x6000, 1);
            require(cart.peek_cpu(0x8000).mask == 0xff, "432.1 ignores the even pad-enable register");
            write(0x6001, 0x20);
        } else {
            if (submapper == 4) {
                cart.set_dip(0);
                write(0x6000, 1);
                require(cart.peek_cpu(0x8000).mask == 0xff, "432.4 disconnected pad leaves PRG enabled");
                cart.set_dip(1);
            }
            write(0x6000, 1);
        }
        require(cpu(0xe000) == (submapper == 4 ? 0xd0 : 0xd9), "432 reads the pad or floats when PRG is disabled");
        if (submapper == 2 || submapper == 3) {
            write(0x6000, 0);
            write(0x6001, 0x90);
            const auto state = run.save();
            write(0x6001, 0);
            require(cpu(0x8000) == 59, "432.2/3 bit 7 locks the outer register");
            cart.reset();
            require(cpu(0x8000) == 0 && cart.dip_value() == dip, "432 reset clears banks but keeps the solder pads");
            run.restore(state);
            write(0x6001, 0);
            require(cpu(0x8000) == 59, "432 savestate restores the outer bank and lock");
            cart.reset();
            write(0x6001, 0x10);
            require(cpu(0x8000) == 32, "432 reset unlocks the outer register");
        }
    }
    require(!find_mapper({432, 5}), "432 rejects undefined submappers");
}

void realtec_ax5202p_irq(unsigned mapper, unsigned last_submapper) {
    using namespace nespole::nes;
    for (unsigned submapper = 0; submapper <= last_submapper; ++submapper) {
        const auto image = make_rom({.mapper = mapper, .submapper = submapper});
        Cartridge cart;
        std::string error;
        require(cart.load(image.bytes, error), error);
        std::uint64_t cycle{};
        const auto write = [&](auto a, auto v) { cart.write_cpu(a, v, cycle++); };
        const auto clock_scanline = [&] {
            cart.ppu_bus({0, PpuBusPhase::Address, PpuFetch::None, cycle * 3, 0, 0});
            for (unsigned i = 0; i < 3; ++i) cart.clock_m2(cycle++);
            cart.ppu_bus({0x1000, PpuBusPhase::Address, PpuFetch::None, cycle * 3, 0, 0});
            return cart.irq();
        };
        const auto ack = [&] { write(0xe000, 0); write(0xe001, 0); };
        write(0xc000, 0);
        write(0xe001, 0);
        const bool idle_irq = clock_scanline();
        ack();
        write(0xc001, 0);
        const bool first_reload_irq = clock_scanline();
        ack();
        write(0xc001, 0);
        const bool consecutive_reload_irq = clock_scanline();
        if (idle_irq && !consecutive_reload_irq)
            require(false, "AX5202P spuriously interrupts at idle zero and misses the consecutive reload");
        require(!idle_irq, "AX5202P does not interrupt when the counter stays at zero");
        require(first_reload_irq && consecutive_reload_irq, "AX5202P accepts zero reloads on consecutive scanlines");
        ack();
        require(!clock_scanline(), "AX5202P stops interrupting after the last explicit zero reload");
        write(0xc000, 1);
        write(0xc001, 0);
        require(!clock_scanline() && clock_scanline(), "AX5202P still interrupts when decrementing to zero");
    }
}

void realtec_433() {
    using namespace nespole::nes;
    const auto image = make_rom({.mapper = 433, .prg_size = 0x80000, .chr_size = 0, .chr_ram = 7});
    Cartridge cart;
    std::string error;
    require(cart.load(image.bytes, error), error);
    cart.write_cpu(0xa000, 0x07, 0);
    require(cart.peek_cpu(0x8000).value == 12 && cart.peek_cpu(0xc000).value == 14 &&
            cart.nametable(0x2400) == 0x400, "433 latch selects a 32 KiB PRG bank and vertical mirroring");
    cart.write_chr(0, 0x25);
    require(cart.read_chr(0) == 0, "433 bit 7 clear protects CHR RAM");
    cart.write_cpu(0xffff, 0xe7, 0);
    cart.write_chr(0, 0x25);
    require(cart.peek_cpu(0x8000).value == 14 && cart.peek_cpu(0xc000).value == 14 &&
            cart.nametable(0x2400) == 0 && cart.read_chr(0) == 0x25,
            "433 mirrors a 16 KiB bank, selects horizontal mirroring and enables CHR RAM writes");
    cart.reset();
    require(cart.peek_cpu(0x8000).value == 0 && cart.nametable(0x2400) == 0x400 && cart.read_chr(0) == 0x25,
            "433 reset clears only the board latch");
}

void realtec_address_latch(unsigned mapper) {
    using namespace nespole::nes;
    const bool nc7000 = mapper == 444;
    for (unsigned submapper = 0; submapper < (nc7000 ? 8u : 1u); ++submapper) {
        auto image = make_rom({.mapper = mapper, .submapper = submapper, .prg_size = 0x80000,
                               .chr_size = 0x80000});
        for (unsigned bank = 0; bank < 512; ++bank) image.chr()[bank * 0x400 + 1] = bank >> 8;
        Cartridge cart;
        std::string error;
        require(cart.load(image.bytes, error), error);
        const auto write = [&](auto a, auto v) { cart.write_cpu(a, v, 0); };
        const auto cpu = [&](auto a) { return cart.peek_cpu(a).resolve(0xab); };
        const auto chr = [&] { return cart.read_chr(0) | (cart.read_chr(1) << 8); };
        write(0x8000, 6); write(0x8001, 0x1b);
        write(0x8000, 7); write(0x8001, 0x0a);
        write(0x8000, 0); write(0x8001, 0x82);
        write(0x7101, 0);
        const unsigned bank = nc7000 ? 16 : 0;
        require(cpu(0x8000) == bank + 11 && chr() == (nc7000 ? 130 : 386),
                "443/444 latch the write address, not the data");
        write(0x6002, 0xff);
        const unsigned outer = submapper & 4 ? 0x3b : 0x2b;
        require(cpu(0x8000) == outer, "443/444 select PRG A18 and NC8000M can keep inner A17");
        require(chr() == (nc7000 ? ((submapper & 1 ? 0x82 : 2) | (submapper & 2 ? 0 : 0x100)) : 130),
                "444 solder settings choose the sources of CHR A17 and A18");
        write(0x6010, 0);
        require(cart.read_chr(1) == (nc7000 && (submapper & 2) ? 1 : 0), "444 CHR A18 can come from address bit 4");
        write(0x6004, 0);
        require(cpu(0x8000) == 8 && cpu(0xa000) == 9 && cpu(0xc000) == 10 && cpu(0xe000) == 11,
                "443/444 NROM-256 forces both low PRG address bits");
        write(0x600c, 0);
        require(cpu(0x8000) == 10 && cpu(0xa000) == 11 && cpu(0xc000) == 10 && cpu(0xe000) == 11,
                "443/444 NROM-128 mirrors register 6 throughout PRG");
        require(cart.dip_count() == 2 && cart.set_dip(2) && !cart.set_dip(4), "443/444 expose two solder pads");
        write(0xa001, 0); write(0x6008, 0);
        write(0xa001, 0xc0); write(0x6008, 0);
        require(cpu(0xc000) == 10, "Disabled or protected WRAM prevents 443/444 latch writes");
        write(0xa001, 0x80); write(0x7f08, 0xff);
        require(cpu(0x8000) == 0xaa && cpu(0xffff) == 0xaa && cart.peek_cpu(0x6000).mask == 0,
                "443/444 DIP mode drives D0-D1 instead of PRG, not the write-only latch window");
        cart.reset();
        require(cpu(0x8000) == 0 && cart.dip_value() == 2, "443/444 reset restores menu banking, not pad wiring");
    }
    require(!find_mapper({std::uint16_t(mapper), std::uint8_t(nc7000 ? 8 : 1)}), "Reject undefined address-latch variants");
}

void rcm_452() {
    using namespace nespole::nes;
    require(!find_mapper({452, 2}), "452 rejects unassigned submappers");
    for (unsigned submapper : {0u, 1u}) {
        const auto image = make_rom({.mapper = 452, .submapper = submapper, .prg_size = 0x200000,
                                     .chr_size = 0, .prg_ram = 7, .chr_ram = 7});
        Runner run(image.bytes);
        auto& cart = MapperBusTestAccess::cartridge(run.nes);
        const auto cpu = [&](auto a) { return cart.read_cpu(a, 0xa5).resolve(0xa5); };
        const auto write = [&](auto a, auto v) { cart.write_cpu(a, v, 0); };
        require(cart.peek_cpu(0x6000).mask == 0 && cpu(0x6000) == 0xa5 &&
                cpu(0xa000) == 1 && cpu(0xc000) == 0 && cpu(0xe000) == 1 && cart.nametable(0x2400) == 0x400,
                "452 starts in menu banking with no RAM at $6000");
        cart.write_chr(0x0123, 0x71);
        cart.write_chr(0x1123, 0x72);
        if (submapper == 0) {
            write(0x810f, 0x31);
            require(cpu(0x8000) == 0x86 && cpu(0xa000) == 0x87 && cpu(0xc000) == 0 &&
                    cart.nametable(0x2400) == 0, "DS-9-27 UNROM uses A8-A2 and fixes the upper 16 KiB bank to zero");
            write(0xe123, 0x5a);
            require(cpu(0xe123) == 0x5a && cpu(0x8000) == 0x86, "DS-9-27 upper RAM writes leave the latch alone");
            write(0x812e, 0x02);
            require(cpu(0x8123) == 0x5a && cpu(0xc123) == 0x5a &&
                    cpu(0xa000) == 0x97 && cpu(0xe000) == 0x97, "DS-9-27 NROM-128 mirrors RAM and one PRG bank");
            write(0x812e, 0x32);
            require(cpu(0xa123) == 0x5a && cpu(0xe123) == 0x5a &&
                    cpu(0x8000) == 0x97 && cpu(0xc000) == 0x97, "DS-9-27 RAM can mirror in the odd slots instead");
            write(0x8126, 0x68);
            require(cpu(0x8000) == 0x92 && cpu(0xa000) == 0x93 && cpu(0xc123) == 0x5a && cpu(0xe000) == 0x93,
                    "DS-9-27 NROM-256 ignores D6 when D2 is clear");
            write(0x8126, 0x2c);
            require(cpu(0xe000) == 0x97, "DS-9-27 NROM-256 ORs D2 into PRG bank bit 2");
            write(0x8126, 0x6e);
            require(cpu(0x8000) == 0x92 && cpu(0xc123) == 0x5a && cpu(0xe000) == 0x9f,
                    "DS-9-27 D3 overrides D1 and D6 adds PRG bank bit 3 only at $E000");
            write(0xe000, 0);
            require(cpu(0xe000) == 0x9f, "DS-9-27 ignores $E000 writes even when ROM is mapped there");
        } else {
            require(cpu(0x8123) == 0, "DS-9-16 has no RAM in menu mode");
            write(0x810f, 0xff);
            require(cpu(0x8000) == 0, "DS-9-16 ignores latch writes below $A000");
            write(0xc82a, 0);
            require(cpu(0xa000) == 0x2b && cpu(0xc000) == 0x2a && cpu(0xe000) == 0x2b &&
                    cart.nametable(0x2400) == 0, "DS-9-16 $Cxxx maps paired 16 KiB banks and takes mirroring from A11");
            write(0x8123, 0x5a);
            write(0xa228, 0);
            require(cpu(0x8000) == 0x28 && cpu(0xa123) == 0x5a && cpu(0xc000) == 0 && cpu(0xe000) == 0x2b,
                    "DS-9-16 $Axxx fixes $C000 and leaves the previous $E000 mapping alone outside its RAM overlay");
            write(0xa123, 0x5a);
            require(cpu(0x8000) == 0x28 && cpu(0xa123) == 0x5a, "DS-9-16 RAM writes suppress latching");
            write(0xd22b, 0xff);
            require(cpu(0x8000) == 0x2b && cpu(0xc000) == 0x2b && cpu(0xa123) == 0x5a && cpu(0xe123) == 0x5a,
                    "DS-9-16 $Dxxx mirrors one PRG and one RAM bank");
            write(0xc02c, 0);
            write(0xe92d, 0);
            require(cpu(0x8123) == 0x5a && cpu(0xa000) == 0x2d && cpu(0xc000) == 0x2e && cpu(0xe000) == 0x2f,
                    "DS-9-16 $Exxx with A8 set extends the upper PRG bank");
        }
        require(cart.read_chr(0x0123) == 0x71 && cart.read_chr(0x1123) == 0x72,
                "452 keeps CHR RAM writable and unbanked");
        const auto state = run.save();
        cart.reset();
        require(cpu(0xa000) == 1 && cpu(0xc000) == 0 && cpu(0xe000) == 1 && cart.nametable(0x2400) == 0x400 &&
                cpu(0x8123) == (submapper == 0 ? 0x5a : 0), "452 reset restores power-on decode");
        if (submapper == 1) write(0xc02c, 0);
        require(cpu(0x8123) == 0x5a && cart.read_chr(0x1123) == 0x72, "452 reset preserves both RAM chips");
        run.restore(state);
        require(run.cpu(0xe000) == (submapper == 0 ? 0x9f : 0x2f), "452 savestate restores the banking latch");
    }
}

void realtec_453() {
    using namespace nespole::nes;
    const auto image = make_rom({.mapper = 453, .prg_size = 0x100000, .chr_size = 0, .chr_ram = 7});
    Cartridge cart;
    std::string error;
    require(cart.load(image.bytes, error), error);
    const auto cpu = [&](auto a) { return cart.peek_cpu(a).value; };
    cart.write_cpu(0x9000, 0xb3, 0);
    require(cpu(0x8000) == 86 && cpu(0xc000) == 94 && cart.nametable(0x2400) == 0,
            "453 UNROM mode selects an outer block, switchable bank and horizontal mirroring");
    cart.write_cpu(0xffff, 0x45, 0);
    require(cpu(0x8000) == 90 && cpu(0xc000) == 94 && cart.nametable(0x2400) == 0x400,
            "453 keeps locked outer/mode bits but still changes the low bank and mirroring");
    cart.reset();
    require(cpu(0x8000) == 0 && cpu(0xc000) == 14, "453 reset clears the whole latch and lock");
    cart.write_cpu(0x8000, 0x42, 0);
    require(cpu(0x8000) == 40 && cpu(0xe000) == 43 && cart.nametable(0x2000) == 0x400,
            "453 AOROM mode banks all of PRG and selects one-screen page one");
    cart.write_cpu(0x8000, 0x13, 0);
    cart.write_chr(0x1fff, 0x4f);
    require(cpu(0x8000) == 44 && cart.nametable(0x2800) == 0 && cart.read_chr(0x1fff) == 0x4f,
            "453 preserves the locked AOROM mode and updates the one-screen page");
}

void realtec_456() {
    using namespace nespole::nes;
    auto image = make_rom({.mapper = 456, .prg_size = 0x80000, .chr_size = 0x80000, .prg_ram = 7});
    image.chr()[0x61000] = 0x5c;
    Cartridge cart;
    std::string error;
    require(cart.load(image.bytes, error), error);
    const auto write = [&](auto a, auto v) { cart.write_cpu(a, v, 0); };
    const auto cpu = [&](auto a) { return cart.peek_cpu(a).value; };
    write(0x8000, 6); write(0x8001, 0x2b);
    write(0x8000, 2); write(0x8001, 0x84);
    write(0x4000, 3); write(0x5000, 3); write(0x6000, 3);
    require(cpu(0x8000) == 11 && cpu(0x6000) == 3, "456 ignores nonmatching expansion writes and has MMC3 WRAM");
    write(0xa001, 0xc0); write(0x6000, 4);
    write(0x5fff, 0xff);
    require(cpu(0x8000) == 59 && cpu(0xe000) == 63 && cart.read_chr(0x1000) == 0x5c && cpu(0x6000) == 3,
            "456 expansion register banks PRG and CHR without depending on WRAM protection");
    write(0x4100, 1);
    require(cpu(0x8000) == 27 && cart.read_chr(0x1000) == 132, "456 $4100 selects a new 128 KiB block");
    cart.reset();
    require(cpu(0x8000) == 0 && cpu(0xe000) == 15 && cpu(0x6000) == 3,
            "456 reset clears banking while preserving WRAM");
}

void mmc3_multicart(unsigned mapper) {
    using namespace nespole::nes;
    auto image = make_rom({.mapper = mapper, .prg_size = 0x40000, .chr_size = 0x40000, .prg_ram = 7});
    const bool is37 = mapper == 37;
    Cartridge cart;
    std::string error;
    require(cart.load(image.bytes, error), error);
    std::uint64_t cycles{};
    const auto write = [&](auto a, auto v) { cart.write_cpu(a, v, cycles++); };
    const auto cpu = [&](auto a) { return cart.peek_cpu(a).resolve(0xff); };

    write(0xa001, 0x80);
    write(0x8000, 6); write(0x8001, 0x3a);
    write(0x8000, 7); write(0x8001, 0x23);
    write(0x8000, 0x80); write(0x8001, 0x85);
    for (unsigned outer = 0; outer < (is37 ? 8u : 2u); ++outer) {
        write(0x7fff, outer | 0xf8);
        const unsigned first37[]{2, 2, 2, 10, 26, 26, 26, 26};
        const unsigned second37[]{3, 3, 3, 11, 19, 19, 19, 27};
        const unsigned last37[]{7, 7, 7, 15, 31, 31, 31, 31};
        const auto first = is37 ? first37[outer] : 10 + outer * 16;
        const auto second = is37 ? second37[outer] : 3 + outer * 16;
        const auto last = is37 ? last37[outer] : 15 + outer * 16;
        const auto chr = (is37 ? outer >> 2 : outer) * 128;
        write(0x8000, 0x80);
        require(cpu(0x8000) == first && cpu(0xa000) == second && cpu(0xc000) == last - 1 && cpu(0xe000) == last,
                "Multicart PRG banking confines all four MMC3 slots to the selected block");
        require(cart.read_chr(0x1000) == chr + 4 && cart.read_chr(0x1400) == chr + 5,
                "Multicart selects CHR A17 externally and preserves MMC3 CHR inversion and 2 KiB alignment");
        write(0x8000, 0xc0);
        require(cpu(0x8000) == last - 1 && cpu(0xc000) == first,
                "Multicart PRG inversion swaps the switchable and fixed slots inside the block");
    }
    const auto last = cpu(0xe000);
    write(0xa001, 0x00); write(0x6000, 0);
    write(0xa001, 0xc0); write(0x6000, 0);
    require(cpu(0xe000) == last && cart.read_cpu(0x6000).mask == 0 && cart.peek_cpu(0x7fff).mask == 0,
            "Multicart register is write-only, with writes gated by MMC3 WRAM enable and protection");
    write(0xa001, 0x80); write(0x6000, 0);
    require(cpu(0xe000) == (is37 ? 7 : 15), "Re-enabling MMC3 WRAM writes re-enables the outer latch");

    Program program;
    program.store(0x8000, 6); program.store(0x8001, 5);
    program.store(0xa001, 0x80); program.store(0x6000, is37 ? 4 : 1);
    program.load(0x8000); program.insert(program.end(), {0x85, 0x00, 0x02});
    boot(image, program, true);
    Runner run(image.bytes);
    run.cycles(64);
    require(run.cpu(0) == 21 && run.ppu(0) == 128, "CPU program switched both multicart ROMs");
    const auto state = run.save();
    run.nes.reset();
    require(run.cpu(0x8000) == 5 && run.ppu(0) == 0 && run.nes.debug_state().pc == 0xe100,
            "Warm reset clears the multicart latch before fetching the reset vector, retaining the inner bank");
    run.restore(state);
    require(run.cpu(0x8000) == 21 && run.ppu(0) == 128, "Save state restores the multicart block");
    run.nes.power();
    require(run.cpu(0x8000) == 0 && run.ppu(0) == 0, "Power clears both inner and outer banks");
}

struct PirateMmc3Fixture : Runner {
    enum class NitraVariant { Standard, Mux, MuxWithPrgPatch };

    static Bytes image(const RomSpec& spec, NitraVariant variant) {
        auto rom = make_rom(spec);
        for (auto& b : rom.chr().subspan(std::min<std::size_t>(rom.chr().size(), 0x40000))) b ^= 0xff;
        if (variant != NitraVariant::Standard) {
            // Match the mux board's CRCs without using game data.
            constexpr std::uint8_t prg_suffix[]{0x0d, 0xc6, 0x46, 0x6a};
            std::ranges::copy(prg_suffix, rom.prg().end() - 4);
        }
        if (variant == NitraVariant::MuxWithPrgPatch) {
            constexpr std::uint8_t chr_suffix[]{0xed, 0x1e, 0xb0, 0x33};
            std::ranges::copy(chr_suffix, rom.chr().end() - 4);
            rom.prg()[0x20] ^= 0xff;
        }
        return std::move(rom.bytes);
    }

    explicit PirateMmc3Fixture(const RomSpec& spec, NitraVariant variant = NitraVariant::Standard)
        : Runner(image(spec, variant)) {}

    auto& cart() { return nespole::nes::MapperBusTestAccess::cartridge(nes); }
    void write(std::uint16_t a, std::uint8_t value) { cart().write_cpu(a, value, cycle++); }

    void a12_rise(unsigned low_cycles) {
        using namespace nespole::nes;
        cart().ppu_bus({0, PpuBusPhase::Address, PpuFetch::None, cycle * 3, 0, 0});
        for (unsigned i = 0; i < low_cycles; ++i) cart().clock_m2(cycle++);
        cart().ppu_bus({0x1000, PpuBusPhase::Address, PpuFetch::None, cycle * 3, 0, 0});
    }

    std::uint64_t cycle{};
};

void pirate_mmc3_182() {
    PirateMmc3Fixture f({.mapper = 182, .prg_size = 0x80000, .chr_size = 0x80000, .prg_ram = 7});
    f.write(0xa000, 4); f.write(0xc000, 0x0a);
    f.write(0xa000, 0); f.write(0xc000, 6);
    f.write(0x8001, 0);
    require(f.cpu(0x8000) == 10 && f.cpu(0xe000) == 15 && f.ppu(0) == 6 &&
            f.cart().nametable(0x2400) == 0x400, "182 scrambles MMC3 select, data and mirroring writes");
    f.write(0x8000, 0);
    require(f.cart().set_dip(5) && f.cart().read_cpu(0x6ffa, 0xa8).resolve(0xa8) == 0xad &&
            f.cart().peek_cpu(0x6003).mask == 0, "182 drives DIP bits only on the mirrored DIP address");
    f.write(0x7ffd, 0x72);
    require(f.cpu(0x8000) == 42 && f.cpu(0xe000) == 63 && f.ppu(0) == 249,
            "182 wide mode keeps MMC3-driven PRG A17 and CHR A17");
    f.write(0x6004, 0x85);
    require(f.cpu(0x8000) == 10 && f.cpu(0xc000) == 10, "182 can mirror a single 16 KiB bank");
    f.write(0x6000, 0xa5);
    require(f.cpu(0x8000) == 8 && f.cpu(0xc000) == 10, "182 can switch to a 32 KiB pair");
    f.write(0x6000, 0);
    f.write(0x6001, 0x13);
    const auto locked = f.save();
    f.write(0x6001, 0);
    f.write(0x6000, 0xa5);
    require(f.cpu(0x8000) == 58 && f.cpu(0xe000) == 63 && f.ppu(0) == 121 &&
            f.cart().peek_cpu(0x6000).mask == 0, "182 lock blocks writes to both latches and overlays WRAM");
    f.nes.reset();
    require(f.cpu(0x8000) == 10 && f.ppu(0) == 6, "182 reset unlocks and clears the outer bank");
    f.restore(locked);
    f.write(0x6001, 0);
    require(f.cpu(0x8000) == 58 && f.ppu(0) == 121, "182 restores the outer bank and the lock");
}

void pirate_mmc3_187() {
    PirateMmc3Fixture f({.mapper = 187, .prg_size = 0x40000, .chr_size = 0x80000});
    f.write(0x8000, 6); f.write(0x8001, 7);
    f.write(0x8000, 0); f.write(0x8001, 8);
    f.write(0x8000, 2); f.write(0x8001, 9);
    require(f.cpu(0x8000) == 7 && f.ppu(0) == 8 && f.ppu(0x1000) == 246,
            "187 uses PPU A12 for CHR A18");
    f.write(0x8000, 0x80);
    require(f.ppu(0) == 9 && f.ppu(0x1000) == 247, "187 CHR inversion does not move the outer CHR bit");
    require(f.cart().read_cpu(0x5abc, 0x35).resolve(0x35) == 0xb5 &&
            f.cart().peek_cpu(0x5abc).mask == 0x80, "187 drives only the known protection bit");
    f.write(0x5ffe, 0x8b);
    require(f.cpu(0x8000) == 10 && f.cpu(0xc000) == 10, "187 mirrors the NROM-128 override");
    f.write(0x5001, 0);
    require(f.cpu(0x8000) == 10, "187 override is decoded only on even writes");
    f.write(0x5000, 0xab);
    const auto wide = f.save();
    require(f.cpu(0x8000) == 8 && f.cpu(0xe000) == 11, "187 uses CPU A14 in NROM-256 mode");
    f.write(0x5000, 0);
    require(f.cpu(0x8000) == 7, "187 returns to the retained MMC3 bank");
    f.restore(wide);
    require(f.cpu(0x8000) == 8 && f.cpu(0xe000) == 11, "187 restores the PRG override");
}

void pirate_mmc3_196(unsigned submapper) {
    PirateMmc3Fixture f({.mapper = 196, .submapper = submapper, .prg_size = 0x80000, .prg_ram = 7});
    const auto odd = submapper == 2 ? 4 : 2;
    f.write(submapper ? 0x8000 : 0x8001, 6);
    f.write(0x8000 + odd, 5);
    require(f.cpu(0x8000) == (submapper == 3 ? 0 : 5), "196 decodes its specified MMC3 address line");
    f.write(0xa000, 0);
    f.write(0xa000 + odd, 0xc0);
    f.write(0x7ffe, 0x21);
    if (submapper == 0 || submapper == 3) {
        const auto first = submapper == 0 ? 12 : 8;
        require(f.cpu(0x8000) == first && f.cpu(0xe000) == first + 3 && f.cart().peek_cpu(0x7ffe).mask == 0,
                "196 NROM variants overlay WRAM and select a 32 KiB bank");
        const auto state = f.save();
        f.nes.power();
        require(f.cpu(0x8000) == 0, "196 power clears the outer bank");
        f.restore(state);
        require(f.cpu(0x8000) == first, "196 restores the outer bank and override mode");
    } else {
        require(f.cpu(0x8000) == 5 && f.cart().peek_cpu(0x7ffe).value == 0,
                "196 non-NROM variants retain MMC3 banking and WRAM write protection");
        f.write(0xa000 + odd, 0x80);
        f.write(0x7ffe, 0x9e);
        require(f.cart().peek_cpu(0x7ffe).value == 0x9e, "196 can write WRAM when the MMC3 allows it");
    }
}

void pirate_mmc3_238() {
    PirateMmc3Fixture f({.mapper = 238, .prg_size = 0x80000, .prg_ram = 7});
    f.write(0x8000, 6); f.write(0x8001, 11);
    require(f.cpu(0x8000) == 11 && f.cart().peek_cpu(0x401f).mask == 0, "238 leaves MMC3 PRG and the APU window alone");
    constexpr unsigned expected[]{0, 2, 2, 3};
    for (unsigned i = 0; i < 4; ++i) {
        f.write(i == 3 ? 0x7fff : 0x4020, 0xfc | i);
        require(f.cpu(0x4020) == expected[i] && f.cpu(0x6000) == expected[i] && f.cpu(0x7fff) == expected[i],
                "238 overlays the whole expansion/WRAM window with the protection LUT");
    }
    const auto state = f.save();
    f.write(0x5000, 0);
    f.restore(state);
    require(f.cpu(0x6000) == 3 &&
            !f.nes.debug_write(MemorySpace::Cpu, 0x6000, 0x99), "238 restores protection and hides header-declared WRAM");
}

void pirate_mmc3_250() {
    using Variant = PirateMmc3Fixture::NitraVariant;
    for (const auto variant : {Variant::Standard, Variant::Mux, Variant::MuxWithPrgPatch}) {
        PirateMmc3Fixture f({.mapper = 250, .prg_size = 0x20000, .chr_size = 0x20000, .prg_ram = 7}, variant);
        const bool mux = variant != Variant::Standard;
        f.write(0x8046, 0); f.write(0x8407, 0xff);
        require(f.cpu(0x8000) == 14 && f.cpu(0xc000) == (mux ? 6 : 7) && f.cpu(0xe000) == 15,
                "250 writes address-derived PRG registers and applies the mux only to the identified board");
        f.write(0x8006, 0x40);
        require(f.cpu(0x8000) == 7 && f.cpu(0xc000) == 14, "250 preserves the unaffected slots in either PRG mode");
        f.write(0x8002, 0); f.write(0x8407, 0);
        require(f.ppu(0x1000) == 7, "250 sends the address byte, not the data bus, to CHR registers");
        f.write(0xa001, 0); f.write(0xa480, 0);
        f.write(0x6000, 0xa5);
        f.write(0xa4c0, 0); f.write(0x6000, 0x42);
        require(f.cart().nametable(0x2400) == 0 && f.cpu(0x6000) == 0xa5,
                "250 address data drives mirroring and normal MMC3 WRAM protection");
    }
}

void pirate_mmc3_registry_and_irq() {
    using namespace nespole::nes;
    for (const unsigned mapper : {182, 187, 196, 238, 250}) {
        PirateMmc3Fixture f({.mapper = mapper, .format = RomFormat::INes});
        const auto latch = mapper == 182 ? 0xa001 : mapper == 250 ? 0xc001 : 0xc000;
        const auto odd = mapper == 196 ? 2 : mapper == 250 ? 0x400 : 1;
        f.a12_rise(3);
        f.write(latch, 1);
        f.write(0xc000 + odd, 0);
        f.write(0xe000 + odd, 0);
        f.a12_rise(2);
        require(!f.cart().irq(), "Pirate MMC3 filters short A12 pulses");
        f.a12_rise(3);
        require(!f.cart().irq(), "Pirate MMC3 loads the IRQ counter on a qualified edge");
        f.a12_rise(3);
        require(f.cart().irq(), "Pirate MMC3 asserts IRQ when the next qualified edge reaches zero");
        f.write(0xe000, 0);
        require(!f.cart().irq(), "Pirate MMC3 disables and acknowledges IRQ");
        require(!find_mapper({mapper, mapper == 196 ? 4u : 1u}), "Unassigned submappers are not registered");
    }
}

void pirate_mmc3_cold_boots() {
    struct Selection {
        unsigned mapper;
        std::uint16_t address;
        std::uint8_t value, result;
    };
    constexpr Selection selections[]{
        {182, 0x6000, 0x85, 10}, {187, 0x5000, 0x87, 6}, {196, 0x6000, 0x20, 8},
        {238, 0x4020, 0x01, 2}, {250, 0x8403, 0x00, 3},
    };
    for (const auto& [mapper, address, value, result] : selections) {
        auto image = make_rom({.mapper = mapper, .prg_size = 0x40000, .format = RomFormat::INes});
        Program program;
        if (mapper == 250) program.store(0x8006, 0xff);
        program.store(address, value);
        program.load(mapper == 238 ? address : 0x8000);
        program.insert(program.end(), {0x85, 0x00, 0x02});
        boot(image, program, true);
        Runner run(image.bytes);
        run.cycles(48);
        require(run.cpu(0) == result, "A cold-booted CPU program observes the board's selection");
    }
}

struct KashengFixture {
    explicit KashengFixture(const RomSpec& spec) {
        auto image = make_rom(spec);
        for (std::size_t i = 0; i < image.chr().size(); ++i)
            image.chr()[i] ^= (i >> 18) & 1 ? 0xff : 0;
        std::string error;
        require(cart.load(image.bytes, error), error);
    }

    void write(std::uint16_t a, std::uint8_t v) { cart.write_cpu(a, v, cycle++); }
    void bank(std::uint8_t select, std::uint8_t value) { write(0x8000, select); write(0x8001, value); }
    auto cpu(std::uint16_t a) const { return cart.peek_cpu(a).resolve(0xff); }
    auto chr(std::uint16_t a) { return cart.read_chr(a); }

    nespole::nes::Cartridge cart;
    std::uint64_t cycle{};
};

void pirate_mmc3_254() {
    using namespace nespole::nes;
    const auto image = make_rom({.mapper = 254, .prg_size = 0x20000, .chr_size = 0x20000,
                                 .format = RomFormat::INes});
    Runner run(image.bytes);
    auto& cart = MapperBusTestAccess::cartridge(run.nes);
    cart.write_cpu(0xbfff, 0xa5, 0);
    cart.write_cpu(0x7fff, 0x67, 1);
    require(cart.read_cpu(0x7fff).value == 0xc2 && cart.peek_cpu(0x7fff).value == 0xc2,
            "254 XORs reads through the mirrored $A001 write without changing the stored byte");
    cart.write_cpu(0x9fff, 3, 2);
    require(cart.read_cpu(0x7fff).value == 0xc2, "254 odd bank-data writes leave XOR enabled");
    const auto state = run.save();
    cart.write_cpu(0x9ffe, 6, 3);
    cart.write_cpu(0x9fff, 9, 4);
    require(cart.read_cpu(0x7fff).value == 0x67 && cart.peek_cpu(0x8000).value == 9,
            "254 even bank-select writes bypass XOR and still select the MMC3 register");
    cart.reset();
    require(cart.read_cpu(0x7fff).value == 0xc2, "254 warm reset re-enables XOR without clearing the mask");
    cart.write_cpu(0xa001, 0x20, 5);
    require(!cart.read_cpu(0x7fff).mask, "254 XOR does not drive the bus when WRAM is disabled");
    run.restore(state);
    require(cart.read_cpu(0x7fff).value == 0xc2, "254 restores the XOR mask and enable state");
}

void pirate_mmc3_258() {
    using namespace nespole::nes;
    const auto image = make_rom({.mapper = 258, .prg_size = 0x40000, .chr_size = 0x20000});
    Runner run(image.bytes);
    auto& cart = MapperBusTestAccess::cartridge(run.nes);
    cart.write_cpu(0x8000, 6, 0);
    cart.write_cpu(0x8001, 0x15, 1);
    require(run.cpu(0x8000) == 5 && run.cpu(0xe000) == 15, "158B MMC3 mode is limited to 128 KiB");
    cart.write_cpu(0x5ff8, 0x85, 2);
    require(run.cpu(0x8000) == 10 && run.cpu(0xc000) == 10, "158B selects mirrored NROM-128");
    cart.write_cpu(0x57f9, 0xa5, 3);
    require(run.cpu(0xc000) == 10, "158B decodes only low address bits 000 for writes");
    cart.write_cpu(0x57f8, 0xa5, 4);
    require(run.cpu(0x8000) == 8 && run.cpu(0xc000) == 10, "158B selects NROM-256 and ignores the low bank bit");
    cart.write_cpu(0x5000, 0, 5);
    require(run.cpu(0x8000) == 5 && run.cpu(0xe000) == 15, "158B returns to MMC3 without losing its inner banks");
    cart.write_cpu(0x5000, 0xa5, 6);
    run.nes.reset();
    require(run.cpu(0x8000) == 5 && run.cpu(0xe000) == 15,
            "158B warm reset returns to MMC3 PRG mode without clearing its inner banks");
    constexpr std::array<std::uint8_t, 8> result{0xa0, 0xa0, 0xa0, 0xa1, 0xa2, 0xa4, 0xaf, 0xa0};
    for (unsigned i = 0; i < result.size(); ++i) {
        const auto a = 0x5ff8 + i;
        require(cart.peek_cpu(a).resolve(0xa0) == result[i] && cart.read_cpu(a, 0xa0).resolve(0xa0) == result[i],
                "158B protection ORs an address-selected signature onto open bus");
    }
    require(!cart.peek_cpu(0x6000).mask, "158B does not expose WRAM without a declaration");
}

void pirate_mmc3_259() {
    using namespace nespole::nes;
    const auto image = make_rom({.mapper = 259, .prg_size = 0x40000, .chr_size = 0x20000});
    Runner run(image.bytes);
    auto& cart = MapperBusTestAccess::cartridge(run.nes);
    cart.write_cpu(0x6000, 7, 0);
    require(run.cpu(0x8000) == 0 && run.cpu(0xc000) == 0, "F-15 latch is disabled until MMC3 $A001 enables it");
    cart.write_cpu(0xa001, 0x80, 1);
    cart.write_cpu(0x7fff, 7, 2);
    require(run.cpu(0x8000) == 14 && run.cpu(0xc000) == 14, "F-15 lower PRG half has mirrored 16 KiB banks");
    cart.write_cpu(0xa001, 0xc0, 3);
    cart.write_cpu(0x60aa, 0xfb, 4);
    require(run.cpu(0x8000) == 20 && run.cpu(0xc000) == 22 && !cart.peek_cpu(0x60aa).mask,
            "F-15 bit 3 selects an aligned 32 KiB bank in the upper half, not WRAM");
    cart.write_cpu(0x8000, 0x46, 5);
    cart.write_cpu(0x8001, 3, 6);
    cart.write_cpu(0x8000, 0, 7);
    cart.write_cpu(0x8001, 0x42, 8);
    cart.write_cpu(0xa001, 0, 9);
    cart.write_cpu(0x7fff, 5, 10);
    require(run.cpu(0x8000) == 20 && run.cpu(0xc000) == 22 && run.ppu(0) == 0x42,
            "F-15 owns PRG while MMC3 owns CHR, and disabling the latch preserves its value");
}

void pirate_mmc3_260() {
    using namespace nespole::nes;
    auto image = make_rom({.mapper = 260, .prg_size = 0x100000, .chr_size = 0x100000, .prg_ram = 7});
    for (std::size_t i = 1; i < image.chr().size(); i += 0x400) image.chr()[i] = i >> 18;
    Runner run(image.bytes);
    auto& cart = MapperBusTestAccess::cartridge(run.nes);
    const auto chr = [&] { return (unsigned(run.ppu(1)) << 8) | run.ppu(0); };
    std::uint64_t cycle = 0;
    const auto write = [&](std::uint16_t a, std::uint8_t value) { cart.write_cpu(a, value, cycle++); };
    require(cart.dip_count() == 2 && cart.set_dip(2) && cart.read_cpu(0x5000).resolve(0xa1) == 0xa2,
            "HPxx drives only the two DIP bits");
    write(0x5ffd, 0x39);
    write(0x5ffe, 0x25);
    write(0x8000, 6);
    write(0x8001, 0x0b);
    write(0x8000, 0);
    write(0x8001, 0xbe);
    write(0xa000, 1);
    require(cart.nametable(0x2400) == 0, "HPxx MMC3 modes use A000 mirroring");
    for (unsigned mode = 0; mode < 4; ++mode) {
        write(0x5ffc, mode);
        require(run.cpu(0x8000) == ((mode & 2) ? 0x7b : 0x6b) &&
                run.cpu(0xe000) == 0x7f && chr() == ((mode & 1) ? 0x13e : 0x1be),
                "HPxx independently masks 128/256 KiB PRG and CHR in all four MMC3 modes");
    }
    write(0x5000, 4);
    write(0x8fff, 0);
    require(run.cpu(0x8000) == 0x72 && run.cpu(0xc000) == 0x72 && chr() == 0x128 &&
            cart.nametable(0x2400) == 0x400, "HPxx NROM-128 uses the latched vertical mirroring");
    write(0x5000, 5);
    require(run.cpu(0x8000) == 0x70 && run.cpu(0xc000) == 0x72 && chr() == 0x128,
            "HPxx NROM-256 aligns the PRG base to 32 KiB");
    write(0x5000, 6);
    write(0x8002, 4);
    require(chr() == 0x120 && cart.nametable(0x2400) == 0, "HPxx CNROM-16 uses one CHR bit and horizontal mirroring");
    write(0x5000, 0x87);
    write(0x8002, 2);
    require(chr() == 0x130 && cart.nametable(0x2400) == 0x400, "HPxx CNROM-32 uses two CHR bits");
    write(0x5000, 0);
    write(0x5001, 0x02);
    write(0x5002, 0x04);
    require(run.cpu(0x8000) == 0x70 && chr() == 0x130, "HPxx mode lock protects all three $5xxx registers");
    write(0xa001, 0x80);
    write(0x6000, 0x69);
    write(0xa001, 0xc0);
    write(0x6000, 0x96);
    require(run.cpu(0x6000) == 0x69, "HPxx WRAM honors MMC3 write protection in a locked discrete mode");
    const auto state = run.save();
    cart.reset();
    write(0x5001, 0x10);
    require(run.cpu(0xe000) == 0x3f && chr() == 0, "HPxx reset clears banks and releases the mode lock");
    run.restore(state);
    write(0x5ffe, 0);
    write(0x9000, 2);
    require(run.cpu(0x8000) == 0x70 && chr() == 0x130 && run.cpu(0x6000) == 0x69,
            "HPxx restores mode, lock, bases, and MMC3 WRAM");
}

void pirate_mmc3_263() {
    using namespace nespole::nes;
    const auto image = make_rom({.mapper = 263, .prg_size = 0x80000, .chr_size = 0x40000, .prg_ram = 7});
    Runner run(image.bytes);
    auto& cart = MapperBusTestAccess::cartridge(run.nes);
    cart.write_cpu(0x8fff, 0x21, 0); // MMC3 register 6
    cart.write_cpu(0x9ffe, 0x06, 1); // PRG bank $21
    cart.write_cpu(0x8001, 0, 2);    // A0 does not select the data register
    cart.write_cpu(0x9123, 0x27, 3); // CHR pair $27 -> $26/$27
    require(run.cpu(0x8000) == 0x21 && run.ppu(0) == 0x26 && run.ppu(0x400) == 0x27,
            "KOF97 decodes A12 instead of A0 and permutes bank selector and data");
    cart.write_cpu(0xafff, 2, 4);
    require(cart.nametable(0x2400) == 0, "KOF97 scrambles MMC3 mirroring data");
    cart.write_cpu(0xb111, 0x80, 5);
    cart.write_cpu(0x7555, 0x42, 6);
    cart.write_cpu(0xb000, 0x40, 7);
    require(!cart.peek_cpu(0x7555).mask, "KOF97 maps $Bxxx to MMC3 WRAM control");
    cart.write_cpu(0xb000, 0x80, 8);
    require(run.cpu(0x7555) == 0x42, "KOF97 preserves WRAM across disable/re-enable");
}

void pirate_mmc3_irq() {
    using namespace nespole::nes;
    for (unsigned mapper : {254u, 258u, 259u, 260u, 263u}) {
        const auto image = make_rom({.mapper = mapper});
        Cartridge cart;
        std::string error;
        require(cart.load(image.bytes, error), error);
        const bool scrambled = mapper == 263;
        if (mapper == 260) cart.write_cpu(0x5000, 0x87, 0);
        cart.write_cpu(0xc000, scrambled ? 2 : 1, 1);
        cart.write_cpu(scrambled ? 0xd000 : 0xc001, 0, 2);
        cart.write_cpu(scrambled ? 0xf000 : 0xe001, 0, 3);
        std::uint64_t cycle = 4;
        const auto edge = [&](unsigned low_cycles) {
            cart.ppu_bus({0, PpuBusPhase::Address, PpuFetch::None, cycle * 3, 0, 0});
            for (unsigned i = 0; i < low_cycles; ++i) cart.clock_m2(cycle++);
            cart.ppu_bus({0x1000, PpuBusPhase::Address, PpuFetch::None, cycle * 3, 0, 0});
        };
        edge(2);
        require(!cart.irq(), "Pirate MMC3 A12 rejects a short low period");
        edge(3);
        require(!cart.irq(), "Pirate MMC3 qualified A12 edge reloads the counter to 1");
        edge(3);
        require(cart.irq(), "Pirate MMC3 next qualified edge decrements to zero and asserts IRQ");
        cart.write_cpu(0xe000, 0, cycle);
        require(!cart.irq(), "Pirate MMC3 IRQ acknowledge");
        require(!find_mapper({mapper, 1}), "Pirate MMC3 does not claim unspecified submappers");
    }
}

void kasheng115() {
    KashengFixture f({.mapper = 115, .prg_size = 0x80000, .chr_size = 0x80000, .prg_ram = 7});
    require(f.cpu(0xe000) == 31 && f.chr(0) == 0, "115 powers on with outer banks clear");
    f.bank(6, 5);
    f.bank(0, 0x13);
    f.write(0xa001, 0x40);
    f.write(0x7ffc, 0x40);
    f.write(0x6ffd, 0xff);
    require(f.cpu(0x8000) == 37 && f.cpu(0xe000) == 63 &&
            f.chr(0) == (0xff ^ 0x12) && f.chr(0x400) == (0xff ^ 0x13),
            "115 mirrored outer bits work independently of WRAM control");
    f.write(0x6000, 0xc3);
    require(f.cpu(0x8000) == 38 && f.cpu(0xa000) == 39 &&
            f.cpu(0xc000) == 38 && f.cpu(0xe000) == 39, "115 NROM-128 mirrors the selected bank");
    f.write(0x6000, 0xe3);
    require(f.cpu(0x8000) == 36 && f.cpu(0xe000) == 39, "115 NROM-256 takes A14 from the CPU");
    f.write(0x6000, 0);
    require(f.cpu(0x8000) == 5 && f.cart.read_cpu(0x6000).mask == 0, "115 can restore MMC3 with no WRAM response");
    require(f.cart.set_dip(5) && f.cart.read_cpu(0x7ffe).mask == 7 &&
            f.cart.read_cpu(0x7ffe).resolve(0xa8) == 0xad, "115 solder pads only drive the low three bits");
}

void kasheng121() {
    KashengFixture f({.mapper = 121, .prg_size = 0x40000, .chr_size = 0x80000});
    constexpr std::array values{0x83, 0x83, 0x42, 0x00};
    for (unsigned i = 0; i < values.size(); ++i) {
        f.write(0x5100 + i, 0xfc | i);
        require(f.cpu(0x5fff) == values[i] && f.cart.read_cpu(0x5000).mask == 0xff,
                "121 protection lookup is mirrored and uses only two index bits");
    }
    require(f.cart.peek_cpu(0x4fff).mask == 0, "121 protection does not respond outside the expansion window");
    f.bank(0, 4);
    f.bank(2, 6);
    require(f.chr(0) == 4 && f.chr(0x1000) == (0xff ^ 6), "121 A9711 CHR A18 follows physical PPU A12");
    f.write(0x8000, 0x80);
    require(f.chr(0) == 6 && f.chr(0x1000) == (0xff ^ 4), "121 CHR inversion does not invert outer A18");

    f.bank(6, 0x10);
    f.write(0x9fff, 0x26);
    require(f.cpu(0xe000) == 2, "121 applies the six-bit reversed latch on a mirrored protection selection");
    f.write(0x8001, 0x08);
    require(f.cpu(0x8000) == 8 && f.cpu(0xe000) == 4, "121 index 26 updates the override and the MMC3 bank");
    f.write(0x8003, 0x28);
    f.write(0x8001, 0x04);
    f.write(0x8003, 0x2a);
    f.write(0x8001, 0x02);
    f.write(0x8003, 0x2f);
    require(f.cpu(0xa000) == 16 && f.cpu(0xc000) == 8 && f.cpu(0xe000) == 4,
            "121 index 2F preserves all previously selected overrides");
    f.write(0x8003, 0x29);
    f.write(0x8001, 0);
    f.write(0x8003, 0x2c);
    require(f.cpu(0xe000) == 16, "121 one-shot override ignores later latch writes and 2C ignores zero");
    f.write(0x8003, 0x47);
    require(f.cpu(0x8000) == 30 && f.cpu(0xc000) == 8 && f.cpu(0xe000) == 31,
            "121 invalid index drops overrides and forwards the MMC3 mode bits");

    KashengFixture multicart({.mapper = 121, .prg_size = 0x80000, .chr_size = 0x80000});
    require(multicart.cpu(0xe000) == 63 && multicart.chr(0) == 0xff, "121 A9713 powers on in the upper block");
    multicart.write(0x5100, 0);
    require(multicart.cpu(0xe000) == 63, "121 A9713 ignores nonmatching outer register addresses");
    multicart.write(0x5f9a, 2);
    require(multicart.cpu(0xe000) == 31 && multicart.chr(0) == 0 &&
            multicart.cpu(0x5000) == 0x42, "121 A9713 mirrored outer write also selects a protection value");
}

void kasheng197(unsigned submapper, RomFormat format = RomFormat::Nes2) {
    KashengFixture f({.mapper = 197, .submapper = submapper, .prg_size = 0x40000,
                       .chr_size = 0x80000, .format = format});
    constexpr std::array banks{0x11, 0x25, 0x32, 0x43, 0x54, 0x65};
    constexpr unsigned expected[][4]{{16, 17, 50, 67}, {36, 37, 84, 101},
                                      {16, 37, 50, 101}, {16, 17, 50, 67}};
    for (unsigned i = 0; i < banks.size(); ++i) f.bank(i, banks[i]);
    for (unsigned invert : {0, 1}) {
        f.write(0x8000, invert << 7);
        for (unsigned slot = 0; slot < 4; ++slot) {
            const auto bank = expected[submapper][slot ^ (invert << 1)];
            require(f.chr(slot * 0x800) == bank * 2 && f.chr(slot * 0x800 + 0x7ff) == bank * 2 + 1,
                    "197 selects each 2 KiB bank using the board's physical address wiring and inversion");
        }
    }
    f.bank(6, 0x14);
    require(f.cpu(0x8000) == 0x14 && f.cpu(0xe000) == 0x1f, "197 preserves MMC3 PRG banking by default");
    f.write(0xa001, 0x80);
    f.write(0x7fff, 8);
    if (submapper == 3) {
        require(f.cpu(0x8000) == 4 && f.cpu(0xe000) == 15, "197.3 can force PRG A17 low");
        f.write(0x6000, 9);
        f.write(0xa001, 0xc0); f.write(0x6000, 8);
        f.write(0xa001, 0x00); f.write(0x6000, 0);
        require(f.cpu(0x8000) == 20 && f.cpu(0xe000) == 31 && f.cart.peek_cpu(0x6000).mask == 0,
                "197.3 can force PRG A17 high and disables latch writes with either WRAM protection bit");
        f.write(0xa001, 0x80); f.write(0x6000, 1);
        require(f.cpu(0x8000) == 20, "197.3 ignores outer bit 0 in 256 KiB mode");
    } else {
        require(f.cpu(0x8000) == 20 && f.cpu(0xe000) == 31, "197.0–2 have no PRG outer latch");
    }
}

void kasheng219() {
    KashengFixture f({.mapper = 219, .prg_size = 0x80000, .chr_size = 0x80000});
    require(f.cpu(0xe000) == 63 && f.chr(0) == 0x7f, "219 powers on with both outer bits set");
    f.write(0x5ffe, 0);
    require(f.cpu(0xe000) == 47 && f.chr(0) == 0xff, "219 outer bit 0 selects a 128 KiB block");
    f.write(0x5003, 0);
    f.bank(0x46, 0x37);
    f.bank(0xc0, 0x85);
    require(f.cpu(0xc000) == 7 && f.cpu(0xe000) == 15 &&
            f.chr(0x1000) == 4 && f.chr(0x1400) == 5, "219 MMC3 mode masks both ROMs and honors CHR inversion");
    f.write(0x8006, 0x26);
    f.write(0x8001, 0x04);
    for (unsigned slot = 1; slot < 4; ++slot) f.bank(0x26 - slot, (slot + 1) << 2);
    require(f.cpu(0x8000) == 8 && f.cpu(0xa000) == 4 && f.cpu(0xc000) == 12 && f.cpu(0xe000) == 2,
            "219 extended mode selects all four PRG slots with reversed data bits");
    f.bank(0x0c, 5);
    f.bank(0x09, 0x16);
    f.bank(0x0b, 0x14);
    f.bank(0x0d, 0x1c);
    f.bank(0x0f, 0x1c);
    for (unsigned slot = 0; slot < 4; ++slot) f.bank(0x13 + slot * 4, 2 * slot);
    require(f.chr(0) == 0x5b && f.chr(0x400) == 0x5b && f.chr(0x800) == 0x5e && f.chr(0xc00) == 0x5f,
            "219 low CHR half ORs the latch, data and index bit 1");
    require(f.chr(0x1000) == 0x50 && f.chr(0x1400) == 0x51 &&
            f.chr(0x1800) == 0x52 && f.chr(0x1c00) == 0x53, "219 upper CHR half uses four independent 1 KiB banks");
    f.bank(0x27, 0xff);
    require(f.cpu(0xe000) == 2, "219 ignores undefined extended bank indices");
    f.write(0x8002, 0x40);
    require(f.cpu(0xc000) == 7 && f.cpu(0xe000) == 15 && f.chr(0) == 4,
            "219 returns to independent MMC3 banks, with the mode write also setting the MMC3 index");
}

void kasheng_state() {
    using namespace nespole::nes;
    auto image = make_rom({.mapper = 219, .prg_size = 0x80000, .chr_size = 0x80000});
    Runner run(image.bytes);
    auto& cart = MapperBusTestAccess::cartridge(run.nes);
    cart.write_cpu(0x5002, 0, 0);
    cart.write_cpu(0x8002, 0x26, 1);
    cart.write_cpu(0x8001, 0x20, 2);
    cart.write_cpu(0x8000, 0x08, 3);
    cart.write_cpu(0x8001, 5, 4);
    cart.write_cpu(0x8000, 0x09, 5);
    auto state = run.save();
    run.nes.power();
    require(run.cpu(0x8000) == 48, "219 power clears extended banks and restores outer block 3");
    run.restore(state);
    cart.write_cpu(0x8001, 8, 6);
    require(run.cpu(0x8000) == 33 && run.ppu(0) == 0x54,
            "219 state restores outer bank, extended mode, bank mappings and pending CHR latch");
}

void kasheng_mmc3_irq_and_registry() {
    using namespace nespole::nes;
    for (auto [mapper, submapper] : {std::pair{115u, 0u}, {121u, 0u}, {197u, 0u}, {197u, 1u},
                                    {197u, 2u}, {197u, 3u}, {219u, 0u}}) {
        KashengFixture f({.mapper = mapper, .submapper = submapper});
        if (mapper == 219) f.write(0x8002, 0x20);
        f.write(0xa000, 0);
        require(f.cart.nametable(0x2400) == 0x400, "Kasheng boards preserve MMC3 mirroring");
        f.write(0xc000, 0);
        f.write(0xc001, 0);
        f.write(0xe001, 0);
        const auto ppu = [&](std::uint16_t a) {
            f.cart.ppu_bus({a, PpuBusPhase::Address, PpuFetch::None, f.cycle * 3, 0, 0});
        };
        ppu(0);
        for (unsigned i = 0; i < 2; ++i) f.cart.clock_m2(f.cycle++);
        ppu(0x1000);
        require(!f.cart.irq(), "Kasheng MMC3 IRQ ignores a short A12 pulse");
        ppu(0);
        for (unsigned i = 0; i < 3; ++i) f.cart.clock_m2(f.cycle++);
        ppu(0x1000);
        require(f.cart.irq(), "Kasheng MMC3 clocks a qualified A12 edge, including a zero latch");
        f.write(0xe000, 0);
        require(!f.cart.irq(), "Kasheng MMC3 acknowledges the IRQ");
    }
    for (auto mapper : {115u, 121u, 197u, 219u, 291u, 420u, 459u}) {
        auto unsupported = make_rom({.mapper = mapper, .submapper = 4});
        Cartridge cart;
        std::string error;
        require(!cart.load(unsupported.bytes, error) &&
                error == "Unsupported NES mapper " + std::to_string(mapper) + " submapper 4",
                "Kasheng registration rejects unrecognized NES 2.0 submappers");
    }
}

void txsrom() {
    auto image = make_rom({.mapper = 118, .prg_size = 0x10000, .chr_size = 0x40000});
    Program program;
    for (unsigned reg = 0; reg < 6; ++reg) {
        program.store(0x8000, reg);
        program.store(0x8001, reg == 1 || reg == 2 || reg == 5 ? 0x80 : 0);
    }
    program.store(0xa000, 0);
    program.wait_for(0);
    program.store(0x8000, 0x80);
    program.store(0xa000, 1);
    program.push_back(0x02);
    boot(image, program);
    Runner run(image.bytes);
    run.cycles(100);
    require(run.nes.debug_write(MemorySpace::Ppu, 0x2000, 0x5a) &&
            run.nes.debug_write(MemorySpace::Ppu, 0x2800, 0xa5), "Write both TxSROM CIRAM pages");
    require(run.ppu(0x2400) == 0x5a && run.ppu(0x2c00) == 0xa5 && run.ppu(0x0800) == 128,
            "TxSROM uses the CHR A17 output for both CIRAM and a physically present CHR ROM line");
    require(run.ppu(0x3000) == 0xa5 && run.ppu(0x3400) == 0x5a,
            "TxSROM ignores PPU A13 but still decodes A12 on nametable accesses");
    const auto state = run.save();
    require(run.nes.debug_write(MemorySpace::Wram, 0, 1), "Release the TxSROM test program");
    run.cycles(40);
    require(run.ppu(0x2000) == 0xa5 && run.ppu(0x2400) == 0x5a &&
            run.ppu(0x2800) == 0x5a && run.ppu(0x2c00) == 0xa5,
            "TxSROM uses R2 through R5 in inverted CHR mode, regardless of $A000");
    run.nes.reset();
    require(run.ppu(0x2000) == 0xa5, "Warm reset preserves TxSROM CHR mode and CIRAM");
    run.restore(state);
    require(run.ppu(0x2000) == 0x5a && run.ppu(0x2c00) == 0xa5,
            "Save state restores TxSROM CIRAM routing and contents");
}

void tqrom() {
    for (const auto format : {RomFormat::INes, RomFormat::Nes2}) {
        auto image = make_rom({.mapper = 119, .prg_size = 0x10000, .chr_size = 0x10000,
                               .format = format, .chr_ram = format == RomFormat::Nes2 ? 7u : 0u});
        Program program;
        program.store(0x8000, 0); program.store(0x8001, 0x7f);
        program.store(0x8000, 2); program.store(0x8001, 0xa7);
        program.wait_for(0);
        program.store(0x8000, 0x80);
        program.push_back(0x02);
        boot(image, program);
        Runner run(image.bytes);
        run.cycles(80);
        require(run.ppu(0x1000) == 0x27 && !run.nes.debug_write(MemorySpace::Ppu, 0x1000, 0xff),
                "TQROM CHR ROM is mirrored to its physical size and not writable");
        require(run.nes.debug_write(MemorySpace::Ppu, 0x0000, 0x5a) &&
                run.nes.debug_write(MemorySpace::Ppu, 0x0400, 0xa5), "TQROM has 8 KiB of writable CHR RAM");
        const auto state = run.save();
        require(run.nes.debug_write(MemorySpace::Wram, 0, 1), "Release the TQROM test program");
        run.cycles(40);
        require(run.ppu(0) == 0x27 && run.ppu(0x1000) == 0x5a && run.ppu(0x1400) == 0xa5,
                "TQROM inversion relocates ROM and the aligned 2 KiB RAM pair");
        run.nes.reset();
        require(run.ppu(0) == 0x27 && run.ppu(0x1000) == 0x5a, "Warm reset preserves TQROM selection and RAM");
        require(run.nes.debug_write(MemorySpace::Ppu, 0x1000, 0x11), "Mutate TQROM RAM after snapshot");
        run.restore(state);
        require(run.ppu(0) == 0x5a && run.ppu(0x0400) == 0xa5 && run.ppu(0x1000) == 0x27,
                "Save state restores TQROM banking and CHR RAM");
    }
}

struct ClassicMmc3Cart : nespole::nes::Cartridge {
    explicit ClassicMmc3Cart(RomSpec spec) {
        auto image = make_rom(spec);
        for (std::size_t offset = 0; offset < image.prg_size; offset += 0x2000)
            image.prg()[offset + 1] = offset >> 21;
        for (std::size_t offset = 0; offset < image.chr().size(); offset += 0x400)
            image.chr()[offset + 1] = offset >> 18;
        std::string error;
        const auto loaded = load(image.bytes, error);
        require(loaded, error);
    }

    unsigned prg(std::uint16_t address) const {
        const unsigned high = address >= 0x8000 ? peek_cpu(address + 1).value : 0;
        return peek_cpu(address).value | (high << 8);
    }
    unsigned chr(std::uint16_t address) { return read_chr(address) | (read_chr(address + 1) << 8); }
    void write(std::uint16_t address, std::uint8_t value) { write_cpu(address, value, cycle_++); }
    void bank(std::uint8_t select, std::uint8_t value) {
        write(0x8000, select);
        write(0x8001, value);
    }

    Bytes save() {
        Bytes bytes;
        nespole::nes::StateArchive state{&bytes};
        state.cartridge(*this, nespole::nes::StateArchive::Layout::Controls);
        return bytes;
    }

    void restore(const Bytes& bytes) {
        nespole::nes::StateArchive state{nullptr, bytes};
        state.cartridge(*this, nespole::nes::StateArchive::Layout::Controls);
        require(state.valid && state.input.empty(), "Classic MMC3 cartridge state loads");
    }

private:
    std::uint64_t cycle_{};
};

void realtec_hsk007() {
    using nespole::nes::find_mapper;
    require(!find_mapper({394, 2}), "394 rejects unassigned PCB variants");
    for (const unsigned submapper : {0u, 1u}) {
        ClassicMmc3Cart cart({.mapper = 394, .submapper = submapper, .prg_size = 0x100000, .chr_size = 0x100000});
        require(cart.prg(0x8000) == 96 && cart.prg(0xe000) == 127 && cart.chr(0) == 768,
                "394 powers on in the MMC3 menu with both A19 and A18 set");
        cart.write(0x5001, 0);
        cart.write(0x5003, 0);
        require(cart.prg(0x8000) == 96 && cart.prg(0xe000) == 127 && cart.chr(0) == 768,
                "394 outer registers require address bit 3");

        cart.bank(6, 0x1b);
        cart.bank(2, 0x85);
        cart.write(0x5ffd, 0x0a);
        cart.write(0x500b, 0);
        const unsigned chr_a18 = submapper ? 256 : 0;
        require(cart.prg(0x8000) == 75 && cart.chr(0x1000) == chr_a18 + 5,
                "394 separates CHR A18 from PRG A18 on submapper 1");
        cart.write(0x500b, 0x48);
        require(cart.prg(0x8000) == 91 && cart.chr(0x1000) == chr_a18 + 133,
                "394 narrow MMC3 windows take A17 from the outer register");
        cart.bank(6, 0x0b);
        cart.bank(2, 5);
        cart.write(0x500b, 0xd8);
        require(cart.prg(0x8000) == 75 && cart.chr(0x1000) == chr_a18 + 5,
                "394 wide MMC3 windows ignore forced A17 bits");
        cart.write(0x5009, 3);
        cart.write(0x500b, 0x0e);
        cart.bank(6, 0x1b);
        require(cart.prg(0x8000) == 124 && cart.prg(0xe000) == 127 && cart.chr(0x1000) == (submapper ? 5u : 261u),
                "394 BNROM uses its 32 KiB PRG latch but retains MMC3 CHR registers");

        cart.write(0x5009, 0x14);
        cart.write(0x500b, 0);
        cart.write(0xd000, 0x9e);
        cart.write(0x8000, 0x13);
        cart.write(0x8003, 0x15);
        cart.write(0x9000, 0x89);
        require(cart.prg(0x8000) == 19 && cart.peek_cpu(0x6000).value == 21 && cart.chr(0) == 649,
                "394 J.Y. mode sources A17 from the ASIC and maps its optional $6000 ROM");
        cart.write(0xd000, 0xfe);
        cart.write(0xb000, 0x8a);
        require(cart.read_nametable(0x2001, {}) == 2,
                "394 J.Y. ROM nametables use the same outer CHR bank as pattern data");
        require(cart.set_dip(2) && cart.peek_cpu(0x5000).mask == 0xc0 &&
                cart.peek_cpu(0x5000).resolve(0x35) == 0xb5 && cart.peek_cpu(0x5009).mask == 0,
                "394 exposes J.Y. DIP readback, not its write-only mode latch");
        cart.write(0x5800, 23);
        cart.write(0x5801, 17);
        for (unsigned cycle = 0; cycle < 8; ++cycle) cart.clock_m2(cycle);
        require(cart.peek_cpu(0x5800).value == 0x87 && cart.peek_cpu(0x5801).value == 1,
                "394 J.Y. multiplier is clocked and readable");

        cart.write(0x5009, 0x1c);
        require(cart.prg(0x8000) == 19 && cart.chr(0) == 649 + chr_a18,
                "394 mode 3 retains the ASIC while D3 selects CHR A18 on submapper 1 only");
        const auto state = cart.save();
        const nespole::nes::Cartridge copy = cart;
        cart.reset();
        require(cart.prg(0x8000) == 123 && cart.chr(0x1000) == 773 && cart.dip_value() == 2,
                "394 warm reset restores menu latches without clearing MMC3 banking or solder pads");
        cart.restore(state);
        require(cart.prg(0x8000) == 19 && cart.chr(0) == 649 + chr_a18 && copy.peek_cpu(0x8000).value == 19,
                "394 save states and cartridge copies preserve both core and outer registers");
        cart.write(0xc001, 0x44);
        cart.write(0xc004, 7);
        cart.write(0xc005, 0xff);
        cart.write(0xc003, 0);
        cart.clock_m2(100);
        require(cart.irq(), "394 routes M2 to the J.Y. IRQ counter in ASIC mode");
        cart.write(0x5009, 0x08);
        require(!cart.irq(), "394 disconnects the J.Y. IRQ in MMC3 mode");
        cart.write(0x5009, 0x10);
        require(cart.irq(), "394 switching modes preserves the inactive core");
    }
}

void realtec_8210() {
    require(!nespole::nes::find_mapper({395, 1}), "395 has no assigned alternate submapper");
    ClassicMmc3Cart cart({.mapper = 395, .prg_size = 0x200000, .chr_size = 0x200000, .prg_ram = 7});
    cart.bank(6, 0x1b);
    cart.bank(2, 0x85);
    require(cart.prg(0x8000) == 27 && cart.chr(0x1000) == 133, "395 powers up in wide MMC3 mode");
    for (const std::uint8_t protect : {0, 0xc0}) {
        cart.write(0xa001, protect);
        cart.write(0x7fef, 0x38);
        require(cart.prg(0x8000) == 27 && cart.chr(0x1000) == 133, "395 outer writes obey MMC3 WRAM protection");
    }
    cart.write(0xa001, 0x80);
    cart.write(0x7fef, 0x38);
    cart.write(0x7fff, 0x31);
    require(cart.prg(0x8000) == 251 && cart.chr(0x1000) == 1925,
            "395 selects high PRG and CHR bits without overriding MMC3 A17 in wide mode");
    cart.write(0x6010, 0x68);
    require(cart.prg(0x8000) == 235 && cart.chr(0x1000) == 1797,
            "395 narrow mode overrides the two A17 pins independently of the MMC3");
    cart.write(0x6010, 0xf9);
    cart.write(0x6000, 0);
    cart.write(0x6010, 0);
    require(cart.prg(0x8000) == 251 && cart.chr(0x1000) == 1925 &&
            cart.peek_cpu(0x6000).mask == 0 && cart.read_cpu(0x6010, 0x5a).resolve(0x5a) == 0x5a,
            "395 D7 locks both registers and their read addresses float even with header-declared RAM");
    const auto state = cart.save();
    cart.reset();
    require(cart.prg(0x8000) == 27 && cart.chr(0x1000) == 133, "395 reset clears outer but not inner MMC3 banks");
    cart.write(0x6000, 0x10);
    require(cart.prg(0x8000) == 59 && cart.chr(0x1000) == 389, "395 reset releases the outer bank lock");
    cart.restore(state);
    cart.write(0x6000, 0);
    require(cart.prg(0x8000) == 251 && cart.chr(0x1000) == 1925, "395 state restores the lock and bank pins");
    cart.write(0xc000, 0);
    cart.write(0xc001, 0);
    cart.write(0xe001, 0);
    for (unsigned cycle = 0; cycle < 3; ++cycle) cart.clock_m2(cycle);
    cart.ppu_bus({0x1000, nespole::nes::PpuBusPhase::Address, nespole::nes::PpuFetch::None, 9, 0, 9});
    require(cart.irq(), "395 clocked A12 edge asserts the MMC3 IRQ");
    cart.reset();
    require(!cart.irq(), "395 warm reset clears an asserted IRQ");
}

void realtec_menu_boots() {
    for (const auto& [mapper, submapper] : {std::pair{394u, 0u}, {394u, 1u}, {395u, 0u}}) {
        auto image = make_rom({.mapper = mapper, .submapper = submapper, .prg_size = 0x100000, .chr_size = 0x100000});
        Program menu;
        menu.load(0x8000);
        menu.insert(menu.end(), {0x85, 0x20});
        if (mapper == 394) {
            menu.store(0x500b, 6);
            menu.store(0x5009, 0);
        } else {
            menu.store(0xa001, 0x80);
            menu.store(0x6000, 0x10);
            menu.store(0x6010, 0x80);
        }
        menu.load(0x8000);
        menu.insert(menu.end(), {0x85, 0x21, 0x02});
        boot(image, menu, true);
        Runner run(image.bytes);
        run.cycles(100);
        require(run.cpu(0x20) == (mapper == 394 ? 96 : 0) && run.cpu(0x21) == (mapper == 394 ? 12 : 32),
                "Realtec synthetic menu boots and switches to a title bank");
    }
}

void mapper106() {
    ClassicMmc3Cart cart({.mapper = 106, .prg_size = 0x40000, .chr_size = 0x20000, .format = RomFormat::INes});
    require(cart.prg(0xe000) == 31, "106 powers up with the reset vector in the last bank");
    cart.write(0xc008, 3);
    cart.write(0x8009, 4);
    cart.write(0x800a, 0x15);
    cart.write(0xfffb, 6);
    require(cart.prg(0x8000) == 19 && cart.prg(0xa000) == 4 &&
            cart.prg(0xc000) == 21 && cart.prg(0xe000) == 22, "106 PRG slots select the wired ROM chips");
    cart.write(0x8000, 0xff);
    cart.write(0x8001, 0xfe);
    cart.write(0x8004, 0x85);
    require(cart.chr(0) == 126 && cart.chr(0x400) == 127 && cart.chr(0x1000) == 5,
            "106 CHR slots force the low bit in the first four slots and ignore bit 7");
    cart.write(0x800c, 0);
    require(cart.nametable(0x2400) == 0x400, "106 selects vertical mirroring");
    cart.write(0x800c, 1);
    require(cart.nametable(0x2400) == 0, "106 selects horizontal mirroring");
    cart.write(0x7000, 0x56);
    require(cart.prg(0x7000) == 0x56, "106 exposes WRAM in legacy dumps");

    cart.write(0x800d, 0);
    cart.write(0x800e, 0xfd);
    cart.clock_m2(100);
    cart.write(0x800f, 0xff);
    require(!cart.irq(), "106 counts while IRQ is disabled but has not saturated yet");
    cart.clock_m2(101);
    require(cart.irq(), "106 raises IRQ at $FFFF");
    cart.clock_m2(102);
    require(cart.irq(), "106 counter saturates rather than wrapping");
    cart.write(0x800e, 0xfe);
    require(!cart.irq(), "106 deasserts IRQ when the counter is no longer $FFFF");
    cart.clock_m2(103);
    require(cart.irq(), "106 remains armed after writing the low byte");
    cart.write(0x800d, 0);
    require(!cart.irq(), "106 acknowledges IRQ and disables the output");
}

void h2288() {
    ClassicMmc3Cart cart({.mapper = 123, .prg_size = 0x40000, .chr_size = 0x40000});
    cart.bank(4, 7);
    cart.bank(1, 9);
    require(cart.prg(0x8000) == 7 && cart.chr(0x1400) == 9, "123 scrambles PRG and CHR register indices");
    cart.write(0x57ff, 0x61);
    require(cart.prg(0x8000) == 7, "123 ignores addresses below its outer PRG window");
    cart.write(0x5ffe, 0x69);
    require(cart.prg(0x8000) == 22 && cart.prg(0xc000) == 22 && cart.chr(0x1400) == 9,
            "123 replaces PRG with mirrored 16 KiB NROM without changing CHR");
    cart.write(0x5800, 0x6b);
    require(cart.prg(0x8000) == 20 && cart.prg(0xc000) == 22, "123 selects 32 KiB NROM");
    cart.write(0x5800, 0x29);
    require(cart.prg(0x8000) == 7, "123 restores MMC3 banking when the override is off");
}

void tec9719() {
    ClassicMmc3Cart cart({.mapper = 126, .prg_size = 0x400000, .chr_size = 0x200000, .prg_ram = 7});
    cart.bank(6, 0x17);
    cart.bank(2, 0x84);
    require(cart.prg(0x8000) == 279 && cart.chr(0x1000) == 388,
            "126 powers up with both PRG A21 and the repurposed CHR A18 high");
    cart.write(0x6000, 0x10);
    require(cart.chr(0x1000) == 900, "126 does not invert the independent CHR A19 line");
    cart.write(0x6000, 0);

    cart.write(0xa001, 0);
    cart.write(0x7000, 0xe3);
    require(cart.prg(0x7000) == 0xe3 && cart.prg(0x8000) == 279,
            "126 disabling the outer registers leaves their underlying WRAM enabled");
    cart.write(0xa001, 0x80);
    cart.write(0x7000, 0xe3);
    require(cart.prg(0x7000) == 0xe3 && cart.prg(0x8000) == 55 && cart.chr(0x1000) == 1028,
            "126 overlays WRAM and selects independent outer PRG and CHR address lines");
    require(cart.set_dip(1), "126 exposes the SL0 jumper");
    cart.write(0x6001, 3);
    require(cart.peek_cpu(0x8000).value == 0, "126 SL0 can replace CPU A0");
    cart.write(0xa000, 3);
    require(cart.nametable(0x2000) == 0x400 && cart.nametable(0x2c00) == 0x400, "126 enables one-screen mirroring");
    cart.write(0x6001, 0);
    require(cart.nametable(0x2000) == 0, "126 can return to MMC3 mirroring");

    cart.write(0x6003, 1);
    require(cart.prg(0xc000) == 54, "126 selects a mirrored NROM-128 bank");
    cart.write(0x6003, 3);
    require(cart.prg(0x8000) == 52 && cart.prg(0xc000) == 54, "126 selects NROM-256");
    cart.write(0x8000, 6);
    cart.write(0x6003, 0x1d);
    cart.write(0xe000, 3);
    require(cart.prg(0x8000) == 54 && cart.prg(0xe000) == 63, "126 UNROM aliases writes and fixes the upper bank");
    ClassicMmc3Cart inverted({.mapper = 126, .prg_size = 0x40000});
    inverted.bank(0x46, 3);
    inverted.write(0x6000, 0x20);
    inverted.write(0x6003, 0x0d);
    require(inverted.prg(0x8000) == 28 && inverted.prg(0xa000) == 29 &&
            inverted.prg(0xc000) == 6 && inverted.prg(0xe000) == 7,
            "126 UNROM holds MMC3 A13 low but preserves MMC3 PRG inversion");
    cart.write(0x6003, 0x3f);
    cart.write(0xa000, 0x13);
    require(cart.prg(0x8000) == 60 && cart.prg(0xe000) == 63 && cart.nametable(0x2000) == 0x400,
            "126 ANROM switches 32 KiB and selects one-screen mirroring through the PRG latch");

    cart.write(0x6002, 0xff);
    require(cart.chr(0) == 1144, "126 selects an 8 KiB CHR bank");
    cart.write(0x6003, 0x90);
    const auto state = cart.save();
    cart.reset();
    require(cart.prg(0x8000) == 275, "126 warm reset clears the outer registers and preserves MMC3 banking");
    cart.restore(state);
    cart.write(0x6000, 0);
    cart.write(0x6001, 3);
    cart.write(0x6003, 0);
    cart.write(0x6002, 0);
    require(cart.prg(0x8000) == 51 && cart.chr(0) == 1136,
            "126 locks the outer configuration and each selected CHR bit but leaves CHR bit 0 writable");

    ClassicMmc3Cart cnrom({.mapper = 126, .chr_size = 0x40000});
    cnrom.write(0x6003, 0x10);
    cnrom.write(0x6002, 0x80);
    require(cnrom.chr(0) == 0, "126 CNROM lock bit does not drive CHR A17");
    cnrom.write(0x6002, 3);
    cnrom.bank(0, 0x80);
    for (unsigned slot = 0; slot < 8; ++slot)
        require(cnrom.chr(slot * 0x400) == 24 + slot, "126 CNROM maps a contiguous 8 KiB bank regardless of MMC3 CHR registers");
    cnrom.write(0x6000, 0x88);
    require(cnrom.chr(0) == 152 && cnrom.chr(0x1c00) == 159, "126 can set CHR A17 for the entire CNROM bank");
    cnrom.write(0x6000, 0);
    cnrom.write(0x6003, 0);
    require(cnrom.chr(0) == 128 && cnrom.chr(0x800) == 0, "126 MMC3 mode still takes CHR A17 from the active bank");

    for (unsigned submapper : {1u, 2u}) {
        ClassicMmc3Cart dual({.mapper = 126, .submapper = submapper, .prg_size = 0x200000});
        require(dual.prg(0x8000) == (submapper == 1 ? 128u : 0u), "126 submapper selects the initial PRG chip");
        dual.write(0x6000, 0x30);
        dual.write(0x6001, 4);
        require(dual.prg(0x8000) == (submapper == 1 ? 0u : 128u), "126 submapper routes the documented chip-select line");
        dual.write(0xa001, 0xc0);
        dual.write(0x6000, 0);
        dual.write(0x6001, 0);
        require(dual.prg(0x8000) == (submapper == 1 ? 0u : 128u), "126 MMC3 write protection gates the outer registers");
    }
}

void t4a54a() {
    ClassicMmc3Cart cart({.mapper = 134, .prg_size = 0x100000, .chr_size = 0x100000, .prg_ram = 7});
    cart.bank(6, 0x17);
    cart.bank(2, 0x85);
    cart.write(0x6001, 0x72);
    cart.write(0x7000, 0x30);
    require(cart.prg(0x8000) == 119 && cart.chr(0x1000) == 901, "134 selects outer PRG and CHR banks");
    cart.write(0x6001, 0xf2);
    require(cart.prg(0x8000) == 116 && cart.prg(0xc000) == 118, "134 selects NROM-256");
    cart.write(0x6001, 0xfa);
    require(cart.prg(0x8000) == 118 && cart.prg(0xc000) == 118, "134 selects NROM-128");
    cart.write(0x6002, 0x0c);
    cart.write(0x6000, 0xb8);
    require(cart.chr(0) == 992, "134 selects a CNROM bank");
    cart.write(0x6000, 0);
    cart.write(0x6001, 0);
    cart.write(0x6002, 0x01);
    require(cart.prg(0x8000) == 118 && cart.chr(0) == 1000 && cart.prg(0x6001) == 0,
            "134 locks outer registers but not CHR bits 0–1 or WRAM");
    cart.reset();
    require(cart.prg(0x8000) == 23 && cart.chr(0x1000) == 133, "134 reset unlocks outer registers");
    require(cart.set_dip(7), "134 exposes solder-pad settings");
    cart.write(0x6000, 0x40);
    require(cart.read_cpu(0xffff, 0).value == 7 && cart.peek_cpu(0x8000).value == 7,
            "134 substitutes solder-pad settings for PRG reads");
}

void mmc3_chr_latch() {
    ClassicMmc3Cart cart({.mapper = 165, .prg_size = 0x40000, .chr_size = 0x20000, .format = RomFormat::INes});
    cart.bank(6, 7);
    require(cart.prg(0x8000) == 7 && cart.prg(0xe000) == 31, "165 uses MMC3 PRG banking");
    cart.bank(0, 0);
    cart.bank(1, 8);
    cart.bank(2, 12);
    cart.bank(4, 0);
    cart.write_chr(0, 0xa5);
    cart.write_chr(0x1000, 0xff);
    cart.write_chr(0xfe0, 0x57);
    require(nespole::nes::MapperBusTestAccess::peek_pattern(cart, 0xfe0) == 0x57, "165 peeks the current CHR bank");
    require(cart.read_chr(0) == 0xa5 && cart.chr(0x1000) == 12, "165 peeks and writes do not change the latch");
    require(cart.read_chr(0xfe0) == 0x57, "165 reads the byte from the old bank before switching");
    require(cart.chr(0) == 8 && cart.chr(0x1000) == 12, "165 switches the lower 4 KiB independently");
    cart.read_chr(0x1fe0);
    require(cart.read_chr(0x1000) == 0xa5, "165 maps the shared 4 KiB CHR RAM in the upper half");
    const auto state = cart.save();
    cart.read_chr(0x0fd0);
    cart.read_chr(0x1fd0);
    require(cart.read_chr(0) == 0xa5 && cart.chr(0x1000) == 12, "165 restores both FD selections");
    cart.restore(state);
    require(cart.chr(0) == 8 && cart.read_chr(0x1000) == 0xa5, "165 saves both latches and CHR RAM");
}

void pirate_mmc3_irq_and_registry() {
    using namespace nespole::nes;
    for (const auto mapper : {123u, 126u, 134u, 165u}) {
        ClassicMmc3Cart cart({.mapper = mapper});
        cart.write(0xa000, 0);
        require(cart.nametable(0x2400) == 0x400, "Pirate MMC3 boards preserve ordinary mirroring");
        cart.write(0xc000, 1);
        cart.write(0xc001, 0);
        cart.write(0xe001, 0);
        std::uint64_t cycle{};
        const auto rise = [&](unsigned low_cycles) {
            cart.ppu_bus({0, PpuBusPhase::Address, PpuFetch::None, cycle * 3, 0, 0});
            for (unsigned i = 0; i < low_cycles; ++i) cart.clock_m2(cycle++);
            cart.ppu_bus({0x1000, PpuBusPhase::Address, PpuFetch::None, cycle * 3, 0, 0});
        };
        rise(2);
        require(!cart.irq(), "Pirate MMC3 rejects a short A12 pulse");
        rise(3);
        require(!cart.irq(), "Pirate MMC3 first qualified A12 edge reloads the counter");
        rise(3);
        require(cart.irq(), "Pirate MMC3 second qualified A12 edge fires an IRQ");
        cart.write(0xe000, 0);
        require(!cart.irq(), "Pirate MMC3 acknowledges an IRQ");
    }
    for (const auto mapper : {106u, 123u, 126u, 134u, 165u}) {
        const auto image = make_rom({.mapper = mapper, .submapper = 3});
        Cartridge cart;
        std::string error;
        require(!cart.load(image.bytes, error) &&
                error == "Unsupported NES mapper " + std::to_string(mapper) + " submapper 3",
                "Pirate mapper registrations reject undefined NES 2.0 submappers");
    }
}

void super_big_7() {
    ClassicMmc3Cart cart({.mapper = 44, .prg_size = 0x100000, .chr_size = 0x100000, .format = RomFormat::INes});
    cart.bank(6, 0x1a);
    cart.bank(2, 0x85);
    require(cart.prg(0x8000) == 10 && cart.prg(0xe000) == 15 && cart.chr(0x1000) == 5,
            "Mapper 44 powers up in its first 128 KiB block");
    cart.write(0xa001, 0x85);
    cart.write(0x6000, 0x67);
    require(cart.prg(0x8000) == 90 && cart.prg(0xc000) == 94 && cart.chr(0x1000) == 645,
            "Mapper 44 switches both ROMs through A001 without disturbing the inner banks");
    for (const unsigned value : {0xc6, 0xc7}) {
        cart.write(0xbfff, value);
        cart.write(0x6000, 0x11);
        require(cart.prg(0x8000) == 122 && cart.prg(0xe000) == 127 && cart.chr(0x1000) == 901 &&
                cart.prg(0x6000) == 0x67, "Mapper 44 aliases 6 and 7 to 256 KiB and honors WRAM protection");
    }
    cart.write(0xa001, 0x06);
    require(!cart.peek_cpu(0x6000).mask && cart.prg(0xe000) == 127,
            "Mapper 44 block selection does not depend on the RAM enable bit");
    const auto state = cart.save();
    cart.reset();
    require(cart.prg(0xe000) == 15, "Mapper 44 warm reset returns to block 0");
    cart.restore(state);
    require(cart.prg(0xe000) == 127, "Mapper 44 restores the outer bank");
}

void ga23c() {
    ClassicMmc3Cart cart({.mapper = 45, .prg_size = 0x400000, .chr_size = 0x400000, .prg_ram = 7});
    cart.bank(6, 0x3b);
    cart.bank(2, 0xa5);
    cart.write(0xa001, 0);
    cart.write(0x6ffe, 4);
    cart.write(0x6000, 0x50);
    const auto partial = cart.save();
    cart.write(0x6001, 0xff);
    cart.restore(partial);
    cart.write(0x6000, 0x6e);
    cart.write(0x6000, 0xf0);
    require(cart.prg(0x8000) == 347 && cart.prg(0xe000) == 351 && cart.chr(0x1000) == 1573,
            "Mapper 45 resumes its four-write sequence with WRAM disabled and applies both outer masks");
    cart.write(0xa001, 0x80);
    cart.write(0x6000, 0x56);
    require(cart.prg(0x6000) == 0x56 && cart.chr(0x1000) == 1573, "Mapper 45 lock exposes writable WRAM");
    cart.write(0xa001, 0xc0);
    cart.write(0x6000, 0x78);
    require(cart.prg(0x6000) == 0x56, "Mapper 45 locked WRAM obeys write protection");
    require(cart.set_dip(2) && cart.read_cpu(0x5040).resolve(0xaa) == 0xab &&
            cart.peek_cpu(0x5020).resolve(0xab) == 0xaa, "Mapper 45 menu switch drives only D0");
    require(cart.set_dip(10) && !cart.peek_cpu(0x8000).mask && !cart.peek_cpu(0x5040).mask,
            "Mapper 45 alternate menu wiring disables PRG when CHR A20 is set");
    require(cart.set_dip(8) && cart.peek_cpu(0x8000).mask == 0xff, "Mapper 45 can leave PRG /CE connected normally");
    cart.write(0x6fff, 0xff);
    require(cart.prg(0x8000) == 0x3b && cart.chr(0x1000) == 0xa5, "Mapper 45 odd register clears all outer state");
    cart.write(0x6000, 0x40);
    cart.write(0x7000, 0x20);
    require(cart.chr(0x1000) == 0xe5 && cart.prg(0x8000) == 0x3b, "Mapper 45 restarts at register zero");
    cart.reset();
    require(cart.chr(0x1000) == 0xa5, "Mapper 45 warm reset clears the sequence");

    ClassicMmc3Cart ram({.mapper = 45, .chr_size = 0, .chr_ram = 7});
    ram.write_chr(0x1000, 0x8d);
    ram.bank(2, 0);
    ram.write(0x6000, 0x5b);
    require(ram.read_chr(0x1000) == 0x8d && ram.read_chr(0) == 0, "Mapper 45 leaves unbanked 8 KiB CHR RAM linear");
}

void jy_latch_boards() {
    using namespace nespole::nes;
    for (unsigned sub : {0u, 1u, 2u, 3u}) {
        ClassicMmc3Cart cart({.mapper = 396, .submapper = sub, .prg_size = 0x100000, .chr_size = 0, .chr_ram = 7});
        require(cart.prg(0x8000) == 0 && cart.prg(0xe000) == 15 && cart.nametable(0x2400) == 0,
                "396 powers up with the first UNROM block and horizontal mirroring");
        cart.write(0x8ffe, 5);
        require(cart.prg(0x8000) == (sub == 3 ? 80 : 10), "396 submapper 3 widens the outer latch decode");
        cart.write(0xbfff, 0x23);
        cart.write(0xc000, 6);
        require(cart.prg(0x8000) == 60 && cart.prg(0xc000) == 62 &&
                cart.nametable(0x2400) == (sub == 1 ? 0 : 0x400), "396 block banking and D5 wiring");
        cart.write(0xaffe, 0x43);
        require(cart.nametable(0x2400) == (sub <= 1 ? 0x400 : 0), "396 D6 wiring");
        require(MapperBusTestAccess::write_pattern(cart, 0x1000, 0xa5) && cart.read_chr(0x1000) == 0xa5,
                "396 pattern RAM is writable and unbanked");
        const auto state = cart.save();
        cart.reset();
        require(cart.prg(0x8000) == (sub == 3 ? 60 : 0), "396 reset depends on PCB variant");
        cart.restore(state);
        require(cart.prg(0xe000) == 63 && cart.read_chr(0x1000) == 0xa5, "396 restores the latches");
    }
    require(!find_mapper({396, 4}), "396 ignores unassigned submappers");
}

void jy_vrc4_board() {
    using namespace nespole::nes;
    ClassicMmc3Cart cart({.mapper = 398, .prg_size = 0x40000, .chr_size = 0xa0000});
    require(cart.prg(0x8000) == 24 && cart.chr(0) == 576 && cart.chr(0x400) == 585 &&
            cart.nametable(0x2400) == 0x400, "398 powers up on the GNROM chip with outer latch C0");
    cart.write(0x8000, 0x1b);
    cart.write(0xb000, 0x0b);
    cart.write(0xb001, 0x11);
    cart.write(0xb002, 5);
    cart.write(0x9000, 1);
    require(cart.prg(0x8000) == 11 && cart.prg(0xc000) == 14 && cart.chr(0) == 283 &&
            cart.chr(0x400) == 5 && cart.nametable(0x2400) == 0, "398 VRC4 mode banks and mirroring");
    cart.write(0x90c0, 1);
    cart.ppu_bus({0, PpuBusPhase::Address, PpuFetch::BackgroundPattern, 0, 0, 0});
    require(cart.prg(0x8000) == 24 && cart.chr(0) == 600, "398 GNROM mode expands the VRC4 CHR output");
    cart.ppu_bus({0x400, PpuBusPhase::Address, PpuFetch::BackgroundPattern, 0, 0, 0});
    require(cart.prg(0x8000) == 28 && cart.prg(0xe000) == 31 && cart.chr(0x400) == 617,
            "398 PPU CHR slot controls the GNROM PRG bit");
    const auto state = cart.save();
    cart.reset();
    require(cart.prg(0x8000) == 24 && cart.chr(0) == 576, "398 reset restores the GNROM boot mapping");
    cart.restore(state);
    require(cart.prg(0x8000) == 28 && cart.chr(0x400) == 617, "398 restores the active PPU slot");
}

void jy_mmc1_board() {
    Mmc1Board cart({.mapper = 404, .prg_size = 0x100000, .chr_size = 0x100000});
    const auto prg = [&](auto a) { return cart.peek_cpu(a).value; };
    require(prg(0x8000) == 0 && prg(0xc000) == 30, "404 starts in a 256 KiB window");
    cart.serial(0x8000, 0x1e);
    cart.serial(0xe000, 9);
    cart.serial(0xa000, 0x1e);
    cart.serial(0xc000, 7);
    cart.write(0x7fff, 0x0b);
    require(prg(0x8000) == 50 && prg(0xc000) == 62 && cart.read_chr(0) == 248 &&
            cart.read_chr(0x1000) == 156 && cart.nametable(0x2400) == 0x400,
            "404 256 KiB mode keeps MMC1 PRG A17, while CHR A17 follows the outer latch");
    cart.serial(0xe000, 0x11);
    require(prg(0x8000) == 34 && prg(0xc000) == 46, "404 MMC1A can pin PRG A17 to the PRG register");
    cart.serial(0xe000, 9);
    cart.write(0x6000, 0xc2);
    cart.write(0x6000, 7);
    require(prg(0x8000) == 34 && prg(0xc000) == 46 && cart.read_chr(0) == 120,
            "404 128 KiB mode forces PRG A17 and locks outer writes");
    cart.reset();
    require(prg(0x8000) == 0 && prg(0xc000) == 30 && cart.read_chr(0) == 0, "404 resets the latch and MMC1");
    cart.write(0x6000, 4);
    require(prg(0x8000) == 64, "404 reset clears the lock");
}

void jy_ga23c_board() {
    using namespace nespole::nes;
    ClassicMmc3Cart cart({.mapper = 410, .prg_size = 0x400000, .chr_size = 0x200000});
    cart.bank(6, 0x25);
    cart.bank(2, 0x85);
    require(cart.chr(0x1000) == 0x85 && !MapperBusTestAccess::write_pattern(cart, 0x1000, 0x51),
            "410 powers up with banked, read-only CHR ROM");
    cart.write(0x6ffe, 0x20);
    cart.write(0x6000, 0x10);
    cart.write(0x6000, 0x6e);
    cart.write(0x6000, 0x70);
    require(cart.prg(0x8000) == 0x115 && cart.prg(0xe000) == 0x11f &&
            MapperBusTestAccess::write_pattern(cart, 0x1000, 0x51), "410 third write selects flat writable CHR RAM");
    cart.bank(2, 0x88);
    cart.write(0x6000, 0x80);
    require(cart.read_chr(0x1000) == 0x51 && cart.read_chr(0x1400) == 0 && cart.prg(0x8000) == 0x115,
            "410 RAM ignores MMC3 CHR banks and the fourth register locks the sequence");
    cart.write(0xa000, 1);
    require(cart.nametable(0x2400) == 0, "410 delegates mirroring to MMC3");
    cart.write(0x6fff, 0);
    require(cart.chr(0x1000) == 0x88 && cart.prg(0x8000) == 0x25, "410 odd alias resets the outer banks");
    for (unsigned value : {0x30, 0, 0x2e, 0}) cart.write(0x6000, value);
    require(cart.chr(0x1000) == 0x238, "410 applies the GA23C CHR-OR and CHR-AND wiring in ROM mode");
    cart.reset();
    require(cart.chr(0x1000) == 0x88, "410 reset restores the ordinary ROM mode");
}

void pirate_mmc3_outer_irq(nespole::nes::Cartridge& cart, std::uint16_t reload = 0xc001,
                           std::uint16_t enable = 0xe001) {
    using namespace nespole::nes;
    cart.ppu_bus({0x1000, PpuBusPhase::Address, PpuFetch::None, 0, 0, 0});
    const auto edge = [&](unsigned clocks) {
        cart.ppu_bus({0, PpuBusPhase::Address, PpuFetch::None, 0, 0, 0});
        for (unsigned cycle = 0; cycle < clocks; ++cycle) cart.clock_m2(cycle);
        cart.ppu_bus({0x1000, PpuBusPhase::Address, PpuFetch::None, 0, 0, 0});
    };
    cart.write_cpu(0xc000, 1, 0);
    cart.write_cpu(reload, 0, 1);
    cart.write_cpu(enable, 0, 2);
    edge(2);
    edge(3);
    require(!cart.irq(), "Pirate MMC3 IRQ filters short A12 pulses");
    edge(3);
    require(cart.irq(), "Pirate MMC3 IRQ asserts after reload and countdown");
    cart.write_cpu(0xe000, 0, 3);
    require(!cart.irq(), "Pirate MMC3 acknowledges IRQ through E000");
}

void yy840708c_383() {
    ClassicMmc3Cart cart({.mapper = 383, .prg_size = 0x80000, .chr_size = 0x80000});
    cart.bank(6, 0x0a);
    require(cart.prg(0x8000) == 2 && cart.prg(0xc000) == 2, "383 peeks do not clock PAL PRG A16");
    require(cart.read_cpu(0x8000).value == 10 && cart.prg(0xc000) == 14,
            "383 a real read latches A16 before the ROM read and remaps the fixed banks");
    cart.bank(0x46, 2);
    require(cart.read_cpu(0x8000).value == 14 && cart.read_cpu(0xa000).value == 0,
            "383 samples the actual MMC3 output in inverted PRG mode");
    cart.write(0xa100, 1);
    require(cart.prg(0xa000) == 4 && cart.nametable(0x2400) == 0,
            "383 A13 selects the 32 KiB bank and the same write programs MMC3 mirroring");

    cart.write(0x8110, 6);
    cart.bank(6, 0x0a);
    cart.bank(2, 0x8a);
    require(cart.prg(0x8000) == 0x1a && cart.chr(0x1000) == 0x8a,
            "383 shares the outer bank between 128 KiB PRG and CHR windows");
    cart.write(0x8130, 6);
    require(cart.prg(0x8000) == 0x3e && cart.prg(0xa000) == 0x3f &&
            cart.prg(0xc000) == 0x3a && cart.prg(0xe000) == 0x30 && cart.prg(0x6000) == 0x3b,
            "383 mode 3 flips CPU A14 on ROM reads and exposes menu ROM at $6000");
    cart.write(0x6000, 0x55);
    require(cart.prg(0x6000) == 0x3b, "383 $6000 ROM is read-only");
    pirate_mmc3_outer_irq(cart);
    const auto menu = cart.save();
    cart.reset();
    require(cart.prg(0x8000) == 0 && cart.prg(0xe000) == 3, "383 resets the PAL and MMC3");
    cart.restore(menu);
    require(cart.prg(0x6000) == 0x3b, "383 state restores the PAL bank");
}

void a88s1_411() {
    ClassicMmc3Cart cart({.mapper = 411, .prg_size = 0x80000, .chr_size = 0x80000});
    cart.bank(6, 0x12);
    cart.bank(2, 0xe5);
    require(cart.prg(0x8000) == 0x12 && cart.prg(0xe000) == 0x1f && cart.chr(0x1000) == 0xe5,
            "411 powers on in the 256 KiB MMC3 menu");
    cart.write(0x5ff0, 0x10);
    cart.write(0x5001, 0x4c);
    require(cart.prg(0x8000) == 0x32 && cart.chr(0x1000) == 0x1e5,
            "411 $5xxx register mirrors supply independent PRG and CHR outer bits");
    cart.write(0x4ff1, 0);
    cart.write(0x5ff0, 0x4d);
    require(cart.prg(0x8000) == 0x3e && cart.prg(0xc000) == 0x3e && cart.prg(0xe000) == 0x3f,
            "411 NROM-128 duplicates the selected 16 KiB bank");
    cart.write(0x5ff0, 0x4f);
    require(cart.prg(0x8000) == 0x3c && cart.prg(0xc000) == 0x3e,
            "411 NROM-256 uses CPU A14 and swapped A15/A16 register bits");
    cart.write(0xa001, 0x80);
    cart.write(0x6000, 0x55);
    require(!cart.peek_cpu(0x6000).mask, "411 $6000 remains open bus");
    cart.write(0xa000, 1);
    require(cart.nametable(0x2400) == 0 && cart.nametable(0x2800) == 0x400,
            "411 keeps MMC3 nametable mirroring in NROM mode");
    const auto nrom = cart.save();
    cart.reset();
    require(cart.prg(0xe000) == 0x1f && cart.chr(0x1000) == 0xe5,
            "411 warm reset restores menu outer banks and retains MMC3 state");
    cart.restore(nrom);
    require(cart.prg(0x8000) == 0x3c, "411 state restores the outer registers");
    cart.power();
    require(cart.prg(0x8000) == 0 && cart.prg(0xe000) == 0x1f, "411 power restores the MMC3 menu");
}

void jy215_556() {
    ClassicMmc3Cart cart({.mapper = 556, .prg_size = 0x400000, .chr_size = 0x400000, .prg_ram = 5});
    cart.bank(6, 0x0d);
    cart.bank(2, 0xa5);
    require(cart.prg(0x8000) == 0x0d && cart.prg(0xe000) == 0x3f && cart.chr(0x1000) == 0xa5,
            "556 powers on in the 512 KiB PRG and 256 KiB CHR MMC3 menu");
    cart.write(0x6000, 0x31);
    cart.write(0xa001, 0x40);
    cart.write(0x6000, 0x32);
    require(cart.prg(0x6000) == 0x31, "556 AX5202P protects writes but does not disable RAM reads");
    pirate_mmc3_outer_irq(cart);

    cart.write(0x5000, 0x23);
    cart.write(0x5fff, 0x88);
    const auto partial = cart.save();
    cart.write(0x5000, 0xde);
    cart.write(0x5000, 0xb8);
    cart.write(0x8000, 7);
    cart.write(0xb000, 0x0a);
    cart.write(0xb004, 5);
    cart.write(0x9000, 3);
    require(cart.prg(0x8000) == 0x18f && cart.chr(0) == 0xd5a && cart.nametable(0x2000) == 0x400,
            "556 selects VRC4e banking and single-screen mirroring with shared PRG/CHR outer bits");
    require(!cart.peek_cpu(0x6000).mask, "556 VRC4 initially disables 2 KiB RAM");
    cart.write(0x9008, 1);
    require(cart.prg(0x6000) == 0x31 && !cart.peek_cpu(0x7000).mask,
            "556 VRC4 enables RAM only in its decoded window");

    cart.write(0xf000, 0xf); cart.clock_m2(100);
    cart.write(0xf004, 0xf); cart.clock_m2(101);
    cart.write(0xf008, 6); cart.clock_m2(102);
    require(!cart.irq(), "556 VRC4 IRQ arms on the control write");
    cart.clock_m2(103);
    require(cart.irq(), "556 dispatches CPU-cycle IRQs in VRC4 mode");
    cart.write(0xf00c, 0); cart.clock_m2(104);
    require(!cart.irq(), "556 VRC4 IRQ acknowledges through A2/A3");

    const auto locked = cart.save();
    for (unsigned i = 0; i < 4; ++i) cart.write(0x5000, 0);
    require(cart.chr(0) == 0xd5a, "556 fourth write locks the outer register sequence");
    cart.reset();
    require(cart.prg(0x8000) == 0x0d && cart.chr(0x1000) == 0xa5,
            "556 reset unlocks the outer registers and returns to the retained MMC3 state");
    cart.restore(locked);
    require(cart.prg(0x8000) == 0x18f && cart.chr(0) == 0xd5a && cart.prg(0x6000) == 0x31,
            "556 state restores both ASICs and the active outer bank");
    cart.restore(partial);
    cart.write(0x5000, 0x0a);
    cart.write(0x5000, 0x38);
    require(cart.prg(0x8000) == 0x8d && cart.chr(0x1000) == 0x425,
            "556 restores a partial sequence and recombines MMC3 banks with the restored outer bits");
}

void coolx_lite_479() {
    ClassicMmc3Cart cart({.mapper = 479, .prg_size = 0x100000, .chr_size = 0, .prg_ram = 9, .chr_ram = 8});
    cart.bank(6, 0x17);
    require(cart.prg(0x8000) == 7 && cart.prg(0xe000) == 7, "479 powers on with a 64 KiB PRG mask");
    cart.write(0x4fef, 0xff);
    cart.write(0x4ff6, 0xff);
    require(cart.prg(0x8000) == 7, "479 only decodes the six outer register addresses");
    cart.write(0x4ff1, 4);
    cart.write(0x4ff2, 1);
    cart.write(0x4ff5, 0x1f);
    require(cart.prg(0x8000) == 0x5f && cart.prg(0xe000) == 0x7f, "479 combines MMC3 PRG with both outer registers");
    cart.bank(2, 9);
    cart.write_chr(0x1000, 0x45);
    cart.write(0x4ff4, 1);
    cart.write_chr(0x1000, 0x89);
    cart.write(0x4ff4, 0);
    require(cart.read_chr(0x1000) == 0x45, "479 masks the inner CHR bank");
    cart.write(0x4ff4, 0x41);
    cart.write(0xa000, 1);
    require(cart.read_chr(0x1000) == 0x89 && cart.nametable(0x2000) == 0x400,
            "479 expands the CHR mask and selects one-screen mirroring");
    cart.write(0xa000, 3);
    require(cart.nametable(0x2000) == 0 && cart.nametable(0x2800) == 0x400,
            "479 can select normal MMC3 mirroring with single-screen enabled");
    pirate_mmc3_outer_irq(cart);

    cart.write(0x6000, 0x19);
    cart.write(0x4ff3, 0x49);
    cart.write(0x6000, 0x28);
    cart.write_chr(0x1000, 0x99);
    require(cart.read_chr(0x1000) == 0x89 && cart.prg(0xc000) == 0x7e,
            "479 selects UNROM and protects CHR RAM");
    cart.write(0xe001, 2);
    require(cart.prg(0x8000) == 0x4c && cart.prg(0xc000) == 0x7e, "479 latches PRG in UNROM mode");
    cart.write(0x4ff3, 0x06);
    const auto locked = cart.save();
    cart.write(0x4ff2, 0);
    cart.write(0x4ff3, 0);
    cart.write(0x8000, 0x15);
    require(cart.prg(0x8000) == 0x5c && cart.prg(0xe000) == 0x5f && cart.nametable(0x2000) == 0x400 &&
            cart.prg(0x6000) == 0x19, "479 locks the outer registers and uses AxROM PRG and mirroring");
    cart.write(0x8000, 0);
    require(cart.nametable(0x2c00) == 0, "479 AxROM can select the lower nametable");
    cart.reset();
    require(cart.prg(0x8000) == 0, "479 warm reset returns to the menu");
    cart.restore(locked);
    cart.write(0x4ff3, 0x40);
    require(cart.prg(0x6000) == 0x19, "479 restores the outer lock");
    cart.reset();
    cart.write(0x4ff3, 0x40);
    require(cart.prg(0x6000) == 0x28, "479 WRAM bank contents survive switching and reset");
    for (unsigned bank = 2; bank < 4; ++bank) {
        cart.write(0x4ff3, bank << 6);
        cart.write(0x6000, bank);
    }
    for (unsigned bank = 2; bank < 4; ++bank) {
        cart.write(0x4ff3, bank << 6);
        require(cart.prg(0x6000) == bank, "479 selects each upper WRAM bank independently");
    }
    cart.write(0x4ff4, 0x80);
    cart.bank(6, 5);
    require(cart.prg(0x8000) == 4 && cart.prg(0xe000) == 7, "479 can map 32 KiB PRG while keeping MMC3 writes");
    for (unsigned submapper = 1; submapper <= 3; ++submapper) {
        ClassicMmc3Cart extract({.mapper = 479, .submapper = submapper, .prg_size = 0x80000, .chr_size = 0x40000});
        extract.bank(6, 0x27);
        extract.bank(2, 0x85);
        require(extract.prg(0x8000) == (submapper & 2 ? 0x1c : 0x27) && extract.chr(0x1000) == 0x85,
                "479 extracts start with full inner bank widths and optionally force 32 KiB PRG");
        extract.write(0xa000, 1);
        require(extract.nametable(0x2000) == (submapper & 1 ? 0x400 : 0),
                "479 extract submapper bit 0 enables single-screen mirroring");
    }
    require(!nespole::nes::find_mapper({479, 4}), "479 rejects undefined extract submappers");
}

void brillante_516() {
    ClassicMmc3Cart cart({.mapper = 516, .prg_size = 0x80000, .chr_size = 0x80000});
    cart.bank(6, 0x1b);
    cart.bank(2, 0x85);
    require(cart.prg(0x8000) == 0x0b && cart.chr(0x1000) == 5, "516 masks both MMC3 banks to 128 KiB");
    for (unsigned prg = 0; prg < 4; ++prg) {
        for (unsigned chr = 0; chr < 4; ++chr) {
            cart.write(0xfff0 | (chr << 2) | prg, 0xff);
            require(cart.prg(0x8000) == (prg << 4) + 0x0b && cart.prg(0xe000) == (prg << 4) + 0x0f &&
                    cart.chr(0x1000) == (chr << 7) + 5, "516 selects independent PRG and CHR banks from address lines");
        }
    }
    cart.write(0xa012, 0);
    require(cart.nametable(0x2800) == 0x400, "516 outer writes do not reach MMC3");
    cart.write(0xa020, 0);
    require(cart.nametable(0x2400) == 0x400, "516 A4-low writes retain MMC3 mirroring");
    pirate_mmc3_outer_irq(cart);
    const auto selected = cart.save();
    cart.write(0x801f, 0);
    cart.reset();
    require(cart.prg(0xe000) == 0x3f, "516 preserves its latch on warm reset");
    cart.restore(selected);
    require(cart.prg(0xe000) == 0x2f, "516 saves the outer bank");
}

void st80_545() {
    ClassicMmc3Cart cart({.mapper = 545, .prg_size = 0xa0000, .chr_size = 0x80000, .prg_ram = 7});
    require(cart.chr(0x1000) == 0x40 && cart.prg(0xe000) == 0x0f, "545 powers on in menu mode");
    cart.bank(6, 0x25);
    cart.bank(7, 0x16);
    cart.bank(2, 0x81);
    for (unsigned bank = 0; bank < 4; ++bank) {
        cart.write(0xffe0, 0xf4 | bank);
        require(cart.prg(0x8000) == (bank << 4) + 5 && cart.prg(0xa000) == (bank << 4) + 6 &&
                cart.chr(0x1000) == (bank << 7) + 1, "545 selects each 128 KiB PRG and CHR pair");
    }
    cart.write(0xf120, 0x0f);
    require(cart.prg(0x8000) == 0x45 && cart.prg(0xa000) == 0x36 && cart.prg(0xe000) == 0x3f &&
            cart.chr(0x1000) == 0x181, "545 selects the second ROM chip only when MMC3 PRG A17 is low");
    const auto selected = cart.save();
    cart.write(0xe120, 0);
    cart.write(0xf100, 0);
    cart.write(0xf020, 0);
    require(cart.prg(0x8000) == 0x45, "545 only decodes the F120 mask");
    cart.write(0xa001, 0x80);
    cart.write(0x6000, 0x55);
    cart.write(0xa001, 0xc0);
    cart.write(0xf120, 0x0b);
    cart.write(0x6000, 0xaa);
    require(cart.prg(0x6000) == 0x55 && cart.chr(0x1000) == 0x1c1, "545 retains MMC3 WRAM protection and forces CHR A16");
    cart.write(0xa000, 0);
    require(cart.nametable(0x2400) == 0x400, "545 retains MMC3 mirroring");
    pirate_mmc3_outer_irq(cart);
    cart.write(0xf120, 0);
    cart.restore(selected);
    require(cart.prg(0x8000) == 0x45 && cart.chr(0x1000) == 0x181, "545 restores the chip and mode selection");
    cart.reset();
    require(cart.prg(0xe000) == 0x0f && cart.chr(0x1000) == 0x41, "545 reset restores the menu selection");
}

void jy119_267() {
    ClassicMmc3Cart cart({.mapper = 267, .prg_size = 0x200000, .chr_size = 0x100000});
    cart.bank(6, 0x25);
    cart.bank(2, 0xa5);
    require(cart.prg(0x8000) == 0x05 && cart.prg(0xe000) == 0x1f && cart.chr(0x1000) == 0x25,
            "267 powers on in the first 256 KiB PRG and 128 KiB CHR window");
    cart.write(0x6000, 0x26);
    require(cart.prg(0x8000) == 0xe5 && cart.prg(0xe000) == 0xff && cart.chr(0x1000) == 0x3a5 &&
            !cart.peek_cpu(0x6000).mask, "267 selects outer banks from bits 1, 2 and 5 without WRAM");
    const auto saved = cart.save();
    cart.write(0x7fff, 0xc2);
    require(cart.prg(0xe000) == 0x3f && cart.chr(0x1000) == 0xa5, "267 decodes $6000-$7FFF and ignores bits 6-7");
    pirate_mmc3_outer_irq(cart);
    cart.restore(saved);
    require(cart.prg(0x8000) == 0xe5 && cart.chr(0x1000) == 0x3a5, "267 restores the outer bank");
    cart.reset();
    require(cart.prg(0xe000) == 0x1f && cart.chr(0x1000) == 0, "267 reset returns to the menu");
}

void jy111_377() {
    ClassicMmc3Cart cart({.mapper = 377, .prg_size = 0x100000, .chr_size = 0x100000});
    cart.bank(6, 0x39);
    cart.bank(2, 0xa5);
    require(cart.prg(0x8000) == 9 && cart.prg(0xe000) == 15 && cart.chr(0x1000) == 0x25,
            "377 starts in the first 128 KiB PRG and CHR window");
    cart.write(0x7fff, 0xa6);
    const auto locked = cart.save();
    cart.write(0x6000, 0x02);
    require(cart.prg(0x8000) == 0x79 && cart.prg(0xe000) == 0x7f && cart.chr(0x1000) == 0x3a5 &&
            !cart.peek_cpu(0x6000).mask, "377 selects paired windows and bit 7 locks the latch");
    cart.reset();
    require(cart.prg(0xe000) == 15, "377 reset releases the latch and returns to the menu");
    cart.write(0x6000, 0x02);
    require(cart.prg(0xe000) == 0x1f, "377 accepts a new outer bank after reset");
    cart.restore(locked);
    cart.write(0x6000, 0);
    require(cart.prg(0xe000) == 0x7f && cart.chr(0x1000) == 0x3a5, "377 restores the selected window and lock");
}

void yy841101c_361() {
    ClassicMmc3Cart cart({.mapper = 361, .prg_size = 0x200000, .chr_size = 0x200000});
    cart.bank(6, 0x2b);
    cart.bank(2, 0xa5);
    cart.write(0x6fff, 0xf0);
    require(cart.prg(0x8000) == 0x0b && cart.prg(0xe000) == 0x0f && cart.chr(0x1000) == 0x25,
            "361 limits MMC3 to 128 KiB and ignores $6000-$6FFF");
    cart.write(0x7000, 0x5f);
    require(cart.prg(0x8000) == 0x5b && cart.prg(0xe000) == 0x5f && cart.chr(0x1000) == 0x2a5 &&
            !cart.peek_cpu(0x7000).mask, "361 selects matching 128 KiB PRG and CHR banks without WRAM");
    cart.write(0xa001, 0x40);
    cart.write(0x7fff, 0xa0);
    require(cart.prg(0x8000) == 0xab && cart.chr(0x1000) == 0x525, "361 accepts the outer bank regardless of A001");
    const auto saved = cart.save();
    pirate_mmc3_outer_irq(cart);
    cart.reset();
    require(cart.prg(0xe000) == 0x0f && cart.chr(0x1000) == 0, "361 reset returns to the menu");
    cart.restore(saved);
    require(cart.prg(0x8000) == 0xab && cart.chr(0x1000) == 0x525, "361 restores the outer bank");
}

void jy830832c_364() {
    ClassicMmc3Cart cart({.mapper = 364, .prg_size = 0x80000, .chr_size = 0x80000});
    cart.bank(6, 0x3b);
    cart.bank(2, 0xa5);
    require(cart.prg(0x8000) == 0x1b && cart.prg(0xe000) == 0x1f && cart.chr(0x1000) == 0xa5,
            "364 powers on with 256 KiB PRG and CHR windows");
    cart.write(0x6000, 0x2f);
    require(cart.prg(0x8000) == 0x0b && cart.prg(0xe000) == 0x0f && cart.chr(0x1000) == 0x25 &&
            !cart.peek_cpu(0x6000).mask, "364 forces PRG and CHR A17 low without WRAM");
    cart.write(0xa001, 0);
    cart.write(0x7fff, 0x50);
    require(cart.prg(0x8000) == 0x3b && cart.prg(0xe000) == 0x3f && cart.chr(0x1000) == 0x1a5,
            "364 selects PRG and CHR A18 regardless of A001");
    const auto saved = cart.save();
    pirate_mmc3_outer_irq(cart);
    cart.reset();
    require(cart.prg(0xe000) == 0x1f && cart.chr(0x1000) == 0, "364 reset returns to the menu");
    cart.restore(saved);
    require(cart.prg(0x8000) == 0x3b && cart.chr(0x1000) == 0x1a5, "364 restores the outer bank");
}

void yy841155c_376() {
    ClassicMmc3Cart cart({.mapper = 376, .prg_size = 0x80000, .chr_size = 0x80000});
    cart.bank(6, 0x2b);
    cart.bank(2, 0xa5);
    cart.write(0x6000, 0xff);
    require(cart.prg(0x8000) == 0x0b && cart.prg(0xe000) == 0x0f && cart.chr(0x1000) == 0x25 &&
            !cart.peek_cpu(0x6000).mask, "376 powers on in MMC3 mode and ignores $6000-$6FFF");
    cart.write(0x7001, 1);
    cart.write(0x7000, 0x47);
    require(cart.prg(0x8000) == 0x3b && cart.prg(0xe000) == 0x3f && cart.chr(0x1000) == 0x1a5,
            "376 MMC3 mode takes A17-A18 from the outer registers and ignores the NROM bank");
    cart.write(0x7000, 0x85);
    require(cart.prg(0x8000) == 0x2a && cart.prg(0xa000) == 0x2b && cart.prg(0xc000) == 0x2a &&
            cart.chr(0x1000) == 0x125, "376 NROM-128 mirrors the selected 16 KiB bank");
    cart.write(0x7ffe, 0xa5);
    require(cart.prg(0x8000) == 0x28 && cart.prg(0xe000) == 0x2b, "376 NROM-256 maps the selected 32 KiB bank");
    cart.write(0xa000, 1);
    require(cart.nametable(0x2400) == 0, "376 keeps MMC3 mirroring in NROM mode");
    const auto saved = cart.save();
    pirate_mmc3_outer_irq(cart);
    cart.reset();
    require(cart.prg(0xe000) == 0x0f && cart.chr(0x1000) == 0, "376 reset returns to the menu");
    cart.restore(saved);
    require(cart.prg(0x8000) == 0x28 && cart.prg(0xe000) == 0x2b, "376 restores NROM mode");
}

void techline_xb_351() {
    ClassicMmc3Cart cart({.mapper = 351, .prg_size = 0x80000, .chr_size = 0x80000, .prg_ram = 7, .chr_ram = 7});
    pirate_mmc3_outer_irq(cart);
    cart.bank(6, 0x2b);
    cart.bank(2, 0xa5);
    require(cart.prg(0x8000) == 0x0b && cart.prg(0xe000) == 0x1f && cart.chr(0x1000) == 0xa5,
            "351 powers on in MMC3 mode with 256 KiB windows");
    cart.write(0x5001, 0x40);
    cart.write(0x5000, 0x80);
    require(cart.prg(0x8000) == 0x2b && cart.prg(0xe000) == 0x3f && cart.chr(0x1000) == 0x1a5,
            "351 adds the PRG and CHR base registers");
    cart.write(0x5002, 0x24);
    require(cart.prg(0x8000) == 0x2b && cart.prg(0xe000) == 0x2f && cart.chr(0x1000) == 0x125,
            "351 narrows the inner windows to 128 KiB");
    cart.write(0x5002, 0);
    cart.write(0x4025, 8);
    require(cart.nametable(0x2400) == 0, "351 $4025 selects horizontal mirroring");

    std::uint64_t cycle = 1000;
    const auto mmc1 = [&](std::uint16_t address, unsigned value) {
        for (unsigned bit = 0; bit < 5; ++bit, cycle += 2) cart.write_cpu(address, (value >> bit) & 1, cycle);
    };
    cart.write(0x5000, 0x02);
    require(cart.prg(0x8000) == 0x20 && cart.prg(0xe000) == 0x3f, "351 MMC1 mode fixes the last inner 16 KiB bank");
    mmc1(0xe000, 3);
    mmc1(0xa000, 5);
    mmc1(0x8000, 0x0f);
    require(cart.prg(0x8000) == 0x26 && cart.prg(0xa000) == 0x27 && cart.chr(0) == 16 && cart.chr(0x1000) == 20 &&
            cart.nametable(0x2400) == 0, "351 MMC1 mode banks PRG and CHR inside the outer windows");

    cart.write(0x5000, 0x03);
    cart.write(0x8000, 5);
    cart.write(0xb000, 6);
    cart.write(0xb004, 1);
    require(cart.prg(0x8000) == 0x25 && cart.prg(0xe000) == 0x3f && cart.chr(0) == 0x16,
            "351 VRC4 mode uses A2/A3 as VRC A0/A1");
    cart.write(0xb808, 2);
    cart.write(0x9000, 0);
    require(cart.chr(0) == 0x26 && cart.nametable(0x2400) == 0x400, "351 VRC4 mode swaps A2/A3 when A11 is set");
    const auto vrc4 = cart.save();

    cart.write(0x5000, 0x0c);
    cart.write(0x5002, 0x40);
    require(cart.chr(0) == 24 && cart.chr(0x1c00) == 31, "351 CNROM mode maps one 8 KiB CHR bank");
    cart.write(0x5001, 0x46);
    cart.write(0x5002, 0x14);
    require(cart.prg(0x8000) == 0x22 && cart.prg(0xa000) == 0x23 && cart.prg(0xc000) == 0x22,
            "351 NROM-128 mirrors one 16 KiB bank");
    cart.write(0x5002, 0x18);
    require(cart.prg(0x8000) == 0x23 && cart.prg(0xe000) == 0x23, "351 NROM-64 repeats one 8 KiB bank");
    cart.write(0x5001, 0x80);
    cart.write(0x5002, 0x11);
    cart.write_chr(0x1000, 0x42);
    require(cart.prg(0x8000) == 0 && cart.prg(0xa000) == 8 && cart.prg(0xe000) == 24 &&
            cart.read_chr(0x1000) == 0x42, "351 CHR-RAM mode appends CHR-ROM to the PRG space");
    cart.write(0x5002, 0x10);
    require(cart.prg(0xe000) == 3 && cart.read_chr(0x1000) != 0x42, "351 CHR-ROM mode wraps PRG at the PRG-ROM size");

    cart.reset();
    require(cart.prg(0xe000) == 0x1f && cart.chr(0x1000) == 0, "351 reset returns to MMC3 mode");
    cart.restore(vrc4);
    require(cart.prg(0x8000) == 0x25 && cart.chr(0) == 0x26, "351 restores the VRC4 core");
}

void kasheng291() {
    ClassicMmc3Cart cart({.mapper = 291, .prg_size = 0x40000, .chr_size = 0x80000});
    cart.bank(6, 0x15);
    cart.bank(7, 0x1a);
    cart.bank(2, 0xa5);
    require(cart.prg(0x8000) == 0x05 && cart.prg(0xa000) == 0x0a && cart.prg(0xc000) == 0x0e &&
            cart.prg(0xe000) == 0x0f && cart.chr(0x1000) == 0xa5 && !cart.peek_cpu(0x6000).mask,
            "291 powers on in the first 128 KiB PRG and 256 KiB CHR outer bank without WRAM");
    cart.write(0xa001, 0x00);
    cart.write(0x6000, 0x40);
    require(cart.prg(0x8000) == 0x15 && cart.prg(0xa000) == 0x1a && cart.prg(0xc000) == 0x1e &&
            cart.prg(0xe000) == 0x1f && cart.chr(0x1000) == 0x1a5,
            "291 switches to the second outer bank even when MMC3 WRAM is disabled");
    cart.write(0xa001, 0x40);
    cart.write(0x7fff, 0x26);
    require(cart.prg(0x8000) == 0x0c && cart.prg(0xa000) == 0x0d && cart.prg(0xc000) == 0x0e &&
            cart.prg(0xe000) == 0x0f && cart.chr(0x1000) == 0xa5,
            "291 decodes $6000-$7FFF and maps 32 KiB PRG bank 3 in the first outer bank");
    cart.write(0x6000, 0x62);
    require(cart.prg(0x8000) == 0x14 && cart.prg(0xa000) == 0x15 && cart.prg(0xc000) == 0x16 &&
            cart.prg(0xe000) == 0x17 && cart.chr(0x1000) == 0x1a5,
            "291 combines outer bit 6 with 32 KiB PRG bits 1-2");
    const auto saved = cart.save();
    pirate_mmc3_outer_irq(cart);
    cart.reset();
    require(cart.prg(0xe000) == 0x0f && cart.chr(0x1000) == 0, "291 reset clears the outer register and MMC3 state");
    cart.restore(saved);
    require(cart.prg(0x8000) == 0x14 && cart.chr(0x1000) == 0x1a5, "291 state restores the outer bank register");
}

void kasheng420() {
    ClassicMmc3Cart cart({.mapper = 420, .prg_size = 0x80000, .chr_size = 0x80000});
    cart.bank(6, 0x25);
    cart.bank(7, 0x1a);
    cart.bank(2, 0xa5);
    require(cart.prg(0x8000) == 0x25 && cart.prg(0xa000) == 0x1a && cart.prg(0xe000) == 0x3f &&
            cart.chr(0x1000) == 0xa5 && !cart.peek_cpu(0x6000).mask,
            "420 powers on in 512 KiB PRG / 256 KiB CHR MMC3 mode without WRAM");
    cart.write(0xa001, 0x00);
    cart.write(0x6003, 0x24);
    require(cart.prg(0x8000) == 0x25 && cart.prg(0xa000) == 0x3a && cart.prg(0xe000) == 0x3f,
            "420 reg[3] bit 5 selects 256 KiB PRG mask and bit 2 selects PRG A18 regardless of A001");
    cart.write(0x6000, 0x20);
    require(cart.prg(0x8000) == 0x25 && cart.prg(0xa000) == 0x2a && cart.prg(0xe000) == 0x2f,
            "420 reg[0] bit 5 narrows MMC3 PRG mask to 128 KiB");
    cart.write(0x7ffc, 0x8a);
    cart.write(0x7fff, 0x00);
    require(cart.prg(0x8000) == 0x14 && cart.prg(0xa000) == 0x15 && cart.prg(0xc000) == 0x16 &&
            cart.prg(0xe000) == 0x17, "420 reg[0] bit 7 enables 32 KiB PRG mode using reg[0] bits 1-3");
    cart.write(0x6000, 0x84);
    cart.write(0x6003, 0x20);
    require(cart.prg(0x8000) == 0x28 && cart.prg(0xa000) == 0x29 && cart.prg(0xc000) == 0x2a &&
            cart.prg(0xe000) == 0x2b, "420 32 KiB PRG mode sources bit 3 from reg[3] bit 5");
    cart.write(0x6001, 0x80);
    require(cart.chr(0x1000) == 0x125, "420 reg[1] bit 7 selects 128 KiB CHR mask and CHR A18");
    cart.write(0x7ffd, 0x84);
    require(cart.chr(0x1000) == 0x1a5, "420 reg[1] bit 2 selects CHR A17");
    const auto saved = cart.save();
    pirate_mmc3_outer_irq(cart);
    cart.reset();
    require(cart.prg(0xe000) == 0x3f && cart.chr(0x1000) == 0, "420 reset clears outer registers and MMC3 state");
    cart.restore(saved);
    require(cart.prg(0x8000) == 0x28 && cart.chr(0x1000) == 0x1a5, "420 state restores all outer registers");
}

void kasheng459() {
    Mmc1Board cart({.mapper = 459, .prg_size = 0x80000, .chr_size = 0x20000, .prg_ram = 7});
    require(cart.peek_cpu(0x8000).value == 0 && cart.peek_cpu(0xa000).value == 1 &&
            cart.peek_cpu(0xc000).value == 14 && cart.peek_cpu(0xe000).value == 15 &&
            cart.read_chr(0) == 0 && cart.nametable(0x2400) == 0x400,
            "459 powers on in UNROM-like 16 KiB PRG mode with CHR bank 0 and vertical mirroring");
    cart.write(0x6000, 0x5a);
    require(cart.peek_cpu(0x6000).mask == 0xff && cart.peek_cpu(0x6000).value == 0x5a,
            "459 provides 8 KiB WRAM at $6000-$7FFF");
    cart.write(0x80a3, 0);
    require(cart.peek_cpu(0x8000).value == 20 && cart.peek_cpu(0xa000).value == 21 &&
            cart.peek_cpu(0xc000).value == 30 && cart.peek_cpu(0xe000).value == 31 &&
            cart.read_chr(0) == 64 && cart.nametable(0x2400) == 0x400,
            "459 A2=0 maps 16 KiB PRG (p<<1) and ((p<<1)|7) while A3=0 masks CHR low 3 bits");
    cart.write(0x81bf, 0);
    require(cart.peek_cpu(0x8000).value == 52 && cart.peek_cpu(0xa000).value == 53 &&
            cart.peek_cpu(0xc000).value == 54 && cart.peek_cpu(0xe000).value == 55 &&
            cart.read_chr(0) == 120 && cart.nametable(0x2400) == 0 && cart.nametable(0x2800) == 0x400,
            "459 A2=1 maps 32 KiB PRG bank p, A3=1 enables all 4 CHR bits, and A8 selects horizontal mirroring");
    cart.write(0x801a, 0);
    require(cart.peek_cpu(0x8000).value == 0 && cart.peek_cpu(0xc000).value == 14 &&
            cart.read_chr(0) == 48, "459 maps CHR bits from A0, A1, A4, and A7 when A3=1");
    cart.write(0x81bf, 0);
    Bytes saved;
    {
        nespole::nes::StateArchive out{&saved};
        out.cartridge(cart, nespole::nes::StateArchive::Layout::Controls);
    }
    cart.reset();
    require(cart.peek_cpu(0x8000).value == 0 && cart.peek_cpu(0xc000).value == 14 &&
            cart.read_chr(0) == 0 && cart.nametable(0x2400) == 0x400,
            "459 reset clears the address latch");
    {
        nespole::nes::StateArchive in{nullptr, saved};
        in.cartridge(cart, nespole::nes::StateArchive::Layout::Controls);
        require(in.valid && in.input.empty(), "459 state decodes cleanly");
    }
    require(cart.peek_cpu(0x8000).value == 52 && cart.peek_cpu(0xe000).value == 55 &&
            cart.read_chr(0) == 120 && cart.nametable(0x2400) == 0,
            "459 state restores the address latch");
}

void bs110_391() {
    ClassicMmc3Cart cart({.mapper = 391, .prg_size = 0x80000, .chr_size = 0x80000, .prg_ram = 7});
    cart.bank(6, 0x1b);
    cart.bank(7, 0x0d);
    cart.bank(2, 0xa5);
    cart.write(0xa001, 0xc0);
    cart.write(0x6100, 0x59);
    require(cart.prg(0x8000) == 0x1b && cart.chr(0x1000) == 0xa5 && !cart.peek_cpu(0x6100).mask,
            "391 protects the overlay and does not expose WRAM");
    cart.write(0xa001, 0x80);
    cart.write(0x61ff, 0x42);
    require(cart.prg(0x8000) == 0x3b && cart.chr(0x1000) == 0x125,
            "391 selects 256 KiB PRG and latches CHR A18 from the address");
    cart.write(0x6100, 0x79);
    require(cart.prg(0x8000) == 0x1b && cart.prg(0xc000) == 0x1b && cart.prg(0xe000) == 0x1d &&
            cart.chr(0x1000) == 0x1a5, "391 selects 128 KiB windows and mirrors the lower PRG pair in GNROM-128");
    cart.write(0x6000, 0xed);
    const auto locked = cart.save();
    cart.write(0x6100, 0x79);
    require(cart.prg(0x8000) == 0x19 && cart.prg(0xa000) == 0x1d && cart.prg(0xc000) == 0x1b &&
            cart.prg(0xe000) == 0x1f && cart.chr(0x1000) == 0x25,
            "391 GNROM-256 sources PRG A14 from the CPU and locks the complete latch");
    cart.write(0xa000, 0);
    require(cart.nametable(0x2400) == 0x400, "391 retains MMC3 mirroring while locked");
    pirate_mmc3_outer_irq(cart);
    cart.reset();
    require(cart.prg(0xe000) == 31 && cart.chr(0x1000) == 0, "391 reset returns to MMC3 and clears the lock");
    cart.restore(locked);
    cart.write(0x6100, 0x79);
    require(cart.prg(0x8000) == 0x19 && cart.chr(0x1000) == 0x25, "391 restores banking and lock");
}

void pcb00202650_392() {
    ClassicMmc3Cart cart({.mapper = 392, .prg_size = 0x108000, .chr_size = 0x100000});
    cart.bank(6, 0x2b);
    cart.bank(2, 0xa5);
    cart.write(0x7fff, 7);
    cart.write_chr(0x1000, 0x42);
    require(cart.prg(0x8000) == 128 && cart.prg(0xe000) == 131 && cart.read_chr(0x1000) == 0x42,
            "392 menu uses the appended PRG chip and linear CHR RAM");
    cart.write(0xa001, 0xc0);
    cart.write(0x7fff, 0xf5);
    cart.write(0x6000, 0x10);
    require(cart.prg(0x8000) == 91 && cart.prg(0xe000) == 95 && cart.chr(0x1000) == 677 &&
            !cart.peek_cpu(0x7fff).mask, "392 selects and locks matching 128 KiB game windows independently of A001");
    const auto locked = cart.save();
    cart.write_chr(0x1000, 0x99);
    cart.write(0xa000, 0);
    require(cart.chr(0x1000) == 677 && cart.nametable(0x2400) == 0x400,
            "392 game CHR is read-only and retains MMC3 mirroring");
    pirate_mmc3_outer_irq(cart);
    cart.reset();
    require(cart.prg(0x8000) == 128 && cart.read_chr(0x1000) == 0x42,
            "392 reset returns to the menu without clearing CHR RAM");
    cart.restore(locked);
    cart.write(0x6000, 0x16);
    require(cart.prg(0x8000) == 91 && cart.chr(0x1000) == 677, "392 restores the locked game window");
}

void bmc820720c_393() {
    ClassicMmc3Cart cart({.mapper = 393, .prg_size = 0x100000, .chr_size = 0x80000, .prg_ram = 7, .chr_ram = 7});
    cart.bank(6, 0x1d);
    cart.bank(2, 0x85);
    cart.write(0xa001, 0);
    cart.write(0x6a13, 0xff);
    require(cart.prg(0x8000) == 13 && !cart.peek_cpu(0x6000).mask, "393 disables the WRAM overlay through A001");
    cart.write(0xa001, 0x80);
    cart.write(0x6a13, 0xff);
    require(cart.prg(0x8000) == 61 && cart.prg(0xe000) == 63 && cart.chr(0x1000) == 0x85,
            "393 mode one selects the same MMC3 mapping as mode zero, with PRG outer bits from the address");
    cart.write(0x602b, 0);
    cart.write_chr(0x1000, 0xaa);
    cart.write(0x8000, 0x46);
    require(cart.prg(0x8000) == 60 && cart.prg(0xe000) == 63 && cart.read_chr(0x1000) == 0xaa,
            "393 BNROM takes the middle PRG bits from R6 and selects linear CHR RAM");
    cart.write(0xa000, 0);
    cart.write(0x703b, 0);
    cart.write(0x9fff, 5);
    require(cart.prg(0x8000) == 58 && cart.prg(0xa000) == 59 && cart.prg(0xc000) == 62 &&
            cart.nametable(0x2400) == 0x400, "393 UNROM latches upper writes and retains MMC3 mirroring");
    const auto unrom = cart.save();
    pirate_mmc3_outer_irq(cart);
    cart.write(0x6000, 0);
    require(cart.chr(0x1000) == 0x85, "393 can leave RAM mode and return to banked CHR ROM");
    cart.restore(unrom);
    require(cart.prg(0x8000) == 58 && cart.read_chr(0x1000) == 0xaa, "393 restores both latches and CHR RAM");
}

void kc885_401() {
    ClassicMmc3Cart cart({.mapper = 401, .prg_size = 0x100000, .chr_size = 0x100000, .prg_ram = 7});
    cart.bank(6, 0x3b);
    cart.bank(2, 0xa5);
    cart.write(0xa001, 0);
    cart.write(0x6001, 4);
    cart.write(0x7000, 0xa4);
    const auto partial = cart.save();
    cart.write(0x6000, 0);
    cart.restore(partial);
    cart.write(0x7fff, 0x2e);
    cart.write(0x6000, 0x50);
    require(cart.prg(0x8000) == 79 && cart.chr(0x1000) == 0x225 && !cart.peek_cpu(0x7000).mask,
            "401 restores the write position and selects PRG/CHR even with WRAM disabled");
    require(cart.set_dip(2) && cart.prg(0x8000) == 111 && cart.set_dip(6) && cart.prg(0x8000) == 47 &&
            cart.set_dip(7) && !cart.peek_cpu(0x8000).mask,
            "401 solder pads independently reroute PRG A18, A19, and chip enable");
    cart.set_dip(6);
    cart.write(0xa001, 0x80);
    cart.write(0x6000, 0x5a);
    cart.write(0xa001, 0xc0);
    cart.write(0x6000, 0x99);
    require(cart.prg(0x6000) == 0x5a && cart.chr(0x1000) == 0x225 && cart.prg(0x8000) == 47,
            "401 protects WRAM independently and locks the outer write sequence");
    cart.write(0xa000, 0);
    require(cart.nametable(0x2400) == 0x400, "401 retains MMC3 mirroring");
    pirate_mmc3_outer_irq(cart);
    cart.reset();
    require(cart.prg(0xe000) == 31 && cart.chr(0x1000) == 0, "401 reset clears the lock and outer banks");
}

void henggedianzi_412() {
    ClassicMmc3Cart cart({.mapper = 412, .prg_size = 0x80000, .chr_size = 0x80000, .prg_ram = 7});
    cart.bank(6, 0x0b);
    cart.bank(2, 0x25);
    cart.write(0xa001, 0xc0);
    cart.write(0x7ffd, 0xff);
    require(cart.prg(0x8000) == 0x0b && cart.chr(0x1000) == 0x25 && !cart.peek_cpu(0x6000).mask,
            "412 protects the overlay through A001");
    cart.write(0xa001, 0x80);
    cart.write(0x7ffd, 0xff);
    cart.write(0x6001, 0);
    require(cart.prg(0x8000) == 0x3b && cart.chr(0x1000) == 0x1a5, "412 locks only the MMC3 mode register");
    cart.write(0x7ffc, 0x94);
    cart.write(0x7ffe, 0x5a);
    require(cart.prg(0x8000) == 22 && cart.prg(0xc000) == 22 && cart.chr(0) == 296,
            "412 selects NROM-128 PRG and unbanked 8 KiB CHR while mode is locked");
    cart.write(0x6002, 0x5e);
    cart.write(0x6000, 0x98);
    const auto nrom = cart.save();
    require(cart.prg(0x8000) == 20 && cart.prg(0xc000) == 22 && cart.chr(0x1000) == 308,
            "412 selects NROM-256 PRG and can update the CHR bank independently");
    cart.write(0xa000, 0);
    require(cart.nametable(0x2400) == 0x400, "412 retains MMC3 mirroring in NROM mode");
    pirate_mmc3_outer_irq(cart);
    cart.reset();
    require(cart.prg(0xe000) == 63 && cart.chr(0x1000) == 0, "412 reset clears NROM mode and the outer registers");
    cart.restore(nrom);
    cart.write(0x6001, 0);
    cart.write(0x6002, 0);
    require(cart.prg(0x8000) == 0x3b && cart.chr(0x1000) == 0x1a5, "412 restores the mode lock and MMC3 selection");
}

void ing003c_422() {
    ClassicMmc3Cart cart({.mapper = 422, .prg_size = 0x400000, .chr_size = 0x100000, .prg_ram = 7});
    cart.bank(6, 0x15);
    cart.bank(2, 4);
    require(cart.prg(0x8000) == 277 && cart.chr(0x1000) == 516,
            "422 powers up with inverted PRG A21 wired to CHR A19");
    cart.write(0xa001, 0);
    cart.write(0x7000, 0x71);
    require(cart.prg(0x8000) == 277 && cart.prg(0x7000) == 0x71,
            "422 can write WRAM with the outer-register overlay disabled");
    cart.write(0xa001, 0x80);
    cart.write(0x7000, 0x71);
    require(cart.prg(0x8000) == 149 && cart.chr(0x1000) == 260,
            "422 selects a second game and routes PRG A20 to CHR A18");
    cart.write(0x6001, 2);
    cart.write(0xa000, 3);
    require(cart.nametable(0x2000) == 0x400 && cart.nametable(0x2c00) == 0x400,
            "422 shares TEC9719 single-screen mirroring");
    cart.write(0x6003, 0x80);
    const auto state = cart.save();
    cart.reset();
    require(cart.prg(0x8000) == 277, "422 resets the outer registers");
    cart.restore(state);
    cart.write(0x6000, 0);
    require(cart.prg(0x8000) == 149, "422 restores the saved outer bank and lock");
    pirate_mmc3_outer_irq(cart);

    ClassicMmc3Cart high_a21({.mapper = 422, .submapper = 1, .prg_size = 0x200000});
    require(high_a21.prg(0xe000) == 159, "422.1 boots from the chip selected by inverted A21");
    high_a21.write(0x6000, 0x20);
    require(high_a21.prg(0xe000) == 31, "422.1 can select the other chip");
    ClassicMmc3Cart chip_select({.mapper = 422, .submapper = 2, .prg_size = 0x200000});
    chip_select.write(0x6001, 4);
    require(chip_select.prg(0xe000) == 159, "422.2 selects the second PRG chip through 6001");
}

void ing022_534() {
    using namespace nespole::nes;
    require(!find_mapper({534, 3}), "534 rejects unassigned PCB variants");
    ClassicMmc3Cart cart({.mapper = 534, .prg_size = 0x400000, .chr_size = 0x100000, .prg_ram = 7});
    cart.bank(6, 0x15);
    cart.bank(2, 4);
    require(cart.prg(0x8000) == 277 && cart.chr(0x1000) == 516,
            "534 powers on with inverted PRG A21 wired to CHR A19");
    cart.write(0xa001, 0);
    cart.write(0x7000, 0x71);
    require(cart.prg(0x8000) == 277 && cart.peek_cpu(0x7000).value == 0x71,
            "534 disabled outer writes leave WRAM available");
    cart.write(0xa001, 0xc0);
    cart.write(0x7000, 0x30);
    require(cart.prg(0x8000) == 277 && cart.peek_cpu(0x7000).value == 0x71,
            "534 write protection gates both WRAM and the outer register");
    cart.write(0xa001, 0x80);
    cart.write(0x7000, 0x71);
    require(cart.prg(0x8000) == 149 && cart.chr(0x1000) == 260,
            "534 uses the ING003C PRG/CHR wiring at mirrored register addresses");
    cart.write(0x7fff, 0x80);
    cart.write(0x6000, 0);
    require(cart.prg(0x8000) == 149, "534 mode lock blocks further outer bank writes");
    cart.reset();
    require(cart.prg(0x8000) == 277 && cart.chr(0x1000) == 516,
            "534 warm reset clears outer registers and preserves MMC3 banks");
    cart.write(0x6000, 0x71);
    require(cart.prg(0x8000) == 149, "534 warm reset releases the mode lock");

    for (const unsigned submapper : {1u, 2u}) {
        ClassicMmc3Cart dual({.mapper = 534, .submapper = submapper, .prg_size = 0x200000});
        require(dual.prg(0xe000) == (submapper == 1 ? 159u : 31u), "534 boots from the selected PRG chip");
        dual.write(submapper == 1 ? 0x6000 : 0x6001, submapper == 1 ? 0x20 : 4);
        require(dual.prg(0xe000) == (submapper == 1 ? 31u : 159u), "534 selects the other PRG chip");
    }

    const auto edge = [&](unsigned clocks) {
        cart.ppu_bus({0, PpuBusPhase::Address, PpuFetch::None, 0, 0, 0});
        for (unsigned cycle = 0; cycle < clocks; ++cycle) cart.clock_m2(cycle);
        cart.ppu_bus({0x1000, PpuBusPhase::Address, PpuFetch::None, 0, 0, 0});
    };
    cart.write(0xdffe, 0xfd);
    cart.write(0xc001, 0);
    cart.write(0xe001, 0);
    edge(3);
    edge(2);
    edge(3);
    require(!cart.irq(), "534 reloads two, ignoring unqualified A12 edges");
    edge(3);
    require(cart.irq(), "534 inverts the latch through a mirrored $C000 write");
    cart.write(0xe000, 0);
    require(!cart.irq(), "534 acknowledges IRQ through $E000");
}

void t308_430() {
    ClassicMmc3Cart cart({.mapper = 430, .prg_size = 0x80000, .chr_size = 0x80000, .prg_ram = 7});
    cart.bank(6, 5);
    cart.bank(7, 10);
    cart.bank(2, 0x84);
    cart.write(0xa001, 0xc0);
    cart.write(0x6007, 0xff);
    require(cart.prg(0x8000) == 5 && cart.chr(0x1000) == 0x84 && cart.peek_cpu(0x6007).mask == 0,
            "430 write protection blocks selection and the latch is not readable as WRAM");
    cart.write(0xa001, 0x80);
    cart.write(0x7ff7, 0);
    require(cart.prg(0x8000) == 53 && cart.prg(0xe000) == 63 && cart.chr(0x1000) == 388,
            "430 takes the outer PRG and CHR bits from the address, not the data");
    cart.write(0x6009, 0);
    require(cart.prg(0x8000) == 21 && cart.prg(0xa000) == 24 &&
            cart.prg(0xc000) == 23 && cart.prg(0xe000) == 26 && cart.chr(0x1000) == 0x84,
            "430 GNROM mode applies R6/R7 to both halves with CPU A14 and restores MMC3 CHR A17");
    cart.write(0x8000, 0x40);
    require(cart.prg(0x8000) == 28 && cart.prg(0xa000) == 24 &&
            cart.prg(0xc000) == 30 && cart.prg(0xe000) == 26,
            "430 GNROM holds MMC3 A14 low without disabling the MMC3 PRG swap");
    cart.write(0xa000, 0);
    require(cart.nametable(0x2400) == 0x400, "430 forwards MMC3 mirroring");
    pirate_mmc3_outer_irq(cart);
}

void multicart_441() {
    ClassicMmc3Cart cart({.mapper = 441, .prg_size = 0x80000, .chr_size = 0x80000, .prg_ram = 7});
    cart.bank(6, 0x15);
    cart.bank(7, 0x1a);
    cart.bank(2, 4);
    cart.write(0xa001, 0);
    cart.write(0x6000, 0xff);
    require(cart.prg(0x8000) == 21 && cart.peek_cpu(0x6000).mask == 0,
            "441 requires A001.7 for both the outer register and WRAM");
    cart.write(0xa001, 0x80);
    cart.write(0x7ffc, 0xff);
    require(cart.prg(0x8000) == 52 && cart.prg(0xa000) == 57 &&
            cart.prg(0xc000) == 54 && cart.prg(0xe000) == 59 && cart.chr(0x1000) == 388,
            "441 selects upper PRG/CHR and replaces the PRG low bits in NROM-256 mode");
    cart.write(0x6000, 0x12);
    require(cart.prg(0x8000) == 52 && cart.prg(0x6000) == 0x12,
            "441 locks the outer bank without locking WRAM");
    cart.write(0x8000, 0x40);
    require(cart.prg(0x8000) == 60 && cart.prg(0xa000) == 57 &&
            cart.prg(0xc000) == 62 && cart.prg(0xe000) == 59,
            "441 NROM-256 holds MMC3 A14 low without disabling the MMC3 PRG swap");
    pirate_mmc3_outer_irq(cart);
}

void dg574b_445() {
    ClassicMmc3Cart cart({.mapper = 445, .prg_size = 0x100000, .chr_size = 0x100000});
    cart.bank(6, 5);
    cart.bank(2, 4);
    cart.write(0x5ff0, 0x50);
    cart.write(0x5ff1, 0x70);
    require(cart.prg(0x8000) == 69 && cart.chr(0x1000) == 772,
            "445 can select independent upper PRG and CHR banks while MMC3 drives A17");
    cart.write(0x5ff2, 9);
    require(cart.prg(0x8000) == 85 && cart.chr(0x1000) == 900,
            "445 selects A17 from the configured outer PRG and CHR banks");
    cart.write(0x5ff3, 0x20);
    const auto state = cart.save();
    cart.reset();
    cart.restore(state);
    cart.write(0x5002, 0);
    cart.write(0x5000, 0);
    require(cart.prg(0x8000) == 85 && cart.chr(0x1000) == 900,
            "445 state restores the outer banks, mode and lock");
    pirate_mmc3_outer_irq(cart);
}

void kl06_447() {
    ClassicMmc3Cart cart({.mapper = 447, .prg_size = 0x80000, .chr_size = 0x80000, .prg_ram = 5});
    cart.write(0x8000, 7);
    cart.write(0xa000, 10);
    cart.write(0xb000, 3);
    cart.write(0xb004, 5);
    cart.write(0x6006, 0);
    require(cart.prg(0x8000) == 7 && cart.chr(0) == 83,
            "447 uses VRC4 A2/A3 wiring and cannot select an outer bank before WRAM is enabled");
    cart.write(0x9008, 1);
    cart.write(0x7006, 0);
    require(cart.prg(0x8000) == 7 && cart.peek_cpu(0x7006).mask == 0,
            "447 VRC4 RAM select does not decode 7000-7FFF");
    cart.write(0x6006, 0);
    require(cart.prg(0x8000) == 39 && cart.prg(0xa000) == 42 &&
            cart.prg(0xc000) == 39 && cart.prg(0xe000) == 42 && cart.chr(0) == 339,
            "447 NROM-128 mirrors the unmodified VRC4 bank pair in the selected outer bank");
    cart.write(0x6005, 0);
    cart.write(0x6000, 0x4d);
    require(cart.prg(0x8000) == 21 && cart.prg(0xa000) == 24 &&
            cart.prg(0xc000) == 23 && cart.prg(0xe000) == 26 && cart.prg(0x6000) == 0x4d,
            "447 NROM-256 replaces only PRG A14 with CPU A14 and locks selection without locking WRAM");
    cart.write(0x9000, 3);
    require(cart.nametable(0x2000) == 0x400, "447 passes VRC4 single-screen mirroring");
    cart.write(0xf000, 0x0e);
    cart.clock_m2(0);
    cart.write(0xf004, 0x0f);
    cart.clock_m2(1);
    cart.write(0xf008, 6);
    cart.clock_m2(2);
    cart.clock_m2(3);
    require(!cart.irq(), "447 VRC4 cycle IRQ does not fire before overflow");
    cart.clock_m2(4);
    require(cart.irq(), "447 VRC4 cycle IRQ fires after overflow");
    cart.write(0xf00c, 0);
    cart.clock_m2(5);
    require(!cart.irq(), "447 acknowledges its VRC4 IRQ through A2/A3");
}

void later_outer_multicart_boots() {
    for (const unsigned mapper : {422, 430, 441, 445, 447}) {
        auto image = make_rom({.mapper = mapper, .prg_size = 0x80000, .chr_size = 0x80000});
        Program menu;
        menu.insert(menu.end(), {0xad, 0x00, 0x80, 0x85, 0x10}); // Record the initial bank.
        switch (mapper) {
        case 422: menu.store(0xa001, 0x80); menu.store(0x6000, 0x61); break;
        case 430: menu.store(0xa001, 0x80); menu.store(0x6001, 0); break;
        case 441: menu.store(0xa001, 0x80); menu.store(0x6000, 9); break;
        case 445: menu.store(0x5002, 1); menu.store(0x5000, 0x10); break;
        case 447: menu.store(0x9008, 1); menu.store(0x6002, 0); break;
        }
        menu.insert(menu.end(), {0xad, 0x00, 0x80, 0x85, 0x11, 0x02});
        boot(image, menu, true);
        Runner run(image.bytes);
        run.cycles(100);
        require(run.cpu(0x10) == 0 && run.cpu(0x11) == (mapper == 447 ? 32 : 16),
                "Synthetic menu boots and switches to a different game on mapper " + std::to_string(mapper));
    }
}

void games_xplosion_269() {
    ClassicMmc3Cart cart({.mapper = 269, .prg_size = 0x800000, .chr_size = 0, .prg_ram = 7});
    cart.bank(6, 0x3b);
    cart.bank(2, 0xa5);
    require(cart.prg(0x8000) == 0x3b && cart.read_chr(0x1000) == 0,
            "269 initially uses MMC3 PRG and a fully masked CHR bank");
    cart.write(0x5000, 0xa0);
    cart.write(0x5008, 0xee);
    cart.write(0x5011, 0x94);
    const auto partial = cart.save();
    cart.write(0x5000, 0);
    cart.restore(partial);
    cart.write(0x5000, 0x14);
    cart.write(0x5000, 0xd4);
    require(cart.prg(0x8000) == 0x3bf && cart.read_chr(0x1000) == 0x0e,
            "269 resumes its write sequence, masks ROM banks and decodes the shared PRG/CHR ROM");
    cart.write(0x5000, 0x60);
    cart.write_chr(0x1000, 0xff);
    require(cart.read_chr(0x1000) == 0x0d && cart.prg(0x8000) == 0x3bf,
            "269 wraps the outer write index even with bit 7 set, and pattern memory is read-only");
    cart.write(0xa001, 0x80);
    cart.write(0x6000, 0x36);
    cart.write(0xa001, 0xc0);
    cart.write(0x6000, 0x52);
    require(cart.prg(0x6000) == 0x36, "269 maps WRAM with MMC3 write protection");
    cart.write(0xa001, 0);
    cart.write(0xa000, 0);
    require(!cart.peek_cpu(0x6000).mask && cart.nametable(0x2400) == 0x400,
            "269 disables WRAM and selects vertical mirroring independently");
    pirate_mmc3_outer_irq(cart);
    cart.reset();
    require(cart.prg(0xe000) == 0x3f && cart.read_chr(0x1000) == 0,
            "269 resets its outer registers");
}

void gn45_366() {
    ClassicMmc3Cart cart({.mapper = 366, .prg_size = 0x100000, .chr_size = 0x100000, .prg_ram = 7});
    cart.bank(6, 0x1a);
    cart.bank(2, 0x85);
    require(cart.prg(0x8000) == 0x0a && cart.chr(0x1000) == 5, "366 starts in the first 128 KiB blocks");
    cart.write(0xa001, 0);
    cart.write(0x685f, 0xff);
    require(cart.prg(0x8000) == 0x5a && cart.prg(0xe000) == 0x5f && cart.chr(0x1000) == 0x285,
            "366 latches address A4–A6, independent of the data bus and WRAM enable");
    cart.write(0x68a0, 0);
    const auto locked = cart.save();
    cart.write(0xa001, 0x80);
    cart.write(0x6870, 0x52);
    require(cart.prg(0x6870) == 0x52 && cart.prg(0x8000) == 0x2a,
            "366 locked writes reach WRAM without changing banks");
    cart.write(0xa001, 0xc0);
    cart.write(0x6870, 0x37);
    require(cart.prg(0x6870) == 0x52, "366 locked WRAM still honors write protection");
    cart.reset();
    cart.write(0x6830, 0);
    require(cart.prg(0xe000) == 0x3f, "366 reset releases the lock");
    cart.restore(locked);
    cart.write(0x6860, 0);
    require(cart.prg(0xe000) == 0x2f, "366 state restores the locked block");
    pirate_mmc3_outer_irq(cart);
}

void address_multicart_367() {
    ClassicMmc3Cart cart({.mapper = 367, .prg_size = 0x80000, .chr_size = 0x80000, .prg_ram = 7});
    cart.bank(6, 0x1b);
    cart.bank(2, 0x86);
    cart.write(0xa001, 0xc0);
    require(cart.prg(0x8000) == 0x1b && cart.chr(0x1000) == 0x86, "367 starts in the wide menu block");
    cart.write(0x7ffe, 3);
    require(cart.prg(0x8000) == 0x2b && cart.chr(0x1000) == 0x106 && !cart.peek_cpu(0x7ffe).mask,
            "367 uses address A0–A1, not the write value or WRAM control");
    cart.write(0x6003, 0);
    require(cart.prg(0x8000) == 0x3b && cart.chr(0x1000) == 0x186, "367 selects another title block");
    const auto selected = cart.save();
    cart.reset();
    require(cart.prg(0x8000) == 0x1b, "367 reset returns to the menu block");
    cart.restore(selected);
    require(cart.prg(0x8000) == 0x3b, "367 state restores the address latch");
    pirate_mmc3_outer_irq(cart);
}

void f600_370() {
    ClassicMmc3Cart cart({.mapper = 370, .prg_size = 0x100000, .chr_size = 0x100000, .prg_ram = 7});
    cart.bank(6, 0x1b);
    cart.bank(0, 0x86);
    cart.bank(1, 4);
    cart.bank(2, 0x87);
    cart.write(0xa000, 0);
    require(cart.prg(0x8000) == 0x0b && cart.chr(0x1000) == 7 && cart.nametable(0x2800) == 0,
            "370 starts in 128 KiB mode with MMC3 mirroring");
    cart.write(0x5fc9, 0xff);
    require(cart.prg(0x8000) == 0x1b && cart.chr(0x1000) == 0x87 &&
            cart.nametable(0x2000) == 0x400 && cart.nametable(0x2800) == 0,
            "370 latches the address and routes the inner CHR A17 to CIRAM in TLSROM mode");
    cart.bank(0x82, 0x08);
    require(cart.nametable(0x2000) == 0, "370 TLSROM mirroring follows CHR inversion");
    const auto tlsrom = cart.save();
    cart.bank(0x82, 0x88);
    cart.write(0xa000, 1);
    cart.write(0x5026, 0);
    require(cart.prg(0x8000) == 0x5b && cart.chr(0) == 0x388 && cart.nametable(0x2400) == 0,
            "370 leaves TLSROM mode and uses wider PRG/CHR masks");
    cart.restore(tlsrom);
    require(cart.prg(0x8000) == 0x1b && cart.nametable(0x2000) == 0, "370 state restores TLSROM selection");
    require(cart.set_dip(1) && cart.peek_cpu(0x5abc).resolve(0x35) == 0xb5 &&
            cart.set_dip(0) && cart.peek_cpu(0x5000).resolve(0xb5) == 0x35,
            "370 menu solder pad drives only D7 throughout the window");
    pirate_mmc3_outer_irq(cart);
}

void sfc_outer_372_373(unsigned mapper) {
    ClassicMmc3Cart cart({.mapper = mapper, .prg_size = 0x400000, .chr_size = 0x400000,
                          .prg_ram = 7, .chr_ram = mapper == 372 ? 7u : 0u});
    cart.bank(6, 7);
    cart.bank(7, 0x0a);
    cart.bank(2, 0x86);
    require(cart.chr(0x1000) == 0x86 && cart.prg(0xc000) == 0x3e, "SFC starts in the MMC3 ROM mode");
    cart.write(0xa001, 0);
    cart.write(0x6ffe, 0x08);
    cart.write(0x6000, 0x20);
    const auto partial = cart.save();
    cart.write(0x6001, 0);
    cart.restore(partial);
    require(cart.set_dip(12), "SFC accepts the inherited GA23C menu wiring setting");
    cart.write(0x6000, 0x7e);
    cart.write(0x6000, 0x70);
    require(cart.peek_cpu(0x8000).mask == 0xff, "SFC mode bit does not drive CHR A19 or disable PRG-ROM");
    if (mapper == 372) {
        require(cart.prg(0x8000) == 0x127, "372 switches PRG block even with WRAM disabled");
        require(nespole::nes::MapperBusTestAccess::write_pattern(cart, 0x1000, 0x5a), "372 selects writable CHR-RAM");
        cart.bank(2, 0x29);
        require(cart.read_chr(0x1000) == 0x5a && cart.read_chr(0x1400) == 0, "372 CHR-RAM is unbanked");
    } else {
        require(cart.prg(0x8000) == 0x125 && cart.prg(0xa000) == 0x128 &&
                cart.prg(0xc000) == 0x127 && cart.prg(0xe000) == 0x12a,
                "373 GNROM mode substitutes CPU A14 for PRG A14 in both register banks");
        require(cart.chr(0x1000) == 0x50e, "373 keeps banked CHR-ROM and excludes the mode bit from its base");
    }
    cart.write(0xa001, 0x80);
    cart.write(0x6000, 0x53);
    require(cart.prg(0x6000) == 0x53 && cart.prg(0xe000) == (mapper == 372 ? 0x12f : 0x12a),
            "SFC lock opens the even WRAM write window without changing banks");
    cart.write(0x6fff, 0xff);
    require(cart.prg(0xe000) == 0x3f && cart.chr(0x1000) == (mapper == 372 ? 0x29 : 0x86) &&
            !nespole::nes::MapperBusTestAccess::write_pattern(cart, 0x1000, 0xa5),
            "SFC odd alias clears the lock and restores MMC3 ROM mode");
    pirate_mmc3_outer_irq(cart);
}

void jy208_356() {
    using nespole::nes::MapperBusTestAccess;
    for (unsigned chr_ram : {0u, 7u}) {
        ClassicMmc3Cart cart({.mapper = 356, .prg_size = 0x200000, .chr_size = 0x80000,
                              .flags = chr_ram ? 8u : 0u, .chr_ram = chr_ram});
        cart.bank(2, 0xa5);
        cart.write(0xa000, 1);
        std::array<std::uint8_t, 2048> ciram{};
        require(MapperBusTestAccess::write_pattern(cart, 0x0400, 0x5a) &&
                cart.write_nametable(0x2000, 0x8e, ciram) && cart.read_nametable(0x2400, ciram) == 0x8e,
                "356 starts with writable CHR RAM and ordinary MMC3 mirroring");

        cart.write(0x6ffe, 0x04);
        cart.write(0x6000, 0x40);
        const auto partial = cart.save();
        cart.write(0x6001, 0);
        cart.restore(partial);
        cart.write(0x6000, 0x7e);
        cart.write(0x6000, 0x60);
        require(cart.prg(0xe000) == 0x5f && cart.chr(0x1000) == 0x125 &&
                !MapperBusTestAccess::write_pattern(cart, 0x1000, 0xa5),
                "356 third write selects masked CHR ROM and does not couple video bits to PRG");
        require(cart.read_nametable(0x2400, ciram) == 0x5a, "356 four-screen mode uses the board's CHR RAM");
        for (unsigned page = 0; page < 4; ++page)
            require(cart.write_nametable(0x2000 + page * 0x400, 0x90 + page, ciram), "356 nametable is writable");
        for (unsigned page = 0; page < 4; ++page)
            require(cart.read_nametable(0x2000 + page * 0x400, ciram) == 0x90 + page, "356 has four distinct pages");
        cart.write(0x6000, 0xff);
        require(cart.chr(0x1000) == 0x125, "356 fourth write locks the sequence");
        cart.write(0x6fff, 0);
        require(cart.prg(0xe000) == 0x3f && cart.read_chr(0x0400) == 0x91 &&
                cart.read_nametable(0x2400, ciram) == 0x8e, "356 odd write resets latches without clearing video RAM");
    }
}

void jy_pcb_title_boots() {
    constexpr struct { unsigned mapper, menu_bank, title_bank; std::uint8_t outer; } boards[]{
        {356, 0, 32, 0x20}, {377, 0, 48, 0x06}, {386, 28, 32, 0x02}, {387, 12, 16, 0x02}, {388, 28, 32, 0x04},
    };
    for (const auto& board : boards) {
        require(!nespole::nes::find_mapper({board.mapper, 1}), "J.Y. PCB uses only submapper 0");
        auto image = make_rom({.mapper = board.mapper, .prg_size = 0x80000, .chr_size = 0x80000});
        Program code;
        code.load(0x8000);
        code.insert(code.end(), {0x85, 0x20});
        switch (board.mapper) {
        case 356:
            code.store(0x6000, 0);
            code.store(0x6000, board.outer);
            break;
        case 377: code.store(0x6000, board.outer); break;
        default:
            code.store(0xd000, 2); // Fixed final 8 KiB slot in the selected window.
            code.store(0xd003, board.outer);
            break;
        }
        code.load(0x8000);
        code.insert(code.end(), {0x85, 0x21, 0x4c, std::uint8_t(code.size() + 2), 0xe1});
        boot(image, code, true);
        Runner run(image.bytes);
        run.cycles(100);
        require(run.cpu(0x20) == board.menu_bank && run.cpu(0x21) == board.title_bank,
                "J.Y. mapper " + std::to_string(board.mapper) + " executes a synthetic menu-to-title transition");
    }
}

void mmc3_outer_title_boots() {
    for (unsigned mapper : {366u, 367u, 370u, 372u, 373u}) {
        auto image = make_rom({.mapper = mapper, .prg_size = 0x80000, .chr_size = 0x80000});
        Program code;
        code.load(0x8000);
        code.insert(code.end(), {0x85, 0x20});
        switch (mapper) {
        case 366: code.store(0x6890, 0); break;
        case 367: code.store(0x6002, 0); break;
        case 370: code.store(0x5009, 0); break;
        default:
            for (std::uint8_t value : {0, 0x10, 0x0f, 0x30}) code.store(0x6000, value);
            break;
        }
        code.load(0x8000);
        code.insert(code.end(), {0x85, 0x21, 0x4c, std::uint8_t(code.size() + 2), 0xe1});
        boot(image, code, true);
        Runner run(image.bytes);
        run.cycles(100);
        require(run.cpu(0x20) == 0 && run.cpu(0x21) == (mapper == 367 ? 32 : 16),
                "MMC3 multicart executes a synthetic menu-to-title bank transition");
    }
}

void dragon_fighter_292() {
    using nespole::nes::MapperBusTestAccess;
    auto image = make_rom({.mapper = 292, .prg_size = 0x20000, .chr_size = 0x80000, .prg_ram = 7});
    image.chr()[0x44800] = 0x92;
    Runner run(image.bytes);
    auto& cart = MapperBusTestAccess::cartridge(run.nes);
    const auto write = [&](std::uint16_t a, std::uint8_t v) { MapperBusTestAccess::write(run.nes, a, v); };
    write(0x8000, 6);
    write(0x8001, 5);
    write(0x8000, 0);
    write(0x8001, 0x0a);
    write(0x8000, 1);
    write(0x8001, 0x12);
    write(0xa001, 0x80);
    write(0x6001, 0xc0);
    write(0x0012, 3);
    require(cart.peek_cpu(0x7000).value == 0 && cart.read_chr(0) == 0x0a,
            "292 peeks do not latch CHR data");
    MapperBusTestAccess::read(run.nes, 0x7000);
    require(cart.read_chr(0) == 0x0c && cart.read_chr(0x0400) == 0x0d,
            "292 latches a zero-page write on a real CPU read and XORs the first CHR pair");
    write(0x7fff, 0xe0);
    write(0x0012, 0x45);
    const auto pending = run.save();
    write(0x0012, 1);
    run.restore(pending);
    MapperBusTestAccess::read(run.nes, 0x7fff);
    require(cart.read_chr(0x0800) == 0x92 && cart.read_chr(0x1000) == 0x14 &&
            cart.read_chr(0x1c00) == 0x17 && cart.peek_cpu(0x8000).value == 5,
            "292 restores the pending latch and switches CHR without overriding PRG");
    // Change the MMC3 half supplying CHR, then clear the third CHR window's bank.
    write(0x8000, 0x82);
    write(0x8001, 0x2b);
    require(cart.read_chr(0) == 0x2c, "292 inversion uses the MMC3 1 KiB bank for the XOR input");
    write(0xa001, 0);
    write(0x0012, 0);
    require(!cart.read_cpu(0x6000).mask && cart.read_chr(0x1000) == 0x14,
            "292 ignores reads while MMC3 WRAM is disabled");
    write(0xa001, 0x80);
    write(0x0012, 0);
    cart.read_cpu(0x6000);
    require(cart.read_chr(0x1000) == 0 && cart.read_chr(0x0800) == 0,
            "292 switches the fixed-size CHR windows back after re-enabling the latch");
    write(0xa000, 0);
    require(cart.nametable(0x2400) == 0x400, "292 retains MMC3 mirroring");
    pirate_mmc3_outer_irq(cart);
}

void unrom_294() {
    ClassicMmc3Cart cart({.mapper = 294, .prg_size = 0x200000, .chr_size = 0, .prg_ram = 7, .chr_ram = 7});
    require(cart.prg(0x8000) == 0 && cart.prg(0xc000) == 14 && cart.nametable(0x2400) == 0x400,
            "294 starts in the first UNROM block and with vertical mirroring");
    cart.write(0x40ff, 0x1f);
    cart.write(0x8000, 2);
    require(cart.prg(0x8000) == 4 && cart.prg(0xc000) == 14, "294 ignores unmatched outer writes");
    cart.write_chr(0x1000, 0x54);
    cart.write(0x6100, 0x1f);
    require(cart.prg(0x8000) == 244 && cart.prg(0xc000) == 254 && cart.nametable(0x2400) == 0 &&
            cart.read_chr(0x1000) == 0x54 && !cart.peek_cpu(0x6100).mask && !cart.irq(),
            "294 changes both PRG windows and mirroring but leaves CHR RAM unbanked and has no WRAM or IRQ");
    const auto state = cart.save();
    cart.reset();
    require(cart.prg(0x8000) == 0 && cart.prg(0xc000) == 14, "294 clears both latches on reset");
    cart.restore(state);
    require(cart.prg(0x8000) == 244 && cart.nametable(0x2400) == 0, "294 restores both latches");
}

void bmc_830134c_315() {
    ClassicMmc3Cart cart({.mapper = 315, .prg_size = 0x80000, .chr_size = 0x80000, .prg_ram = 7});
    cart.bank(6, 0x0f);
    cart.bank(7, 6);
    cart.bank(2, 0x42);
    require(cart.prg(0xc000) == 14 && cart.chr(0x1000) == 0x42, "315 starts in MMC3 mode");
    cart.write(0xa001, 0);
    cart.write(0x6800, 0x0f);
    cart.write(0xa001, 0xc0);
    cart.write(0x6800, 0x0f);
    require(cart.prg(0x8000) == 15 && cart.chr(0x1000) == 0x42, "315 protects the outer register via A001");
    cart.write(0xa001, 0x80);
    cart.write(0x6800, 2);
    require(cart.prg(0x8000) == 31 && cart.prg(0xc000) == 30 && cart.chr(0x1000) == 0xc2,
            "315 replaces outer PRG bits and ORs in CHR A17");
    cart.bank(2, 0x02);
    cart.write(0x7fff, 0x0f);
    require(cart.prg(0x8000) == 61 && cart.prg(0xa000) == 52 &&
            cart.prg(0xc000) == 63 && cart.prg(0xe000) == 54 && cart.chr(0x1000) == 0x1c2 &&
            !cart.peek_cpu(0x6000).mask, "315 GNROM mode reroutes A14 and overlays WRAM");
    cart.write(0x8000, 0x40);
    cart.write(0xa000, 0);
    require(cart.prg(0x8000) == 60 && cart.prg(0xc000) == 62 && cart.nametable(0x2400) == 0x400,
            "315 GNROM mode retains MMC3 bank swap and mirroring");
    pirate_mmc3_outer_irq(cart);
    const auto state = cart.save();
    cart.write(0x6800, 0);
    cart.restore(state);
    require(cart.prg(0xe000) == 54 && cart.chr(0x1000) == 0x1c2, "315 restores the outer register");
}

void bmc_820310c_321() {
    ClassicMmc3Cart cart({.mapper = 321, .prg_size = 0x40000, .chr_size = 0x40000, .prg_ram = 7});
    cart.bank(6, 0x1f);
    cart.bank(2, 0x88);
    cart.write(0xa001, 0);
    cart.write(0x7ff4, 0);
    cart.write(0xa001, 0xc0);
    cart.write(0x7ff4, 0);
    require(cart.prg(0x8000) == 15 && cart.chr(0x1000) == 8, "321 protects the outer register via A001");
    cart.write(0xa001, 0x80);
    cart.write(0x7ff4, 0);
    require(cart.prg(0x8000) == 31 && cart.prg(0xc000) == 30 && cart.chr(0x1000) == 0x88,
            "321 uses the address, not data, to select the 128 KiB outer block");
    cart.write(0x607c, 0);
    require(cart.prg(0x8000) == 28 && cart.prg(0xa000) == 29 && cart.prg(0xc000) == 30 &&
            cart.prg(0xe000) == 31 && !cart.peek_cpu(0x6000).mask, "321 selects NROM-256 without exposing WRAM");
    cart.write(0xa000, 0);
    require(cart.nametable(0x2400) == 0x400, "321 retains MMC3 mirroring in NROM mode");
    pirate_mmc3_outer_irq(cart);
    const auto state = cart.save();
    cart.write(0x6048, 0xff);
    require(cart.prg(0xe000) == 3 && cart.chr(0x1000) == 8, "321 changes both outer blocks in NROM mode");
    cart.restore(state);
    require(cart.prg(0x8000) == 28 && cart.chr(0x1000) == 0x88, "321 restores the address latch");
}

void k3033_322() {
    ClassicMmc3Cart cart({.mapper = 322, .prg_size = 0x200000, .chr_size = 0x200000, .prg_ram = 7});
    cart.bank(6, 0x16);
    cart.bank(2, 0x96);
    require(cart.prg(0x8000) == 0 && cart.prg(0xc000) == 0 && cart.chr(0x1000) == 0x16,
            "322 starts in NROM-128 with MMC3 CHR banking");
    cart.write(0x604c, 0);
    require(cart.prg(0x8000) == 0 && !cart.peek_cpu(0x604c).mask, "322 requires enabling the WRAM interface");
    cart.write(0xa001, 0x80);
    cart.write(0x604c, 0xff);
    require(cart.prg(0x8000) == 88 && cart.prg(0xc000) == 88 && cart.chr(0x1000) == 0x296,
            "322 address selects the outer block in NROM-128");
    cart.write(0x604d, 0);
    require(cart.prg(0x8000) == 88 && cart.prg(0xc000) == 90, "322 uses CPU A14 in NROM-256");
    cart.write(0x6028, 0);
    require(cart.prg(0x8000) == 22 && cart.prg(0xe000) == 31 && cart.chr(0x1000) == 0x96,
            "322 selects 128 KiB PRG and CHR blocks in MMC3 mode");
    cart.write(0x70e9, 0);
    require(cart.prg(0x8000) == 182 && cart.prg(0xe000) == 191 && cart.chr(0x1000) == 0x596,
            "322 selects 256 KiB PRG and CHR blocks in MMC3 mode");
    cart.write(0xa001, 0xc0);
    cart.write(0x6000, 0);
    require(cart.prg(0x8000) == 182, "322 write protection gates the outer latch");
    cart.write(0xa000, 0);
    require(cart.nametable(0x2400) == 0x400, "322 retains MMC3 mirroring");
    pirate_mmc3_outer_irq(cart);
    const auto saved = cart.save();
    cart.power();
    require(cart.prg(0x8000) == 0, "322 power clears the latch");
    cart.restore(saved);
    require(cart.prg(0x8000) == 182, "322 restores the outer latch");
}

void mali_splash_bomb_325() {
    ClassicMmc3Cart cart({.mapper = 325, .prg_size = 0x20000, .chr_size = 0x20000});
    cart.write(0x8004, 6);
    cart.write(0x8008, 4);
    require(cart.prg(0x8000) == 8, "325 selects a PRG register with A3 and swaps PRG bank bits 2 and 3");
    cart.write(0x8001, 7);
    cart.write(0x8008, 8);
    require(cart.prg(0xa000) == 4, "325 ignores CPU A0 and maps the reverse PRG bit swap");
    cart.write(0x8000, 2);
    cart.write(0x8008, 2);
    require(cart.chr(0x1000) == 0x20, "325 swaps CHR bank bits 1 and 5");
    cart.write(0x8008, 0x20);
    require(cart.chr(0x1000) == 2, "325 maps the reverse CHR bit swap");
    cart.write(0xa004, 0);
    require(cart.nametable(0x2400) == 0x400, "325 ignores A2 in MMC3 mirroring register decode");
    pirate_mmc3_outer_irq(cart, 0xc004, 0xe008);
}

void bmc_10_24_c_a1_327() {
    ClassicMmc3Cart cart({.mapper = 327, .prg_size = 0x100000, .chr_size = 0x100000});
    cart.bank(6, 0x16);
    cart.bank(2, 0x86);
    require(cart.prg(0x8000) == 6 && cart.chr(0x1000) == 6, "327 starts with 128 KiB masks");
    cart.write(0x602a, 0xfe);
    require(!cart.peek_cpu(0x602a).mask && cart.prg(0x8000) == 6, "327 starts with WRAM access disabled");
    cart.write(0xa001, 0x80);
    cart.write(0x6008, 0);
    require(cart.prg(0x8000) == 0x16 && cart.chr(0x1000) == 6, "327 widens only the PRG mask with A3");
    cart.write(0x6020, 0);
    require(cart.prg(0x8000) == 6 && cart.chr(0x1000) == 0x86, "327 widens only the CHR ROM mask with A5");
    cart.write(0x7028, 0x37);
    require(cart.prg(0x8000) == 0x16 && cart.chr(0x1000) == 0x86 && cart.prg(0x7028) == 0x37,
            "327 independently widens the PRG and CHR masks and stores the write in WRAM");
    cart.write(0xa001, 0xc0);
    cart.write(0x602a, 0x82);
    cart.write(0x7028, 0xfe);
    require(cart.prg(0x8000) == 0x16 && cart.prg(0x7028) == 0x37,
            "327 write-protects WRAM and the outer register together");
    cart.write(0xa001, 0x80);
    cart.write(0x6010, 0);
    cart.write_chr(0x1000, 0x77);
    cart.bank(2, 5);
    require(cart.read_chr(0x1000) == 0, "327 switches to MMC3-banked CHR RAM");
    cart.bank(2, 0x86);
    require(cart.read_chr(0x1000) == 0x77, "327 preserves written CHR RAM");
    cart.write(0x602a, 0x55);
    cart.write_chr(0x1000, 0xff);
    require(cart.prg(0x8000) == 0x36 && cart.chr(0x1000) == 0x186,
            "327 selects a nonzero outer block and returns to read-only CHR ROM");
    cart.reset();
    cart.write(0x6010, 0x52);
    require(cart.prg(0x8000) == 0x36 && cart.chr(0x1000) == 0x186 && cart.prg(0x6010) == 0x52,
            "327 retains the lock across reset but leaves WRAM writable");
    cart.write(0xa000, 0);
    require(cart.nametable(0x2400) == 0x400, "327 retains MMC3 mirroring");
    pirate_mmc3_outer_irq(cart);
    const auto saved = cart.save();
    cart.power();
    cart.write(0xa001, 0x80);
    cart.write(0x6010, 0);
    cart.write_chr(0x1000, 0x12);
    require(cart.read_chr(0x1000) == 0x12, "327 power unlocks the outer register");
    cart.restore(saved);
    cart.write(0x6000, 0);
    require(cart.prg(0x8000) == 0x36 && cart.chr(0x1000) == 0x186, "327 restores the outer selection and lock");
}

void new_star_8_in_1_333() {
    ClassicMmc3Cart cart({.mapper = 333, .prg_size = 0x80000, .chr_size = 0x80000});
    cart.bank(6, 0x1b);
    cart.bank(2, 0x8a);
    require(cart.prg(0xe000) == 3 && cart.chr(0x1000) == 0x0a, "333 starts in NROM-256 mode");
    cart.write(0xb123, 0x09);
    require(cart.prg(0x8000) == 36 && cart.prg(0xe000) == 39 && cart.chr(0x1000) == 0x10a,
            "333 selects the outer block and inner NROM bank through the B000 alias");
    cart.write(0xf001, 0x1c);
    require(cart.prg(0x8000) == 59 && cart.prg(0xe000) == 63 && cart.chr(0x1000) == 0x18a,
            "333 selects the outer block in MMC3 mode through the F000 alias");
    cart.write(0xa000, 0);
    require(cart.nametable(0x2400) == 0x400, "333 keeps MMC3 mirroring separate from outer writes");
    pirate_mmc3_outer_irq(cart);
    const auto saved = cart.save();
    cart.write(0x9000, 0);
    cart.restore(saved);
    require(cart.prg(0x8000) == 59, "333 restores its bank and mode");
}

void copyright_multicart_334() {
    ClassicMmc3Cart cart({.mapper = 334, .prg_size = 0x20000, .chr_size = 0x8000, .prg_ram = 7});
    cart.bank(6, 5);
    cart.bank(2, 0x16);
    cart.write(0x6000, 6);
    require(cart.prg(0x8000) == 0 && cart.chr(0x1000) == 0x16, "334 uses MMC3 CHR but not MMC3 PRG banking");
    cart.write(0xa001, 0x80);
    cart.write(0x7ffc, 0xfa);
    require(cart.prg(0x8000) == 4 && cart.prg(0xe000) == 7, "334 uses D1-D2 for the mirrored 32 KiB latch");
    cart.write(0x6001, 6);
    cart.write(0x6002, 6);
    require(cart.prg(0x8000) == 4 && !cart.peek_cpu(0x6000).mask, "334 only writes PRG at the bank register");
    require(cart.dip_count() == 1 && cart.read_cpu(0x6002, 0xab).resolve(0xab) == 0xaa &&
            cart.set_dip(1) && cart.peek_cpu(0x7102).mask == 1 &&
            cart.read_cpu(0x7102, 0xaa).resolve(0xaa) == 0xab && !cart.peek_cpu(0x6003).mask,
            "334 exposes only the jumper bit at the DIP register");
    for (const auto protection : {0, 0xc0}) {
        cart.write(0xa001, protection);
        cart.write(0x6000, 6);
        require(cart.prg(0x8000) == 4 && !cart.peek_cpu(0x6002).mask,
                "334 gates both the latch and jumper via MMC3 WRAM protection");
    }
    cart.write(0xa001, 0x80);
    cart.write(0x6000, 6);
    require(cart.prg(0x8000) == 12 && cart.chr(0x1000) == 0x16, "334 switches PRG without changing CHR");
    cart.write(0xa000, 0);
    require(cart.nametable(0x2400) == 0x400, "334 retains MMC3 mirroring");
    pirate_mmc3_outer_irq(cart);
    const auto saved = cart.save();
    cart.power();
    cart.restore(saved);
    require(cart.prg(0x8000) == 12, "334 restores the PRG latch");
}

void bmc_k3006_339() {
    ClassicMmc3Cart cart({.mapper = 339, .prg_size = 0x80000, .chr_size = 0x80000});
    cart.bank(2, 0x85);
    require(cart.prg(0x8000) == 0 && cart.prg(0xc000) == 0 && cart.chr(0x1000) == 0x05, "339 powers up in NROM-128");
    cart.write(0xa001, 0xc0);
    cart.write(0x601d, 0);
    require(cart.prg(0x8000) == 0, "339 protects the outer register via A001");
    cart.write(0xa001, 0x80);
    cart.write(0x601d, 0);
    require(cart.prg(0x8000) == 58 && cart.prg(0xa000) == 59 && cart.prg(0xc000) == 58 &&
            cart.chr(0x1000) == 0x185 && !cart.peek_cpu(0x6000).mask, "339 latches NROM-128 PRG A18..A14 from the address");
    cart.write(0x601e, 0);
    require(cart.prg(0x8000) == 60 && cart.prg(0xe000) == 63, "339 submapper 0 selects NROM-256 on address bits 1-2");
    cart.write(0x6085, 0);
    require(cart.set_dip(0) && cart.peek_cpu(0x8001).value == 10 && cart.set_dip(1) && cart.peek_cpu(0x8000).value == 0,
            "339 replaces PRG A1..A0 with the solder pad");
    cart.write(0x6038, 0);
    cart.bank(6, 0x05);
    cart.bank(7, 0x06);
    require(cart.prg(0x8000) == 53 && cart.prg(0xa000) == 54 && cart.prg(0xc000) == 62 && cart.prg(0xe000) == 63,
            "339 MMC3 mode keeps the outer PRG bank");
    cart.write(0x6000, 0);
    require(cart.prg(0x8000) == 53 && cart.chr(0x1000) == 0x185, "339 locks the outer register in MMC3 mode");
    pirate_mmc3_outer_irq(cart);
    const auto state = cart.save();
    cart.reset();
    require(cart.prg(0x8000) == 0 && cart.chr(0x1000) == 0, "339 reset unlocks and clears the outer register");
    cart.restore(state);
    require(cart.prg(0x8000) == 53 && cart.chr(0x1000) == 0x185, "339 restores the outer register");

    constexpr std::array<std::pair<unsigned, bool>, 5> decodes{{{0, false}, {1, false}, {2, false}, {3, true}, {4, false}}};
    for (const auto& [sub, nrom256] : decodes) {
        ClassicMmc3Cart variant({.mapper = 339, .submapper = sub, .prg_size = 0x80000, .chr_size = 0x80000});
        variant.write(0xa001, 0x80);
        variant.write(0x6008, 0);
        require(variant.prg(0x8000) == 16 && variant.prg(0xc000) == (nrom256 ? 18u : 16u),
                "339 submapper selects its NROM-256 address decode");
    }
    ClassicMmc3Cart sub4({.mapper = 339, .submapper = 4, .prg_size = 0x80000, .chr_size = 0x80000});
    sub4.write(0xa001, 0x80);
    sub4.write(0x6004, 0);
    require(sub4.prg(0x8000) == 8 && sub4.prg(0xc000) == 10, "339 submapper 4 selects NROM-256 on address bit 2");
}

void bmc_gn26_344() {
    ClassicMmc3Cart cart({.mapper = 344, .prg_size = 0x80000, .chr_size = 0x80000, .prg_ram = 7});
    cart.bank(6, 0x2b);
    cart.bank(7, 0x07);
    cart.bank(2, 0x85);
    require(cart.prg(0x8000) == 11 && cart.chr(0x1000) == 0x85, "344 restricts the inner PRG bank to 128 KiB");
    cart.write(0xa001, 0);
    cart.write(0x6003, 0);
    cart.write(0xa001, 0xc0);
    cart.write(0x6003, 0);
    require(cart.prg(0x8000) == 11, "344 requires writable WRAM for the outer register");
    cart.write(0xa001, 0x80);
    cart.write(0x6003, 0);
    require(cart.prg(0x8000) == 59 && cart.chr(0x1000) == 0x185 && !cart.peek_cpu(0x6000).mask,
            "344 selects PRG/CHR A18..A17 and takes CHR A17 from the register");
    cart.write(0x7ff2, 0);
    require(cart.prg(0x8000) == 43 && cart.chr(0x1000) == 0x105, "344 decodes the register through mask E00F");
    cart.write(0x6005, 0);
    require(cart.prg(0x8000) == 26 && cart.prg(0xa000) == 27 && cart.prg(0xc000) == 26 &&
            cart.prg(0xe000) == 27 && cart.chr(0x1000) == 0x85, "344 NROM mode spans register 6 bits 1-3");
    cart.write(0x600d, 0);
    require(cart.peek_cpu(0x8000).mask && cart.set_dip(1) && !cart.peek_cpu(0x8000).mask,
            "344 S bit disables PRG-ROM through the solder pad");
    cart.set_dip(0);
    cart.write(0x6001, 0);
    pirate_mmc3_outer_irq(cart);
    const auto state = cart.save();
    cart.reset();
    require(cart.prg(0x8000) == 0, "344 reset clears the outer register");
    cart.restore(state);
    require(cart.prg(0x8000) == 27 && cart.chr(0x1000) == 0x85, "344 restores the outer register");
}

void bmc_l6in1_345() {
    ClassicMmc3Cart cart({.mapper = 345, .prg_size = 0x80000, .chr_size = 0, .prg_ram = 7, .chr_ram = 7});
    cart.bank(6, 0x05);
    cart.bank(7, 0x06);
    require(cart.prg(0x8000) == 0 && cart.prg(0xe000) == 3, "345 powers up in AxROM mode");
    cart.write(0xa001, 0xc0);
    cart.write(0x6000, 0xc2);
    require(cart.prg(0x8000) == 0, "345 requires writable WRAM for the outer register");
    cart.write(0xa001, 0x80);
    cart.write(0x7fff, 0xc2);
    cart.write(0xa000, 0);
    require(cart.prg(0x8000) == 56 && cart.prg(0xe000) == 59 && cart.nametable(0x2400) == 0x400 &&
            !cart.peek_cpu(0x6000).mask, "345 AxROM mode selects a 32 KiB bank with MMC3 mirroring");
    cart.write(0x6000, 0xb4);
    require(cart.prg(0x8000) == 37 && cart.prg(0xa000) == 38 && cart.prg(0xc000) == 46 && cart.prg(0xe000) == 47 &&
            cart.nametable(0x2000) == 0x400 && cart.nametable(0x2800) == 0x400,
            "345 MMC3 mode keeps the outer bank and selects the upper CIRAM page");
    cart.write(0x6000, 0xa4);
    require(cart.nametable(0x2400) == 0 && cart.nametable(0x2c00) == 0, "345 selects the lower CIRAM page");
    cart.bank(0, 2);
    cart.write_chr(0x0000, 0x5a);
    cart.bank(1, 2);
    require(cart.read_chr(0x0800) == 0x5a, "345 banks 8 KiB of CHR-RAM through the MMC3");
    pirate_mmc3_outer_irq(cart);
    const auto state = cart.save();
    cart.write(0x6000, 0);
    cart.restore(state);
    require(cart.prg(0x8000) == 37 && cart.nametable(0x2400) == 0, "345 restores the outer register");
}

void bmc_830118c_348() {
    ClassicMmc3Cart cart({.mapper = 348, .prg_size = 0x80000, .chr_size = 0x80000, .prg_ram = 7});
    cart.bank(6, 0x0f);
    cart.bank(7, 6);
    cart.bank(2, 0x42);
    require(cart.prg(0x8000) == 15 && cart.chr(0x1000) == 0x42, "348 starts in MMC3 mode");
    cart.write(0xa001, 0);
    cart.write(0x6800, 0x0c);
    cart.write(0xa001, 0xc0);
    cart.write(0x6800, 0x0c);
    require(cart.prg(0x8000) == 15, "348 protects the outer register via A001");
    cart.write(0xa001, 0x80);
    cart.write(0x6800, 0x04);
    require(cart.prg(0x8000) == 31 && cart.prg(0xc000) == 30 && cart.chr(0x1000) == 0xc2,
            "348 replaces PRG/CHR A17-A18");
    cart.write(0x7fff, 0x0c);
    require(cart.prg(0x8000) == 61 && cart.prg(0xa000) == 52 && cart.prg(0xc000) == 63 && cart.prg(0xe000) == 54 &&
            cart.chr(0x1000) == 0x1c2 && !cart.peek_cpu(0x6000).mask, "348 outer bank 3 selects GNROM-like PRG");
    cart.write(0x8000, 0x40);
    require(cart.prg(0x8000) == 60 && cart.prg(0xc000) == 62, "348 GNROM-like mode follows the MMC3 PRG swap");
    pirate_mmc3_outer_irq(cart);
    const auto state = cart.save();
    cart.reset();
    require(cart.prg(0x8000) == 0 && cart.chr(0x1000) == 0, "348 reset clears the outer register");
    cart.restore(state);
    require(cart.prg(0xe000) == 54 && cart.chr(0x1000) == 0x1c2, "348 restores the outer register");
}

void bmc_810305c_353() {
    ClassicMmc3Cart cart({.mapper = 353, .prg_size = 0x100000, .chr_size = 0x80000, .prg_ram = 7, .chr_ram = 7});
    cart.bank(6, 0x25);
    cart.bank(7, 0x26);
    cart.bank(0, 0x80);
    cart.bank(1, 0x00);
    cart.bank(2, 0x05);
    cart.write(0xa000, 1);
    require(cart.prg(0x8000) == 5 && cart.prg(0xc000) == 30 && cart.chr(0x1000) == 5,
            "353 outer bank 0 selects 256 KiB PRG");
    require(cart.nametable(0x2000) == 0x400 && cart.nametable(0x2400) == 0x400 && cart.nametable(0x2800) == 0,
            "353 outer bank 0 mirrors from CHR A17");
    cart.write(0xa080, 0);
    require(cart.prg(0x8000) == 37 && cart.chr(0x1000) == 0x85 && cart.nametable(0x2400) == 0 &&
            cart.nametable(0x2800) == 0x400, "353 outer bank 1 restores MMC3 mirroring");
    cart.write(0xc080, 0);
    require(cart.prg(0x8000) == 85 && cart.prg(0xe000) == 95, "353 outer bank 2 takes PRG A17 from CHR A17");
    cart.write_chr(0x1000, 0xa5);
    require(cart.read_chr(0x1000) == 0xa5 && cart.read_chr(0x0000) != 0xa5,
            "353 outer bank 2 maps unbanked CHR-RAM while CHR A17 is high");
    cart.bank(0, 0x00);
    require(cart.prg(0x8000) == 69 && cart.chr(0x1000) == 0x105, "353 outer bank 2 returns to CHR-ROM");
    cart.write(0xe080, 0);
    require(cart.prg(0x8000) == 101 && cart.prg(0xa000) == 102 && cart.prg(0xc000) == 117 &&
            cart.prg(0xe000) == 118, "353 outer bank 3 splits the 128 KiB halves on CPU A14");
    cart.write(0x8000, 0x40);
    require(cart.prg(0x8000) == 110 && cart.prg(0xc000) == 117 && cart.prg(0xe000) == 118,
            "353 outer bank 3 keeps R6/R7 in the second half under PRG inversion");
    cart.write(0x8000, 0);
    cart.bank(0, 0x80);
    require(cart.prg(0x8000) == 101 && cart.prg(0xc000) == 126, "353 outer bank 3 restores MMC3 PRG with CHR A17 high");
    pirate_mmc3_outer_irq(cart);
    const auto state = cart.save();
    cart.reset();
    require(cart.prg(0x8000) == 0 && cart.chr(0x1000) == 0, "353 reset returns to outer bank 0");
    cart.restore(state);
    require(cart.prg(0xc000) == 126 && cart.chr(0x1000) == 0x185, "353 restores the outer register");
}

void bmc_810431c_457() {
    ClassicMmc3Cart cart({.mapper = 457, .prg_size = 0x100000, .chr_size = 0x100000, .prg_ram = 7});
    cart.bank(6, 0x19);
    cart.bank(2, 0x85);
    cart.write(0x6000, 5);
    cart.write(0xa001, 0xc0);
    cart.write(0x7fff, 5);
    require(cart.prg(0x8000) == 9 && cart.chr(0x1000) == 5, "457 overlay starts disabled and honors WRAM protection");
    cart.write(0xa001, 0x80);
    cart.write(0x7fff, 5);
    require(cart.prg(0x8000) == 0x59 && cart.prg(0xe000) == 0x5f &&
            cart.chr(0x1000) == 0x285 && !cart.peek_cpu(0x7fff).mask, "457 selects 128 KiB PRG and CHR blocks");
    cart.write(0x7fff, 0x0d);
    require(cart.prg(0xe000) == 0x5f && cart.chr(0x1000) == 0x285, "457 selects aligned 256 KiB blocks");
    cart.bank(6, 9);
    cart.bank(2, 5);
    require(cart.prg(0x8000) == 0x49 && cart.chr(0x1000) == 0x205, "457 uses the extra inner PRG/CHR bits in 256 KiB mode");
    pirate_mmc3_outer_irq(cart);
    const auto state = cart.save();
    cart.reset();
    require(cart.prg(0xe000) == 0x0f && cart.chr(0x1000) == 0, "457 resets the outer and MMC3 registers");
    cart.restore(state);
    require(cart.prg(0x8000) == 0x49 && cart.chr(0x1000) == 0x205, "457 restores the active outer block");
}

void k3102_458(unsigned submapper) {
    ClassicMmc3Cart cart({.mapper = 458, .submapper = submapper, .prg_size = 0x40000, .chr_size = 0x100000, .prg_ram = 7});
    const unsigned nrom256 = submapper == 1 ? 0x08 : 0x10;
    const unsigned padded = submapper == 1 ? 0x80 : 0x20;
    cart.bank(6, 0x3f);
    cart.bank(2, 0x92);
    cart.write(0x7f03, 0xff);
    require(cart.prg(0x8000) == 0 && cart.chr(0x1000) == 0x12, "458 ignores PRG bank registers and requires WRAM enable");
    cart.write(0xa001, 0x80);
    cart.write(0x7f03, 0xff);
    require(cart.prg(0x8000) == 6 && cart.prg(0xc000) == 6 && !cart.peek_cpu(0x7000).mask,
            "458 captures the address and mirrors 16 KiB PRG without exposing WRAM");
    cart.write(0x7f03 | nrom256, 0);
    require(cart.prg(0x8000) == (submapper ? 20u : 4u) && cart.prg(0xc000) == (submapper ? 22u : 6u) &&
            cart.chr(0x1000) == (submapper ? 0x92u : 0x112u), "458 selects NROM-256 and the CHR block");
    require(cart.dip_count() == 5 && cart.set_dip(0x11), "458 supplies five solder pad bits");
    cart.write(0x7f03 | padded, 0);
    require(cart.peek_cpu(0x8000).value == 6 && cart.read_cpu(0xc001).value == 6,
            "458 replaces all five low PRG address bits on reads and peeks");
    cart.set_dip(1);
    require(cart.peek_cpu(0x8000).value == 0 && cart.peek_cpu(0x8001).value == 0,
            "458 reads both CPU addresses from the solder pad-selected byte");
    cart.write(0xa000, 0);
    require(cart.nametable(0x2400) == 0x400, "458 retains MMC3 mirroring");
    pirate_mmc3_outer_irq(cart);
    cart.reset();
    require(cart.prg(0xc000) == 0 && cart.chr(0x1000) == 0, "458 clears both latches on reset");
}

void k3101_460() {
    ClassicMmc3Cart cart({.mapper = 460, .prg_size = 0x80000, .chr_size = 0x80000});
    cart.bank(6, 5);
    cart.bank(7, 3);
    cart.bank(1, 0x22);
    cart.bank(5, 0x91);
    cart.write_chr(0x0800, 0x5a);
    require(cart.prg(0xe000) == 15 && cart.read_chr(0x0800) == 0x5a, "460 starts in MMC3 PRG and flat CHR RAM modes");
    cart.write(0xa001, 0x80);
    cart.write(0x7f15, 0xff);
    require(cart.prg(0x8000) == 21 && cart.prg(0xe000) == 31 &&
            cart.chr(0x0800) == 0x46 && cart.chr(0x1800) == 0x122,
            "460 decodes mapper 197.2 CHR ROM wiring and does not enter NROM for bit 4 alone");
    cart.write_chr(0x0800, 0x75);
    require(cart.chr(0x0800) == 0x46, "460 CHR ROM is read-only");
    cart.write(0x7f25, 0);
    require(cart.prg(0x8000) == 21 && cart.prg(0xc000) == 21 &&
            cart.prg(0xa000) == 19 && cart.prg(0xe000) == 19, "460 NROM-128 holds MMC3 A14 low");
    cart.write(0x7f35, 0);
    require(cart.prg(0x8000) == 21 && cart.prg(0xc000) == 23 &&
            cart.prg(0xa000) == 17 && cart.prg(0xe000) == 19, "460 NROM-256 routes CPU A14 to PRG ROM");
    pirate_mmc3_outer_irq(cart);
    cart.write(0x7fb5, 0);
    require(cart.peek_cpu(0x8000).mask == 0xff && cart.set_dip(1) &&
            !cart.peek_cpu(0x8000).mask && !cart.read_cpu(0xe000).mask, "460 disables PRG ROM only when its pad is connected");
    cart.write(0x7f01, 0);
    require(cart.peek_cpu(0x8000).mask == 0xff && cart.read_chr(0x0800) == 0x5a,
            "460 returns to CHR RAM without changing its contents");
    cart.reset();
    require(cart.prg(0xe000) == 15 && cart.read_chr(0x0800) == 0x5a, "460 reset returns to the menu while preserving RAM");
}

void bmc_47_2_467() {
    ClassicMmc3Cart cart({.mapper = 467, .prg_size = 0x100000, .chr_size = 0x100000});
    cart.bank(0xc6, 0x0b);
    cart.bank(0x82, 0x26);
    cart.write(0xa000, 1);
    require(cart.prg(0xc000) == 0 && cart.chr(0x1000) == 0x4c && cart.nametable(0x2400) == 0x400,
            "467 starts in NROM-128, ignoring MMC3 mirroring and inversion bits");
    cart.write(0x9fff, 0x95);
    require(cart.prg(0x8000) == 42 && cart.prg(0xc000) == 42 && cart.nametable(0x2400) == 0,
            "467 changes the mirrored NROM bank and mirroring through the outer register");
    cart.write(0x9000, 0x2a);
    require(cart.prg(0x8000) == 0x57 && cart.prg(0xc000) == 0x56 &&
            cart.chr(0x1400) == 0x4d, "467 uses narrow MMC3 PRG and 8 KiB CHR address wiring");
    cart.write(0x9000, 0x6a);
    require(cart.prg(0x8000) == 0x5b && cart.prg(0xc000) == 0x5e &&
            cart.chr(0x1400) == 0x24d, "467 selects wide MMC3 PRG and 2 KiB CHR banks with CHR A19 set");
    pirate_mmc3_outer_irq(cart);
    cart.reset();
    require(cart.prg(0xc000) == 0 && cart.nametable(0x2400) == 0x400, "467 warm reset selects the menu");
}

void hengge_fk206_jg() {
    ClassicMmc3Cart cart({.mapper = 472, .prg_size = 0x200000, .chr_size = 0x200000});
    require(!nespole::nes::find_mapper({472, 1}), "472 has no assigned submappers");
    require(cart.prg(0xa000) == 1 && cart.prg(0xe000) == 0x0f && cart.chr(0x1000) == 4 &&
            cart.peek_cpu(0x6000).mask == 0xff && cart.prg(0x6000) == 0,
            "472 powers on in the menu with DIP readback");

    cart.bank(6, 0x1c);
    cart.bank(2, 0xa5);
    cart.write(0x6000, 0x90);
    require(cart.prg(0x8000) == 0x9c && cart.prg(0xe000) == 0x9f && cart.chr(0x1000) == 0x4a5,
            "472 selects a 128 KiB PRG and 256 KiB CHR window with A001 bit 7 clear");
    cart.write(0xbfff, 0xc0);
    cart.write(0x7fff, 0x3f);
    require(cart.prg(0xe000) == 0x9f && cart.chr(0x1000) == 0x4a5, "472 honors MMC3 write protection");
    require(cart.set_dip(0xa5) && cart.read_cpu(0x6000).resolve(0x5a) == 0xa5 &&
            cart.peek_cpu(0x7fff).resolve(0x5a) == 0xa5, "472 reads DIP, not the outer latch or RAM, when protected");
    cart.write(0xa001, 0x80);
    cart.write(0x7fff, 0x3f);
    require(cart.prg(0x8000) == 0x3c && cart.prg(0xe000) == 0x3f && cart.chr(0x1000) == 0x1a5,
            "472 can rewrite an outer bank with D7 set and narrows CHR when D5 is set");
    const auto state = cart.save();

    cart.write(0xa001, 0x40);
    cart.reset();
    require(cart.prg(0x8000) == 0x0c && cart.prg(0xe000) == 0x0f && cart.chr(0x1000) == 0xa5,
            "472 warm reset clears only the outer latch");
    cart.write(0x6000, 0x30);
    require(cart.prg(0xe000) == 0x0f, "472 warm reset preserves write protection");
    cart.restore(state);
    require(cart.prg(0xe000) == 0x3f && cart.chr(0x1000) == 0x1a5, "472 restores the outer latch");
    cart.power();
    require(cart.prg(0x8000) == 0 && cart.prg(0xe000) == 0x0f && cart.chr(0x1000) == 4,
            "472 power clears both the MMC3 registers and the outer latch");
    pirate_mmc3_outer_irq(cart);
}

void kj01a18_473() {
    ClassicMmc3Cart cart({.mapper = 473, .prg_size = 0x400000, .chr_size = 0x40000, .prg_ram = 7});
    require(cart.prg(0x8000) == 0x3f && cart.prg(0xe000) == 0x3f && !cart.peek_cpu(0x6000).mask,
            "473 boots with all PRG windows pointing at bank 0x3f and WRAM disabled");
    cart.write(0xa001, 0x80);
    cart.write(0x6000, 0xab);
    cart.bank(6, 0xd2);
    cart.bank(2, 0x52);
    cart.write(0x4801, 0x93);
    cart.write(0x4802, 0x11);
    cart.write(0x4fff, 0xe3);
    require(cart.chr(0) == 0x18 && cart.chr(0x1000) == 0x1c && cart.prg(0x8000) == 0x3f,
            "473 switches the flat CHR bank independently of the startup PRG mode");
    cart.write(0x4800, 0xa3);
    require(cart.prg(0x8000) == 0x192 && cart.prg(0xe000) == 0x19f && cart.chr(0x1000) == 0x52,
            "473 switches to MMC3 PRG/CHR with an aligned 128 KiB outer PRG bank");
    cart.write(0x4800, 0xa7);
    require(cart.prg(0x8000) == 0x1d2 && cart.prg(0xe000) == 0x1ff,
            "473 uses the full eight-bit MMC3 PRG registers in 2 MiB mode");
    pirate_mmc3_outer_irq(cart);
    cart.write(0x4800, 0xe7);
    cart.bank(6, 0);
    cart.write(0xa001, 0);
    cart.write(0xe001, 0);
    for (unsigned edge = 0; edge < 2; ++edge) {
        using namespace nespole::nes;
        cart.ppu_bus({0, PpuBusPhase::Address, PpuFetch::None, 0, 0, 0});
        for (unsigned cycle = 0; cycle < 3; ++cycle) cart.clock_m2(cycle);
        cart.ppu_bus({0x1000, PpuBusPhase::Address, PpuFetch::None, 0, 0, 0});
    }
    require(cart.prg(0x8000) == 0x1d2 && cart.peek_cpu(0x6000).value == 0xab && !cart.irq(),
            "473 locks MMC3 banking, WRAM control, and IRQ writes without hiding existing WRAM");
    const auto state = cart.save();
    cart.write(0x4802, 0);
    require(cart.prg(0x8000) == 0xd2, "473 MMC3 lock does not lock the outer registers");
    cart.reset();
    require(cart.prg(0xe000) == 0x3f && cart.chr(0) == 0 && !cart.peek_cpu(0x6000).mask,
            "473 reset re-enters startup mode and clears the lock");
    cart.restore(state);
    cart.bank(6, 5);
    require(cart.prg(0x8000) == 0x1d2, "473 restores the outer registers and their MMC3 lock");
    cart.write(0x4800, 0xa7);
    cart.bank(6, 5);
    require(cart.prg(0x8000) == 0x105, "473 the outer register can unlock MMC3 writes");
}

void hik_4() {
    ClassicMmc3Cart cart({.mapper = 49, .prg_size = 0x80000, .chr_size = 0x80000, .prg_ram = 7});
    cart.bank(0x46, 0x39);
    cart.bank(0x82, 0x94);
    cart.write(0xa001, 0);
    cart.write(0x6000, 0xb0);
    cart.write(0xa001, 0xc0);
    cart.write(0x6000, 0xb0);
    require(cart.prg(0x8000) == 0 && cart.prg(0xe000) == 3 && cart.chr(0) == 0x14,
            "Mapper 49 only latches while WRAM is enabled and writable");
    cart.write(0xa001, 0x80);
    cart.write(0x7fff, 0xb0);
    require(cart.prg(0x8000) == 12 && cart.prg(0xe000) == 15 && cart.chr(0) == 276 &&
            !cart.peek_cpu(0x7fff).mask, "Mapper 49 selects NROM-32 and an independent CHR block with no WRAM");
    cart.write(0x6000, 0xb1);
    cart.write(0x8000, 0xc0);
    require(cart.prg(0x8000) == 46 && cart.prg(0xc000) == 41 && cart.prg(0xe000) == 47 && cart.chr(0) == 276,
            "Mapper 49 MMC3 mode maps its fixed and switchable pages in the selected block");
    const auto state = cart.save();
    cart.reset();
    require(cart.prg(0xe000) == 3, "Mapper 49 resets to NROM-32 mode");
    cart.restore(state);
    require(cart.prg(0xc000) == 41, "Mapper 49 restores both outer PRG mode and bank");
}

void realtec_8213() {
    ClassicMmc3Cart cart({.mapper = 52, .prg_size = 0x100000, .chr_size = 0x100000, .prg_ram = 7});
    cart.bank(6, 0x1c);
    cart.bank(2, 0xa5);
    cart.write(0xa001, 0);
    cart.write(0x6000, 0x88);
    cart.write(0xa001, 0xc0);
    cart.write(0x6000, 0x88);
    require(cart.prg(0xe000) == 31 && cart.chr(0x1000) == 0xa5, "Mapper 52 gates its latch with MMC3 WRAM bits");
    cart.write(0xa001, 0x80);
    cart.write(0x6000, 0xb7);
    require(cart.prg(0x8000) == 124 && cart.prg(0xe000) == 127 && cart.chr(0x1000) == 933 &&
            cart.prg(0x6000) == 0, "Mapper 52 selects 256 KiB blocks and consumes the locking write");
    cart.write(0x7fff, 0x5a);
    cart.write(0xa001, 0xc0);
    cart.write(0x7fff, 0xf9);
    require(cart.prg(0x7fff) == 0x5a && cart.chr(0x1000) == 933, "Mapper 52 locked writes reach WRAM only");
    const auto state = cart.save();
    cart.reset();
    cart.write(0xa001, 0x80);
    cart.write(0x7000, 0x59);
    require(cart.prg(0x8000) == 28 && cart.prg(0xe000) == 31 && cart.chr(0x1000) == 165,
            "Mapper 52 reset unlocks writes and allows 128 KiB blocks");
    cart.restore(state);
    require(cart.prg(0x7fff) == 0x5a && cart.prg(0xe000) == 127, "Mapper 52 restores WRAM and lock state");

    for (const unsigned sub : {13, 14}) {
        ClassicMmc3Cart mixed({.mapper = 52, .submapper = sub, .prg_size = 0x100000, .chr_size = 0x100000,
                              .chr_ram = 7});
        mixed.bank(2, 0xa5);
        mixed.write(0x6000, 0x5a);
        require(mixed.prg(0xe000) == 47 && mixed.chr(0x1000) == (sub == 13 ? 165u : 421u),
                "Mapper 52.14 shares PRG A18 with CHR but 52.13 does not");
        mixed.write(0x6000, sub == 13 ? 0x0b : 0x20);
        mixed.write_chr(0x1000, 0x8d);
        mixed.bank(2, 0x15);
        require(mixed.read_chr(0x1000) == 0x8d && mixed.read_chr(0) == 0, "Mapper 52 mixed CHR RAM is unbanked");
        mixed.write(0x6000, 0);
        require(mixed.chr(0x1000) == 0x15, "Mapper 52 selects CHR ROM again");
    }
    ClassicMmc3Cart unpopulated({.mapper = 52, .submapper = 14, .prg_size = 0x100000, .chr_size = 0x100000});
    unpopulated.bank(2, 0x15);
    unpopulated.write(0x6000, 0x22);
    unpopulated.write_chr(0x1000, 0xff);
    require(unpopulated.chr(0x1000) == 277,
            "Mapper 52.14 ignores the CHR RAM bit on a ROM-only board");
}

void jc016() {
    ClassicMmc3Cart cart({.mapper = 205, .prg_size = 0x80000, .chr_size = 0x80000, .format = RomFormat::INes});
    cart.bank(6, 4);
    cart.bank(2, 0x84);
    cart.write(0xa001, 0x40);
    const unsigned prg[]{4, 20, 36, 52};
    const unsigned fixed[]{31, 31, 47, 63};
    const unsigned chr[]{132, 132, 260, 388};
    for (unsigned block = 0; block < 4; ++block) {
        cart.write(0x7fff, 0xfc | block);
        require(cart.prg(0x8000) == prg[block] && cart.prg(0xe000) == fixed[block] &&
                cart.chr(0x1000) == chr[block] && !cart.peek_cpu(0x7fff).mask,
                "Mapper 205 uses an unconditionally writable latch, no WRAM, and the block-specific bank masks");
    }
    require(cart.set_dip(1), "Mapper 205 exposes the JC-016-2 solder pad");
    cart.write(0x6000, 1);
    require(cart.prg(0x8000) == 52 && cart.chr(0x1000) == 388, "Mapper 205 solder pad redirects block 1 to 3");
    const auto state = cart.save();
    cart.reset();
    require(cart.prg(0xe000) == 31, "Mapper 205 resets to block 0");
    cart.restore(state);
    require(cart.prg(0xe000) == 63 && cart.dip_value() == 1, "Mapper 205 restores the latch and solder pad");
}

void reset_txrom() {
    for (unsigned sub = 0; sub <= 4; ++sub) {
        const unsigned prg_bases[][4]{{0, 16, 32, 48}, {0, 32, 64, 96}, {0, 16, 32, 48},
                                     {0, 32, 64, 96}, {0, 32, 48, 64}};
        const unsigned chr_size = sub & 2 ? 256 : 128;
        auto image = make_rom({.mapper = 313, .submapper = sub, .prg_size = 0x100000,
                               .chr_size = 0x100000, .prg_ram = 7});
        for (std::size_t offset = 0; offset < image.chr().size(); offset += 0x400)
            image.chr()[offset + 1] = offset >> 18;
        Runner run(image.bytes);
        const auto chr = [&] { return unsigned(run.ppu(0)) | (unsigned(run.ppu(1)) << 8); };
        for (unsigned game = 0; game < 4; ++game) {
            const unsigned base = prg_bases[sub][game];
            const unsigned last = (sub & 1) || (sub == 4 && game == 0) ? 31 : 15;
            require(run.cpu(0x8000) == base && run.cpu(0xe000) == base + last && chr() == game * chr_size,
                    "Mapper 313 reset advances PRG and CHR according to each submapper's game size");
            run.nes.reset();
        }
        require(run.cpu(0x8000) == 0 && chr() == 0, "Mapper 313 wraps to the first game after four warm resets");
        run.nes.reset();
        const auto state = run.save();
        run.nes.power();
        require(run.cpu(0x8000) == 0 && chr() == 0, "Mapper 313 cold boot selects the first game");
        run.restore(state);
        require(run.cpu(0x8000) == prg_bases[sub][1] && chr() == chr_size, "Mapper 313 restores the reset counter");
    }
    ClassicMmc3Cart cart({.mapper = 313, .submapper = 2, .prg_ram = 7});
    cart.write(0x6000, 0x64);
    cart.write(0xa000, 1);
    require(cart.prg(0x6000) == 0x64 && cart.nametable(0x2400) == 0,
            "Mapper 313.2 keeps standard MMC3 mirroring and WRAM");
    cart.reset();
    require(cart.prg(0x6000) == 0x64, "Mapper 313 warm reset preserves WRAM");

    for (const unsigned mapper : {44, 45, 49, 52, 205, 313}) {
        const auto image = make_rom({.mapper = mapper, .submapper = 15});
        std::string error;
        nespole::nes::Cartridge unsupported;
        require(!unsupported.load(image.bytes, error) && error.ends_with("submapper 15"),
                "Classic MMC3 boards reject unregistered submappers");
    }
}

void namco108(unsigned mapper, unsigned submapper = 0) {
    const bool wide_chr = mapper == 88 || mapper == 154;
    const bool unbanked_prg = submapper == 1;
    const unsigned flags = mapper == 206 && !submapper ? 8 : mapper == 88 ? 1 : 0;
    auto image = make_rom({.mapper = mapper, .submapper = submapper,
                           .prg_size = unbanked_prg ? 0x8000u : 0x20000u,
                           .chr_size = mapper == 76 || wide_chr ? 0x20000u : 0x10000u, .flags = flags});
    Program program;
    program.wait_for(ppu_ready);
    program.store(0x9ffe, 0xc6);
    program.store(0x9fff, 0xd3);
    program.store(0x8000, 7);
    program.store(0x8001, 5);
    constexpr std::uint8_t chr_values[]{0xe3, 0x15, 0xe5, 0xab, 0x1a, 0x1f};
    for (std::uint8_t reg = 0; reg < 6; ++reg) {
        program.store(0x8000, reg);
        program.store(0x8001, chr_values[reg]);
    }
    program.store(0xa001, 0);
    program.store(0xc000, 1);
    program.store(0xc001, 0);
    program.store(0xe001, 0);
    program.ppu_address(0x1000);
    program.ppu_address(0x0000);
    program.ppu_address(0x1000);
    program.store(0x8000, mapper == 76 ? 2 : 0);
    program.store(0xa000, 0x40);
    program.ppu_address(0x2000);
    program.store(0x2007, 0x33);
    program.wait_for(0);
    program.store(0x8001, 6);
    program.store(0x8000, 1);
    program.store(0x8001, 0x21);
    program.store(0xfffe, 0x40);
    program.store(0xffff, 0);
    program.wait_for(1);
    boot(image, program);

    Runner run(image.bytes);
    require(run.nes.debug_write(MemorySpace::Ppu, 0x2000, 0x11), "Seed the first Namco nametable page");
    warm_ppu(run);
    const auto switches = run.cycles(500);
    require(!switches.initial_irq && switches.irq_edges.empty() && !switches.final_irq,
            "MMC3 IRQ register writes and qualified A12 rises do not assert IRQ on DxROM");
    require(run.cpu(0x8000) == (unbanked_prg ? 0 : 3) && run.cpu(0xa000) == (unbanked_prg ? 1 : 5) &&
            run.cpu(0xc000) == (unbanked_prg ? 2 : 14) && run.cpu(0xe000) == (unbanked_prg ? 3 : 15),
            "Namco banks PRG in two 8 KiB windows unless the submapper wires PRG directly");

    const unsigned base = wide_chr ? 64 : 0;
    const std::array<unsigned, 8> chr = mapper == 76 ? std::array<unsigned, 8>{74, 75, 86, 87, 52, 53, 62, 63} :
        std::array<unsigned, 8>{34, 35, 20, 21, base + 37, base + 43, base + 26, base + 31};
    for (unsigned i = 0; i < chr.size(); ++i)
        require(run.ppu(i * 0x400) == chr[i], "Each Namco CHR window selects the expected tagged bank");
    const std::array<unsigned, 4> nametables =
        mapper == 95 ? std::array<unsigned, 4>{0x33, 0x33, 0x11, 0x11} :
        mapper == 154 ? std::array<unsigned, 4>{0x33, 0x33, 0x33, 0x33} :
        flags == 8 ? std::array<unsigned, 4>{0x33, 0, 0, 0} :
        flags == 1 ? std::array<unsigned, 4>{0x33, 0, 0x33, 0} :
        std::array<unsigned, 4>{0x33, 0x33, 0, 0};
    for (unsigned i = 0; i < nametables.size(); ++i)
        require(run.ppu(0x2000 + i * 0x400) == nametables[i], "Namco CIRAM uses the board wiring, not MMC3 mirroring");

    const auto checkpoint = run.save();
    const auto replay = [&] {
        require(run.nes.debug_write(MemorySpace::Wram, 0, 1), "Signal the second Namco register sequence");
        return run.cycles(160);
    };
    const auto trace = replay();
    const auto end = run.save();
    require(run.ppu(0) == (mapper == 76 ? 12 : 6), "An odd write uses the previously selected CHR register");
    if (mapper == 95)
        require(run.ppu(0x2000) == 0x11 && run.ppu(0x2400) == 0x11 &&
                run.ppu(0x2800) == 0x33 && run.ppu(0x2c00) == 0x33,
                "Mapper 95 uses the two CHR A15 outputs independently");
    if (mapper == 154)
        require(run.ppu(0x2000) == 0x11 && run.ppu(0x2c00) == 0x11,
                "Mapper 154 updates single-screen mirroring even on a write at $FFFF");
    run.restore(checkpoint);
    require(run.save() == checkpoint && run.ppu(0) == chr[0] && run.ppu(0x2000) == nametables[0] &&
            replay() == trace && run.save() == end, "Namco snapshot restores banking, mirroring and replay");
}

void namco108_wiring() {
    using namespace nespole::nes;
    std::string error;
    const auto legacy = make_rom({.mapper = 206, .format = RomFormat::INes});
    const auto header = std::get<RomHeader>(parse_rom_header(legacy.bytes));
    auto board = create_mapper(header, error);
    require(bool(board), error);
    board->write_prg(0x8000, 6, 0);
    board->write_prg(0x8001, 0x33, 1);
    require(board->prg_index(0x8000) == 0x6000, "iNES mapper 206 uses the Namco 4-bit PRG register");

    Cartridge cart;
    const auto reversed = make_rom({.mapper = 95});
    const auto loaded = cart.load(reversed.bytes, error);
    require(loaded, error);
    cart.write_cpu(0x8000, 0, 0);
    cart.write_cpu(0x8001, 0x20, 1);
    require(cart.nametable(0x2405) == 0x405 && cart.nametable(0x2805) == 5,
            "Mapper 95 reports reversed horizontal CIRAM offsets");

    const auto small = make_rom({.mapper = 88, .chr_size = 0x10000});
    require(cart.load(small.bytes, error) && cart.read_chr(0x1000) == 0,
            "Mapper 88's forced A16 is unconnected on a 64 KiB CHR ROM");
    const auto unknown = make_rom({.mapper = 206, .submapper = 2});
    require(!cart.load(unknown.bytes, error) && error == "Unsupported NES mapper 206 submapper 2",
            "Undefined mapper 206 submappers do not fall back to DxROM");
}

void namco108_oversized_roms() {
    nespole::nes::Cartridge cart;
    std::string error;
    const auto reject = [&](const RomSpec& spec, std::string_view reason) {
        require(!cart.load(make_rom(spec).bytes, error) && error == "Truncated or unsupported NES ROM layout", reason);
    };
    for (const auto mapper : {76u, 88u, 95u, 154u, 206u}) {
        reject({.mapper = mapper, .prg_size = 0x40000}, "Namco banks cannot address 256 KiB of PRG");
        const bool wide_chr = mapper == 76 || mapper == 88 || mapper == 154;
        reject({.mapper = mapper, .chr_size = wide_chr ? 0x40000u : 0x20000u},
               "Namco rejects CHR beyond the pattern address lines wired by the board");
    }
    reject({.mapper = 206, .submapper = 1, .prg_size = 0x10000}, "Unbanked Namco PRG must be 32 KiB");
    reject({.mapper = 206, .submapper = 1, .chr_size = 0x20000}, "Unbanked PRG does not expand Namco CHR");
    reject({.mapper = 206, .chr_size = 0, .chr_ram = 0xbb}, "Namco cannot address more than 64 KiB of CHR RAM");
}

void waixing_irq(nespole::nes::Cartridge& cart) {
    using namespace nespole::nes;
    const auto bus = [&](std::uint16_t a) { cart.ppu_bus({a, PpuBusPhase::Address, PpuFetch::None, 0, 0, 0}); };
    bus(0x1000);
    cart.write_cpu(0xc000, 0, 0);
    cart.write_cpu(0xc001, 0, 1);
    cart.write_cpu(0xe001, 0, 2);
    bus(0);
    cart.clock_m2(3); cart.clock_m2(4);
    bus(0x1000);
    require(!cart.irq(), "Waixing MMC3 rejects a short A12 pulse");
    bus(0);
    cart.clock_m2(5); cart.clock_m2(6); cart.clock_m2(7);
    bus(0x1000);
    require(cart.irq(), "Waixing MMC3 clocks IRQ on a qualified A12 rise");
    cart.write_cpu(0xe000, 0, 8);
    require(!cart.irq(), "Waixing MMC3 acknowledges IRQ");
}

std::uint8_t waixing_prg(const nespole::nes::Cartridge& cart, std::uint16_t a) {
    return cart.peek_cpu(a).value;
}

void waixing_mixed_chr(unsigned mapper) {
    using namespace nespole::nes;
    const auto ram_first = mapper == 194 ? 0u : mapper == 191 ? 128u : 8u;
    const auto ram_banks = mapper == 192 ? 4u : 2u;
    for (const auto format : {RomFormat::INes, RomFormat::Nes2}) {
        const bool ines2 = format == RomFormat::Nes2;
        const auto image = make_rom({.mapper = mapper, .prg_size = 0x40000, .chr_size = 0x20000,
                                     .format = format, .prg_ram = ines2 ? 7u : 0u,
                                     .chr_ram = ines2 ? (ram_banks == 4 ? 6u : 5u) : 0u});
        Cartridge cart;
        std::string error;
        require(cart.load(image.bytes, error), error);
        const auto write = [&](auto a, auto v) { cart.write_cpu(a, v, 0); };
        const auto set_chr = [&](auto bank) { write(0x8000, 0x82); write(0x8001, bank); };
        write(0x8000, 6); write(0x8001, 5);
        require(cart.peek_cpu(0x8000).value == 5 && cart.peek_cpu(0xe000).value == 31,
                "Waixing board retains switchable and fixed MMC3 PRG banks");
        set_chr(ram_first);
        cart.write_chr(0, 0xb1);
        set_chr(ram_first + ram_banks - 1);
        cart.write_chr(0, 0xb2);
        set_chr(ram_first);
        require(cart.read_chr(0) == 0xb1, "Waixing CHR RAM pages hold independent values");
        set_chr(ram_first + ram_banks - 1);
        require(cart.read_chr(0) == 0xb2, "Waixing CHR selects the last RAM bank");
        set_chr(ram_first + ram_banks);
        if (mapper == 191) {
            require(cart.read_chr(0) == 0xb1, "Mapper 191 mirrors RAM when CHR A17 is high");
            set_chr(7);
        }
        const auto rom_byte = mapper == 191 ? 7 : ram_first + ram_banks;
        cart.write_chr(0, 0xff);
        require(cart.read_chr(0) == rom_byte, "Waixing CHR ROM remains read-only next to CHR RAM");
        write(0x6000, 0x39); write(0xa001, 0xc0); write(0x6000, 0x5c);
        require(cart.peek_cpu(0x6000).value == 0x39, "Mixed-CHR boards retain MMC3 WRAM write protect");
        waixing_irq(cart);
    }
}

void waixing_fs303(unsigned mapper) {
    using namespace nespole::nes;
    for (const auto format : {RomFormat::INes, RomFormat::Nes2}) {
        if (mapper != 195 && format == RomFormat::INes) continue;
        const bool extra_wram = mapper == 195 && format == RomFormat::Nes2;
        const auto image = make_rom({.mapper = mapper, .prg_size = 0x80000, .chr_size = 0x40000, .format = format,
                                     .flags = 2, .prg_ram = extra_wram ? 0x76u : format == RomFormat::Nes2 ? 0x70u : 0u,
                                     .chr_ram = extra_wram ? 9u : 0u});
        Cartridge cart;
        std::string error;
        require(cart.load(image.bytes, error), error);
        const auto write = [&](auto a, auto value) { cart.write_cpu(a, value, 0); };
        const auto bank = [&](auto reg, auto value) { write(0x8000, reg); write(0x8001, value); };
        const auto write_chr = [&](std::uint16_t a, std::uint8_t value) {
            cart.ppu_bus({a, PpuBusPhase::Write, PpuFetch::CpuData, 0, 0, 0});
            cart.write_chr(a, value);
        };
        bank(0x46, 0x27);
        require(waixing_prg(cart, 0x8000) == 0x3e && waixing_prg(cart, 0xc000) == 0x27 &&
                waixing_prg(cart, 0xe000) == 0x3f, "FS303 uses MMC3 inverted PRG banking");

        bank(0, 0x28); bank(1, 0x00);
        write_chr(0, 0x31);
        require(cart.read_chr(0) == 0x31 && cart.read_chr(0x400) == 0, "FS303 powers on with banks $28-$2B in RAM");
        bank(2, 0x82);
        cart.read_ppu({0x1000, PpuBusPhase::Read, PpuFetch::CpuData, 0, 0, 0}, {});
        require(cart.read_chr(0) == 0x31, "Reading a command bank does not change the GAL");
        write_chr(0x1000, 0xfe);
        require(cart.read_chr(0) == 0x28 && cart.read_chr(0x800) == 0x31,
                "GAL $82 selects the same physical RAM at banks $00-$03");
        bank(1, 0x4c); bank(2, 0x88);
        write_chr(0x1000, 0);
        write_chr(0x800, 0x54);
        bank(1, 0x64); bank(2, 0x8a);
        write_chr(0x1000, 0);
        require(cart.read_chr(0x800) == 0x54, "FS303 $88 and $8A share the other 4 KiB of physical RAM");

        bank(0, 0x0a); bank(2, 0xc8);
        write_chr(0x1000, 0);
        write_chr(0, 0x63);
        require(cart.read_chr(0) == 0x63, "FS303 $C8 maps RAM at $0A-$0B, not the FS306 pair");
        Bytes snapshot;
        StateArchive save{&snapshot};
        save.cartridge(cart, StateArchive::Layout::Controls);
        bank(2, 0xd8);
        write_chr(0x1000, 0);
        write_chr(0, 0xff);
        require(cart.read_chr(0) == 0x0a, "FS303 CHR A14 disables RAM when latching the GAL");
        StateArchive load{nullptr, snapshot};
        load.cartridge(cart, StateArchive::Layout::Controls);
        require(load.valid && load.input.empty() && cart.read_chr(0) == 0x63,
                "FS303 saves the GAL state and protects ROM and hidden RAM from writes");

        write(0x4fff, 0x33); write(0x5000, 0x44); write(0x5fff, 0x55);
        write(0x6000, 0x66); write(0x7fff, 0x77);
        require(!cart.peek_cpu(0x4fff).mask && waixing_prg(cart, 0x6000) == 0x66 &&
                waixing_prg(cart, 0x7fff) == 0x77, "FS303 main WRAM covers exactly $6000-$7FFF");
        write(0xa001, 0xc0); write(0x6000, 0xaa);
        require(waixing_prg(cart, 0x6000) == 0x66, "FS303 honors MMC3 WRAM write protect");
        write(0xa001, 0);
        require(!cart.peek_cpu(0x6000).mask &&
                (extra_wram ? waixing_prg(cart, 0x5000) == 0x44 && waixing_prg(cart, 0x5fff) == 0x55 :
                              !cart.peek_cpu(0x5000).mask && !cart.peek_cpu(0x5fff).mask),
                "Only the FS303 variant with declared extra WRAM maps $5000-$5FFF independently");
        waixing_irq(cart);
    }
}

void waixing_fs303_legacy_wram() {
    using namespace nespole::nes;
    auto image = make_rom({.mapper = 195, .prg_size = 0x80000, .chr_size = 0x40000,
                           .format = RomFormat::INes, .flags = 2});
    // CRC32 suffixes identify God Slayer without embedding game data.
    constexpr std::array<std::uint8_t, 4> suffixes[]{{0x5b, 0x55, 0x1f, 0x14}, {0x6d, 0x8c, 0xe2, 0x38}};
    for (auto suffix : suffixes) {
        std::ranges::copy(suffix, image.prg().end() - suffix.size());
        Cartridge cart;
        std::string error;
        require(cart.load(image.bytes, error), error);
        cart.write_cpu(0x5000, 0x12, 0); cart.write_cpu(0x5fff, 0x34, 0);
        cart.write_cpu(0x6000, 0x56, 0); cart.write_cpu(0xa001, 0, 0);
        require(waixing_prg(cart, 0x5000) == 0x12 && waixing_prg(cart, 0x5fff) == 0x34 &&
                !cart.peek_cpu(0x4fff).mask && !cart.peek_cpu(0x6000).mask,
                "Legacy God Slayer has a separate $5000-$5FFF WRAM chip, independent of the MMC3 gate");
        cart.write_cpu(0xa001, 0x80, 0);
        require(waixing_prg(cart, 0x6000) == 0x56, "Extra WRAM does not alias the base WRAM");
    }
    image.bytes[7] |= 0x08;
    image.bytes[10] = 0x70;
    Cartridge cart;
    std::string error;
    require(cart.load(image.bytes, error) && !cart.peek_cpu(0x5000).mask,
            "An explicit NES 2.0 RAM layout takes precedence over the legacy CRC fallback");
}

void waixing_fs303_patched_tsubasa() {
    using namespace nespole::nes;
    auto image = make_rom({.mapper = 195, .prg_size = 0x80000, .chr_size = 0x40000,
                           .format = RomFormat::INes});
    constexpr std::uint8_t patch[]{0x60, 0xea, 0xea, 0xea};
    std::ranges::copy(patch, image.bytes.begin() + 0x41cc);
    Cartridge cart;
    std::string error;
    require(cart.load(image.bytes, error), error);
    const auto bank = [&](auto reg, auto value) { cart.write_cpu(0x8000, reg, 0); cart.write_cpu(0x8001, value, 0); };
    const auto gal_write = [&](std::uint16_t a) {
        cart.ppu_bus({a, PpuBusPhase::Write, PpuFetch::CpuData, 0, 0, 0});
        cart.write_chr(a, 0);
    };
    bank(0, 2); bank(1, 0x28);
    cart.write_chr(0x400, 0x67); cart.write_chr(0x800, 0x78);
    require(cart.read_chr(0x400) == 0x67 && cart.read_chr(0x800) == 0x28,
            "Patched Captain Tsubasa II can upload tiles to CHR banks $00-$03 at power-on");
    bank(2, 0x80);
    gal_write(0x1000);
    require(cart.read_chr(0x400) == 3, "The compatibility default does not disable GAL commands");
    cart.power();
    bank(0, 2);
    require(cart.read_chr(0x400) == 0x67, "Hard power reapplies the patched dump's GAL default");
}

void waixing_f003() {
    using namespace nespole::nes;
    const auto image = make_rom({.mapper = 245, .prg_size = 0x100000, .chr_size = 0, .flags = 2,
                                 .prg_ram = 0x70, .chr_ram = 7});
    Cartridge cart;
    std::string error;
    require(cart.load(image.bytes, error), error);
    const auto write = [&](auto a, auto value) { cart.write_cpu(a, value, 0); };
    const auto bank = [&](auto reg, auto value) { write(0x8000, reg); write(0x8001, value); };
    cart.write_chr(0x0000, 0xa3); cart.write_chr(0x1000, 0xa4);
    bank(6, 5); bank(7, 6);
    bank(0, 0); bank(1, 2);
    require(cart.read_chr(0x1000) == 0xa4 && cart.read_chr(0) == 0xa3 && waixing_prg(cart, 0xe000) == 63,
            "F003 CHR-RAM sees direct PPU A12; MMC3 R0 selects the lower PRG half");
    cart.read_chr(0x1800);
    require(waixing_prg(cart, 0x8000) == 69 && waixing_prg(cart, 0xa000) == 70 &&
            waixing_prg(cart, 0xc000) == 126 && waixing_prg(cart, 0xe000) == 127,
            "F003 ignores PPU A12 when selecting R1 and drives A19 for all four PRG slots");
    bank(0xc2, 2); bank(0xc3, 0); bank(0xc4, 2); bank(0xc5, 0);
    for (unsigned slot = 0; slot < 4; ++slot) {
        cart.read_chr(0x1000 + slot * 0x400);
        const auto outer = slot % 2 ? 0 : 64;
        require(waixing_prg(cart, 0x8000) == outer + 62 && waixing_prg(cart, 0xc000) == outer + 5,
                "F003 CHR inversion chooses R2-R5 and PRG inversion preserves the selected half");
    }
    write(0x7fff, 0x45); write(0xa001, 0xc0); write(0x7fff, 0x56);
    require(waixing_prg(cart, 0x7fff) == 0x45 && !cart.peek_cpu(0x5fff).mask, "F003 protects 8 KiB WRAM");
    write(0xa001, 0);
    require(!cart.peek_cpu(0x7fff).mask, "F003 can disable WRAM");
    write(0xc000, 0); write(0xc001, 0); write(0xe001, 0);
    for (unsigned cycle = 0; cycle < 4; ++cycle) cart.clock_m2(cycle);
    cart.ppu_bus({0x1000, PpuBusPhase::Read, PpuFetch::CpuData, 0, 0, 0});
    require(!cart.irq(), "F003 grounded MMC3 A12 does not clock the scanline IRQ");
}

void waixing_191_multicart() {
    using namespace nespole::nes;
    for (const auto format : {RomFormat::INes, RomFormat::Nes2}) {
        const bool ines2 = format == RomFormat::Nes2;
        const auto image = make_rom({.mapper = 191, .submapper = ines2 ? 1u : 0u, .prg_size = 0x40000,
                                     .chr_size = 0x40000, .format = format, .chr_ram = ines2 ? 5u : 0u});
        Cartridge cart;
        std::string error;
        require(cart.load(image.bytes, error), error);
        require(waixing_prg(cart, 0xc000) == 0x18 && waixing_prg(cart, 0xe000) == 0x19 && cart.read_chr(0) == 0x80,
                "Mapper 191 multicart boots in the menu PRG and CHR region");
        cart.write_cpu(0x92ab, 3, 0);
        require(waixing_prg(cart, 0xe000) == 0x19, "Mapper 191 rejects a neighboring outer address");
        cart.write_cpu(0x92aa, 3, 1);
        cart.write_cpu(0x8001, 0x80, 2);
        cart.write_chr(0, 0x93);
        require(waixing_prg(cart, 0xc000) == 0x1e && waixing_prg(cart, 0xe000) == 0x1f && cart.read_chr(0) == 0x93,
                "Mapper 191 program mode moves the fixed PRG banks and re-enables mixed CHR");
    }
}

void waixing_tnrom(unsigned mapper) {
    using namespace nespole::nes;
    const bool fs309 = mapper == 199;
    const auto image = make_rom({.mapper = mapper, .prg_size = fs309 ? 0x100000u : 0xa0000u, .chr_size = 0,
                                 .flags = 2, .prg_ram = fs309 ? 0x90u : 0x76u, .chr_ram = 7});
    Cartridge cart;
    std::string error;
    require(cart.load(image.bytes, error), error);
    const auto write = [&](auto a, auto v) { cart.write_cpu(a, v, 0); };
    const auto last = fs309 ? 0x7f : 0x4f;
    require(waixing_prg(cart, 0xc000) == last - 1 && waixing_prg(cart, 0xe000) == last,
            "Waixing TNROM fixed banks use the end of the correct PRG chip");
    write(0x8000, 0x46); write(0x8001, 0x65);
    require(waixing_prg(cart, 0x8000) == last - 1 && waixing_prg(cart, 0xc000) == (fs309 ? 0x65 : 0x45),
            "Waixing TNROM retains high PRG bits and supports MMC3 inversion");
    cart.write_chr(0x1000, 0x6c);
    write(0x8000, 2); write(0x8001, 4);
    require(cart.read_chr(0x1000) == (fs309 ? 0x6c : 0),
            "FS309 ignores CHR banks whereas TNROM-640 banks its CHR RAM");
    write(0x5000, 0x4d); write(0x6000, 0x8d);
    write(0xa001, 0);
    require(cart.peek_cpu(0x5000).value == 0x4d && cart.peek_cpu(0x6000).mask == 0,
            "Waixing TNROM keeps the extra 4 KiB accessible independently of MMC3 WRAM");
    write(0xa001, 0x80);
    require(cart.peek_cpu(0x6000).value == 0x8d, "Waixing TNROM WRAM windows do not alias");
    Runner run(image.bytes);
    const auto saved = run.nes.battery_ram();
    require(saved.size() == (fs309 ? 0x8000u : 0x2000u), "Only the PCB's battery-backed WRAM is exported");
    waixing_irq(cart);
}

void waixing_8025_legacy_fk23c() {
    using namespace nespole::nes;
    for (const auto format : {RomFormat::INes, RomFormat::Nes2}) {
        const auto image = make_rom({.mapper = 176, .prg_size = 0x100000, .chr_size = 0x100000, .format = format});
        Cartridge cart;
        std::string error;
        require(cart.load(image.bytes, error), error);
        require(waixing_prg(cart, 0xfffc) == (format == RomFormat::INes ? 0x7f : 0x3f),
                "Legacy 1 MiB/1 MiB FK23C takes its reset vector from the second 512 KiB, unlike explicit 176.0");
    }

    const auto image = make_rom({.mapper = 176, .prg_size = 0x40000, .chr_size = 0x20000, .format = RomFormat::INes});
    Cartridge cart;
    std::string error;
    require(cart.load(image.bytes, error), error);
    cart.write_cpu(0x5013, 2, 0);
    cart.write_cpu(0x8000, 9, 1);
    cart.write_cpu(0x8001, 3, 2);
    require(waixing_prg(cart, 0xe000) == 3, "Legacy 256 KiB/128 KiB FK23C enables extended MMC3 banking");
}

void waixing_8025(unsigned sub) {
    using namespace nespole::nes;
    auto image = make_rom({.mapper = 176, .submapper = sub, .prg_size = 0x400000,
                           .chr_size = sub == 5 ? 0u : 0x400000u,
                           .prg_ram = sub == 2 ? 9u : 7u, .chr_ram = sub == 5 ? 11u : 7u});
    image.prg()[0x1ff * 0x2000] = 0x6a;
    image.prg()[0x105 * 0x2000] = 0x59;
    if (sub != 5) image.chr()[0x200000] = 0x9c;
    Cartridge cart;
    std::string error;
    require(cart.load(image.bytes, error), error);
    const auto write = [&](auto a, auto v) { cart.write_cpu(a, v, 0); };
    const auto prg = [&](auto a) { return waixing_prg(cart, a); };
    const auto bank = [&](auto reg, auto value) { write(0x8000, reg); write(0x8001, value); };
    require(prg(0x8000) == 0 && prg(0xa000) == 1 &&
            prg(0xe000) == (sub == 1 || sub == 3 ? 0xff : 0x3f),
            "8025 reset banks reflect the PCB's PRG width");
    bank(6, 5); write(0x9fff, 9);
    require(prg(0x8000) == 5, "8025 has an E003 MMC3 register decode");
    write(0x5000, 4);
    require(prg(0x8000) == 5, "8025 ignores outer writes without the solder-pad bit");
    write(0x5011, 3); write(0x5010, 3);
    require(prg(0x8000) == 6 && prg(0xe000) == 7, "8025 supports 16 KiB NROM");
    write(0x5010, 4);
    require(prg(0x8000) == 4 && prg(0xe000) == 7, "8025 supports 32 KiB NROM");
    write(0x5010, 5); write(0x8000, 3);
    require(prg(0x8000) == 6 && prg(0xe000) == 15, "8025 supports UNROM banking");
    write(0x5010, 0); write(0x5011, 0);

    switch (sub) {
    case 0:
        write(0x5010, 0x20); cart.write_chr(0, 0x74);
        write(0x5010, 0); require(cart.read_chr(0) == 0, "SFC-12B disables CHR RAM");
        write(0x5010, 0x20); require(cart.read_chr(0) == 0x74, "SFC-12B selects CHR RAM");
        break;
    case 1:
        write(0x5010, 0x40); write(0x8000, 2);
        require(cart.read_chr(0) == 16 && cart.read_chr(0x1c00) == 23, "FK23C CNROM selects an 8 KiB CHR bank");
        write(0x5010, 0x60);
        require(cart.read_chr(0x1c00) == 7, "FK23C bit 5 disables the CNROM latch");
        write(0x5010, 4); write(0x5013, 2);
        bank(0, 9); bank(0x0a, 13); bank(8, 0x9b); bank(9, 0xa6);
        require(cart.read_chr(0) == 9 && cart.read_chr(0x400) == 13 &&
                prg(0xc000) == 0x9b && prg(0xe000) == 0xa6,
                "FK23C extended mode selects individual 1 KiB CHR and all PRG slots");
        write(0x8000, 0xc0);
        require(cart.read_chr(0x1000) == 9 && prg(0x8000) == 0x9b,
                "FK23C extended banks obey CHR and PRG inversion");
        break;
    case 2:
        write(0x6000, 0x73);
        require(cart.peek_cpu(0x6000).value == 0x73 && cart.peek_cpu(0x5000).mask == 0,
                "FS005 powers up with writable WRAM bank zero and no RAM at $5000");
        write(0xa001, 0x80); write(0x5010, 0x03); write(0x6000, 0x45);
        require(cart.peek_cpu(0x5010).value == 0x03 && prg(0xe000) == 0x3f,
                "FS005 $A001.6 selects registers or the lower half of a 16 KiB RAM window");
        write(0xa001, 0xc0);
        require(cart.peek_cpu(0x6000).value == 0x73, "FS005 $C0 restores writable bank zero");
        write(0xa001, 0xe1);
        require(cart.peek_cpu(0x6000).value == 0x45, "FS005 $80 maps bank one at $6000");
        write(0xa001, 0xc0);
        bank(0x46, 7);
        require(prg(0xa000) == 7, "FS005 swaps bank select values $46 and $47");
        write(0xa000, 3); write(0xa001, 0xa1);
        write(0x5010, 0x32); write(0x6000, 0x84);
        require(prg(0xe000) == 0x3f && cart.nametable(0x2000) == 0x400,
                "FS005 overlays its outer registers with WRAM and enables single-screen mirroring");
        write(0xa001, 0xe6);
        require(cart.peek_cpu(0x5010).mask == 0 && cart.peek_cpu(0x7010).value == 0x32,
                "FS005 can select the RAM bank holding data from the $5000 window");
        write(0xa001, 0xe3);
        require(cart.peek_cpu(0x6000).value == 0x84, "FS005 selects the fourth PRG RAM bank");
        write(0xa001, 0xe4);
        cart.write_chr(0, 0x9a);
        bank(2, 8); cart.write_chr(0x1000, 0xa5);
        require(cart.read_chr(0) == 0x9a && cart.read_chr(0x1000) == 8,
                "FS005 can expose low CHR banks as RAM while leaving higher banks ROM");
        break;
    case 3:
        write(0x5015, 1); write(0x5016, 1);
        require(prg(0xe000) == 0x6a && cart.read_chr(0) == 0x9c,
                "JX9003B accepts independent high PRG and CHR registers");
        break;
    case 4:
        write(0x5012, 0x80);
        require(prg(0x8000) == 0x59,
                "GameStar drives PRG A21 from the CHR base register");
        require(cart.peek_cpu(0x4800).mask == 0xff && cart.peek_cpu(0x4800).value == 0,
                "GameStar speech READY is actively low at power-on");
        for (unsigned cycle = 0; cycle < 37000; ++cycle) cart.clock_m2(cycle);
        require(cart.peek_cpu(0x5800).value == 0, "GameStar speech remains busy during LPC10 reset");
        for (unsigned cycle = 37000; cycle < 38000; ++cycle) cart.clock_m2(cycle);
        require(cart.read_cpu(0x4800).value == 0x40 && cart.peek_cpu(0x5800).value == 0x40 &&
                cart.peek_cpu(0x5000).mask == 0,
                "GameStar speech status is ready at both aliases and does not drive the outer-register range");
        write(0x4800, 0x57);
        require(cart.peek_cpu(0x4800).value == 0x40, "GameStar speech data does not reset the LPC10");
        write(0x5812, 0);
        require(cart.peek_cpu(0x4800).value == 0 && prg(0x8000) == 0x59,
                "GameStar speech reset alias does not overwrite the CHR base register");
        break;
    case 5:
        write(0x4800, 1);
        require(prg(0xe000) == 0x7f, "HST-162 drives upper PRG lines from $4800");
        write(0x5010, 0x60); write(0x5012, 1);
        write(0x8000, 2); cart.write_chr(0, 0x71);
        write(0x8000, 0);
        require(cart.read_chr(0) == 0, "HST-162 still uses its CNROM latch when mode bit 5 is set");
        write(0x5012, 0); write(0x8000, 3);
        require(cart.read_chr(0) == 0x71, "HST-162 ORs the CNROM latch with the CHR base");
        break;
    }
    waixing_irq(cart);
}

void jncota_523() {
    using namespace nespole::nes;
    const auto image = make_rom({.mapper = 523, .prg_size = 0x80000, .chr_size = 0x80000, .prg_ram = 9});
    Cartridge cart;
    std::string error;
    require(cart.load(image.bytes, error), error);
    const auto write = [&](auto a, auto v) { cart.write_cpu(a, v, 0); };
    const auto bank = [&](auto reg, auto value) { write(0x8000, reg); write(0x8001, value); };
    const auto prg = [&](auto a) { return waixing_prg(cart, a); };
    const auto horizontal = [&] {
        return cart.nametable(0x2400) == 0 && cart.nametable(0x2800) == 0x400;
    };
    require(horizontal() && prg(0xe000) == 63 && !cart.peek_cpu(0x6000).mask,
            "Jncota starts in standard MMC3 mode with hard-wired mirroring and disabled WRAM");
    bank(0, 5); bank(2, 7);
    require(cart.read_chr(0) == 8 && cart.read_chr(0x400) == 9 && cart.read_chr(0x1000) == 14 &&
            cart.read_chr(0x1400) == 15, "Jncota grounds MMC3 A10 but passes PPU A10 to ROM");

    write(0xa001, 0x80); write(0x6000, 0x55);
    write(0xa001, 0xc0); write(0x6000, 0x77);
    require(prg(0x6000) == 0x55, "Jncota implements standard MMC3 WRAM write protection");
    write(0xa001, 0xa1); write(0x5000, 0x44); write(0x5013, 2); write(0x6000, 0x88);
    require(prg(0x5000) == 0x44 && prg(0x5013) == 2 && prg(0x6000) == 0x88 &&
            cart.read_chr(0) == 8, "Jncota gates the outer registers and exposes WRAM readback");
    write(0xa001, 0xe2); write(0xa000, 3);
    require(prg(0x7000) == 0x44 && !cart.peek_cpu(0x5000).mask && horizontal(),
            "Jncota selects WRAM banks but ignores nametable banking");

    write(0x5013, 2);
    bank(0, 5); bank(1, 7); bank(2, 9); bank(4, 11);
    bank(3, 64); bank(5, 64); bank(10, 64); bank(11, 64);
    require(cart.read_chr(0) == 10 && cart.read_chr(0x400) == 11 &&
            cart.read_chr(0x800) == 14 && cart.read_chr(0xc00) == 15 &&
            cart.read_chr(0x1000) == 18 && cart.read_chr(0x1400) == 19 &&
            cart.read_chr(0x1800) == 22 && cart.read_chr(0x1c00) == 23,
            "Jncota extended CHR uses registers 0/1/2/4 only, in four 2 KiB slots");
    bank(0x46, 17); bank(0x47, 19); bank(0x48, 23); bank(0xc9, 29);
    require(prg(0x8000) == 23 && prg(0xa000) == 19 && prg(0xc000) == 17 && prg(0xe000) == 29 &&
            cart.read_chr(0) == 18 && cart.read_chr(0x1000) == 10,
            "Jncota extended mode inverts CHR and PRG with independently selectable PRG banks");
    write(0x5010, 0x40); write(0x5012, 1);
    require(cart.read_chr(0) == 16 && cart.read_chr(0x400) == 17 && cart.read_chr(0x800) == 20,
            "Jncota applies the same CHR wiring in outer-only mode");
    waixing_irq(cart);

    cart.reset();
    require(prg(0x8000) == 0 && prg(0xc000) == 62 && prg(0xe000) == 63 &&
            cart.read_chr(0) == 0 && cart.read_chr(0x1000) == 8 && !cart.peek_cpu(0x6000).mask && horizontal(),
            "Jncota reset restores standard banking, disabled WRAM and unchanged mirroring");
    write(0xa001, 0x80);
    require(prg(0x6000) == 0x55, "Jncota reset preserves WRAM contents");
}

void waixing_latch_242() {
    using namespace nespole::nes;
    auto image = make_rom({.mapper = 242, .prg_size = 0x80000, .chr_size = 0});
    for (std::size_t i = 0; i < 32; ++i) image.prg()[0x100 + i] = static_cast<std::uint8_t>(0xa0 + i);
    Cartridge cart;
    std::string error;
    require(cart.load(image.bytes, error), error);
    const auto write = [&](std::uint16_t a) { cart.write_cpu(a, 0, 0); };
    const auto prg = [&](std::uint16_t a) { return cart.peek_cpu(a).resolve(0xff); };
    const auto bank16 = [&](std::uint16_t a) { return prg(a) / 2; };

    require(bank16(0x8000) == 0 && bank16(0xc000) == 0 && cart.nametable(0x2000) == 0 && cart.nametable(0x2400) == 0x400,
            "242 powers up in 16 KiB bank 0 on both halves with vertical mirroring");

    // L=0, O=0, S=0: $8000 = QQPPp (outer=2, inner=5 -> bank 21), $C000 = QQ000 (bank 16), H mirror (bit 1).
    write(0x8000 | (2 << 5) | (5 << 2) | 0x002);
    require(bank16(0x8000) == 21 && bank16(0xc000) == 16 && cart.nametable(0x2400) == 0 && cart.nametable(0x2800) == 0x400,
            "242 L=0 O=0 S=0 selects switchable $8000, fixed bank 0 at $C000, and horizontal mirroring");

    // L=0, O=0, S=1: $8000 = QQPP0 (bank 20), $C000 = QQ000 (bank 16).
    write(0x8000 | (2 << 5) | (5 << 2) | 0x001);
    require(bank16(0x8000) == 20 && bank16(0xc000) == 16,
            "242 L=0 O=0 S=1 clears PRG A14 on $8000 and fixes $C000 to inner bank 0");

    // L=1, O=0, S=0: UNROM mode ($C000 = QQ111 = bank 23).
    write(0x8000 | 0x200 | (2 << 5) | (5 << 2));
    require(bank16(0x8000) == 21 && bank16(0xc000) == 23,
            "242 L=1 O=0 S=0 runs in UNROM mode with fixed inner bank 7");

    // L=1, O=0, S=1: UNROM even-bank mode ($8000 = bank 20, $C000 = bank 23).
    write(0x8000 | 0x200 | (2 << 5) | (5 << 2) | 0x001);
    require(bank16(0x8000) == 20 && bank16(0xc000) == 23,
            "242 L=1 O=0 S=1 clears PRG A14 on $8000 and fixes $C000 to inner bank 7");

    // Multicart CHR-RAM is writable when O=0, write-protected when O=1.
    cart.write_chr(0x10, 0x5a);
    require(cart.read_chr(0x10) == 0x5a, "242 multicart CHR-RAM is writable when O=0");

    // O=1, S=0: NROM-128 ($8000 = $C000 = bank 21) and CHR-RAM write-protected.
    write(0x8000 | 0x080 | (2 << 5) | (5 << 2));
    require(bank16(0x8000) == 21 && bank16(0xc000) == 21, "242 O=1 S=0 mirrors 16 KiB bank in NROM-128 mode");
    cart.write_chr(0x10, 0xc3);
    require(cart.read_chr(0x10) == 0x5a, "242 multicart write-protects CHR-RAM when O=1");

    // O=1, S=1: NROM-256 ($8000 = bank 20, $C000 = bank 21).
    write(0x8000 | 0x080 | (2 << 5) | (5 << 2) | 0x001);
    require(bank16(0x8000) == 20 && bank16(0xc000) == 21, "242 O=1 S=1 selects 32 KiB bank in NROM-256 mode");

    // Solder pad bit m ($100) replaces PRG A4..A0 with 5-bit DIP switch.
    require(cart.dip_count() == 5 && cart.set_dip(0x15), "242 exposes 5 solder-pad DIP bits");
    write(0x8000 | 0x100);
    require(prg(0x8103) == 0xa0 + 0x15, "242 m=1 replaces PRG A4..A0 with the 5-bit solder-pad value");

    // Reset clears latch back to 0.
    cart.reset();
    require(bank16(0x8000) == 0 && bank16(0xc000) == 0 && prg(0x8103) == 0xa3,
            "242 reset clears the address latch");

    // Waixing RPG variant with 8 KiB battery-backed WRAM: CHR-RAM stays writable when O=1.
    auto rpg = make_rom({.mapper = 242, .prg_size = 0x80000, .chr_size = 0, .flags = 2, .prg_ram = 0x70});
    Cartridge rpg_cart;
    require(rpg_cart.load(rpg.bytes, error), error);
    rpg_cart.write_cpu(0x6000, 0x3c, 0);
    rpg_cart.write_cpu(0x8081 | (3 << 3), 0, 0);
    rpg_cart.write_chr(0x20, 0x77);
    require(rpg_cart.peek_cpu(0x6000).value == 0x3c && rpg_cart.read_chr(0x20) == 0x77 &&
            rpg_cart.peek_cpu(0x8000).value / 2 == 6 && rpg_cart.peek_cpu(0xc000).value / 2 == 7,
            "242 Waixing RPG variant maps WRAM and leaves CHR-RAM writable when O=1");

    // ET-113 two-chip 640 KiB layout (512 KiB chip 0 + 128 KiB chip 1).
    auto et113 = make_rom({.mapper = 242, .prg_size = 0xa0000, .chr_size = 0});
    Cartridge et_cart;
    require(et_cart.load(et113.bytes, error), error);
    require(et_cart.peek_cpu(0x8000).value == 64 && et_cart.peek_cpu(0xc000).value == 64,
            "242 ET-113 boots from the 128 KiB replacement chip (C=0)");
    et_cart.write_cpu(0x8000 | 0x400 | 0x080 | (1 << 5) | (3 << 2), 0, 0);
    require(et_cart.peek_cpu(0x8000).value / 2 == 11 && et_cart.peek_cpu(0xc000).value / 2 == 11,
            "242 ET-113 C=1 selects the 512 KiB primary chip");

    // Save-state roundtrip via Runner (real 6502 execution).
    auto state_img = make_rom({.mapper = 242, .prg_size = 0x80000, .chr_size = 0});
    Program prog;
    prog.store(0x8080 | (1 << 5) | (4 << 2) | 0x001, 0);
    prog.push_back(0x02);
    for (std::size_t off = 0; off < state_img.prg_size; off += 0x2000) {
        auto page = state_img.prg().subspan(off, 0x2000);
        std::copy(prog.begin(), prog.end(), page.begin() + 0x100);
        page[0x1ffc] = 0x00;
        page[0x1ffd] = 0xe1;
    }
    Runner run(state_img.bytes);
    run.cycles(40);
    require(run.cpu(0x8000) / 2 == 12 && run.cpu(0xc000) / 2 == 13, "242 CPU store switches PRG banks");
    const auto saved = run.save();
    run.nes.reset();
    require(run.cpu(0x8000) / 2 == 0 && run.cpu(0xc000) / 2 == 0, "242 Nes reset returns to bank 0");
    run.restore(saved);
    require(run.cpu(0x8000) / 2 == 12 && run.cpu(0xc000) / 2 == 13, "242 save-state restores latch state");
}

void benshieng_bs5_286() {
    using namespace nespole::nes;
    auto image = make_rom({.mapper = 286, .prg_size = 0x20000, .chr_size = 0x10000});
    Cartridge cart;
    std::string error;
    require(cart.load(image.bytes, error), error);
    const auto write = [&](std::uint16_t a) { cart.write_cpu(a, 0, 0); };
    const auto prg = [&](std::uint16_t a) { return cart.peek_cpu(a).resolve(0xff); };

    require(prg(0x8000) == 15 && prg(0xa000) == 15 && prg(0xc000) == 15 && prg(0xe000) == 15 &&
            cart.nametable(0x2000) == 0 && cart.nametable(0x2400) == 0x400,
            "286 powers up with all four 8 KiB PRG banks at $F and vertical mirroring");

    // CHR banking ($8000-$9FFF, 2 KiB slots selected by A11..A10, bank in A4..A0).
    write(0x8003);
    write(0x8407);
    write(0x980b);
    write(0x9c1f);
    require(cart.read_chr(0x0000) == 6 && cart.read_chr(0x0800) == 14 &&
            cart.read_chr(0x1000) == 22 && cart.read_chr(0x1800) == 62,
            "286 switches four 2 KiB CHR banks across $8000-$9FFF");

    // PRG banking ($A000-$BFFF) gated by active solder pad (2-bit DIP selects bit 4..7).
    require(cart.dip_count() == 2 && cart.set_dip(0), "286 exposes 2 DIP bits for solder pad selection");
    write(0xa005); // No pad bit -> ignored.
    require(prg(0x8000) == 15, "286 ignores PRG writes without the active solder-pad bit");
    write(0xa015); // Pad 0 (bit 4) -> slot 0 = bank 5.
    write(0xa412); // Slot 1 = bank 2.
    write(0xb819); // Slot 2 = bank 9 (via $B000 mirror).
    write(0xbc14); // Slot 3 = bank 4.
    require(prg(0x8000) == 5 && prg(0xa000) == 2 && prg(0xc000) == 9 && prg(0xe000) == 4,
            "286 switches all four 8 KiB PRG slots when pad 0 matches");

    require(cart.set_dip(2), "286 accepts DIP value 2 (pad bit 6)");
    write(0xa011); // Bit 4 set, bit 6 clear -> ignored.
    require(prg(0x8000) == 5, "286 ignores PRG writes for unselected solder pads");
    write(0xa041); // Bit 6 set -> slot 0 = bank 1.
    require(prg(0x8000) == 1, "286 applies PRG write when selected DIP pad bit is set");

    // Mirroring ($C000-$DFFF): bit 0 = 0 Vertical, 1 Horizontal.
    write(0xc001);
    require(cart.nametable(0x2400) == 0 && cart.nametable(0x2800) == 0x400,
            "286 $C000 bit 0 = 1 selects horizontal mirroring (CIRAM A10 = PPU A11)");
    write(0xd000);
    require(cart.nametable(0x2400) == 0x400 && cart.nametable(0x2800) == 0,
            "286 $C000-$DFFF bit 0 = 0 selects vertical mirroring (CIRAM A10 = PPU A10)");

    // Reset restores PRG banks to $F and vertical mirroring.
    write(0xc001);
    cart.reset();
    require(prg(0x8000) == 15 && prg(0xe000) == 15 && cart.nametable(0x2400) == 0x400,
            "286 reset restores PRG banks to $F and vertical mirroring");

    // Save-state roundtrip via Runner.
    auto state_img = make_rom({.mapper = 286, .prg_size = 0x20000, .chr_size = 0x10000});
    Program prog;
    prog.store(0x8005, 0);
    prog.store(0xa013, 0);
    prog.store(0xc001, 0);
    prog.push_back(0x02);
    for (std::size_t off = 0; off < state_img.prg_size; off += 0x2000) {
        auto page = state_img.prg().subspan(off, 0x2000);
        std::copy(prog.begin(), prog.end(), page.begin() + 0x100);
        page[0x1ffc] = 0x00;
        page[0x1ffd] = 0xe1;
    }
    Runner run(state_img.bytes);
    run.cycles(40);
    require(run.cpu(0x8000) == 3 && run.ppu(0x0000) == 10, "286 CPU stores switch PRG and CHR banks");
    const auto saved = run.save();
    run.nes.reset();
    require(run.cpu(0x8000) == 15, "286 Nes reset restores PRG bank $F");
    run.restore(saved);
    require(run.cpu(0x8000) == 3 && run.ppu(0x0000) == 10,
            "286 save-state restores PRG, CHR, and mirroring");
}

void bmc_8157_301() {
    using namespace nespole::nes;
    // 1 MiB ROM to exercise both 128 KiB and 512 KiB outer bits.
    auto image = make_rom({.mapper = 301, .prg_size = 0x100000, .chr_size = 0});
    Cartridge cart;
    std::string error;
    require(cart.load(image.bytes, error), error);
    const auto write = [&](std::uint16_t a) { cart.write_cpu(a, 0, 0); };
    const auto bank16 = [&](std::uint16_t a) { return cart.peek_cpu(a).resolve(0xff) / 2; };

    require(bank16(0x8000) == 0 && bank16(0xc000) == 0 && cart.nametable(0x2400) == 0x400,
            "301 powers up in bank 0 on both halves with vertical mirroring");

    // Mode 0 (bit9=0, bit7=0): $8000 = inner0 (3), $C000 = inner 0; outer128 = 2 -> banks 19 and 16.
    write(0x8000 | (2 << 5) | (3 << 2) | 0x002);
    require(bank16(0x8000) == 19 && bank16(0xc000) == 16 && cart.nametable(0x2400) == 0,
            "301 mode 0 fixes $C000 to inner bank 0 and bit 1 sets horizontal mirroring");

    // Mode 1 (bit9=0, bit7=1): NROM-128 ($8000 = $C000 = bank 19).
    write(0x8000 | 0x080 | (2 << 5) | (3 << 2));
    require(bank16(0x8000) == 19 && bank16(0xc000) == 19 && cart.nametable(0x2400) == 0x400,
            "301 mode 1 mirrors 16 KiB bank in NROM-128 mode");

    // Mode 2 (bit9=1, bit7=0): UNROM ($8000 = bank 19, $C000 = inner 7 = bank 23).
    write(0x8000 | 0x200 | (2 << 5) | (3 << 2));
    require(bank16(0x8000) == 19 && bank16(0xc000) == 23,
            "301 mode 2 selects UNROM with fixed inner bank 7");

    // Mode 3 (bit9=1, bit7=1) + 512 KiB outer bit (bit 8 = $100) -> bank 32 + 8 + 5 = 45, fixed 47.
    write(0x8000 | 0x200 | 0x100 | 0x080 | (1 << 5) | (5 << 2));
    require(bank16(0x8000) == 45 && bank16(0xc000) == 47,
            "301 bit 8 selects the 512 KiB outer bank and mode 3 fixes $C000 to inner bank 7");

    // DIP switch open-bus behavior on <= 512 KiB ROM when bit 8 is set.
    auto small = make_rom({.mapper = 301, .prg_size = 0x80000, .chr_size = 0});
    Cartridge small_cart;
    require(small_cart.load(small.bytes, error), error);
    require(small_cart.dip_count() == 1 && small_cart.set_dip(1), "301 exposes 1 DIP bit for open-bus jumper");
    small_cart.write_cpu(0x8000 | 0x100 | (2 << 2), 0, 0);
    require(small_cart.peek_cpu(0x8000).mask == 0 && small_cart.peek_cpu(0xc000).mask == 0,
            "301 returns open bus when bit 8 and DIP are set on <= 512 KiB ROM");
    require(small_cart.set_dip(0), "301 allows clearing DIP");
    require(small_cart.peek_cpu(0x8000).mask == 0xff && small_cart.peek_cpu(0x8000).value / 2 == 2,
            "301 wraps normally when DIP is 0");

    // Reset clears latch.
    cart.reset();
    require(bank16(0x8000) == 0 && bank16(0xc000) == 0, "301 reset clears latch");

    // Save-state roundtrip via Runner.
    auto state_img = make_rom({.mapper = 301, .prg_size = 0x100000, .chr_size = 0});
    Program prog;
    prog.store(0x8000 | 0x200 | (1 << 5) | (4 << 2), 0);
    prog.push_back(0x02);
    for (std::size_t off = 0; off < state_img.prg_size; off += 0x2000) {
        auto page = state_img.prg().subspan(off, 0x2000);
        std::copy(prog.begin(), prog.end(), page.begin() + 0x100);
        page[0x1ffc] = 0x00;
        page[0x1ffd] = 0xe1;
    }
    Runner run(state_img.bytes);
    run.cycles(40);
    require(run.cpu(0x8000) / 2 == 12 && run.cpu(0xc000) / 2 == 15, "301 CPU store switches PRG banks");
    const auto saved = run.save();
    run.nes.reset();
    require(run.cpu(0x8000) / 2 == 0 && run.cpu(0xc000) / 2 == 0, "301 Nes reset clears latch");
    run.restore(saved);
    require(run.cpu(0x8000) / 2 == 12 && run.cpu(0xc000) / 2 == 15,
            "301 save-state restores latch state");
}

void yancheng_558() {
    using namespace nespole::nes;
    auto wram_rom = make_rom({.mapper = 558, .prg_size = 0x80000, .chr_size = 0, .flags = 2, .prg_ram = 0x70});
    Cartridge cart;
    std::string error;
    require(cart.load(wram_rom.bytes, error), error);
    const auto write = [&](std::uint16_t a, std::uint8_t v) { cart.write_cpu(a, v, 0); };
    const auto bank32 = [&](std::uint16_t a) { return cart.peek_cpu(a).resolve(0xff) / 4; };

    require(bank32(0x8000) == 3 && bank32(0xc000) == 3,
            "558 boots in 32 KiB PRG bank #3 ($5300.2 = 0 forces PRG A15/A16 high)");

    // $5300.0 = 0 swaps D0/D1 on writes to $5000/$5100; $5300.2 = 1 enables PRG A15/A16 from $5000.
    write(0x5300, 0x04); // swap enabled, PRG A15/A16 from $5000.
    write(0x5000, 0x05); // swapped -> 0x06.
    require(bank32(0x8000) == 6, "558 swaps D0/D1 on $5000 when $5300.0 = 0");

    // Changing $5300.0 does not retroactively modify already-latched bits.
    write(0x5300, 0x05); // swap disabled, PRG A15/A16 from $5000.
    require(bank32(0x8000) == 6, "558 toggling $5300.0 does not alter already-latched bank bits");
    write(0x5000, 0x05); // unswapped -> 0x05.
    require(bank32(0x8000) == 5, "558 leaves D0/D1 unmodified on $5000 when $5300.0 = 1");

    // WRAM and $5500 readback of $5200 bit 2.
    write(0x6000, 0x9e);
    write(0x5200, 0x04);
    require(cart.peek_cpu(0x6000).value == 0x9e && cart.peek_cpu(0x5500).mask == 0x04 &&
            cart.peek_cpu(0x5500).value == 0x04,
            "558 WRAM variant maps $6000-$7FFF and reads back $5200.2 at $5500");
    write(0x5200, 0x00);
    require(cart.peek_cpu(0x5500).value == 0x00, "558 $5500 clears bit 2 when $5200.2 = 0");

    // PPU A13/A9 split CHR-RAM mode ($5000 bit 7 = $80) affects PPU pattern reads without redirecting $2007 uploads.
    write(0x5000, 0x85);
    std::uint64_t dots{};
    const auto ppu_addr = [&](std::uint16_t a) {
        cart.ppu_bus({a, PpuBusPhase::Address, PpuFetch::None, dots++, 0, 0});
    };
    const auto fetch_chr = [&](std::uint16_t a) {
        return cart.read_ppu({a, PpuBusPhase::Read, PpuFetch::BackgroundPattern, dots++, 0, 0}, {}, 0);
    };
    ppu_addr(0x0000);
    ppu_addr(0x2200); // Latch PA9 = 1 while uploading tiles to both 4 KiB halves.
    cart.write_chr(0x0000, 0x11);
    cart.write_chr(0x1000, 0x22);
    require(fetch_chr(0x0000) == 0x22 && fetch_chr(0x1000) == 0x22,
            "558 CHR split mode latches PA9=1 on PA13 rise for pattern fetches");
    ppu_addr(0x0000);
    ppu_addr(0x2000); // PA13 rises with PA9 = 0 -> both halves read 4 KiB bank 0 (not overwritten by $1000 write).
    require(fetch_chr(0x0000) == 0x11 && fetch_chr(0x1000) == 0x11,
            "558 CHR split mode preserves both 4 KiB CHR-RAM halves across writes and latches PA9=0");

    auto eeprom_rom = make_rom({.mapper = 558, .prg_size = 0x100000, .chr_size = 0, .flags = 2, .prg_ram = 0x37});
    Cartridge ecart;
    require(ecart.load(eeprom_rom.bytes, error), error);
    // $5200 obeys $5300.0 uniformly: with $5300=$07 ($5300.0=1), D0=DAT and D1=CLK.
    ecart.write_cpu(0x5300, 0x07, 0);
    ecart.write_cpu(0x5100, 0x01, 0);
    ecart.write_cpu(0x5000, 0x02, 0);
    require(ecart.peek_cpu(0x8000).value / 4 == 18, "558 combines $5100 high bits with $5000 low bits");
    ecart.write_cpu(0x6000, 0x55, 0);
    require(ecart.peek_cpu(0x6000).value == 0x55, "558 EEPROM variant still maps volatile PRG-RAM at $6000-$7FFF");

    const auto clock_unswapped = [&](bool bit) {
        const std::uint8_t d = bit ? 0x01 : 0x00;
        ecart.write_cpu(0x5200, 0x04 | d, 0);        // CS=1, CLK=0, DAT=bit
        ecart.write_cpu(0x5200, 0x04 | d | 0x02, 0); // CS=1, CLK=1, DAT=bit
    };
    const auto send_unswapped = [&](unsigned data, unsigned count) {
        while (count) clock_unswapped(((data >> --count) & 1u) != 0);
    };
    // 93C66 8-bit: 1 start + 2 opcode + 9 address = 12 bits.
    send_unswapped(0x980, 12); // EWEN (1 00 11xxxxxxx)
    ecart.write_cpu(0x5200, 0x00, 0);
    send_unswapped(0xb65, 12); // WRITE addr $165 (1 01 101100101)
    send_unswapped(0xa7, 8);   // byte $A7
    ecart.write_cpu(0x5200, 0x00, 0);
    ecart.power();
    ecart.write_cpu(0x5300, 0x07, 0);
    send_unswapped(0xd65, 12); // READ addr $165 (1 10 101100101)
    require(ecart.peek_cpu(0x5500).mask == 0x04 && ecart.peek_cpu(0x5500).value == 0x00,
            "558 93C66 outputs dummy 0 bit on $5500.2 after READ command");
    unsigned byte_out = 0;
    for (unsigned bit = 0; bit < 8; ++bit) {
        clock_unswapped(false);
        byte_out = (byte_out << 1) | ((ecart.peek_cpu(0x5500).value >> 2) & 1u);
    }
    require(byte_out == 0xa7, "558 93C66 8-bit EEPROM persists byte at 9-bit address $165 across power cycles");

    // Save-state roundtrip via Runner.
    auto state_img = make_rom({.mapper = 558, .prg_size = 0x100000, .chr_size = 0, .flags = 2, .prg_ram = 0x37});
    Program prog;
    prog.store(0x5300, 0x05);
    prog.store(0x5100, 0x01);
    prog.store(0x5000, 0x04);
    prog.push_back(0x02);
    for (std::size_t off = 0; off < state_img.prg_size; off += 0x2000) {
        auto page = state_img.prg().subspan(off, 0x2000);
        std::copy(prog.begin(), prog.end(), page.begin() + 0x100);
        page[0x1ffc] = 0x00;
        page[0x1ffd] = 0xe1;
    }
    Runner run(state_img.bytes);
    run.cycles(60);
    require(run.cpu(0x8000) / 4 == 20, "558 CPU stores select 32 KiB bank 20");
    const auto saved = run.save();
    run.nes.reset();
    require(run.cpu(0x8000) / 4 == 3, "558 reset returns to bank #3");
    run.restore(saved);
    require(run.cpu(0x8000) / 4 == 20, "558 save-state restores bank registers");
}

void mmc3_variants() {
    using namespace nespole::nes;
    for (unsigned sub = 0; sub <= 5; ++sub) {
        auto image = make_rom({.mapper = 4, .submapper = sub, .prg_size = 0x80000, .chr_size = 0x40000,
                               .flags = 1, .prg_ram = 4});
        Cartridge cart;
        std::string error;
        require(cart.load(image.bytes, error), error);
        std::uint64_t cycles{}, dots{};
        const auto write = [&](auto a, auto v) { cart.write_cpu(a, v, cycles++); };
        const auto cpu = [&](auto a) { return cart.peek_cpu(a).resolve(0xff); };
        const auto bus = [&](auto a) { cart.ppu_bus({std::uint16_t(a), PpuBusPhase::Address, PpuFetch::None, dots++, 0, 0}); };
        const auto m2 = [&](unsigned count) { while (count--) cart.clock_m2(cycles++); };
        const auto pulse = [&] { bus(0); m2(3); bus(0x1000); };

        if (sub == 5) {
            write(0x8000, 6); write(0x8001, 8);
            write(0x8000, 2); write(0x8001, 32);
            require(cpu(0x8000) == 2 && cart.read_chr(0x1000) == 4,
                    "T9552 powers up in scrambling pattern 0, with banks stored in pattern 2 order");
            write(0x5fff, 0xfa);
            require(cpu(0x8000) == 8 && cart.read_chr(0x1000) == 32,
                    "T9552 pattern 2 selects identity order through a $5000 mirror");
            write(0x5000, 5);
            require(cpu(0x8000) == 4 && cart.read_chr(0x1000) == 16,
                    "T9552 uses the low two PRG and low three CHR pattern bits");
            write(0x5000, 2);
        }

        write(0x8000, 6); write(0x8001, 0x83);
        write(0x8000, 7); write(0x8001, 5);
        write(0x8000, 0); write(0x8001, 9);
        write(0x8000, 2); write(0x8001, 13);
        require(cpu(0x8000) == 3 && cpu(0xa000) == 5 && cpu(0xc000) == 62 && cpu(0xe000) == 63 &&
                cart.read_chr(0) == 8 && cart.read_chr(0x400) == 9 && cart.read_chr(0x1000) == 13,
                "MMC3 family normal PRG and CHR modes");
        write(0x8000, 0xc0);
        require(cpu(0x8000) == 62 && cpu(0xa000) == 5 && cpu(0xc000) == 3 && cpu(0xe000) == 63 &&
                cart.read_chr(0) == 13 && cart.read_chr(0x1000) == 8 && cart.read_chr(0x1400) == 9,
                "MMC3 family inverted PRG and CHR modes");
        write(0xa000, 1);
        require(cart.nametable(0x2400) == (sub == 2 ? 0x400u : 0u),
                "Only submapper 2 keeps the header's hardwired mirroring");

        write(0xc000, 0); write(0xc001, 0); write(0xe001, 0);
        if (sub == 3) {
            bus(0x1000);
            require(!cart.irq(), "MC-ACC does not clock on A12 rise");
            bus(0);
            require(cart.irq(), "MC-ACC clocks on the first falling edge after a reload request");
            write(0xe000, 0); write(0xe001, 0);
            for (unsigned edge = 0; edge < 7; ++edge) {
                bus(0x1000); bus(0);
                require(!cart.irq(), "MC-ACC divides falling edges by eight");
            }
            bus(0x1000); bus(0);
            require(cart.irq(), "MC-ACC clocks on every eighth falling edge without an M2 filter");
            write(0xe000, 0); write(0xc001, 0); write(0xe001, 0);
            bus(0x1000); bus(0);
            require(cart.irq(), "MC-ACC reload resets the prescaler phase");
        } else {
            bus(0); m2(2); bus(0x1000);
            require(!cart.irq(), "MMC3 rejects an A12 rise after fewer than three M2 falling edges");
            pulse();
            require(cart.irq(), "MMC3 family manual reload to zero asserts IRQ on a qualified rise");
            write(0xe000, 0); write(0xe001, 0);
            pulse();
            require(cart.irq() == (sub != 4), "Only NEC MMC3 suppresses repeated IRQs from a zero latch");
            write(0xe000, 0); write(0xc000, 1); write(0xc001, 0); write(0xe001, 0);
            pulse();
            require(!cart.irq(), "MMC3 family reloads a nonzero latch without asserting IRQ");
            pulse();
            require(cart.irq(), "MMC3 family asserts IRQ when the counter decrements to zero");
            if (sub == 0 || sub == 2 || sub == 4) {
                write(0xe000, 0); write(0xc000, 0); write(0xc001, 0); write(0xe001, 0);
                pulse();
                require(cart.irq(), "Manual reload reaches zero before testing the consecutive reload quirk");
                write(0xe000, 0); write(0xc001, 0); write(0xe001, 0);
                pulse();
                require(!cart.irq(), "MMC3 drops the reload immediately after a manual reload clock");
                write(0xc001, 0);
                pulse();
                require(cart.irq(), "MMC3 accepts a reload again after one intervening clock");
            }
        }
        write(0xe000, 0);
        require(!cart.irq(), "MMC3 family acknowledges the IRQ immediately");
    }
}

void rambo1_banking() {
    using namespace nespole::nes;
    for (const auto mapper : {64u, 158u}) {
        auto image = make_rom({.mapper = mapper, .prg_size = 0x80000, .chr_size = 0x40000, .prg_ram = 7});
        const auto vector = [&](unsigned bank, unsigned pc) {
            image.prg()[bank * 0x2000 + 0x1ffc] = pc & 0xff;
            image.prg()[bank * 0x2000 + 0x1ffd] = pc >> 8;
        };
        vector(31, 0xe123);
        vector(63, 0xe456);
        const Runner run(image.bytes);
        const auto pc = run.nes.debug_state().pc;
        require(pc == 0xe123, "RAMBO-1 reset vector comes from bank $1F, got PC " + std::to_string(pc));
        Cartridge cart;
        std::string error;
        require(cart.load(image.bytes, error), error);
        const auto write = [&](auto a, auto v) { cart.write_cpu(a, v, 0); };
        const auto cpu = [&](auto a) { return cart.peek_cpu(a).resolve(0xff); };
        require(cpu(0x8000) == 31 && cpu(0xa000) == 31 && cpu(0xc000) == 31 && cpu(0xe000) == 31 &&
                cart.read_chr(0x400) == 0 && cart.irq(), "RAMBO-1 cold-start banks and IRQ");
        const std::uint8_t banks[]{0x85, 0x13, 0x22, 0x83, 0xa4, 0x45, 0xe3, 0x85, 0x0b, 0x8d};
        for (unsigned reg = 0; reg < std::size(banks); ++reg) {
            write(0x9ffe, reg);
            write(0x9fff, banks[reg]);
        }
        write(0x8000, 0xf); write(0x8001, 0x49);
        write(0x8000, 0xa); write(0x8001, 0xff);
        const auto prg = [&](std::array<int, 4> values) {
            for (unsigned slot = 0; slot < values.size(); ++slot)
                require(cpu(0x8000 + slot * 0x2000) == values[slot], "RAMBO-1 PRG bank selection");
        };
        const auto chr = [&](std::array<int, 8> values) {
            for (unsigned slot = 0; slot < values.size(); ++slot)
                require(cart.read_chr(slot * 0x400) == values[slot], "RAMBO-1 CHR bank selection");
        };
        prg({3, 5, 9, 31});
        chr({0x84, 0x85, 0x12, 0x13, 0x22, 0x83, 0xa4, 0x45});
        write(0x8000, 0xc0);
        prg({9, 5, 3, 31});
        chr({0x22, 0x83, 0xa4, 0x45, 0x84, 0x85, 0x12, 0x13});
        write(0x8000, 0xe0);
        chr({0x22, 0x83, 0xa4, 0x45, 0x85, 0x0b, 0x13, 0x8d});
        write(0x8000, 0x20);
        chr({0x85, 0x0b, 0x13, 0x8d, 0x22, 0x83, 0xa4, 0x45});
        write(0xbfff, 0x80); write(0x6000, 0x55);
        require(cart.peek_cpu(0x6000).mask == 0, "RAMBO-1 has no PRG RAM or $A001 control");
        std::array<std::uint8_t, 2048> ciram{};
        ciram[0] = 0x11;
        ciram[0x400] = 0x22;
        const auto nt = [&](std::array<int, 4> values) {
            for (unsigned page = 0; page < values.size(); ++page)
                require(cart.read_nametable(0x2000 + page * 0x400, ciram) == values[page],
                        "RAMBO-1 nametable selection");
        };
        if (mapper == 64) {
            nt({0x11, 0x22, 0x11, 0x22});
            write(0xbffe, 1);
            nt({0x11, 0x11, 0x22, 0x22});
        } else {
            write(0xbffe, 1);
            nt({0x22, 0x11, 0x11, 0x22});
            write(0x8000, 0);
            nt({0x22, 0x22, 0x11, 0x11});
            write(0x8000, 0x80);
            nt({0x11, 0x22, 0x22, 0x11});
            require(cart.write_nametable(0x3003, 0x5a, ciram) && ciram[0x403] == 0x5a &&
                    cart.read_nametable(0x2403, ciram) == 0x5a && cart.read_nametable(0x2003, ciram) == 0,
                    "Mapper 158 CIRAM writes preserve the PPU A12 pin");
        }
    }
}

void rambo1_irq() {
    using namespace nespole::nes;
    const auto image = make_rom({.mapper = 64});
    Cartridge cart;
    std::string error;
    require(cart.load(image.bytes, error), error);
    std::uint64_t cycle{};
    const auto tick = [&](unsigned count = 1) { while (count--) cart.clock_m2(cycle++); };
    const auto write = [&](auto a, auto v) { cart.write_cpu(a, v, cycle); tick(); };
    const auto a12 = [&](bool high) {
        cart.ppu_bus({std::uint16_t(high ? 0x1000 : 0), PpuBusPhase::Address, PpuFetch::None, cycle * 3, 0, 0});
    };
    const auto pulse = [&](unsigned low) { a12(false); tick(low); a12(true); tick(); };

    write(0xeffe, 0); write(0xc000, 1); write(0xc001, 1); write(0xe001, 0);
    pulse(1); tick(6);
    require(!cart.irq(), "RAMBO-1 CPU trace: no IRQ through M2 +9, regardless of A12");
    tick();
    require(cart.irq(), "RAMBO-1 CPU trace: first IRQ at M2 +10 for latch 1");
    write(0xe001, 0);
    require(cart.irq(), "RAMBO-1 enable does not acknowledge");
    write(0xe000, 0); write(0xe001, 0); tick(4);
    require(!cart.irq(), "RAMBO-1 CPU trace: no IRQ before the next divided period");
    tick();
    require(cart.irq(), "RAMBO-1 CPU trace: repeat IRQ eight M2 falls later");

    write(0xe000, 0);
    a12(false); tick(16);
    write(0xc001, 0); write(0xe001, 0);
    a12(true); tick(2);
    pulse(15); tick();
    pulse(16); tick();
    require(!cart.irq(), "RAMBO-1 A12 trace: swallow the full-filter pulse, reject 15 falls, then reload");
    a12(false); tick(16); a12(true); a12(false); tick();
    require(!cart.irq(), "RAMBO-1 ignores A12 glitches between falls");
    a12(true);
    require(!cart.irq(), "RAMBO-1 IRQ does not assert at the A12 rise");
    tick();
    require(!cart.irq(), "RAMBO-1 A12 trace: first M2 fall clocks counter without asserting");
    tick();
    require(cart.irq(), "RAMBO-1 A12 trace: second M2 fall asserts IRQ");

    write(0xe000, 0); write(0xc000, 0); write(0xc001, 0);
    pulse(16); write(0xe001, 0);
    require(cart.irq(), "RAMBO-1 checks A12 IRQ enable on the asserting fall");
    write(0xe000, 0); write(0xe001, 0); pulse(16); tick();
    require(!cart.irq(), "RAMBO-1 automatic A12 reload of a zero latch does not expire");
    write(0xc001, 1); tick();
    require(!cart.irq(), "RAMBO-1 early A12-to-CPU switch still waits for divided clock delay");
    tick();
    require(cart.irq(), "RAMBO-1 early A12-to-CPU switch expires at M2 +2 for latch 0");
}

void rambo1_raster() {
    struct RasterCase { std::uint8_t fine_y; bool write_ppuaddr; int irq_line; };
    for (const auto test : {RasterCase{0, false, 0}, RasterCase{1, false, 261}, RasterCase{0, true, 261}}) {
        auto image = make_rom({.mapper = 64});
        Program program;
        program.wait_for(ppu_ready);
        program.store(0xe000, 0);
        program.store(0x2000, 0x08);
        program.load(0x2002);
        program.store(0x2005, 0);
        program.store(0x2005, test.fine_y);
        program.store(0x2001, 0x18);
        for (unsigned vblank = 0; vblank < 2; ++vblank)
            program.insert(program.end(), {0x2c, 0x02, 0x20, 0x10, 0xfb});
        if (test.write_ppuaddr) program.ppu_address(0x1000);
        program.store(0xc000, 0);
        program.store(0xc001, 0);
        program.store(0xe001, 0);
        program.push_back(0x02);
        boot(image, program);

        Runner run(image.bytes);
        warm_ppu(run);
        int reload_line = -1, irq_line = -1;
        run.nes.set_cycle_hook([&](auto, bool irq, auto write) {
            if (write && write->address == 0xc001) reload_line = run.nes.debug_state().scanline;
            if (reload_line >= 0 && irq && irq_line < 0) irq_line = run.nes.debug_state().scanline;
        });
        for (unsigned frame = 0; frame < 4 && irq_line < 0; ++frame) run.nes.run_frame();
        require(reload_line == 241, "RAMBO-1 test arms A12 IRQ in vblank");
        require(irq_line == test.irq_line, "RAMBO-1 A12 IRQ expected on line " + std::to_string(test.irq_line) +
                ", got " + std::to_string(irq_line));
    }
}

void rambo1_state() {
    auto image = make_rom({.mapper = 158, .format = nespole::nes::RomFormat::INes});
    Program program;
    program.store(0xe000, 0);
    program.store(0x8000, 0x28);
    program.store(0x8001, 0x80);
    program.store(0xc000, 4);
    program.store(0xe001, 0);
    program.store(0xc001, 1);
    program.insert(program.end(), 20, 0xea);
    program.store(0xe000, 0);
    program.store(0x8001, 0);
    program.push_back(0x02);
    boot(image, program);
    Runner run(image.bytes);
    const auto init = run.cycles(39);
    require(init.writes.size() == 6 && init.writes.back().address == 0xc001, "Snapshot starts at CPU IRQ reload");
    const auto reload = init.writes.back().cycle;
    require(run.nes.debug_write(MemorySpace::Ppu, 0x2400, 0x5a) && run.ppu(0x2400) == 0x5a,
            "Mapper 158 program selects the upper page for $2400");
    const auto state = run.save();
    const auto trace = run.cycles(70);
    require(trace.irq_edges == std::vector{IrqEdge{reload + 22, true}, IrqEdge{reload + 46, false}},
            "RAMBO-1 CPU program asserts 22 cycles after $C001 and acknowledges on $E000");
    require(run.ppu(0x2400) != 0x5a, "Program changes the mapper 158 CIRAM bank");
    run.restore(state);
    require(run.ppu(0x2400) == 0x5a && run.cycles(70) == trace,
            "Mapper 158 state restores CIRAM selection and replays the IRQ/write timeline");
}

void mmc6_ram() {
    using namespace nespole::nes;
    const auto image = make_rom({.mapper = 4, .submapper = 1, .flags = 2, .prg_ram = 0x40});
    Cartridge cart;
    std::string error;
    require(cart.load(image.bytes, error), error);
    std::uint64_t cycles{};
    const auto write = [&](auto a, auto v) { cart.write_cpu(a, v, cycles++); };
    const auto read = [&](auto a) { return cart.read_cpu(a).resolve(0xdd); };
    write(0xa001, 0xf0);
    write(0x8000, 0x20);
    require(read(0x7000) == 0xdd && read(0x7200) == 0xdd, "MMC6 ignores RAM control writes under the master disable");
    write(0xa001, 0xf0);
    write(0x7000, 0x12); write(0x7200, 0x34);
    require(read(0x6000) == 0xdd && read(0x6fff) == 0xdd, "MMC6 does not map RAM at $6000-$6FFF");
    require(read(0x7400) == 0x12 && read(0x7600) == 0x34 &&
            read(0x7c00) == 0x12 && read(0x7e00) == 0x34, "MMC6 mirrors both 512-byte halves through $7FFF");
    write(0xa001, 0x90);
    write(0x7000, 0xff); write(0x7200, 0xff);
    require(read(0x7000) == 0 && read(0x7200) == 0x34, "MMC6 upper half read-only, lower half unreadable");
    write(0xa001, 0x60);
    write(0x7000, 0xff); write(0x7200, 0xff);
    require(read(0x7000) == 0x12 && read(0x7200) == 0, "MMC6 lower half read-only, upper half unreadable");
    write(0x8000, 0);
    require(read(0x7000) == 0xdd && read(0x7200) == 0xdd, "MMC6 master disable floats both RAM halves");
    write(0x8000, 0x20);
    require(read(0x7000) == 0xdd && read(0x7200) == 0xdd, "MMC6 master disable clears the half enables");
    write(0xa001, 0xa0);
    require(read(0x7000) == 0x12 && read(0x7200) == 0x34, "MMC6 preserves both halves through protection changes");
}

void mmc6_legacy_state() {
    for (unsigned ram_shift : {3u, 4u}) {
        const auto image = make_rom({.mapper = 4, .submapper = 1, .prg_ram = ram_shift});
        const auto ram_size = 64u << ram_shift;
        Runner run(image.bytes);
        constexpr auto cpu_state_end = 16 + 11 + 2048 + 4 + 8 + 8 + 8;
        const auto mapper_offset = cpu_state_end + ram_size;
        const auto mapper_start = mapper_offset + 6;
        constexpr auto legacy_size = 4 + 32 + 8 + 12 + 6;
        const auto saved = run.save();
        auto legacy = saved;
        legacy[3] = '4';
        legacy[mapper_offset + 2] = legacy_size;
        legacy.erase(legacy.begin() + mapper_start + legacy_size,
                     legacy.begin() + mapper_start + legacy_size + 6 + (1024 - ram_size));
        legacy[cpu_state_end] = 0x42;
        for (unsigned protection : {0u, 1u, 2u}) {
            legacy[mapper_start + legacy_size - 5] = protection != 2;
            legacy[mapper_start + legacy_size - 4] = protection == 1;
            std::uint64_t hash = 14695981039346656037ull;
            for (auto byte : std::span(legacy).first(legacy.size() - 8)) hash = (hash ^ byte) * 1099511628211ull;
            for (unsigned i = 0; i < 8; ++i) legacy[legacy.size() - 8 + i] = hash >> (i * 8);
            run.restore(legacy);
            const bool wrote = run.nes.debug_write(MemorySpace::Cpu, 0x7000, 0x99);
            require(wrote == (protection == 0), "Legacy MMC6 restores the old global write permission");
            if (protection != 2) {
                require(run.cpu(0x7000) == (protection == 0 ? 0x99 : 0x42) && run.cpu(0x7200) == 0,
                        "Legacy MMC6 retains declared RAM and zero-initializes absent board RAM");
            }
        }
    }
}

void mmc6_trainer() {
    using namespace nespole::nes;
    for (unsigned ram_shift : {0u, 3u, 4u, 7u}) {
        auto image = make_rom({.mapper = 4, .submapper = 1, .prg_ram = ram_shift});
        image.bytes[6] |= 4;
        image.bytes.insert(image.bytes.begin() + RomHeader::header_size, RomHeader::trainer_size, 0);
        for (std::size_t i = 0; i < RomHeader::trainer_size; ++i)
            image.bytes[RomHeader::header_size + i] = (i ^ (i >> 8) ^ 0x5a) & 0xff;
        Cartridge cart;
        std::string error;
        require(cart.load(image.bytes, error), error);
        require(cart.peek_cpu(0x7000).mask == 0, "MMC6 trainer does not bypass power-on protection");
        cart.write_cpu(0x8000, 0x20, 0);
        cart.write_cpu(0xa001, 0xf0, 1);
        for (std::size_t i = 0; i < RomHeader::trainer_size; ++i) {
            const auto byte = image.bytes[RomHeader::header_size + i];
            require(cart.peek_cpu(0x7000 + i).resolve(0) == byte && cart.peek_cpu(0x7c00 + i).resolve(0) == byte,
                    "MMC6 maps trainer bytes to the lower RAM half and its mirrors");
            require(cart.peek_cpu(0x7200 + i).resolve(0xff) == 0, "MMC6 trainer leaves the upper RAM half clear");
        }
        cart.write_cpu(0x7000, 0x99, 2);
        require(cart.peek_cpu(0x7400).resolve(0) == 0x99, "MMC6 trainer backs writable RAM rather than a read-only overlay");
    }
}

void mmc5_banking() {
    using namespace nespole::nes;
    auto image = make_rom({.mapper = 5, .prg_size = 0x20000, .chr_size = 0x100000, .prg_ram = 0x77});
    image.chr()[777 * 0x400] = 0x89;
    image.chr()[776 * 0x400] = 0x88;
    Cartridge cart;
    std::string error;
    require(cart.load(image.bytes, error), error);
    const auto write = [&](auto a, auto v) { cart.write_cpu(a, v, 0); };
    const auto cpu = [&](auto a) { return cart.peek_cpu(a).resolve(0xee); };
    require(cpu(0xe000) == 15, "MMC5 reset vector is in the last bank");
    write(0x5117, 7);
    write(0x5116, 0x89);
    write(0x5115, 0x83);
    write(0x5114, 0x81);
    constexpr std::array prg_modes{std::array{4, 5, 6, 7}, std::array{2, 3, 6, 7},
                                  std::array{2, 3, 9, 7}, std::array{1, 3, 9, 7}};
    for (unsigned mode = 0; mode < prg_modes.size(); ++mode) {
        write(0x5100, mode);
        for (unsigned slot = 0; slot < 4; ++slot)
            require(cpu(0x8000 + slot * 0x2000) == prg_modes[mode][slot], "MMC5 PRG bank width and alignment");
    }
    write(0x5114, 4);
    write(0x5113, 4);
    write(0x8000, 0x11);
    require(cpu(0x6000) == 0, "MMC5 protects PRG RAM after reset");
    write(0x5102, 2);
    write(0x8000, 0x11);
    require(cpu(0x6000) == 0, "MMC5 requires both PRG write keys");
    write(0x5103, 1);
    write(0x8000, 0x22);
    require(cpu(0x6000) == 0x22, "MMC5 aliases the second chip in the PRG ROM and RAM windows");
    write(0x5113, 3);
    require(cpu(0x6000) == 0 && cpu(0x8000) == 0x22, "MMC5 ETROM has two separate 8 KiB chips");
    write(0x5113, 7);
    require(cpu(0x6000) == 0x22, "MMC5 ETROM mirrors each chip across four bank values");

    for (unsigned mode = 0; mode < 4; ++mode) {
        write(0x5101, mode);
        write(0x5127, 3);
        require(cart.read_chr(0x1c00) == ((4u << (3 - mode)) - 1), "MMC5 CHR registers use the selected bank size");
    }
    write(0x5130, 3);
    write(0x5127, 9);
    write(0x5130, 0);
    require(cart.read_chr(0x1c00) == 0x89, "MMC5 upper CHR writes do not change existing bank indices");
    write(0x5101, 0);
    require(cart.read_chr(0) == 0x88, "MMC5 changing CHR width retains the physical bank bits");
    for (unsigned mode = 0; mode < 3; ++mode) {
        write(0x5101, mode);
        write(0x5127, 3);
        write(0x5101, 3);
        require(cart.read_chr(0x1c00) == ((3u << (3 - mode)) | 1),
                "MMC5 CHR writes in wider modes retain D0 for 1 KiB reads");
    }
    write(0x5101, 3);
    write(0x2000, 0x20);
    write(0x2001, 0x18);
    write(0x5120, 4);
    write(0x5128, 6);
    require(cart.read_chr(0) == 6, "MMC5 PPUDATA selects the last-written CHR set in tall-sprite mode");
    std::array<std::uint8_t, 2048> ciram{};
    require(cart.read_ppu({0, PpuBusPhase::Read, PpuFetch::SpritePattern, 261, 0, 261}, ciram) == 4 &&
            cart.read_ppu({0, PpuBusPhase::Read, PpuFetch::BackgroundPattern, 6, 0, 6}, ciram) == 6,
            "MMC5 tall sprite and background fetches select independent CHR sets");
    write(0x2000, 0);
    require(cart.read_chr(0) == 4, "MMC5 ignores CHR set B in 8x8 sprite mode");

    require(cart.load(make_rom({.mapper = 5}).bytes, error), error);
    require(cpu(0x6000) == 0xee, "MMC5 absent NES 2.0 PRG RAM leaves an open bus");
    require(!cart.load(make_rom({.mapper = 5, .submapper = 1}).bytes, error), "Unregistered MMC5 submapper is rejected");
}

void mmc5_battery() {
    auto image = make_rom({.mapper = 5, .format = RomFormat::INes, .flags = 2});
    Program program;
    for (unsigned bank = 0; bank < 8; ++bank) {
        program.store(0x5113, bank);
        program.load(0x6000);
        program.insert(program.end(), {0x85, std::uint8_t(bank)});
    }
    program.push_back(0x02);
    boot(image, program);
    for (const unsigned banks : {1, 2, 4, 8}) {
        Runner run(image.bytes);
        Bytes raw(banks * 0x2000);
        for (unsigned i = 0; i < banks; ++i) raw[i * 0x2000] = 0xa0 + i;
        require(run.nes.load_battery_file(raw), "MMC5 loads legacy 8/16/32/64 KiB raw saves");
        const auto structured = run.nes.save_battery_file();
        require(!run.nes.load_battery_file(std::span(structured).first(raw.size())) &&
                run.nes.save_battery_file() == structured, "MMC5 rejects structured saves truncated to a raw SRAM size");
        require(!run.nes.load_battery_file(std::span(raw).first(raw.size() - 1)),
                "MMC5 rejects a truncated raw save");
        Runner restored(image.bytes);
        require(restored.nes.load_battery_file(structured), "MMC5 preserves structured saves");
        for (auto* current : {&run, &restored}) {
            current->cycles(130);
            for (unsigned i = 0; i < 8; ++i)
                require(current->cpu(i) == (i < banks ? 0xa0 + i : 0), "MMC5 restores the correct PRG RAM bank");
        }
    }
}

void mmc5_video() {
    using namespace nespole::nes;
    auto image = make_rom({.mapper = 5, .chr_size = 0x100000, .format = RomFormat::INes});
    image.chr()[0x41000] = 0x96;
    image.chr()[0x3000 + 0x20] = 0xb2;
    Cartridge cart;
    std::string error;
    require(cart.load(image.bytes, error), error);
    const auto write = [&](auto a, auto v) { cart.write_cpu(a, v, 0); };
    std::array<std::uint8_t, 2048> ciram{};
    const auto nt = [&](auto a) { return cart.read_nametable(a, ciram); };
    const auto fetch = [&](auto a, auto kind, int dot) {
        return cart.read_ppu({a, PpuBusPhase::Read, kind, std::uint64_t(dot), 0, dot}, ciram);
    };
    const auto peek = [&](auto a) { return cart.peek_cpu(a).resolve(0x2a); };
    write(0x5105, 0xe4);
    write(0x5106, 0x44);
    write(0x5107, 2);
    ciram[0] = 0x11;
    ciram[1024] = 0x22;
    require(nt(0x2000) == 0x11 && nt(0x2400) == 0x22 && nt(0x2c00) == 0x44 && nt(0x2fc0) == 0xaa,
            "MMC5 maps both CIRAM pages and synthesizes fill tile and replicated palette");
    require(!cart.write_nametable(0x2c00, 0x77, ciram), "MMC5 fill nametable is read-only");
    write(0x5104, 2);
    write(0x5c00, 0x81);
    require(peek(0x5c00) == 0x81 && nt(0x2800) == 0, "MMC5 ExRAM mode 2 is CPU RAM, not a nametable");
    write(0x5104, 3);
    write(0x5c00, 0xff);
    require(peek(0x5c00) == 0x81 && nt(0x2800) == 0, "MMC5 ExRAM mode 3 is read-only CPU RAM");
    write(0x5104, 0);
    require(peek(0x5c00) == 0x2a && nt(0x2800) == 0x81, "MMC5 ExRAM mode 0 appears only on the PPU bus");
    write(0x5c00, 0xff);
    require(nt(0x2800) == 0 && cart.write_nametable(0x2800, 0x81, ciram),
            "MMC5 blanks a CPU ExRAM write outside the frame but accepts PPUDATA writes");
    write(0x2001, 0x18);
    write(0x5203, 1);
    for (unsigned line = 0; line < 2; ++line) {
        fetch(std::uint16_t(0x2000), PpuFetch::DummyNametable, 338);
        fetch(std::uint16_t(0x2000), PpuFetch::DummyNametable, 340);
        fetch(std::uint16_t(0x2000), PpuFetch::BackgroundNametable, 2);
        require(!cart.irq() && (peek(0x5204) & 0x80) == 0, "MMC5 IRQ waits for a fourth PPU read");
        fetch(std::uint16_t(0x23c0), PpuFetch::BackgroundAttribute, 4);
        require((peek(0x5204) & 0xc0) == (line ? 0xc0 : 0x40), "MMC5 scanline match sets status even while disabled");
    }
    write(0x5204, 0x80);
    require(cart.irq() && (cart.read_cpu(0x5204).value & 0xc0) == 0xc0 && !cart.irq(),
            "MMC5 enables a pending IRQ and acknowledges it on a real status read");
    cart.ppu_status_read(0x00);
    require(peek(0x5204) & 0x40, "MMC5 does not reset the counter on a non-vblank PPUSTATUS read");
    write(0x5c00, 0x47);
    require(nt(0x2800) == 0x47 && peek(0x5c00) == 0x2a, "MMC5 permits CPU ExRAM writes in-frame");
    for (unsigned i = 0; i < 3; ++i) cart.clock_m2(i);
    require(peek(0x5204) & 0x40, "MMC5 stays in-frame through two idle CPU cycles");
    cart.clock_m2(3);
    require(!(peek(0x5204) & 0x40), "MMC5 leaves the frame after three idle CPU cycles");
    for (unsigned line = 0; line < 2; ++line) {
        for (unsigned i = 0; i < 3; ++i)
            fetch(std::uint16_t(0x2000), PpuFetch::DummyNametable, 338);
        fetch(std::uint16_t(0x23c0), PpuFetch::BackgroundAttribute, 4);
    }
    require(cart.irq(), "MMC5 re-arms the scanline counter after leaving the frame");
    cart.ppu_status_read(0x80);
    require(!cart.irq() && !(peek(0x5204) & 0x40), "MMC5 resets the counter and IRQ on vblank PPUSTATUS");

    write(0x5104, 2);
    write(0x5c00, 0x81);
    write(0x5c22, 2);
    write(0x5fc0, 0x0c);
    write(0x5104, 1);
    write(0x5130, 1);
    require(fetch(std::uint16_t(0x2c00), PpuFetch::BackgroundNametable, 2) == 0x44 &&
            fetch(std::uint16_t(0x2fc0), PpuFetch::BackgroundAttribute, 4) == 0xaa &&
            fetch(std::uint16_t(0), PpuFetch::BackgroundPattern, 6) == 0x96 &&
            nt(0x2fc0) == 0xaa, "MMC5 latches extended 4 KiB CHR bank even on fill mode");
    write(0x5107, 1);
    require(fetch(std::uint16_t(0x2fc0), PpuFetch::BackgroundAttribute, 4) == 0xaa && nt(0x2fc0) == 0x55,
            "MMC5 debugger reads do not substitute extended attributes");
    write(0x5200, 0xc2);
    write(0x5201, 11);
    write(0x5202, 3);
    require(fetch(std::uint16_t(0x2c00), PpuFetch::BackgroundNametable, 322) == 0x44 &&
            fetch(std::uint16_t(0x2c00), PpuFetch::BackgroundNametable, 2) == 2 &&
            fetch(std::uint16_t(0x2fc0), PpuFetch::BackgroundAttribute, 4) == 0xff &&
            fetch(std::uint16_t(0x20), PpuFetch::BackgroundPattern, 6) == 0xb2,
            "MMC5 right split substitutes the scrolled tile, palette and 4 KiB bank, preserving the CL fine row");
    write(0x5200, 0x82);
    require(fetch(std::uint16_t(0x2c00), PpuFetch::BackgroundNametable, 2) == 0x44 &&
            fetch(std::uint16_t(0x2c00), PpuFetch::BackgroundNametable, 322) == 0,
            "MMC5 left split substitutes the opposite side");
    write(0x2001, 0);
    require(fetch(std::uint16_t(0x2c00), PpuFetch::BackgroundNametable, 322) == 0x44,
            "MMC5 suppresses split and extended attribute substitutions with rendering disabled");
}

void mmc5_audio_state() {
    using namespace nespole::nes;
    auto image = make_rom({.mapper = 5});
    Cartridge cart;
    std::string error;
    require(cart.load(image.bytes, error), error);
    const auto write = [&](auto a, auto v) { cart.write_cpu(a, v, 0); };
    require(cart.audio() == 0.f, "MMC5 audio starts silent");
    write(0x5015, 3);
    write(0x5000, 0xdf);
    write(0x5004, 0xd7);
    write(0x5003, 0x18);
    write(0x5007, 0x18);
    require(cart.peek_cpu(0x5015).value == 3 && cart.audio() < -1.f, "MMC5 mixes both inverted pulses at period zero");
    for (unsigned i = 0; i < 14847; ++i) cart.clock_m2(i);
    require(cart.peek_cpu(0x5015).value == 3, "MMC5 length counters have not completed two 7424-cycle clocks");
    cart.clock_m2(14847);
    require(cart.peek_cpu(0x5015).value == 0 && cart.audio() == 0.f, "MMC5 length expires on its own frame divider");
    write(0x5011, 64);
    const auto dac = cart.audio();
    write(0x5010, 0x80);
    write(0x5011, 0);
    require(dac < 0.f && cart.audio() == dac && cart.irq(), "MMC5 zero DAC writes hold the level and raise PCM IRQ");
    require(cart.peek_cpu(0x5010).value == 0x80 && cart.irq() &&
            cart.read_cpu(0x5010).value == 0x80 && !cart.irq(), "MMC5 PCM IRQ only acknowledges on bus read");
    write(0x5010, 0x81);
    write(0x5114, 0x80);
    write(0x5011, 12);
    require(cart.audio() == dac && cart.peek_cpu(0x8000).value == 0 && !cart.irq(),
            "MMC5 read-mode PCM ignores writes and debugger reads");
    cart.read_cpu(0x8000);
    require(cart.irq() && cart.audio() == dac, "MMC5 reads a zero sample from PRG and raises PCM IRQ");
    write(0x5114, 0x81);
    cart.read_cpu(0x8000);
    require(!cart.irq() && cart.audio() > dac, "MMC5 nonzero PRG sample updates the DAC and clears the trip");

    Program program;
    program.wait_for(ppu_ready);
    program.store(0x5205, 255);
    program.store(0x5206, 254);
    program.store(0x5104, 2);
    program.store(0x5c00, 0x42);
    program.store(0x5015, 1);
    program.store(0x5000, 0xa2);
    program.store(0x5002, 0x80);
    program.store(0x5003, 0x08);
    program.store(0x5011, 0x24);
    program.store(0x5203, 3);
    program.store(0x5204, 0x80);
    program.store(0x2001, 8);
    program.wait_for(0);
    program.load(0x5204);
    program.store(0x2001, 0);
    program.store(0x5015, 0);
    program.store(0x5c00, 0xff);
    program.push_back(0x02);
    boot(image, program);
    Runner run(image.bytes);
    warm_ppu(run);
    run.cycles(140);
    require(run.cpu(0x5205) == 2 && run.cpu(0x5206) == 253, "MMC5 multiplies unsigned bytes to a 16-bit product");
    const auto state = run.save();
    const auto rendered = run.cycles(9000);
    require(rendered.samples > 0 && rendered.final_irq, "Real PPU fetches trigger MMC5 scanline IRQ");
    const auto pending = run.save();
    require(run.nes.debug_write(MemorySpace::Wram, 0, 1), "Release the MMC5 acknowledgment program");
    const auto ack = run.cycles(60);
    require(ack.initial_irq && !ack.final_irq && run.cpu(0x5c00) == 0xff,
            "The program acknowledges IRQ and modifies ExRAM after the snapshot");
    run.restore(pending);
    require(run.nes.mapper_irq() && run.cpu(0x5c00) == 0x42, "MMC5 state restores asserted IRQ and ExRAM");
    run.restore(state);
    require(run.cycles(9000) == rendered, "MMC5 round-trip replays identical expansion audio and IRQ timing");
}

void axrom() {
    auto image = make_rom({.mapper = 7, .prg_size = 0x10000, .chr_size = 0, .chr_ram = 7});
    Program program;
    program.store(0x8000, 0x11);
    program.push_back(0x02);
    boot(image, program, true);
    Runner run(image.bytes);
    require(run.nes.debug_write(MemorySpace::Ppu, 0x2000, 0xa1), "Seed lower CIRAM page");
    const auto initial = run.save();
    run.cycles(12);
    require(run.cpu(0x8000) == 4 && run.ppu(0x2000) != 0xa1, "AxROM switches both PRG and CIRAM page");
    require(run.nes.debug_write(MemorySpace::Ppu, 0x2c00, 0xb2) &&
            run.ppu(0x2000) == 0xb2 && run.ppu(0x2800) == 0xb2, "AxROM aliases all nametables to one page");
    run.restore(initial);
    require(run.cpu(0x8000) == 0 && run.ppu(0x2c00) == 0xa1, "AxROM snapshot restores PRG and CIRAM selection");

    image.prg()[0] = 0x10;
    for (unsigned sub : {1u, 2u}) {
        image.bytes[8] = sub << 4;
        Runner variant(image.bytes);
        require(variant.nes.debug_write(MemorySpace::Ppu, 0x2000, 0xa1), "Seed the AxROM variant's lower page");
        variant.cycles(12);
        require(variant.cpu(0x8000) == (sub == 2 ? 0x10 : 4) && variant.ppu(0x2000) != 0xa1,
                "AxROM conflicts can suppress the PRG bank bit without suppressing the CIRAM bit");
    }
}

void vrc7() {
    using namespace nespole::nes;
    for (const unsigned sub : {0u, 1u, 2u}) {
        const unsigned select = sub == 1 ? 8 : 16;
        auto image = make_rom({.mapper = 85, .submapper = sub, .prg_size = 0x80000, .chr_size = 0x40000,
                               .format = sub ? RomFormat::Nes2 : RomFormat::INes,
                               .flags = 2, .prg_ram = sub ? 0x70u : 0u});
        Cartridge cart;
        std::string error;
        require(cart.load(image.bytes, error), error);
        const auto write = [&](unsigned a, std::uint8_t v) { cart.write_cpu(a, v, 0); };
        const auto tick = [&](unsigned n) { while (n--) cart.clock_m2(0); };
        write(0x8000, 0xc1);
        write(0x8000 | select, 2);
        write(0x9000, 3);
        const unsigned alternate = select ^ 0x18;
        write(0x8000 | alternate, 4);
        require(cart.peek_cpu(0x8000).value == (sub ? 4 : 1) &&
                cart.peek_cpu(0xa000).value == (sub ? 2 : 4) &&
                cart.peek_cpu(0xc000).value == 3 && cart.peek_cpu(0xe000).value == 63,
                "VRC7 PRG banking masks to six bits and decodes the board's select line");
        for (unsigned slot = 0; slot < 8; ++slot) {
            write(0xa000 + (slot / 2) * 0x1000 + (slot & 1) * select, 0xf8 + slot);
            require(cart.read_chr(slot * 0x400) == 0xf8 + slot, "VRC7 switches eight independent 1 KiB banks");
        }
        const std::array<std::array<unsigned, 4>, 4> pages{{{0, 1, 0, 1}, {0, 0, 1, 1},
                                                           {0, 0, 0, 0}, {1, 1, 1, 1}}};
        for (unsigned mode = 0; mode < 4; ++mode) {
            write(0xe000, mode);
            for (unsigned page = 0; page < 4; ++page)
                require(cart.nametable(0x2000 + page * 0x400) == pages[mode][page] * 0x400,
                        "VRC7 supports all four CIRAM layouts");
        }
        require(!cart.peek_cpu(0x6000).mask, "VRC7 WRAM starts disabled");
        write(0xe000, 0x80);
        write(0x6000, 0xab);
        write(0x7fff, 0xcd);
        write(0xe000, 0);
        write(0x6000, 0);
        write(0xe000, 0x80);
        require(cart.peek_cpu(0x6000).value == 0xab && cart.peek_cpu(0x7fff).value == 0xcd,
                "VRC7 WRAM spans 8 KiB and ignores disabled writes");
        Runner battery(image.bytes);
        require(battery.nes.battery_ram().size() == 8192, "VRC7 exposes the header's 8 KiB battery RAM");

        write(0xe000 | select, 0xfe);
        write(0xf000, 7);
        tick(1);
        require(!cart.irq(), "VRC7 cycle IRQ waits for overflow");
        tick(1);
        require(cart.irq(), "VRC7 cycle IRQ asserts on overflow");
        write(0xf000 | select, 0);
        require(!cart.irq(), "VRC7 acknowledgement clears the cycle IRQ");
        tick(2);
        require(cart.irq(), "VRC7 acknowledges with re-enable and reloads the latch on overflow");
        write(0xe000 | select, 0xff);
        write(0xf000, 2);
        tick(113);
        require(!cart.irq(), "VRC7 scanline IRQ waits 341 PPU dots");
        tick(1);
        require(cart.irq(), "VRC7 scanline IRQ asserts on CPU cycle 114");
        write(0xf000 | select, 0);
        tick(228);
        require(!cart.irq(), "VRC7 acknowledges without re-enable");

        const auto fm = [&](unsigned reg, std::uint8_t value) {
            write(0x9000 | select, reg);
            tick(6);
            write(0x9020 | select, value);
            tick(42);
        };
        const auto note = [&](unsigned channel) {
            fm(0x30 + channel, 0x10);
            fm(0x10 + channel, 0x22);
            fm(0x20 + channel, 0x19);
        };
        note(5);
        const auto activity = [&] {
            float peak{};
            for (unsigned i = 0; i < 200; ++i) {
                tick(36);
                peak = std::max(peak, std::abs(cart.audio()));
            }
            return peak;
        };
        require(sub == 1 ? activity() == 0 : activity() > 0.02f, "VRC7 FM only reaches the audio-equipped boards");
        write(0xe000, 0x40);
        require(cart.audio() == 0, "VRC7 audio reset silences a note immediately");
        note(5);
        require(activity() == 0, "VRC7 ignores FM writes held in reset");
        write(0xe000, 0);
        require(activity() == 0, "VRC7 does not restore a previous key-on after audio reset");
        if (sub != 1) {
            constexpr std::array<std::uint8_t, 8> patch{0x21, 0x21, 0x00, 0x01, 0xf0, 0xf0, 0x07, 0x07};
            for (unsigned i = 0; i < patch.size(); ++i) fm(i, patch[i]);
            fm(0x35, 0);
            fm(0x15, 0x22);
            fm(0x25, 0x19);
            require(activity() > 0.02f, "VRC7 plays a user-programmed instrument");
        }
    }

    auto image = make_rom({.mapper = 85, .submapper = 2});
    Program program;
    for (const auto& [reg, value] : std::array<std::pair<int, int>, 3>{{{0x30, 0x10}, {0x10, 0x22}, {0x20, 0x19}}}) {
        program.store(0x9010, reg);
        program.insert(program.end(), 3, 0xea);
        program.store(0x9030, value);
        program.insert(program.end(), 21, 0xea);
    }
    const auto loop = 0xe100 + program.size();
    program.insert(program.end(), {0x4c, std::uint8_t(loop), std::uint8_t(loop >> 8)});
    boot(image, program);
    Runner run(image.bytes);
    const auto init = run.cycles(329);
    require(std::ranges::count_if(init.writes, [](const auto& w) { return w.address == 0x9030; }) == 3,
            "A real 6502 program reaches the VRC7 data port");
    const auto snapshot = run.save();
    const auto trace = run.cycles(12000);
    const auto end = run.save();
    run.restore(snapshot);
    require(run.cycles(12000) == trace && run.save() == end, "VRC7 FM samples and chip phase survive a save/load");
    image.bytes[8] = 0x10;
    Runner silent(image.bytes);
    silent.cycles(329);
    require(silent.cycles(12000).audio_hash != trace.audio_hash, "VRC7a FM reaches the console mixer");
    require(!find_mapper({85, 3}), "Undefined VRC7 submappers are not accepted");
}

void vrc7_audio_resampling() {
    auto image = make_rom({.mapper = 85, .submapper = 2});
    Program program;
    const auto fm = [&](unsigned reg, std::uint8_t value) {
        program.store(0x9010, reg);
        program.insert(program.end(), 3, 0xea);
        program.store(0x9030, value);
        program.insert(program.end(), 21, 0xea);
    };
    constexpr std::array<std::uint8_t, 8> sine_patch{0x21, 0x21, 0x3f, 0, 0xf0, 0xf0, 0x07, 0x07};
    for (unsigned i = 0; i < sine_patch.size(); ++i) fm(i, sine_patch[i]);
    fm(0x10, 0);
    fm(0x20, 0x1f);
    const auto loop = 0xe100 + program.size();
    program.insert(program.end(), {0x4c, std::uint8_t(loop), std::uint8_t(loop >> 8)});
    boot(image, program);
    Runner run(image.bytes);
    run.nes.set_audio_mute(0x1f);
    for (unsigned i = 0; i < 10; ++i) run.nes.step(Step::Frame);
    constexpr unsigned output_rate = 48000;
    std::vector<float> samples;
    while (samples.size() < output_rate) {
        run.nes.step(Step::Frame);
        const auto frame = run.nes.audio_samples();
        require(!frame.empty(), "VRC7 spectrum test captures mixed audio");
        samples.insert(samples.end(), frame.begin(), frame.end());
    }
    const auto amplitude = [&](double hz) {
        double re{}, im{};
        for (unsigned i = 0; i < output_rate; ++i) {
            const double t = 2 * std::numbers::pi * i / output_rate;
            const double sample = samples[i] * (0.5 - 0.5 * std::cos(t));
            re += sample * std::cos(hz * t);
            im += sample * std::sin(hz * t);
        }
        return 4 * std::hypot(re, im) / output_rate;
    };
    constexpr double opll_rate = 1789773.0 / 36;
    // F-number 256, block 7 and multiplier 1 give a tone at 1/16 of the OPLL frame rate.
    constexpr double tone = opll_rate / 16;
    constexpr double image_offset = opll_rate - output_rate;
    const auto fundamental = amplitude(tone);
    require(fundamental > 0.05, "VRC7 spectrum test hears the programmed tone");
    require(amplitude(tone - image_offset) < fundamental * 0.005 &&
            amplitude(tone + image_offset) < fundamental * 0.005,
            "VRC7 suppresses folded images from the native FM sample rate");
}

void vrc6(unsigned mapper) {
    using namespace nespole::nes;
    const auto address = [mapper](unsigned a) {
        return std::uint16_t(mapper == 26 ? (a & ~3u) | ((a & 1) << 1) | ((a & 2) >> 1) : a);
    };
    auto image = make_rom({.mapper = mapper, .prg_size = 0x40000, .chr_size = 0x40000,
                           .flags = 2, .prg_ram = 0x70});
    Cartridge cart;
    std::string error;
    const auto loaded = cart.load(image.bytes, error);
    require(loaded, error);
    const auto write = [&](unsigned a, std::uint8_t v) { cart.write_cpu(address(a), v, 0); };
    const auto tick = [&](unsigned count) { while (count--) cart.clock_m2(0); };
    write(0x8ffb, 0xfe);
    write(0xcffa, 0xf1);
    require(cart.peek_cpu(0x8000).value == 28 && cart.peek_cpu(0xbfff).value == 29 &&
            cart.peek_cpu(0xc000).value == 17 && cart.peek_cpu(0xe000).value == 31,
            "VRC6 masks and mirrors PRG registers and fixes the last 8 KiB");
    write(0x6000, 0x12);
    require(!cart.peek_cpu(0x6000).mask, "VRC6 starts with WRAM disabled");
    write(0xb003, 0xa0);
    require(cart.peek_cpu(0x6000).value == 0, "Disabled WRAM ignores writes");
    write(0x6000, 0x42);
    write(0xb003, 0x20);
    require(!cart.peek_cpu(0x6000).mask, "VRC6 disabled WRAM floats");
    write(0xb003, 0xa0);
    require(cart.peek_cpu(0x6000).value == 0x42, "VRC6 WRAM retains its contents");

    for (unsigned bank = 0; bank < 8; ++bank) write(0xdff0 + (bank % 4) + (bank / 4) * 0x1000, 2 * bank + 3);
    const auto pattern = [&](std::array<int, 8> expected) {
        for (unsigned i = 0; i < expected.size(); ++i)
            require(cart.read_chr(i * 0x400) == expected[i], "VRC6 pattern table bank wiring");
    };
    pattern({3, 5, 7, 9, 11, 13, 15, 17});
    write(0xb003, 0x21);
    pattern({2, 3, 4, 5, 6, 7, 8, 9});
    write(0xb003, 0x01);
    pattern({3, 3, 5, 5, 7, 7, 9, 9});
    for (auto mode : {0x22, 0x23}) {
        write(0xb003, mode);
        pattern({3, 5, 7, 9, 10, 11, 12, 13});
    }
    std::array<std::uint8_t, 2048> ciram{};
    ciram[0] = 0x80;
    ciram[1024] = 0x81;
    const auto nametables = [&](unsigned mode, std::array<int, 4> expected) {
        write(0xb003, mode);
        for (unsigned i = 0; i < expected.size(); ++i)
            require(cart.read_nametable(0x2000 + i * 0x400, ciram) == expected[i],
                    "VRC6 nametable bank wiring");
    };
    nametables(0x20, {0x80, 0x81, 0x80, 0x81});
    nametables(0x24, {0x80, 0x80, 0x81, 0x81});
    nametables(0x28, {0x80, 0x80, 0x80, 0x80});
    nametables(0x2c, {0x81, 0x81, 0x81, 0x81});
    nametables(0x31, {11, 13, 15, 17});
    nametables(0x32, {15, 17, 15, 17});
    nametables(0x33, {14, 16, 15, 17});
    nametables(0x34, {14, 16, 15, 17});
    require(cart.read_nametable(0x3000, ciram) == 14 && !cart.write_nametable(0x2000, 0, ciram),
            "VRC6 CHR-ROM nametables mirror at $3000 and reject writes");
    write(0xe003, 18);
    nametables(0x00, {0x81, 0x81, 0x80, 0x80});

    write(0xf000, 0xfe);
    write(0xf001, 7);
    tick(1);
    require(!cart.irq(), "VRC6 cycle IRQ waits for counter overflow");
    tick(1);
    require(cart.irq(), "VRC6 cycle IRQ asserts on overflow");
    write(0xf002, 0);
    tick(1);
    require(!cart.irq(), "VRC6 acknowledges IRQ without reloading");
    tick(1);
    require(cart.irq(), "VRC6 overflow reloads and A=1 keeps it running");
    write(0xf000, 0xfd);
    write(0xf001, 2);
    tick(340);
    require(!cart.irq(), "VRC6 scanline IRQ has not elapsed after 340 CPU cycles");
    tick(1);
    require(cart.irq(), "VRC6 scanline IRQ clocks after 114+114+113 cycles");
    write(0xf002, 0);
    tick(341);
    require(!cart.irq(), "VRC6 A=0 disables IRQ counting on acknowledge");

    cart.power();
    write(0x9000, 0x0f);
    write(0x9001, 0x20);
    write(0x9003, 6);
    write(0x9002, 0x80);
    require(cart.audio() == 0.f, "VRC6 pulse starts in the silent part of the duty cycle");
    tick(14);
    require(cart.audio() == 0.f, "VRC6 pulse outputs silence outside its duty");
    write(0x9003, 7);
    tick(30);
    require(cart.audio() == 0.f, "VRC6 halt freezes the pulse phase");
    write(0x9003, 6);
    tick(1);
    require(cart.audio() == -1.f, "VRC6 x256 resumes the halted phase and peaks at one inverted APU pulse");
    write(0x9003, 7);
    tick(30);
    require(cart.audio() == -1.f, "VRC6 halt retains nonzero DAC output");
    write(0x9003, 2);
    tick(45);
    require(cart.audio() == 0.f, "VRC6 x16 shifts the period and retains the divider cadence");
    tick(1);
    require(cart.audio() == -1.f, "VRC6 x16 yields a three-clock divider for period 32");
    write(0x9002, 0);
    write(0x9002, 0x80);
    require(cart.audio() == 0.f, "VRC6 pulse restarts silently even with a partially elapsed divider");
    tick(44);
    require(cart.audio() == 0.f, "VRC6 pulse restart keeps the remaining divider count");
    tick(1);
    require(cart.audio() == -1.f, "VRC6 pulse outputs volume at the end of the restarted duty cycle");
    write(0x9002, 0);
    write(0xa000, 0x8f);
    write(0xa002, 0x80);
    write(0xb000, 8);
    write(0xb002, 0x80);
    for (unsigned step = 0; step < 28; ++step) {
        require(cart.audio() == -float(15 + (step % 14) / 2) / 15.f,
                "VRC6 mixes constant pulse with six alternate saw additions before reset");
        tick(1);
    }
    write(0xb000, 63);
    tick(10);
    require(cart.audio() == -22.f / 15.f, "VRC6 saw accumulator wraps at eight bits");

    Program program;
    program.store(0xb003, 0xa0);
    program.store(0x7123, 0x42);
    program.store(0x9000, 0x7f);
    program.store(address(0x9001), 0x40);
    program.store(address(0x9002), 0x80);
    program.store(0xf000, 0xff);
    program.store(address(0xf001), 2);
    program.push_back(0x02);
    boot(image, program);
    Runner run(image.bytes);
    run.cycles(90);
    const auto battery = run.nes.battery_ram();
    require(battery.size() == 0x2000 && battery[0x1123] == 0x42,
            "VRC6 WRAM uses cartridge battery storage");
    const auto state = run.save();
    const auto trace = run.cycles(2048);
    require(!trace.initial_irq && trace.final_irq && trace.irq_edges.size() == 1,
            "VRC6 drives mapper IRQ from the CPU clock even with rendering off");
    const auto end_state = run.save();
    run.restore(state);
    require(run.cycles(2048) == trace && run.save() == end_state,
            "VRC6 state restores the IRQ prescaler and audio samples mid-waveform");
    run.restore(state);
    run.nes.set_audio_mute(Apu::expansion_mute);
    require(run.cycles(2048).audio_hash != trace.audio_hash, "VRC6 reaches the expansion audio mixer");
}

void latch_mapper(unsigned mapper) {
    auto image = make_rom({.mapper = mapper, .prg_size = 0x10000, .chr_size = 0x4000, .flags = 1});
    Program program;
    program.wait_for(ppu_ready);
    program.store(0xa000, 2);
    program.store(0xb000, 1);
    program.store(0xc000, 2);
    program.ppu_address(0x0fe9);
    program.load(0x2007);
    program.wait_for(0);
    program.ppu_address(0x0fe8);
    program.load(0x2007);
    program.wait_for(1);
    program.store(0xd000, 3);
    program.store(0xe000, 1);
    program.store(0xf000, 1);
    program.ppu_address(0x1fdf);
    program.load(0x2007);
    program.push_back(0x02);
    boot(image, program);
    Runner run(image.bytes);
    warm_ppu(run);
    run.cycles(60);
    require(run.cpu(0x8000) == (mapper == 9 ? 2 : 4) && run.cpu(0xe000) == 7,
            "MMC2 and MMC4 switch PRG at different bank granularities");
    require(run.ppu(0x0000) == (mapper == 9 ? 4 : 8), "Only MMC4 latches on the wider $0FE9 trigger");
    require(run.ppu(0x0fe8) == (mapper == 9 ? 7 : 11) &&
            run.ppu(0x0000) == (mapper == 9 ? 4 : 8), "A peek at a trigger never changes the latch");
    require(run.nes.debug_write(MemorySpace::Wram, 0, 1), "Release the latch test program");
    run.cycles(40);
    require(run.ppu(0x0000) == 8, "Both mappers latch on the real PPU read at $0FE8");
    require(run.cpu(0x2007) == (mapper == 9 ? 7 : 11), "The trigger fetch itself still sees the old CHR bank");
    require(run.nes.debug_write(MemorySpace::Ppu, 0x2000, 0x3e) && run.ppu(0x2400) != 0x3e,
            "MMC2/MMC4 start with the header's vertical mirroring");
    const auto before_latch = run.save();
    require(run.nes.debug_write(MemorySpace::Wram, 1, 1), "Release the high pattern-table test");
    run.cycles(60);
    require(run.ppu(0x1000) == 12 && run.cpu(0x2007) == 7 && run.ppu(0x2400) == 0x3e,
            "The high latch covers the whole trigger range and mirroring responds independently");
    run.restore(before_latch);
    require(run.ppu(0x1000) == 0 && run.ppu(0x2400) != 0x3e,
            "MMC2/MMC4 restore both latches, CHR registers and mirroring");

    nespole::nes::Cartridge cart;
    auto legacy = make_rom({.mapper = mapper, .format = RomFormat::INes});
    std::string error;
    require(cart.load(legacy.bytes, error), error);
    cart.write_cpu(0x6000, 0x63, 0);
    require(mapper == 9 ? cart.peek_cpu(0x6000).mask == 0 : cart.peek_cpu(0x6000).value == 0x63,
            "Legacy MMC4 infers PRG RAM, while the console MMC2 board does not");
}

void bmc830928c() {
    auto image = make_rom({.mapper = 382, .prg_size = 0x100000, .chr_size = 0});
    image.prg()[0x13] = 5;
    image.prg()[0x2c] = 3;
    image.prg()[0x98000 + 0x30] = 4;
    Mmc1Board cart(image.bytes);
    const auto prg = [&](std::uint16_t a) { return cart.peek_cpu(a).value; };
    require(prg(0x8000) == 0 && prg(0xc000) == 14 && cart.nametable(0x2400) == 0x400,
            "382 powers on in vertical UNROM mode");
    cart.write(0x8013, 7);
    require(prg(0x8000) == 58 && prg(0xc000) == 62 && cart.nametable(0x2400) == 0,
            "382 address selects outer bank and mirroring; bus conflict masks the UNROM bank");
    cart.write(0x802c, 7);
    require(prg(0x8000) == 72 && prg(0xc000) == 74, "382 selects and locks a 32 KiB BNROM bank");
    cart.write(0x8030, 7);
    require(prg(0x8000) == 64 && cart.nametable(0x2400) == 0x400,
            "382 locked outer register ignores mode, bank and mirroring changes");
    cart.reset();
    cart.write(0x802c, 3);
    require(prg(0x8000) == 76 && prg(0xc000) == 78,
            "382 reset unlocks the outer latch; the BNROM bank also sees bus conflicts");
    cart.write(0x8030, 7);
    require(prg(0x8000) == 64, "382 locked outer latch still accepts data writes to the inner latch");
}

void check_vrc4e_irq(Mmc1Board& cart, std::uint8_t control, bool clear_only = false) {
    const auto write = [&](std::uint16_t a, std::uint8_t v) {
        cart.write_cpu(a, v, ++cart.cycle);
        cart.clock_m2(cart.cycle);
    };
    write(0xf040, 15);
    write(0xf044, 15);
    write(0xf048, control);
    const unsigned period = (control & 4) ? 1 : 114;
    for (unsigned i = 1; i < period; ++i) cart.clock_m2(++cart.cycle);
    require(!cart.irq(), "VRC4e IRQ waits for the first counter tick after register writes");
    cart.clock_m2(++cart.cycle);
    require(cart.irq(), "VRC4e IRQ asserts on overflow");
    write(0xf04c, 0);
    require(!cart.irq(), "VRC4e IRQ acknowledges the pending interrupt");
    for (unsigned i = 0; i < period - (period > 1); ++i) cart.clock_m2(++cart.cycle);
    require(cart.irq() == clear_only, "VRC4e IRQ counter continues only on clear-only boards when repeat is clear");
}

void shui_guan_pipe() {
    Mmc1Board cart({.mapper = 183, .prg_size = 0x40000, .chr_size = 0x40000, .format = RomFormat::INes});
    cart.write(0x7ffa, 5);
    require(cart.peek_cpu(0x6000).value == 10 && cart.peek_cpu(0x7fff).value == 10,
            "183 maps a read-only 8 KiB PRG bank selected by the write address");
    cart.write(0x8800, 3);
    cart.write(0xa000, 5);
    require(cart.peek_cpu(0x8000).value == 3 && cart.peek_cpu(0xa000).value == 5 &&
            cart.peek_cpu(0xc000).value == 30, "183 uses standard VRC4 PRG decode, not a third PRG register");
    cart.write(0xb008, 7);
    cart.write(0xb00c, 3);
    require(cart.read_chr(0x0400) == 0x37, "183 uses VRC4e address pins for CHR");
    check_vrc4e_irq(cart, 6);
}

void ctc31() {
    Mmc1Board cart({.mapper = 222, .prg_size = 0x40000, .chr_size = 0x40000});
    cart.write(0x8120, 6);
    cart.write(0x8121, 7);
    cart.write(0xa100, 9);
    cart.write(0x9100, 1);
    require(cart.peek_cpu(0x8000).value == 6 && cart.peek_cpu(0xa000).value == 9 &&
            cart.peek_cpu(0xe000).value == 31 && cart.nametable(0x2400) == 0,
            "222 masks PRG and mirroring writes with $F003");
    cart.write(0xc012, 0xb3);
    cart.write(0xc013, 0x2c);
    require(cart.read_chr(0x0c00) == 0xb3, "222 writes a full CHR bank byte on even addresses only");
    cart.write(0xf080, 0);
    cart.write(0xf081, 0xed);
    cart.write(0xf082, 0);
    for (unsigned i = 1; i < 192; ++i) cart.clock_m2(++cart.cycle);
    require(!cart.irq(), "222 IRQ cascades on prescaler bit 6 rising edges");
    cart.clock_m2(++cart.cycle);
    require(cart.irq(), "222 IRQ asserts when both counters reach terminal count");
    cart.write(0xf083, 0);
    require(cart.irq(), "222 $F003 does not acknowledge the IRQ");
    cart.write(0xf081, 0);
    require(!cart.irq(), "222 $F001 acknowledges the external IRQ");
}

void l1a16() {
    Mmc1Board cart({.mapper = 384, .prg_size = 0x80000, .chr_size = 0x80000});
    cart.write(0x6002, 1);
    require(cart.peek_cpu(0x6802).value == 1 && cart.peek_cpu(0x7002).mask == 0 &&
            cart.peek_cpu(0xe000).value == 15, "384 maps 2 KiB WRAM mirrored only in $6000-$6FFF");
    cart.write(0x6802, 0x05);
    cart.write(0x8000, 0x13);
    cart.write(0xb000, 9);
    cart.write(0xb004, 0x18);
    require(cart.peek_cpu(0x6002).value == 5 && cart.peek_cpu(0x8000).value == 19 &&
            cart.peek_cpu(0xe000).value == 31 && cart.read_chr(0x0000) == 0x89,
            "384 overlays WRAM and supplies both outer banks while masking inner bank bits");
    cart.write(0x6fff, 0x0b);
    cart.write(0x6802, 0);
    require(cart.peek_cpu(0x6002).value == 0 && cart.peek_cpu(0xe000).value == 63,
            "384 outer lock does not prevent the underlying RAM write");
    cart.write(0x9008, 2);
    require(cart.peek_cpu(0x6002).mask == 0 && cart.peek_cpu(0x8000).value == 62 &&
            cart.peek_cpu(0xc000).value == 51, "384 retains VRC4 WRAM gating and PRG swap");
    check_vrc4e_irq(cart, 2, true);
}

void datach_multicart() {
    using namespace nespole::nes;
    Mmc1Board cart({.mapper = 520, .prg_size = 0x80000, .chr_size = 0, .chr_ram = 7});
    cart.write(0x8000, 3);
    cart.write(0xb000, 0x0d);
    cart.write(0xb004, 0xff);
    cart.write(0xb008, 2);
    cart.write_chr(0x0400, 0x42);
    cart.write(0xc000, 5);
    cart.write_chr(0x0800, 0x56);
    require(cart.read_chr(0x0000) == 0x56 && cart.read_chr(0x0400) == 0x42,
            "520 uses the low CHR register's three RAM bank bits and ignores the high register");
    const auto fetch = [&](std::uint16_t a) {
        return cart.read_ppu({a, PpuBusPhase::Read, PpuFetch::BackgroundPattern, 0, 0, 0}, {});
    };
    require(fetch(0) == 0x56 && cart.peek_cpu(0x8000).value == 35 && cart.peek_cpu(0xe000).value == 63,
            "520 CHR slot 0 selects the upper 256 KiB for both switched and fixed PRG");
    require(fetch(0x0400) == 0x42 && cart.peek_cpu(0x8000).value == 3 && cart.peek_cpu(0xe000).value == 31,
            "520 another PPU slot can change the PRG outer bank without a CPU write");
    check_vrc4e_irq(cart, 6);
}

void ax40g() {
    Mmc1Board cart({.mapper = 527, .prg_size = 0x40000, .chr_size = 0x40000});
    cart.write(0xb000, 5);
    cart.write(0xb001, 8);
    cart.write(0xb002, 6);
    cart.write(0xb003, 7);
    cart.write(0x9000, 0);
    require(cart.read_chr(0x0000) == 0x85 && cart.read_chr(0x0400) == 0x76,
            "527 VRC2b assembles low/high CHR nibbles on CPU A0/A1");
    require(cart.nametable(0x2000) == 0x400 && cart.nametable(0x2400) == 0x400 &&
            cart.nametable(0x2800) == 0 && cart.nametable(0x2c00) == 0,
            "527 independently maps the two CIRAM pairs from CHR A17");
    cart.write(0xb003, 8);
    require(cart.nametable(0x2800) == 0x400, "527 CHR register can select one-screen mirroring");
    cart.write(0xf000, 0xff);
    cart.write(0xf002, 6);
    cart.clock_m2(++cart.cycle);
    require(!cart.irq(), "527 VRC2 has no IRQ");
}

void vrc_addressing() {
    struct Variant {
        unsigned mapper, submapper, low, high, alternate_low{}, alternate_high{};
    };
    constexpr Variant variants[]{
        {21, 0, 2, 4, 0x40, 0x80}, {21, 1, 2, 4}, {21, 2, 0x40, 0x80},
        {22, 0, 2, 1},
        {23, 0, 1, 2, 4, 8}, {23, 1, 1, 2}, {23, 2, 4, 8}, {23, 3, 1, 2},
        {25, 0, 2, 1, 8, 4}, {25, 1, 2, 1}, {25, 2, 8, 4}, {25, 3, 2, 1},
        {27, 0, 1, 2},
    };
    for (auto [mapper, submapper, low, high, alternate_low, alternate_high] : variants) {
        const bool vrc2 = mapper == 22 || submapper == 3;
        const bool legacy = alternate_low != 0;
        auto image = make_rom({.mapper = mapper, .submapper = submapper, .prg_size = 0x10000,
                               .chr_size = legacy ? 0x20000u : 0x80000u,
                               .format = legacy || mapper == 27 ? RomFormat::INes : RomFormat::Nes2});
        if (!legacy) image.chr()[0x115 * 0x400] = 0xab;
        Program program;
        program.store(0x8fff, 3);
        program.store(0xafff, 4);
        program.store(0xb000, 5);
        program.store(0xb000 | low, 0x11);
        // Legacy images use both pin pairs (including a write driving both
        // copies of the same pin).
        program.store(0xb000 | high | alternate_high, 7);
        program.store(0xb000 | high | (legacy ? alternate_low : low), 2);
        program.store(0x9000 | high, 2);
        program.store(0x9000, 3);
        if (vrc2) {
            program.store(0xf000, 0x0f);
            program.store(0xf000 | low, 0x0f);
            program.store(0xf000 | high, 6);
        }
        program.push_back(0x02);
        boot(image, program);
        Runner run(image.bytes);
        run.cycles(64);
        require(run.cpu(0x8000) == (vrc2 ? 3 : 6) && run.cpu(0xa000) == 4 &&
                run.cpu(0xc000) == (vrc2 ? 6 : 3) && run.cpu(0xe000) == 7,
                "VRC PRG select, fixed banks and VRC4 swap");
        require(run.ppu(0) == (mapper == 22 ? 10 : vrc2 || legacy ? 0x15 : 0xab) &&
                run.ppu(0x400) == (mapper == 22 ? 19 : 0x27), "VRC CHR pins and high bank bits");
        require(run.nes.debug_write(MemorySpace::Ppu, 0x2400, 0xa5) &&
                run.ppu(0x2000) == 0xa5 && run.ppu(0x2800) == (vrc2 ? 0 : 0xa5),
                "VRC2 ignores the upper mirroring bit; VRC4 selects one-screen upper");
        if (vrc2) require(!run.nes.mapper_irq(), "VRC2 ignores the VRC4 IRQ registers");
    }

    auto unknown = make_rom({.mapper = 21, .submapper = 3});
    Nes nes;
    std::string error;
    require(!nes.load_rom(unknown.bytes, error) && error == "Unsupported NES mapper 21 submapper 3",
            "An unknown VRC submapper never falls back to combined pin decoding");
}

void vrc_legacy_mirroring() {
    for (unsigned mapper : {21u, 23u, 25u}) {
        for (auto format : {RomFormat::INes, RomFormat::Nes2}) {
            auto image = make_rom({.mapper = mapper, .submapper = format == RomFormat::Nes2 ? 1u : 0u,
                                   .format = format});
            Program program;
            program.store(0x9000, 0xff);
            program.push_back(0x02);
            boot(image, program);
            Runner run(image.bytes);
            run.cycles(12);
            require(run.nes.debug_write(MemorySpace::Ppu, 0x2000, 0xa5) && run.ppu(0x2400) == 0xa5 &&
                    run.ppu(0x2800) == (mapper != 21 && format == RomFormat::INes ? 0 : 0xa5),
                    "The legacy VRC2 $FF write selects horizontal mirroring only for ambiguous VRC2/VRC4 boards");
        }
    }
}

void cc21() {
    for (const auto format : {RomFormat::INes, RomFormat::Nes2}) {
        for (const auto chr_size : {0x2000u, 0x4000u}) {
            auto image = make_rom({.mapper = 27, .chr_size = chr_size, .format = format});
            Program program;
            program.store(0x8000, 1);
            program.wait_for(0);
            program.store(0x9002, 1);
            program.wait_for(1);
            program.store(0xb001, 0);
            program.push_back(0x02);
            boot(image, program);
            Runner run(image.bytes);
            require(run.ppu(0) == 0 && run.ppu(0x1000) == (chr_size == 0x2000 ? 0 : 4),
                    "CC-21 resets to the first CHR bank");
            run.cycles(6);
            require(run.cpu(0x8000) == 0 && run.cpu(0xa000) == 1 &&
                    run.cpu(0xc000) == 2 && run.cpu(0xe000) == 3, "CC-21 always maps one fixed 32 KiB PRG bank");
            require(run.ppu(0) == (chr_size == 0x2000 ? 4 : 8) &&
                    run.ppu(0x1000) == (chr_size == 0x2000 ? 4 : 12), "CC-21 uses data D0 at $8000");
            require(run.nes.debug_write(MemorySpace::Ppu, 0x2400, 0xa5) && run.ppu(0x2000) == 0xa5,
                    "CC-21 selects upper one-screen mirroring");
            require(run.nes.debug_write(MemorySpace::Wram, 0, 1), "Release CC-21 even-address write");
            run.cycles(18);
            require(run.ppu(0) == 0 && run.ppu(0x2000) == 0, "CC-21 uses address A0 at other addresses");
            require(run.nes.debug_write(MemorySpace::Wram, 1, 1), "Release CC-21 odd-address write");
            run.cycles(18);
            require(run.ppu(0x2000) == 0xa5 && !run.nes.mapper_irq(), "CC-21 selects the upper page again");
        }
    }
}

void vrc_ram() {
    for (unsigned mapper : {22u, 23u, 25u}) {
        auto image = make_rom({.mapper = mapper, .submapper = mapper == 22 ? 0u : 3u,
                               .prg_ram = mapper == 25 ? 7u : 0u});
        Program program;
        program.store(0x6000, 0x53);
        program.load(0x6100);
        program.insert(program.end(), {0x85, 0});
        program.load(0x6000);
        program.insert(program.end(), {0x85, 1});
        program.load(0x7000);
        program.insert(program.end(), {0x85, 2});
        program.push_back(0x02);
        boot(image, program);
        Runner run(image.bytes);
        run.cycles(40);
        require(run.cpu(0) == (mapper == 23 ? 0x61 : mapper == 22 ? 0x60 : 0) &&
                run.cpu(1) == (mapper == 23 ? 0x61 : mapper == 22 ? 0x60 : 0x53) &&
                run.cpu(2) == (mapper == 25 ? 0 : 0x70), "VRC2 latch, grounded pin, and external WRAM");
    }

    auto image = make_rom({.mapper = 21, .submapper = 1, .prg_ram = 7});
    Program program;
    program.store(0x9004, 1);
    program.store(0x7000, 0x53);
    program.store(0x9004, 0);
    program.store(0x7000, 0xa6);
    program.load(0x7000);
    program.insert(program.end(), {0x85, 0});
    program.store(0x9004, 1);
    program.push_back(0x02);
    boot(image, program);
    Runner run(image.bytes);
    run.cycles(50);
    require(run.cpu(0) == 0x70 && run.cpu(0x7000) == 0x53, "VRC4 WRAM enable gates reads and writes");

    image = make_rom({.mapper = 21, .submapper = 1, .prg_ram = 5});
    program.clear();
    program.store(0x9004, 1);
    program.store(0x6000, 0x53);
    program.load(0x6800);
    program.insert(program.end(), {0x85, 0});
    program.load(0x7000);
    program.insert(program.end(), {0x85, 1});
    program.push_back(0x02);
    boot(image, program);
    Runner small_ram(image.bytes);
    small_ram.cycles(40);
    require(small_ram.cpu(0) == 0x53 && small_ram.cpu(1) == 0x70,
            "VRC4 mirrors onboard 2 KiB RAM only within $6000-$6FFF");
}

void vrc_legacy_ram() {
    for (unsigned mapper : {21u, 25u}) {
        for (auto format : {RomFormat::INes, RomFormat::Nes2}) {
            auto image = make_rom({.mapper = mapper, .format = format});
            Program program;
            program.store(0x6000, 0x42);
            program.store(0x7fff, 0x53);
            program.load(0x7fff);
            program.insert(program.end(), {0x85, 0});
            program.push_back(0x02);
            boot(image, program);
            Runner run(image.bytes);
            run.cycles(24);
            if (format == RomFormat::INes)
                require(run.cpu(0x6000) == 0x42 && run.cpu(0) == 0x53,
                        "Legacy VRC4 defaults to 8 KiB of WRAM even with iNES byte 8 set to zero");
            else require(run.cpu(0) == 0x7f, "NES 2.0 VRC4 does not infer WRAM when no RAM is declared");
        }
    }
}

void vrc_legacy_microwire() {
    for (const bool declared : {false, true}) {
        auto image = make_rom({.mapper = 23, .format = RomFormat::INes});
        image.bytes[8] = declared ? 1 : 0;
        Program program;
        program.store(0x6000, 0x53);
        program.load(0x6100);
        program.insert(program.end(), {0x85, 0});
        program.load(0x7000);
        program.insert(program.end(), {0x85, 1});
        program.store(0x9002, 1);
        program.store(0x7100, 0x42);
        program.load(0x7100);
        program.insert(program.end(), {0x85, 2});
        program.store(0x9002, 0);
        program.load(0x6000);
        program.insert(program.end(), {0x85, 3});
        program.push_back(0x02);
        boot(image, program);
        Runner run(image.bytes);
        run.cycles(80);
        require(run.cpu(0) == (declared ? 0 : 0x61) && run.cpu(1) == (declared ? 0 : 0x70),
                "Legacy mapper 23 without declared WRAM powers on with the VRC2 latch and floating bus");
        require(run.cpu(2) == 0x42, "An explicit VRC4 enable selects WRAM on legacy mapper 23");
        require(run.cpu(3) == (declared ? 0x60 : 0x61),
                "Disabling WRAM reveals the previous Microwire value only on ambiguous boards");
    }

    auto image = make_rom({.mapper = 23, .format = RomFormat::INes});
    Program program;
    program.load(0x7000);
    program.insert(program.end(), {0x85, 0});
    program.load(0x71ff);
    program.insert(program.end(), {0x85, 1});
    program.push_back(0x02);
    boot(image, program);
    Bytes trainer(512);
    trainer.front() = 0x42;
    trainer.back() = 0x53;
    image.bytes[6] |= 4;
    image.bytes.insert(image.bytes.begin() + 16, trainer.begin(), trainer.end());
    Runner trained(image.bytes);
    trained.cycles(16);
    require(trained.cpu(0) == 0x42 && trained.cpu(1) == 0x53,
            "Legacy mapper 23 exposes the trainer at boot even without declared WRAM");
}

void vrc_irq(bool cycle_mode) {
    auto image = make_rom({.mapper = 23, .submapper = 1});
    Program program;
    program.store(0xf000, 0x0d);
    program.store(0xf001, 0x0f);
    program.store(0xf002, cycle_mode ? 7 : 3);
    program.wait_for(0);
    program.store(0xf003, 0);
    program.wait_for(1);
    program.store(0xf002, 0);
    program.push_back(0x02);
    boot(image, program);
    Runner run(image.bytes);
    const auto snapshot = [&] {
        const auto control = run.cycles(18);
        require(control.writes.size() == 3 && control.writes.back().address == 0xf002 && !control.final_irq,
                "VRC4 loads and enables the IRQ counter");
        return std::pair{control.writes.back().cycle, run.save()};
    }();
    const auto& [enable, state] = snapshot;
    const auto first = run.cycles(cycle_mode ? 9 : 350);
    require(first.irq_edges == std::vector{IrqEdge{enable + (cycle_mode ? 3 : 341), true}},
            "VRC4 IRQ overflows on the third M2 cycle or third prescaled tick (114+114+113)");
    run.restore(state);
    require(run.cycles(cycle_mode ? 9 : 350) == first, "VRC4 snapshot restores IRQ timing");
    require(run.nes.debug_write(MemorySpace::Wram, 0, 1), "Release VRC4 IRQ acknowledgement");
    const auto ack = run.cycles(cycle_mode ? 30 : 350);
    require(ack.writes.size() == 1, "VRC4 program writes the acknowledgement register");
    const auto ack_cycle = ack.writes[0].cycle;
    const auto next_irq = cycle_mode ? ack_cycle + (3 - (ack_cycle - enable) % 3) : enable + 682;
    require(ack.irq_edges == std::vector{IrqEdge{ack_cycle, false}, IrqEdge{next_irq, true}},
            "VRC4 acknowledge clears the line and keeps the running counter and prescaler");
    require(run.nes.debug_write(MemorySpace::Wram, 1, 1), "Release VRC4 IRQ disable");
    const auto stop = run.cycles(400);
    require(stop.writes.size() == 1 && stop.irq_edges == std::vector{IrqEdge{stop.writes[0].cycle, false}},
            "VRC4 IRQ control can acknowledge and disable the IRQ");
}

void ax5705() {
    auto image = make_rom({.mapper = 530, .prg_size = 0x20000, .chr_size = 0x80000});
    image.chr()[0x145 * 0x400] = 0x9d;
    Runner run(image.bytes);
    auto& cart = nespole::nes::MapperBusTestAccess::cartridge(run.nes);
    cart.write_cpu(0x8004, 0x02, 0);
    cart.write_cpu(0xb004, 0x08, 1);
    require(run.cpu(0x8000) == 8 && run.cpu(0xa000) == 2 &&
            run.cpu(0xc000) == 14 && run.cpu(0xe000) == 15,
            "AX5705 remaps CPU A3 to VRC A12 and swaps PRG A14/A16");
    cart.write_cpu(0x800a, 2, 2);
    require(run.cpu(0x8000) == 14 && run.cpu(0xc000) == 8, "AX5705 preserves VRC4 PRG swap");
    cart.write_cpu(0x8008, 3, 3);
    require(cart.nametable(0x2000) == 0x400 && cart.nametable(0x2c00) == 0x400,
            "AX5705 one-screen mirroring is decoded through CPU A3");
    cart.write_cpu(0xa008, 5, 4);
    cart.write_cpu(0xa009, 0x12, 5);
    cart.write_cpu(0xa00a, 7, 6);
    cart.write_cpu(0xa00b, 4, 7);
    require(run.ppu(0) == 0x9d && run.ppu(0x400) == 0x27,
            "AX5705 selects CHR nibbles with A0/A1 and swaps CHR A15/A16");
    cart.write_cpu(0xe008, 0x0e, 8);
    cart.clock_m2(8);
    cart.write_cpu(0xe009, 0x0f, 9);
    cart.clock_m2(9);
    cart.write_cpu(0xe00a, 6, 10);
    cart.clock_m2(10);
    cart.clock_m2(11);
    require(!cart.irq(), "AX5705 cycle IRQ waits for the second tick");
    cart.clock_m2(12);
    require(cart.irq(), "AX5705 cycle IRQ overflows through the rerouted IRQ registers");
    cart.write_cpu(0xe00b, 0, 13);
    cart.clock_m2(13);
    require(!cart.irq(), "AX5705 acknowledges the VRC4 IRQ");
    cart.write_cpu(0xe00a, 6, 14);
    cart.clock_m2(14);
    cart.clock_m2(15);
    cart.clock_m2(16);
    require(cart.irq(), "AX5705 has an active IRQ before power cycling");
    run.nes.power();
    require(run.cpu(0x8000) == 0 && run.cpu(0xa000) == 0 && run.cpu(0xc000) == 14 &&
            run.ppu(0) == 0 && run.ppu(0x400) == 0 && cart.nametable(0x2000) == 0 && !cart.irq(),
            "AX5705 power cycling resets PRG, CHR, mirroring and IRQ");
}

void mao_vrc4() {
    auto image = make_rom({.mapper = 542, .prg_size = 0x40000, .chr_size = 0x80000});
    Runner run(image.bytes);
    auto& cart = nespole::nes::MapperBusTestAccess::cartridge(run.nes);
    require(run.cpu(0x6000) == 0x0f && run.cpu(0x7fff) == 0x0f &&
            run.cpu(0xc000) == 0x1e && run.cpu(0xe000) == 0x1f,
            "542 powers on with three fixed PRG banks");
    cart.write_cpu(0x8000, 9, 0);
    cart.write_cpu(0xa000, 6, 1);
    cart.write_cpu(0x9002, 3, 2);
    require(!run.nes.debug_write(MemorySpace::Cpu, 0x6000, 0xff) && run.cpu(0x6000) == 0x0f &&
            run.cpu(0x8000) == 0x1e && run.cpu(0xa000) == 6 && run.cpu(0xc000) == 9,
            "542 swaps PRG slots but $6000 remains read-only even with the WRAM bit set");
    cart.write_cpu(0x9000, 3, 3);
    cart.write_cpu(0xc002, 5, 4);
    cart.write_cpu(0xc003, 4, 5);
    cart.write_cpu(0xd003, 2, 6);
    cart.write_cpu(0xe003, 3, 7);
    require(run.ppu(0x0c00) == 0x45 && run.ppu(0x1400) == 0x20 && run.ppu(0x1c00) == 0x30 &&
            !run.nes.debug_write(MemorySpace::Ppu, 0x0c00, 0x82),
            "542 starts on CHR ROM and decodes A0/A1 in the ordinary VRC4 range");
    cart.write_cpu(0xdfff, 0, 8);
    require(run.nes.debug_write(MemorySpace::Ppu, 0x0fff, 0x82) && run.ppu(0x23ff) == 0x82 &&
            cart.nametable(0x2c00) == 0x400 && run.ppu(0x1400) == 0x20,
            "542 enables the CIRAM bank 1 alias on $DFFF without changing other CHR banks");
    require(run.nes.debug_write(MemorySpace::Ppu, 0x2000, 0x36) && run.ppu(0x0c00) == 0x36,
            "542 pattern reads see writes through the matching nametable");
    cart.write_cpu(0xc002, 7, 9);
    const auto state = run.save();
    cart.write_cpu(0xe800, 0xff, 10);
    require(run.ppu(0x0c00) == 0x47 && run.ppu(0x23ff) == 0x82 && run.ppu(0x1c00) == 0x30,
            "542 disables only the CIRAM alias and exposes the current CHR bank");
    run.restore(state);
    require(run.ppu(0x0c00) == 0x36 && run.ppu(0x0fff) == 0x82,
            "542 save state restores the CIRAM alias and contents");

    cart.write_cpu(0xf000, 0x0f, 11);
    cart.clock_m2(11);
    cart.write_cpu(0xf001, 0x0f, 12);
    cart.clock_m2(12);
    cart.write_cpu(0xf002, 2, 13);
    cart.clock_m2(13);
    for (unsigned i = 1; i <= 113; ++i) cart.clock_m2(13 + i);
    require(!cart.irq(), "542 scanline IRQ waits 341 PPU dots");
    cart.clock_m2(127);
    require(cart.irq(), "542 scanline IRQ fires on the 114th CPU cycle");
    cart.write_cpu(0xf003, 0, 128);
    cart.clock_m2(128);
    require(!cart.irq(), "542 acknowledges the VRC4 IRQ");
    cart.write_cpu(0xf002, 6, 129);
    cart.clock_m2(129);
    cart.clock_m2(130);
    require(cart.irq(), "542 has an active IRQ before power cycling");
    run.nes.power();
    require(run.cpu(0x6000) == 0x0f && run.cpu(0x8000) == 0 && run.cpu(0xa000) == 0 &&
            run.cpu(0xc000) == 0x1e && run.ppu(0x0c00) == 0 && cart.nametable(0x2000) == 0 &&
            !cart.irq() && !run.nes.debug_write(MemorySpace::Ppu, 0x0c00, 0x82),
            "542 power cycling resets VRC4 state and disables the CIRAM alias");
}

void city_fighter() {
    using namespace nespole::nes;
    auto image = make_rom({.mapper = 266, .prg_size = 0x20000, .chr_size = 0x20000});
    Program program;
    program.store(0x86a0, 1);
    program.store(0xcd30, 0);
    program.store(0x930c, 8);
    program.store(0x980c, 0xf9);
    program.store(0x9000, 3);
    program.store(0xf000, 0xf);
    program.store(0xf004, 0xf);
    program.store(0xf008, 2);
    program.wait_for(0);
    program.store(0xf00c, 0);
    program.store(0x9ffc, 0);
    program.wait_for(1);
    boot(image, program, true);

    Runner run(image.bytes);
    auto& cart = MapperBusTestAccess::cartridge(run.nes);
    const auto startup = run.cycles(48);
    require(startup.writes.size() == 8 && startup.writes[3].address == 0x980c &&
                startup.writes[3].value == 0xf9,
            "City Fighter writes the mirrored bank and dedicated DAC separately");
    require(run.cpu(0x8000) == 9 && run.cpu(0xa000) == 10 &&
                run.cpu(0xc000) == 8 && run.cpu(0xe000) == 11,
            "City Fighter combines the outer latch with the VRC4's swapped address inputs");
    require(cart.nametable(0x2000) == 0x400 && cart.audio() == 9.f / 15 && run.cpu(0x980c) == 9,
            "City Fighter's mirror control leaves the DAC latched");
    const auto enable = startup.writes.back().cycle;
    const auto speak = run.cycles(200);
    require(speak.irq_edges == std::vector{IrqEdge{enable + 114, true}},
            "City Fighter speech IRQ uses the VRC4 pseudo-scanline prescaler");
    const auto state = run.save();
    const auto held = run.cycles(500);
    run.restore(state);
    require(run.cycles(500) == held, "City Fighter restores the held DAC and IRQ");
    require(run.nes.debug_write(MemorySpace::Wram, 0, 1), "Release City Fighter IRQ acknowledgement");
    const auto stopped = run.cycles(150);
    require(stopped.irq_edges == std::vector{IrqEdge{stopped.writes.front().cycle, false}} && cart.audio() == 0.f,
            "City Fighter clears the IRQ and DAC through independent writes");
    require(run.cycles(500).audio_hash != held.audio_hash, "City Fighter reaches the expansion mixer");

    const auto write = [&](auto a, auto v) { cart.write_cpu(a, v, 0); };
    constexpr std::uint16_t chr_registers[]{0xd000, 0xd008, 0xa000, 0xa008, 0xb000, 0xb008, 0xe000, 0xe008};
    for (unsigned i = 0; i < 8; ++i) {
        write(chr_registers[i], i);
        write(chr_registers[i] + 4, 3);
        require(cart.read_chr(i * 0x400) == 0x30 + i, "City Fighter decodes each CHR low/high nibble");
    }
    write(0x9008, 2);
    require(run.cpu(0x8000) == 10 && run.cpu(0xa000) == 9, "City Fighter swaps the first VRC4 PRG bank");
}

void drip_game() {
    using namespace nespole::nes;
    auto image = make_rom({.mapper = 284, .prg_size = 0x40000, .chr_size = 0x8000, .flags = 2});
    Program program;
    program.load(0x4fff);
    program.insert(program.end(), {0x85, 2});
    program.store(0xbff2, 0xff);
    program.store(0x8003, 0xff);
    program.store(0x8001, 0);
    program.store(0x8001, 0xc0);
    program.store(0x8006, 0xff);
    program.store(0x8007, 0x7f);
    program.store(0x8005, 0xc0);
    program.load(0x5010);
    program.insert(program.end(), {0x29, 0xc0, 0x85, 3});
    program.wait_for(0);
    program.store(0x8000, 0);
    program.store(0x8004, 0);
    program.wait_for(1);
    boot(image, program);

    Runner run(image.bytes);
    auto& cart = MapperBusTestAccess::cartridge(run.nes);
    require(cart.set_dip(1) && cart.peek_cpu(0x4800).value == 0xe4 &&
                cart.read_cpu(0x57ff).resolve(0x15) == 0x55 && cart.peek_cpu(0x5fff).value == 0x40,
            "Drip drives ready/DIP and both empty flags, preserving undriven bits");
    const auto start = run.cycles(74);
    require(start.writes.size() == 9 && start.writes[1].address == 0xbff2 &&
                run.cpu(2) == 0xe4 && run.cpu(3) == 0,
            "Drip CPU trace writes mirrored sound registers and reads ready and active status");
    require(cart.audio() == -0.75f, "Drip mixes the two signed samples at independent volumes");
    const auto snapshot = run.save();
    const auto playing = run.cycles(4350);
    require(cart.audio() == 0.5f && cart.peek_cpu(0x5800).value == 0x40,
            "Drip advances to the next channel 0 sample and silences drained channel 1");
    run.restore(snapshot);
    require(run.cycles(4350) == playing, "Drip saves queued samples, volume and fractional playback position");
    require(run.nes.debug_write(MemorySpace::Wram, 0, 1), "Release Drip FIFO clear writes");
    const auto clear = run.cycles(74);
    require(clear.writes.size() == 2 && cart.audio() == 0.f && cart.peek_cpu(0x5000).value == 0x40 &&
                run.cycles(4350).audio_hash != playing.audio_hash,
            "Drip clears the FIFOs and reaches the expansion mixer");

    const auto write = [&](auto a, auto v) { cart.write_cpu(a, v, 0); };
    const auto tick = [&](unsigned count) { while (count--) cart.clock_m2(0); };
    write(0x8002, 3);
    write(0x8003, 0xf0);
    for (unsigned i = 0; i < 256; ++i) write(0x8001, i);
    write(0x8001, 0xff);
    require(cart.peek_cpu(0x5000).value == 0x80 && cart.audio() == -1.f,
            "Drip protects the playing sample when its 256-byte FIFO is full");
    write(0x8002, 1);
    write(0x8003, 0x70);
    tick(3);
    require(cart.audio() == -0.5f && cart.peek_cpu(0x5000).value == 0x80,
            "Drip volume updates immediately, but the active sample keeps its previous period");
    tick(1);
    require(cart.audio() == -127.f / 256 && cart.peek_cpu(0x5000).value == 0,
            "Drip frees a FIFO slot on the sample boundary");
    write(0x8001, 0x80);
    tick(510);
    require(cart.audio() == 0 && cart.peek_cpu(0x5000).value == 0, "Drip wraps its FIFO and plays the new tail");
    tick(2);
    require(cart.peek_cpu(0x5000).value == 0x40, "Drip reports empty after the final sample completes");

    write(0x8008, 3);
    write(0x8009, 0x80);
    tick(1);
    tick(2);
    write(0x8008, 0);
    require(!cart.irq(), "Drip buffers the low IRQ byte without reloading the running timer");
    tick(1);
    require(cart.irq(), "Drip asserts IRQ on expiration");
    write(0x8009, 0);
    tick(4);
    require(!cart.irq(), "Drip high IRQ write acknowledges and can disable the timer");

    write(0xbffb, 0xf3);
    require(run.cpu(0x8000) == 6 && run.cpu(0xc000) == 30, "Drip switches the lower 16 KiB PRG bank");
    for (unsigned i = 0; i < 4; ++i) {
        write(0xbffc + i, 0xfe - i);
        require(cart.read_chr(i * 0x800) == (14 - i) * 2, "Drip selects each 2 KiB CHR window");
    }
    write(0x6000, 0x42);
    require(run.cpu(0x6000) == 0, "Drip starts with SRAM writes disabled");
    write(0x800a, 0x0d);
    write(0x6000, 0x42);
    write(0x800a, 0x05);
    write(0x6000, 0x24);
    require(run.cpu(0x6000) == 0x42 && run.nes.battery_ram()[0] == 0x42, "Drip protects battery SRAM writes");

    std::array<std::uint8_t, 2048> ciram{};
    ciram[0x7c0] = 0x12;
    write(0xfc23, 0xfe);
    cart.read_ppu({0x2c23, PpuBusPhase::Read, PpuFetch::BackgroundNametable, 0, 0, 0}, ciram);
    require(cart.read_ppu({0x2fc0, PpuBusPhase::Read, PpuFetch::BackgroundAttribute, 0, 0, 0}, ciram) == 0xaa &&
                cart.read_nametable(0x2fc0, ciram) == 0x12,
            "Drip's mirrored extended attributes use the CIRAM page and affect rendering only");
}

void drip_irq_cycles() {
    auto image = make_rom({.mapper = 284});
    Program program;
    program.store(0x8008, 3);
    program.store(0xbff9, 0x80);
    program.wait_for(0);
    program.store(0x8009, 0);
    program.wait_for(1);
    boot(image, program);
    Runner run(image.bytes);

    const auto startup = run.cycles(12);
    require(startup.writes.size() == 2 && startup.writes.back().address == 0xbff9 && !startup.final_irq,
            "Drip loads its IRQ timer through a mirrored write");
    const auto enable = startup.writes.back().cycle;
    require(run.cycles(16).irq_edges == std::vector{IrqEdge{enable + 3, true}},
            "Drip expires three M2 cycles after the reload cycle, not on its second following cycle");
    require(run.nes.debug_write(MemorySpace::Wram, 0, 1), "Release Drip IRQ acknowledgement");
    const auto ack = run.cycles(30);
    require(ack.writes.size() == 1 && ack.writes.front().address == 0x8009 &&
                ack.irq_edges == std::vector{IrqEdge{ack.writes.front().cycle, false}},
            "Drip acknowledges IRQ on the high register write cycle");
}

struct RegionalVrcCart : nespole::nes::Cartridge {
    explicit RegionalVrcCart(const RomSpec& spec) : RegionalVrcCart(make_rom(spec).bytes) {}
    explicit RegionalVrcCart(std::span<const std::uint8_t> image) {
        std::string error;
        const auto loaded = load(image, error);
        require(loaded, error);
    }

    void ticks(unsigned count) {
        while (count--) clock_m2(cycle++);
    }
    void write(std::uint16_t address, std::uint8_t value) {
        write_cpu(address, value, cycle);
        ticks(1);
    }
    unsigned cpu(std::uint16_t address) const { return peek_cpu(address).value; }
    std::uint64_t cycle{};
};

void waixing_fs306() {
    using namespace nespole::nes;
    auto image = make_rom({.mapper = 544, .prg_size = 0x40000, .chr_size = 0x80000,
                           .flags = 2, .prg_ram = 0x70, .chr_ram = 5});
    image.chr()[0x104 * 0x400] = 0xa4;
    RegionalVrcCart cart(image.bytes);
    cart.write(0x8000, 3); cart.write(0xa000, 4); cart.write(0x9c08, 0x25);
    cart.write(0x9c0c, 1); cart.write(0x9c0d, 0); cart.write(0x9c0e, 1); cart.write(0x9c0f, 1);
    require(cart.cpu(0x8000) == 3 && cart.cpu(0xa000) == 4 && cart.cpu(0xc000) == 5 && cart.cpu(0xe000) == 31,
            "FS306 has three selectable 5-bit PRG banks; CIRAM writes do not change them");
    require(cart.nametable(0x2023) == 0x423 && cart.nametable(0x2423) == 0x23 &&
            cart.nametable(0x2823) == 0x423 && cart.nametable(0x2c23) == 0x423 &&
            cart.nametable(0x3623) == 0x223, "FS306 decodes the four CIRAM selectors independently");
    cart.write(0x6000, 0x32); cart.write(0x7fff, 0x43); cart.write(0x9800, 0);
    require(!cart.peek_cpu(0x6000).mask && !cart.peek_cpu(0x7fff).mask && !cart.peek_cpu(0x5fff).mask,
            "FS306 VRC4 WRAM disable gates the entire 8 KiB window");
    cart.write(0x9800, 1);
    require(cart.cpu(0x6000) == 0x32 && cart.cpu(0x7fff) == 0x43, "FS306 WRAM survives disabling");
    const auto bank = [&](auto b, auto value) { cart.write(b, value & 15); cart.write(b + 0x400, value >> 4); };
    const auto write_chr = [&](std::uint16_t a, std::uint8_t value) {
        cart.ppu_bus({a, PpuBusPhase::Write, PpuFetch::CpuData, 0, 0, 0});
        cart.write_chr(a, value);
    };
    bank(0xb000, 0x28);
    write_chr(0x001, 0x65);
    bank(0xb000, 0x12a);
    require(cart.read_chr(0x001) == 0x65, "FS306 power-on window mirrors 2 KiB and ignores A18 in RAM decode");
    bank(0xb800, 0x1c8);
    write_chr(0x400, 0x7f);
    bank(0xb000, 0x104);
    require(cart.read_chr(0x001) == 0x65 && cart.cpu(0xc000) == 5,
            "FS306 $C8 enables banks $04-$05 including the high CHR half; $BC00 is not an external-select write");
    bank(0xb800, 0xca);
    write_chr(0x400, 0);
    require(cart.read_chr(0) == 0xa4, "FS306 $CA selects ROM and retains the ninth CHR-ROM bank bit");
    cart.write(0xf000, 0x0f); cart.write(0xf400, 0x0f); cart.write(0xf800, 6);
    cart.ticks(1);
    require(!cart.irq(), "FS306 IRQ has one extra M2 cycle of propagation");
    cart.ticks(1);
    require(cart.irq(), "FS306 cycle IRQ asserts after the delay");
    cart.write(0xfc00, 0);
    require(!cart.irq(), "FS306 acknowledges through VRC4 A10/A11 wiring");
}

void waixing_vrc4(unsigned mapper) {
    const bool dragon_ball = mapper == 253;
    RegionalVrcCart cart({.mapper = mapper, .prg_size = 0x20000, .chr_size = 0x40000, .format = RomFormat::INes});
    cart.write(0x8010, 3);
    cart.write(0xa010, 4);
    cart.write(0x8000, dragon_ball ? 7 : 3);
    require(cart.cpu(0x8000) == 3 && cart.cpu(0xa000) == 4 && cart.cpu(0xc000) == 14 && cart.cpu(0xe000) == 15,
            "Waixing PRG selection and fixed banks");
    cart.write(dragon_ball ? 0x9400 : 0x9000, 3);
    require(cart.nametable(0x2000) == 0x400 && cart.nametable(0x2800) == 0x400,
            "Waixing one-screen mirroring");
    cart.write(0x6000, 0x51);
    cart.write(0x7000, 0x32);
    cart.write(0x9008, 0);
    require(cart.cpu(0x6000) == 0x51 && cart.cpu(0x7000) == 0x32 && !cart.peek_cpu(0x5000).mask,
            "Waixing external WRAM is always enabled across both halves of the window");

    const unsigned bank = dragon_ball ? 4 : 6;
    cart.write(0xb008, bank);
    cart.write(0xc000, bank + 1);
    cart.write_chr(0x401, 0x21);
    cart.write_chr(0x801, 0x43);
    require(cart.read_chr(0x401) == 0x21 && cart.read_chr(0x801) == 0x43, "Waixing selects two distinct RAM pages");
    cart.write(0xb00c, 1);
    cart.write_chr(0x401, 0x13);
    require(cart.read_chr(0x401) == bank + 16, "Waixing high nibble selects read-only ROM instead of RAM");
    cart.write(0xb00c, dragon_ball ? 0x10 : 0);
    require(cart.read_chr(0x401) == 0x21, "Waixing RAM selection preserves previous writes");
    if (dragon_ball) {
        cart.write(0xb000, 8);
        cart.write(0xb004, 8);
        require(cart.read_chr(0x401) == 4 && cart.read_chr(0x801) == 5,
                "$88 in bank register zero globally forces CHR ROM");
        cart.write(0xb004, 12);
        require(cart.read_chr(0x401) == 0x21 && cart.read_chr(0x801) == 0x43,
                "$C8 restores the two CHR RAM pages");
    }

    cart.write(0xf000, 13);
    cart.write(0xf004, 15);
    cart.write(0xf008, 6);
    cart.ticks(dragon_ball ? 340 : 2);
    require(!cart.irq(), "Waixing IRQ waits for the third counter tick");
    cart.ticks(1);
    require(cart.irq(), "Waixing IRQ uses scanline mode on 253 and CPU cycle mode on 252");
    cart.write(0xf00c, 0);
    require(cart.irq() == dragon_ball, "Only mapper 252 decodes the VRC4 IRQ acknowledge");
    cart.write(0xf000, 15);
    require(!cart.irq(), "Mapper 253 clears IRQ on a latch write");
}

void super_hik() {
    RegionalVrcCart cart({.mapper = 362, .prg_size = 0x80000, .chr_size = 0x80000});
    cart.write(0x8000, 0x15);
    cart.write(0xb004, 5);
    cart.write(0xb001, 8);
    cart.write(0xb002, 7);
    cart.write(0xb003, 24);
    cart.write(0xb001, 24);
    require(cart.read_chr(0) == 0x85 && cart.cpu(0x8000) == 53 && cart.cpu(0xc000) == 62 && cart.cpu(0xe000) == 63,
            "362 combines CHR slot zero's outer bank with switched and fixed PRG banks");
    cart.write(0xb001, 8);
    require(cart.read_chr(0) == 0x85 && cart.cpu(0x8000) == 21, "362 retains CHR A17 for the lower outer bank");
    require(cart.read_chr(0x400) == 0x87 && cart.cpu(0x8000) == 53, "362 pattern fetch selects a different outer bank");
    cart.write(0x9002, 2);
    require(cart.cpu(0x8000) == 62 && cart.cpu(0xc000) == 53, "362 VRC4 PRG swap still stays in the selected group");
    cart.write(0x7000, 0x41);
    require(!cart.peek_cpu(0x7000).mask, "362 without declared WRAM leaves the RAM window open");

    cart.write(0xf000, 15);
    cart.write(0xf001, 15);
    cart.write(0xf002, 6);
    cart.ticks(1);
    require(cart.irq(), "362 cycle IRQ overflows");
    cart.write(0xf003, 0);
    require(!cart.irq(), "362 acknowledgement clears the line without copying A to E");
    cart.ticks(1);
    require(cart.irq(), "362 still counts after acknowledging with A clear");

    RegionalVrcCart expanded({.mapper = 362, .prg_size = 0xa0000, .chr_size = 0x100000});
    expanded.write(0x8000, 5);
    expanded.reset();
    require(expanded.cpu(0x8000) == 69 && expanded.cpu(0xe000) == 79,
            "362 large multicart warm reset selects the extra game and preserves bank registers");
    expanded.reset();
    require(expanded.cpu(0x8000) == 5, "362 large multicart warm reset returns to the lower group");
}

void t230() {
    auto image = make_rom({.mapper = 529, .prg_size = 0x80000, .chr_size = 0x80000, .flags = 2, .prg_ram = 0x20});
    image.chr()[0x1a4 * 0x400] = 0x42;
    RegionalVrcCart cart(image.bytes);
    cart.write(0xa004, 0x12);
    cart.write(0x8000, 3);
    cart.write(0x9000, 2);
    cart.write(0x9004, 3);
    require(cart.nametable(0x2000) == 0x400, "529 mirrors the nametable register at $9004");
    cart.write(0x9804, 2);
    cart.write(0x9008, 3);
    require(cart.nametable(0x2000) == 0x400, "529 EEPROM and WRAM control writes do not change mirroring");
    require(cart.cpu(0x8000) == 36 && cart.cpu(0xa000) == 37 && cart.cpu(0xc000) == 62 && cart.cpu(0xe000) == 63,
            "529 switches a 16 KiB bank and ignores $8000 and PRG swap");
    cart.write(0xb008, 4);
    cart.write(0xb00c, 0x1a);
    require(cart.read_chr(0x400) == 0x42 && !cart.peek_cpu(0x6000).mask,
            "529 uses VRC4e CHR wiring and does not map the EEPROM as parallel WRAM");
    cart.write(0xf000, 15);
    cart.write(0xf004, 15);
    cart.write(0xf008, 6);
    cart.ticks(1);
    require(cart.irq(), "529 uses VRC4e cycle IRQ");
    cart.write(0xf00c, 0);
    cart.ticks(1);
    require(!cart.irq(), "529 acknowledges IRQ and disables counting when A is clear");

    const auto clock = [&](bool bit) {
        cart.write(0xfff0, 4 | unsigned(bit));
        cart.write(0xfff0, 6 | unsigned(bit));
    };
    const auto send = [&](unsigned data, unsigned count) {
        while (count) clock((data >> --count) & 1);
    };
    send(0x260, 10); // EWEN.
    cart.write(0xfff0, 0);
    send(0x2e5, 10); // WRITE word $65, using the seventh address bit.
    send(0x923d, 16);
    cart.write(0xfff0, 0);
    cart.power();
    send(0x365, 10); // READ word $65.
    require(cart.peek_cpu(0x5abc).mask == 1 && cart.cpu(0x5abc) == 0, "529 reads the EEPROM dummy bit at $5000");
    unsigned result = 0;
    for (unsigned bit = 0; bit < 16; ++bit) {
        clock(false);
        result = (result << 1) | cart.cpu(0x5000);
    }
    require(result == 0x923d, "529 serial EEPROM stores a full word across power cycles");

    RegionalVrcCart ram({.mapper = 529, .chr_size = 0, .prg_ram = 7, .chr_ram = 7});
    ram.write(0xb000, 5);
    ram.write_chr(0, 0x63);
    ram.write(0xb000, 0);
    require(ram.read_chr(0) == 0 && ram.read_chr(0x1400) == 0,
            "529 CHR RAM can be banked by the VRC4 registers");
    ram.write(0xb008, 5);
    require(ram.read_chr(0x400) == 0x63 && !ram.peek_cpu(0x5000).mask && !ram.peek_cpu(0x7000).mask,
            "529 without EEPROM banks CHR RAM and starts with WRAM disabled");
    ram.write(0x9008, 1);
    ram.write(0x7000, 0x35);
    require(ram.cpu(0x7000) == 0x35, "529 exposes declared parallel WRAM independently of EEPROM");
}

void sunsoft3() {
    auto image = make_rom({.mapper = 67, .prg_size = 0x40000, .chr_size = 0x20000});
    Program program;
    program.store(0xfaaa, 0xf3);
    for (unsigned slot = 0; slot < 4; ++slot) program.store(0x8abc + slot * 0x1000, 0xc7 + slot);
    program.store(0xec00, 3);
    program.store(0xcabc, 0);
    program.store(0xcfff, 50);
    program.store(0xdbcd, 0x10);
    program.wait_for(0);
    program.store(0xdfff, 0);
    program.store(0x82aa, 0);
    program.push_back(0x02);
    boot(image, program);
    Runner run(image.bytes);
    run.cycles(90);
    require(run.cpu(0x8000) == 6 && run.cpu(0xc000) == 30, "Sunsoft-3 four PRG bank pins and fixed tail");
    for (unsigned slot = 0; slot < 4; ++slot)
        require(run.ppu(slot * 0x800) == (7 + slot) * 2, "Sunsoft-3 six CHR bank pins per 2 KiB window");
    require(run.nes.debug_write(MemorySpace::Ppu, 0x2000, 0x55) && run.ppu(0x2c00) == 0x55,
            "Sunsoft-3 can connect all nametables to upper CIRAM");
    const auto saved = run.save();
    const auto irq = run.cycles(70);
    require(irq.irq_edges.size() == 1 && irq.final_irq, "Sunsoft-3 asserts IRQ and stops on underflow");
    run.restore(saved);
    require(run.cycles(70) == irq, "Sunsoft-3 cycle IRQ replays after state restore");
    require(run.nes.debug_write(MemorySpace::Wram, 0, 1), "Release the Sunsoft-3 test program");
    const auto ack = run.cycles(30);
    const auto write = std::ranges::find(ack.writes, 0x82aa, &BusWrite::address);
    require(write != ack.writes.end() && ack.irq_edges == std::vector<IrqEdge>{{write->cycle, false}},
            "Sunsoft-3 $D800 does not acknowledge IRQ; $8000 mirror does");

    nespole::nes::Cartridge cart;
    std::string error;
    require(cart.load(image.bytes, error), error);
    cart.write_cpu(0xc800, 0x20, 0);
    cart.write_cpu(0xd800, 0, 0);
    cart.write_cpu(0xc800, 0, 0);
    cart.write_cpu(0xc800, 3, 0);
    for (unsigned i = 0; i < 5; ++i) cart.clock_m2(i);
    require(!cart.irq(), "Disabled Sunsoft-3 counter does not tick");
    cart.write_cpu(0xd800, 0x10, 5);
    for (unsigned i = 5; i < 8; ++i) cart.clock_m2(i);
    require(!cart.irq(), "Sunsoft-3 count zero does not yet assert IRQ");
    cart.clock_m2(8);
    require(cart.irq(), "Sunsoft-3 counter asserts on the 0 to FFFF transition");
}

void sunsoft4() {
    using nespole::nes::Cartridge;
    const auto image = make_rom({.mapper = 68, .prg_size = 0x40000, .chr_size = 0x40000, .prg_ram = 7});
    Cartridge cart;
    std::string error;
    require(cart.load(image.bytes, error), error);
    auto write = [&](auto address, auto value) { cart.write_cpu(address, value, 0); };
    write(0xffff, 0xff);
    require(cart.peek_cpu(0x8000).value == 30 && cart.peek_cpu(0xc000).value == 30,
            "Sunsoft-4 switches all four PRG bits and fixes the internal tail");
    write(0x6000, 0x34);
    write(0xf000, 0);
    write(0x6000, 0x12);
    require(cart.peek_cpu(0x6000).mask == 0, "Sunsoft-4 WRAM output floats while disabled");
    write(0xf000, 0x10);
    require(cart.peek_cpu(0x6000).value == 0x34, "Sunsoft-4 ignores disabled WRAM writes");
    for (unsigned slot = 0; slot < 4; ++slot) {
        write(0x8fff + slot * 0x1000, 0xe0 + slot);
        require(cart.read_chr(slot * 0x800) == 0xc0 + slot * 2, "Sunsoft-4 full-width CHR banks");
    }
    write(0xc123, 2);
    write(0xd789, 0x85);
    std::array<std::uint8_t, 2048> ciram{};
    ciram[3] = 11;
    ciram[1027] = 22;
    constexpr unsigned pages[4][4]{{0, 1, 0, 1}, {0, 0, 1, 1}, {0, 0, 0, 0}, {1, 1, 1, 1}};
    for (unsigned mode = 0; mode < 4; ++mode) {
        write(0xefff, 0x10 | mode);
        for (unsigned page = 0; page < 4; ++page) {
            const auto address = 0x2003 + page * 0x400;
            require(cart.read_nametable(address, ciram) == (pages[mode][page] ? 0x85 : 0x82) &&
                    !cart.write_nametable(address, 0xff, ciram), "Sunsoft-4 maps read-only CHR as nametables");
        }
        write(0xe000, mode);
        for (unsigned page = 0; page < 4; ++page)
            require(cart.read_nametable(0x2003 + page * 0x400, ciram) == (pages[mode][page] ? 22 : 11),
                    "Sunsoft-4 CIRAM follows the same mirroring and retains its contents");
    }
}

void sunsoft4_child() {
    using namespace nespole::nes;
    const auto image = make_rom({.mapper = 68, .submapper = 1, .prg_size = 0x20000, .chr_size = 0x40000, .prg_ram = 7});
    Cartridge cart;
    std::string error;
    require(cart.load(image.bytes, error), error);
    auto* child = dynamic_cast<Sunsoft4SubCartridge*>(cart.peripheral(PeripheralKind::SubCartridge));
    require(child, "Mapper 68.1 exposes a physical option cartridge slot");
    require(cart.peek_cpu(0x8000).value == 0 && cart.peek_cpu(0xc000).value == 14,
            "Sunsoft-4 dual slot starts with internal ROM");
    require(!child->insert(Bytes(0x3000)), "Reject partial child PRG banks");
    Bytes option(0x8000, 0xa6);
    std::ranges::fill(std::span(option).last(0x4000), 0x5a);
    require(child->insert(option), "Install a raw Sunsoft-4 option ROM");
    cart.write_cpu(0xf000, 0x17, 0);
    cart.write_cpu(0x6000, 0x43, 0);
    require(cart.peek_cpu(0x8000).mask == 0 && cart.peek_cpu(0x6000).value == 0x43,
            "Writing enabled WRAM does not license the option ROM");
    cart.write_cpu(0xf000, 7, 0);
    cart.write_cpu(0x7fff, 0x56, 0);
    require(cart.peek_cpu(0x8000).value == 0x5a && cart.peek_cpu(0xc000).value == 14 &&
            cart.peek_cpu(0x6000).mask == 0, "The option ROM only replaces the lower window and mirrors its own banks");
    for (unsigned i = 0; i < 107519; ++i) cart.clock_m2(i);
    require(cart.peek_cpu(0xbfff).value == 0x5a, "Option ROM responds on the last licensed cycle");
    cart.clock_m2(107519);
    require(cart.peek_cpu(0xbfff).mask == 0, "Option ROM stops driving reads after 107520 M2 cycles");
    cart.write_cpu(0x6000, 0, 107520);
    cart.write_cpu(0xf000, 0x1e, 107520);
    require(cart.peek_cpu(0x6000).value == 0x43 && cart.peek_cpu(0x8000).value == 12,
            "Internal PRG and RAM enable remain independent of the licensing IC");
    cart.write_cpu(0xf000, 0, 107520);
    require(cart.peek_cpu(0x8000).value == 0xa6, "A disabled-WRAM write refreshes the option timer");
    child->eject();
    require(cart.peek_cpu(0x8000).mask == 0, "An empty option slot floats");

    auto bootable = image;
    Program program;
    program.store(0xf000, 0);
    program.store(0x6000, 0);
    program.store(0xc000, 3);
    program.store(0xe000, 0x12);
    program.push_back(0x02);
    boot(bootable, program);
    Runner run(bootable.bytes);
    auto* slot = dynamic_cast<Sunsoft4SubCartridge*>(run.nes.peripheral(PeripheralKind::SubCartridge));
    require(slot && slot->insert(option), "Option slot is available to the frontend");
    run.cycles(50);
    const auto saved = run.save();
    require(run.cpu(0x8000) == 0xa6 && run.ppu(0x2800) == 0x83, "CPU writes enable both option PRG and CHR nametables");
    run.cycles(108000);
    require(run.cpu(0x8000) != 0xa6, "Option ROM expires while the CPU runs");
    run.restore(saved);
    require(run.cpu(0x8000) == 0xa6 && run.ppu(0x2800) == 0x83 &&
            run.save() == saved, "Sunsoft-4 nametable registers, option mapping and timer round trip");
    slot = dynamic_cast<Sunsoft4SubCartridge*>(run.nes.peripheral(PeripheralKind::SubCartridge));
    slot->eject();
    require(!run.nes.load_state(saved, error), "Reject a state saved with different option media");
}

void jy043() {
    using nespole::nes::MapperBusTestAccess;
    for (const bool legacy : {false, true}) {
        auto image = make_rom({.mapper = 122, .chr_size = 0x8000,
                               .format = legacy ? RomFormat::INes : RomFormat::Nes2, .flags = legacy ? 1u : 0u});
        if (legacy) {
            // No-Intro's J.Y. Company Tuidaohu Mahjong CRC, without the original ROM bytes.
            constexpr std::uint8_t suffix[]{0x5e, 0xe6, 0x59, 0x8c};
            std::ranges::copy(suffix, image.bytes.end() - std::size(suffix));
            require(nespole::crc32(std::span(image.bytes).subspan(16)) == 0x4366f0c2u, "JY043 fixture CRC");
        }
        Runner run(image.bytes);
        auto& cart = MapperBusTestAccess::cartridge(run.nes);
        require(run.ppu(0) == 0 && run.ppu(0x1000) == 0, "JY043 starts both latches at bank zero");
        cart.write_cpu(0x6000, 0x46, 0);
        cart.write_cpu(0x7fff, 0x47, 1);
        require(cart.peek_cpu(0x6000).mask == 0 && run.ppu(0) == 0 && run.ppu(0x1000) == 0,
                "JY043 does not decode the old Sunsoft-1 register or map WRAM");
        cart.write_cpu(0xfffe, 0xfd, 2);
        require(run.ppu(0) == 20 && run.ppu(0x0fff) == 23 && run.ppu(0x1000) == 0,
                "JY043 even writes select only the lower 4 KiB CHR window");
        cart.write_cpu(0x8001, 0xfe, 3);
        require(run.ppu(0) == 20 && run.ppu(0x1000) == 24 && run.ppu(0x1fff) == 27,
                "JY043 odd writes select only the upper 4 KiB CHR window");
        require(run.cpu(0x8000) == 0 && run.cpu(0xa000) == 1 && run.cpu(0xc000) == 2 && run.cpu(0xffff) == 3 &&
                cart.nametable(0x2400) == (legacy ? 0x400 : 0), "JY043 preserves fixed PRG and solder-pad mirroring");
        require(!MapperBusTestAccess::write_pattern(cart, 0, 0xff), "JY043 CHR is read-only");
        const auto saved = run.save();
        run.nes.power();
        require(run.ppu(0) == 0 && run.ppu(0x1000) == 0, "JY043 power clears both CHR latches");
        run.restore(saved);
        require(run.ppu(0) == 20 && run.ppu(0x1000) == 24, "JY043 restores both CHR latches");
    }
}

void jy043_legacy_collision() {
    using nespole::nes::Cartridge;
    Cartridge cart;
    std::string error;
    const auto unknown = make_rom({.mapper = 122, .submapper = 1, .chr_size = 0x8000});
    require(!cart.load(unknown.bytes, error) && error == "Unsupported NES mapper 122 submapper 1",
            "JY043 does not accept unknown submappers");
    const auto undersized = make_rom({.mapper = 122, .chr_size = 0x4000, .format = RomFormat::INes});
    require(!cart.load(undersized.bytes, error), "JY043 rejects 16 KiB CHR Sunsoft-1 layouts");

    auto image = make_rom({.mapper = 122, .chr_size = 0x8000, .format = RomFormat::INes});
    // Headerless Wing of Madoola and the other same-size mapper 184 entries in MesenNesDB.
    constexpr std::pair<std::uint32_t, std::array<std::uint8_t, 4>> cases[]{
        {0x3a8f81b0, {0x7d, 0x5a, 0xb7, 0xf7}},
        {0x62217ba7, {0x34, 0x9a, 0x71, 0x4e}},
        {0x6d94bc4f, {0x24, 0xfc, 0xf0, 0xe0}},
    };
    for (const auto& [crc, suffix] : cases) {
        std::ranges::copy(suffix, image.bytes.end() - suffix.size());
        require(nespole::crc32(std::span(image.bytes).subspan(16)) == crc, "Sunsoft-1 fixture CRC");
        require(!cart.load(image.bytes, error) && error == "Sunsoft-1 ROM uses obsolete mapper 122; use mapper 184",
                "Mapper 122 rejects a known Sunsoft-1 payload instead of running it as JY043");
    }
    image.bytes[6] = 0x80;
    image.bytes[7] = 0xb0;
    require(cart.load(image.bytes, error), "The same Sunsoft-1 payload loads under its current mapper 184");
}

void sunsoft_discrete() {
    using nespole::nes::Cartridge;
    std::string error;
    for (unsigned mapper : {89u, 93u}) {
        auto image = make_rom({.mapper = mapper, .prg_size = 0x20000,
                               .chr_size = mapper == 89 ? 0x20000u : 0u, .flags = 1});
        image.prg()[0x1e000] = 0xff;
        image.prg()[0x1e001] = 0x10;
        Cartridge cart;
        require(cart.load(image.bytes, error), error);
        cart.write_cpu(0xe000, 0xb9, 0);
        require(cart.peek_cpu(0x8000).value == 6 && cart.peek_cpu(0xc000).value == 14,
                "Sunsoft-2 switches three PRG bits plus a fixed last bank");
        if (mapper == 89) {
            require(cart.read_chr(0) == 72 && cart.nametable(0x2000) == 1024 && cart.nametable(0x2c00) == 1024,
                    "Mapper 89 uses D7/D2..0 for CHR and D3 for one-screen mirroring");
        } else {
            cart.write_chr(0x34, 0x75);
            require(cart.read_chr(0x34) == 0x75 && cart.nametable(0x2000) == 0 && cart.nametable(0x2400) == 1024,
                    "Mapper 93 has enabled CHR RAM and fixed vertical wiring");
        }
        cart.write_cpu(0xe001, 0xff, 1);
        require(cart.peek_cpu(0x8000).value == 2, "Sunsoft-2 latches the value ANDed with current PRG");
        if (mapper == 89) {
            require(cart.read_chr(0) == 0 && cart.nametable(0x2c00) == 0, "Mapper 89 selects lower CIRAM");
        } else {
            cart.write_chr(0x34, 0x20);
            require(cart.read_chr(0x34) == 0x34, "Disabled mapper 93 CHR RAM floats");
            cart.write_cpu(0xe000, 1, 2);
            require(cart.read_chr(0x34) == 0x75, "Disabled mapper 93 CHR RAM ignores writes");
        }
    }
    const auto image = make_rom({.mapper = 184, .chr_size = 0x8000});
    Cartridge cart;
    require(cart.load(image.bytes, error), error);
    cart.write_cpu(0x5fff, 0x23, 0);
    require(cart.read_chr(0) == 0, "Mapper 184 ignores writes outside $6000-$7FFF");
    cart.write_cpu(0x7fff, 0x23, 0);
    require(cart.read_chr(0) == 12 && cart.read_chr(0x1000) == 24 &&
            cart.peek_cpu(0x6000).mask == 0 && cart.peek_cpu(0xc000).value == 2 &&
            cart.nametable(0x2400) == 0, "Mapper 184 forces CHR bit 2 high in the upper window with fixed PRG and H wiring");
}

void vrc1() {
    auto image = make_rom({.mapper = 75, .prg_size = 0x20000, .chr_size = 0x20000, .flags = 1});
    Program program;
    program.store(0x8fff, 3);
    program.store(0xa000, 5);
    program.store(0xcabc, 7);
    program.store(0x9000, 7);
    program.store(0xe000, 2);
    program.store(0xf123, 9);
    program.store(0xb000, 1);
    program.store(0xd000, 1);
    program.push_back(0x02);
    boot(image, program);
    Runner run(image.bytes);
    require(run.cpu(0x8000) == 0 && run.cpu(0xe000) == 15 && run.ppu(0x1000) == 0,
            "VRC1 powers on with zeroed banks and the last 8 KiB fixed at $E000");
    run.cycles(60);
    require(run.cpu(0x8000) == 3 && run.cpu(0xa000) == 5 && run.cpu(0xc000) == 7 && run.cpu(0xe000) == 15,
            "VRC1 selects three 8 KiB PRG banks across each 4 KiB register window");
    require(run.ppu(0x0000) == 72 && run.ppu(0x1000) == 100,
            "VRC1 combines 4-bit CHR selects with the $9000 high bits into 4 KiB banks");
    require(run.nes.debug_write(MemorySpace::Ppu, 0x2000, 0x5a) && run.ppu(0x2400) == 0x5a &&
            run.ppu(0x2800) != 0x5a, "VRC1 $9000 bit 0 selects horizontal mirroring");
    require(!run.nes.mapper_irq() && run.cpu(0x6000) == run.cpu(0x6001),
            "VRC1 has no IRQ and no WRAM");

    const auto state = run.save();
    run.nes.reset();
    require(run.cpu(0x8000) == 3 && run.ppu(0x0000) == 72, "VRC1 registers survive a warm reset");
    run.nes.power();
    require(run.cpu(0x8000) == 0 && run.ppu(0x0000) == 0, "VRC1 power clears its registers");
    run.restore(state);
    require(run.cpu(0x8000) == 3 && run.ppu(0x1000) == 100 && run.ppu(0x2400) == 0x5a,
            "VRC1 restores banks and mirroring");
}

void vrc1_vs_system() {
    for (auto [mapper, format, flags] : {std::tuple{75u, RomFormat::Nes2, 8u}, {75u, RomFormat::Nes2, 0u},
                                         {151u, RomFormat::INes, 8u}, {151u, RomFormat::INes, 0u}}) {
        auto image = make_rom({.mapper = mapper, .prg_size = 0x20000, .chr_size = 0x20000, .format = format,
                               .flags = flags, .console = RomConsole::VsSystem});
        Program program;
        program.store(0x9000, 3);
        program.store(0xe000, 5);
        program.push_back(0x02);
        boot(image, program);
        Runner run(image.bytes);
        run.cycles(30);
        require(run.nes.mapper() == mapper && run.ppu(0x0000) == 84,
                "VS System VRC1 boards bank CHR like the cartridge version");
        require(run.nes.debug_write(MemorySpace::Ppu, 0x2000, 0x5a) && run.ppu(0x2400) != 0x5a &&
                run.ppu(0x2800) != 0x5a, "VS System VRC1 keeps four-screen VRAM despite the mirroring bit");
    }
}

void vrc3() {
    for (auto format : {RomFormat::INes, RomFormat::Nes2}) {
        auto image = make_rom({.mapper = 73, .prg_size = 0x20000, .chr_size = 0, .format = format,
                               .prg_ram = format == RomFormat::Nes2 ? 7u : 0u});
        Program program;
        program.store(0xf000, 5);
        program.store(0xe000, 2);
        program.store(0x6000, 0x42);
        program.store(0x7fff, 0x53);
        program.push_back(0x02);
        boot(image, program);
        Runner run(image.bytes);
        require(run.cpu(0x8000) == 0 && run.cpu(0xc000) == 14, "VRC3 powers on at bank zero with the last 16 KiB fixed");
        run.cycles(30);
        require(run.cpu(0x8000) == 10 && run.cpu(0xa000) == 11 && run.cpu(0xc000) == 14 && run.cpu(0xe000) == 15,
                "VRC3 switches 16 KiB at $8000 and ignores $E000");
        require(run.cpu(0x6000) == 0x42 && run.cpu(0x7fff) == 0x53, "VRC3 maps 8 KiB WRAM, including legacy iNES");
        require(run.nes.debug_write(MemorySpace::Ppu, 0x0123, 0x77) && run.ppu(0x0123) == 0x77,
                "VRC3 boards use CHR RAM");
        run.nes.reset();
        require(run.cpu(0x8000) == 10, "VRC3 PRG bank survives a warm reset");
        run.nes.power();
        require(run.cpu(0x8000) == 0, "VRC3 power clears the PRG bank");
    }
}

void vrc3_irq(bool byte_mode) {
    auto image = make_rom({.mapper = 73, .prg_size = 0x20000, .chr_size = 0});
    Program program;
    // In byte mode the high latch nibbles must not matter: a 16-bit count from $00FD would take 65283 cycles.
    program.store(0x8000, 0x0d);
    program.store(0x9fff, 0x0f);
    program.store(0xa123, byte_mode ? 0 : 0x0f);
    program.store(0xb000, byte_mode ? 0 : 0x0f);
    program.store(0xc000, byte_mode ? 7 : 3);
    program.wait_for(0);
    program.store(0xd000, 0);
    program.wait_for(1);
    program.store(0xc000, 0);
    program.push_back(0x02);
    boot(image, program);
    Runner run(image.bytes);
    const auto snapshot = [&] {
        const auto control = run.cycles(30);
        require(control.writes.size() == 5 && control.writes.back().address == 0xc000 && !control.final_irq,
                "VRC3 loads and enables the IRQ counter");
        return std::pair{control.writes.back().cycle, run.save()};
    }();
    const auto& [enable, state] = snapshot;
    const auto first = run.cycles(9);
    require(first.irq_edges == std::vector{IrqEdge{enable + 3, true}},
            "VRC3 IRQ fires on the third M2 cycle after the enabling write");
    run.restore(state);
    require(run.cycles(9) == first, "VRC3 snapshot restores IRQ timing");
    require(run.nes.debug_write(MemorySpace::Wram, 0, 1), "Release VRC3 IRQ acknowledgement");
    const auto ack = run.cycles(30);
    require(ack.writes.size() == 1 && ack.writes[0].address == 0xd000, "VRC3 program writes the acknowledge register");
    const auto ack_cycle = ack.writes[0].cycle;
    const auto next_irq = ack_cycle + (3 - (ack_cycle - enable) % 3);
    require(ack.irq_edges == std::vector{IrqEdge{ack_cycle, false}, IrqEdge{next_irq, true}},
            "VRC3 acknowledge clears the line, re-enables from E and keeps the running counter");
    require(run.nes.debug_write(MemorySpace::Wram, 1, 1), "Release VRC3 IRQ disable");
    const auto stop = run.cycles(400);
    require(stop.writes.size() == 1 && stop.irq_edges == std::vector{IrqEdge{stop.writes[0].cycle, false}},
            "VRC3 IRQ control acknowledges and disables the IRQ");
}

void gxrom() {
    auto image = make_rom({.mapper = 66, .prg_size = 0x10000, .chr_size = 0x8000, .flags = 1});
    image.prg()[0] = 0x12;
    image.prg()[1] = 0x10;
    image.prg()[0x8001] = 0x01;
    Program program;
    program.store(0x8000, 0x12);
    program.wait_for(0);
    program.store(0x8001, 0x03);
    program.push_back(0x02);
    boot(image, program, true);
    Runner run(image.bytes);
    run.cycles(12);
    require(run.cpu(0x8000) == 4 && run.ppu(0x0000) == 16, "GxROM selects 32 KiB PRG and 8 KiB CHR together");
    require(run.nes.debug_write(MemorySpace::Ppu, 0x2000, 0x61) &&
            run.ppu(0x2800) == 0x61 && run.ppu(0x2400) != 0x61, "GxROM leaves mirroring wired as in the header");
    const auto selected = run.save();
    require(run.nes.debug_write(MemorySpace::Wram, 0, 1), "Release the second GxROM write");
    run.cycles(15);
    require(run.cpu(0x8000) == 0x12 && run.ppu(0x0000) == 8,
            "GxROM conflicts use the current PRG bank at the write address");
    run.restore(selected);
    require(run.cpu(0x8000) == 4 && run.ppu(0x0000) == 16, "GxROM restores both bank registers");
}

void namco175_340() {
    using nespole::nes::Cartridge;
    Cartridge cart;
    std::string error;
    constexpr std::array mirroring{
        std::array{0x31, 0x31, 0x31, 0x31}, std::array{0x31, 0x42, 0x31, 0x42},
        std::array{0x42, 0x42, 0x42, 0x42}, std::array{0x31, 0x31, 0x42, 0x42},
    };
    std::array<std::uint8_t, 0x800> ciram{};
    ciram[0] = 0x31;
    ciram[0x400] = 0x42;
    const auto check_mirroring = [&](unsigned mode) {
        for (unsigned page = 0; page < 4; ++page)
            require(cart.read_nametable(0x2000 + page * 0x400, ciram) == mirroring[mode][page],
                    "Mapper 210 connects each nametable to the correct CIRAM page");
    };
    constexpr auto open_bus = 0x5a;
    for (unsigned submapper : {1u, 2u}) {
        auto image = make_rom({.mapper = 210, .submapper = submapper, .prg_size = 0x80000, .chr_size = 0x40000,
                               .flags = submapper == 1 ? 3u : 0u, .prg_ram = submapper == 1 ? 0x50u : 0u});
        require(cart.load(image.bytes, error), error);
        check_mirroring(submapper == 1 ? 1 : 3);
        cart.write_cpu(0xe7ff, 0xbd, 0);
        cart.write_cpu(0xefff, 0xfe, 0);
        cart.write_cpu(0xf7ff, 0xbc, 0);
        cart.write_cpu(0xffff, 0x00, 0);
        require(cart.peek_cpu(0x8000).value == 61 && cart.peek_cpu(0xa000).value == 62 &&
                cart.peek_cpu(0xc000).value == 60 && cart.peek_cpu(0xe000).value == 63,
                "Three six-bit PRG registers select 8 KiB banks; the last bank stays fixed");
        for (unsigned slot = 0; slot < 8; ++slot)
            cart.write_cpu(0x87ff + slot * 0x800, 0xf8 + slot, 0);
        for (unsigned slot = 0; slot < 8; ++slot)
            require(cart.read_chr(0x03ff + slot * 0x400, ciram) == 0xf8 + slot,
                    "All eight CHR registers can select high 1 KiB CHR-ROM banks");
        for (unsigned mode = 0; mode < 4; ++mode) {
            cart.write_cpu(0xe000, mode << 6, 0);
            cart.write_cpu(0xc800, 0xff, 0);
            cart.write_cpu(0xd000, 0xff, 0);
            cart.write_cpu(0xd800, 0xff, 0);
            check_mirroring(submapper == 1 ? 1 : mode);
        }

        cart.write_cpu(0xc800, 1, 0);
        require(cart.read_cpu(0x6000).resolve(open_bus) == open_bus, "WRAM powers up disabled; C800 is ignored");
        cart.write_cpu(0xc7ff, 0x81, 0);
        cart.write_cpu(0x7fff, 0x37, 0);
        if (submapper == 1) {
            for (const auto address : {0x67ff, 0x6fff, 0x77ff, 0x7fff})
                require(cart.read_cpu(address).value == 0x37, "2 KiB Namco 175 NVRAM mirrors throughout the slot");
            cart.write_cpu(0xc000, 0xfe, 0);
            cart.write_cpu(0x67ff, 0, 0);
            require(cart.read_cpu(0x67ff).mask == 0, "Bit zero disables both reads and writes");
            cart.write_cpu(0xc000, 1, 0);
            require(cart.read_cpu(0x67ff).value == 0x37, "Disabling WRAM preserves its contents");
        } else {
            require(cart.read_cpu(0x7fff).mask == 0, "Namco 340 cannot enable WRAM");
        }

        cart.write_cpu(0x4800, 0xff, 0);
        cart.write_cpu(0x5000, 0xfe, 0);
        cart.write_cpu(0x5800, 0xff, 0);
        for (unsigned cycle = 0; cycle < 32; ++cycle) cart.clock_m2(cycle);
        require(cart.peek_cpu(0x4800).mask == 0 && cart.peek_cpu(0x5000).mask == 0 &&
                cart.peek_cpu(0x5800).mask == 0 && !cart.irq() && cart.sample_audio() == 0.f,
                "Neither board implements Namco 163 sound RAM, expansion audio, or IRQs");
    }

    auto legacy = make_rom({.mapper = 210, .format = RomFormat::INes, .flags = 3});
    Program program;
    program.store(0xe000, 0x83);
    program.store(0xc000, 1);
    program.store(0x6000, 0x73);
    program.wait_for(0);
    program.store(0xe000, 0x41);
    program.store(0xc000, 0);
    program.push_back(0x02);
    boot(legacy, program);
    Runner run(legacy.bytes);
    run.cycles(30);
    const auto battery = run.nes.save_battery_file();
    require(run.nes.battery_ram().size() == 0x800 && run.nes.battery_ram().front() == 0x73 &&
            run.cpu(0x6800) == 0x73,
            "Legacy battery-backed 210 selects Namco 175 and persists 2 KiB of mirrored RAM");
    Runner fresh(legacy.bytes);
    require(fresh.nes.load_battery_file(battery) && fresh.nes.battery_ram().front() == 0x73,
            "Mapper 210 NVRAM round-trips through a battery file");
    const auto enabled = run.save();
    require(run.nes.debug_write(MemorySpace::Wram, 0, 1), "Release the writes that change saved mapper state");
    run.cycles(25);
    require(run.cpu(0x8000) == 1 && !run.nes.debug_write(MemorySpace::Cpu, 0x6000, 0x54),
            "Later writes change banks and disable RAM");
    run.restore(enabled);
    require(run.cpu(0x8000) == 3 && run.cpu(0x6800) == 0x73,
            "Save states restore bank selectors and the WRAM enable latch");

    const auto no_battery = make_rom({.mapper = 210, .format = RomFormat::INes});
    require(cart.load(no_battery.bytes, error), error);
    cart.write_cpu(0xe000, 0x80, 0);
    cart.write_cpu(0xc000, 1, 0);
    check_mirroring(2);
    require(cart.peek_cpu(0x6000).mask == 0, "Legacy 210 without a battery behaves as Namco 340");

    for (const auto submapper : {0u, 1u}) {
        const auto wram = make_rom({.mapper = 210, .submapper = submapper, .prg_ram = 7});
        require(cart.load(wram.bytes, error), error);
        cart.write_cpu(0xe000, 0x80, 0);
        check_mirroring(3);
        cart.write_cpu(0xc000, 1, 0);
        cart.write_cpu(0x6000, 0x60, 0);
        cart.write_cpu(0x6800, 0x68, 0);
        require(cart.read_cpu(0x6000).value == 0x60 && cart.read_cpu(0x6800).value == 0x68,
                "NES 2.0 uses 175 behavior for declared WRAM and honors the full 8 KiB size");
    }
    require(!cart.load(make_rom({.mapper = 210, .submapper = 3}).bytes, error) &&
            error == "Unsupported NES mapper 210 submapper 3", "Unknown mapper 210 submappers do not fall back");
}

void color_dreams() {
    for (const auto sub : {0u, 1u, 2u}) {
        auto image = make_rom({.mapper = 11, .submapper = sub, .prg_size = 0x20000,
                               .chr_size = 0x20000, .flags = 1});
        image.prg()[0] = 0x52;
        image.prg()[2 * 0x8000 + 1] = 0xa1;
        Mmc1Board cart(image.bytes);
        cart.write(0x7fff, 0xff);
        require(cart.peek_cpu(0x8000).value == 0x52, "Color Dreams ignores writes below PRG ROM");
        cart.write(0x8000, 0xff);
        require(cart.peek_cpu(0x8002).value == (sub == 2 ? 8 : 12) &&
                cart.read_chr(0) == (sub == 2 ? 40 : 120), "Color Dreams conflict policy and bank bits");
        if (sub == 2) {
            cart.write(0x8001, 0xff);
            require(cart.peek_cpu(0x8002).value == 4 && cart.read_chr(0) == 80,
                    "Color Dreams masks writes with the ROM byte in the currently mapped bank");
        }
        cart.reset();
        require(cart.peek_cpu(0x8002).value == (sub == 2 ? 4 : 12) &&
                cart.nametable(0x2800) == 0 && cart.nametable(0x2400) == 0x400,
                "Color Dreams retains its latch on reset and honors fixed vertical mirroring");
        cart.power();
        require(cart.peek_cpu(0x8002).value == 0 && cart.read_chr(0) == 0,
                "Color Dreams clears the latch on power");
    }
}

void agci_50282() {
    for (const auto format : {RomFormat::INes, RomFormat::Nes2}) {
        auto image = make_rom({.mapper = 144, .prg_size = 0x20000, .chr_size = 0x20000,
                               .format = format, .flags = 1});
        image.prg()[0] = 0x53;
        image.prg()[3 * 0x8000 + 1] = 0xa2;
        image.prg()[3 * 0x8000 - 1] = 0xff;
        Mmc1Board cart(image.bytes);
        cart.write(0x7fff, 0xff);
        require(cart.peek_cpu(0x8000).value == 0x53 && cart.read_chr(0) == 0,
                "AGCI ignores writes below PRG ROM");
        cart.write(0x8000, 0xf2);
        require(cart.peek_cpu(0x8002).value == 12 && cart.peek_cpu(0xffff).value == 15 &&
                cart.read_chr(0) == 40 && cart.read_chr(0x1fff) == 47,
                "AGCI latches at $8000: ROM drives D0 and masks the other bits");
        cart.write(0x8001, 0xf3);
        require(cart.peek_cpu(0x8002).value == 8 && cart.read_chr(0) == 80,
                "AGCI uses the currently mapped ROM byte, including a low ROM D0");
        cart.write(0xffff, 0x40);
        require(cart.peek_cpu(0x8002).value == 4 && cart.read_chr(0) == 32,
                "AGCI latches at $FFFF");
        cart.reset();
        require(cart.peek_cpu(0x8002).value == 4 && cart.read_chr(0) == 32 &&
                cart.nametable(0x2800) == 0 && cart.nametable(0x2400) == 0x400,
                "AGCI retains both banks on reset and uses fixed vertical mirroring");
        cart.power();
        require(cart.peek_cpu(0x8000).value == 0x53 && cart.read_chr(0) == 0,
                "AGCI clears both banks on power");
    }
}

void mapper34() {
    for (const auto format : {RomFormat::INes, RomFormat::Nes2}) {
        const bool nes2 = format == RomFormat::Nes2;
        Mmc1Board nina({.mapper = 34, .submapper = nes2 ? 1u : 0u, .prg_size = 0x10000,
                        .chr_size = nes2 ? 0x2000u : 0x10000u, .format = format,
                        .prg_ram = nes2 ? 7u : 0u});
        nina.write(0x7ffc, 0xef);
        nina.write(0x8000, 1);
        require(nina.peek_cpu(0x8000).value == 0, "NINA-001 decodes only the top three WRAM ports");
        nina.write(0x7ffd, 0x83);
        nina.write(0x7ffe, 0x2f);
        nina.write(0x7fff, 0x14);
        require(nina.peek_cpu(0x8000).value == 4 && nina.read_chr(0) == (nes2 ? 4 : 60) &&
                nina.read_chr(0x1000) == (nes2 ? 0 : 16), "NINA-001 banks both CHR halves independently");
        require(nina.peek_cpu(0x7ffc).value == 0xef && nina.peek_cpu(0x7ffd).value == 0x83 &&
                nina.peek_cpu(0x7ffe).value == 0x2f && nina.peek_cpu(0x7fff).value == 0x14 &&
                nina.nametable(0x2400) == 0 && nina.nametable(0x2800) == 0x400,
                "NINA-001 register writes also store the raw value in WRAM; mirroring remains horizontal");
    }
    for (const auto& [sub, chr] : {std::pair{0u, 0u}, std::pair{0u, 0x2000u}, std::pair{2u, 0x4000u}}) {
        auto image = make_rom({.mapper = 34, .submapper = sub, .prg_size = 0x80000,
                               .chr_size = chr, .format = sub ? RomFormat::Nes2 : RomFormat::INes, .flags = 1});
        image.prg()[0] = 0x0d;
        Mmc1Board bxrom(image.bytes);
        bxrom.write(0x7ffd, 1);
        require(bxrom.peek_cpu(0x8001).value == 0 && bxrom.peek_cpu(0x7ffd).mask == 0,
                "BNROM has no WRAM ports even when CHR ROM is present");
        if (!chr) bxrom.write_chr(0x1000, 0x42, {});
        bxrom.write(0x8000, 0x0f);
        require(bxrom.peek_cpu(0x8001).value == 13 * 4 && bxrom.read_chr(0x1000) == (chr ? 4 : 0x42) &&
                bxrom.nametable(0x2800) == 0, "BxROM supports oversized PRG with conflicts and fixed CHR and wiring");
    }
    Mmc1Board extended({.mapper = 34, .submapper = 2, .chr_size = 0, .prg_ram = 7});
    extended.write(0x7ffd, 1);
    require(extended.peek_cpu(0x7ffd).value == 1 && extended.peek_cpu(0x8000).value == 0,
            "BxROM with NES 2.0 WRAM maps the declared RAM but has no NINA-001 registers");
}

void pci556() {
    Mmc1Board cart({.mapper = 38, .prg_size = 0x20000, .chr_size = 0x8000});
    cart.write(0x6fff, 0xff);
    cart.write(0x8000, 0xff);
    require(cart.peek_cpu(0x8000).value == 0 && cart.read_chr(0) == 0, "PCI556 ignores adjacent write windows");
    cart.write(0x7000, 0x07);
    require(cart.peek_cpu(0x8000).value == 12 && cart.read_chr(0) == 8, "PCI556 decodes $7000");
    cart.write(0x7fff, 0xfa);
    require(cart.peek_cpu(0x8000).value == 8 && cart.read_chr(0) == 16 &&
            cart.peek_cpu(0x7fff).mask == 0 && cart.nametable(0x2800) == 0 && cart.nametable(0x2400) == 0x400,
            "PCI556 decodes $7FFF, leaves reads floating, and is hardwired vertical");
}

void rumble_station() {
    auto image = make_rom({.mapper = 46, .prg_size = 0x100000, .chr_size = 0x100000, .flags = 1});
    image.chr()[0x7d * 0x2000] = 0x9a;
    Mmc1Board cart(image.bytes);
    cart.write(0x5fff, 0xff);
    require(cart.peek_cpu(0x8000).value == 0, "Rumble Station ignores writes below $6000");
    cart.write(0x6000, 0x12);
    require(cart.peek_cpu(0x8000).value == 16 && cart.read_chr(0) == 64, "Rumble Station decodes $6000");
    cart.write(0x7fff, 0xfe);
    cart.write(0x8000, 0xd1);
    require(cart.peek_cpu(0x8000).value == 29 * 4 && cart.read_chr(0) == 0x9a,
            "Rumble Station combines the outer latch and conflict-free inner latch");
    require(cart.peek_cpu(0x7fff).mask == 0 && cart.nametable(0x2800) == 0 &&
            cart.nametable(0x2400) == 0x400, "Rumble Station uses fixed header mirroring and no WRAM");
    cart.reset();
    require(cart.peek_cpu(0x8000).value == 0 && cart.read_chr(0) == 0,
            "Rumble Station reset clears both registers");
}

void nina03(unsigned mapper) {
    const bool multicart = mapper == 113;
    Mmc1Board cart({.mapper = mapper, .prg_size = multicart ? 0x40000u : 0x10000u,
                    .chr_size = multicart ? 0x20000u : 0x10000u, .flags = multicart ? 1u : 0u});
    require(cart.nametable(0x2400) == 0, "NINA starts horizontal for the zero latch or fixed H wiring");
    for (const auto addr : {0x40ff, 0x4200, 0x5eff, 0x6100, 0x8100}) cart.write(addr, 0xff);
    require(cart.peek_cpu(0x8000).value == 0 && cart.read_chr(0) == 0, "NINA ignores unmapped A8 and high bits");
    cart.write(0x4100, 0xae);
    require(cart.peek_cpu(0x8000).value == (multicart ? 20 : 4) && cart.read_chr(0) == 48 &&
            cart.nametable(0x2400) == (multicart ? 0x400 : 0), "NINA decodes $4100 and only HES controls mirroring");
    cart.write(0x5fff, 0x55);
    require(cart.peek_cpu(0x8000).value == (multicart ? 8 : 0) && cart.read_chr(0) == (multicart ? 104 : 40) &&
            cart.nametable(0x2400) == 0 && cart.peek_cpu(0x5fff).mask == 0,
            "NINA mirrors write decode through $5FFF; HES uses D6 for extra CHR and D7 for CIRAM");
    cart.reset();
    require(cart.read_chr(0) == (multicart ? 104 : 40), "NINA retains the latch on warm reset");
}

void nina08(unsigned submapper) {
    constexpr unsigned size = 0x180000;
    auto image = make_rom({.mapper = 487, .submapper = submapper, .prg_size = size,
                           .chr_size = size, .prg_ram = 7});
    for (unsigned i = 0; i < size / 0x2000; ++i) image.chr()[i * 0x2000] = i;
    Mmc1Board cart(image.bytes);
    const auto banks = [&](unsigned prg, unsigned chr) {
        return cart.peek_cpu(0x8000).value == 4 * prg && cart.read_chr(0) == chr;
    };
    require(banks(0, 0) && cart.nametable(0x2400) == 0x400, "487 powers on in NINA mode with vertical mirroring");
    if (submapper == 1) {
        cart.write(0x4180, 0x0c);
        require(banks(0, 0), "487.1 uses A9 rather than A7 to select the outer latch");
        cart.write(0x4300, 0x42);
        require(banks(3, 12), "487.1 gives the outer latch priority over the inner when both A8 and A9 are set");
        cart.write(0x6280, 0x62);
        cart.write(0x5180, 0x06);
        require(banks(18, 78), "487.1 can write its NINA latch even in Color Dreams mode");
        cart.write(0xc000, 0x31);
        require(banks(19, 75), "487.1 also accepts Color Dreams writes in the chip-select mode");
    } else {
        cart.write(0x417f, 0x0e);
        for (const auto address : {0x40ff, 0x4080, 0x6080, 0x9000}) cart.write(address, 0xff);
        require(banks(0, 2), "487 selects the NINA inner latch only with A8 set and A7 clear");
        cart.write(0x5180, 0x9b);
        require(banks(11, 46) && cart.nametable(0x2400) == 0,
                "487 uses the outer A15 in 32 KiB mode and ignores A19 on the first chip");
        cart.write(0x7fff, 0x4c);
        require(banks(13, 54), "487 switches to separate inner PRG and CHR A15 in 64 KiB mode");
        cart.write(0x4180, 0xe2);
        cart.write(0x6100, 0x01);
        require(banks(19, 78), "487 shares the inner latch and ignores NINA writes in Color Dreams mode");
        cart.write(0xffff, 0x70);
        require(banks(18, 79), "487 translates Color Dreams data without a bus conflict");
        cart.write(0x4180, 0x7e);
        require(banks(46, 191), "487 maps the end of the third chip in the unpadded ROM");
    }
    require(cart.read_cpu(0x4180).mask == 0 && cart.read_cpu(0x7000).mask == 0,
            "487 has no register readback or WRAM even if the ROM header declares RAM");
    cart.reset();
    require(banks(0, 0) && cart.nametable(0x2400) == 0x400, "487 warm reset clears both latches");
}

void maxivision_prototype() {
    using namespace nespole::nes;
    auto image = make_rom({.mapper = 493, .prg_size = 0x100000, .chr_size = 0x100000, .prg_ram = 7});
    for (unsigned i = 0; i < 128; ++i) image.chr()[i * 0x2000] = i;
    image.prg()[29 * 0x8000 - 1] = 0x21;
    image.prg()[30 * 0x8000 - 1] = 0x40;
    Runner run(image.bytes);
    auto& cart = MapperBusTestAccess::cartridge(run.nes);
    const auto write = [&](std::uint16_t address, std::uint8_t v) { MapperBusTestAccess::write(run.nes, address, v); };
    const auto banks = [&](unsigned prg, unsigned chr) {
        return run.cpu(0x8000) == 4 * prg && run.ppu(0) == chr;
    };
    write(0x5fff, 0xff);
    require(banks(0, 0) && cart.nametable(0x2400) == 0x400,
            "493 ignores writes below $6000 and hardwires vertical mirroring");
    write(0x6000, 0xff);
    require(banks(30, 120) && cart.read_cpu(0x6000).mask == 0,
            "493 uses the outer low nibble for both ROMs without register readback or WRAM");
    write(0x7fff, 0xfe);
    require(banks(28, 112), "493 decodes the whole outer window");
    write(0xffff, 0xff);
    require(banks(29, 114), "493 masks inner writes with the current PRG ROM byte");
    const auto saved = run.save();
    write(0xffff, 0xff);
    require(banks(28, 116), "493 uses the newly selected ROM bank for the next bus conflict");
    run.nes.reset();
    require(banks(0, 0), "493 warm reset clears both latches");
    run.restore(saved);
    require(banks(29, 114), "493 save state restores both latches");
}

void maxi15() {
    using namespace nespole::nes;
    auto image = make_rom({.mapper = 234, .prg_size = 0x100000, .chr_size = 0x100000});
    const auto rom_byte = [&](unsigned bank, std::uint16_t a, std::uint8_t v) {
        image.prg()[bank * 0x8000 + (a & 0x7fff)] = v;
    };
    rom_byte(0, 0xff7f, 0xff);
    rom_byte(0, 0xff80, 0x80);
    rom_byte(0, 0xff9f, 0xc2);
    rom_byte(0, 0xffa0, 0xff);
    rom_byte(0, 0xffc0, 0xff);
    rom_byte(0, 0xffe7, 0x71);
    rom_byte(0, 0xffe8, 0x71);
    rom_byte(0, 0xfff8, 0x71);
    rom_byte(0, 0xff81, 0x25);
    rom_byte(0, 0xff82, 0x31);
    rom_byte(2, 0xff80, 0x00);
    rom_byte(2, 0xfff7, 0x71);
    rom_byte(3, 0xffe8, 0x20);
    rom_byte(21, 0xffe8, 0x60);
    image.chr()[86 * 0x2000] = 0xb5;
    Mmc1Board cart(image.bytes);
    require(cart.nametable(0x2400) == 0x400 && cart.peek_cpu(0xff9f).value == 0xc2 &&
            cart.peek_cpu(0xffe8).value == 0x71 && cart.peek_cpu(0x8000).value == 0 && cart.read_chr(0) == 0,
            "Maxi 15 starts vertical in bank 0; debugger peeks leave both latches untouched");
    for (const auto addr : {0xff7f, 0xffa0, 0xffc0, 0xffe7, 0xfff8}) cart.read_cpu(addr);
    require(cart.peek_cpu(0x8000).value == 0 && cart.read_chr(0) == 0, "Maxi 15 exact latch windows");
    require(cart.read_cpu(0xff80).value == 0x80 && cart.nametable(0x2400) == 0 &&
            cart.read_cpu(0xff9f).value == 0xc2 && cart.peek_cpu(0x8000).value == 8 && cart.read_chr(0) == 64,
            "Maxi 15 mirroring alone does not lock, and the triggering read returns the pre-switch ROM");
    require(cart.read_cpu(0xff80).value == 0 && cart.peek_cpu(0x8000).value == 8 &&
            cart.read_cpu(0xfff7).value == 0x71 && cart.peek_cpu(0x8000).value == 12 && cart.read_chr(0) == 120,
            "Maxi 15 locks the outer latch, leaving the NINA-03 inner latch writable by reads");
    Bytes saved;
    StateArchive writer{&saved};
    writer.cartridge(cart, StateArchive::Layout::Controls);
    cart.write(0xffe8, 0xff);
    require(cart.peek_cpu(0x8000).value == 8 && cart.read_chr(0) == 80, "Maxi 15 writes use ROM bus conflicts");
    cart.reset();
    require(cart.peek_cpu(0x8000).value == 0 && cart.read_chr(0) == 0 && cart.nametable(0x2400) == 0x400,
            "Maxi 15 warm reset clears both latches and unlocks the outer bank");
    StateArchive reader{nullptr, saved};
    reader.cartridge(cart, StateArchive::Layout::Controls);
    require(reader.valid && reader.input.empty() && cart.peek_cpu(0x8000).value == 12 &&
            cart.read_chr(0) == 120 && cart.nametable(0x2400) == 0, "Maxi 15 state restores both latches");
    cart.reset();
    cart.write(0xff81, 0xff);
    require(cart.peek_cpu(0x8000).value == 21 * 4 && cart.read_cpu(0xffe8).value == 0x60 &&
            cart.peek_cpu(0x8000).value == 21 * 4 && cart.read_chr(0) == 0xb5,
            "Maxi 15 uses Q for the upper ROMs and leaves CNROM PRG fixed during inner switching");
    cart.reset();
    cart.read_cpu(0xff82);
    require(cart.peek_cpu(0x8000).mask == 0 && cart.read_chr(0) == 0, "Maxi 15 q disables upper ROM output");
    require(cart.read_chr(0x01a5) == 0xa5, "Maxi 15 disabled CHR reads return the low PPU address byte");

    image.prg()[0x7f81] = 0x20;
    auto small = make_rom({.mapper = 234, .prg_size = 0x80000, .chr_size = 0x80000});
    std::copy_n(image.prg().begin(), small.prg_size, small.prg().begin());
    Mmc1Board lower_only(small.bytes);
    require(lower_only.read_cpu(0xff81).value == 0x20 && lower_only.peek_cpu(0x8000).mask == 0,
            "Maxi 15 leaves unmapped upper ROM sockets floating instead of wrapping");
    require(lower_only.read_chr(0x17d3) == 0xd3, "Maxi 15 missing CHR reads return the low PPU address byte");
}

void cprom() {
    for (const auto format : {RomFormat::INes, RomFormat::Nes2}) {
        auto image = make_rom({.mapper = 13, .chr_size = 0, .format = format,
                               .chr_ram = format == RomFormat::Nes2 ? 8u : 0u});
        image.prg()[0] = 0x02;
        image.prg()[1] = 0x03;
        Program program;
        program.store(0x8000, 0x03);
        program.store(0x8001, 0x03);
        program.store(0x8001, 0x00);
        program.push_back(0x02);
        boot(image, program);
        Runner run(image.bytes);
        require(run.nes.debug_write(MemorySpace::Ppu, 0x0000, 0x11) && run.ppu(0x1000) == 0x11,
                "CPROM starts with both windows on the first CHR RAM bank");
        run.cycles(6);
        require(run.ppu(0x1000) == 0 && run.nes.debug_write(MemorySpace::Ppu, 0x1000, 0x22),
                "CPROM masks the bank write with PRG ROM and can write to the selected bank");
        const auto state = run.save();
        run.cycles(6);
        require(run.ppu(0) == 0x11 && run.ppu(0x1000) == 0,
                "CPROM has distinct upper CHR RAM banks and a fixed lower bank");
        run.cycles(6);
        require(run.ppu(0x1000) == 0x11 && run.cpu(0xc000) == 2, "CPROM returns to bank zero without banking PRG");
        run.restore(state);
        require(run.ppu(0x1000) == 0x22, "CPROM restores its CHR RAM and latch");
        require(run.nes.debug_write(MemorySpace::Ppu, 0x2000, 0x37) &&
                run.ppu(0x2800) == 0x37 && run.ppu(0x2400) != 0x37, "CPROM has vertical mirroring");
    }
}

void bandai_bank_latch(unsigned mapper, bool legacy = false) {
    using nespole::nes::MapperBusTestAccess;
    auto image = make_rom({.mapper = mapper, .prg_size = 0x40000, .chr_size = 0x20000,
                           .format = legacy ? RomFormat::INes : RomFormat::Nes2, .flags = legacy ? 8u : 1u});
    image.prg()[0] = 0xb5;
    image.prg()[0x3c000] = 0xff;
    Runner run(image.bytes);
    auto& cart = MapperBusTestAccess::cartridge(run.nes);
    const bool single_screen = mapper == 152 || legacy;
    require(run.ppu(0) == 0 && cart.nametable(0x2400) == (single_screen ? 0 : 0x400u),
            "Bandai latch starts on CHR bank zero and uses the board's mirroring");
    MapperBusTestAccess::write(run.nes, 0x8000, 0xff);
    require(run.cpu(0x8000) == (single_screen ? 6 : 22) && run.cpu(0xc100) == 30 &&
            run.ppu(0) == 40 && cart.nametable(0x2800) == (single_screen ? 0x400u : 0),
            "Bandai banks and CIRAM reflect the value after the PRG-ROM bus conflict");
    const auto state = run.save();
    Nes clone = run.nes;
    MapperBusTestAccess::write(run.nes, 0xc000, 0);
    require(run.ppu(0) == 0 && clone.debug_read(MemorySpace::Ppu, 0) == 40,
            "Bandai clones have independent latches");
    run.restore(state);
    require(run.save() == state && run.ppu(0) == 40, "Bandai bank latch state round-trips");
}

void oeka_banking() {
    using namespace nespole::nes;
    auto image = make_rom({.mapper = 96, .prg_size = 0x20000, .chr_size = 0, .format = RomFormat::INes});
    image.prg()[0] = 0x06;
    image.prg()[0x10000] = 0xff;
    Runner run(image.bytes);
    auto& cart = MapperBusTestAccess::cartridge(run.nes);
    const auto pins = [&](std::uint16_t a, PpuBusPhase phase = PpuBusPhase::Address) {
        cart.ppu_bus({a, phase, PpuFetch::None, 0, 0, 0});
    };
    require(cart.nametable(0x2400) == 0x400 && cart.nametable(0x2800) == 0 &&
            cart.peek_cpu(0x6000).mask == 0, "Oeka hardwires vertical mirroring and has no work RAM");
    cart.write_chr(0, 0x10);
    cart.write_chr(0x1000, 0x13);
    pins(0x2100);
    cart.write_chr(0, 0x11);
    const auto state = run.save();
    pins(0x23c0, PpuBusPhase::Read);
    require(cart.read_chr(0) == 0x11, "Oeka ignores other nametable addresses while the latch clock is high");
    pins(0x3000);
    pins(0x2300);
    require(cart.read_chr(0) == 0x13, "Oeka can select the fixed inner bank on an address-only rising edge");
    MapperBusTestAccess::write(run.nes, 0x8000, 0xff);
    require(run.cpu(0x8001) == 8 && cart.read_chr(0x1000) == 0, "Oeka masks PRG and CHR outer bank bits");
    cart.write_chr(0x1000, 0x17);
    pins(0x1000);
    pins(0x2000, PpuBusPhase::Write);
    cart.write_chr(0, 0x14);
    require(cart.read_chr(0) == 0x14 && cart.read_chr(0x1000) == 0x17,
            "Oeka legacy images have separate writable CHR banks in both halves of 32 KiB RAM");
    run.restore(state);
    auto& restored = MapperBusTestAccess::cartridge(run.nes);
    restored.ppu_bus({0x2200, PpuBusPhase::Address, PpuFetch::None, 0, 0, 0});
    require(run.save() == state && restored.read_chr(0) == 0x11,
            "Oeka state restores CHR RAM, both bank latches and the nametable clock level");

    Program program;
    program.wait_for(ppu_ready);
    program.ppu_address(0x2200);
    program.ppu_address(0x0000);
    program.store(0x2007, 0x52);
    program.push_back(0x02);
    boot(image, program, true);
    Runner from_ppu(image.bytes);
    warm_ppu(from_ppu);
    from_ppu.cycles(64);
    require(from_ppu.ppu(0) == 0x52, "The live PPU reports the address-only changes from $2006 to mapper 96");
    auto& ppu_cart = MapperBusTestAccess::cartridge(from_ppu.nes);
    ppu_cart.ppu_bus({0x2000, PpuBusPhase::Address, PpuFetch::None, 0, 0, 0});
    require(from_ppu.ppu(0) == 0, "The $2007 write went to a distinct Oeka inner bank");
}

void oeka_tablet() {
    using namespace nespole::nes;
    auto image = make_rom({.mapper = 96, .chr_size = 0, .chr_ram = 9});
    boot(image, Program{0x4c, 0x00, 0xe1}, true);
    Runner run(image.bytes);
    auto* tablet = dynamic_cast<OekaKidsTablet*>(run.nes.peripheral(PeripheralKind::Sensor));
    require(tablet, "Oeka exposes its tablet through the host input API");
    const auto write = [&](std::uint8_t v) { MapperBusTestAccess::write(run.nes, 0x4016, v); };
    const auto read = [&] { return MapperBusTestAccess::read(run.nes, 0x4017) & 12; };
    const auto falling = [&] {
        write(1);
        run.cycles(310);
        require(!(read() & 4), "Oeka acknowledges the falling clock");
    };
    const auto rising = [&] {
        write(3);
        run.cycles(110);
        const auto v = read();
        require(v & 4, "Oeka acknowledges the rising clock");
        return !(v & 8);
    };
    require((run.cpu(0x4016) & 12) == 0 && read() == 4, "Oeka drives only port 2, with an idle ACK");
    falling();
    require(!rising(), "An untouched tablet reports an inverted zero bit");
    write(0);
    tablet->set_input(0xa5, 0x67, true, false);
    falling();
    write(3);
    require(!(read() & 4), "Oeka does not acknowledge the clock edge immediately");
    const auto state = run.save();
    Nes clone = run.nes;
    run.cycles(110);
    require(read() == 4 && (clone.peek(0x4017) & 4) == 0,
            "Tablet clones preserve the in-flight handshake independently");
    run.restore(state);
    require(run.save() == state, "Oeka restores the in-flight tablet handshake");
    run.cycles(110);
    unsigned report = !(read() & 8);
    for (unsigned i = 1; i < 18; ++i) {
        falling();
        report = (report << 1) | rising();
    }
    require(report == ((0xa5u << 10) | (0x67u << 2) | 2),
            "Oeka shifts out all 18 inverted bits of the latched report in wire order");
    falling();
    require(!rising(), "Oeka returns zero report bits past the end of the packet");
}

void karaoke_studio() {
    using namespace nespole::nes;
    auto image = make_rom({.mapper = 188, .prg_size = 0x20000, .chr_size = 0});
    image.prg()[0x1c000] = 0xff;
    Runner run(image.bytes);
    auto& cart = MapperBusTestAccess::cartridge(run.nes);
    auto* mic = dynamic_cast<KaraokeStudioMicrophone*>(run.nes.peripheral(PeripheralKind::Sensor));
    auto* sub = dynamic_cast<KaraokeStudioSubCartridge*>(run.nes.peripheral(PeripheralKind::SubCartridge));
    require(mic && sub && !sub->inserted() && cart.peek_cpu(0x8000).mask == 0 &&
            run.cpu(0xc100) == 14, "Karaoke boots from fixed internal PRG and an empty slot floats the other window");
    require(cart.peek_cpu(0x6000).resolve(0xf8) == 0xfb, "Idle Karaoke microphone drives only its three pins");
    mic->set_input(true, true, false);
    require(cart.read_cpu(0x7fff).resolve(0x90) == 0x96 &&
            run.nes.debug_write(MemorySpace::Ppu, 0x0200, 0x41) && run.ppu(0x0200) == 0x41,
            "Karaoke microphone buttons are active-low and CHR is unbanked RAM");
    MapperBusTestAccess::write(run.nes, 0xc000, 0x52);
    require(run.cpu(0x8000) == 4 && cart.nametable(0x2800) == 0,
            "Karaoke selects internal PRG and bit 6 does not change mirroring");
    MapperBusTestAccess::write(run.nes, 0xc000, 0x32);
    require(run.cpu(0x8000) == 4 && cart.nametable(0x2800) == 0x400,
            "Karaoke selects horizontal mirroring with bit 5 without changing PRG");
    require(!sub->insert({}) && !sub->insert(Bytes(17)), "Karaoke rejects missing or misaligned expansion PRG");
    Bytes songs(0x8000, 0x31);
    songs[0x4000] = 0x11;
    require(sub->insert(songs) && sub->inserted(), "Karaoke accepts an expansion cartridge's raw PRG");
    MapperBusTestAccess::write(run.nes, 0xc000, 0x01);
    require(run.cpu(0x8000) == 0x11 && cart.nametable(0x2800) == 0, "Karaoke selects external PRG and vertical mirroring");
    MapperBusTestAccess::write(run.nes, 0x8000, 0x5f);
    require(run.cpu(0x8000) == 2 && cart.nametable(0x2800) == 0,
            "Karaoke ANDs register writes against the selected expansion ROM too");
    const auto state = run.save();
    Nes clone = run.nes;
    auto* clone_sub = dynamic_cast<KaraokeStudioSubCartridge*>(clone.peripheral(PeripheralKind::SubCartridge));
    clone_sub->eject();
    require(sub->inserted() && !clone_sub->inserted(), "Karaoke clone attachments are independent");
    std::string error;
    require(!clone.load_state(state, error), "Karaoke state rejects a missing expansion cartridge");
    mic->set_input(false, false, true);
    run.restore(state);
    require(run.save() == state && run.cpu(0x8000) == 2 && (run.cpu(0x6000) & 7) == 6,
            "Karaoke state restores the internal latch and microphone pins");
    auto bundled = make_rom({.mapper = 188, .prg_size = 0x40000, .chr_size = 0, .format = RomFormat::INes});
    Runner legacy(bundled.bytes);
    require(legacy.cpu(0x8000) == 16 && legacy.cpu(0xc000) == 14,
            "Karaoke splits a legacy 256 KiB dump into two 128 KiB ROM chips");
}

void bandai_layouts() {
    using namespace nespole::nes;
    Cartridge cart;
    std::string error;
    for (const auto mapper : {70u, 96u, 152u, 188u}) {
        require(!cart.load(make_rom({.mapper = mapper, .submapper = 1}).bytes, error) &&
                error == "Unsupported NES mapper " + std::to_string(mapper) + " submapper 1",
                "Unassigned Bandai submappers do not fall back to submapper zero");
    }
    require(!cart.load(make_rom({.mapper = 96}).bytes, error) &&
            !cart.load(make_rom({.mapper = 188}).bytes, error), "Oeka and Karaoke reject CHR ROM");
}

void un1rom() {
    auto image = make_rom({.mapper = 94, .prg_size = 0x20000, .chr_size = 0, .chr_ram = 7});
    image.prg()[0] = 0x14;
    Program program;
    program.store(0x8000, 0xff);
    program.push_back(0x02);
    boot(image, program);
    Runner run(image.bytes);
    const auto initial = run.save();
    run.cycles(12);
    require(run.cpu(0x8000) == 10 && run.cpu(0xc000) == 14,
            "UN1ROM takes bank bits 2–4 after conflicts and fixes the upper window to the last bank");
    require(run.nes.debug_write(MemorySpace::Ppu, 3, 0x74) && run.ppu(3) == 0x74 &&
            run.nes.debug_write(MemorySpace::Ppu, 0x2000, 0x32) && run.ppu(0x2400) == 0x32,
            "UN1ROM has unbanked CHR RAM and uses header mirroring");
    run.restore(initial);
    require(run.cpu(0x8000) == 0x14, "UN1ROM restores the PRG bank");
}

void protected_cnrom() {
    for (unsigned sub = 4; sub <= 7; ++sub) {
        const auto select = sub - 4;
        auto image = make_rom({.mapper = 185, .submapper = sub, .prg_size = 0x4000});
        image.chr()[0x43] = 0x75;
        image.prg()[0] = select;
        image.prg()[1] = select ^ 3;
        Program program;
        program.store(0x8000, 0xff);
        program.store(0x8001, 0xff);
        program.push_back(0x02);
        boot(image, program);
        Runner run(image.bytes);
        require(run.ppu(0x43) == (select == 0 ? 0x75 : 0x43), "CNROM protection decodes the initial latch");
        run.cycles(6);
        require(run.ppu(0x43) == 0x75 && run.cpu(0x8000) == run.cpu(0xc000),
                "The correct chip select enables CHR ROM after bus conflicts, without switching PRG");
        const auto enabled = run.save();
        run.cycles(6);
        require(run.ppu(0x43) == 0x43 && !run.nes.debug_write(MemorySpace::Ppu, 0x43, 0x37),
                "The incorrect chip select exposes the undriven PPU bus, not writable memory");
        run.restore(enabled);
        require(run.ppu(0x43) == 0x75, "CNROM protection restores the chip select");
        run.nes.reset();
        require(run.ppu(0x43) == 0x75, "Explicit CNROM chip select survives soft reset");
    }

    auto image = make_rom({.mapper = 185, .format = RomFormat::INes});
    image.chr()[2] = 0x73;
    Program program;
    program.wait_for(ppu_ready);
    program.ppu_address(0);
    for (unsigned i = 0; i < 4; ++i) {
        program.load(0x2007);
        program.insert(program.end(), {0x85, std::uint8_t(i)});
    }
    program.push_back(0x02);
    boot(image, program);
    Runner legacy(image.bytes);
    warm_ppu(legacy);
    legacy.cycles(25);
    const auto first_read = legacy.save();
    legacy.cycles(32);
    require(legacy.cpu(0) == 0 && legacy.cpu(1) == 0xff && legacy.cpu(2) == 0xff && legacy.cpu(3) == 0x73,
            "Legacy CNROM protection disables the first two buffered pattern reads, then exposes CHR ROM");
    const auto end = legacy.save();
    legacy.restore(first_read);
    legacy.cycles(32);
    require(legacy.save() == end, "Legacy CNROM protection restores read progress");
    for (unsigned i = 0; i < 4; ++i)
        require(legacy.nes.debug_write(MemorySpace::Wram, i, 0x5a), "Clear results before replaying the startup reads");
    legacy.nes.reset();
    legacy.cycles(57);
    require(legacy.cpu(0) == 0 && legacy.cpu(1) == 0xff && legacy.cpu(2) == 0xff && legacy.cpu(3) == 0x73,
            "Soft reset rearms the legacy protection for the startup program's next two buffered reads");

    using namespace nespole::nes;
    Cartridge cart;
    std::string error;
    require(cart.load(image.bytes, error), error);
    const auto fetch = [&](PpuFetch source) {
        cart.ppu_bus({2, PpuBusPhase::Read, source, 0, 0, 0});
        return cart.read_chr(2);
    };
    cart.reset();
    require(fetch(PpuFetch::BackgroundPattern) == 0x73 && fetch(PpuFetch::SpritePattern) == 0x73 &&
            fetch(PpuFetch::CpuData) == 0xff && fetch(PpuFetch::CpuData) == 0xff &&
            fetch(PpuFetch::CpuData) == 0x73,
            "Rendering has CHR immediately after reset and does not consume the first two CPU probes");
}

void discrete_registry() {
    using namespace nespole::nes;
    for (const auto key : {MapperKey{0, 0}, MapperKey{2, 0}, MapperKey{2, 1}, MapperKey{2, 2},
                           MapperKey{3, 0}, MapperKey{3, 1}, MapperKey{3, 2}, MapperKey{7, 0},
                           MapperKey{7, 1}, MapperKey{7, 2}, MapperKey{9, 0}, MapperKey{10, 0},
                           MapperKey{13, 0}, MapperKey{66, 0}, MapperKey{66, 2}, MapperKey{94, 0},
                           MapperKey{185, 0}, MapperKey{185, 4}, MapperKey{185, 5}, MapperKey{185, 6},
                           MapperKey{185, 7}}) {
        const auto* registration = find_mapper(key);
        require(registration && registration->factory, "The Nintendo board variant has an exact registry key");
    }
    require(!find_mapper({13, 1}) && !find_mapper({94, 1}) && !find_mapper({185, 1}) &&
            !find_mapper({185, 8}), "Undefined submappers are not accepted");
}

void homebrew_registry() {
    using namespace nespole::nes;
    for (const auto mapper : {28u, 31u, 218u, 324u}) {
        const auto* entry = find_mapper({mapper, 0});
        require(entry && entry->factory, "Homebrew board has an exact registry key");
        require(!find_mapper({mapper, 1}), "Undefined homebrew submapper is not accepted");
    }
}

void action53() {
    using namespace nespole::nes;
    auto image = make_rom({.mapper = 28, .prg_size = 0x80000, .chr_size = 0, .chr_ram = 9});
    Cartridge cart;
    std::string error;
    require(cart.load(image.bytes, error), error);
    const auto expect_prg = [&](unsigned low, unsigned high) {
        require(cart.read_cpu(0x8000).value == low * 2 && cart.read_cpu(0xc000).value == high * 2,
                "Action 53 maps both 16 KiB PRG windows");
    };
    const auto reg = [&](std::uint8_t select, std::uint8_t value) {
        cart.write_cpu(0x537a, select, 0);
        cart.write_cpu(0xc941, value, 0);
    };
    expect_prg(30, 31);
    cart.write_cpu(0x6000, 0x81, 0);
    expect_prg(30, 31);
    reg(0xff, 11);
    expect_prg(22, 23);
    reg(1, 5);
    reg(0x80, 0x2c);
    expect_prg(21, 23);
    reg(0x80, 0x28);
    expect_prg(22, 21);
    reg(0x80, 0x24);
    expect_prg(18, 19);

    reg(0, 0x12);
    cart.write_chr(3, 0x71);
    require(cart.nametable(0x2000) == 0x400, "Action 53 CHR select can also set one-screen mirroring");
    reg(0, 0x00);
    require(cart.nametable(0x2800) == 0 && cart.read_chr(3) == 0,
            "Action 53 banks CHR RAM in distinct 8 KiB pages");
    reg(0x80, 0x2e);
    reg(0, 0x12);
    require(cart.nametable(0x2400) == 0x400 && cart.nametable(0x2800) == 0 && cart.read_chr(3) == 0x71,
            "Action 53 user writes do not change H/V mirroring");
    reg(0x80, 0x3f);
    reg(1, 15);
    cart.reset();
    expect_prg(31, 23);
    require(cart.nametable(0x2400) == 0 && cart.nametable(0x2800) == 0x400 && cart.read_chr(3) == 0x71,
            "Action 53 warm reset preserves banking and mirroring");
    Bytes checkpoint;
    StateArchive{&checkpoint}.cartridge(cart, StateArchive::Layout::VsSystem);
    cart.write_cpu(0x8000, 14, 0);
    expect_prg(30, 23);
    cart.power();
    expect_prg(30, 31);
    StateArchive restore{nullptr, checkpoint};
    restore.cartridge(cart, StateArchive::Layout::VsSystem);
    require(restore.valid && restore.input.empty() && cart.read_chr(3) == 0x71,
            "Action 53 restores its register state and selected CHR RAM");
    expect_prg(31, 23);
}

void nsf_cart() {
    using namespace nespole::nes;
    for (const auto banks : {4u, 5u, 6u, 7u}) {
        auto image = make_rom({.mapper = 31, .prg_size = banks * 0x1000u, .chr_size = 0, .flags = 1});
        for (unsigned bank = 0; bank < banks; ++bank)
            image.prg()[bank * 0x1000 + 0x123] = bank + 1;
        Cartridge cart;
        std::string error;
        require(cart.load(image.bytes, error), error);
        require(cart.read_cpu(0xf123).value == banks && cart.read_cpu(0x8123).value == 1,
                "NSF cart boots from the last 4 KiB bank, including uneven PRG sizes");
        for (unsigned slot = 0; slot < 8; ++slot)
            cart.write_cpu(0x5128 + slot, slot % banks, 0);
        cart.write_cpu(0x4ff8, 1, 0);
        cart.write_cpu(0x6000, 1, 0);
        cart.write_cpu(0x8000, 1, 0);
        cart.reset();
        for (unsigned slot = 0; slot < 8; ++slot)
            require(cart.read_cpu(0x8123 + slot * 0x1000).value == slot % banks + 1,
                    "NSF cart decodes all eight write-only slots from A0–A2 and keeps them on reset");
        cart.write_cpu(0x5ff8, 0xff, 0);
        require(cart.read_cpu(0x8123).value == banks && cart.read_cpu(0x5ff8).mask == 0,
                "NSF cart mirrors high bank numbers without exposing slot registers on reads");
        cart.write_chr(0x1234, 0x45);
        require(cart.nametable(0x2400) == 0x400 && cart.nametable(0x2800) == 0 &&
                cart.read_chr(0x1234) == 0x45, "NSF cart has hardwired mirroring and unbanked CHR RAM");
        Bytes checkpoint;
        StateArchive{&checkpoint}.cartridge(cart, StateArchive::Layout::VsSystem);
        cart.power();
        require(cart.read_cpu(0x8123).value == 1 && cart.read_cpu(0xf123).value == banks,
                "NSF cart restores slot defaults on power");
        StateArchive restore{nullptr, checkpoint};
        restore.cartridge(cart, StateArchive::Layout::VsSystem);
        require(restore.valid && restore.input.empty() && cart.read_cpu(0x8123).value == banks,
                "NSF cart state restores slot selections");
    }
    Cartridge cart;
    std::string error;
    require(!cart.load(make_rom({.mapper = 31, .prg_size = 0}).bytes, error) &&
            error == "Truncated or unsupported NES ROM layout", "NSF cart rejects missing PRG ROM");
}

void magic_floor() {
    for (const auto format : {RomFormat::INes, RomFormat::Nes2}) {
        for (const auto flags : {0u, 1u, 8u, 9u}) {
            const unsigned line = (flags & 8) ? 12 + (flags & 1) : 11 - (flags & 1);
            auto image = make_rom({.mapper = 218, .prg_size = 0x4000, .chr_size = 0,
                                   .format = format, .flags = flags});
            Runner run(image.bytes);
            require(run.cpu(0x8000) == run.cpu(0xc000), "Magic Floor mirrors 16 KiB PRG");
            const auto read = [&](unsigned a) { return run.ppu(a); };
            const auto write = [&](unsigned a, std::uint8_t value) {
                require(run.nes.debug_write(MemorySpace::Ppu, a, value), "CIRAM address is writable");
            };
            write(0x0021, 0x62);
            write(line == 13 ? 0x2021 : 0x0021 | (1u << line), 0x75);
            for (const auto a : {0x0021u, 0x0421u, 0x0821u, 0x1021u, 0x2021u, 0x2421u,
                                 0x2821u, 0x2c21u, 0x3021u})
                require(read(a) == ((a & (1u << line)) ? 0x75 : 0x62),
                        "Magic Floor uses the selected PPU pin for both pattern and nametable CIRAM");
            const auto state = run.save();
            write(0x2021, 0x13);
            run.restore(state);
            require(read(0x2021) == (line == 13 ? 0x75 : 0x62), "Magic Floor restores shared CIRAM");
        }
    }
    nespole::nes::Cartridge cart;
    std::string error;
    require(!cart.load(make_rom({.mapper = 218}).bytes, error) &&
            error == "Truncated or unsupported NES ROM layout", "Magic Floor rejects cartridge CHR ROM");
}

void k1029_multicart() {
    using nespole::nes::MapperBusTestAccess;
    Runner run(make_rom({.mapper = 15, .prg_size = 0x100000, .chr_size = 0, .chr_ram = 7}).bytes);
    auto& cart = MapperBusTestAccess::cartridge(run.nes);
    const auto check = [&](std::array<std::uint8_t, 4> pages, bool horizontal) {
        require(std::array{run.cpu(0x8000), run.cpu(0xa000), run.cpu(0xc000), run.cpu(0xe000)} == pages &&
                cart.nametable(0x2400) == (horizontal ? 0 : 0x400), "K-1029 PRG and mirroring");
    };
    check({0, 1, 2, 3}, false);
    cart.write_cpu(0x7fff, 0xff, 0);
    check({0, 1, 2, 3}, false);
    cart.write_chr(0, 0x42);
    require(cart.read_chr(0) == 0 && cart.peek_cpu(0x6000).mask == 0,
            "K-1029 boots with CHR-RAM write protected and no WRAM");
    cart.write_cpu(0xe000, 0xe5, 0);
    check({72, 73, 74, 75}, true);
    cart.write_cpu(0xe001, 0xe5, 0);
    check({74, 75, 78, 79}, true);
    cart.write_chr(0, 0x11);
    require(cart.read_chr(0) == 0x11, "K-1029 UNROM mode enables CHR writes");
    cart.write_cpu(0xe002, 0xe5, 0);
    check({75, 75, 75, 75}, true);
    cart.write_chr(0, 0x22);
    require(cart.read_chr(0) == 0x22, "K-1029 NROM-64 mode enables CHR writes");
    cart.write_cpu(0xe002, 0x65, 0);
    check({74, 74, 74, 74}, true);
    cart.write_cpu(0xe003, 0xe5, 0);
    check({74, 75, 74, 75}, true);
    cart.write_chr(0, 0x33);
    require(cart.read_chr(0) == 0x22, "K-1029 NROM-128 mode protects CHR RAM");
    const auto saved = run.save();
    run.nes.reset();
    check({0, 1, 2, 3}, false);
    cart.write_chr(0, 0x44);
    require(cart.read_chr(0) == 0x22,
            "K-1029 reset clears the latch without erasing CHR");
    run.restore(saved);
    check({74, 75, 74, 75}, true);
}

void mapper15_hack_ram() {
    using nespole::nes::MapperBusTestAccess;
    const auto check = [](RomFormat format, unsigned ram) {
        Runner run(make_rom({.mapper = 15, .prg_size = 0x8000, .chr_size = 0,
                             .format = format, .prg_ram = ram}).bytes);
        auto& cart = MapperBusTestAccess::cartridge(run.nes);
        cart.write_cpu(0x6000, 0x39, 0);
        cart.write_cpu(0x7fff, 0xda, 0);
        require(cart.peek_cpu(0x6000).mask == 0xff && run.cpu(0x6000) == 0x39 &&
                run.cpu(0x7fff) == 0xda, "Mapper 15 hacks can use the full 8 KiB work RAM window");
        cart.write_cpu(0x8000, 0, 0);
        cart.write_chr(0x1fff, 0x64);
        require(cart.read_chr(0x1fff) == 0x64, "Mapper 15 hacks can upload tiles in mode 0");
        cart.write_cpu(0x8003, 0, 0);
        cart.write_chr(0x1fff, 0x75);
        require(cart.read_chr(0x1fff) == 0x75, "Mapper 15 hacks can upload tiles in mode 3");
        require(run.nes.battery_ram().size() == (ram == 0x70 ? 0x2000u : 0u),
                "Mapper 15 preserves the header's distinction between volatile and nonvolatile PRG RAM");
    };
    check(RomFormat::INes, 0);
    check(RomFormat::Nes2, 0x07);
    check(RomFormat::Nes2, 0x70);
}

void ambiguous_mapper169() {
    using nespole::nes::Cartridge;
    for (const auto format : {RomFormat::INes, RomFormat::Nes2}) {
        const auto image = make_rom({.mapper = 169, .prg_size = 0x100000, .chr_size = 0, .format = format});
        Cartridge cart;
        std::string error;
        require(!cart.load(image.bytes, error) && error == "Unsupported NES mapper 169",
                "Ambiguous mapper 169 headers must not load as K-1029");
    }
}

void novel_diamond() {
    using nespole::nes::MapperBusTestAccess;
    Runner run(make_rom({.mapper = 54, .prg_size = 0x20000, .chr_size = 0x10000, .flags = 1}).bytes);
    auto& cart = MapperBusTestAccess::cartridge(run.nes);
    for (unsigned bank = 0; bank < 8; ++bank) {
        cart.write_cpu(0xfe78 + bank, 0xff - bank, 0);
        const auto page = (bank & 3) * 4;
        require(run.cpu(0x8000) == page && run.cpu(0xc000) == page + 2 && run.ppu(0) == 8 * bank &&
                cart.nametable(0x2400) == 0x400, "Novel Diamond selects PRG-32, CHR-8 and fixed mirroring");
    }
    run.nes.reset();
    require(run.cpu(0x8000) == 12 && run.ppu(0) == 56, "Novel Diamond keeps its latch on warm reset");
    run.nes.power();
    require(run.cpu(0x8000) == 0 && run.ppu(0) == 0, "Novel Diamond clears its latch on power");
}

void mapper58() {
    using nespole::nes::MapperBusTestAccess;
    Runner run(make_rom({.mapper = 58, .prg_size = 0x20000, .chr_size = 0x10000}).bytes);
    auto& cart = MapperBusTestAccess::cartridge(run.nes);
    for (unsigned latch = 0; latch < 0x100; ++latch) {
        cart.write_cpu(0xbf00 + latch, ~latch, 0);
        const auto bank = latch & 7;
        const bool nrom128 = latch & 0x40;
        require(run.cpu(0x8000) == 2 * (nrom128 ? bank : bank & ~1u) &&
                run.cpu(0xc000) == 2 * (nrom128 ? bank : bank | 1) &&
                run.ppu(0) == (latch & 0x38) && cart.nametable(0x2400) == (latch & 0x80 ? 0 : 0x400),
                "Mapper 58 decodes all PRG, CHR, mode and mirroring bits from the address");
    }
    run.nes.reset();
    require(run.cpu(0x8000) == 0 && run.cpu(0xc000) == 2 && run.ppu(0) == 0 && cart.nametable(0x2400) == 0x400,
            "Mapper 58 resets to the NROM-256 menu");
}

void super_hik_128() {
    using nespole::nes::MapperBusTestAccess;
    Runner run(make_rom({.mapper = 128, .prg_size = 0x80000, .chr_size = 0, .chr_ram = 7}).bytes);
    auto& cart = MapperBusTestAccess::cartridge(run.nes);
    const auto check = [&](unsigned low, unsigned high, bool horizontal) {
        require(run.cpu(0x8000) == 2 * low && run.cpu(0xc000) == 2 * high &&
                cart.nametable(0x2400) == (horizontal ? 0 : 0x400), "Super HiK outer/inner PRG and mirroring");
    };
    check(0, 7, false);
    cart.write_cpu(0x8022, 0xfa, 0);
    check(10, 15, true);
    cart.write_chr(0x1fff, 0x63);
    cart.write_cpu(0xe040, 3, 0);
    check(19, 23, false);
    cart.write_cpu(0xf062, 2, 0);
    check(26, 31, true);
    cart.write_cpu(0x8000, 4, 0);
    check(28, 31, true);
    require(cart.read_chr(0x1fff) == 0x63, "Super HiK's CHR RAM stays writable and unbanked");
    const auto saved = run.save();
    run.nes.reset();
    check(0, 7, false);
    cart.write_cpu(0x8020, 5, 0);
    check(13, 15, false);
    run.restore(saved);
    cart.write_cpu(0x8000, 6, 0);
    check(30, 31, true);
}

void mapper200(unsigned submapper) {
    using nespole::nes::MapperBusTestAccess;
    const unsigned mirror_bit = submapper == 1 ? 4 : 8;
    Runner run(make_rom({.mapper = 200, .submapper = submapper, .prg_size = mirror_bit * 0x8000,
                        .chr_size = mirror_bit * 0x4000}).bytes);
    auto& cart = MapperBusTestAccess::cartridge(run.nes);
    for (unsigned latch = 0; latch < 16; ++latch) {
        cart.write_cpu(0x9a30 + latch, ~latch, 0);
        const auto bank = latch & (2 * mirror_bit - 1);
        require(run.cpu(0x8000) == 2 * bank && run.cpu(0xc000) == 2 * bank && run.ppu(0) == 8 * bank &&
                cart.nametable(0x2400) == (bank & mirror_bit ? 0 : 0x400),
                "Mapper 200 maps all NROM-128 game banks and the variant's mirroring pin");
    }
    cart.write_cpu(0xf004, 0, 0);
    require(run.cpu(0x8000) == 8, "Mapper 200 keeps PRG driven when the selected bank is installed");
    run.nes.reset();
    require(run.cpu(0x8000) == 8, "Mapper 200 retains its latch on warm reset");
    run.nes.power();
    require(run.cpu(0x8000) == 0 && run.ppu(0) == 0, "Mapper 200 clears its latch on power");

    Runner short_rom(make_rom({.mapper = 200, .submapper = submapper, .prg_size = 0x10000,
                              .chr_size = 0x8000}).bytes);
    auto& short_cart = MapperBusTestAccess::cartridge(short_rom.nes);
    require(short_cart.dip_count() == 16 && short_cart.set_dip(0x1273), "Mapper 200 exposes its solder pad values");
    short_cart.write_cpu(0xf0a4, 0, 0);
    require(short_cart.peek_cpu(0xc123).mask == 0xff && short_rom.cpu(0xc123) == 0x73,
            "Mapper 200 reads the low solder pad byte when the menu probes the missing fourth-bit bank");
    const auto saved = short_rom.save();
    short_cart.write_cpu(0xf0b8, 0, 0);
    require(short_cart.read_cpu(0x8abc, 0xff).resolve(0xff) == 0x12,
            "Mapper 200 reads the high solder pad byte when the menu probes the missing eighth bank");
    short_rom.restore(saved);
    require(short_rom.cpu(0xc123) == 0x73, "Mapper 200 restores the solder pad configuration and probe address");
}

void reset_nrom(unsigned mapper, unsigned games, bool nrom128) {
    const unsigned prg_size = nrom128 ? 0x4000 : 0x8000;
    auto image = make_rom({.mapper = mapper, .prg_size = games * prg_size, .chr_size = games * 0x2000, .flags = 1});
    Runner run(image.bytes);
    const auto check = [&](unsigned game) {
        require(run.cpu(0x8000) == game * (prg_size / 0x2000) &&
                run.cpu(0xc000) == run.cpu(0x8000) + (nrom128 ? 0 : 2) &&
                run.ppu(0) == game * 8, "Reset NROM selects matching PRG and CHR");
        const auto& cart = nespole::nes::MapperBusTestAccess::cartridge(run.nes);
        require(cart.nametable(0x2400) == 0x400 && cart.nametable(0x2800) == 0,
                "Reset NROM keeps header-defined vertical mirroring");
    };
    check(0);
    for (unsigned game = 1; game < games; ++game) {
        run.nes.reset();
        check(game);
    }
    const auto state = run.save();
    run.nes.reset();
    check(0);
    run.restore(state);
    check(games - 1);
    run.nes.power();
    check(0);
}

void contra_multicart() {
    using nespole::nes::MapperBusTestAccess;
    auto image = make_rom({.mapper = 230, .prg_size = 0xa0000, .chr_size = 0, .chr_ram = 7});
    image.prg()[0x1fffc] = 0x23;
    image.prg()[0x1fffd] = 0xc1;
    image.prg()[0x27ffc] = 0x56;
    image.prg()[0x27ffd] = 0xc4;
    Runner run(image.bytes);
    auto& cart = MapperBusTestAccess::cartridge(run.nes);
    const auto check = [&](unsigned low, unsigned high, bool vertical) {
        require(run.cpu(0x8000) == low * 2 && run.cpu(0xc000) == high * 2 &&
                cart.nametable(0x2400) == (vertical ? 0x400 : 0), "CTC-43A maps the selected PRG chip and mirroring");
    };
    check(0, 7, true);
    require(run.nes.debug_state().pc == 0xc123, "CTC-43A powers on into Contra");
    MapperBusTestAccess::write(run.nes, 0xffff, 0x25);
    check(5, 7, true);
    run.nes.reset();
    check(8, 9, false);
    require(run.nes.debug_state().pc == 0xc456, "CTC-43A warm reset boots the multicart menu");
    MapperBusTestAccess::write(run.nes, 0x8000, 0x67);
    check(15, 15, true);
    MapperBusTestAccess::write(run.nes, 0x8000, 0x1f);
    check(38, 39, false);
    run.nes.reset();
    check(0, 7, true);
    run.nes.reset();
    run.nes.power();
    check(0, 7, true);
}

void reset_42_in_1() {
    using nespole::nes::MapperBusTestAccess;
    auto image = make_rom({.mapper = 233, .prg_size = 0x100000, .chr_size = 0, .chr_ram = 7});
    image.prg()[0x07ffc] = 0x23;
    image.prg()[0x07ffd] = 0xc1;
    image.prg()[0x87ffc] = 0x56;
    image.prg()[0x87ffd] = 0xc4;
    Runner run(image.bytes);
    auto& cart = MapperBusTestAccess::cartridge(run.nes);
    const auto check = [&](unsigned low, unsigned high, unsigned nt0, unsigned nt1, unsigned nt2) {
        require(run.cpu(0x8000) == low * 2 && run.cpu(0xc000) == high * 2 &&
                cart.nametable(0x2000) == nt0 && cart.nametable(0x2400) == nt1 && cart.nametable(0x2800) == nt2,
                "42-in-1 selects the PRG window and one of four mirroring modes");
    };
    check(0, 1, 0, 0, 0);
    require(run.nes.debug_state().pc == 0xc123, "42-in-1 starts in the lower menu");
    MapperBusTestAccess::write(run.nes, 0xffff, 0xe3);
    check(3, 3, 0x400, 0x400, 0x400);
    run.nes.reset();
    check(32, 33, 0, 0, 0);
    require(run.nes.debug_state().pc == 0xc456, "42-in-1 warm reset boots the other menu");
    MapperBusTestAccess::write(run.nes, 0x8001, 0x47);
    check(38, 39, 0, 0x400, 0);
    MapperBusTestAccess::write(run.nes, 0x8000, 0xa1);
    check(33, 33, 0, 0, 0x400);
    run.nes.reset();
    check(0, 1, 0, 0, 0);
    run.nes.reset();
    run.nes.power();
    check(0, 1, 0, 0, 0);
}

void mapper226() {
    using nespole::nes::MapperBusTestAccess;
    auto image = make_rom({.mapper = 226, .prg_size = 0x200000, .chr_size = 0, .chr_ram = 7});
    Runner run(image.bytes);
    auto& cart = MapperBusTestAccess::cartridge(run.nes);
    require(run.cpu(0x8000) == 0 && run.cpu(0xc000) == 2 && cart.nametable(0x2400) == 0,
            "226 starts in horizontal 32 KiB mode");
    require(MapperBusTestAccess::write_pattern(cart, 0x1234, 0x5a), "226 CHR-RAM starts writable");
    cart.write_cpu(0xfffe, 0xe3, 0);
    cart.write_cpu(0xc001, 3, 0);
    require(run.cpu(0x8000) == 198 && run.cpu(0xc000) == 198 && cart.nametable(0x2400) == 0x400,
            "226 combines both data latches and mirrors the selected 16 KiB bank");
    require(!MapperBusTestAccess::write_pattern(cart, 0x1234, 0xa5) && run.ppu(0x1234) == 0x5a, "226 odd D1 protects CHR-RAM");
    const auto saved = run.save();
    cart.write_cpu(0xfffe, 0xc3, 0);
    cart.write_cpu(0xc001, 0, 0);
    require(run.cpu(0x8000) == 68 && run.cpu(0xc000) == 70 && MapperBusTestAccess::write_pattern(cart, 0x1234, 0xa5),
            "226 32 KiB mode replaces the low bank bit with CPU A14");
    run.restore(saved);
    require(run.cpu(0xc000) == 198 && !MapperBusTestAccess::write_pattern(cart, 0x1234, 0xa5), "226 state restores both registers");
    run.nes.reset();
    require(run.cpu(0x8000) == 0 && run.cpu(0xc000) == 2 && MapperBusTestAccess::write_pattern(cart, 0x1234, 0xa5),
            "226 reset clears both latches");

    auto three_chips = make_rom({.mapper = 226, .prg_size = 0x180000, .chr_size = 0, .chr_ram = 7});
    Runner ghostbusters(three_chips.bytes);
    auto& ghost_cart = MapperBusTestAccess::cartridge(ghostbusters.nes);
    ghost_cart.write_cpu(0x8000, 0x80, 0);
    require(!ghost_cart.peek_cpu(0x8000).mask, "226 63-in-1 leaves one chip-select combination unpopulated");
    ghost_cart.write_cpu(0x8001, 1, 0);
    require(ghostbusters.cpu(0x8000) == 128, "226 63-in-1 selects the third physical ROM");
    ghost_cart.write_cpu(0x8000, 0, 0);
    require(ghostbusters.cpu(0x8000) == 64, "226 63-in-1 selects the second physical ROM");
}

void mapper227(unsigned variant) {
    using nespole::nes::MapperBusTestAccess;
    auto image = make_rom({.mapper = 227, .submapper = variant, .prg_size = 0x100000, .chr_size = 0,
                           .flags = variant == 0 ? 2u : 0u, .prg_ram = variant == 0 ? 0x70u : 0u, .chr_ram = 7});
    image.prg()[62 * 0x4000 + 5] = 0xd5;
    image.prg()[62 * 0x4000 + 12] = 0xdc;
    Runner run(image.bytes);
    auto& cart = MapperBusTestAccess::cartridge(run.nes);
    require(run.cpu(0x8000) == 0 && run.cpu(0xc000) == 0 && cart.nametable(0x2400) == 0x400,
            "227 starts in vertical mirrored bank zero");
    cart.write_cpu(0x6000, 0x5a, 0);
    const auto ram = cart.peek_cpu(0x6000);
    require(variant == 0 ? ram.mask == 0xff && ram.value == 0x5a : !ram.mask,
            "227 RPG variant exposes declared PRG NVRAM");
    cart.write_cpu(0xf97f, 0, 0);
    require(run.cpu(0x8000) == 124 && run.cpu(0xc000) == (variant == 2 ? 64 : 112) &&
            cart.nametable(0x2400) == 0 && MapperBusTestAccess::write_pattern(cart, 0x0123, 0x5a),
            "227 fixed-zero UNROM, S ignores inner bit zero and submapper 2 grounds outer A17/A18");
    cart.write_cpu(0x837c, 0xff, 0);
    require(run.cpu(0x8000) == 126 && run.cpu(0xc000) == 126, "227 fixed-seven UNROM retains the outer bank");
    cart.write_cpu(0x81fc, 0xff, 0);
    require(run.cpu(0x8000) == 126 && run.cpu(0xc000) == 126, "227 NROM-128 mirrors both windows");
    cart.write_cpu(0x85fd, 0, 0);
    require(run.cpu(0x8000) == 124 && run.cpu(0xc000) == 126, "227 NROM-256 substitutes CPU A14");
    require(MapperBusTestAccess::write_pattern(cart, 0x0123, 0xa5) == (variant == 0) &&
            run.ppu(0x0123) == (variant == 0 ? 0xa5 : 0x5a), "227 multicart variants protect CHR-RAM only in NROM");
    require(run.nes.dip_count() == (variant == 1 ? 4u : 0u), "227 only submapper 1 exposes solder pads");
    if (variant == 1) {
        require(run.nes.set_dip(5) && !run.nes.set_dip(16), "227 accepts only the four DIP bits");
        require(run.cpu(0x800c) == 0xd5 && MapperBusTestAccess::read(run.nes, 0x800c) == 0xd5,
                "227 solder pads replace A0-A3 for both reads and peeks");
    } else require(run.cpu(0x800c) == 0xdc, "227 other variants do not route the solder pads");
    const auto saved = run.save();
    run.nes.reset();
    require(run.cpu(0x8000) == 0 && run.cpu(0xc000) == 0 && MapperBusTestAccess::write_pattern(cart, 0x0123, 0x5a),
            "227 reset clears the address latch and releases CHR protection");
    run.restore(saved);
    require(run.cpu(0xc000) == 126 && run.cpu(0x800c) == (variant == 1 ? 0xd5 : 0xdc),
            "227 save state restores the latch and DIP mapping");
    require(!nespole::nes::find_mapper({227, 3}), "227 rejects unknown variants");
}

void mapper227_batteryless_chr_protection() {
    using nespole::nes::MapperBusTestAccess;
    auto image = make_rom({.mapper = 227, .submapper = 0, .chr_size = 0, .chr_ram = 7});
    Runner run(image.bytes);
    auto& cart = MapperBusTestAccess::cartridge(run.nes);
    require(MapperBusTestAccess::write_pattern(cart, 0x0123, 0x5a), "227.0 without battery starts with writable CHR-RAM");
    for (const auto address : {0x8080, 0x8081, 0x8280, 0x8281}) {
        cart.write_cpu(address, 0, 0);
        require(!MapperBusTestAccess::write_pattern(cart, 0x0123, 0xa5) && run.ppu(0x0123) == 0x5a,
                "227.0 without battery protects CHR-RAM in both NROM modes regardless of L");
    }
    cart.write_cpu(0x8200, 0, 0);
    require(MapperBusTestAccess::write_pattern(cart, 0x0123, 0xa5) && run.ppu(0x0123) == 0xa5,
            "227.0 without battery releases CHR-RAM protection when O is cleared");
}

void mapper228(bool action52) {
    using nespole::nes::MapperBusTestAccess;
    auto image = make_rom({.mapper = 228, .prg_size = action52 ? 0x180000u : 0x80000u,
                           .chr_size = 0x80000, .format = RomFormat::INes});
    image.chr()[62 * 0x2000 + 0x0123] = 0x5a;
    Runner run(image.bytes);
    auto& cart = MapperBusTestAccess::cartridge(run.nes);
    const auto check_powerup = [&] {
        require(run.cpu(0x8000) == 0 && run.cpu(0xc000) == 2 && run.ppu(0x0123) == 0 &&
                cart.nametable(0x2400) == 0x400, "228 starts at PRG and CHR bank zero with vertical mirroring");
    };
    check_powerup();

    for (const auto a : {0x4020, 0x4023, 0x4abc, 0x5fff, 0x6000}) {
        cart.write_cpu(a, 0xaf, 0);
        require(!cart.peek_cpu(a).mask && cart.read_cpu(a, 0xc0).resolve(0xc0) == 0xc0,
                "228 has no expansion RAM or WRAM");
    }
    check_powerup();

    cart.write_cpu(0xe8cf, 3, 0);
    const unsigned second_rom = action52 ? 64 : 0;
    require(run.cpu(0x8000) == second_rom + 4 && run.cpu(0xa000) == second_rom + 5 &&
            run.cpu(0xc000) == second_rom + 6 && run.cpu(0xe000) == second_rom + 7 &&
            cart.nametable(0x2400) == 0 && cart.nametable(0x2800) == 0x400,
            "228 NROM-256 uses an even/odd bank pair and A13 selects horizontal mirroring");
    cart.write_cpu(0xb027, 1, 0);
    if (action52) {
        require(!cart.peek_cpu(0x8000).mask && !cart.peek_cpu(0xffff).mask &&
                cart.read_cpu(0xc000, 0xa5).resolve(0xa5) == 0xa5, "228 Action 52 chip select 2 leaves PRG open bus");
    } else {
        require(run.cpu(0x8000) == 0 && run.cpu(0xc000) == 0, "228 Cheetahmen II aliases chip select 2 to its sole ROM");
    }
    require(run.ppu(0x200) == 29 * 8, "228 CHR remains mapped independently of the PRG chip select");

    cart.write_cpu(0xf8ff, 0xfe, 0);
    const unsigned third_rom = action52 ? 128 : 0;
    const auto check_selected = [&] {
        require(run.cpu(0x8000) == third_rom + 6 && run.cpu(0xc000) == third_rom + 6 &&
                run.cpu(0xe000) == third_rom + 7 && run.ppu(0x0123) == 0x5a &&
                cart.nametable(0x2400) == 0, "228 NROM-128 mirrors the odd bank and CHR uses A3-A0 and D1-D0");
    };
    check_selected();
    require(!MapperBusTestAccess::write_pattern(cart, 0x0123, 0xa5), "228 CHR ROM is read-only");
    const auto state = run.save();
    run.nes.reset();
    check_powerup();
    run.restore(state);
    check_selected();
    cart.power();
    check_powerup();
}

void mapper237() {
    using nespole::nes::MapperBusTestAccess;
    auto image = make_rom({.mapper = 237, .prg_size = 0x100000, .chr_size = 0, .chr_ram = 7});
    image.prg()[63 * 0x4000 + 2] = 0xd2;
    Runner run(image.bytes);
    auto& cart = MapperBusTestAccess::cartridge(run.nes);
    require(run.cpu(0x8000) == 0 && run.cpu(0xc000) == 14, "237 starts in outer bank zero UNROM");
    cart.write_cpu(0xc004, 0x3b, 0);
    require(run.cpu(0x8000) == 118 && run.cpu(0xc000) == 126 && cart.nametable(0x2400) == 0x400,
            "237 combines the third outer bit from the address with D3-D4");
    cart.write_cpu(0xc005, 0x5b, 0);
    require(run.cpu(0x8000) == 116 && run.cpu(0xc000) == 0xd2 && cart.nametable(0x2400) == 0,
            "237 transparent UNROM forces the low bank even and type mode forces PRG A1 high");
    cart.write_cpu(0x8004, 0xbd, 0);
    require(run.cpu(0x8000) == 122 && run.cpu(0xc000) == 122, "237 nontransparent NROM mirrors 16 KiB");
    cart.write_cpu(0xfffe, 0xfd, 0);
    require(run.cpu(0x8000) == 120 && run.cpu(0xc000) == 122, "237 transparent NROM selects 32 KiB");
    const auto saved = run.save();
    cart.write_cpu(0x8000, 2, 0);
    require(run.cpu(0x8000) == 116 && run.cpu(0xc000) == 118 && cart.nametable(0x2400) == 0x400,
            "237 locked writes change only the inner bank");
    run.nes.reset();
    cart.write_cpu(0x8000, 0x83, 0);
    require(run.cpu(0x8000) == 6 && run.cpu(0xc000) == 6, "237 reset clears the lock and outer bank");
    run.restore(saved);
    cart.write_cpu(0x8000, 2, 0);
    require(run.cpu(0x8000) == 116 && run.cpu(0xc000) == 118, "237 save state restores the lock");
}

void mapper255() {
    using nespole::nes::MapperBusTestAccess;
    auto image = make_rom({.mapper = 255, .prg_size = 0x200000, .chr_size = 0x100000});
    image.chr()[0x2000 * 0x77] = 0xa7;
    Runner run(image.bytes);
    auto& cart = MapperBusTestAccess::cartridge(run.nes);
    require(run.cpu(0x8000) == 0 && run.cpu(0xc000) == 2 && cart.nametable(0x2400) == 0x400,
            "255 powers up with a deterministic zero latch");
    cart.write_cpu(0x5857, 0xaf, 0);
    require(!cart.peek_cpu(0x5857).mask, "255 unpopulated 74'670 leaves expansion reads open bus");
    cart.write_cpu(0xf577, 0, 0);
    require(run.cpu(0x8000) == 170 && run.cpu(0xc000) == 170 && run.ppu(0) == 0xa7 &&
            cart.nametable(0x2400) == 0, "255 A14 selects outer PRG and CHR, and A12 mirrors 16 KiB");
    const auto saved = run.save();
    cart.write_cpu(0xe577, 0xff, 0);
    require(run.cpu(0x8000) == 168 && run.cpu(0xc000) == 170 && run.ppu(0) == 0xa7,
            "255 32 KiB mode uses CPU A14 and ignores write data");
    run.nes.reset();
    require(run.cpu(0x8000) == 168 && run.cpu(0xc000) == 170, "255 latches survive warm reset");
    run.restore(saved);
    require(run.cpu(0x8000) == 170 && run.ppu(0) == 0xa7, "255 state restores the address latch");
}

void mapper261() {
    using nespole::nes::MapperBusTestAccess;
    auto image = make_rom({.mapper = 261, .prg_size = 0x40000, .chr_size = 0x20000});
    Runner run(image.bytes);
    auto& cart = MapperBusTestAccess::cartridge(run.nes);
    cart.write_cpu(0xc3bd, 0, 0);
    require(run.cpu(0x8000) == 30 && run.cpu(0xc000) == 30 && run.ppu(0) == 104 &&
            cart.nametable(0x2400) == 0, "261 independently decodes the PRG bank, CHR bank and mirroring");
    const auto saved = run.save();
    cart.write_cpu(0xc3e2, 0xff, 0);
    require(run.cpu(0x8000) == 28 && run.cpu(0xc000) == 30 && run.ppu(0) == 16 &&
            cart.nametable(0x2400) == 0x400, "261 32 KiB mode ignores A5 and selects vertical mirroring");
    run.nes.reset();
    require(run.cpu(0x8000) == 0 && run.cpu(0xc000) == 0 && run.ppu(0) == 0, "261 reset clears the latch");
    run.restore(saved);
    require(run.cpu(0x8000) == 30 && run.ppu(0) == 104, "261 state restores the address latch");
}

void mapper265() {
    using nespole::nes::MapperBusTestAccess;
    auto image = make_rom({.mapper = 265, .prg_size = 0x200000, .chr_size = 0, .chr_ram = 7});
    Runner run(image.bytes);
    auto& cart = MapperBusTestAccess::cartridge(run.nes);
    require(run.cpu(0x8000) == 0 && run.cpu(0xc000) == 14 && MapperBusTestAccess::write_pattern(cart, 0x1234, 0x5a),
            "265 starts in outer bank zero UNROM with writable CHR-RAM");
    cart.write_cpu(0xc061, 5, 0);
    require(run.cpu(0x8000) == 56 && run.cpu(0xc000) == 62, "265 can route CPU A14 in the switchable UNROM window");
    cart.write_cpu(0xc1e0, 5, 0);
    require(run.cpu(0x8000) == 122 && run.cpu(0xc000) == 122, "265 mirrors the data-selected bank in NROM-128");
    cart.write_cpu(0xa3e3, 5, 0);
    require(run.cpu(0x8000) == 248 && run.cpu(0xc000) == 250 && cart.nametable(0x2400) == 0,
            "265 A9/A8/A6/A5 select outer bank and A0 enables NROM-256");
    const auto saved = run.save();
    cart.write_cpu(0x8000, 0xfe, 0);
    require(run.cpu(0x8000) == 252 && run.cpu(0xc000) == 254 && cart.nametable(0x2400) == 0 &&
            run.ppu(0x1234) == 0x5a, "265 locks address bits but still latches D0-D2");
    run.nes.reset();
    cart.write_cpu(0x8000, 1, 0);
    require(run.cpu(0x8000) == 2 && run.cpu(0xc000) == 14 && cart.nametable(0x2400) == 0x400,
            "265 reset clears both latches and the lock");
    run.restore(saved);
    cart.write_cpu(0x8000, 6, 0);
    require(run.cpu(0x8000) == 252 && run.cpu(0xc000) == 254, "265 state restores both latches and the lock");
}

void realtec_multicart(unsigned mapper) {
    using nespole::nes::MapperBusTestAccess;
    auto image = make_rom({.mapper = mapper, .prg_size = 0x40000, .chr_size = 0x20000});
    for (const unsigned bank : {9u, 15u})
        for (unsigned dip = 0; dip < 16; ++dip)
            image.prg()[bank * 0x4000 + 0x120 + dip] = bank * 16 + dip;
    Runner run(image.bytes);
    auto& cart = MapperBusTestAccess::cartridge(run.nes);
    const auto write = [&](std::uint16_t a) { MapperBusTestAccess::write(run.nes, a, 0xff); };
    const auto menu = [&] {
        require(run.cpu(0x8000) == 0 && run.cpu(0xc000) == 14 && run.ppu(0) == 0 &&
                cart.nametable(0x2400) == 0x400, "Realtec resets to the vertical UNROM menu");
    };
    menu();
    require(run.nes.dip_count() == 4 && run.nes.set_dip(5) && !run.nes.set_dip(16), "Realtec exposes four solder pads");
    write(0xbfed);
    write(0xd149);
    require(run.cpu(0x8000) == 18 && run.cpu(0xc000) == 30 && run.ppu(0) == 104 &&
            cart.nametable(0x2400) == 0, "Realtec latches wired CPU address bits for PRG, CHR and mirroring");
    require(run.cpu(0x812c) == 0x9c && run.cpu(0xc12c) == 0xfc, "Realtec reads unmodified PRG outside pad mode");
    write(0xd159);
    require(run.cpu(0x812c) == 0x95 && MapperBusTestAccess::read(run.nes, 0xc12c) == 0xf5,
            "Realtec substitutes the DIP for PRG A0-A3 on CPU reads and peeks");
    const auto saved = run.save();
    write(0xc029);
    require(run.cpu(0x8000) == 16 && run.cpu(0xc000) == 18, "Realtec NROM-256 uses CPU A14");
    write(0xc039);
    require(run.cpu(0x8000) == 18 && run.cpu(0xc000) == 18, "Realtec NROM-128 mirrors the selected page");
    run.nes.reset();
    menu();
    require(run.nes.dip_value() == 5, "Realtec solder pads persist across warm reset");
    run.nes.power();
    menu();
    require(run.nes.dip_value() == 5 && run.nes.set_dip(2), "Realtec solder pads persist across power");
    run.restore(saved);
    require(run.nes.dip_value() == 5 && run.cpu(0x812c) == 0x95 && run.ppu(0) == 104,
            "Realtec save state restores both latches and the DIP setting");
}

void realtec_8106() {
    using nespole::nes::MapperBusTestAccess;
    auto image = make_rom({.mapper = 236, .prg_size = 0x80000, .chr_size = 0, .chr_ram = 7});
    Runner run(image.bytes);
    auto& cart = MapperBusTestAccess::cartridge(run.nes);
    cart.write_chr(0x1234, 0x5a);
    MapperBusTestAccess::write(run.nes, 0x807b, 0);
    MapperBusTestAccess::write(run.nes, 0xc0cd, 0);
    require(run.cpu(0x8000) == 58 && run.cpu(0xc000) == 62 && run.ppu(0x1234) == 0x5a &&
            cart.nametable(0x2400) == 0, "Realtec 8106 routes A0-A2 of the lower latch to outer PRG, not CHR");
}

void pulse_a12(nespole::nes::Cartridge& cart, std::uint64_t& m2) {
    using namespace nespole::nes;
    cart.ppu_bus({0x0000, PpuBusPhase::Address, PpuFetch::BackgroundPattern, 0, 0, 0});
    for (unsigned i = 0; i < 3; ++i) cart.clock_m2(m2++);
    cart.ppu_bus({0x1000, PpuBusPhase::Address, PpuFetch::BackgroundPattern, 0, 0, 0});
}

void farid_slrom() {
    using namespace nespole::nes;
    auto image = make_rom({.mapper = 323, .prg_size = 0x100000, .chr_size = 0x100000});
    Cartridge cart;
    std::string error;
    require(cart.load(image.bytes, error), error);
    std::uint64_t cycle = 16;
    const auto write = [&](std::uint16_t address, std::uint8_t value) { cart.write_cpu(address, value, cycle += 4); };
    const auto expect = [&](unsigned low, unsigned high, unsigned chr, std::string_view reason) {
        require(cart.peek_cpu(0x8000).value == low && cart.peek_cpu(0xc000).value == high &&
                cart.read_chr(0x0000) == chr, reason);
    };
    expect(0, 14, 0, "Farid SLROM powers on in the first 128 KiB game");
    write(0x6000, 0x30);
    expect(48, 62, 128, "Farid SLROM bits 6-4 select the 128 KiB PRG and CHR game");
    write(0x6000, 0x48);
    expect(64, 78, 0, "Farid SLROM accepts the locking write itself");
    write(0x6000, 0x10);
    expect(64, 78, 0, "Farid SLROM bit 3 locks the game register");
    Bytes checkpoint;
    StateArchive{&checkpoint}.cartridge(cart, StateArchive::Layout::VsSystem);
    cart.reset();
    expect(0, 14, 0, "Farid SLROM warm reset unlocks and returns to the menu game");
    for (const auto bit : {0, 0, 0, 0, 1}) write(0xe000, bit);
    write(0x6000, 0x30);
    expect(0, 14, 0, "Farid SLROM ignores the game register while MMC1 WRAM is disabled");
    cart.power();
    expect(0, 14, 0, "Farid SLROM power clears the game register");
    StateArchive restore{nullptr, checkpoint};
    restore.cartridge(cart, StateArchive::Layout::VsSystem);
    require(restore.valid && restore.input.empty(), "Farid SLROM state is valid");
    expect(64, 78, 0, "Farid SLROM restores the locked game");
}

void batmap() {
    using namespace nespole::nes;
    auto image = make_rom({.mapper = 399, .prg_size = 0x100000, .chr_size = 0, .chr_ram = 9});
    Cartridge cart;
    std::string error;
    require(cart.load(image.bytes, error), error);
    std::uint64_t cycle = 16, m2 = 0;
    const auto write = [&](std::uint16_t address, std::uint8_t value) { cart.write_cpu(address, value, cycle += 4); };
    const auto expect_prg = [&](std::array<unsigned, 4> banks, std::string_view reason) {
        for (unsigned slot = 0; slot < 4; ++slot)
            require(cart.peek_cpu(static_cast<std::uint16_t>(0x8000 + slot * 0x2000)).value == banks[slot], reason);
    };
    expect_prg({0, 0, 0, 127}, "BATMAP powers on with the first and last 8 KiB banks fixed");
    write(0x8001, 0x05);
    write(0x8001, 0x92);
    expect_prg({0, 5, 0x12, 127}, "BATMAP $8001 bit 7 selects which middle PRG window to bank");
    write(0x8000, 0x03);
    cart.write_chr(0x0000, 0xaa);
    write(0x8000, 0x85);
    cart.write_chr(0x1000, 0xbb);
    require(cart.read_chr(0x0000) == 0xaa && cart.read_chr(0x1000) == 0xbb, "BATMAP maps two 4 KiB CHR-RAM windows");
    write(0x8000, 0x00);
    write(0x8000, 0x83);
    require(cart.read_chr(0x0000) == 0 && cart.read_chr(0x1000) == 0xaa, "BATMAP $8000 bit 7 selects the CHR window");
    write(0xa000, 0);
    require(cart.nametable(0x2000) != cart.nametable(0x2400) && cart.nametable(0x2000) == cart.nametable(0x2800),
            "BATMAP selects vertical mirroring");
    write(0xa000, 1);
    require(cart.nametable(0x2000) == cart.nametable(0x2400) && cart.nametable(0x2000) != cart.nametable(0x2800),
            "BATMAP selects horizontal mirroring");
    write(0xc000, 1);
    write(0xc001, 0);
    write(0xe001, 0);
    pulse_a12(cart, m2);
    require(!cart.irq(), "BATMAP reloads the MMC3 counter on the first A12 rise");
    pulse_a12(cart, m2);
    require(cart.irq(), "BATMAP fires the MMC3 IRQ when the counter reaches zero");
    write(0xe000, 0);
    require(!cart.irq(), "BATMAP acknowledges the MMC3 IRQ");
    Bytes checkpoint;
    StateArchive{&checkpoint}.cartridge(cart, StateArchive::Layout::VsSystem);
    cart.power();
    expect_prg({0, 0, 0, 127}, "BATMAP power clears the PRG banks");
    StateArchive restore{nullptr, checkpoint};
    restore.cartridge(cart, StateArchive::Layout::VsSystem);
    require(restore.valid && restore.input.empty(), "BATMAP state is valid");
    expect_prg({0, 5, 0x12, 127}, "BATMAP restores its PRG banks");
}

void coolgirl_mmc5_scanline() {
    using namespace nespole::nes;
    auto image = make_rom({.mapper = 342, .prg_size = 0x100000, .chr_size = 0, .prg_ram = 9, .chr_ram = 12});
    Cartridge cart;
    std::string error;
    require(cart.load(image.bytes, error), error);
    std::uint64_t cycle = 16;
    const auto write = [&](std::uint16_t address, std::uint8_t value) { cart.write_cpu(address, value, cycle += 4); };
    const auto read = [&](std::uint16_t address) {
        cart.ppu_bus({address, PpuBusPhase::Read, PpuFetch::None, 0, 0, 0});
    };
    const auto line_start = [&] {
        read(0x2000);
        read(0x23c0);
    };
    const auto line_rest = [&] {
        for (unsigned tile = 0; tile < 40; ++tile) {
            read(0x0000);
            read(0x0008);
            read(0x2000);
            read(0x23c0);
        }
        read(0x0000);
        read(0x0008);
        read(0x2000);
        read(0x2000);
    };
    write(0x5006, 0x0f);
    write(0x5007, 0x80);
    write(0x5203, 2);
    write(0x5204, 0x80);
    for (unsigned i = 0; i < 16; ++i) cart.clock_m2(cycle += 12);
    require(!(cart.peek_cpu(0x5204).value & 0x40), "COOLGIRL MMC5 mode reports v-blank after PPU reads stop");
    line_start();
    line_rest();
    require(cart.peek_cpu(0x5204).value & 0x40, "COOLGIRL MMC5 mode reports in-frame once rendering reads resume");
    for (unsigned line = 0; line < 2; ++line) {
        line_start();
        line_rest();
    }
    require(!cart.irq(), "COOLGIRL MMC5 mode keeps its raster IRQ quiet through the line before the target");
    line_start();
    require(cart.irq() && cart.peek_cpu(0x5204).value & 0x80,
            "COOLGIRL MMC5 mode fires its raster IRQ at the start of the target line");
    write(0x5204, 0x80);
    require(!cart.irq(), "COOLGIRL MMC5 mode acknowledges its raster IRQ");
}

void coolgirl() {
    using namespace nespole::nes;
    auto image = make_rom({.mapper = 342, .prg_size = 0x100000, .chr_size = 0, .prg_ram = 9, .chr_ram = 12});
    Cartridge cart;
    std::string error;
    require(cart.load(image.bytes, error), error);
    std::uint64_t cycle = 16, m2 = 0;
    const auto write = [&](std::uint16_t address, std::uint8_t value) { cart.write_cpu(address, value, cycle += 4); };
    const auto expect_prg = [&](std::array<unsigned, 4> banks, std::string_view reason) {
        for (unsigned slot = 0; slot < 4; ++slot)
            require(cart.peek_cpu(static_cast<std::uint16_t>(0x8000 + slot * 0x2000)).value == banks[slot], reason);
    };
    const auto expect_chr = [&](std::array<unsigned, 8> banks, std::string_view reason) {
        for (unsigned slot = 0; slot < 8; ++slot)
            require(cart.read_chr(static_cast<std::uint16_t>(slot * 0x400)) == 0x40 + banks[slot], reason);
    };
    expect_prg({0, 1, 14, 15}, "COOLGIRL powers on in a 128 KiB window with the last bank fixed");
    write(0x5005, 0x08);
    const std::pair<unsigned, std::array<unsigned, 4>> prg_modes[]{
        {0, {4, 5, 14, 15}}, {1, {14, 15, 4, 5}}, {4, {4, 1, 14, 15}},
        {5, {14, 1, 4, 15}}, {6, {0, 1, 2, 3}},   {7, {4, 5, 6, 7}},
    };
    for (const auto& [mode, banks] : prg_modes) {
        write(0x5003, static_cast<std::uint8_t>(mode << 5));
        expect_prg(banks, "COOLGIRL maps every declared PRG mode");
    }
    write(0x5003, 0);
    write(0x5002, 0);
    expect_prg({4, 5, 126, 127}, "COOLGIRL $5002 widens the PRG mask");

    write(0x5007, 0x02);
    write(0x5004, 7 << 5);
    for (unsigned slot = 0; slot < 8; ++slot)
        cart.write_chr(static_cast<std::uint16_t>(slot * 0x400), static_cast<std::uint8_t>(0x40 + slot));
    write(0x5004, 0);
    write(0x5003, 0x01);
    for (unsigned slot = 0; slot < 8; ++slot)
        cart.write_chr(static_cast<std::uint16_t>(slot * 0x400), static_cast<std::uint8_t>(0x48 + slot));
    const std::pair<unsigned, std::array<unsigned, 8>> chr_modes[]{
        {0, {8, 9, 10, 11, 12, 13, 14, 15}}, {1, {0, 1, 2, 3, 0, 1, 2, 3}}, {2, {8, 9, 2, 3, 4, 5, 6, 7}},
        {3, {4, 5, 6, 7, 8, 9, 2, 3}},       {4, {8, 9, 10, 11, 4, 5, 6, 7}}, {5, {8, 9, 10, 11, 4, 5, 6, 7}},
        {6, {8, 9, 2, 3, 4, 5, 6, 7}},       {7, {8, 1, 2, 3, 4, 5, 6, 7}},
    };
    for (const auto& [mode, banks] : chr_modes) {
        write(0x5004, static_cast<std::uint8_t>(mode << 5));
        expect_chr(banks, "COOLGIRL maps every declared CHR mode");
    }
    write(0x5004, 5 << 5);
    write(0x5006, 0x11);
    cart.read_chr(0x0fe8);
    expect_chr({0, 1, 2, 3, 4, 5, 6, 7}, "COOLGIRL MMC2 mode switches the low window on the $0FE8 latch");
    cart.read_chr(0x0fd8);
    expect_chr({8, 9, 10, 11, 4, 5, 6, 7}, "COOLGIRL MMC2 mode switches back on the $0FD8 latch");
    write(0x5006, 0);
    write(0x5007, 0x01);
    cart.write_chr(0x0000, 0x99);
    require(cart.read_chr(0x0000) == 0x48, "COOLGIRL write-protects CHR-RAM unless $5007 bit 1 is set");

    cart.write_cpu(0x6000, 0x5a, cycle += 4);
    write(0x5005, 0x09);
    cart.write_cpu(0x6000, 0xa5, cycle += 4);
    write(0x5005, 0x08);
    require(cart.peek_cpu(0x6000).value == 0x5a, "COOLGIRL keeps each WRAM page separate");
    write(0x5005, 0x09);
    require(cart.peek_cpu(0x6000).value == 0xa5, "COOLGIRL $5005 bits 1-0 select the WRAM page");
    write(0x5005, 0x08);

    require(cart.nametable(0x2000) != cart.nametable(0x2400), "COOLGIRL defaults to vertical mirroring");
    write(0x5007, 0x09);
    require(cart.nametable(0x2000) == cart.nametable(0x2400) && cart.nametable(0x2000) != cart.nametable(0x2800),
            "COOLGIRL $5007 bits 4-3 select horizontal mirroring");
    write(0x5007, 0x01);

    cart.write_cpu(0x5003, 0x00, cycle += 4);
    cart.write_cpu(0x5003, 0xe0, cycle + 1);
    expect_prg({4, 5, 126, 127}, "COOLGIRL ignores a register write on the cycle after another one");
    write(0x5007, 0x81);
    write(0x5003, 0xe0);
    expect_prg({4, 5, 126, 127}, "COOLGIRL $5007 bit 7 locks the configuration registers");

    Bytes checkpoint;
    StateArchive{&checkpoint}.cartridge(cart, StateArchive::Layout::VsSystem);
    cart.reset();
    expect_prg({0, 1, 14, 15}, "COOLGIRL reset returns to the menu configuration");
    write(0x5003, 0xe0);
    expect_prg({0, 1, 2, 3}, "COOLGIRL reset clears the lockout");
    StateArchive restore{nullptr, checkpoint};
    restore.cartridge(cart, StateArchive::Layout::VsSystem);
    require(restore.valid && restore.input.empty(), "COOLGIRL state is valid");
    expect_prg({4, 5, 126, 127}, "COOLGIRL restores its configuration");

    cart.power();
    write(0x5006, 0x14);
    write(0x8000, 0x06);
    write(0x8001, 0x03);
    require(cart.peek_cpu(0x8000).value == 3, "COOLGIRL MMC3 mode banks PRG through $8000/$8001");
    write(0xc000, 1);
    write(0xc001, 0);
    write(0xe001, 0);
    pulse_a12(cart, m2);
    require(!cart.irq(), "COOLGIRL MMC3 mode reloads its counter on the first A12 rise");
    pulse_a12(cart, m2);
    require(cart.irq(), "COOLGIRL MMC3 mode fires its IRQ at zero");
    write(0xe000, 0);
    require(!cart.irq(), "COOLGIRL MMC3 mode acknowledges its IRQ");
}

void farid_unrom() {
    using namespace nespole::nes;
    auto image = make_rom({.mapper = 324, .prg_size = 0x100000, .chr_size = 0});
    for (unsigned bank = 0; bank < 64; ++bank) {
        image.prg()[bank * 0x4000 + 0x10] = 0xff;
        image.prg()[bank * 0x4000 + 0x11] = 0x27;
    }
    Cartridge cart;
    std::string error;
    require(cart.load(image.bytes, error), error);
    const auto expect_prg = [&](unsigned outer, unsigned inner) {
        require(cart.read_cpu(0x8000).value == (outer * 8 + inner) * 2 &&
                cart.read_cpu(0xc000).value == (outer * 8 + 7) * 2,
                "Farid UNROM maps a switchable and a fixed bank within the selected game");
    };
    expect_prg(0, 0);
    cart.write_cpu(0x8011, 0xb5, 0);
    expect_prg(0, 5);
    cart.write_cpu(0xc010, 0xb2, 0);
    expect_prg(3, 2);
    cart.write_cpu(0x8010, 0xc1, 0);
    expect_prg(3, 1);
    cart.write_cpu(0x8010, 0x04, 0);
    cart.write_cpu(0x8010, 0xda, 0);
    expect_prg(5, 2);
    cart.write_cpu(0x8010, 0x03, 0);
    cart.write_cpu(0x8010, 0xe6, 0);
    expect_prg(5, 6);
    Bytes checkpoint;
    StateArchive{&checkpoint}.cartridge(cart, StateArchive::Layout::VsSystem);
    cart.reset();
    expect_prg(0, 6);
    cart.write_cpu(0x8010, 0xa7, 0);
    expect_prg(0, 7);
    cart.write_cpu(0x8010, 0, 0);
    cart.write_cpu(0x8010, 0xa3, 0);
    expect_prg(2, 3);
    cart.power();
    expect_prg(0, 0);
    StateArchive restore{nullptr, checkpoint};
    restore.cartridge(cart, StateArchive::Layout::VsSystem);
    require(restore.valid && restore.input.empty(), "Farid UNROM latch state is valid");
    cart.write_cpu(0x8010, 0, 0);
    cart.write_cpu(0x8010, 0xf1, 0);
    expect_prg(5, 1);
}

void vs_unisystem() {
    for (const std::size_t prg_size : {0x8000, 0xa000}) {
        const bool gumshoe = prg_size == 0xa000;
        auto image = make_rom({.mapper = 99, .prg_size = prg_size, .chr_size = 0x4000,
                               .flags = gumshoe ? 8u : 1u, .prg_ram = gumshoe ? 4u : 0u,
                               .console = RomConsole::VsSystem});
        Program program;
        program.wait_for(0x7f);
        program.store(0x6000, 0x12);
        program.store(0x7fff, 0x34);
        program.store(0x8000, 4);
        program.store(0x4016, 7);
        program.wait_for(0x7e);
        program.store(0x4016, 3);
        program.push_back(0x02);
        auto prg = image.prg();
        std::copy(program.begin(), program.end(), prg.begin() + 0x6100);
        prg[0x7ffc] = 0;
        prg[0x7ffd] = 0xe1;

        Runner run(image.bytes);
        const std::array<unsigned, 4> unselected{0, 1, 2, 3};
        const std::array<unsigned, 4> selected{gumshoe ? 4u : 0u, 1, 2, 3};
        require(run.nes.mapper() == 99 && run.nes.debug_state().pc == 0xe100 && run.nes.prg_banks() == unselected &&
                run.cpu(0x6000) == 0 && run.ppu(0x0400) == 1, "Mapper 99 powers on with bank zero and cleared WRAM");
        require(run.nes.debug_write(MemorySpace::Wram, 0x7f, 1), "Release mapper 99 banking program");
        const auto trace = run.cycles(100);
        require(std::ranges::any_of(trace.writes, [](const BusWrite& write) {
                    return write.address == 0x4016 && write.value == 7;
                }) && run.nes.vs_chr_bank() && run.ppu(0x0400) == 9 && run.nes.prg_banks() == selected &&
                run.cpu(0x8000) == selected[0] && run.cpu(0xa000) == 1 && run.cpu(0xc000) == 2 &&
                run.cpu(0xe000) == 3, "Mapper 99 switches CHR and only the Gumshoe low PRG window");
        require(run.cpu(0x6800) == 0x12 && run.cpu(0x7800) == 0x12 &&
                run.cpu(0x67ff) == 0x34 && run.cpu(0x77ff) == 0x34, "Mapper 99 mirrors 2 KiB WRAM four times");
        require(run.nes.debug_write(MemorySpace::Ppu, 0x2000, 0x56) &&
                run.ppu(0x2800) == (gumshoe ? 0 : 0x56) && run.ppu(0x2400) == 0,
                "Mapper 99 honors four-screen and vertical header wiring");

        const auto state = run.save();
        require(run.nes.debug_write(MemorySpace::Wram, 0x7e, 1), "Release mapper 99 clear-bank write");
        run.cycles(24);
        require(run.nes.prg_banks() == unselected && run.ppu(0x0400) == 1 && !run.nes.vs_chr_bank(),
                "Writing OUT2 low clears both banks even if the other $4016 bits stay set");
        require(run.nes.debug_write(MemorySpace::Cpu, 0x6fff, 0x78), "Change mapped WRAM after saving");
        run.restore(state);
        require(run.nes.prg_banks() == selected && run.ppu(0x0400) == 9 && run.nes.vs_chr_bank() &&
                run.cpu(0x7800) == 0x12 && run.cpu(0x6fff) == 0x34, "Mapper 99 restores its latch and WRAM");
        run.nes.reset();
        require(run.nes.prg_banks() == unselected && run.ppu(0x0400) == 1 && !run.nes.vs_chr_bank() &&
                run.cpu(0x7800) == 0x12, "Mapper 99 warm reset clears banking but preserves WRAM");
        run.restore(state);
        run.nes.power();
        require(run.nes.prg_banks() == unselected && run.ppu(0x0400) == 1 && !run.nes.vs_chr_bank(),
                "Mapper 99 power clears the banking latch");
    }
}

void vs_unisystem_layouts() {
    using namespace nespole::nes;
    Cartridge cart;
    std::string error;
    auto short_rom = make_rom({.mapper = 99, .prg_size = 0x4000, .format = RomFormat::INes,
                               .console = RomConsole::VsSystem});
    short_rom.bytes[6] |= 4;
    short_rom.bytes.insert(short_rom.bytes.begin() + 16, RomHeader::trainer_size, 0x5a);
    require(cart.load(short_rom.bytes, error) && cart.peek_cpu(0xa000).resolve(0xff) == 1 &&
            cart.peek_cpu(0xc000).mask == 0 && cart.peek_cpu(0xffff).mask == 0,
            "Unpopulated mapper 99 PRG sockets leave CPU bus lines undriven");
    require(cart.peek_cpu(0x7000).resolve(0) == 0x5a && cart.peek_cpu(0x6800).resolve(0) == 0x5a,
            "Mapper 99 trainer maps into mirrored WRAM");
    cart.write_cpu(0x7800, 0x76, 0);
    require(cart.peek_cpu(0x7000).resolve(0) == 0x76 && cart.read_chr(0x0400) == 1,
            "Mapper 99 trainer bytes are writable and the populated CHR bank is visible");
    cart.write_cpu(0x4016, 4, 1);
    require(cart.read_chr(0x0400) == 0, "An absent mapper 99 CHR bank does not mirror bank zero");

    const auto padded = make_rom({.mapper = 99, .prg_size = 0xc000, .format = RomFormat::INes,
                                  .console = RomConsole::VsSystem});
    require(cart.load(padded.bytes, error), error);
    cart.write_cpu(0x4016, 4, 0);
    require(cart.peek_cpu(0x8000).resolve(0xff) == 4 && cart.peek_cpu(0xe000).resolve(0xff) == 3,
            "A padded legacy Gumshoe dump uses bank four, not its padding");
    const auto no_chr = make_rom({.mapper = 99, .chr_size = 0});
    require(!cart.load(no_chr.bytes, error) && error == "Truncated or unsupported NES ROM layout",
            "Mapper 99 rejects a ROM with no CHR chip");
    const auto submapper = make_rom({.mapper = 99, .submapper = 1});
    require(!cart.load(submapper.bytes, error) && error == "Unsupported NES mapper 99 submapper 1",
            "Only mapper 99 submapper zero is registered");
}

void ss88006() {
    using namespace nespole::nes;
    const auto image = make_rom({.mapper = 18, .prg_size = 0x80000, .chr_size = 0x40000,
                                 .flags = 1, .prg_ram = 7});
    Cartridge cart;
    std::string error;
    require(cart.load(image.bytes, error), error);
    const auto write = [&](std::uint16_t a, std::uint8_t value) { cart.write_cpu(a, value, 0); };
    const auto tick = [&](unsigned cycles) { while (cycles--) cart.clock_m2(0); };
    write(0x8ff0, 0xf3);
    write(0x8ff1, 0xfe);
    write(0x8002, 5);
    write(0x8003, 1);
    write(0x9000, 1);
    write(0x9001, 0);
    write(0xdffe, 0x0e);
    write(0xdfff, 0x0a);
    require(cart.peek_cpu(0x8000).value == 0x23 && cart.peek_cpu(0xa000).value == 0x15 &&
            cart.peek_cpu(0xc000).value == 1 && cart.peek_cpu(0xe000).value == 63 &&
            cart.read_chr(0x1c00) == 0xae, "SS88006 splits and mirrors bank registers");
    require(!cart.peek_cpu(0x6000).mask, "SS88006 starts with work RAM disabled");
    write(0x9002, 3);
    write(0x6000, 0x7d);
    write(0x9002, 1);
    write(0x6000, 0);
    require(cart.peek_cpu(0x6000).value == 0x7d, "SS88006 read-only state protects work RAM");
    write(0x9002, 2);
    require(!cart.peek_cpu(0x6000).mask, "SS88006 write enable alone does not map work RAM");
    constexpr unsigned nametables[][4]{{0, 0, 1024, 1024}, {0, 1024, 0, 1024},
                                       {0, 0, 0, 0}, {1024, 1024, 1024, 1024}};
    for (unsigned mode = 0; mode < 4; ++mode) {
        write(0xfffe, mode);
        for (unsigned i = 0; i < 4; ++i)
            require(cart.nametable(0x2000 + i * 0x400) == nametables[mode][i], "SS88006 CIRAM layout");
    }
    const auto reload = [&](unsigned count) {
        for (unsigned i = 0; i < 4; ++i) write(0xeffc + i, count >> (4 * i));
        write(0xfffc, 0);
    };
    for (const auto& [control, clocks] : {std::pair{1, 0x1233}, std::pair{3, 0x233},
                                          std::pair{7, 0x33}, std::pair{15, 3}}) {
        reload(0x1232);
        write(0xfffd, control);
        tick(clocks - 1);
        require(!cart.irq(), "SS88006 does not assert IRQ until the selected width borrows");
        tick(1);
        require(cart.irq(), "SS88006 asserts IRQ on underflow for each counter width");
        tick(1);
        require(cart.irq(), "SS88006 holds the asserted IRQ");
        write(0xf000, 0);
        require(!cart.irq(), "SS88006 reload acknowledges IRQ");
        tick(clocks);
        require(cart.irq(), "SS88006 reload leaves counting enabled");
        write(0xf001, 0);
        tick(0x1234);
        require(!cart.irq(), "SS88006 control acknowledges IRQ and disables counting");
    }
    reload(0x0010);
    write(0xf001, 9);
    tick(1);
    write(0xf001, 1);
    tick(31);
    require(!cart.irq(), "SS88006 narrow underflow preserves upper counter bits");
    tick(1);
    require(cart.irq(), "SS88006 uses the preserved count when widening the counter");
}

void jaleco_edge_latches(unsigned mapper) {
    using namespace nespole::nes;
    const bool jf19 = mapper == 92;
    auto image = make_rom({.mapper = mapper, .prg_size = jf19 ? 0x40000u : 0x20000u,
                           .chr_size = 0x20000, .flags = 1});
    for (std::size_t bank = 0; bank < image.prg_size; bank += 0x4000) {
        image.prg()[bank + 0x10] = 0xff;
        image.prg()[bank + 0x11] = 0x3f;
        image.prg()[bank + 0x12] = 0xbf;
    }
    Cartridge cart;
    std::string error;
    require(cart.load(image.bytes, error), error);
    const unsigned switched = jf19 ? 0xc000 : 0x8000;
    const unsigned fixed = jf19 ? 0x8000 : 0xc000;
    require(cart.peek_cpu(fixed).value == (jf19 ? 0 : 14) && cart.nametable(0x2800) == 0,
            "JF-17 fixes the high bank; JF-19 fixes the low bank; both use the solder-pad mirroring");
    cart.write_cpu(0x8011, 0xcf, 0);
    require(cart.peek_cpu(switched).value == 0 && cart.read_chr(0) == 0,
            "JF-17/19 bus conflict can suppress both latch clocks");
    cart.write_cpu(0x8010, 0xc9, 0);
    require(cart.peek_cpu(switched).value == (jf19 ? 18 : 2) && cart.read_chr(0) == 72,
            "JF-17/19 can clock both bank latches on the same write");
    cart.write_cpu(0x8010, 0xc2, 0);
    require(cart.peek_cpu(switched).value == (jf19 ? 18 : 2) && cart.read_chr(0) == 72,
            "JF-17/19 held-high bits do not clock either bank latch");
    cart.reset();
    cart.write_cpu(0x8012, 0xc3, 0);
    require(cart.peek_cpu(switched).value == (jf19 ? 18 : 2) && cart.read_chr(0) == 72,
            "JF-17/19 warm reset preserves the latch and a conflict lowers only the CHR clock bit");
    cart.write_cpu(0x8010, 0xc4, 0);
    require(cart.peek_cpu(switched).value == (jf19 ? 18 : 2) && cart.read_chr(0) == 32,
            "JF-17/19 banks clock independently");
    cart.write_cpu(0x8010, 0, 0);
    cart.write_cpu(0x8010, 0x82, 0);
    require(cart.peek_cpu(switched).value == 4 && cart.read_chr(0) == 32,
            "JF-17/19 can clock only PRG after its control bit returns low");
}

void jaleco_discrete(unsigned mapper) {
    using namespace nespole::nes;
    const auto image = make_rom({.mapper = mapper, .prg_size = mapper == 87 ? 0x8000u : 0x20000u,
                                 .chr_size = mapper == 87 ? 0x8000u : 0x20000u,
                                 .format = RomFormat::INes});
    Cartridge cart;
    std::string error;
    require(cart.load(image.bytes, error), error);
    cart.write_cpu(0x8000, 0xff, 0);
    require(cart.read_chr(0) == 0 && cart.peek_cpu(0x8000).value == 0, "JF registers are not at $8000");
    cart.write_cpu(0x6fee, 0x62, 0);
    const unsigned prg = mapper == 87 ? 0 : 8;
    const unsigned chr = mapper == 87 ? 8 : mapper == 86 ? 48 : 16;
    require(cart.peek_cpu(0x8000).value == prg && cart.read_chr(0) == chr && !cart.peek_cpu(0x6000).mask,
            "JF-13, J87 and JF-11/14 use their individual bank bit layouts without register readback");
    cart.write_cpu(0xeffe, 0x31, 0);
    require(cart.peek_cpu(0x8000).value == (mapper == 86 ? 12 : prg) &&
            cart.read_chr(0) == (mapper == 86 ? 8 : chr), "Only JF-13 has the high register alias");
    cart.write_cpu(0x7fff, 0x2d, 0);
    require(cart.peek_cpu(0x8000).value == (mapper == 140 ? 8 : mapper == 86 ? 12 : 0) &&
            cart.read_chr(0) == (mapper == 140 ? 104 : mapper == 86 ? 8 : 16),
            "JF-13 separates its audio window; J87 and JF-11/14 mirror their bankswitch port");
}

void jaleco_adpcm(unsigned mapper) {
    using namespace nespole::nes;
    auto image = make_rom({.mapper = mapper, .prg_size = 0x20000});
    std::ranges::fill(image.prg(), 0xff);
    const auto control = std::uint16_t(mapper == 18 ? 0xf003 : mapper == 86 ? 0x7000 : 0x8001);
    const auto reset = std::uint8_t(mapper == 18 ? 1 : 0);
    const auto ready = std::uint8_t(mapper == 18 ? 0 : 0x30);
    const auto start = std::uint8_t(mapper == 18 ? 6 : mapper == 86 ? 0x21 : 0x20);
    const Bytes speech{1, 0x5a, 0xa5, 0x69, 0x55, 0xff, 0xff, 0, 5, 0,
                       0, 0, 0x5f, 0x77, 0x77, 0x77, 0x77};
    Cartridge silent, cart;
    std::string error;
    require(silent.load(image.bytes, error), error);
    image.bytes[14] = 1;
    image.bytes.insert(image.bytes.end(), speech.begin(), speech.end());
    require(cart.load(image.bytes, error), error);
    const auto tick = [&](unsigned cycles) {
        while (cycles--) {
            cart.clock_m2(0);
            silent.clock_m2(0);
        }
    };
    const auto write = [&](std::uint8_t value) {
        cart.write_cpu(control, value, 0);
        silent.write_cpu(control, value, 0);
    };
    write(reset);
    tick(34);
    write(ready);
    tick(23);
    write(start);
    write(ready);
    tick(4100);
    require(cart.audio() > 0 && silent.audio() == 0, "Jaleco sample select plays the supplied ADPCM track only");
    write(reset);
    tick(33);
    require(cart.audio() > 0, "Jaleco speech does not reset early");
    tick(1);
    require(cart.audio() == 0, "Jaleco speech resets after the minimum pulse");
    write(ready);
    tick(23);
    write(start);
    write(ready);
    tick(8000);
    require(cart.audio() == 0, "Truncated ADPCM streams stop safely instead of reading past ROM");
}

void jaleco_sample_state() {
    using namespace nespole::nes;
    auto image = make_rom({.mapper = 86, .submapper = 1});
    Program program;
    program.store(0x5000, 0x80);
    program.store(0x7000, 0x01);
    const auto loop = 0xe100 + program.size();
    program.insert(program.end(), {0x4c, std::uint8_t(loop), std::uint8_t(loop >> 8)});
    boot(image, program);
    image.bytes[14] = 1;
    image.bytes.resize(image.bytes.size() + 0x8000);
    std::fill_n(image.bytes.end() - 0x7800, 0x800, 0xff);
    Runner run(image.bytes);
    run.cycles(800);
    const auto checkpoint = run.save();
    const auto audio = run.cycles(1800);
    const auto end = run.save();
    run.restore(checkpoint);
    require(run.cycles(1800) == audio && run.save() == end, "JF-13 CVSD sample state restores deterministically");
    run.restore(checkpoint);
    run.nes.set_audio_mute(Apu::expansion_mute);
    const auto muted = run.cycles(1800);
    require(audio.samples > 0 && muted.samples == audio.samples && muted.audio_hash != audio.audio_hash,
            "JF-13 CVSD speech is mixed into APU output and obeys the expansion-audio mute");
    require(!find_mapper({86, 2}) && !find_mapper({18, 1}) && !find_mapper({92, 1}),
            "Unknown Jaleco submappers are not registered");
}

int blargg(std::span<const std::uint8_t> image, unsigned frames) {
    Runner run(image);
    unsigned reset_frames = 0;
    bool reset_sent = false;
    for (unsigned frame = 0; frame < frames; ++frame) {
        run.nes.run_frame();
        if (run.cpu(0x6001) != 0xde || run.cpu(0x6002) != 0xb0 || run.cpu(0x6003) != 0x61) continue;
        const auto status = run.cpu(0x6000);
        if (status == 0x80) { reset_frames = 0; reset_sent = false; continue; }
        if (status == 0x81) {
            // The protocol requires at least 100 ms of emulated time before reset.
            if (!reset_sent && ++reset_frames == 8) {
                run.nes.reset();
                reset_sent = true;
            }
            continue;
        }
        if (status > 0x7f) {
            std::cerr << "Invalid blargg status " << unsigned(status) << '\n';
            return 1;
        }
        std::string message;
        for (unsigned address = 0x6004; address < 0x8000; ++address) {
            const auto c = run.cpu(address);
            if (!c) {
                std::cout << "blargg status " << unsigned(status) << ": " << message << '\n';
                return status == 0 ? 0 : 1;
            }
            message += char(c);
        }
        std::cerr << "Unterminated blargg result text\n";
        return 1;
    }
    std::cerr << "No terminal blargg result after " << frames << " frames\n";
    return 1;
}

nespole::nes::Cartridge irem_cart(const RomImage& image) {
    nespole::nes::Cartridge cart;
    std::string error;
    const bool loaded = cart.load(image.bytes, error);
    require(loaded, error);
    return cart;
}

void g101() {
    for (unsigned submapper : {0, 1}) {
        auto cart = irem_cart(make_rom({.mapper = 32, .submapper = submapper,
                                       .prg_size = 0x40000, .chr_size = 0x40000}));
        cart.write_cpu(0x8fff, 0xe5, 0);
        cart.write_cpu(0xafff, 0xe7, 1);
        const auto prg = [&](unsigned address) { return cart.peek_cpu(address).value; };
        require(prg(0x8000) == 5 && prg(0xa000) == 7 && prg(0xc000) == 30 && prg(0xe000) == 31,
                "G-101 maps two five-bit PRG registers and two fixed banks");
        for (unsigned slot = 0; slot < 8; ++slot) {
            cart.write_cpu(0xbff8 + slot, 0xf0 + slot, 2 + slot);
            require(cart.read_chr(slot * 0x400 + 0x3ff) == 0xf0 + slot, "G-101 has eight independent CHR banks");
        }
        cart.write_cpu(0x9fff, 0x02, 10);
        require(prg(0x8000) == (submapper ? 5 : 30) && prg(0xc000) == (submapper ? 30 : 5),
                "Only G-101 submapper 0 swaps the first and third PRG slots");
        require(cart.nametable(0x2000) == (submapper ? 0x400 : 0) && cart.nametable(0x2400) == 0x400,
                "G-101 submapper 1 is hardwired to the upper CIRAM page, submapper 0 selects vertical");
        cart.write_cpu(0x9000, 0x01, 11);
        require(cart.nametable(0x2400) == (submapper ? 0x400 : 0) && cart.nametable(0x2800) == 0x400,
                "G-101 submapper 1 ignores writes to mirroring; submapper 0 selects horizontal");
    }
}

void h3001() {
    auto image = make_rom({.mapper = 65, .prg_size = 0x80000, .chr_size = 0x40000});
    auto cart = irem_cart(image);
    const auto prg = [&](unsigned address) { return cart.peek_cpu(address).value; };
    require(prg(0x8000) == 0 && prg(0xa000) == 1 && prg(0xc000) == 0x3e && prg(0xe000) == 0x3f,
            "H3001 powers up with PRG banks 0, 1, $3E, $3F");
    cart.write_cpu(0x8fff, 0xe5, 0);
    cart.write_cpu(0xafff, 0xc7, 0);
    cart.write_cpu(0xc000, 0x08, 0);
    require(prg(0x8000) == 0x25 && prg(0xa000) == 7 && prg(0xc000) == 0x3e,
            "H3001 PRG registers are mirrored and $C000 writes are not decoded");
    cart.write_cpu(0x9ff8, 0x80, 0);
    require(prg(0x8000) == 0x3e && prg(0xc000) == 0x25 && prg(0xe000) == 0x3f,
            "H3001 bit 7 of $9000 swaps the outer switchable and penultimate banks");
    for (unsigned slot = 0; slot < 8; ++slot) {
        cart.write_cpu(0xbff8 + slot, 0xf0 + slot, 0);
        require(cart.read_chr(slot * 0x400 + 0x3ff) == 0xf0 + slot, "H3001 has eight independent CHR banks");
    }
    constexpr unsigned pages[4][4]{{0, 1, 0, 1}, {0, 0, 0, 0}, {0, 0, 1, 1}, {0, 0, 0, 0}};
    for (unsigned mode = 0; mode < 4; ++mode) {
        cart.write_cpu(0x9ff9, mode << 6, 0);
        for (unsigned page = 0; page < 4; ++page)
            require(cart.nametable(0x2000 + page * 0x400) == pages[mode][page] * 0x400,
                    "H3001 $9001 selects vertical, lower, horizontal, lower");
    }

    Program program;
    program.store(0x9ffd, 1);
    program.store(0x9006, 2);
    program.store(0x9004, 0);
    program.store(0x9006, 1);
    program.store(0x9ffb, 0x80);
    for (unsigned i = 0; i < 140; ++i) program.push_back(0xea);
    program.store(0x9004, 0);
    for (unsigned i = 0; i < 140; ++i) program.push_back(0xea);
    program.store(0x9003, 0x80);
    program.push_back(0x02);
    boot(image, program);
    Runner run(image.bytes);
    const auto init = run.cycles(30);
    require(init.writes.size() == 5 && init.irq_edges.empty(), "Only the H3001 enable and reload writes start the timer");
    const auto checkpoint = run.save();
    const auto trace = run.cycles(650);
    require(trace.writes.size() == 2, "Program reloads once and acknowledges once");
    const auto enable = init.writes.back().cycle;
    const auto reload = trace.writes.front().cycle;
    const auto ack = trace.writes.back().cycle;
    require(trace.irq_edges == std::vector<IrqEdge>{{enable + 257, true}, {reload, false},
                                                   {reload + 256, true}, {ack, false}} && !trace.final_irq,
            "H3001 counts down on M2, uses the loaded value, and acknowledges without wrapping at zero");
    run.restore(checkpoint);
    require(run.cycles(650) == trace, "H3001 save state restores the live counter and pending reload value");

    cart.write_cpu(0x9006, 2, 0);
    cart.write_cpu(0x9004, 0, 1);
    cart.write_cpu(0x9003, 0x80, 2);
    cart.clock_m2(2);
    cart.write_cpu(0x9003, 0, 3);
    cart.clock_m2(3);
    require(!cart.irq(), "Disabling H3001 prevents decrementing the current count");
    cart.write_cpu(0x9003, 0x80, 4);
    cart.clock_m2(4);
    require(cart.irq(), "Reenabling H3001 resumes, rather than reloads, the current count");
}

void lrog017() {
    Program program;
    program.wait_for(ppu_ready);
    program.ppu_address(0x2012);
    program.load(0x2007);
    program.ppu_address(0x30a5);
    program.load(0x2007);
    program.insert(program.end(), {0x85, 0x00});
    program.load(0x2007);
    program.insert(program.end(), {0x85, 0x01, 0x02});
    for (auto format : {RomFormat::INes, RomFormat::Nes2}) {
        auto image = make_rom({.mapper = 77, .prg_size = 0x80000, .chr_size = 0x8000, .format = format,
                               .chr_ram = format == RomFormat::Nes2 ? 7u : 0u});
        image.prg()[0x123] = 0xf7;
        boot(image, program, true);
        auto cart = irem_cart(image);
        cart.write_cpu(0x8123, 0xda, 0);
        require(cart.peek_cpu(0x8000).value == 8 && cart.peek_cpu(0xe000).value == 11,
                "LROG017 selects a 32 KiB PRG bank after resolving bus conflicts");
        require(cart.read_chr(0) == 26 && cart.read_chr(0x7ff) == 27, "LROG017 selects a 2 KiB CHR ROM bank");
        cart.write_chr(0x7ff, 0x9a);
        require(cart.read_chr(0x7ff) == 27, "LROG017 CHR ROM cannot be written");

        Runner run(image.bytes);
        for (unsigned address : {0x800, 0x1000, 0x1800, 0x1fff, 0x2000, 0x2400, 0x2800, 0x2c00})
            require(run.nes.debug_write(MemorySpace::Ppu, address, address / 0x400),
                    "The 6 KiB pattern RAM and four nametable pages are all writable");
        const auto checkpoint = run.save();
        require(run.nes.debug_write(MemorySpace::Ppu, 0x1fff, 0x9a) &&
                run.nes.debug_write(MemorySpace::Ppu, 0x2000, 0x9b), "Change both RAM windows after saving");
        run.restore(checkpoint);
        for (unsigned address : {0x800, 0x1000, 0x1800, 0x1fff, 0x2000, 0x2400, 0x2800, 0x2c00})
            require(run.ppu(address) == address / 0x400, "LROG017 RAM locations are distinct and saved");
        std::array<std::uint8_t, 2048> ciram{};
        require(cart.write_nametable(0x2800, 0x34, ciram) && ciram[0] == 0x34 &&
                cart.write_nametable(0x2000, 0x45, ciram) && ciram[0] == 0x34,
                "Only the upper two LROG017 nametable pages are in CIRAM");
        require(!cart.write_nametable(0x3000, 0xff, ciram) && cart.read_nametable(0x3000, ciram, 0x79) == 0x79 &&
                cart.read_nametable(0x2000, ciram) == 0x45, "LROG017 leaves $3000-$3FFF undriven, not mirrored");
        using namespace nespole::nes;
        require(cart.read_ppu({0x3000, PpuBusPhase::Read, PpuFetch::CpuData, 0, 0, 0}, ciram, 0x79) == 0x79,
                "LROG017 undriven nametable reads retain the PPU bus value");

        require(run.nes.debug_write(MemorySpace::Ppu, 0x2012, 0x5c), "Seed PPUDATA with a driven nametable byte");
        warm_ppu(run);
        run.cycles(100);
        require(run.cpu(0x00) == 0x5c, "The first undriven PPUDATA read still returns the previous buffered byte");
        require(run.cpu(0x01) == 0xa5, "Undriven PPUDATA reads buffer the low byte of the current PPU address");
    }
}

void mapper78() {
    for (const auto spec : {RomSpec{.mapper = 78, .format = RomFormat::INes},
                            RomSpec{.mapper = 78, .format = RomFormat::INes, .flags = 8},
                            RomSpec{.mapper = 78, .submapper = 1, .flags = 8},
                            RomSpec{.mapper = 78, .submapper = 3}}) {
        auto layout = spec;
        layout.prg_size = layout.chr_size = 0x20000;
        auto image = make_rom(layout);
        image.prg()[0x1c123] = 0xbd;
        auto cart = irem_cart(image);
        const bool holy_diver = spec.submapper == 3 || (spec.format == RomFormat::INes && (spec.flags & 8));
        cart.write_cpu(0xc123, 0xf7, 0);
        require(cart.peek_cpu(0x8000).value == 10 && cart.peek_cpu(0xc000).value == 14 && cart.read_chr(0) == 88,
                "Mapper 78 switches only lower PRG and banks all CHR, with bus conflicts");
        require(cart.nametable(0x2000) == 0 && cart.nametable(0x2400) == 0 &&
                cart.nametable(0x2800) == (holy_diver ? 0x400 : 0), "Mapper 78 bit clear selects H or lower");
        cart.write_cpu(0xc123, 0xff, 1);
        require(cart.nametable(0x2400) == 0x400 && cart.nametable(0x2c00) == 0x400 &&
                cart.nametable(0x2000) == (holy_diver ? 0 : 0x400) &&
                cart.nametable(0x2800) == (holy_diver ? 0 : 0x400), "Mapper 78 bit set selects V or upper");
    }
    require(!nespole::nes::find_mapper({78, 2}), "Deprecated mapper 78 submapper 2 stays unsupported");
}

void tam_s1() {
    auto cart = irem_cart(make_rom({.mapper = 97, .prg_size = 0x80000}));
    cart.write_cpu(0xbfff, 0xf3, 0);
    require(cart.peek_cpu(0x8000).value == 62 && cart.peek_cpu(0xa000).value == 63 &&
            cart.peek_cpu(0xc000).value == 38 && cart.nametable(0x2400) == 0x400,
            "TAM-S1 switches the upper half with five PRG bits and selects vertical without bus conflicts");
    cart.write_cpu(0xc000, 0, 1);
    require(cart.peek_cpu(0xc000).value == 38 && cart.nametable(0x2400) == 0x400,
            "TAM-S1 ignores writes in the upper half of ROM");
    cart.write_cpu(0x8000, 0x04, 2);
    require(cart.peek_cpu(0xc000).value == 8 && cart.nametable(0x2400) == 0 && cart.nametable(0x2800) == 0x400 &&
            cart.read_chr(0x1fff) == 7, "TAM-S1 selects horizontal mirroring and leaves CHR fixed");
}

struct FdsPortProbe {
    explicit FdsPortProbe(RomSpec spec) : image(make_rom(spec)) { load(); }

    void load() {
        std::string error;
        const auto loaded = cart.load(image.bytes, error);
        require(loaded, error);
    }
    std::uint8_t read(std::uint16_t address) const {
        const auto bus = cart.peek_cpu(address);
        require(bus.mask == 0xff, "FDS port drives the full CPU bus");
        return bus.value;
    }
    void write(std::uint16_t address, std::uint8_t value) { cart.write_cpu(address, value, cycle); }
    void clock(unsigned count) {
        while (count--) cart.clock_m2(++cycle);
    }
    void round_trip() {
        using nespole::nes::StateArchive;
        Bytes bytes;
        StateArchive save{&bytes};
        save.cartridge(cart, StateArchive::Layout::VsSystem);
        load();
        StateArchive restore{nullptr, bytes};
        restore.cartridge(cart, StateArchive::Layout::VsSystem);
        require(save.valid && restore.valid && restore.input.empty(), "FDS port state round-trips");
    }

    RomImage image;
    nespole::nes::Cartridge cart;
    std::uint64_t cycle{};
};

void doki_doki_panic() {
    FdsPortProbe p({.mapper = 103, .prg_size = 0x20000, .chr_size = 0});
    require(p.read(0x8000) == 12 && p.read(0xb7ff) == 13 && p.read(0xd800) == 14 && p.read(0xffff) == 15,
            "Doki Doki Panic fixes PRG outside the two overlay windows");
    p.write(0x7fff, 0x35);
    p.write(0xb800, 0x61);
    p.write(0xd7ff, 0x74);
    require(p.read(0x7fff) == 0x35 && p.read(0xb800) == 0x61 && p.read(0xd7ff) == 0x74,
            "Doki Doki Panic maps two independent 8 KiB RAM windows");
    p.write(0x8fff, 0xa5);
    p.write(0xffff, 0x10);
    p.write(0xeabc, 8);
    p.write(0x6000, 0x42);
    p.write(0xc000, 0x83);
    p.round_trip();
    p.cart.reset();
    require(p.read(0x6000) == 5 && p.read(0xb800) == 13 && p.read(0xc000) == 14 &&
            p.cart.nametable(0x2400) == 0, "Doki Doki Panic preserves ROM mode, banking and mirroring on reset");
    p.write(0xf000, 0);
    require(p.read(0x6000) == 0x42 && p.read(0xc000) == 0x83 &&
            p.read(0xb800) == 0x61 && p.read(0xd7ff) == 0x74,
            "Doki Doki Panic RAM stays writable while hidden by ROM");
}

void doki_doki_panic_trainer() {
    using nespole::nes::RomHeader;
    for (unsigned flags : {0u, 2u}) {
        FdsPortProbe p({.mapper = 103, .prg_size = 0x20000, .chr_size = 0, .flags = flags});
        p.image.bytes[6] |= 4;
        p.image.bytes.insert(p.image.bytes.begin() + RomHeader::header_size, RomHeader::trainer_size, 0x9a);
        p.image.bytes[RomHeader::header_size + RomHeader::trainer_size - 1] = 0xb7;
        p.load();
        require(p.read(0x7000) == 0x9a && p.read(0x71ff) == 0xb7,
                "Doki Doki Panic trainer loads into the $7000-$71FF RAM window");
        require(p.read(0xc800) == 0 && p.read(0xc9ff) == 0,
                "Doki Doki Panic trainer does not seed the upper RAM window");
        p.write(0x7000, 0x4f);
        require(p.read(0x7000) == 0x4f, "Doki Doki Panic trainer is backed by writable RAM");
    }
}

void mapper108() {
    for (unsigned variant = 0; variant < 5; ++variant) {
        const bool chr_rom = variant == 0 || variant == 2 || variant == 4;
        FdsPortProbe p({.mapper = 108, .submapper = variant, .prg_size = 0x20000,
                        .chr_size = chr_rom ? 0x8000u : 0u,
                        .format = variant ? RomFormat::Nes2 : RomFormat::INes, .flags = 1});
        const auto expect = [&](unsigned prg, unsigned chr) {
            require(p.read(0x6000) == prg && p.read(0x8000) == 12 && p.read(0xffff) == 15 &&
                    p.cart.peek_cpu(0x5fff).mask == 0 && p.cart.nametable(0x2400) == 0x400 &&
                    p.cart.read_chr(0x0000) == (chr_rom ? chr * 8 : 0x37),
                    "Mapper 108 variant maps its own low PRG and CHR banks");
        };
        if (!chr_rom) p.cart.write_chr(0, 0x37);
        expect(variant == 0 || variant == 4 ? 15 : 0, 0);
        if (!variant) {
            p.write(0x8000, 2);
            expect(2, 2);
            p.write(0x9000, 3);
            expect(2, 1);
            p.write(0xf000, 3);
            expect(3, 3);
        } else {
            p.write(0x8000, 1);
            expect(variant == 3 ? 1 : variant == 4 ? 15 : 0, variant == 4 ? 1 : 0);
            p.write(0xe000, 2);
            expect(variant == 1 ? 0 : variant == 4 ? 15 : 2, variant == 2 || variant == 4 ? 2 : 0);
            p.write(0xf000, 3);
            p.round_trip();
            expect(variant == 4 ? 15 : 3, variant == 2 || variant == 4 ? 3 : 0);
        }
    }
}

void lh15() {
    FdsPortProbe p({.mapper = 120, .prg_size = 0x18000, .chr_size = 0});
    require(p.read(0x6000) == 0 && p.read(0x8000) == 8 && p.read(0xffff) == 11 &&
            p.cart.nametable(0x2400) == 0x400, "LH15 maps fixed PRG block 2 and hard-wired vertical mirroring");
    p.write(0x41ff, 0xff);
    require(p.read(0x7fff) == 7, "LH15 selects the low PRG window at $41FF");
    p.write(0x5f12, 0x94);
    p.write(0x5e12, 1);
    p.write(0x8000, 2);
    p.round_trip();
    require(p.read(0x6000) == 4 && p.cart.peek_cpu(0x5fff).mask == 0,
            "LH15 decodes $E100 aliases, ignores other writes and leaves expansion reads open");
}

void whirlwind_09034a() {
    for (const std::size_t prg_size : {0x8000, 0xc000}) {
        FdsPortProbe p({.mapper = 304, .prg_size = prg_size, .chr_size = prg_size == 0x8000 ? 0x2000u : 0u});
        const auto first_bank = prg_size == 0x8000 ? 0 : 4;
        require(p.read(0x6000) == first_bank && p.read(0x8000) == 0 && p.read(0xffff) == 3,
                "09-034A uses fixed PRG at $8000 and wraps the low window on 32 KiB carts");
        for (unsigned address = 0x4042; address <= 0x4055; ++address)
            require(p.read(address) == 0xff && p.cart.read_cpu(address, 0).resolve(0) == 0xff,
                    "09-034A drives $FF on the documented expansion reads");
        require(p.cart.peek_cpu(0x4041).mask == 0 && p.cart.peek_cpu(0x4056).mask == 0,
                "09-034A does not drive adjacent expansion reads");
        p.write(0x4027, 0xff);
        p.write(0x4026, 0);
        p.write(0x4068, 1);
        p.clock(6000);
        p.round_trip();
        require(p.read(0x7fff) == first_bank + 1 && !p.cart.irq(),
                "09-034A switches the low bank without synthesizing the unfounded IRQ");
    }
}

void lh51() {
    FdsPortProbe p({.mapper = 309, .prg_size = 0x20000, .chr_size = 0, .flags = 1});
    p.write(0x6000, 0x59);
    p.write(0x9fff, 0xb3);
    p.write(0xbfff, 0x0f);
    p.write(0xffff, 8);
    p.cart.write_chr(0x1fff, 0x71);
    p.round_trip();
    require(p.read(0x6000) == 0x59 && p.read(0x9fff) == 3 && p.read(0xa000) == 13 &&
            p.read(0xc000) == 14 && p.read(0xffff) == 15 && p.cart.nametable(0x2400) == 0 &&
            p.cart.read_chr(0x1fff) == 0x71, "LH51 maps PRG RAM, split PRG ROM, mirroring and fixed CHR RAM");
}

void lh42() {
    FdsPortProbe p({.mapper = 418, .prg_size = 0x20000, .chr_size = 0});
    require(p.read(0x8000) == 0 && p.read(0xa000) == 1 && p.cart.peek_cpu(0x6000).mask == 0,
            "LH42 powers on with its initial Namco PRG banks and no low ROM window");
    require(p.cart.nametable(0x2400) == 0 && p.cart.nametable(0x2800) == 0x400,
            "LH42 powers on with horizontal mirroring before any bank writes");
    p.write(0x9ffe, 6);
    p.write(0x9fff, 0x27);
    p.write(0x8000, 7);
    p.write(0x8001, 5);
    p.write(0x8000, 5);
    p.write(0x8001, 3);
    p.write(0xa001, 0);
    p.cart.write_chr(0x1fff, 0x29);
    p.round_trip();
    require(p.read(0x8000) == 7 && p.read(0xa000) == 5 && p.read(0xc000) == 14 && p.read(0xffff) == 15 &&
            p.cart.read_chr(0x1fff) == 0x29 && p.cart.nametable(0x2400) == 0 && !p.cart.irq(),
            "LH42 uses Namco PRG banking and register 5 mirroring but unbanked CHR and no IRQ");
    p.write(0x8001, 2);
    require(p.cart.nametable(0x2400) == 0x400, "LH42 switches mirroring with register 5 bit 0");
}

void ctc15() {
    FdsPortProbe p({.mapper = 548, .prg_size = 0x20000, .chr_size = 0, .flags = 1});
    require(p.read(0x8000) == 14 && p.read(0xc000) == 6 && p.cart.nametable(0x2400) == 0,
            "CTC-15 powers on in bank 7 with fixed bank 3 and hard-wired horizontal mirroring");
    p.write(0x57ff, 0xff);
    require(p.read(0x8000) == 4, "CTC-15 applies the power-on latch XOR 5");
    p.write(0x6000, 0x74);
    p.write(0x4fe8, 0xff);
    p.write(0x5800, 0);
    require(p.read(0x8000) == 4, "CTC-15 does not change banks until the latch is applied");
    p.write(0x5234, 0);
    require(p.read(0x8000) == 6 && p.read(0x6000) == 0x74, "CTC-15 decodes the address latch and has PRG RAM");
    p.clock(23679);
    p.round_trip();
    require(!p.cart.irq() && p.read(0x8000) == 6, "CTC-15 restores PRG decoding and a pending IRQ count");
    p.clock(1);
    require(p.cart.irq(), "CTC-15 asserts IRQ after 23680 M2 cycles");
    p.clock(639);
    require(p.cart.irq(), "CTC-15 holds IRQ for 640 M2 cycles");
    p.clock(1);
    require(!p.cart.irq(), "CTC-15 self-acknowledges after 24320 M2 cycles");
    p.clock(640);
    require(p.cart.irq(), "CTC-15 keeps counting and asserts again at the next divided M2 match");
    p.write(0x4804, 0);
    require(!p.cart.irq(), "CTC-15 acknowledges immediately on disable");
    p.clock(30000);
    p.write(0x4800, 1);
    p.clock(23679);
    require(!p.cart.irq(), "CTC-15 restarts the divider from zero after disable");
    p.clock(1);
    require(p.cart.irq(), "CTC-15 enables from the address, not the written value");
}

struct KaiserProbe {
    KaiserProbe(unsigned mapper, std::size_t prg_size = 0x20000, std::size_t marker_size = 0x2000,
                std::size_t chr_size = 0, unsigned flags = 0)
        : image(make_rom({.mapper = mapper, .prg_size = prg_size, .chr_size = chr_size, .flags = flags})) {
        const auto prg = image.prg();
        for (std::size_t i = 0; i < prg.size(); ++i) prg[i] = i / marker_size;
        load();
    }

    void load() {
        std::string error;
        const auto loaded = cart.load(image.bytes, error);
        require(loaded, error);
    }
    std::uint8_t read(std::uint16_t address) const { return cart.peek_cpu(address).value; }
    void write(std::uint16_t address, std::uint8_t value) { cart.write_cpu(address, value, cycle); }
    void clock(unsigned count) {
        while (count--) cart.clock_m2(++cycle);
    }
    void round_trip() {
        cart.write_chr(0x1fff, 0x5d);
        round_trip_state();
        require(cart.read_chr(0x1fff) == 0x5d, "Kaiser unbanked CHR RAM round-trips");
    }
    void round_trip_state() {
        using nespole::nes::StateArchive;
        Bytes bytes;
        StateArchive save{&bytes};
        save.cartridge(cart, StateArchive::Layout::VsSystem);
        load();
        StateArchive restore{nullptr, bytes};
        restore.cartridge(cart, StateArchive::Layout::VsSystem);
        require(save.valid && restore.valid && restore.input.empty(), "Kaiser cartridge state round-trips");
    }

    RomImage image;
    nespole::nes::Cartridge cart;
    std::uint64_t cycle{};
};

void kaiser_smb3() {
    KaiserProbe p(56, 0x40000, 0x2000, 0x20000);
    require(p.read(0x8000) == 16 && p.read(0xa000) == 16 && p.read(0xc000) == 16 &&
                p.read(0xffff) == 31, "56 powers up with PRG A17 high in all four slots");
    require(p.cart.peek_cpu(0x5fff).mask == 0, "56 does not drive below its WRAM");
    p.write(0x6000, 0x68);
    p.write(0x7fff, 0x87);
    require(p.read(0x6000) == 0x68 && p.read(0x7fff) == 0x87, "56 supplies 8 KiB of work RAM");

    p.write(0xefff, 1);
    p.write(0xf3fc, 0x07);
    p.write(0xe000, 2);
    p.write(0xf001, 0x19);
    p.write(0xe000, 3);
    p.write(0xf002, 0x12);
    p.write(0xf812, 1);
    p.write(0xfffe, 0xe5);
    require(p.read(0x8000) == 7 && p.read(0xa000) == 25 && p.read(0xc000) == 21 &&
                p.cart.read_chr(0x1800) == 0x65 && p.cart.nametable(0x2400) == 0x400,
            "56 overlays PRG data with its individually decoded high bits, mirroring and CHR registers");
    p.write(0xe000, 6);
    p.write(0xf003, 0);
    p.write(0xf400, 0xff);
    require(p.read(0xc000) == 21 && p.read(0xe000) == 15 && p.read(0xffff) == 15,
            "56 can select the lower PRG half for the semi-fixed last slot without changing other banks");

    p.write(0x8fee, 0x0d);
    for (const auto address : {0x9000, 0xa000, 0xb000}) p.write(address, 0x0f);
    p.write(0xcfff, 0x05);
    p.clock(1);
    p.round_trip_state();
    require(!p.cart.irq() && p.read(0x6000) == 0x68 && p.read(0xffff) == 15 &&
                p.cart.read_chr(0x1800) == 0x65 && p.cart.nametable(0x2400) == 0x400,
            "56 restores mapping, WRAM and a timer one cycle from IRQ");
    p.clock(1);
    require(p.cart.irq(), "56 asserts the KS202 IRQ upon reaching $FFFF");
    p.round_trip_state();
    require(p.cart.irq(), "56 restores a pending IRQ");
    p.write(0xdfff, 0);
    p.clock(0x10000);
    require(!p.cart.irq(), "56 acknowledges the one-shot KS202 IRQ without restarting it");
}

void kaiser_15_in_1() {
    KaiserProbe p(175, 0x40000, 0x4000, 0x20000);
    require(p.cart.peek_cpu(0x6000).mask == 0 && p.read(0x8000) == 0 && p.read(0xc000) == 0 &&
                p.cart.read_chr(0) == 0 && p.cart.nametable(0x2400) == 0x400,
            "175 powers up in menu bank zero, with vertical mirroring and no low ROM or RAM");
    p.write(0x8abc, 4);
    p.write(0xafff, 0xf7);
    p.write(0xb000, 5);
    p.round_trip_state();
    require(p.cart.nametable(0x2400) == 0 && p.read(0xfffc) == 0 &&
                p.cart.read_cpu(0xefff).value == 0 && p.cart.read_chr(0) == 0,
            "175 changes mirroring immediately but a peek or read outside $Fxxx cannot select the title");
    require(p.cart.read_cpu(0xf3ab).value == 7 && p.read(0x8000) == 7 && p.read(0xc000) == 7 &&
                p.cart.read_chr(0) == 56, "175 commits its pending title on a real $Fxxx read and returns new PRG data");
    p.write(0xa000, 11);
    p.round_trip_state();
    require(p.read(0xfffc) == 7 && p.cart.read_cpu(0xfffc).value == 11 && p.cart.read_chr(0) == 88,
            "175 restores active and pending titles separately and commits before returning the reset vector");

    const auto prg = p.image.prg();
    prg[0x3ffc] = 0x40;
    prg[0x3ffd] = 0x80;
    prg[11 * 0x4000 + 0x3ffc] = 0x20;
    prg[11 * 0x4000 + 0x3ffd] = 0x81;
    Runner run(p.image.bytes);
    require(run.nes.debug_state().pc == 0x8040, "175 boots into its menu vector");
    nespole::nes::MapperBusTestAccess::write(run.nes, 0xa000, 11);
    require(run.cpu(0xfffc) == 0x40, "175 debugger still sees the old reset vector");
    run.nes.reset();
    require(run.nes.debug_state().pc == 0x8120, "175 CPU reset fetches both bytes from the selected game");
}

void kaiser_ks7013b() {
    KaiserProbe p(312, 0x40000, 0x4000);
    require(p.read(0x8000) == 0 && p.read(0xffff) == 7 && p.cart.nametable(0x2400) == 0x400,
            "312 starts in bank zero with fixed bank 7 and vertical mirroring");
    p.write(0x5fff, 6);
    require(p.read(0x8000) == 0, "312 does not decode writes below $6000");
    p.write(0x7fff, 0xff);
    p.write(0x6000, 0x0d);
    p.write(0xfedd, 0x81);
    p.cart.reset();
    p.round_trip();
    require(p.cart.peek_cpu(0x6000).mask == 0 && p.cart.peek_cpu(0x7fff).mask == 0 &&
                p.read(0x8000) == 5 && p.read(0xbfff) == 5 && p.read(0xc000) == 7 &&
                p.cart.nametable(0x2400) == 0, "312 has a write-only bank latch and restores mapping and CHR RAM");
}

void kaiser_ks7021a() {
    KaiserProbe p(525, 0x20000, 0x4000, 0x40000);
    require(p.cart.peek_cpu(0x7fff).mask == 0 && p.read(0x8000) == 0 && p.read(0xffff) == 7,
            "525 starts on bank zero with a fixed upper bank and open bus below PRG");
    p.write(0x8abc, 0xfb);
    p.write(0x9abc, 1);
    p.write(0xa000, 4);
    for (unsigned i = 0; i < 8; ++i) p.write(0xbff8 + i, 0xc0 + i);
    p.write(0xc006, 0x0c);
    p.write(0xd003, 0x0d);
    p.write(0xe001, 0x0e);
    p.clock(0x10000);
    p.round_trip_state();
    require(p.read(0x8000) == 5 && p.read(0xbfff) == 5 && p.read(0xc000) == 7 &&
                p.cart.nametable(0x2400) == 0 && !p.cart.irq(),
            "525 restores PRG and mirroring with no VRC2-style $Axxx bank or IRQ");
    for (unsigned i = 0; i < 8; ++i) {
        require(p.cart.read_chr(i * 0x400) == 0x40 + i,
                "525 has eight independent seven-bit CHR latches in $Bxxx only");
    }
}

void ks7032() {
    KaiserProbe p(142);
    for (unsigned i = 1; i <= 4; ++i) {
        p.write(0xe123, 0xf8 | i);
        p.write(0xf456, 0xa0 | i);
    }
    p.write(0xe000, 6);
    p.write(0xf000, 7);
    p.write(0x6000, 0xff);
    p.write(0xe000, 4);
    p.write(0x8001, 0x1c);
    for (unsigned address : {0x9123, 0xa456, 0xb789}) p.write(address, 0x2f);
    p.write(0xc123, 0x02);
    p.clock(1);
    p.cart.reset();
    p.round_trip();
    require(p.read(0x7fff) == 4 && p.read(0x8000) == 1 && p.read(0xa000) == 2 &&
            p.read(0xc000) == 3 && p.read(0xffff) == 15,
            "KS7032 has four switchable ROM windows and a fixed last bank");
    p.clock(1);
    require(!p.cart.irq(), "KS7032 restores a timer one cycle before the terminal count");
    p.clock(1);
    require(p.cart.irq(), "KS7032 asserts on reaching $FFFF");
    p.round_trip();
    require(p.cart.irq(), "KS7032 restores a pending IRQ");
    p.write(0xd456, 0);
    p.clock(4);
    require(!p.cart.irq(), "KS7032 acknowledgment clears IRQ without re-enabling the timer");
    p.write(0xc000, 0x05);
    p.clock(3);
    require(p.cart.irq(), "KS7032 also enables with control $05");
    p.write(0xc000, 0);
    p.clock(4);
    require(!p.cart.irq(), "KS7032 disables and clears IRQ with control zero");
    p.write(0xf000, 9);
    require(p.read(0x6000) == 9, "KS7032 retains the selected register");
}

void ks7057() {
    KaiserProbe p(302, 0x20000, 0x800);
    p.write(0x9fff, 1);
    for (unsigned slot = 0; slot < 8; ++slot) {
        const auto reg = 0xb000 + (slot / 2) * 0x1000 + (slot % 2) * 2 + 0xfc;
        p.write(reg + 1, 0xf2);
        p.write(reg, 0xf8 | slot);
    }
    p.write(0x6000, 0);
    p.cart.reset();
    p.round_trip();
    for (unsigned slot = 0; slot < 8; ++slot)
        require(p.read(0x6000 + ((slot + 4) % 8) * 0x800) == 0x28 + slot,
                "KS7057 combines both nibbles for each of eight switchable 2 KiB ROM windows");
    require(p.read(0xa000) == 52 && p.read(0xbfff) == 55 && p.read(0xc000) == 56 && p.read(0xffff) == 63,
            "KS7057 fixes the upper ROM windows to banks $0D and $07");
    require(p.cart.nametable(0x2400) == 0x400 && !p.cart.irq(), "KS7057 restores vertical mirroring and has no IRQ");
    p.write(0x8000, 0);
    require(p.cart.nametable(0x2400) == 0 && p.cart.nametable(0x2800) == 0x400,
            "KS7057 bit zero selects horizontal mirroring when clear");
}

void ks7017() {
    KaiserProbe p(303);
    p.write(0x4a49, 0xff);
    require(p.read(0x8000) == 0, "KS7017 bank selection is staged");
    p.write(0x51fe, 0);
    p.write(0x4a0c, 0);
    p.write(0x6000, 0x5a);
    p.write(0x7fff, 0x73);
    p.write(0x4025, 8);
    require(p.cart.nametable(0x2400) == 0 && p.cart.nametable(0x2800) == 0x400,
            "KS7017 changes mirroring immediately without a PRG commit");
    p.write(0x4020, 2);
    p.clock(3);
    require(!p.cart.irq(), "KS7017 does not start the timer on the low-byte write");
    p.write(0x4021, 1);
    p.clock(256);
    p.cart.reset();
    p.round_trip();
    require(p.read(0x8000) == 12 && p.read(0xc000) == 4 &&
            p.read(0x6000) == 0x5a && p.read(0x7fff) == 0x73,
            "KS7017 preserves the committed bank, fixed bank, and full RAM window");
    p.write(0x5100, 0);
    require(p.read(0x8000) == 6, "KS7017 restores a bank latch that has not been committed");
    p.clock(1);
    require(!p.cart.irq(), "KS7017 timer restores one cycle before zero");
    p.clock(1);
    require(p.cart.irq() && p.read(0x4030) == 1 && p.cart.irq(),
            "KS7017 reaches zero and peeking at IRQ status does not acknowledge it");
    p.round_trip();
    require(p.cart.read_cpu(0x4030).value == 1 && !p.cart.irq() && p.cart.read_cpu(0x4030).value == 0,
            "KS7017 restores the pending IRQ and a real status read acknowledges it");
    p.clock(258);
    require(!p.cart.irq(), "KS7017 timer is one-shot");
}

void ks7031() {
    KaiserProbe p(305, 0x20000, 0x800);
    for (unsigned slot = 0; slot < 4; ++slot) p.write(0xc7ff + slot * 0x800, 32 + slot);
    p.write(0x6800, 0xff);
    p.cart.reset();
    p.round_trip();
    for (unsigned slot = 0; slot < 4; ++slot)
        require(p.read(0x6000 + slot * 0x800) == 32 + slot, "KS7031 has four read-only switchable windows");
    for (unsigned slot = 0; slot < 16; ++slot)
        require(p.read(0x8000 + slot * 0x800) == 15 - slot, "KS7031 fixes the upper 2 KiB banks in reverse order");
    require(p.cart.nametable(0x2400) == 0x400 && !p.cart.irq(), "KS7031 is hardwired vertical with no IRQ");
}

void ks7016() {
    KaiserProbe p(306);
    require(p.read(0x6000) == 8, "KS7016 powers up in bank eight");
    p.write(0xd97f, 0);
    require(p.read(0x6000) == 11, "KS7016 maps switchable banks 12–15 to 11");
    p.write(0xd937, 0xff);
    require(p.read(0x6000) == 9, "KS7016 without A6 selects an 8–11 bank");
    p.write(0xff6b, 0);
    p.write(0xd900, 0xff);
    p.write(0x6000, 0xff);
    p.cart.reset();
    p.round_trip();
    require(p.read(0x7fff) == 10 && p.read(0x8000) == 12 && p.read(0xffff) == 15,
            "KS7016 decodes bank bits from mirrored addresses, not data, and has fixed upper ROM");
    require(p.cart.nametable(0x2400) == 0x400 && !p.cart.irq(), "KS7016 is hardwired vertical with no IRQ");
}

void ks7037() {
    KaiserProbe p(307, 0x20000, 0x1000);
    const auto bank = [&](unsigned reg, unsigned value) { p.write(0x9ffe, reg); p.write(0x9fff, value); };
    bank(6, 3);
    bank(7, 9);
    bank(3, 1);
    bank(5, 1);
    p.write(0x6000, 0x45);
    p.write(0x6fff, 0x77);
    p.write(0xb000, 0x54);
    p.write(0x7000, 0xff);
    p.write(0xa000, 0xff);
    p.write(0x8000, 7);
    p.write(0xc001, 0xff);
    p.cart.reset();
    p.round_trip();
    require(p.read(0x6000) == 0x45 && p.read(0x6fff) == 0x77 && p.read(0xb000) == 0x54 &&
            p.read(0x7000) == 15 && p.read(0xa000) == 28,
            "KS7037 has independent split RAM and read-only 4 KiB windows");
    require(p.read(0x8000) == 6 && p.read(0x9fff) == 7 && p.read(0xc000) == 18 && p.read(0xffff) == 31,
            "KS7037 switches $8000 and $C000, fixes $E000, and ignores writes outside $8000–$9FFF");
    require(p.cart.nametable(0x2000) == 0 && p.cart.nametable(0x2400) == 0 &&
            p.cart.nametable(0x2800) == 0x400 && p.cart.nametable(0x2c00) == 0x400 && !p.cart.irq(),
            "KS7037 independently maps CIRAM pages with register order 2, 4, 3, 5 and has no IRQ");
    p.write(0x8001, 11);
    require(p.read(0xc000) == 22, "KS7037 restores the register select latch");
}

void ks7012() {
    KaiserProbe p(346, 0x10000, 0x2000, 0, 1);
    require(p.read(0x8000) == 4 && p.read(0xffff) == 7, "KS7012 powers up in the second 32 KiB bank");
    p.write(0xe0a0, 0xff);
    p.write(0xee37, 0);
    p.write(0x6000, 0x45);
    p.write(0x7fff, 0x54);
    p.round_trip();
    require(p.read(0x8000) == 0 && p.read(0xffff) == 3 &&
            p.read(0x6000) == 0x45 && p.read(0x7fff) == 0x54,
            "KS7012 saves its exact-address bank latch and unbanked 8 KiB PRG RAM");
    p.write(0xee36, 0);
    require(p.read(0x8000) == 4, "KS7012 exact $EE36 write restores bank one regardless of data");
    p.write(0xe0a0, 0);
    p.cart.reset();
    require(p.read(0x8000) == 4 && p.read(0x6000) == 0x45 &&
            p.cart.nametable(0x2400) == 0x400 && !p.cart.fds_disk() && !p.cart.irq(),
            "KS7012 reset restores the bank without clearing RAM; cartridge mirroring is hardwired");
}

void ks7030() {
    KaiserProbe p(347, 0x20000, 0x400);
    require(p.read(0x7000) == 92 && p.read(0x6c00) == 63 && p.cart.nametable(0x2400) == 0x400,
            "KS7030 powers up with the last switchable banks and vertical mirroring");
    p.write(0x8ffa, 0);
    p.write(0x9ff5, 0xff);
    p.write(0x6000, 0x21);
    p.write(0x6bff, 0x23);
    p.write(0xb800, 0x45);
    p.write(0xbfff, 0x56);
    p.write(0xcc00, 0x67);
    p.write(0xd7ff, 0x78);
    p.write(0x6c00, 0xff);
    p.write(0xc000, 0xff);
    p.cart.reset();
    p.round_trip();
    require(p.read(0x6c00) == 23 && p.read(0x7000) == 72 && p.read(0x7fff) == 75 &&
            p.read(0xc000) == 20 && p.read(0xcbff) == 22,
            "KS7030 maps the real mask-ROM order, with the last 1 KiB of the split bank at $6C00");
    require(p.read(0x6000) == 0x21 && p.read(0x6bff) == 0x23 && p.read(0xb800) == 0x45 &&
            p.read(0xbfff) == 0x56 && p.read(0xcc00) == 0x67 && p.read(0xd7ff) == 0x78,
            "KS7030 keeps all three parts of its 8 KiB RAM independent");
    require(p.read(0x8000) == 96 && p.read(0xb7ff) == 109 &&
            p.read(0xd800) == 118 && p.read(0xffff) == 127 &&
            p.cart.nametable(0x2400) == 0 && !p.cart.irq(),
            "KS7030 leaves the remaining ROM fixed and mirrors from write-address bit 3");
    p.write(0x8002, 0xff);
    require(p.read(0x7000) == 72 && p.cart.nametable(0x2400) == 0x400,
            "KS7030 can set vertical mirroring without changing the selected banks");
}

void ks7016b() {
    KaiserProbe p(549);
    require(p.read(0x6000) == 0 && p.read(0x8000) == 8 && p.read(0xffff) == 11,
            "KS7016B powers up in low bank zero and fixes the top 32 KiB to bank two");
    p.write(0x8004, 0xff);
    require(p.read(0x6000) == 1, "KS7016B uses CPU address bits, not the written value");
    p.write(0x8024, 0);
    p.write(0x6000, 0xff);
    p.round_trip();
    require(p.read(0x7fff) == 13, "KS7016B combines A4 and A5 for bank bit two and ignores low ROM writes");
    p.write(0xa010, 0);
    require(p.read(0x6000) == 4, "KS7016B also selects bank bit two through A4 alone");
    p.cart.reset();
    p.clock(0x10000);
    require(p.read(0x6000) == 0 && p.cart.nametable(0x2400) == 0 && !p.cart.irq(),
            "KS7016B clears the latch on reset, keeps header mirroring and has no IRQ timer");
}

void ks7010() {
    KaiserProbe p(554, 0x20000, 0x2000, 0x20000);
    require(p.read(0x6000) == 0 && p.read(0x8000) == 10 && p.read(0xa000) == 11 &&
            p.read(0xc000) == 6 && p.read(0xe000) == 7,
            "KS7010 powers up with low bank zero and fixed upper PRG banks");
    p.read(0xcab6);
    p.write(0xebe2, 0xff);
    p.cart.read_cpu(0xcab5);
    p.cart.read_cpu(0xcad8);
    require(p.read(0x6000) == 0, "KS7010 ignores peeks, writes, and reads outside the decoded ranges");
    require(p.cart.read_cpu(0xcab6).value == 6 && p.read(0x6000) == 13 &&
            p.cart.read_chr(0) == 13 * 8, "KS7010 real reads switch low PRG and CHR together");
    p.cart.read_cpu(0xcad7);
    require(p.read(0x6000) == 5, "KS7010 includes the odd byte at the upper edge of the decoded range");
    p.cart.read_cpu(0xebe3);
    require(p.read(0x6000) == 8, "KS7010 decodes either byte of $EBE2–$EBE3");
    p.cart.read_cpu(0xee33);
    require(p.read(0x6000) == 12, "KS7010 decodes either byte of $EE32–$EE33");

    using nespole::nes::StateArchive;
    Bytes bytes;
    StateArchive save{&bytes};
    save.cartridge(p.cart, StateArchive::Layout::VsSystem);
    p.load();
    StateArchive restore{nullptr, bytes};
    restore.cartridge(p.cart, StateArchive::Layout::VsSystem);
    require(save.valid && restore.valid && restore.input.empty() &&
            p.read(0x6000) == 12 && p.cart.read_chr(0) == 12 * 8,
            "KS7010 restores the read-triggered latch");

    Nes nes;
    std::string error;
    const auto loaded = nes.load_rom(p.image.bytes, error);
    require(loaded, error);
    require(nes.debug_read(MemorySpace::Cpu, 0x6000) == 15 && p.cart.nametable(0x2400) == 0x400 &&
            !p.cart.irq(), "KS7010 boots without an FDS BIOS and the CPU reset-vector read selects bank 15");
}

void ntdec2718() {
    KaiserProbe p(557);
    require(p.read(0x8000) == 0 && p.read(0xa000) == 1 && p.cart.nametable(0x2400) == 0x400,
            "NTDEC 2718 powers up with banks zero and one and vertical mirroring");
    p.write(0x8ffe, 0xfe);
    p.write(0x9fff, 0xf3);
    p.write(0x8000, 7);
    p.write(0x9001, 0xf9);
    p.write(0x8000, 5);
    p.write(0x8001, 0x20);
    p.write(0x8000, 4);
    p.write(0x8001, 0);
    p.write(0xa001, 0xff);
    p.write(0x6000, 0x58);
    p.cart.reset();
    p.round_trip();
    require(p.read(0x8000) == 3 && p.read(0xa000) == 9 && p.read(0xc000) == 14 && p.read(0xffff) == 15 &&
            p.read(0x6000) == 0x58 && p.cart.nametable(0x2400) == 0 && !p.cart.irq(),
            "NTDEC 2718 supports Namco 118 PRG registers and register 5 mirroring, not CHR banking or IRQ");
    p.write(0x8000, 5);
    p.write(0x8001, 0x04);
    require(p.cart.nametable(0x2400) == 0x400, "NTDEC 2718 uses bit 5 of register 5 only for mirroring");
}

nespole::nes::Cartridge fds_port_cart(const RomImage& image) {
    nespole::nes::Cartridge cart;
    std::string error;
    require(cart.load(image.bytes, error), error);
    return cart;
}

void fds_port_prg(const nespole::nes::Cartridge& cart, std::array<unsigned, 5> banks) {
    for (unsigned slot = 0; slot < banks.size(); ++slot) {
        const auto mapped = cart.peek_cpu(0x6000 + 0x2000 * slot);
        require(mapped.mask == 0xff && mapped.value == banks[slot], "FDS port PRG bank mapping");
    }
}

void whirlwind_chr_ram(nespole::nes::Cartridge& cart) {
    require(!cart.fds_disk(), "Whirlwind Manu FDS ports are cartridges, not disk drives");
    cart.write_chr(0x0000, 0x35);
    cart.write_chr(0x1fff, 0x53);
    require(cart.read_chr(0x0000) == 0x35 && cart.read_chr(0x1fff) == 0x53,
            "Whirlwind Manu ports expose 8 KiB of unbanked CHR-RAM");
}

void whirlwind_lh32() {
    auto cart = fds_port_cart(make_rom({.mapper = 125, .prg_size = 0x20000, .chr_size = 0,
                                      .format = RomFormat::INes}));
    fds_port_prg(cart, {0, 12, 13, 0, 15});
    whirlwind_chr_ram(cart);
    cart.write_cpu(0x6000, 0x73, 0);
    cart.write_cpu(0x7fff, 0xf9, 1);
    cart.write_cpu(0xc000, 0x41, 2);
    cart.write_cpu(0xdfff, 0x7a, 3);
    cart.write_cpu(0x8000, 0xff, 4);
    cart.write_cpu(0xe000, 0xff, 5);
    cart.write_cpu(0x4025, 8, 6);
    fds_port_prg(cart, {9, 12, 13, 0x41, 15});
    require(cart.peek_cpu(0x7fff).value == 9 && cart.peek_cpu(0xdfff).value == 0x7a &&
            cart.nametable(0x2400) == 0x400 && cart.nametable(0x2800) == 0,
            "LH32 reads ROM at $6000, RAM at $C000 and is hardwired vertical");
    cart.reset();
    require(cart.peek_cpu(0x6000).value == 9 && cart.peek_cpu(0xc000).value == 0x41,
            "LH32 keeps its latch and RAM on warm reset");
    cart.power();
    require(cart.peek_cpu(0x6000).value == 0, "LH32 initializes its bank on power");
}

void whirlwind_lh10() {
    using nespole::nes::StateArchive;
    auto cart = fds_port_cart(make_rom({.mapper = 522, .prg_size = 0x10000, .chr_size = 0}));
    fds_port_prg(cart, {6, 0, 0, 0, 7});
    whirlwind_chr_ram(cart);
    cart.write_cpu(0x6000, 0x91, 0);
    cart.write_cpu(0x9ffe, 0xc6, 1);
    cart.write_cpu(0x9fff, 3, 2);
    cart.write_cpu(0x8000, 7, 3);
    cart.write_cpu(0x8001, 5, 4);
    cart.write_cpu(0xa000, 1, 5);
    cart.write_cpu(0xa001, 0x40, 6);
    cart.write_cpu(0xc000, 0x65, 7);
    cart.write_cpu(0xdfff, 0x69, 8);
    fds_port_prg(cart, {6, 3, 5, 0x65, 7});
    require(cart.peek_cpu(0xdfff).value == 0x69 && cart.nametable(0x2400) == 0x400 &&
            cart.read_chr(0x1fff) == 0x53 && !cart.irq(),
            "LH10 does not expose MMC3 RAM protection, mirroring, CHR banking or IRQ");

    Bytes checkpoint;
    StateArchive save{&checkpoint};
    save.cartridge(cart, StateArchive::Layout::Controls);
    cart.write_cpu(0x8000, 5, 9);
    cart.write_cpu(0x8001, 1, 10);
    cart.reset();
    fds_port_prg(cart, {6, 3, 5, 0x65, 7});
    StateArchive restore{nullptr, checkpoint};
    restore.cartridge(cart, StateArchive::Layout::Controls);
    cart.write_cpu(0x8001, 2, 11);
    require(restore.valid && restore.input.empty(), "LH10 restores its PRG registers and selector");
    fds_port_prg(cart, {6, 3, 2, 0x65, 7});
    cart.power();
    require(cart.peek_cpu(0x8000).value == 0 && cart.peek_cpu(0xa000).value == 0,
            "LH10 initializes both bank registers on power");
}

void whirlwind_lh53() {
    using nespole::nes::StateArchive;
    auto cart = fds_port_cart(make_rom({.mapper = 535, .prg_size = 0x20000, .chr_size = 0}));
    fds_port_prg(cart, {0, 12, 13, 0, 15});
    whirlwind_chr_ram(cart);
    cart.write_cpu(0xb7ff, 0xff, 0);
    cart.write_cpu(0xb800, 0x18, 1);
    cart.write_cpu(0xd7ff, 0x71, 2);
    cart.write_cpu(0xd800, 0xff, 3);
    cart.write_cpu(0x6000, 0xff, 4);
    require(cart.peek_cpu(0xb7ff).value == 13 && cart.peek_cpu(0xb800).value == 0x18 &&
            cart.peek_cpu(0xd7ff).value == 0x71 && cart.peek_cpu(0xd800).value == 14 &&
            cart.peek_cpu(0x6000).value == 0,
            "LH53 overlays exactly $B800-$D7FF and ignores writes to ROM");
    cart.write_cpu(0xffff, 11, 5);
    cart.write_cpu(0x4025, 0, 6);
    require(cart.peek_cpu(0x6000).value == 11 && cart.peek_cpu(0xffff).value == 15 &&
            cart.nametable(0x2400) == 0 && cart.nametable(0x2800) == 0x400,
            "LH53 banks only the low ROM window and uses fixed header mirroring");

    std::uint64_t cycle = 7;
    const auto tick = [&](unsigned count) {
        while (count--) cart.clock_m2(cycle++);
    };
    cart.write_cpu(0xefff, 1, cycle);
    tick(7560);
    require(!cart.irq(), "LH53 IRQ is disabled by bit 1 clear");
    cart.write_cpu(0xefff, 2, cycle);
    tick(7559);
    require(!cart.irq(), "LH53 IRQ does not assert before 7560 M2 cycles");
    Bytes checkpoint;
    StateArchive save{&checkpoint};
    save.cartridge(cart, StateArchive::Layout::Controls);
    tick(1);
    require(cart.irq(), "LH53 IRQ asserts on the 7560th M2 cycle");
    cart.reset();
    require(cart.irq() && cart.peek_cpu(0x6000).value == 11, "LH53 retains IRQ and bank on warm reset");
    cart.write_cpu(0xe000, 2, cycle);
    require(!cart.irq(), "LH53 IRQ write acknowledges even when keeping the counter enabled");
    tick(7559);
    require(!cart.irq(), "LH53 IRQ write restarts its delay");
    tick(1);
    require(cart.irq(), "LH53 IRQ asserts again after rearming");
    StateArchive restore{nullptr, checkpoint};
    restore.cartridge(cart, StateArchive::Layout::Controls);
    require(restore.valid && restore.input.empty() && !cart.irq(), "LH53 restores an IRQ in progress");
    tick(1);
    require(cart.irq(), "LH53 restored IRQ asserts on the remaining M2 cycle");
    cart.power();
    tick(7560);
    require(!cart.irq() && cart.peek_cpu(0x6000).value == 0, "LH53 power disables IRQ and resets its bank");
}

void ntdec_2722_2752() {
    auto cart = fds_port_cart(make_rom({.mapper = 40, .prg_size = 0x10000, .format = RomFormat::INes}));
    cart.write_cpu(0xffff, 0xfe, 0);
    cart.write_cpu(0xc1cf, 0xff, 1);
    fds_port_prg(cart, {6, 4, 5, 6, 7});
    require(cart.nametable(0x2400) == 0, "NTDEC 2722 keeps header mirroring");

    auto multi = fds_port_cart(make_rom({.mapper = 40, .submapper = 1,
                                         .prg_size = 0x20000, .chr_size = 0x8000}));
    multi.write_cpu(0xe314, 2, 0);
    multi.write_cpu(0xc007, 0, 1);
    fds_port_prg(multi, {6, 4, 5, 2, 7});
    require(multi.read_chr(0) == 24 && multi.nametable(0x2400) == 0,
            "NTDEC 2752 can switch CHR and mirroring in SMB2J mode");
    multi.write_cpu(0xc06a, 0xff, 2);
    require(multi.peek_cpu(0x6000).mask == 0 && multi.peek_cpu(0x8000).value == 14 &&
            multi.peek_cpu(0xa000).value == 15 && multi.peek_cpu(0xc000).value == 14 &&
            multi.peek_cpu(0xe000).value == 15 && multi.read_chr(0) == 8 &&
            multi.nametable(0x2400) == 0x400,
            "NTDEC 2752 NROM-128 mirrors the selected 16 KiB and uses address bits for CHR and mirroring");
    multi.write_cpu(0xc158, 0, 3);
    require(multi.peek_cpu(0x8000).value == 12 && multi.peek_cpu(0xc000).value == 14 &&
            multi.read_chr(0) == 0, "NTDEC 2752 NROM-256 maps a full 32 KiB using A6 for bank selection");
    multi.write_cpu(0xc03c, 0, 4);
    require(multi.peek_cpu(0x8000).value == 8 && multi.peek_cpu(0xc000).value == 10 &&
            multi.read_chr(0) == 16, "NTDEC 2752 NROM-256 uses CPU A14 instead of latched A5");
    multi.write_cpu(0xc000, 0xff, 5);
    fds_port_prg(multi, {6, 4, 5, 2, 7});
}

void fds_port_42() {
    auto cart = fds_port_cart(make_rom({.mapper = 42, .prg_size = 0x20000, .chr_size = 0x20000}));
    cart.write_cpu(0xfffc, 0xab, 0);
    cart.write_cpu(0x9ffc, 0xfc, 1);
    cart.write_cpu(0x9ffd, 0xff, 2);
    cart.write_cpu(0xfffd, 8, 3);
    fds_port_prg(cart, {11, 12, 13, 14, 15});
    require(cart.read_chr(0) == 96 && cart.read_chr(0x1fff) == 103 && cart.nametable(0x2400) == 0,
            "Mapper 42 decodes CHR bank and horizontal mirroring at distinct aliases");
    cart.write_cpu(0xe005, 0xf7, 4);
    require(cart.nametable(0x2400) == 0x400, "Mapper 42 mirrors vertically when D3 is clear");

    auto ram = fds_port_cart(make_rom({.mapper = 42, .prg_size = 0x20000, .chr_size = 0}));
    ram.write_chr(0x1234, 0x5a);
    ram.write_cpu(0x8000, 0xf, 0);
    require(ram.read_chr(0x1234) == 0x5a, "Mapper 42 CHR RAM is fixed and writable");
}

void ks_018() {
    using nespole::nes::StateArchive;
    for (const auto& spec : {
            RomSpec{.mapper = 42, .prg_size = 0x28000, .chr_size = 0, .format = RomFormat::INes},
            RomSpec{.mapper = 42, .submapper = 2, .prg_size = 0x40000, .chr_size = 0}}) {
        auto cart = fds_port_cart(make_rom(spec));
        const auto last = unsigned(spec.prg_size / 0x2000 - 4);
        fds_port_prg(cart, {3, last, last + 1, last + 2, last + 3});
        cart.write_cpu(0x8001, 0x1e, 0);
        cart.write_cpu(0xe000, 0xf, 1);
        require(cart.peek_cpu(0x6000).value == 3,
                "KS-018 does not bank PRG unless N118 register 5 is selected");

        cart.write_cpu(0x8000, 0xfd, 2);
        cart.write_cpu(0x8001, 0xb7, 3);
        fds_port_prg(cart, {11, last, last + 1, last + 2, last + 3});
        require(cart.nametable(0x2400) == 0x400, "KS-018 powers on with vertical mirroring");
        cart.write_cpu(0x4025, 8, 4);
        cart.write_cpu(0xe001, 0, 5);
        require(cart.nametable(0x2400) == 0, "KS-018 mirroring uses $4025, not $E001");

        Bytes checkpoint;
        StateArchive save{&checkpoint};
        save.cartridge(cart, StateArchive::Layout::Controls);
        cart.write_cpu(0x9ffd, 0x1e, 6);
        require(cart.peek_cpu(0x6000).value == 15, "KS-018 decodes odd aliases in $8000-$9FFF");
        cart.write_cpu(0x9ffc, 0, 7);
        StateArchive restore{nullptr, checkpoint};
        restore.cartridge(cart, StateArchive::Layout::Controls);
        require(restore.valid && restore.input.empty() && cart.peek_cpu(0x6000).value == 11,
                "KS-018 restores the bank and N118 selector");
        cart.write_cpu(0x8001, 0x1e, 8);
        require(cart.peek_cpu(0x6000).value == 15, "Restored N118 selector still points to register 5");
    }
}

void tony_i_ys_612() {
    auto image = make_rom({.mapper = 43, .prg_size = 0x14000, .format = RomFormat::INes});
    image.prg()[0x107ff] = 0x5a;
    image.prg()[0x10800] = 0xa5;
    auto cart = fds_port_cart(image);
    require(cart.peek_cpu(0x4fff).mask == 0 && cart.peek_cpu(0x5000).value == 8 &&
            cart.peek_cpu(0x5800).value == 8 && cart.peek_cpu(0x57ff).value == 0x5a &&
            cart.peek_cpu(0x5fff).value == 0x5a, "Mapper 43 mirrors just the first 2 KiB of bank 8");
    constexpr std::array banks{4, 3, 4, 4, 4, 7, 5, 6};
    for (unsigned i = 0; i < banks.size(); ++i) {
        cart.write_cpu(0x4e22, 0xf8 | i, i);
        cart.write_cpu(0x4e23, 1, i);
        fds_port_prg(cart, {2, 1, 0, unsigned(banks[i]), 9});
    }
}

void n_32() {
    auto cart = fds_port_cart(make_rom({.mapper = 50, .prg_size = 0x20000}));
    constexpr std::array banks{0, 4, 1, 5, 2, 6, 3, 7, 8, 12, 9, 13, 10, 14, 11, 15};
    for (unsigned i = 0; i < banks.size(); ++i) {
        cart.write_cpu(0x5eff, 0xf0 | i, i);
        cart.write_cpu(0x6020, 0, i);
        cart.write_cpu(0x401f, 0, i);
        fds_port_prg(cart, {15, 8, 9, unsigned(banks[i]), 11});
    }
    require(cart.peek_cpu(0x5fff).mask == 0, "N-32 registers do not drive reads");
}

void kid_icarus_fds_conversion() {
    FdsPortProbe p({.mapper = 539, .prg_size = 0x20000, .chr_size = 0});
    require(p.cart.peek_cpu(0x5fff).mask == 0 && !p.cart.fds_disk() && !p.cart.irq() &&
            p.read(0xa000) == 0 && p.cart.nametable(0x2400) == 0x400,
            "Mapper 539 powers up with vertical mirroring, bank zero, and no FDS drive or IRQ");
    p.write(0xa000, 0xf3);
    require(p.read(0xa000) == 3, "Mapper 539 selects PRG with four data bits");
    p.write(0xafff, 0xe7);
    require(p.read(0xa000) == 7 && p.read(0xbfff) == 7, "Mapper 539 decodes the whole $Axxx write range");

    struct RomLocation { std::uint16_t address; std::uint8_t bank; };
    for (const auto [address, bank] : {RomLocation{0x6100, 13}, {0x6300, 13}, {0x6600, 13}, {0x7fff, 13},
                                       {0x8000, 12}, {0x81ff, 12}, {0x8300, 12}, {0x9fff, 12},
                                       {0xb000, 7}, {0xd200, 14}, {0xdeff, 14}, {0xe000, 15}, {0xffff, 15}}) {
        p.write(address, 0);
        require(p.read(address) == bank, "Mapper 539 ROM remains visible between RAM overlays and after writes");
    }

    constexpr std::array<std::uint16_t, 14> ram{
        0x6000, 0x60ff, 0x6200, 0x62ff, 0x6400, 0x65ff, 0x8200, 0x82ff,
        0xc000, 0xcfff, 0xd000, 0xd1ff, 0xdf00, 0xdfff,
    };
    for (unsigned i = 0; i < ram.size(); ++i) {
        require(p.read(ram[i]) == 0, "Mapper 539 RAM overlay is initially empty and does not alias");
        p.write(ram[i], 0x80 + i);
    }
    for (unsigned i = 0; i < ram.size(); ++i) {
        const auto read = p.cart.read_cpu(ram[i]);
        require(read.mask == 0xff && read.value == 0x80 + i && p.read(ram[i]) == read.value,
                "Mapper 539 PRG RAM overlays support both CPU reads and peeks");
    }

    p.write(0xffff, 8);
    require(p.cart.nametable(0x2400) == 0, "Mapper 539 mirroring bit selects horizontal");
    p.write(0xf024, 0);
    p.write(0xf021, 0);
    p.write(0xf005, 0);
    p.write(0xe025, 0);
    require(p.cart.nametable(0x2400) == 0, "Mapper 539 ignores mirroring writes missing any decoded bit");
    p.write(0xf025, 0xf7);
    require(p.cart.nametable(0x2400) == 0x400, "Mapper 539 mirroring alias selects vertical via bit 3 only");
    p.write(0xf025, 8);
    p.cart.write_chr(0x0000, 0x5a);
    p.cart.write_chr(0x1fff, 0xa5);
    p.cart.reset();
    p.round_trip();
    require(p.read(0xa000) == 7 && p.read(0xdfff) == 0x8d && p.cart.nametable(0x2400) == 0 &&
            p.cart.read_chr(0x0000) == 0x5a && p.cart.read_chr(0x1fff) == 0xa5,
            "Mapper 539 preserves PRG, mirroring, PRG RAM and unbanked CHR RAM across reset and save state");
    p.cart.power();
    require(p.read(0xa000) == 0 && p.cart.nametable(0x2400) == 0x400,
            "Mapper 539 power resets the PRG and mirroring registers");

    std::string error;
    const auto undersized = make_rom({.mapper = 539, .prg_size = 0x10000, .chr_size = 0});
    require(!p.cart.load(undersized.bytes, error) && !error.empty(), "Mapper 539 rejects missing fixed PRG banks");
    const auto battery = make_rom({.mapper = 539, .prg_size = 0x20000, .chr_size = 0, .flags = 2, .prg_ram = 0x70});
    error.clear();
    require(!p.cart.load(battery.bytes, error) && !error.empty(), "Mapper 539 rejects a battery-backed RAM layout");
}

void fds_port_irq() {
    using nespole::nes::StateArchive;
    struct IrqSpec {
        unsigned mapper, prg_size, enable, ack, on, off, delay, width;
    };
    for (const auto& spec : {IrqSpec{40, 0x10000, 0xbfff, 0x9fff, 0, 0xff, 4096, 4096},
                            IrqSpec{42, 0x20000, 0xfffe, 0xfffe, 0xfe, 0xfd, 24576, 8192},
                            IrqSpec{43, 0x14000, 0x4f22, 0x8f22, 1, 0, 4096, 0},
                            IrqSpec{43, 0x14000, 0x8f22, 0x4f22, 1, 0, 4096, 0},
                            IrqSpec{50, 0x20000, 0x5fff, 0x5fff, 1, 0, 4096, 0},
                            IrqSpec{368, 0x20000, 0x4122, 0x4f22, 1, 0, 4096, 0}}) {
        auto cart = fds_port_cart(make_rom({.mapper = spec.mapper, .prg_size = spec.prg_size}));
        std::uint64_t cycle = 0;
        const auto tick = [&](unsigned count) {
            while (count--) cart.clock_m2(cycle++);
        };
        tick(spec.delay);
        require(!cart.irq(), "FDS port IRQ starts disabled");
        cart.write_cpu(spec.enable, spec.on, cycle);
        tick(spec.delay - 1);
        require(!cart.irq(), "FDS port IRQ does not assert early");
        cart.write_cpu(spec.enable, spec.on, cycle);

        Bytes checkpoint;
        StateArchive save{&checkpoint};
        save.cartridge(cart, StateArchive::Layout::Controls);
        tick(1);
        require(cart.irq(), "FDS port IRQ asserts after its specified M2 delay");
        tick(spec.width ? spec.width - 1 : spec.delay);
        require(cart.irq(), "FDS port IRQ stays asserted up to the end of its active interval");
        if (spec.width) {
            tick(1);
            require(!cart.irq(), "Periodic FDS port IRQ deasserts on wrap");
            tick(spec.delay);
            require(cart.irq(), "Periodic FDS port IRQ reasserts without another enable write");
        }
        cart.write_cpu(spec.ack, spec.off, cycle);
        require(!cart.irq(), "FDS port IRQ acknowledges immediately");
        tick(spec.delay);
        require(!cart.irq(), "FDS port IRQ stays disabled after acknowledgment");
        cart.write_cpu(spec.enable, spec.on, cycle);
        tick(spec.delay - 1);
        require(!cart.irq(), "FDS port IRQ acknowledgment resets the counter");
        tick(1);
        require(cart.irq(), "FDS port IRQ re-enables after acknowledgment");

        StateArchive restore{nullptr, checkpoint};
        restore.cartridge(cart, StateArchive::Layout::Controls);
        require(restore.valid && restore.input.empty() && !cart.irq(), "Restore a running FDS port IRQ");
        tick(1);
        require(cart.irq(), "Restored FDS port IRQ fires on the saved cycle");
    }
}

void fam250_354() {
    using nespole::nes::StateArchive;
    auto cart = fds_port_cart(make_rom({.mapper = 354, .prg_size = 0x200000, .chr_size = 0}));
    require(cart.peek_cpu(0x8000).value == 0 && cart.peek_cpu(0xc000).value == 2 &&
            cart.peek_cpu(0x6000).mask == 0, "354 powers on in NROM-256 bank 0 with $6000 open bus");
    cart.write_cpu(0xefff, 0x05, 0);
    require(cart.peek_cpu(0x8000).value == 0, "354 submapper 0 ignores $8000-$EFFF");
    cart.write_cpu(0xf011, 0x45, 1);
    require(cart.peek_cpu(0x8000).value == 0x8a && cart.peek_cpu(0xc000).value == 0x8e &&
            cart.nametable(0x2400) == 0, "354 UNROM mode fixes PRG A14-A16 high with A4 as PRG A20");
    cart.write_cpu(0xf002, 0x83, 2);
    for (std::uint16_t a : {0x8000, 0xa000, 0xc000, 0xe000})
        require(cart.peek_cpu(a).value == 7, "354 NROM-64 mirrors one 8 KiB bank selected with D7");
    require(cart.nametable(0x2400) == 0x400, "354 D6 clear selects vertical mirroring");
    cart.write_cpu(0xf007, 0x03, 3);
    require(cart.peek_cpu(0x8000).value == 6 && cart.peek_cpu(0xc000).value == 6, "354 NROM-128 mirrors 16 KiB");
    cart.write_cpu(0xf005, 0x88, 4);
    require(cart.peek_cpu(0x6000).value == 0x11 && cart.peek_cpu(0x8000).value == 0x1c &&
            cart.peek_cpu(0xa000).value == 0x1d && cart.peek_cpu(0xe000).value == 0x1f,
            "354 FDS mode maps NROM-64 at $6000 and NROM-256 with PRG A15/A16 forced");
    cart.write_chr(0x0123, 0x5a);
    cart.write_cpu(0xf00d, 0x88, 5);
    cart.write_chr(0x0123, 0xa5);
    require(cart.read_chr(0x0123) == 0x5a, "354 A3 write-protects CHR RAM");

    Bytes checkpoint;
    StateArchive save{&checkpoint};
    save.cartridge(cart, StateArchive::Layout::Controls);
    cart.reset();
    require(cart.peek_cpu(0x8000).value == 0 && cart.peek_cpu(0x6000).mask == 0, "354 reset clears the latch");
    StateArchive restore{nullptr, checkpoint};
    restore.cartridge(cart, StateArchive::Layout::Controls);
    require(restore.valid && cart.peek_cpu(0x6000).value == 0x11, "354 state restores the address latch");

    auto image = make_rom({.mapper = 354, .submapper = 1, .prg_size = 0x400000, .chr_size = 0});
    image.prg()[0xc1 * 0x4000] = 0xee;
    auto big = fds_port_cart(image);
    big.write_cpu(0xdfff, 0x01, 0);
    require(big.peek_cpu(0x8000).value == 0, "354 submapper 1 ignores $8000-$DFFF");
    big.write_cpu(0xe013, 0x01, 1);
    require(big.peek_cpu(0x8000).value == 0x82, "354 submapper 1 decodes $E000-$EFFF");
    big.write_cpu(0xf013, 0x01, 2);
    require(big.peek_cpu(0x8000).value == 0xee, "354 submapper 1 uses A12 as PRG A21");
}

void yung08_368() {
    auto cart = fds_port_cart(make_rom({.mapper = 368, .prg_size = 0x20000}));
    fds_port_prg(cart, {2, 1, 0, 4, 8});
    constexpr std::array banks{4, 3, 5, 3, 6, 3, 7, 3};
    for (unsigned i = 0; i < banks.size(); ++i) {
        cart.write_cpu(0x4e22, 0xf8 | i, i);
        cart.write_cpu(0x4120, 0, i);
        cart.write_cpu(0x5022, 0, i);
        fds_port_prg(cart, {2, 1, 0, unsigned(banks[i]), 8});
    }
    require(cart.peek_cpu(0x4122).value == 0x8a, "368 latch reads back fixed bits after power-on");
    cart.write_cpu(0x4122, 0xff, 8);
    require(cart.peek_cpu(0x4f22).value == 0xbf && cart.peek_cpu(0x4f22).mask == 0xff,
            "368 latch returns bits 0, 2, 4 and 5 through the $F1FF mask");
    cart.write_cpu(0x4122, 0x14, 9);
    require(cart.peek_cpu(0x4122).value == 0x9e && cart.peek_cpu(0x4123).mask == 0,
            "368 latch updates on every write and decodes only $4122");
}

void j2282_402() {
    using nespole::nes::StateArchive;
    auto cart = fds_port_cart(make_rom({.mapper = 402, .prg_size = 0x80000, .chr_size = 0}));
    require(cart.peek_cpu(0x8000).value == 0 && cart.peek_cpu(0xc000).value == 2 &&
            cart.peek_cpu(0x6000).mask == 0, "402 powers on in NROM-256 bank 0 with $6000 open bus");
    cart.write_chr(0x0010, 0x5a);
    require(cart.read_chr(0x0010) != 0x5a, "402 powers on with CHR RAM write-protected");
    cart.write_cpu(0x8413, 0, 0);
    cart.write_chr(0x0010, 0x5a);
    require(cart.peek_cpu(0x8000).value == 0x24 && cart.peek_cpu(0xc000).value == 0x26 &&
            cart.read_chr(0x0010) == 0x5a && cart.nametable(0x2400) == 0x400,
            "402 NROM-256 uses CPU A14 and A10 enables CHR RAM writes");
    cart.write_cpu(0x88d5, 0xff, 1);
    cart.write_chr(0x0010, 0xa5);
    require(cart.peek_cpu(0x8000).value == 0x2a && cart.peek_cpu(0xc000).value == 0x2a &&
            cart.peek_cpu(0x6000).value == 0x2b && cart.peek_cpu(0x7fff).value == 0x2b &&
            cart.nametable(0x2400) == 0 && cart.read_chr(0x0010) == 0x5a,
            "402 NROM-128 mirrors $E000 at $6000 with horizontal mirroring and protected CHR");
    cart.write_cpu(0xf813, 0, 2);
    cart.write_cpu(0x6000, 0x55, 3);
    require(cart.peek_cpu(0x6000).value == 0x27 && cart.peek_cpu(0xe000).value == 0x27,
            "402 $6000 follows the NROM-256 $E000 bank and is read-only");

    Bytes checkpoint;
    StateArchive save{&checkpoint};
    save.cartridge(cart, StateArchive::Layout::Controls);
    cart.reset();
    require(cart.peek_cpu(0x6000).mask == 0 && cart.peek_cpu(0x8000).value == 0, "402 reset returns to the menu");
    StateArchive restore{nullptr, checkpoint};
    restore.cartridge(cart, StateArchive::Layout::Controls);
    require(restore.valid && cart.peek_cpu(0x6000).value == 0x27, "402 state restores the address latch");
}

void lucky_rabbit_415() {
    auto cart = fds_port_cart(make_rom({.mapper = 415, .prg_size = 0x20000, .chr_size = 0}));
    fds_port_prg(cart, {0, 12, 13, 14, 15});
    require(cart.nametable(0x2400) == 0x400, "415 powers on with vertical mirroring");
    cart.write_cpu(0x8000, 0x1b, 0);
    fds_port_prg(cart, {11, 12, 13, 14, 15});
    require(cart.nametable(0x2400) == 0, "415 D4 selects horizontal mirroring");
    cart.write_cpu(0xffff, 0xe7, 1);
    cart.write_cpu(0x6000, 0x55, 2);
    cart.write_cpu(0x7fff, 0x0f, 3);
    fds_port_prg(cart, {7, 12, 13, 14, 15});
    require(cart.nametable(0x2400) == 0x400, "415 latches only $8000-$FFFF writes");
}

void exciting_soccer_538() {
    auto cart = fds_port_cart(make_rom({.mapper = 538, .prg_size = 0x20000, .chr_size = 0}));
    fds_port_prg(cart, {1, 0, 13, 14, 15});
    constexpr std::array low{1, 1, 3, 3, 5, 5, 7, 7, 9, 9, 11, 11, 13, 13, 15, 15};
    constexpr std::array high{0, 10, 2, 10, 4, 10, 6, 10, 8, 8, 10, 10, 12, 12, 14, 14};
    for (unsigned i = 0; i < low.size(); ++i) {
        cart.write_cpu(i & 1 ? 0xdfff : 0xc000, 0xf0 | i, i);
        cart.write_cpu(0xa000, 0, i);
        cart.write_cpu(0xe000, 0, i);
        fds_port_prg(cart, {unsigned(low[i]), unsigned(high[i]), 13, 14, 15});
    }
    cart.write_cpu(0xc000, 0x40, 16);
    cart.write_chr(0x1fff, 0x5a);
    require(cart.read_chr(0x1fff) == 0x5a && cart.nametable(0x2400) == 0x400 && cart.nametable(0x2800) == 0,
            "538 has writable CHR RAM and hard-wired vertical mirroring");
}

void malee2() {
    auto image = make_rom({.mapper = 55, .prg_size = 0xc000, .format = RomFormat::INes});
    image.prg()[0x87ff] = 0x5a;
    image.prg()[0x8800] = 0xa5;
    auto cart = fds_port_cart(image);
    cart.write_cpu(0x6000, 0xff, 0);
    cart.write_cpu(0x7000, 0x12, 1);
    cart.write_cpu(0x7fff, 0x34, 2);
    require(cart.peek_cpu(0x6000).value == 4 && cart.peek_cpu(0x6800).value == 4 &&
            cart.peek_cpu(0x67ff).value == 0x5a && cart.peek_cpu(0x6fff).value == 0x5a,
            "MaLee2 mirrors an immutable 2 KiB ROM after the NROM-256 payload");
    require(cart.peek_cpu(0x7800).value == 0x12 && cart.peek_cpu(0x77ff).value == 0x34,
            "MaLee2 mirrors writable 2 KiB RAM in both directions");
    for (unsigned slot = 0; slot < 4; ++slot)
        require(cart.peek_cpu(0x8000 + slot * 0x2000).value == slot, "MaLee2 maps fixed 32 KiB PRG");
    require(cart.read_chr(0x1fff) == 7 && !cart.irq(), "MaLee2 uses unbanked CHR and has no IRQ");
}

void hengge_dianzi() {
    using namespace nespole::nes;
    for (unsigned submapper : {0u, 1u}) {
        const auto image = make_rom({.mapper = 177, .submapper = submapper, .prg_size = 0x100000,
                                     .chr_size = 0, .flags = 3, .prg_ram = 0x90, .chr_ram = 8});
        Runner run(image.bytes);
        auto& cart = MapperBusTestAccess::cartridge(run.nes);
        cart.write_cpu(0x8000, 0x20, 0);
        require(cart.nametable(0x2800) == (submapper ? 0 : 0x400), "177 bit 5 is variant-dependent");
        cart.write_cpu(0xffff, 0xd1, 0);
        require(run.cpu(0x8000) == 68, "177 has five PRG bank bits, without bus conflicts");
        cart.write_cpu(0x6001, 0x3c, 0);
        cart.write_cpu(0x8000, 0x11, 0);
        require(run.cpu(0x6001) == 0 && run.cpu(0x8000) == 68, "177 RAM bank is independent of PRG");
        cart.write_cpu(0x8000, 0xc0, 0);
        require(run.cpu(0x6001) == 0x3c, "177 selects the fourth battery RAM bank");
        if (submapper) {
            cart.write_chr(0x2000, 0x91);
            cart.write_chr(0x3000, 0xa3);
            cart.write_cpu(0x8000, 0x20, 0);
            cart.ppu_bus({0x2200, PpuBusPhase::Address, PpuFetch::BackgroundNametable, 0, 0, 0});
            require(cart.read_chr(0) == 0x91 && cart.read_chr(0x1000) == 0xa3,
                    "177.1 latches the lower CHR bank and fixes the upper bank to 3");
            cart.ppu_bus({0x2100, PpuBusPhase::Address, PpuFetch::BackgroundNametable, 0, 0, 0});
            require(cart.read_chr(0) == 0x91, "177.1 samples A8-A9 only on the A13 rising edge");
        }
        require(cart.peek_cpu(0x5002).resolve(0x35) == 0xb5, "177 LPC drives ready on D7 only");
        for (int i = 0; i < 32; ++i) cart.write_cpu(0x5abc, 0x51, 0);
        require(cart.peek_cpu(0x5000).resolve(0xb5) == 0x35, "177 LPC clears ready when the FIFO is full");
        cart.write_cpu(0x5fff, 0, 0);
        require(cart.peek_cpu(0x5000).value == 0x80, "177 LPC control bits reset the FIFO");
    }
}

void keyboard_transformer() {
    using namespace nespole::nes;
    const auto image = make_rom({.mapper = 329, .prg_size = 0x8000, .chr_size = 0, .chr_ram = 7});
    Runner run(image.bytes);
    auto& cart = MapperBusTestAccess::cartridge(run.nes);
    auto* keyboard = dynamic_cast<TransformerKeyboard*>(run.nes.peripheral(PeripheralKind::Keyboard));
    auto* tape = dynamic_cast<CartridgeTape*>(run.nes.peripheral(PeripheralKind::Tape));
    require(keyboard && tape, "329 exposes its keyboard and tape");
    cart.write_cpu(0x8000, 0xff, 0);
    require(run.cpu(0x8000) == 0 && run.cpu(0xc000) == 2, "329 uses fixed first and last PRG banks");
    cart.write_cpu(0x6000, 0x7b, 0);
    require(run.cpu(0x6000) == 0x7b, "329 maps its work RAM");
    tape->set_input(true);
    require(keyboard->submit_scancode(0x9e) && !keyboard->submit_scancode(3) && cart.irq(),
            "329 holds one scancode and IRQ until CPU acknowledgement");
    cart.read_cpu(0x5004);
    require(tape->output() && cart.peek_cpu(0x5000).resolve(0xa0) == 0xbe &&
            cart.read_cpu(0x5001).resolve(0xa0) == 0xa9 && tape->output(), "329 reads tape and scancode nibbles");
    const auto state = run.save();
    require(cart.read_cpu(0x5000).value == 0x1e && !tape->output(), "329 low-nibble read clears tape output");
    cart.peek_cpu(0x5002);
    require(cart.irq(), "329 debugger peek does not acknowledge IRQ");
    cart.read_cpu(0x5002);
    require(!cart.irq() && keyboard->submit_scancode(0x1e), "329 acknowledge rearms keyboard input");
    run.restore(state);
    require(run.save() == state && cart.irq(), "329 round-trips the pending key and tape state");
}

void dongda_educational(unsigned mapper, unsigned submapper, bool large = false) {
    using namespace nespole::nes;
    const auto prg_size = mapper == 371 ? 0x90000u : large ? 0x80000u : 0x20000u;
    auto image = make_rom({.mapper = mapper, .submapper = submapper, .prg_size = prg_size,
                           .chr_size = 0, .chr_ram = 7});
    if (large) image.prg()[0x4debc] = 0xb7;
    if (mapper == 371) {
        image.prg()[0xfffc] = 0x34;
        image.prg()[0xfffd] = 0x92;
    }
    Runner run(image.bytes);
    auto& cart = MapperBusTestAccess::cartridge(run.nes);
    auto* tape = dynamic_cast<CartridgeTape*>(run.nes.peripheral(PeripheralKind::Tape));
    auto* keyboard = dynamic_cast<Pec586Keyboard*>(run.nes.peripheral(PeripheralKind::Keyboard));
    require(tape && keyboard, "Dongda exposes its cassette and keyboard");
    const auto write = [&](std::uint16_t a, std::uint8_t v) { cart.write_cpu(a, v, 0); };
    const auto read_ppu = [&](std::uint16_t a) {
        return cart.read_ppu({a, PpuBusPhase::Read, PpuFetch::CpuData, 0, 0, 0}, {});
    };
    write(0x6123, 0x4c);
    require(run.cpu(0x6123) == 0x4c, "Dongda work RAM is writable");

    tape->set_input(true);
    if (large) {
        require(run.cpu(0x9abc) == 0xb7 && run.cpu(0xffff) == 63, "257 Chinese boots in scattered mode");
        write(0x58fe, 0x1b);
        require(run.cpu(0x8000) == 12 && run.cpu(0xffff) == 15 && cart.nametable(0x2800) == 0x400,
                "257 Chinese mirrors $5000 and selects 32 KiB PRG and horizontal mirroring");
        write(0x5000, 0x6b);
        require(run.cpu(0x8000) == 59 && run.cpu(0xa000) == 40 && run.cpu(0xffff) == 63,
                "257 Chinese mixed mode overrides only the first 8 KiB");
        write(0x5901, 2);
        require(tape->output() && cart.peek_cpu(0x5b23).resolve(0xa4) == 0xa6,
                "257 Chinese tape uses D1 on mirrored registers");
        write(0x5100, 4);
        require(!tape->output(), "257 Chinese tape output ignores D2");
        write(0x5c67, 0x70);
        require(cart.peek_cpu(0x5d00).value == 0x20, "257 Chinese indexed readback is mirrored");
    } else if (mapper == 257) {
        require(run.cpu(0x8000) == 4 && run.cpu(0xc000) == 6, "257 Russian uses both boot banks");
        write(0x5800, 0x30);
        require(run.cpu(0x8000) == 8 && run.cpu(0xc000) == 14, "257 Russian decodes its game mode");
        write(0x5000, 0x6d);
        require(run.cpu(0x8000) == 2 && run.cpu(0xc000) == 0, "257 Russian decodes its exceptional fixed bank");
        write(0x5900, 1);
        require(tape->output() && cart.peek_cpu(0x5d09).resolve(0xa1) == 0xa5,
                "257 Russian reads and writes tape on its own register bits");
    } else if (mapper == 371) {
        require(run.cpu(0xc000) == 6 && cart.nametable(0x2800) == 0, "371 boots with aux $03 and first chip");
        write(0x58ff, 0x53);
        require(run.cpu(0x8000) == 0, "371 does not alias the mode register at $5800");
        write(0x51ff, 0);
        require(!tape->output() && cart.peek_cpu(0x5501).resolve(0xa1) == 0xa5 &&
                cart.peek_cpu(0x5d01).mask == 0, "371 has separate tape data and exact high-byte decode");
        write(0x50ff, 0x53);
        require(run.cpu(0x8000) == 14 && run.cpu(0xc000) == 14, "371 mirrors the game bank");
        write(0x5100, 1);
        require(run.cpu(0x8000) == 46 && !tape->output(), "371 reroutes aux D0 to the second chip's A18");
        cart.read_cpu(0xd100);
        run.nes.step(Step::Instruction);
        require(run.cpu(0x8000) == 46, "371 protection ignores reads in the upper half of the second chip");
        write(0x5000, 0x70);
        require(cart.peek_cpu(0x8000).mask == 0, "371 exposes open bus for the empty expansion slot");
        write(0x5000, 0x51);
        write(0x5100, 0);
        cart.read_cpu(0xd1ff);
        run.nes.step(Step::Instruction);
        require(run.nes.debug_state().pc == 0x9234 && run.cpu(0xc000) == 6,
                "371 protection returns the CPU to the reset vector and first chip");
    } else {
        write(0x58fe, 0x41);
        write(0x59ef, 2);
        require(run.cpu(0x8000) == 12 && run.cpu(0xffff) == 15 && cart.nametable(0x2800) == 0,
                "440 decodes its 32 KiB PRG and mirroring registers");
        write(0x540f, 0x10);
        require(cart.peek_cpu(0x5df0).resolve(0xf8) == 0xd9, "440 drives the documented protection bits");
        require(cart.peek_cpu(0x5300).value == 4 && cart.peek_cpu(0x5300).value == 4 &&
                cart.read_cpu(0x5b01).value == 4 && cart.read_cpu(0x5300).value == 0,
                "440 readback alternates on real reads, not peeks");
    }

    cart.write_chr(0, 0x11);
    cart.write_chr(0x1008, 0x24);
    write(0x5000, 0x80);
    read_ppu(0x2201);
    if (!large) read_ppu(0x23c0);
    require(read_ppu(0) == 0x24, "Dongda 1bpp mode replaces pattern A3 and A12");
    write(0x5000, 0);
    require(read_ppu(0) == 0x11, "Dongda can restore normal CHR addressing");

    require(keyboard->set_key(1, 7, true) && !keyboard->set_key(13, 0, true), "Dongda keyboard matrix bounds");
    MapperBusTestAccess::write(run.nes, 0x4016, 7);
    MapperBusTestAccess::write(run.nes, 0x4016, 2);
    require(tape->output() && (MapperBusTestAccess::read(run.nes, 0x4016) & 6) == 6,
            "Dongda expansion port carries cassette input and output");
    require((run.cpu(0x4017) & 2) && (run.cpu(0x4017) & 2), "Dongda keyboard peeks preserve the scan column");
    const auto state = run.save();
    require((MapperBusTestAccess::read(run.nes, 0x4017) & 2) &&
            !(MapperBusTestAccess::read(run.nes, 0x4017) & 2), "Dongda real reads shift the selected row");
    run.restore(state);
    require(run.save() == state && (run.cpu(0x4017) & 2), "Dongda saves tape, keyboard, and mapper state");
}

void golden_key() {
    using namespace nespole::nes;
    const auto image = make_rom({.mapper = 442, .prg_size = 0x200000, .chr_size = 0, .flags = 1, .chr_ram = 7});
    Runner run(image.bytes);
    auto& cart = MapperBusTestAccess::cartridge(run.nes);
    auto* keyboard = dynamic_cast<Pec586Keyboard*>(run.nes.peripheral(PeripheralKind::Keyboard));
    require(keyboard && !run.nes.peripheral(PeripheralKind::Tape), "442 exposes only the PEC-586 keyboard");
    const auto write = [&](std::uint16_t a, std::uint8_t v) { cart.write_cpu(a, v, 0); };
    const auto read_ppu = [&](std::uint16_t a) {
        return cart.read_ppu({a, PpuBusPhase::Read, PpuFetch::CpuData, 0, 0, 0}, {});
    };
    require(run.cpu(0x8000) == 0 && run.cpu(0xffff) == 3 && cart.nametable(0x2800) == 0,
            "442 boots in bank 0 with header mirroring");
    write(0x6123, 0x4c);
    require(run.cpu(0x6123) == 0x4c, "442 work RAM is writable");

    write(0x5000, 0x1f);
    require(run.cpu(0x8000) == 124 && run.cpu(0xffff) == 127, "442 D0-D4 select 32 KiB PRG banks");
    write(0x5000, 0x40);
    require(run.cpu(0x8000) == 128 && run.cpu(0xffff) == 131, "442 D6 drives PRG A20");
    write(0x5000, 0x20);
    require(run.cpu(0x8000) == 0, "442 D5 is not a PRG line");
    write(0x5800, 0x5f);
    require(run.cpu(0x8000) == 252 && run.cpu(0xffff) == 255, "442 mirrors register 0 at $5800");
    write(0x5100, 0x01);
    write(0x5f00, 0x01);
    write(0x8000, 0x01);
    require(run.cpu(0x8000) == 252, "442 ignores the other $5x00 registers and ROM writes");

    cart.write_chr(0, 0x11);
    cart.write_chr(0x1008, 0x24);
    write(0x5000, 0x80);
    read_ppu(0x2201);
    require(read_ppu(0) == 0x24, "442 1bpp mode replaces pattern A3 and A12 with nametable A0 and A9");
    write(0x5000, 0);
    require(read_ppu(0) == 0x11, "442 restores normal CHR addressing");

    require(keyboard->set_key(1, 7, true), "442 keyboard accepts matrix keys");
    MapperBusTestAccess::write(run.nes, 0x4016, 7);
    MapperBusTestAccess::write(run.nes, 0x4016, 2);
    require((run.cpu(0x4017) & 2) && (run.cpu(0x4017) & 2), "442 keyboard peeks preserve the scan column");
    write(0x5000, 0xc3);
    const auto state = run.save();
    const auto pressed = MapperBusTestAccess::read(run.nes, 0x4017);
    const auto released = MapperBusTestAccess::read(run.nes, 0x4017);
    require((pressed & 0x42) == 0x42 && !(released & 0x42), "442 real reads shift the keyboard column onto D1 and D6");
    run.restore(state);
    require(run.save() == state && (run.cpu(0x4017) & 2) && run.cpu(0x8000) == 140,
            "442 saves keyboard and mapper state");

    run.nes.reset();
    require(run.cpu(0x8000) == 0 && read_ppu(0) == 0x11, "442 reset clears the bank and 1bpp mode");
}

void sonic_rec9388_96k() {
    using namespace nespole::nes;
    const auto image = make_rom({.mapper = 440, .prg_size = 0x18000, .chr_size = 0, .chr_ram = 7});
    Runner run(image.bytes);
    auto& cart = MapperBusTestAccess::cartridge(run.nes);
    require(run.cpu(0x8000) == 0 && run.cpu(0xffff) == 3, "440 96 KiB image boots in bank 0");
    cart.write_cpu(0x5000, 0x20, 0);
    require(run.cpu(0x8000) == 4 && run.cpu(0xffff) == 7, "440 96 KiB image can select bank 1");
    cart.write_cpu(0x5000, 0x40, 0);
    require(run.cpu(0x8000) == 8 && run.cpu(0xffff) == 11, "440 96 KiB image can select bank 2");
}

void waixing_pattern_latch(unsigned mapper) {
    using namespace nespole::nes;
    auto image = make_rom({.mapper = mapper, .prg_size = 0x200000, .chr_size = 0,
                           .flags = 1, .prg_ram = 7, .chr_ram = 7});
    Runner run(image.bytes);
    auto& cart = MapperBusTestAccess::cartridge(run.nes);
    const auto write = [&](std::uint16_t a, std::uint8_t v) { cart.write_cpu(a, v, 0); };
    const auto pins = [](Cartridge& c, std::uint16_t a) {
        c.ppu_bus({a, PpuBusPhase::Address, PpuFetch::None, 0, 0, 0});
    };
    const auto pattern = [](Cartridge& c, std::uint16_t a) {
        return c.read_ppu({a, PpuBusPhase::Read, PpuFetch::BackgroundPattern, 0, 0, 0}, {}, 0);
    };
    require(run.cpu(0x8000) == (mapper == 162 ? 8 : mapper == 163 ? 12 : 0),
            "FS304, FC-001 and PEC-9588 start in different PRG banks");
    write(0x63ea, 0x96);
    require(run.cpu(0x63ea) == 0x96, "The unbanked 8 KiB PRG-RAM is writable");
    if (mapper == 162) {
        write(0x50ff, 5);
        write(0x5132, 2);
        write(0x5200, 1);
        write(0x5300, 4);
        require(run.cpu(0x8000) == 84 && run.cpu(0xc000) == 86, "FS304 mode 4 uses A15 from $5100");
        write(0x5300, 5);
        write(0x5100, 0);
        require(run.cpu(0x8000) == 84, "FS304 mode 5 takes A15 from $5000 instead");
        write(0x5000, 6);
        require(run.cpu(0x8000) == 88, "FS304 mode 5 also takes A16 from $5000");
    } else if (mapper == 163) {
        write(0x5300, 5);
        write(0x5000, 1);
        write(0x5200, 2);
        require(run.cpu(0x8000) == 72, "FC-001 swaps the two low data pins for both PRG registers");
        require(cart.peek_cpu(0x5500).resolve(0xfb) == 0xff && cart.peek_cpu(0x5400).mask == 0,
                "FC-001 drives inverted feedback on bit 2 only at decoded addresses");
        write(0x5100, 2);
        write(0x5101, 0);
        require(cart.peek_cpu(0x5501).value == 0, "FC-001 flips feedback when enabled");
        write(0x5100, 0);
        write(0x5101, 1);
        require(cart.peek_cpu(0x5501).value == 4, "FC-001 keeps feedback when disabled");
    } else {
        require(run.cpu(0xc000) == 62 && cart.nametable(0x2800) == 0, "PEC-9588 boots in vertical UxROM mode");
        write(0x5100, 1);
        write(0x5000, 0x61);
        require(run.cpu(0x8000) == 98 && run.cpu(0xc000) == 124, "PEC-9588 selects a semi-fixed PRG bank");
        write(0x5000, 0x13);
        require(run.cpu(0x8000) == 76 && run.cpu(0xc000) == 78 && cart.nametable(0x2800) == 0x400,
                "PEC-9588 32 KiB mode enables software mirroring");
        write(0x5300, 0x80);
        require(cart.nametable(0x2800) == 0, "PEC-9588 switches back to vertical mirroring");
    }

    cart.write_chr(0, 0x11);
    cart.write_chr(8, 0x22);
    cart.write_chr(0x1000, 0x33);
    cart.write_chr(0x1008, 0x44);
    write(0x5000, 0x80);
    pins(cart, 0x2201);
    const auto state = run.save();
    pins(cart, 0x2000);
    require(pattern(cart, 0) == (mapper == 164 ? 0x44 : 0x33),
            "The rising edge captures A9 and PEC-9588 also captures A0");
    require(pattern(cart, 0x1000) == (mapper == 164 ? 0x44 : 0x33),
            "The latch replaces PPU A12 regardless of the chosen pattern table");
    pins(cart, 0x2000);
    require(pattern(cart, 8) == (mapper == 164 ? 0x11 : 0x22), "A new A13 edge updates the latched pins");
    run.restore(state);
    auto& restored = MapperBusTestAccess::cartridge(run.nes);
    pins(restored, 0x2000);
    require(run.save() == state && pattern(restored, 0) == (mapper == 164 ? 0x44 : 0x33),
            "Save/load preserves both the latch data and its high clock level");
    restored.reset();
    require(pattern(restored, 0x1000) == 0x33, "Reset clears the video mode without clearing CHR-RAM");
}

void pec9588_eeprom() {
    using namespace nespole::nes;
    const auto image = make_rom({.mapper = 164, .chr_size = 0, .flags = 2, .prg_ram = 0x35});
    Runner run(image.bytes);
    auto& cart = MapperBusTestAccess::cartridge(run.nes);
    const auto pins = [](Cartridge& c, std::uint8_t v) { c.write_cpu(0x5200, v, 0); };
    const auto send = [&](Cartridge& c, unsigned data, unsigned bits) {
        while (bits) {
            const auto bit = (data >> --bits) & 1;
            pins(c, 0x10 | bit);
            pins(c, 0x14 | bit);
        }
    };
    cart.write_cpu(0x67ff, 0x43, 0);
    require(run.cpu(0x7fff) == 0x43 && run.cpu(0x6000) == 0,
            "The 2 KiB PRG-RAM is mirrored and does not include the EEPROM");
    constexpr unsigned address = 0x1a5;
    send(cart, 0x800 | 0x180, 12);
    pins(cart, 0);
    send(cart, 0xa00 | address, 12);
    send(cart, 0xa6, 8);
    pins(cart, 0);
    send(cart, 0xc00 | address, 12);
    const auto state = run.save();
    const auto read_byte = [&](Cartridge& c) {
        unsigned data{};
        for (unsigned bit = 0; bit < 8; ++bit) {
            pins(c, 0x10);
            pins(c, 0x14);
            data = (data << 1) | !(c.peek_cpu(0x5500).value & 4);
        }
        return data;
    };
    require(cart.peek_cpu(0x5500).value == 4 && read_byte(cart) == 0xa6 && read_byte(cart) == 0xff,
            "93C66 reads the inverted serial output and increments its full 9-bit address");
    run.restore(state);
    require(read_byte(MapperBusTestAccess::cartridge(run.nes)) == 0xa6,
            "93C66 restores the in-flight serial transaction");
    Runner from_battery(image.bytes);
    require(from_battery.nes.load_battery_file(run.nes.save_battery_file()), "Reload the saved 93C66");
    auto& reloaded = MapperBusTestAccess::cartridge(from_battery.nes);
    send(reloaded, 0xc00 | address, 12);
    require(read_byte(reloaded) == 0xa6 && from_battery.cpu(0x7fff) == 0,
            "Only the EEPROM, not work RAM, persists in the battery file");

    auto legacy_image = make_rom({.mapper = 164, .chr_size = 0, .format = RomFormat::INes, .flags = 2});
    legacy_image.bytes[8] = 1;
    const auto add_trainer = [](RomImage& rom) {
        rom.bytes[6] |= 4;
        rom.bytes.insert(rom.bytes.begin() + RomHeader::header_size, RomHeader::trainer_size, 0xca);
        rom.bytes[RomHeader::header_size + RomHeader::trainer_size - 1] = 0xfe;
    };
    add_trainer(legacy_image);
    Runner legacy(legacy_image.bytes);
    auto& legacy_cart = MapperBusTestAccess::cartridge(legacy.nes);
    const auto legacy_battery = legacy.nes.save_battery_file();
    require(legacy.cpu(0x7000) == 0xca && legacy.cpu(0x71ff) == 0xfe && legacy.cpu(0x7200) == 0,
            "The legacy trainer seeds the mapper's work RAM at $7000-$71FF");
    legacy_cart.write_cpu(0x7000, 0x59, 0);
    require(legacy.cpu(0x7000) == 0x59 && legacy.nes.save_battery_file() == legacy_battery,
            "Battery-marked iNES PEC-9588 keeps declared WRAM writable and separate from the EEPROM");

    for (auto ram : {0x35u, 0x30u}) {
        auto trained = make_rom({.mapper = 164, .chr_size = 0, .flags = 2, .prg_ram = ram});
        add_trainer(trained);
        Runner run_trainer(trained.bytes);
        auto& trained_cart = MapperBusTestAccess::cartridge(run_trainer.nes);
        require(run_trainer.cpu(0x7000) == 0xca && run_trainer.cpu(0x71ff) == 0xfe,
                "NES 2.0 PEC-9588 loads the trainer with or without mapped WRAM");
        require(ram == 0x35 ? run_trainer.cpu(0x6000) == 0xca : trained_cart.peek_cpu(0x6000).mask == 0,
                "Trainer data follows mirrored WRAM and does not expose the EEPROM as CPU RAM");
    }
}

void waixing_fs305_banking(unsigned mapper) {
    using namespace nespole::nes;
    const bool has_chr_rom = mapper == 551;
    const auto image = make_rom({.mapper = mapper, .prg_size = 0x40000, .chr_size = has_chr_rom ? 0x8000u : 0,
                                 .prg_ram = has_chr_rom ? 7u : 9u});
    Runner run(image.bytes);
    auto& cart = MapperBusTestAccess::cartridge(run.nes);
    const auto write = [&](std::uint16_t a, std::uint8_t v) { cart.write_cpu(a, v, 0); };
    write(0x47ff, 0xff);
    require(run.cpu(0x8000) == 0 && run.cpu(0xc000) == 2 && !cart.peek_cpu(0x5800).mask,
            "Mode zero boots in NROM-256 and ignores undecoded writes and peripheral reads");
    write(0x4ff9, 0xf3);
    write(0x4802, 1);
    constexpr unsigned lower[]{20, 22, 22, 22};
    constexpr unsigned upper[]{22, 30, 22, 30};
    for (unsigned mode = 0; mode < 4; ++mode) {
        write(0x4800, mode * 2);
        require(run.cpu(0x8000) == lower[mode] && run.cpu(0xc000) == upper[mode],
                "$4800 selects each of the four PRG modes and $4802 selects the outer bank");
    }
    write(0x4801, 2);
    require(run.cpu(0xc000) == 28, "Mode 3 uses bit 0 of the inner bank in the upper PRG window");
    require(cart.nametable(0x2800) == (has_chr_rom ? 0x400u : 0), "Mode zero mirroring versus hardwired mirroring");
    write(0x4800, 7);
    require(cart.nametable(0x2800) == 0x400, "Mode bit 0 switches mirroring on FS305 only");
    write(0x6000, 0x41);
    write(0x4fff, 3);
    if (has_chr_rom) {
        cart.write_chr(0, 0xff);
        require(run.ppu(0) == 24 && run.cpu(0x6000) == 0x41, "551 banks read-only CHR but not PRG-RAM");
    } else {
        cart.write_chr(0, 0x84);
        require(run.cpu(0x6000) == 0 && run.ppu(0) == 0x84, "178 banks PRG-RAM but not CHR-RAM");
        write(0x6000, 0x74);
        write(0x4803, 0);
        require(run.cpu(0x6000) == 0x41, "Distinct PRG-RAM banks retain their contents");
        write(0x4803, 3);
        require(run.cpu(0x6000) == 0x74, "The external RAM bank remains writable");
    }
    const auto state = run.save();
    cart.reset();
    require(run.cpu(0xc000) == 2, "Reset restores the board menu bank");
    run.restore(state);
    require(run.save() == state && run.cpu(0xc000) == 28, "PRG and external bank selection round-trip");
}

void waixing_fs305_peripherals() {
    using namespace nespole::nes;
    const auto make_image = [](unsigned submapper) {
        return make_rom({.mapper = 178, .submapper = submapper, .chr_size = 0, .prg_ram = 7});
    };
    Runner sensor(make_image(1).bytes);
    auto& ir_cart = MapperBusTestAccess::cartridge(sensor.nes);
    auto* ir = dynamic_cast<WaixingInfraredSensor*>(sensor.nes.peripheral(PeripheralKind::Sensor));
    require(ir != nullptr && !sensor.nes.mapper_irq(), "178.1 exposes an initially idle IR sensor");
    ir->set_input(true);
    const auto ir_state = sensor.save();
    require(ir_cart.peek_cpu(0x5999).resolve(0xaa) == 0xab && sensor.nes.mapper_irq(),
            "A rising sensor input raises IRQ at power-on; peeking leaves it pending");
    require(ir_cart.read_cpu(0x5999).value == 1 && !sensor.nes.mapper_irq(), "Reading the sensor acknowledges IRQ");
    ir_cart.write_cpu(0x7000, 0, 0);
    ir->set_input(false);
    ir->set_input(true);
    require(!sensor.nes.mapper_irq(), "Bit 7 gates future infrared interrupts");
    sensor.restore(ir_state);
    require(sensor.save() == ir_state && sensor.nes.mapper_irq(), "IR level, enable and pending edge restore");

    Runner speech(make_image(2).bytes);
    auto& speech_cart = MapperBusTestAccess::cartridge(speech.nes);
    require(!speech.nes.peripheral(PeripheralKind::Sensor) && speech_cart.peek_cpu(0x5000).resolve(0x15) == 0x55,
            "178.2 drives only the speech ready bit and does not expose an IR sensor");
    for (auto nibble : {7, 1, 0, 15, 15, 0, 0, 14}) speech_cart.write_cpu(0x5800, 0x50 | nibble, 0);
    for (int n = 8; n < 32; ++n) speech_cart.write_cpu(0x5100, 0x50, 0);
    require(speech_cart.peek_cpu(0x5800).value == 0, "Speech ready deasserts when the nibble FIFO fills");
    const auto speech_state = speech.save();
    const auto play = [](Cartridge& c) {
        std::array<float, 4> samples{};
        for (unsigned n = 0; n < 896; ++n) {
            c.clock_m2(n);
            if (n % 224 == 223) samples[n / 224] = c.audio();
        }
        return samples;
    };
    const auto samples = play(speech_cart);
    require(samples[0] != 0 && speech_cart.peek_cpu(0x5000).value == 0x40, "LPC frame playback drains the FIFO");
    speech.restore(speech_state);
    auto& speech_restored = MapperBusTestAccess::cartridge(speech.nes);
    require(play(speech_restored) == samples, "Restored LPC playback produces the same PCM");
    speech_restored.write_cpu(0x5fff, 0, 0);
    require(speech_restored.audio() == 0 && speech_restored.peek_cpu(0x5000).value == 0x40,
            "Asserting speech reset discards queued data and silences the DAC");

    const auto lpc_repeat = [&](unsigned high) {
        nespole::nes::Cartridge c;
        std::string error;
        require(c.load(make_image(2).bytes, error), "Load an LPC mapper test cartridge");
        Bytes bits;
        const auto append = [&](unsigned value, unsigned width) {
            while (width) bits.push_back((value >> --width) & 1);
        };
        const auto header = [&](bool repeat, unsigned pitch) {
            append(14, 4);
            append(repeat, 1);
            append(pitch, 6);
        };
        const auto low_coefficients = [&] {
            append(23, 5); append(10, 5); append(8, 4); append(6, 4);
        };
        header(false, 1);
        low_coefficients();
        for (int i = 0; i < 3; ++i) append(high * 15, 4);
        for (int i = 0; i < 3; ++i) append(high * 7, 3);
        header(false, 0);
        low_coefficients();
        header(true, 1);
        bits.resize((bits.size() + 3) & ~std::size_t(3));
        for (std::size_t i = 0; i < bits.size(); i += 4)
            c.write_cpu(0x5000, 0x50 | bits[i] | (bits[i + 1] << 1) | (bits[i + 2] << 2) | (bits[i + 3] << 3), 0);
        std::array<float, 25> samples{};
        for (unsigned t = 0; t < 600 * 224; ++t) {
            c.clock_m2(t);
            if (t / 224 >= 575 && t % 224 == 223) samples[t / 224 - 575] = c.audio();
        }
        return samples;
    };
    require(lpc_repeat(0) != lpc_repeat(1), "A voiced repeat reuses K5-K10 across an intervening unvoiced frame");

    speech_restored.write_cpu(0x5000, 0x5f, 0);
    speech_restored.write_cpu(0x5000, 0x50, 0);
    for (unsigned t = 0; t < 224; ++t) speech_restored.clock_m2(t);
    for (auto nibble : {7, 1, 0}) speech_restored.write_cpu(0x5000, 0x50 | nibble, 0);
    require(play(speech_restored)[0] != 0, "The next LPC utterance begins without decoding padding after STOP");

    auto pad_image = make_image(3);
    pad_image.prg().back() = 0xb4;
    Runner solder_pad(pad_image.bytes);
    auto& pad_cart = MapperBusTestAccess::cartridge(solder_pad.nes);
    require(solder_pad.nes.dip_count() == 2 && solder_pad.nes.set_dip(3), "178.3 exposes two solder pad bits");
    pad_cart.write_cpu(0x6801, 1, 0);
    require(pad_cart.peek_cpu(0xffff).mask == 0xff &&
            MapperBusTestAccess::read(solder_pad.nes, 0xffff) == 0xb7,
            "Enabled solder pads override D0 and D1 while PRG-ROM still drives D2-D7");
    const auto pad_state = solder_pad.save();
    pad_cart.write_cpu(0x6801, 0, 0);
    require(solder_pad.cpu(0xc000) == 2, "Clearing the solder pad mode restores PRG-ROM");
    solder_pad.restore(pad_state);
    require(solder_pad.save() == pad_state, "The solder pad latch and configuration survive save/load");
}

void write_fixture(const fs::path& path, std::span<const std::uint8_t> bytes) {
    std::ofstream out(path, std::ios::binary);
    out.write(reinterpret_cast<const char*>(bytes.data()), bytes.size());
    out.close();
    require(bool(out), "Could not write synthetic result fixture");
}

void write_rom(const fs::path& path, const RomImage& image) { write_fixture(path, image.bytes); }

void aa6023_banking() {
    using nespole::nes::find_mapper;
    for (unsigned sub = 0; sub < 12; ++sub) {
        Mmc1Board cart({.mapper = 268, .submapper = sub, .prg_size = 0x100000,
                        .chr_size = 0, .prg_ram = 7, .chr_ram = 12});
        const auto base = sub & 1 ? 0x5000 : sub == 2 ? 0x7000 : 0x6000;
        for (auto wrong : {0x5000, 0x6000, 0x7000}) {
            if (wrong != base) cart.write(wrong, 0x41);
        }
        require(cart.peek_cpu(0x8000).value == 0, "AA6023 rejects writes to the wrong register page");
        cart.write(base + 0xff8, 0x41);
        require(cart.peek_cpu(0x8000).value == 16, "AA6023 decodes mirrored register 0 and PRG A17");
        cart.write(base + 3, 0x80);
        cart.write(base, 0x42);
        require(cart.peek_cpu(0x8000).value == 16, "AA6023 MMC3 lock blocks register 0");
        cart.reset();
        require(cart.peek_cpu(0x8000).value == 0, "AA6023 reset clears the lock and outer bank");
        cart.write(base, 0x40);
        cart.write(base + 1, sub / 2 == 1 ? 0x80 : 0x82);
        cart.write(base + 3, 0x98);
        require(cart.peek_cpu(0x8000).value == 8 && cart.peek_cpu(0xe000).value == 11,
                "AA6023B reverses and relocates the 32 KiB GNROM mode bit");
        cart.write(base + 3, 0x1a);
        cart.write(base + 1, sub / 2 == 1 ? 0x90 : 0x80);
        require(cart.peek_cpu(0x8000).value == 10 && cart.peek_cpu(0xe000).value == 11,
                "AA6023 ignores lock in GNROM and mirrors the selected 16 KiB pair");
    }
    require(!find_mapper({268, 12}) && !find_mapper({224, 1}), "Unlisted AA6023 submappers stay unsupported");

    Mmc1Board cart({.mapper = 224, .prg_size = 0x100000, .chr_size = 0x40000, .prg_ram = 7, .chr_ram = 7});
    cart.write(0xa001, 0);
    cart.write(0x5000, 0x44);
    require(cart.peek_cpu(0x8000).value == 64 && !cart.peek_cpu(0x5000).mask,
            "KT-008 outer latch is write-only and independent of MMC3 WRAM enable");
    cart.write(0x5001, 0x60);
    cart.write(0x8000, 6);
    cart.write(0x8001, 0xc3);
    require(cart.peek_cpu(0x8000).value == 0x43, "AA6023 forwards high bits of the inner PRG register");
    cart.write(0x5001, 0);
    cart.write(0x8000, 0);
    cart.write(0x8001, 5);
    cart.write(0x5004, 5);
    cart.write_chr(0x400, 0x39);
    require(cart.read_chr(0x400) == 0x39, "AA6023 selects RAM for the matching MMC3 CHR bank pair");
    cart.write(0x5004, 4);
    require(cart.read_chr(0x400) == 5, "AA6023 returns to ROM when mixed CHR is disabled");
    cart.write(0xa001, 0x80);
    cart.write(0x5003, 0x20);
    cart.write(0x7123, 0x49);
    require(cart.peek_cpu(0x5123).value == 0x49, "AA6023 can expose the upper RAM page at $5000");

    const auto pulse = [&] {
        cart.a12(false);
        for (int i = 0; i < 3; ++i) cart.clock_m2(++cart.cycle);
        cart.a12(true);
    };
    cart.write(0xc000, 0); cart.write(0xe001, 0);
    pulse();
    require(!cart.irq(), "AA6023 shares NEC MMC3 zero-counter behavior");
    cart.write(0xc000, 1); cart.write(0xc001, 0);
    pulse();
    require(!cart.irq(), "AA6023 reloads without an early IRQ");
    pulse();
    require(cart.irq(), "AA6023 uses the shared qualified MMC3 A12 IRQ");
}

void aa6023_chr_wiring() {
    Mmc1Board cart({.mapper = 268, .submapper = 8, .prg_size = 0x100000, .chr_size = 0, .chr_ram = 12});
    cart.write_chr(0, 0x24);
    cart.write(0x6000, 0x10);
    cart.write_chr(0, 0x35);
    require(cart.read_chr(0) == 0x24, "SMD72A CHR write protection preserves readable data");
    cart.write(0x6000, 0);
    cart.write_chr(0, 0x46);
    require(cart.read_chr(0) == 0x46, "SMD72A can re-enable CHR writes");

    Mmc1Board single({.mapper = 268, .submapper = 11});
    single.write(0x5000, 0x10);
    require(single.nametable(0x2000) == 0x400, "SMD172C-L1 can select the upper CIRAM page");
    single.write(0xa000, 0);
    single.write(0x5000, 0x20);
    require(single.nametable(0x2000) == 0 && single.nametable(0x2400) == 0x400,
            "SMD172C-L1 can restore MMC3-controlled mirroring");

    Mmc1Board dual({.mapper = 268, .submapper = 6, .prg_size = 0x80000, .chr_size = 0, .chr_ram = 11});
    dual.write(0x8000, 0); dual.write(0x8001, 0x80);
    require(dual.peek_cpu(0x8000).value == 32, "J-852C uses MMC3 CHR A17 to choose the second PRG chip");
    dual.write(0x6000, 0x80);
    require(dual.peek_cpu(0x8000).value == 0, "J-852C can override the chip selection");

    Runner run(make_rom({.mapper = 268, .submapper = 1, .prg_size = 0x100000}).bytes);
    auto& board = nespole::nes::MapperBusTestAccess::cartridge(run.nes);
    board.write_cpu(0x5000, 0x44, 0);
    board.write_cpu(0x8000, 6, 0);
    board.write_cpu(0x8001, 5, 0);
    const auto state = run.save();
    run.nes.reset();
    require(run.cpu(0x8000) == 0, "AA6023 reset removes both outer and inner banking");
    run.restore(state);
    require(run.cpu(0x8000) == 69, "AA6023 restores the outer latch together with the MMC3 registers");
}

void aa6023_mega_unrom() {
    Mmc1Board cart({.mapper = 268, .prg_size = 0x100000, .chr_size = 0x40000});
    cart.write(0x6005, 0x10);
    cart.write(0x8000, 0);
    cart.write(0x8001, 0x40);
    require(cart.peek_cpu(0x8000).value == 0x20, "AA6023 mega-UNROM routes CHR A16 to PRG A18");
    cart.write(0x6000, 0x88);
    require(cart.read_chr(0) == 0xc0 && cart.peek_cpu(0x8000).value == 0x60,
            "AA6023 mega-UNROM routes alternate CHR A17 to PRG A19");
    cart.write(0x8001, 0xc0);
    cart.write(0x6000, 0x80);
    require(cart.read_chr(0) == 0x40 && cart.peek_cpu(0x8000).value == 0x20,
            "AA6023 mega-UNROM ignores MMC3 CHR A17 when the alternate source is selected");
    cart.write(0x6000, 0);
    require(cart.peek_cpu(0x8000).value == 0x60, "AA6023 mega-UNROM can restore MMC3 CHR A17");
}

void smd172b_banking() {
    using nespole::nes::MapperBusTestAccess;
    for (const auto sub : {1u, 2u}) {
        const auto image = make_rom({.mapper = 446, .submapper = sub, .prg_size = 0x80000,
                                     .chr_size = 0, .prg_ram = 7, .chr_ram = 12});
        Runner run(image.bytes);
        auto& cart = MapperBusTestAccess::cartridge(run.nes);
        const auto write = [&](unsigned a, unsigned v) { cart.write_cpu(a, v, 0); };
        require(run.cpu(0xe000) == 63, "SMD172B starts in the supervisor window");
        write(0x5001, 0x15);
        write(0x5003, sub == 1 ? 0xf0 : 0x0f);
        write(0x5004, 0x31);
        write(0x5005, 4);
        write(0x5006, 8);
        write(0x5000, 0x81);
        write(0x5001, 0x20);
        write(0x8000, 6); write(0x8001, 2);
        require(run.cpu(0x8000) == 0x12 && run.cpu(0xe000) == 0x1f,
                "SMD172B merges the correct mask polarity with MMC3 PRG and locks writes");
        require(!run.nes.debug_write(MemorySpace::Ppu, 0, 0x42), "SMD172B supervisor protects CHR RAM in game mode");
        write(0xc000, 1); write(0xc001, 0); write(0xe001, 0);
        const auto state = run.save();
        run.nes.reset();
        require(run.cpu(0xe000) == 63, "SMD172B warm reset unlocks the supervisor");
        run.restore(state);
        require(run.cpu(0x8000) == 0x12 && !run.nes.debug_write(MemorySpace::Ppu, 0, 0x42),
                "SMD172B state restores the supervisor and active MMC3 chip state");
    }
    Mmc1Board skrom({.mapper = 446, .prg_size = 0x80000});
    skrom.write(0x5003, 0xe0);
    skrom.write(0x5000, 0x81);
    skrom.serial(0xe000, 3);
    require(skrom.peek_cpu(0x8000).value == 6 && skrom.peek_cpu(0xe000).value == 31,
            "SMD172B submapper 0 selects serial SKROM, not MMC3");
    Mmc1Board h3001({.mapper = 446, .submapper = 3, .prg_size = 0x80000});
    require(h3001.peek_cpu(0xe000).value == 31, "SMD172B submapper 3 uses a smaller supervisor window");
    h3001.write(0x5000, 0x81);
    h3001.write(0x9005, 0); h3001.write(0x9006, 2); h3001.write(0x9004, 0); h3001.write(0x9003, 0x80);
    h3001.clock_m2(1);
    require(!h3001.irq(), "SMD172B H3001 counts M2 and does not fire early");
    h3001.clock_m2(2);
    require(h3001.irq(), "SMD172B submapper 3 delegates IRQ to H3001");

    using namespace nespole::nes;
    RomHeader header{.format = RomFormat::Nes2, .mapper = 446, .submapper = 1, .prg_rom_size = 0x4000000};
    std::string error;
    auto board = create_mapper(header, error);
    require(bool(board), error);
    CartridgeMemory memory;
    board->write_memory_register(0x5002, 0x1a, 0, memory);
    board->write_memory_register(0x5001, 0x21, 0, memory);
    board->write_memory_register(0x5003, 0xf0, 0, memory);
    board->write_memory_register(0x5000, 0x81, 0, memory);
    board->write_memory_register(0x8000, 6, 0, memory);
    board->write_memory_register(0x8001, 7, 0, memory);
    require(board->prg_index(0x8000) == 0x344e000, "SMD172B preserves the upper PRG bank byte above 32 MiB");
}

void smd172b_surom() {
    for (const auto sub : {1u, 2u}) {
        Mmc1Board cart({.mapper = 446, .submapper = sub, .prg_size = 0x100000,
                        .chr_size = 0, .prg_ram = 7, .chr_ram = 12});
        cart.write(0x5001, 0x40);
        cart.write(0x5003, sub == 1 ? 0xc0 : 0x3f);
        cart.write(0x5000, 0x87);
        require(cart.peek_cpu(0x8000).value == 64 && cart.peek_cpu(0xe000).value == 95,
                "SMD172B SUROM starts with both PRG windows in the lower 256 KiB half");
        cart.serial(0xa000, 0x10);
        require(cart.peek_cpu(0x8000).value == 96 && cart.peek_cpu(0xe000).value == 127,
                "SMD172B SUROM switches both PRG windows to the upper 256 KiB half");
    }
}

void smd172b_mapper189() {
    for (const auto sub : {1u, 2u}) {
        Mmc1Board cart({.mapper = 446, .submapper = sub, .prg_size = 0x80000,
                        .chr_size = 0, .chr_ram = 12});
        cart.write(0x5003, sub == 1 ? 0xf0 : 0x0f);
        cart.write(0x5000, 0x8f);
        cart.write(0x4032, 0x30);
        require(cart.peek_cpu(0x8000).value == 0, "SMD172B mapper 189 rejects writes outside the register decode");
        cart.write(0x4132, 0x10);
        require(cart.peek_cpu(0x8000).value == 4 && cart.peek_cpu(0xe000).value == 7,
                "SMD172B mapper 189 selects the original board's 32 KiB bank from the write data");
        cart.write(0x4132, 0x30);
        require(cart.peek_cpu(0x8000).value == 12, "SMD172B mapper 189 uses both original board bank bits");
        cart.write(0x6002, 0);
        require(cart.peek_cpu(0x8000).value == 8, "SMD172B mapper 189 retains the address-selected RAM-page bank");
    }
}

void require_state_round_trip(Mmc1Board& cart, std::uint16_t latch, std::uint16_t other, const char* name) {
    using namespace nespole::nes;
    cart.write(latch, 0);
    const auto prg = cart.peek_cpu(0xc000).value;
    const auto chr = cart.read_chr(0);
    const auto table = cart.nametable(0x2400);
    Bytes saved;
    StateArchive writer{&saved};
    writer.cartridge(cart, StateArchive::Layout::Controls);
    cart.write(other, 0);
    StateArchive reader{nullptr, saved};
    reader.cartridge(cart, StateArchive::Layout::Controls);
    require(reader.valid && cart.peek_cpu(0xc000).value == prg && cart.read_chr(0) == chr &&
            cart.nametable(0x2400) == table, name);
}

void super_game_mega() {
    using namespace nespole::nes;
    Mmc1Board cart({.mapper = 124, .prg_size = 0x390000, .chr_size = 0x200000});
    const auto cpu = [&](std::uint16_t a) { return cart.peek_cpu(a).value; };
    require(cpu(0x5000) == 0xc2 && cpu(0x8000) == 0xc4 && cpu(0xe000) == 0xc7 &&
            cart.peek_cpu(0x4ffe).mask == 0 && cart.nametable(0x2400) == 0x400,
            "124 powers on in the control EPROM with UNROM mirroring");
    require(cart.dip_count() == 7 && cart.set_dip(0x25) && cpu(0x4f4f) == 0xda, "124 active-low DIP lines");
    cart.set_arcade_input(nespole::ArcadeCoin1);
    require(cpu(0x4fff) == 0x5a, "124 active-low coin line");
    cart.write(0x5010, 1);
    require(cart.console_audio_enabled(), "124 mirrored speaker enable");

    cart.write(0x6000, 0x5a);
    cart.write_chr(0x1000, 0x24);
    require(cpu(0x6000) == 0x5a && cart.read_chr(0x1000) == 0x24, "124 boot WRAM and CHR RAM");
    cart.write(0x5023, 0xa4);
    require(cpu(0x8000) == 0xc4, "124 ignores the unmapped supervisor register");
    cart.write(0x5021, 0xa5);
    cart.write(0x8000, 3);
    require(cpu(0x5000) == 0xc2 && cpu(0x6000) == 0xc3 &&
            cpu(0x8000) == 86 && cpu(0xc000) == 94, "124 control windows and UNROM game banking");
    cart.write(0x5002, 0x10);
    cart.write(0x8000, 0x15);
    require(cpu(0x8000) == 84 && cpu(0xe000) == 87 && cart.nametable(0x2000) == 0x400,
            "124 AMROM sources PRG A17 from its data latch and selects a nametable");
    cart.write(0x5002, 0x20);
    cart.write(0xe000, 0x80);
    cart.serial(0xe000, 2);
    require(cpu(0x8000) == 84 && cpu(0xc000) == 94, "124 MMC1 serial data reaches both PRG windows");

    cart.write(0x5001, 0xc4);
    cart.write(0x5002, 0x73);
    cart.write(0x8000, 0);
    cart.write(0x8001, 0x22);
    cart.write(0x8000, 6);
    cart.write(0x8001, 0x15);
    cart.write(0xa000, 0);
    require(cpu(0x8000) == 85 && cpu(0xe000) == 95 && cart.read_chr(0) == 0xa2 &&
            cart.nametable(0x2400) == 0x400, "124 MMC3 banking and mirroring");
    cart.write_chr(0, 0x99);
    require(cart.read_chr(0) == 0xa2, "124 CHR ROM is read-only");
    cart.write(0xa001, 0xc0);
    cart.write(0x6000, 0x71);
    require(cpu(0x6000) == 0x5a, "124 MMC3 write-protects WRAM");
    cart.write(0xa001, 0);
    require(cart.peek_cpu(0x6000).mask == 0, "124 MMC3 disables WRAM");
    cart.write(0xc000, 0);
    cart.write(0xe001, 0);
    cart.write(0x5002, 0x63);
    cart.a12(false);
    for (unsigned i = 0; i < 3; ++i) cart.clock_m2(i);
    cart.a12(true);
    require(!cart.irq(), "124 does not route the MMC3 IRQ in MMC1 mode");
    cart.write(0x5002, 0x73);
    require(cart.irq(), "124 routes the pending MMC3 IRQ after switching modes");

    Bytes saved;
    StateArchive writer{&saved};
    writer.cartridge(cart, StateArchive::Layout::Controls);
    cart.reset();
    require(cpu(0x8000) == 0xc4 && cart.read_chr(0x1000) == 0x24 && !cart.console_audio_enabled(),
            "124 resets to the control EPROM, with retained RAM and muted speaker");
    StateArchive reader{nullptr, saved};
    reader.cartridge(cart, StateArchive::Layout::Controls);
    require(reader.valid && cpu(0x8000) == 85 && cart.read_chr(0) == 0xa2 && cart.console_audio_enabled(),
            "124 state restores the supervisor and MMC3 registers");
}

void super_game_mega_supervisor_ram() {
    auto image = make_rom({.mapper = 124, .prg_size = 0x390000, .chr_size = 0x200000});
    Program program;
    program.store(0x0200, 0x55);
    program.store(0x0a00, 3);
    program.insert(program.end(), {0xee, 0x00, 0x0a});
    program.load(0x0200);
    program.insert(program.end(), {0x85, 0x00});
    program.load(0x0a00);
    program.insert(program.end(), {0x85, 0x01});
    const auto loop = std::uint8_t(program.size());
    program.insert(program.end(), {0x4c, loop, 0xe1});
    boot(image, program);

    Runner run(image.bytes);
    run.cycles(100);
    require(run.cpu(0) == 0x55 && run.cpu(1) == 4,
            "124 supervisor credit updates at $0A00 do not overwrite game RAM at $0200");
    const auto saved = run.save();
    require(run.nes.debug_write(MemorySpace::Cpu, 0x0a00, 0x11) && run.cpu(0x0a00) == 0x11 &&
            !run.nes.debug_write(MemorySpace::Cpu, 0x1a00, 0x99) && run.cpu(0x0200) == 0x55,
            "124 debug CPU accesses match the supervisor RAM decode");
    run.restore(saved);
    require(run.cpu(0x0200) == 0x55 && run.cpu(0x0a00) == 4,
            "124 saves and restores the two distinct RAM windows");

    Runner nrom(make_rom({.mapper = 0}).bytes);
    require(nrom.nes.debug_write(MemorySpace::Cpu, 0x0a00, 0x23) && nrom.cpu(0x0200) == 0x23,
            "Normal NES boards still mirror internal RAM");
}

void double_dragon_ii_pirate() {
    Mmc1Board cart({.mapper = 127, .prg_size = 0x20000, .chr_size = 0x20000});
    require(cart.peek_cpu(0x8000).value == 15 && cart.peek_cpu(0xe000).value == 15 &&
            cart.peek_cpu(0x7fff).mask == 0, "127 power-on PRG and open bus");
    cart.write(0x9f8c, 0x35);
    cart.write(0xfa83, 0x21);
    cart.write(0xee95, 0xe4);
    cart.write(0x8022, 0x1a);
    require(cart.peek_cpu(0x8000).value == 5 && cart.peek_cpu(0xe000).value == 13 &&
            cart.read_chr(0x400) == 0x64 && cart.read_chr(0x1800) == 0x1a, "127 mirrored PRG and CHR registers");
    cart.write(0x8051, 1);
    cart.write(0x8f53, 1);
    require(cart.nametable(0x2000) == 0 && cart.nametable(0x2400) == 0x400 &&
            cart.nametable(0x2800) == 0 && cart.nametable(0x2c00) == 0x400, "127 nametables have independent CIRAM selects");
    cart.write(0xc0b2, 0xff);
    for (unsigned i = 0; i < 255; ++i) cart.clock_m2(i);
    require(!cart.irq(), "127 IRQ does not fire before 256 clocks");
    cart.clock_m2(255);
    require(cart.irq(), "127 emits an IRQ on counter wrap");
    cart.write(0xf047, 0);
    require(!cart.irq(), "127 disables and acknowledges IRQ");
    Bytes saved;
    nespole::nes::StateArchive writer{&saved};
    writer.cartridge(cart, nespole::nes::StateArchive::Layout::Controls);
    cart.write(0x8051, 0);
    cart.write(0x8000, 0);
    nespole::nes::StateArchive reader{nullptr, saved};
    reader.cartridge(cart, nespole::nes::StateArchive::Layout::Controls);
    require(reader.valid && cart.nametable(0x2400) == 0x400 && cart.peek_cpu(0x8000).value == 5,
            "127 state restores decoded registers");
}

void shiko_game_syu() {
    Mmc1Board cart({.mapper = 170, .flags = 1, .prg_ram = 7});
    require(cart.peek_cpu(0x8000).value == 0 && cart.peek_cpu(0xe000).value == 3 &&
            cart.nametable(0x2400) == 0x400, "170 fixed NROM and header mirroring");
    cart.write(0x6502, 0x40);
    cart.write(0x7001, 0);
    require(cart.peek_cpu(0x7001).mask == 0x80 && cart.read_cpu(0x7001, 0x35).resolve(0x35) == 0xb5 &&
            cart.read_cpu(0x7777).value == 0x80, "170 drives only D7 from latched D6 at either read address");
    require(cart.peek_cpu(0x6502).mask == 0 && cart.peek_cpu(0x7000).mask == 0 &&
            cart.peek_cpu(0x7776).mask == 0, "170 nearby addresses and write-only registers float");
    cart.write(0x7000, 0x80);
    require(cart.peek_cpu(0x7777).resolve(0xff) == 0x7f, "170 ignores input D7 and masks open-bus D7");
}

void studybox_bios() {
    Mmc1Board cart({.mapper = 186, .prg_size = 0x40000, .chr_size = 0, .format = RomFormat::INes});
    require(cart.peek_cpu(0x8000).value == 0 && cart.peek_cpu(0xc000).value == 0 &&
            cart.nametable(0x2c00) == 0xc00, "186 BIOS boot banks and four-screen nametables");
    cart.write(0x4201, 0xf5);
    cart.write(0x4301, 0x01);
    require(cart.peek_cpu(0x8000).value == 10 && cart.peek_cpu(0xc000).value == 0 &&
            cart.peek_cpu(0x4301).mask == 0, "186 ROM register decode and fixed upper BIOS bank");
    cart.write(0x4400, 0x55);
    cart.write(0x6000, 0xa0);
    require(cart.peek_cpu(0x5400).value == 0x55, "186 fixed RAM A window aliases page zero");
    cart.write(0x4200, 0x82);
    cart.write(0x5400, 0x65);
    cart.write(0x6000, 0xa2);
    require(cart.peek_cpu(0x4400).value == 0x55, "186 fixed window is unaffected by the RAM page latch");
    cart.write(0x4200, 0);
    require(cart.peek_cpu(0x5400).value == 0x55 && cart.peek_cpu(0x6000).value == 0xa0,
            "186 RAM A and B have independent window offsets");
    cart.write(0x4200, 0x82);
    require(cart.peek_cpu(0x5400).value == 0x65 && cart.peek_cpu(0x6000).value == 0xa2 &&
            cart.peek_cpu(0x4200).value == 0 && cart.peek_cpu(0x4202).value == 0x40, "186 RAM pages and idle tape status");
    cart.write_chr(0x1fff, 0x52);
    require(cart.read_chr(0x1fff) == 0x52, "186 has fixed CHR RAM");
}

void multicart_202_203() {
    Mmc1Board address({.mapper = 202, .prg_size = 0x20000, .chr_size = 0x10000});
    address.write(0xc00a, 0xff);
    require(address.peek_cpu(0x8000).value == 10 && address.peek_cpu(0xc000).value == 10 &&
            address.read_chr(0) == 40 && address.nametable(0x2400) == 0x400,
            "202 A3 without A0 duplicates the selected PRG bank");
    address.write(0xc00b, 0x00);
    require(address.peek_cpu(0x8000).value == 8 && address.peek_cpu(0xc000).value == 10 &&
            address.read_chr(0) == 40 && address.nametable(0x2400) == 0,
            "202 A0+A3 gives CPU A14 control of the PRG pair without changing CHR A13");
    require_state_round_trip(address, 0x800f, 0x8000, "202 state restores the latch");

    Mmc1Board data({.mapper = 203, .prg_size = 0x10000, .chr_size = 0x8000, .flags = 1});
    data.write(0xffff, 0xcb);
    require(data.peek_cpu(0x8000).value == 4 && data.peek_cpu(0xc000).value == 4 &&
            data.read_chr(0) == 24 && data.nametable(0x2400) == 0x400 &&
            data.peek_cpu(0x6000).mask == 0, "203 takes PRG and CHR banks from data and retains header mirroring");
}

void own_latch_boots() {
    using namespace nespole::nes;
    const auto silence_hash = [](std::size_t samples) {
        auto hash = Trace{}.audio_hash;
        for (std::size_t byte = 0; byte < samples * sizeof(float); ++byte) hash *= 1099511628211ull;
        return hash;
    };
    for (const auto spec : {RomSpec{.mapper = 124, .prg_size = 0x390000, .chr_size = 0x200000},
                            RomSpec{.mapper = 127, .prg_size = 0x20000, .chr_size = 0x20000},
                            RomSpec{.mapper = 170}, RomSpec{.mapper = 186, .prg_size = 0x40000, .chr_size = 0},
                            RomSpec{.mapper = 202, .prg_size = 0x20000, .chr_size = 0x10000},
                            RomSpec{.mapper = 203, .prg_size = 0x10000, .chr_size = 0x8000}}) {
        auto image = make_rom(spec);
        Program program;
        std::uint16_t read = 0x8000;
        unsigned expected = 0;
        switch (spec.mapper) {
        case 124:
            program.store(0x4011, 0x7f);
            program.insert(program.end(), {0xa2, 0x40, 0xca, 0xd0, 0xfd});
            program.store(0x5000, 1);
            read = 0x4fff;
            expected = 0x7f;
            break;
        case 127: program.store(0x8000, 3); expected = 3; break;
        case 170: program.store(0x6502, 0x40); read = 0x7001; expected = 0xf0; break;
        case 186: program.store(0x4201, 2); expected = 4; break;
        case 202: program.store(0x800b, 0); expected = 8; break;
        case 203: program.store(0x8000, 8); expected = 4; break;
        }
        program.load(read);
        program.insert(program.end(), {0x85, 0x00, 0x4c, std::uint8_t(0x100 + program.size() + 2), 0xe1});

        const auto install = [&](std::size_t offset) {
            auto bank = image.prg().subspan(offset, 0x2000);
            std::copy(program.begin(), program.end(), bank.begin() + 0x100);
            bank[0x1ffc] = 0;
            bank[0x1ffd] = 0xe1;
        };
        if (spec.mapper == 186) install(0x2000);
        else if (spec.mapper == 202 || spec.mapper == 203)
            for (std::size_t offset = 0x2000; offset < spec.prg_size; offset += 0x4000) install(offset);
        else boot(image, program);

        Runner run(image.bytes);
        if (spec.mapper == 124) {
            run.nes.set_arcade_input(nespole::ArcadeCoin1);
            const auto muted = run.cycles(200);
            require(muted.samples && muted.audio_hash == silence_hash(muted.samples),
                    "124 mutes actual APU samples before the speaker is enabled");
        }
        const auto trace = run.cycles(600);
        require(run.cpu(0) == expected, "Synthetic latch ROM boots and observes its mapper register on the CPU bus");
        if (spec.mapper == 124)
            require(trace.samples && trace.audio_hash != silence_hash(trace.samples),
                    "124 un-mutes APU output after the supervisor write");
    }
}

void address_latch_201_217() {
    Mmc1Board m201({.mapper = 201, .prg_size = 0x40000, .chr_size = 0x40000});
    require(m201.peek_cpu(0x8000).value == 0 && m201.read_chr(0) == 0, "201 powers on in bank 0");
    m201.write(0x8005, 0xff);
    require(m201.peek_cpu(0x8000).value == 20 && m201.peek_cpu(0xe000).value == 23 && m201.read_chr(0) == 40,
            "201 address A0-A7 selects the 32 KiB PRG and 8 KiB CHR bank; data is ignored");
    require(m201.peek_cpu(0x6000).mask == 0, "201 has no work RAM");
    require_state_round_trip(m201, 0x8003, 0x8001, "201 state restores the latch");
    m201.reset();
    require(m201.peek_cpu(0x8000).value == 0 && m201.read_chr(0) == 0, "201 reset returns to the menu");

    Mmc1Board m217({.mapper = 217, .prg_size = 0x40000, .chr_size = 0x40000});
    m217.write(0xc00e, 0);
    require(m217.peek_cpu(0x8000).value == 12 && m217.read_chr(0x400) == 0x71,
            "217 PRG uses A2-A3 and CHR uses A0-A2");
    require_state_round_trip(m217, 0x8005, 0x8002, "217 state restores the latch");
    m217.reset();
    require(m217.peek_cpu(0x8000).value == 0 && m217.read_chr(0) == 0, "217 reset returns to the menu");
}

void address_latch_204() {
    Mmc1Board cart({.mapper = 204, .prg_size = 0x20000, .chr_size = 0x10000});
    require(cart.nametable(0x2400) == 0x400, "204 powers on vertical");
    cart.write(0x8005, 0);
    require(cart.peek_cpu(0x8000).value == 10 && cart.peek_cpu(0xc000).value == 10 && cart.read_chr(0) == 40,
            "204 mirrors one 16 KiB bank and its CHR bank for games 0-5");
    cart.write(0x8016, 0);
    require(cart.peek_cpu(0x8000).value == 12 && cart.peek_cpu(0xc000).value == 14 && cart.read_chr(0) == 48 &&
            cart.nametable(0x2400) == 0 && cart.nametable(0x2800) == 0x400,
            "204 slot 6/7 is one 32 KiB game; A4 selects horizontal mirroring");
    cart.write(0x8017, 0);
    require(cart.peek_cpu(0x8000).value == 12 && cart.read_chr(0) == 48, "204 slot 7 aliases slot 6");
    require_state_round_trip(cart, 0x8013, 0x8000, "204 state restores the latch");
    cart.write(0x8003, 0);
    cart.reset();
    require(cart.peek_cpu(0x8000).value == 6, "204 keeps its latch across reset");
}

void address_latch_212() {
    Mmc1Board cart({.mapper = 212, .prg_size = 0x20000, .chr_size = 0x10000});
    require(cart.dip_count() == 4, "212 exposes the four menu solder pads");
    cart.write(0x800d, 0);
    require(cart.peek_cpu(0x8000).value == 10 && cart.peek_cpu(0xc000).value == 10 && cart.read_chr(0) == 40 &&
            cart.nametable(0x2400) == 0 && cart.nametable(0x2800) == 0x400,
            "212 NROM-128 mode mirrors a 16 KiB bank; A3 selects horizontal mirroring");
    cart.write(0xc006, 0);
    require(cart.peek_cpu(0x8000).value == 12 && cart.peek_cpu(0xc000).value == 14 && cart.read_chr(0) == 48 &&
            cart.nametable(0x2400) == 0x400, "212 A14 selects a 32 KiB bank from A1-A2");
    require(cart.set_dip(5), "212 accepts a pad value");
    const auto low = cart.read_cpu(0x6000);
    const auto high = cart.read_cpu(0x7ff0);
    require(low.value == 0x85 && low.mask == 0x8f && high.value == 0x05 && high.mask == 0x8f,
            "212 $6000-$7FFF drives D7 = !A4 and the pads on D0-D3");
    require(!cart.set_dip(16), "212 has four pads");
    require_state_round_trip(cart, 0x8009, 0xc002, "212 state restores the latch");
}

void address_latch_214() {
    Mmc1Board cart({.mapper = 214, .prg_size = 0x10000, .chr_size = 0x8000, .flags = 1});
    cart.write(0x800e, 0);
    require(cart.peek_cpu(0x8000).value == 6 && cart.peek_cpu(0xc000).value == 6 && cart.read_chr(0) == 16 &&
            cart.nametable(0x2400) == 0x400, "214 A2-A3 mirror a 16 KiB bank, A0-A1 select CHR, header mirroring");
    require_state_round_trip(cart, 0x8009, 0x8000, "214 state restores the latch");
}

void address_latch_225() {
    Mmc1Board cart({.mapper = 225, .prg_size = 0x200000, .chr_size = 0x100000});
    cart.write(0x9045, 0);
    require(cart.peek_cpu(0x8000).value == 2 && cart.peek_cpu(0xc000).value == 2 && cart.read_chr(0) == 40 &&
            cart.nametable(0x2400) == 0x400, "225 A12 mirrors the 16 KiB bank from A6-A11");
    cart.write(0xe0c3, 0);
    require(cart.peek_cpu(0x8000).value == 132 && cart.peek_cpu(0xc000).value == 134 && cart.read_chr(0) == 0x18 &&
            cart.nametable(0x2400) == 0 && cart.nametable(0x2800) == 0x400,
            "225 A14 is the high PRG/CHR bit, A12 clear selects 32 KiB, A13 selects horizontal");
    cart.write(0x5801, 0xab);
    cart.write(0x5ffe, 0x37);
    cart.write(0x5000, 0xff);
    require(cart.peek_cpu(0x5801).value == 0x0b && cart.peek_cpu(0x5805).value == 0x0b &&
            cart.peek_cpu(0x5802).value == 0x07 && cart.peek_cpu(0x5801).mask == 0x0f &&
            cart.peek_cpu(0x5000).mask == 0 && cart.peek_cpu(0x5800).value == 0,
            "225 4-bit RAM sits at $5800-$5FFF, mirrored every 4 bytes");
    require_state_round_trip(cart, 0xd001, 0x8000, "225 state restores the latch");
    cart.reset();
    require(cart.peek_cpu(0x8000).value == 0 && cart.read_chr(0) == 0 && cart.peek_cpu(0x5801).value == 0x0b,
            "225 reset returns to the menu and keeps its RAM");
}

void bmc_outer_latch_336() {
    Mmc1Board m0({.mapper = 336, .submapper = 0, .prg_size = 0x100000, .chr_size = 0});
    require(m0.peek_cpu(0x8000).value == 0 && m0.peek_cpu(0xc000).value == 14 && m0.nametable(0x2400) == 0x400 &&
            m0.peek_cpu(0x6000).mask == 0, "336.0 powers on in UNROM bank 0/7, vertical, no work RAM");
    m0.write(0x8000, 0x15);
    require(m0.peek_cpu(0x8000).value == 42 && m0.peek_cpu(0xc000).value == 46 && m0.nametable(0x2400) == 0x400,
            "336.0 selects 128 KiB outer bank and 16 KiB inner bank");
    m0.write(0xc000, 0x23);
    require(m0.peek_cpu(0x8000).value == 70 && m0.peek_cpu(0xc000).value == 78 &&
            m0.nametable(0x2400) == 0 && m0.nametable(0x2800) == 0x400,
            "336.0 D5 selects outer bit 2 and horizontal mirroring");
    m0.write_chr(0, 0x5a);
    require(m0.read_chr(0) == 0x5a, "336 uses unbanked writable CHR-RAM");
    {
        using namespace nespole::nes;
        Bytes saved;
        StateArchive writer{&saved};
        writer.cartridge(m0, StateArchive::Layout::Controls);
        m0.write(0x8000, 0x00);
        StateArchive reader{nullptr, saved};
        reader.cartridge(m0, StateArchive::Layout::Controls);
        require(reader.valid && m0.peek_cpu(0x8000).value == 70 && m0.peek_cpu(0xc000).value == 78 &&
                m0.nametable(0x2400) == 0, "336.0 state restores the latch");
    }
    m0.reset();
    require(m0.peek_cpu(0x8000).value == 0 && m0.peek_cpu(0xc000).value == 14, "336 reset returns to the menu");

    auto sub1_rom = make_rom({.mapper = 336, .submapper = 1, .prg_size = 0x100000, .chr_size = 0});
    sub1_rom.prg()[0x0001] = 0x0a;
    sub1_rom.prg()[0x0002] = 0x20;
    sub1_rom.prg()[0x28003] = 0x05;
    nespole::nes::Cartridge m1;
    std::string error;
    require(m1.load(sub1_rom.bytes, error), error);
    m1.write_cpu(0x8001, 0x07, 0);
    require(m1.peek_cpu(0x8000).value == 20 && m1.peek_cpu(0xc000).value == 30,
            "336.1 has AND bus conflicts on D0-D2 while ROM wins on D3");
    m1.write_cpu(0x8003, 0x0f, 1);
    require(m1.peek_cpu(0x8000).value == 10 && m1.peek_cpu(0xc000).value == 14,
            "336.1 ROM D3=0 overrides written D3=1");
    m1.reset();
    m1.write_cpu(0x8002, 0x20, 2);
    require(m1.nametable(0x2400) == 0 && m1.nametable(0x2800) == 0x400,
            "336.1 D5 sets horizontal mirroring when ROM bit allows it");

    Mmc1Board m2({.mapper = 336, .submapper = 2, .prg_size = 0x100000, .chr_size = 0});
    m2.write(0x8000, 0x0a);
    require(m2.peek_cpu(0x8000).value == 20 && m2.peek_cpu(0xc000).value == 30 &&
            m2.nametable(0x2400) == 0 && m2.nametable(0x2800) == 0x400,
            "336.2 D3 selects horizontal mirroring");
    m2.write(0x8000, 0x22);
    require(m2.peek_cpu(0x8000).value == 68 && m2.nametable(0x2400) == 0x400,
            "336.2 D5 does not set horizontal mirroring when D3 is clear");
    require(!nespole::nes::find_mapper({336, 3}), "Unassigned 336 submapper stays unsupported");
}

void bmc_outer_latch_337() {
    Mmc1Board cart({.mapper = 337, .prg_size = 0x80000, .chr_size = 0});
    require(cart.peek_cpu(0x6000).value == 1 && cart.peek_cpu(0x8000).value == 0 && cart.peek_cpu(0xc000).value == 0,
            "337 maps fixed 8 KiB PRG bank #1 at $6000-$7FFF and powers on in NROM-128 bank 0");
    cart.write(0x6000, 0xaa);
    require(cart.peek_cpu(0x6000).value == 1, "337 $6000-$7FFF PRG window is read-only");
    cart.write_chr(0, 0x33);
    require(cart.read_chr(0) == 0, "337 write-protects CHR-RAM in NROM-128 mode");

    cart.write(0x8000, 0x08);
    cart.write(0xc000, 0x03);
    require(cart.peek_cpu(0x8000).value == 22 && cart.peek_cpu(0xc000).value == 22 &&
            cart.nametable(0x2400) == 0x400, "337 mode 0 mirrors the selected outer+inner 16 KiB bank");

    cart.write(0x8000, 0x68);
    require(cart.peek_cpu(0x8000).value == 20 && cart.peek_cpu(0xc000).value == 22 &&
            cart.nametable(0x2400) == 0 && cart.nametable(0x2800) == 0x400,
            "337 mode 1 maps 32 KiB NROM-256 and D5 selects horizontal mirroring");
    cart.write_chr(0, 0x44);
    require(cart.read_chr(0) == 0, "337 write-protects CHR-RAM in NROM-256 mode");

    cart.write(0x8000, 0x90);
    cart.write(0xc000, 0x04);
    require(cart.peek_cpu(0x8000).value == 40 && cart.peek_cpu(0xc000).value == 46 &&
            cart.nametable(0x2400) == 0x400, "337 mode 2 selects UNROM with fixed inner bank #7");
    cart.write_chr(0, 0x55);
    require(cart.read_chr(0) == 0x55, "337 allows CHR-RAM writes in UNROM mode when A13 is clear");

    cart.write(0xe000, 0x02);
    require(cart.peek_cpu(0x8000).value == 36 && cart.peek_cpu(0xc000).value == 46,
            "337 $E000-$FFFF updates inner bank and sets CHR-RAM write protect");
    cart.write_chr(0, 0x66);
    require(cart.read_chr(0) == 0x55, "337 A13=1 write-protects CHR-RAM in UNROM mode");

    cart.write(0x8000, 0xf8);
    cart.write(0xc000, 0x01);
    require(cart.peek_cpu(0x8000).value == 50 && cart.peek_cpu(0xc000).value == 62 &&
            cart.nametable(0x2400) == 0 && cart.nametable(0x2800) == 0x400 && cart.peek_cpu(0x6000).value == 1,
            "337 mode 3 behaves as UNROM and keeps $6000-$7FFF fixed at bank #1");
    cart.write_chr(0, 0x77);
    require(cart.read_chr(0) == 0x77, "337 clears CHR-RAM write protect when $C000-$DFFF is written");

    cart.write(0xe000, 0x02);
    {
        using namespace nespole::nes;
        Bytes saved;
        StateArchive writer{&saved};
        writer.cartridge(cart, StateArchive::Layout::Controls);
        cart.write(0x8000, 0x80);
        cart.write(0xc000, 0x00);
        StateArchive reader{nullptr, saved};
        reader.cartridge(cart, StateArchive::Layout::Controls);
        require(reader.valid && cart.peek_cpu(0x8000).value == 52 && cart.peek_cpu(0xc000).value == 62 &&
                cart.nametable(0x2400) == 0, "337 state restores outer and inner registers");
        cart.write_chr(0, 0x88);
        require(cart.read_chr(0) == 0x77, "337 state restores CHR-RAM write protect");
    }
    cart.reset();
    require(cart.peek_cpu(0x8000).value == 0 && cart.peek_cpu(0xc000).value == 0, "337 reset returns to the menu");
}

void bmc_outer_latch_338() {
    Mmc1Board cart({.mapper = 338, .prg_size = 0x40000, .chr_size = 0x20000});
    require(cart.peek_cpu(0x8000).value == 0 && cart.read_chr(0) == 0 &&
            cart.nametable(0x2400) == 0 && cart.nametable(0x2800) == 0x400,
            "338 powers on in bank 0 with horizontal mirroring");
    cart.write(0x8005, 0xff);
    require(cart.peek_cpu(0x8000).value == 10 && cart.peek_cpu(0xc000).value == 10 && cart.read_chr(0) == 40 &&
            cart.nametable(0x2400) == 0 && cart.nametable(0x2800) == 0x400,
            "338 A0-A3 selects 16 KiB PRG and 8 KiB CHR bank; A3=0 keeps horizontal mirroring");
    cart.write(0x800d, 0);
    require(cart.peek_cpu(0x8000).value == 26 && cart.peek_cpu(0xc000).value == 26 && cart.read_chr(0) == 104 &&
            cart.nametable(0x2400) == 0x400, "338 A3=1 selects upper bank half and vertical mirroring");
    require_state_round_trip(cart, 0x800a, 0x8001, "338 state restores the latch");
    cart.reset();
    require(cart.peek_cpu(0x8000).value == 0 && cart.nametable(0x2400) == 0, "338 reset returns to the menu");
}

void bmc_outer_latch_340() {
    Mmc1Board cart({.mapper = 340, .prg_size = 0x80000, .chr_size = 0});
    require(cart.peek_cpu(0x8000).value == 0 && cart.peek_cpu(0xc000).value == 14 && cart.nametable(0x2400) == 0x400,
            "340 powers on in UNROM bank 0/7 with vertical mirroring");
    cart.write(0x8012, 0x05);
    require(cart.peek_cpu(0x8000).value == 42 && cart.peek_cpu(0xc000).value == 46 && cart.nametable(0x2400) == 0x400,
            "340 A5=0 selects UNROM with data D0-D2 as inner bank and A3-A4 as outer bank");
    cart.write(0x8025, 0x02);
    require(cart.peek_cpu(0x8000).value == 10 && cart.peek_cpu(0xc000).value == 10 &&
            cart.nametable(0x2400) == 0 && cart.nametable(0x2800) == 0x400,
            "340 A5=1 selects NROM-128 from A0-A4 and A0-A5 == $25 sets horizontal mirroring");
    cart.write(0x802d, 0x01);
    require(cart.peek_cpu(0x8000).value == 26 && cart.peek_cpu(0xc000).value == 26 && cart.nametable(0x2400) == 0x400,
            "340 any A0-A5 other than $25 selects vertical mirroring");
    require_state_round_trip(cart, 0x8025, 0x8000, "340 state restores address and data latches");
    cart.reset();
    require(cart.peek_cpu(0x8000).value == 0 && cart.peek_cpu(0xc000).value == 14, "340 reset returns to the menu");
}

void bmc_outer_latch_341() {
    Mmc1Board cart({.mapper = 341, .prg_size = 0x20000, .chr_size = 0x10000});
    require(cart.peek_cpu(0x8000).value == 0 && cart.read_chr(0) == 0 && cart.nametable(0x2400) == 0x400,
            "341 powers on in bank 0 with vertical mirroring");
    cart.write(0x8502, 0xff);
    require(cart.peek_cpu(0x8000).value == 10 && cart.peek_cpu(0xc000).value == 10 && cart.read_chr(0) == 40 &&
            cart.nametable(0x2400) == 0 && cart.nametable(0x2800) == 0x400,
            "341 A8-A10 selects 16 KiB PRG and 8 KiB CHR bank; A1 selects horizontal mirroring");
    cart.write(0x8300, 0);
    require(cart.peek_cpu(0x8000).value == 6 && cart.peek_cpu(0xc000).value == 6 && cart.read_chr(0) == 24 &&
            cart.nametable(0x2400) == 0x400, "341 A1=0 selects vertical mirroring");
    require_state_round_trip(cart, 0x8602, 0x8000, "341 state restores the latch");
    cart.reset();
    require(cart.peek_cpu(0x8000).value == 0 && cart.read_chr(0) == 0, "341 reset returns to the menu");
}

void bmc_outer_latch_349() {
    Mmc1Board cart({.mapper = 349, .prg_size = 0x100000, .chr_size = 0});
    require(cart.peek_cpu(0x8000).value == 0 && cart.peek_cpu(0xc000).value == 2 && cart.nametable(0x2400) == 0x400,
            "349 powers on in NROM-256 bank 0/1 with vertical mirroring");
    cart.write(0x8015, 0);
    require(cart.peek_cpu(0x8000).value == 40 && cart.peek_cpu(0xc000).value == 42 && cart.nametable(0x2400) == 0x400,
            "349 U=0 S=0 selects NROM-256 replacing bit 0 with CPU A14");
    cart.write(0x80d5, 0);
    require(cart.peek_cpu(0x8000).value == 42 && cart.peek_cpu(0xc000).value == 42 &&
            cart.nametable(0x2400) == 0 && cart.nametable(0x2800) == 0x400,
            "349 U=0 S=1 selects NROM-128 and A7 selects horizontal mirroring");
    cart.write(0x882a, 0);
    require(cart.peek_cpu(0x8000).value == 84 && cart.peek_cpu(0xc000).value == 94 && cart.nametable(0x2400) == 0x400,
            "349 U=1 S=0 selects UNROM with inner bank #7 at $C000-$FFFF");
    cart.write(0x88ea, 0);
    require(cart.peek_cpu(0x8000).value == 86 && cart.peek_cpu(0xc000).value == 94 &&
            cart.nametable(0x2400) == 0 && cart.nametable(0x2800) == 0x400,
            "349 U=1 S=1 forces bit 0 of $8000-$BFFF to 1 while keeping $C000-$FFFF at inner #7");
    cart.write_chr(0, 0x9c);
    require(cart.read_chr(0) == 0x9c, "349 uses unbanked writable CHR-RAM");
    require_state_round_trip(cart, 0x88ea, 0x8000, "349 state restores the latch");
    cart.reset();
    require(cart.peek_cpu(0x8000).value == 0 && cart.peek_cpu(0xc000).value == 2, "349 reset returns to the menu");
}

void game_card_350() {
    Mmc1Board cart({.mapper = 350, .prg_size = 0x100000, .chr_size = 0});
    const auto cpu = [&](unsigned a) { return cart.peek_cpu(a).value; };
    for (unsigned mode = 0; mode < 4; ++mode) {
        for (unsigned outer = 0; outer < 4; ++outer) {
            for (unsigned inner = 0; inner < 8; ++inner) {
                cart.write(0xabcd, (mode << 5) | (outer << 3) | 0x87);
                cart.write(0xfedc, 0xf8 | inner);
                const auto base = 8 * outer + (mode == 3 ? 32 : 0);
                require(cpu(0x6000) == 1 &&
                        cpu(0x8000) == 2 * (base + (mode == 1 ? inner & 6 : inner)) &&
                        cpu(0xc000) == 2 * (base + (mode >= 2 ? 7 : mode == 1 ? inner | 1 : inner)),
                        "350 every outer/inner bank in each mode and fixed $6000 window");
                cart.write_chr(0, 0x56);
                require(cart.read_chr(0) == (mode >= 2 ? 0x56 : 0) && cart.nametable(0x2400) == 0,
                        "350 protects CHR in NROM modes and latches horizontal mirroring");
            }
        }
    }
    require_state_round_trip(cart, 0x8000, 0xc000, "350 restores both latches");
    cart.reset();
    require(cpu(0x8000) == 0 && cpu(0xc000) == 0 && cart.nametable(0x2400) == 0x400,
            "350 reset restores menu banks and vertical mirroring");
    Mmc1Board small_chip({.mapper = 350, .prg_size = 0xa0000, .chr_size = 0});
    small_chip.write(0x8000, 0x78);
    small_chip.write(0xc000, 1);
    require(small_chip.peek_cpu(0x8000).value == 66 && small_chip.peek_cpu(0xc000).value == 78,
            "350 small second PRG chip mirrors within the chip");
}

void sb5013_359() {
    Mmc1Board cart({.mapper = 359, .prg_size = 0x100000, .chr_size = 0x80000});
    const auto cpu = [&](unsigned a) { return cart.peek_cpu(a).value; };
    require(cpu(0xe000) == 63, "359 powers on with the final inner bank fixed");
    static constexpr std::array masks{0x3f, 0x1f, 0x2f, 0x0f};
    for (unsigned outer = 0; outer < 8; ++outer) {
        cart.write(0x9ff0, outer << 3);
        for (unsigned mode = 0; mode < masks.size(); ++mode) {
            cart.write(0x9ff1, mode);
            for (unsigned slot = 0; slot < 4; ++slot) {
                const auto value = 0xff - slot;
                cart.write(0x8ff0 + slot, value);
                require(cpu(slot == 3 ? 0x6000 : 0x8000 + 0x2000 * slot) ==
                        ((outer * 16) | (value & masks[mode])), "359 every switchable PRG window");
            }
            require(cpu(0xe000) == ((outer * 16) | masks[mode]), "359 fixed PRG window in every outer bank");
        }
    }
    auto image = make_rom({.mapper = 359, .prg_size = 0x100000, .chr_size = 0x80000});
    for (unsigned bank = 0; bank < 512; ++bank) image.chr()[bank * 0x400 + 1] = bank >> 8;
    Mmc1Board chr_cart(image.bytes);
    for (unsigned outer = 0; outer < 4; ++outer) {
        chr_cart.write(0x9fff, outer);
        for (const auto size : {0u, 0x40u}) {
            chr_cart.write(0x9001, size);
            for (unsigned slot = 0; slot < 8; ++slot) {
                const auto v = 0xf0 + slot;
                const auto bank = (outer << 7) | (v & (size ? 255 : 127));
                chr_cart.write((slot < 4 ? 0xaff0 : 0xbff0) | (slot & 3), v);
                require(chr_cart.read_chr(slot * 0x400) == (bank & 255) &&
                        chr_cart.read_chr(slot * 0x400 + 1) == (bank >> 8), "359 all eight CHR-ROM slots");
            }
        }
    }
    for (unsigned mirror = 0; mirror < 4; ++mirror) {
        cart.write(0x9002, mirror);
        require(cart.nametable(0x2400) == (mirror & 1 ? 0x400 : 0) &&
                cart.nametable(0x2800) == (mirror == 0 || mirror == 3 ? 0x400 : 0), "359 all mirroring modes");
    }
    Mmc1Board ram({.mapper = 359, .prg_size = 0x80000, .chr_size = 0});
    ram.write_chr(0x1000, 0x3f);
    ram.write(0x9003, 3);
    ram.write(0xb000, 0xff);
    require(ram.read_chr(0x1000) == 0x3f && ram.read_chr(0) == 0, "359 CHR-RAM is linear and writable");
    const auto tick = [&](unsigned count) { while (count--) cart.clock_m2(++cart.cycle); };
    cart.write(0xc002, 4);
    cart.write(0xc000, 2);
    tick(5);
    require(!cart.irq(), "359 low counter write stops the M2 timer in auto mode");
    cart.write(0xc001, 1);
    cart.write(0xc003, 0);
    tick(257);
    require(!cart.irq(), "359 M2 counter retains both bytes");
    tick(1);
    require(cart.irq(), "359 auto-enabled M2 counter raises IRQ at zero");
    cart.write(0xc003, 0);
    require(cart.irq(), "359 $C003 is ignored in auto mode");
    cart.write(0xc002, 3);
    cart.write(0xc001, 1);
    cart.write(0xc000, 0);
    const auto rise = [&](unsigned low_cycles) { cart.a12(false); tick(low_cycles); cart.a12(true); };
    rise(3); rise(2);
    require(!cart.irq(), "359 PPU counter reloads and rejects short A12 pulses");
    rise(3);
    require(cart.irq(), "359 reaches zero on a qualified PPU A12 rise");
    cart.write(0xc003, 0);
    require(!cart.irq(), "359 acknowledges and disables IRQ");
    cart.reset();
    require(cpu(0xe000) == 127, "359 warm reset retains the bank registers");
    cart.power();
    require(cpu(0xe000) == 63 && !cart.irq(), "359 power clears the outer registers and IRQ");
}

void n46_495() {
    using namespace nespole::nes;
    Mmc1Board cart({.mapper = 495, .prg_size = 0x20000, .chr_size = 0x20000});
    cart.write(0x9fff, 0xf1);
    cart.write(0xbfff, 0xa7);
    cart.write(0xdfff, 0xff);
    require(cart.peek_cpu(0x8000).value == 1 && cart.peek_cpu(0xa000).value == 7 &&
            cart.peek_cpu(0xc000).value == 15 && cart.peek_cpu(0xe000).value == 15 &&
            cart.peek_cpu(0x6000).mask == 0, "495 three four-bit PRG latches, fixed bank and open bus");
    cart.write(0xf3ff, 1);
    cart.write(0xf7ff, 0x42);
    cart.write(0xfbff, 0x83);
    cart.write(0xffff, 0xc4);
    require(cart.nametable(0x2400) == 0 && cart.nametable(0x2800) == 0 && cart.nametable(0x2c00) == 0x400 &&
            cart.nametable(0x3400) == 0x400 && cart.nametable(0x3800) == 0,
            "495 L mirroring and independent vertical arrangement at $3000");
    const auto fetch = [&](unsigned a) {
        return cart.read_ppu({std::uint16_t(a), PpuBusPhase::Read, PpuFetch::CpuData, 0, 0, 0}, {});
    };
    require(MapperBusTestAccess::peek_pattern(cart, 0x0fe0) == 7 && cart.read_chr(0) == 4, "495 peek cannot clock a latch");
    require(fetch(0x0fe0) == 7 && cart.read_chr(0) == 8 && cart.nametable(0x2800) == 0x400,
            "495 reads the old bank before latching FE and horizontal mirroring");
    fetch(0x2fdf);
    require(cart.read_chr(0) == 4 && cart.nametable(0x2800) == 0, "495 nametable FD alias clocks the lower latch");
    fetch(0x3fe7);
    require(cart.read_chr(0x1000) == 16 && cart.nametable(0x3000) == 0x400 &&
            cart.nametable(0x3800) == 0x400, "495 mirrored nametable FE alias clocks the upper latch");
    cart.reset();
    require(cart.read_chr(0x1000) == 16, "495 warm reset retains PPU latches");
    cart.power();
    require(cart.read_chr(0x1000) == 0 && cart.peek_cpu(0xa000).value == 0, "495 power clears all latches");
}

void dreamtech_521() {
    using namespace nespole::nes;
    Mmc1Board cart({.mapper = 521, .prg_size = 0x44000, .chr_size = 0, .flags = 1});
    require(cart.peek_cpu(0xc000).value == 32 && cart.nametable(0x2400) == 0x400,
            "521 separate non-power-of-two fixed PRG bank and hardwired mirroring");
    cart.write(0x5fef, 0xfa);
    cart.write(0x5030, 0x03);
    cart.write(0x8000, 0x05);
    require(cart.peek_cpu(0x8000).value == 20 && cart.read_cpu(0x5020).resolve(0xa5) == 0xa5,
            "521 $F030 decode, four data bits and write-only register");
    Mmc1Board smaller({.mapper = 521, .prg_size = 0x24000, .chr_size = 0});
    smaller.write(0x5020, 8);
    require(smaller.peek_cpu(0x8000).value == 0 && smaller.peek_cpu(0xc000).value == 16,
            "521 missing switchable address line does not select the separate fixed ROM");
    cart.write_chr(0x13aa, 0x5c);
    cart.reset();
    require(cart.peek_cpu(0x8000).value == 20 && cart.read_chr(0x13aa) == 0x5c,
            "521 reset preserves the PRG latch and linear CHR RAM");
    cart.power();
    require(cart.peek_cpu(0x8000).value == 0, "521 power clears the PRG latch");
    Cartridge invalid;
    std::string error;
    require(!invalid.load(make_rom({.mapper = 521, .prg_size = 0x4000, .chr_size = 0}).bytes, error) &&
            error == "Truncated or unsupported NES ROM layout", "521 requires both PRG windows");
}

void axe_of_fight_524() {
    Mmc1Board cart({.mapper = 524, .prg_size = 0x40000, .chr_size = 0x40000});
    cart.write(0x8ffb, 0xe5);
    cart.write(0xafff, 9);
    cart.write(0xbff8, 6);
    cart.write(0xbffc, 0xf3);
    cart.write(0x9ff4, 3);
    cart.write(0x9008, 2);
    require(cart.peek_cpu(0x8000).value == 5 && cart.peek_cpu(0xa000).value == 9 &&
            cart.peek_cpu(0xc000).value == 30 && cart.peek_cpu(0xe000).value == 31 &&
            cart.peek_cpu(0x6000).mask == 0, "524 VRC2 PRG windows without swap or WRAM");
    require(cart.read_chr(0x400) == 0x36 && cart.nametable(0x2000) == 0x400,
            "524 CHR nibble writes and mirroring use VRC4e address wiring");
    const auto tick = [&](unsigned count) { while (count--) cart.clock_m2(++cart.cycle); };
    cart.write(0xf004, 1);
    tick(1024);
    require(!cart.irq(), "524 unused IRQ register cannot start the divider");
    cart.write(0xfffb, 0);
    tick(1023);
    require(!cart.irq(), "524 IRQ waits 1024 M2 cycles");
    tick(1);
    require(cart.irq(), "524 counter bit 10 asserts IRQ");
    tick(1024);
    require(!cart.irq(), "524 counter bit 10 drops IRQ without an acknowledgement");
    tick(1024);
    require(cart.irq(), "524 divider continues cycling");
    cart.write(0xffff, 0);
    tick(2048);
    require(!cart.irq(), "524 acknowledge clears and stops the divider");
    cart.write(0xf008, 0);
    tick(1023);
    require(!cart.irq(), "524 acknowledge rewinds the divider");
    tick(1);
    require(cart.irq(), "524 divider can be restarted");
}

void pirate_timer_308() {
    Mmc1Board cart({.mapper = 308, .prg_size = 0x40000, .chr_size = 0x40000});
    cart.write(0x8000, 7);
    cart.write(0xa000, 9);
    cart.write(0xb002, 3);
    cart.write(0xb003, 4);
    cart.write(0x9000, 1);
    require(cart.peek_cpu(0x8000).value == 7 && cart.peek_cpu(0xa000).value == 9 &&
            cart.peek_cpu(0xc000).value == 30 && cart.peek_cpu(0xe000).value == 31 &&
            cart.read_chr(0x0400) == 0x43 && cart.nametable(0x2400) == 0,
            "308 VRC2b PRG, CHR and mirroring");
    const auto tick = [&](unsigned count) { while (count--) cart.clock_m2(++cart.cycle); };
    cart.write(0xf003, 0x2f);
    cart.write(0xfffe, 0);
    tick(8192);
    require(!cart.irq(), "308 unused IRQ register does not enable M2 counting");
    cart.write(0xfffd, 0);
    tick(8191);
    require(!cart.irq(), "308 high counter becomes zero at M2 6144 but stays masked until low wraps");
    using nespole::nes::StateArchive;
    Bytes state;
    StateArchive writer{&state};
    writer.cartridge(cart, StateArchive::Layout::Controls);
    require(writer.valid, "308 divider state can be saved");
    tick(1);
    require(cart.irq(), "308 asserts at M2 8192 after low overflow");
    tick(2048);
    require(cart.irq(), "308 IRQ latches until acknowledged");
    cart.write(0xfffc, 0);
    tick(8192);
    require(!cart.irq(), "308 acknowledgement disables and clears");
    StateArchive reader{nullptr, state};
    reader.cartridge(cart, StateArchive::Layout::Controls);
    require(reader.valid, "308 divider state can be loaded");
    tick(1);
    require(cart.irq(), "308 restores the divider one cycle before overflow");
    cart.write(0xf000, 0);
    cart.write(0xf003, 0x10);
    cart.write(0xf001, 0);
    tick(4095);
    require(!cart.irq(), "308 acknowledgement clears the low counter");
    tick(1);
    require(cart.irq(), "308 can rearm with a newly written high counter");
}

void pirate_timer_448() {
    Mmc1Board cart({.mapper = 448, .prg_size = 0x100000, .chr_size = 0, .prg_ram = 5, .chr_ram = 7});
    const auto banks = [&] { return std::array{cart.peek_cpu(0x8000).value, cart.peek_cpu(0xc000).value}; };
    cart.write(0x6002, 0x36);
    cart.write(0x8000, 0x0b);
    cart.write(0x9000, 1);
    require(banks() == std::array<std::uint8_t, 2>{38, 46} && cart.peek_cpu(0x6002).value == 0x36 &&
            cart.nametable(0x2400) == 0, "448 UNROM uses outer address bits, 3-bit bank and VRC mirroring");
    cart.write(0x9008, 0);
    cart.write(0x6006, 0);
    require(banks() == std::array<std::uint8_t, 2>{38, 46}, "448 VRC RAM disable gates the outer latch");
    cart.write(0x9008, 1);
    cart.write(0x6006, 0);
    require(banks() == std::array<std::uint8_t, 2>{118, 126}, "448 UOROM uses a 4-bit bank");
    cart.write_chr(0x0400, 0x71);
    cart.write(0xb000, 8);
    require(cart.read_chr(0x0400) == 0x71, "448 VRC CHR registers do not bank CHR RAM");
    cart.write(0x600e, 0);
    cart.write(0xfffc, 0x15);
    require(banks() == std::array<std::uint8_t, 2>{84, 86} && cart.nametable(0x2000) == 0x400,
            "448 AOROM decodes the entire PRG write range and only outer A19/A18");

    const auto tick = [&](unsigned count) { while (count--) cart.clock_m2(++cart.cycle); };
    const auto write = [&](std::uint16_t a, std::uint8_t v) { cart.write(a, v); tick(1); };
    write(0xf000, 0xe);
    write(0xf004, 0xf);
    write(0xf008, 7);
    tick(1);
    require(!cart.irq(), "448 VRC4 CPU IRQ control loads FE on the write cycle");
    tick(1);
    require(cart.irq(), "448 overflow asserts on the second M2 tick even in AOROM mode");
    write(0xf00c, 0);
    require(!cart.irq(), "448 acknowledge clears IRQ");
    tick(1);
    require(cart.irq(), "448 acknowledge preserves enable when bit 0 is set");
    cart.write(0x6006, 0);
    require(banks() == std::array<std::uint8_t, 2>{118, 126}, "448 AOROM latch is independent of VRC PRG select");
    write(0xf008, 2);
    for (unsigned i = 0; i < 230; ++i) { cart.a12(false); cart.a12(true); }
    tick(227);
    require(!cart.irq(), "448 scanline-mode prescaler counts M2, not PPU A12");
    tick(1);
    require(cart.irq(), "448 scanline-mode counter overflows at M2 228");
}

void pirate_timer_526() {
    Mmc1Board cart({.mapper = 526, .prg_size = 0x80000, .chr_size = 0x40000});
    require(cart.peek_cpu(0x8000).value == 60 && cart.peek_cpu(0xe000).value == 63 &&
            cart.nametable(0x2400) == 0x400 && cart.nametable(0x2800) == 0, "526 boots in the last 32 KiB");
    for (unsigned i = 0; i < 4; ++i) cart.write(0x8ff8 + i, 13 + i);
    for (unsigned i = 0; i < 8; ++i) cart.write(0x8ff0 + i, 0x24 + i);
    cart.write(0x9000, 0x31);
    for (unsigned i = 0; i < 4; ++i)
        require(cart.peek_cpu(0x8000 + i * 0x2000).value == 13 + i, "526 four independent 8 KiB PRG slots");
    for (unsigned i = 0; i < 8; ++i)
        require(cart.read_chr(i * 0x400) == 0x24 + i, "526 eight independent 1 KiB CHR slots");
    cart.write(0x6000, 0x37);
    require(cart.peek_cpu(0x6000).value == 0x37, "526 always maps WRAM");
    const auto tick = [&](unsigned count) { while (count--) cart.clock_m2(++cart.cycle); };
    tick(4095);
    require(!cart.irq(), "526 IRQ waits for counter bit 12");
    tick(1);
    require(cart.irq(), "526 IRQ rises at M2 4096");
    tick(4095);
    require(cart.irq(), "526 IRQ remains active until the 13-bit counter wraps");
    tick(1);
    require(!cart.irq(), "526 IRQ drops at M2 8192 without a write");
    for (auto reg : {0x800d, 0x800f}) {
        tick(4096);
        require(cart.irq(), "526 counter free-runs");
        cart.write(reg, 0);
        tick(4095);
        require(!cart.irq(), "526 IRQ write acknowledges and restarts the period");
        tick(1);
        require(cart.irq(), "526 restarted counter asserts on its next 4096th M2 tick");
        cart.write(reg, 0);
    }
}

void pirate_timer_528() {
    auto image = make_rom({.mapper = 528, .prg_size = 0x60000, .chr_size = 0x80000});
    for (auto& byte : image.chr().subspan(0x40000)) byte ^= 0x80;
    Mmc1Board cart(image.bytes);
    cart.write(0xa009, 0x1d);
    cart.write(0xa00a, 0x1c);
    cart.write(0xa008, 0x1b);
    cart.write(0xa005, 0x32);
    cart.write(0xa00c, 3);
    require(cart.peek_cpu(0x6000).value == 11 && cart.peek_cpu(0x8000).value == 13 &&
            cart.peek_cpu(0xa000).value == 12 && cart.peek_cpu(0xc000).value == 14 &&
            cart.peek_cpu(0xe000).value == 15 && cart.read_chr(0x1400) == 0x32 &&
            cart.nametable(0x2000) == 0x400, "528 game 1 uses 128 KiB PRG and FME-7-like registers");
    cart.write(0xc10b, 0xff);
    require(cart.peek_cpu(0x6000).value == 43 && cart.peek_cpu(0x8000).value == 45 &&
            cart.peek_cpu(0xa000).value == 44 && cart.peek_cpu(0xc000).value == 46 &&
            cart.peek_cpu(0xe000).value == 47 && cart.read_chr(0x1400) == 0xb2,
            "528 game 2 uses 256 KiB PRG after game 1 and a separate CHR region; register B only selects the game");
    cart.write(0xc008, 1);
    cart.write(0x6000, 0x52);
    cart.write(0xc008, 0x81);
    require(cart.peek_cpu(0x6000).value == 17, "528 only exact register value $01 selects RAM");
    cart.write(0xa008, 1);
    require(cart.peek_cpu(0x6000).value == 0x52, "528 shares RAM across games");

    const auto tick = [&](unsigned count) { while (count--) cart.clock_m2(++cart.cycle); };
    const auto write = [&](std::uint16_t a, std::uint8_t v) { cart.write(a, v); tick(1); };
    write(0xa00f, 0xfe);
    write(0xa00d, 7);
    tick(1);
    require(!cart.irq(), "528 IRQ control loads the byte latch");
    tick(1);
    require(cart.irq(), "528 M2 IRQ asserts at overflow");
    write(0xc00e, 0);
    require(!cart.irq() && cart.peek_cpu(0xe000).value == 47,
            "528 acknowledge clears IRQ and C-page writes select game 2");
    tick(1);
    require(cart.irq(), "528 acknowledge re-enables from control bit 0 and overflow reloaded");
    write(0xc00d, 6);
    tick(2);
    require(cart.irq(), "528 can repeat with enable-after-ack cleared");
    write(0xc00e, 0);
    tick(228);
    require(!cart.irq(), "528 acknowledge disables when control bit 0 is clear");
}

void china_er_san2_532() {
    Mmc1Board cart({.mapper = 532, .prg_size = 0x80000, .chr_size = 0x10000, .prg_ram = 0x70});
    cart.write(0xe000, 13);
    cart.write(0xe800, 25);
    cart.write(0xf000, 47);
    cart.write(0x8800, 9);
    cart.write(0xc000, 0xe1);
    require(cart.peek_cpu(0x8000).value == 13 && cart.peek_cpu(0xa000).value == 25 &&
            cart.peek_cpu(0xc000).value == 47 && cart.peek_cpu(0xe000).value == 63 &&
            cart.peek_cpu(0x4020).mask == 0 && cart.read_chr(0x0400) == 9 &&
            cart.nametable(0x2000) == 0x400, "532 inherits N163 PRG, CHR and CIRAM decoding");
    cart.write(0xf800, 0x40);
    cart.write(0x6000, 0x94);
    cart.write(0x57ff, 0xfe);
    cart.write(0x5fff, 0xff);
    cart.clock_m2(++cart.cycle);
    require(cart.irq() && cart.peek_cpu(0x6000).value == 0x94, "532 N163 IRQ and WRAM windows");
}

void super_boy_540() {
    Mmc1Board cart({.mapper = 540, .prg_size = 0x100000, .chr_size = 0, .chr_ram = 13});
    require(cart.read_chr(0x137f) == 0 && cart.peek_cpu(0x5000).mask == 0, "540 starts with blank RAM and open bus");
    constexpr std::array<std::uint16_t, 4> regs{0xaff0, 0xaff1, 0xbff2, 0xbff3};
    for (unsigned slot = 0; slot < regs.size(); ++slot) {
        cart.write(regs[slot], 0xfc + slot);
        cart.write_chr(slot * 0x800 + 0x03f, 0x40 + slot);
        cart.write_chr(slot * 0x800 + 0x43f, 0x50 + slot);
    }
    for (auto a : {0xa002, 0xa003, 0xb000, 0xb001, 0x9003}) cart.write(a, 0xff);
    cart.write(0x9001, 3);
    for (unsigned slot = 0; slot < regs.size(); ++slot) {
        require(cart.read_chr(slot * 0x800 + 0x03f) == 0x40 + slot &&
                cart.read_chr(slot * 0x800 + 0x43f) == 0x50 + slot, "540 2 KiB CHR RAM windows and ignored outer bits");
    }
    cart.write(0xa000, 0x7c);
    require(cart.read_chr(0x003f) == 0, "540 CHR bank bit 7 is decoded");
    cart.write(0xa000, 0xff);
    require(cart.read_chr(0x043f) == 0x53, "540 upper CHR RAM bank is shared across windows");
    cart.write(0x9000, 0x20);
    cart.write(0x8003, 2);
    cart.write(0x9002, 3);
    require(cart.peek_cpu(0x6000).value == 66 && cart.peek_cpu(0xe000).value == 79 &&
            cart.nametable(0x2000) == 0x400, "540 retains SB-5013 PRG and mirroring");
    cart.write(0xc000, 1);
    cart.write(0xc002, 1);
    cart.clock_m2(++cart.cycle);
    require(cart.irq(), "540 retains SB-5013 M2 IRQ");
    cart.reset();
    require(cart.read_chr(0x043f) == 0x53 && cart.peek_cpu(0x6000).value == 66, "540 reset retains banks");
}

void subor_learning_machine(unsigned mapper) {
    Mmc1Board cart({.mapper = mapper, .prg_size = 0x100000, .chr_size = 0, .format = RomFormat::INes});
    const auto low = [&] { return cart.peek_cpu(0x8000).value; };
    const auto high = [&] { return cart.peek_cpu(0xc000).value; };
    const auto fixed = mapper == 166 ? 14 : 64;
    require(low() == 0 && high() == fixed && cart.nametable(0x2400) == 0, "166/167 power banks and horizontal mirroring");
    cart.write(0x9fff, 0x11);
    cart.write(0xdfff, 0x1a);
    cart.write(0xffff, 0x0f);
    require(low() == 106 && high() == fixed && cart.nametable(0x2400) == 0x400,
            "166/167 XOR both inner latches, select the outer half, and mirror vertically");
    cart.write(0xbfff, 0x14);
    require(low() == 62 && high() == 42, "166/167 reverse UNROM and XOR outer latches");
    for (const auto mode : {0x08, 0x0c}) {
        cart.write(0xa000, mode);
        require(low() == (mapper == 166 ? 104 : 106) && high() == (mapper == 166 ? 106 : 104),
                "166/167 NROM modes differ in PRG A14 polarity");
    }
    cart.write(0x7fff, 0x8e);
    cart.write_chr(0x1fff, 0x49);
    const auto before_reset = low();
    cart.reset();
    require(low() == before_reset && cart.peek_cpu(0x7fff).value == 0x8e && cart.read_chr(0x1fff) == 0x49,
            "166/167 warm reset retains the latch and both RAM windows");
    cart.power();
    require(low() == 0 && high() == fixed, "166/167 power restores boot mapping");
}

void subor_045n() {
    Mmc1Board cart({.mapper = 481, .prg_size = 0x40000, .chr_size = 0, .flags = 1});
    require(cart.peek_cpu(0xc000).value == 14 && cart.peek_cpu(0x6000).mask == 0,
            "481 fixed inner bank 7 at power and no WRAM");
    cart.write(0xffff, 0xfa);
    cart.write_chr(0x1000, 0x53);
    cart.reset();
    require(cart.peek_cpu(0x8000).value == 20 && cart.peek_cpu(0xc000).value == 30 &&
            cart.nametable(0x2400) == 0x400 && cart.read_chr(0x1000) == 0x53,
            "481 outer bank applies to both slots, mirroring is fixed and reset retains the bank");
    cart.power();
    require(cart.peek_cpu(0x8000).value == 0 && cart.peek_cpu(0xc000).value == 14, "481 power clears the bank");
}

void subor_logo() {
    using namespace nespole::nes;
    const auto image = make_rom({.mapper = 497, .chr_size = 0, .chr_ram = 7});
    Runner run(image.bytes);
    auto& cart = MapperBusTestAccess::cartridge(run.nes);
    const auto address = [&](std::uint16_t a) {
        cart.ppu_bus({a, PpuBusPhase::Address, PpuFetch::BackgroundNametable, 0, 0, 0});
    };
    cart.write_chr(0, 0xa0);
    cart.write_chr(0x1000, 0xa1);
    cart.write_cpu(0xffff, 2, 0);
    for (unsigned quadrant = 0; quadrant < 4; ++quadrant) {
        address(0);
        address(0x2805 | (quadrant << 8));
        cart.write_chr(0x1000, 0xa2 + quadrant);
        address(0x2bc0);
        address(0x2805);
        require(cart.read_chr(0x1000) == 0xa2 + quadrant && cart.read_chr(0) == 0xa0,
                "497 uses A9..A8 at the rising edge only and banks writes as well as reads");
    }
    const auto state = run.save();
    address(0);
    address(0x2bc0);
    require(cart.read_chr(0x1000) == 0xa5, "497 attribute fetches do not update the latch even on a rising edge");
    address(0);
    address(0x2800);
    require(cart.read_chr(0x1000) == 0xa2, "497 mode 2 can switch back to bank 2");
    run.restore(state);
    address(0x2800);
    require(cart.read_chr(0x1000) == 0xa5, "497 state restores both the latched bank and A13 level");
    cart.write_cpu(0x8000, 3, 2);
    require(cart.read_chr(0x1000) == 0xa1, "497 mode 3 uses bank 1 for the bottom quadrant");
    address(0);
    address(0x2900);
    require(cart.read_chr(0x1000) == 0xa3, "497 mode 3 still switches banks outside the bottom quadrant");
    cart.write_cpu(0x8000, 1, 4);
    require(cart.read_chr(0x1000) == 0xa1 && run.cpu(0xe000) == 3, "497 mode 1 is linear and PRG stays fixed");
}

void subor_split_chr(unsigned mapper) {
    using namespace nespole::nes;
    const auto educational = mapper == 518;
    Mmc1Board cart({.mapper = mapper, .prg_size = 0x200000, .chr_size = 0});
    const auto mode = [&](bool enabled, bool horizontal) {
        cart.write(educational ? 0x52ef : 0xffff, educational ? 4 | (enabled ? 2 : 0) | horizontal
                                                            : 0x23 | (enabled ? 0x80 : 0) | (horizontal ? 0x40 : 0));
    };
    const auto read = [&](std::uint16_t a, PpuFetch fetch) {
        return cart.read_ppu({a, PpuBusPhase::Read, fetch, 0, 0, 0}, {});
    };
    if (educational) {
        cart.write(0x50ee, 0x43);
        require(cart.peek_cpu(0x8000).value == 134 && cart.peek_cpu(0xc000).value == 0,
                "518 16 KiB expansion bank plus fixed main bank");
        cart.write(0x50ee, 0x62);
    }
    cart.write(0x7fff, 0x64);
    cart.write_chr(0, 0x15);
    cart.write_chr(0x1000, 0x26);
    mode(true, false);
    require(cart.peek_cpu(0x8000).value == (educational ? 136 : 140) &&
            cart.peek_cpu(0xe000).value == (educational ? 139 : 143), "514/518 32 KiB PRG banking with mode bits masked");
    read(0x2400, PpuFetch::BackgroundNametable);
    require(read(0, PpuFetch::BackgroundPattern) == 0x26 && cart.nametable(0x2400) == 0x400,
            "514/518 vertical mirroring latches the right nametable for pattern reads");
    cart.write_chr(0, 0x37);
    require(read(0, PpuFetch::BackgroundPattern) == 0x26 && cart.read_chr(0) == 0x37 &&
            read(0x1000, PpuFetch::BackgroundPattern) == 0x26,
            "514/518 auto banking does not switch writes, peeks or the upper pattern half");
    mode(true, true);
    read(0x2400, PpuFetch::BackgroundNametable);
    require(read(0, PpuFetch::BackgroundPattern) == 0x37 && cart.nametable(0x2800) == 0x400,
            "514/518 horizontal mirroring latches the upper nametable");
    read(0x2800, PpuFetch::BackgroundNametable);
    require(read(0, PpuFetch::BackgroundPattern) == 0x26, "514/518 switch at the lower nametable");
    if (educational) {
        cart.ppu_bus({0x23c0, PpuBusPhase::Address, PpuFetch::None, 0, 0, 0});
        require(read(0, PpuFetch::CpuData) == 0x37,
                "518 captures CIRAM A10 on a rising edge even at an attribute address");
        cart.ppu_bus({0x2bc0, PpuBusPhase::Address, PpuFetch::None, 0, 0, 0});
        read(0x2000, PpuFetch::BackgroundNametable);
        require(read(0, PpuFetch::CpuData) == 0x26,
                "518 captures the second page and ignores address changes while A13 stays high");
    }
    mode(false, true);
    require(read(0, PpuFetch::BackgroundPattern) == 0x37, "514/518 disabling auto banking restores linear reads");
    cart.reset();
    require(cart.peek_cpu(0x8000).value == 0 && cart.peek_cpu(0xc000).value == (educational ? 0 : 2) &&
            cart.peek_cpu(0x7fff).value == 0x64 && cart.nametable(0x2400) == 0x400,
            "514/518 reset clears mode and bank registers without erasing WRAM");
}

void subor_educational_memory() {
    Mmc1Board cart({.mapper = 518, .prg_size = 0x100000, .chr_size = 0, .prg_ram = 0x7b});
    cart.write(0x6000, 0x16);
    cart.write(0x5000, 0x86);
    cart.write(0x8123, 0x75);
    cart.write(0x5000, 0x87);
    require(cart.peek_cpu(0x8123).value == 0 && cart.peek_cpu(0xc000).value == 0,
            "518 secondary RAM bank is independent of the fixed ROM window");
    cart.write(0x5000, 0x82);
    cart.write(0x5200, 4);
    cart.write(0x5000, 0x83);
    require(cart.peek_cpu(0x8123).value == 0x75 && cart.peek_cpu(0x6000).value == 0x16,
            "518 secondary RAM aliases the physical 128 KiB and does not replace primary RAM");
    cart.write(0x5300, 0x0a);
    cart.write(0x5505, 0x03);
    require(cart.read_cpu(0x53aa, 0x70).resolve(0x70) == 0xff &&
            cart.read_cpu(0x5604).resolve(0xff) == 0 && cart.read_cpu(0x5605).resolve(0xff) == 0 &&
            cart.read_cpu(0x5100).mask == 0 && cart.read_cpu(0x5603).mask == 0,
            "518 idle LPC/FDC readback and open bus on other expansion ports");
}

void subor_mapper_identity() {
    for (const auto mapper : {166u, 167u, 481u, 497u, 514u, 518u}) {
        nespole::nes::Cartridge cart;
        std::string error;
        const auto image = make_rom({.mapper = mapper, .submapper = 1});
        require(!cart.load(image.bytes, error) &&
                error == "Unsupported NES mapper " + std::to_string(mapper) + " submapper 1",
                "Subor boards only register documented submapper 0");
    }
}

void dreamtech_mapper_identity() {
    for (auto mapper : {495u, 521u, 524u, 532u, 540u}) {
        nespole::nes::Cartridge cart;
        std::string error;
        auto image = make_rom({.mapper = mapper, .submapper = 1});
        require(!cart.load(image.bytes, error) &&
                error == "Unsupported NES mapper " + std::to_string(mapper) + " submapper 1",
                "Dreamtech/BTL boards only register submapper 0");
    }
}

void n49c300_369() {
    auto image = make_rom({.mapper = 369, .prg_size = 0x80000, .chr_size = 0x60000, .prg_ram = 0x70});
    for (unsigned bank = 0; bank < 384; ++bank) image.chr()[bank * 0x400 + 1] = bank >> 8;
    Mmc1Board cart(image.bytes);
    const auto cpu = [&](unsigned a) { return cart.peek_cpu(a).value; };
    require(cpu(0x8000) == 0 && cart.read_chr(0) == 0, "369 starts in the menu");
    cart.write(0x4200, 1);
    require(cpu(0x8000) == 0, "369 masks writes without A8");
    cart.write(0x4fff, 1);
    require(cpu(0x8000) == 4 && cpu(0xe000) == 7 && cart.read_chr(0) == 8, "369 second NROM slot");
    cart.write(0x4100, 0x13);
    require(cpu(0x6000) == 14 && cpu(0x8000) == 12 && cpu(0xa000) == 13 && cpu(0xe000) == 15 &&
            cart.read_chr(0) == 24, "369 mode $13 maps the NTDEC slots");
    for (unsigned bank = 0; bank < 8; ++bank) {
        cart.write(0xffff, bank);
        require(cpu(0xc000) == 8 + bank, "369 NTDEC inner PRG bank select");
    }
    const auto tick = [&](unsigned count) { while (count--) cart.clock_m2(++cart.cycle); };
    cart.write(0xa000, 0);
    tick(0xfff);
    require(!cart.irq(), "369 NTDEC IRQ waits 4096 CPU cycles");
    tick(1);
    require(cart.irq(), "369 NTDEC IRQ asserts on cycle 4096");
    cart.write(0x8000, 0);
    require(!cart.irq(), "369 NTDEC IRQ acknowledges");
    for (const auto mode : {0x37, 0xff}) {
        cart.write(0x4100, mode);
        const unsigned base = mode == 0x37 ? 16 : 32;
        cart.write(0x8000, 6); cart.write(0x8001, 0x3b);
        cart.write(0x8000, 7); cart.write(0x8001, 0x2c);
        require(cpu(0x8000) == base + (0x3b & (base - 1)) &&
                cpu(0xa000) == base + (0x2c & (base - 1)) &&
                cpu(0xc000) == 2 * base - 2 && cpu(0xe000) == 2 * base - 1,
                "369 MMC3 PRG banks are confined to their outer slot");
        cart.write(0x8000, 0xc2); cart.write(0x8001, 0xc5);
        require(cpu(0x8000) == 2 * base - 2 && cart.read_chr(0) == (mode == 0x37 ? 0xc5 : 0x45) &&
                cart.read_chr(1) == (mode == 0x37 ? 0 : 1),
                "369 MMC3 PRG and CHR inversion");
        cart.write(0xa000, 1);
        require(cart.nametable(0x2400) == 0, "369 MMC3 mirroring");
    }
    cart.write(0xa001, 0x80);
    cart.write(0x6000, 0x6a);
    require(cpu(0x6000) == 0x6a, "369 TKROM has WRAM");
    cart.write(0xa001, 0xc0);
    cart.write(0x6000, 0xb0);
    require(cpu(0x6000) == 0x6a, "369 TKROM protects WRAM via MMC3");
    cart.write(0xc000, 1); cart.write(0xc001, 0); cart.write(0xe001, 0);
    cart.a12(false); tick(3); cart.a12(true);
    require(!cart.irq(), "369 MMC3 counter reloads on the first qualified edge");
    cart.a12(false); tick(3); cart.a12(true);
    require(cart.irq(), "369 MMC3 IRQ asserts at zero");
    cart.reset();
    require(cpu(0x8000) == 0 && cpu(0xe000) == 3 && cart.read_chr(0) == 0 && !cart.irq(),
            "369 reset restores the menu and clears IRQ");
}

void outer_latch_375() {
    Mmc1Board cart({.mapper = 375, .prg_size = 0x200000, .chr_size = 0});
    const auto cpu = [&](unsigned a) { return cart.peek_cpu(a).value; };
    for (unsigned outer = 0; outer < 16; ++outer) {
        const auto a = 0x8000 | ((outer & 3) << 5) | ((outer & 4) << 6) | ((outer & 8) << 7);
        for (unsigned inner = 0; inner < 8; ++inner) {
            const auto p = a | (inner << 2);
            const auto base = 16 * outer;
            cart.write(p, 0);
            require(cpu(0x8000) == base + 2 * inner && cpu(0xc000) == base, "375 fixed-first UNROM");
            cart.write(p | 0x200, 0);
            require(cpu(0x8000) == base + 2 * inner && cpu(0xc000) == base + 14, "375 fixed-last UNROM");
            cart.write(p | 0x201, 0);
            require(cpu(0x8000) == base + 2 * (inner & 6) && cpu(0xc000) == base + 14,
                    "375 A0 substitutes CPU A14 even in UNROM mode");
            cart.write(p | 0x80, 0);
            require(cpu(0x8000) == base + 2 * inner && cpu(0xc000) == base + 2 * inner, "375 NROM-128");
            cart.write(p | 0x83, 0);
            require(cpu(0x8000) == base + 2 * (inner & 6) &&
                    cpu(0xc000) == base + 2 * (inner | 1) && cart.nametable(0x2400) == 0, "375 NROM-256");
        }
        for (const auto fixed : {0u, 7u}) {
            cart.write(a | (fixed ? 0x0a1e : 0x081e), 5);
            require(cpu(0x8000) == 16 * outer + 10 && cpu(0xc000) == 16 * outer + 2 * fixed,
                    "375 locking write captures data independently of address inner bits");
            for (unsigned bank = 0; bank < 8; ++bank) {
                cart.write(0x8000, bank);
                require(cpu(0x8000) == 16 * outer + 2 * bank && cpu(0xc000) == 16 * outer + 2 * fixed,
                        "375 lock preserves address bits and still permits data-latch writes");
            }
            cart.reset();
            require(cpu(0x8000) == 0 && cpu(0xc000) == 0, "375 reset clears both latches and lock");
        }
    }
    cart.write_chr(0, 0x67);
    cart.write(0x8080, 0);
    cart.write_chr(0, 0x12);
    require(cart.read_chr(0) == 0x67, "375 NROM protects CHR-RAM");
    cart.reset();
    cart.write_chr(0, 0x23);
    require(cart.read_chr(0) == 0x23, "375 UNROM writes CHR-RAM");
}

void outer_latch_378() {
    Mmc1Board cart({.mapper = 378, .prg_size = 0x80000, .chr_size = 0});
    const auto cpu = [&](unsigned a) { return cart.peek_cpu(a).value; };
    for (unsigned bank = 0; bank < 8; ++bank) {
        for (unsigned page = 0; page < 2; ++page) {
            cart.write(0xffc0 | (page << 4) | bank, 0xff);
            require(cpu(0x8000) == 4 * bank && cpu(0xc000) == 4 * bank + 2 &&
                    cart.nametable(0x2000) == 0x400 * page && cart.nametable(0x2c00) == 0x400 * page,
                    "378 every AxROM bank and both one-screen pages");
            cart.write(0x8020 | (page << 3) | bank, 0x00);
            require(cpu(0x8000) == 32 + 4 * bank + 2 * page &&
                    cpu(0xc000) == (bank < 4 ? 46 : 62) &&
                    cart.nametable(0x2400) == (bank < 4 ? 0x400 : 0), "378 every UNROM bank and mirroring");
        }
    }
    cart.reset();
    require(cpu(0x8000) == 0 && cart.nametable(0x2c00) == 0, "378 reset selects bank and CIRAM page zero");
}

void outer_latch_379() {
    Mmc1Board cart({.mapper = 379, .prg_size = 0x20000, .chr_size = 0x8000, .flags = 1});
    for (unsigned value = 0; value < 16; ++value) {
        cart.write(0xe100, 0xf0 | value);
        require(cart.peek_cpu(0x8000).value == 4 * (value & 3) &&
                cart.peek_cpu(0xe000).value == 4 * (value & 3) + 3 &&
                cart.read_chr(0x400) == 8 * (value >> 2) + 1,
                "379 independent PRG/CHR banks and unused high data bits");
    }
    cart.write(0x7fff, 0);
    require(cart.peek_cpu(0x8000).value == 12 && cart.nametable(0x2400) == 0x400,
            "379 uses the high register range and header mirroring");
    cart.reset();
    require(cart.peek_cpu(0x8000).value == 0 && cart.read_chr(0) == 0, "379 reset clears the latch");
}

void make_n49c300_fixture(const fs::path& root) {
    auto image = make_rom({.mapper = 369, .prg_size = 0x80000, .chr_size = 0x60000});
    Program slots;
    for (const auto& [mode, first, last] : {std::tuple{0, 0, 3}, {1, 4, 7}, {0x13, 12, 15},
                                           {0x37, 16, 31}, {0xff, 32, 63}}) {
        slots.store(0x4100, mode);
        for (const auto& [address, expected] : {std::pair{0x8000, first}, {0xe000, last}}) {
            slots.load(address);
            slots.insert(slots.end(), {0xc9, std::uint8_t(expected), 0xf0, 3, 0x4c, 0x80, 0x04});
        }
    }
    slots.insert(slots.end(), {0x4c, 0x00, 0x04});
    Program boot_ram;
    for (unsigned i = 0; i < slots.size(); ++i) boot_ram.store(0x0300 + i, slots[i]);
    for (const auto pc : {0x0400u, 0x0480u}) {
        boot_ram.store(pc, 0x4c);
        boot_ram.store(pc + 1, pc & 255);
        boot_ram.store(pc + 2, pc >> 8);
    }
    boot_ram.insert(boot_ram.end(), {0x78, 0x4c, 0x00, 0x03});
    boot(image, boot_ram, true);
    write_rom(root / "n49c300.nes", image);
}

void make_multicart_fixtures(const fs::path& root) {
    make_n49c300_fixture(root);
    for (const auto& [name, mapper, sub, prg] : {
             std::tuple{"kt008", 224u, 0u, 0x100000u}, {"coolboy", 268u, 0u, 0x4000000u},
             {"mindkids", 268u, 1u, 0x100000u}, {"smd172b", 446u, 1u, 0x80000u}}) {
        auto image = make_rom({.mapper = mapper, .submapper = sub, .prg_size = prg, .chr_size = 0,
                               .prg_ram = 7, .chr_ram = 12});
        Program p;
        p.store(0x00, 0);
        const auto check = [&](unsigned address, unsigned expected) {
            p.load(address);
            p.insert(p.end(), {0xc9, std::uint8_t(expected), 0xf0, 4, 0xa9, 1, 0x85, 0});
        };
        std::string_view message;
        if (mapper == 446) {
            p.store(0x5001, 0x10);
            p.store(0x5003, 0xf0);
            p.store(0x5000, 0x81);
            p.store(0x5001, 0);
            p.store(0x8000, 6);
            p.store(0x8001, 2);
            check(0x8000, 0x12);
            check(0xe000, 0x1f);
            message = "SMD172B locked MMC3 PRG banks $12/$1F";
        } else if (prg > 0x2000000) {
            image.prg()[0x0] = 0x12; image.prg()[0x1] = 0x34;
            image.prg()[0x2000000] = 0x56; image.prg()[0x2000001] = 0x78;
            check(0x8000, 0x12);
            check(0x8001, 0x78);
            p.store(0x6003, 1);
            check(0x8000, 0x56);
            p.store(0x6001, 1);
            check(0x8001, 0x34);
            p.store(0x6003, 0x80);
            message = "Coolboy 64 MiB: interleaved reset and both 32 MiB halves";
        } else {
            p.store(0x6000, 0x44);
            check(0x8000, 0);
            p.store(0x5000, 0x44);
            check(0x8000, 0x40);
            check(0xe000, 0x6f);
            message = mapper == 224 ? "KT-008 $5000 PRG banks $40/$6F" : "Mindkids $5000 PRG banks $40/$6F";
        }
        p.store(0x6001, 0xde); p.store(0x6002, 0xb0); p.store(0x6003, 0x61);
        unsigned address = 0x6004;
        for (const auto c : message) p.store(address++, c);
        p.store(address, 0);
        p.insert(p.end(), {0xa5, 0, 0x8d, 0, 0x60, 0x02});
        boot(image, p, true);
        write_rom(root / (std::string(name) + ".nes"), image);
    }
}

void make_result_fixtures(const fs::path& root) {
    fs::create_directories(root);
    make_multicart_fixtures(root);
    auto racermate = make_rom({.mapper = 168, .prg_size = 0x10000, .chr_size = 0, .flags = 2, .chr_ram = 0x99});
    Program rider;
    rider.store(0x4017, 0x40);
    rider.store(0x8001, 0x80);
    rider.load(0x8000);
    rider.insert(rider.end(), {0xc9, 4, 0xf0, 3, 0x4c, 0x00, 0xe3});
    rider.store(0xf080, 0xff);
    rider.store(0xf000, 0);
    rider.insert(rider.end(), {0x58, 0x4c, 0x00, 0xe3});
    boot(racermate, rider);
    auto fixed = racermate.prg().last(0x2000);
    constexpr std::array waiting{0x4c, 0x00, 0xe3};
    constexpr std::array handler{0xa9, 0x04, 0x8d, 0x00, 0xc0, 0x4c, 0x15, 0xe3};
    std::ranges::copy(waiting, fixed.begin() + 0x300);
    std::ranges::copy(handler, fixed.begin() + 0x310);
    fixed[0x1ffe] = 0x10;
    fixed[0x1fff] = 0xe3;
    write_rom(root / "racermate.nes", racermate);
    auto newstar = make_rom({.mapper = 293, .prg_size = 0x100000, .chr_size = 0});
    Program menu;
    for (unsigned slot = 0; slot < 8; ++slot) {
        menu.store(0xafff, ((slot & 3) << 4) | (slot >> 2));
        menu.store(0xdfff, 5);
        menu.load(0x8000);
        menu.insert(menu.end(), {0xc9, std::uint8_t(slot * 16 + 10), 0xf0, 0x03, 0x4c, 0x00, 0xe3});
    }
    menu.insert(menu.end(), {0x4c, 0x10, 0xe3});
    boot(newstar, menu, true);
    constexpr std::array fail{std::uint8_t{0x4c}, std::uint8_t{0x00}, std::uint8_t{0xe3}};
    constexpr std::array pass{std::uint8_t{0x4c}, std::uint8_t{0x10}, std::uint8_t{0xe3}};
    for (unsigned slot = 0; slot < 8; ++slot) {
        const auto prg = newstar.prg().subspan(slot * 0x20000 + 0x1e000, 0x2000);
        std::ranges::copy(fail, prg.begin() + 0x300);
        std::ranges::copy(pass, prg.begin() + 0x310);
    }
    write_rom(root / "newstar-menu.nes", newstar);
    auto bitcorp360 = make_rom({.mapper = 360, .prg_size = 0x10000, .chr_size = 0x8000});
    {
        auto prg = bitcorp360.prg();
        // DIP 0 (32 KiB bank 0): reset vector -> $8000 (JMP $8000).
        std::ranges::copy(std::array<std::uint8_t, 3>{0x4c, 0x00, 0x80}, prg.begin());
        prg[0x7ffc] = 0x00;
        prg[0x7ffd] = 0x80;
        // DIP 2 (16 KiB bank 2 mirrored at $8000-$FFFF): reset vector -> $C100 (JMP $C100).
        auto bank2 = prg.subspan(2 * 0x4000, 0x4000);
        std::ranges::copy(std::array<std::uint8_t, 3>{0x4c, 0x00, 0xc1}, bank2.begin() + 0x100);
        bank2[0x3ffc] = 0x00;
        bank2[0x3ffd] = 0xc1;
    }
    write_rom(root / "bitcorp360.nes", bitcorp360);
    for (const auto& [name, status] : {std::pair{"pass", 0}, {"fail", 7}, {"running", 0x80},
                                      {"unsigned", 0}, {"reset", 0}}) {
        auto image = make_rom({.flags = 2, .prg_ram = 0x70});
        Program p;
        if (std::string_view(name) != "unsigned") {
            p.store(0x6001, 0xde);
            p.store(0x6002, 0xb0);
            p.store(0x6003, 0x61);
        }
        if (std::string_view(name) == "reset") {
            p.load(0x6007);
            p.insert(p.end(), {0xd0, 11});
            p.store(0x6007, 1);
            p.store(0x6000, 0x81);
            p.push_back(0x02);
        }
        p.store(0x6000, status);
        p.store(0x6004, 'O');
        p.store(0x6005, 'K');
        p.push_back(0x02);
        boot(image, p);
        write_rom(root / (std::string(name) + ".nes"), image);
    }
    auto accuracy = make_rom({.format = RomFormat::INes});
    auto prg = accuracy.prg();
    for (unsigned i = 0; i < 20; i += 2) { prg[i] = 20; prg[i + 1] = 0x80; }
    auto out = std::copy_n("CPU Behavior", 12, prg.begin() + 20);
    *out++ = 255;
    out = std::copy_n("ROM is not writable", 19, out);
    for (auto byte : {255, 0, 4, 0, 0, 255}) *out++ = byte;
    boot(accuracy, Program{0x02});
    write_rom(root / "accuracycoin-not-started.nes", accuracy);

    auto parent = make_rom({.mapper = 68, .submapper = 1, .prg_size = 0x20000});
    Program probe;
    probe.store(0xf000, 0);
    probe.store(0x6000, 0);
    probe.load(0x8000);
    probe.insert(probe.end(), {0xc9, 0xa6, 0xd0, 1, 0x02, 0x02});
    boot(parent, probe);
    write_rom(root / "sunsoft4-parent.nes", parent);
    write_fixture(root / "sunsoft4-option.prg", Bytes(0x4000, 0xa6));
}

void sachen_write(nespole::nes::Cartridge& cart, std::uint16_t base, std::uint8_t reg, std::uint8_t val,
                  std::uint64_t& cycle) {
    cart.write_cpu(base, reg, cycle++);
    cart.write_cpu(base | 1, val, cycle++);
}

void sachen_8259_abc() {
    auto load = [](const RomImage& image) {
        nespole::nes::Cartridge cart;
        std::string error;
        require(cart.load(image.bytes, error), error);
        return cart;
    };
    const auto check_nt = [](const nespole::nes::Cartridge& cart,
                             std::array<unsigned, 4> pages, std::string_view message) {
        for (unsigned i = 0; i < 4; ++i)
            require(cart.nametable(0x2000 + i * 0x400) == pages[i] * 0x400, message);
    };

    struct BoardCase {
        unsigned mapper;
        unsigned shift;
        std::size_t chr_size;
    };
    for (const auto& board : {BoardCase{138, 0, 0x20000}, BoardCase{141, 1, 0x40000}, BoardCase{139, 2, 0x80000}}) {
        // Tag every 1 KiB CHR bank uniquely modulo 256 (0..511 wrapped by make_rom, so tag with bank ^ (bank >> 8)).
        auto image = make_rom({.mapper = board.mapper, .prg_size = 0x40000, .chr_size = board.chr_size});
        for (std::size_t bank = 0; bank < board.chr_size / 0x400; ++bank) {
            const auto tag = static_cast<std::uint8_t>((bank & 0xff) ^ ((bank >> 8) * 0xa5));
            std::fill_n(image.chr().begin() + static_cast<std::ptrdiff_t>(bank * 0x400), 0x400, tag);
        }
        const auto chr_tag = [](std::size_t bank_1k) {
            return static_cast<std::uint8_t>((bank_1k & 0xff) ^ ((bank_1k >> 8) * 0xa5));
        };

        auto cart = load(image);
        std::uint64_t cycle = 0;
        require(cart.peek_cpu(0x6000).mask == 0 && cart.peek_cpu(0x7fff).mask == 0,
                "Sachen 8259 has no PRG-RAM");
        check_nt(cart, {0, 1, 0, 1}, "Sachen 8259A/B/C powers on with vertical mirroring");

        // Verify $C101 mask mirroring ($4100, $5100, $6100, $7F00) and ignored addresses.
        sachen_write(cart, 0x5302, 0xf5, 0xf6, cycle); // reg 5 = 6 (upper bits ignored)
        require(cart.peek_cpu(0x8000).value == 24 && cart.peek_cpu(0xe000).value == 27,
                "Sachen 8259 switches 32 KiB PRG via $C101-masked reg 5");
        for (std::uint16_t ignored : {std::uint16_t{0x4020}, std::uint16_t{0x40ff}, std::uint16_t{0x4200},
                                      std::uint16_t{0x5000}, std::uint16_t{0x6000}, std::uint16_t{0x8100},
                                      std::uint16_t{0xc100}}) {
            cart.write_cpu(ignored, 0, cycle++);
            cart.write_cpu(ignored | 1, 0, cycle++);
        }
        require(cart.peek_cpu(0x8000).value == 24, "Addresses outside $C101 == $4100 do not alter registers");

        // Set outer CHR bank (reg 4) and 4 inner CHR banks (regs 0..3) via mirrored addresses.
        sachen_write(cart, 0x4100, 4, 5, cycle);
        sachen_write(cart, 0x6100, 0, 1, cycle);
        sachen_write(cart, 0x7f00, 1, 3, cycle);
        sachen_write(cart, 0x5100, 2, 6, cycle);
        sachen_write(cart, 0x4100, 3, 7, cycle);
        const std::array<unsigned, 4> inner{1, 3, 6, 7};
        for (unsigned slot = 0; slot < 4; ++slot) {
            const unsigned bank6 = (5u << 3) | inner[slot];
            const std::size_t base_1k = (std::size_t(bank6) << (1 + board.shift)) |
                                        ((slot & ((1u << board.shift) - 1)) << 1);
            const std::uint16_t addr = static_cast<std::uint16_t>(slot * 0x800);
            require(cart.read_chr(addr) == chr_tag(base_1k) &&
                    cart.read_chr(addr + 0x400) == chr_tag(base_1k + 1),
                    "Sachen 8259A/B/C applies outer bank and variant CHR shift");
        }

        // Mirroring modes: 0=V, 1=H, 2=(0,1,1,1), 3=1scA.
        sachen_write(cart, 0x4100, 7, 0, cycle);
        check_nt(cart, {0, 1, 0, 1}, "8259A/B/C reg 7 mm=0 selects vertical mirroring");
        sachen_write(cart, 0x4100, 7, 2, cycle);
        check_nt(cart, {0, 0, 1, 1}, "8259A/B/C reg 7 mm=1 selects horizontal mirroring");
        sachen_write(cart, 0x4100, 7, 4, cycle);
        check_nt(cart, {0, 1, 1, 1}, "8259A/B/C reg 7 mm=2 selects (0,1,1,1) mirroring");
        sachen_write(cart, 0x4100, 7, 6, cycle);
        check_nt(cart, {0, 0, 0, 0}, "8259A/B/C reg 7 mm=3 selects 1-screen A mirroring");

        // Simple mode (bit 0 = 1): forces vertical mirroring and uses reg 0 for all 4 slots,
        // while PPU A11/A12 still leak through on A (shift 1) and C (shift 2).
        sachen_write(cart, 0x4100, 7, 7, cycle); // mm=3, s=1
        check_nt(cart, {0, 1, 0, 1}, "8259A/B/C simple mode forces vertical mirroring");
        for (unsigned slot = 0; slot < 4; ++slot) {
            const unsigned bank6 = (5u << 3) | inner[0];
            const std::size_t base_1k = (std::size_t(bank6) << (1 + board.shift)) |
                                        ((slot & ((1u << board.shift) - 1)) << 1);
            const std::uint16_t addr = static_cast<std::uint16_t>(slot * 0x800);
            require(cart.read_chr(addr) == chr_tag(base_1k) &&
                    cart.read_chr(addr + 0x400) == chr_tag(base_1k + 1),
                    "8259A/B/C simple mode uses reg 0 while preserving leaked PPU address lines");
        }

        // Warm reset preserves registers; power cycle resets them.
        cart.reset();
        require(cart.peek_cpu(0x8000).value == 24, "Warm reset preserves Sachen 8259 PRG register");
        cart.power();
        require(cart.peek_cpu(0x8000).value == 0 && cart.read_chr(0) == chr_tag(0),
                "Power cycle resets Sachen 8259 registers");
    }

    // Mapper 141 errata: Q-Boy (2M-RAM-COB) uses 8 KiB unbanked CHR-RAM.
    for (const auto spec : {RomSpec{.mapper = 141, .prg_size = 0x20000, .chr_size = 0, .format = RomFormat::INes},
                            RomSpec{.mapper = 141, .prg_size = 0x20000, .chr_size = 0, .format = RomFormat::Nes2,
                                    .chr_ram = 7}}) {
        auto cart = load(make_rom(spec));
        std::uint64_t cycle = 0;
        sachen_write(cart, 0x4100, 4, 3, cycle);
        sachen_write(cart, 0x4100, 0, 2, cycle);
        sachen_write(cart, 0x4100, 7, 1, cycle); // simple mode on
        for (unsigned bank = 0; bank < 8; ++bank)
            cart.write_chr(static_cast<std::uint16_t>(bank * 0x400), static_cast<std::uint8_t>(0x30 + bank));
        for (unsigned bank = 0; bank < 8; ++bank)
            require(cart.read_chr(static_cast<std::uint16_t>(bank * 0x400)) == 0x30 + bank,
                    "Mapper 141 with 8 KiB CHR-RAM (Q-Boy) keeps pattern memory unbanked");
    }

    for (unsigned mapper : {137u, 138u, 139u, 141u})
        require(!nespole::nes::find_mapper({mapper, 1}), "Unknown Sachen 8259 submappers stay unsupported");
}

void game_doctor_banking() {
    using nespole::nes::Cartridge;
    using nespole::nes::PpuBusPhase;
    using nespole::nes::PpuFetch;
    constexpr unsigned slots[]{0x8000, 0xa000, 0xc000, 0xe000};
    constexpr unsigned initial[][4]{
        {0, 1, 14, 15}, {0, 1, 14, 15}, {0, 1, 30, 31}, {30, 31, 0, 1},
        {0, 1, 2, 3}, {12, 13, 14, 15}, {0, 0, 14, 15}, {0, 1, 14, 15},
    };
    constexpr unsigned switched[][4]{
        {14, 15, 14, 15}, {18, 19, 14, 15}, {14, 15, 30, 31}, {30, 31, 14, 15},
        {8, 9, 10, 11}, {12, 13, 14, 15}, {7, 10, 14, 15}, {6, 11, 14, 15},
    };
    constexpr unsigned chr_after[]{0, 24, 0, 16, 24, 24, 0, 0};
    for (const auto mapper : {561u, 562u}) {
        for (unsigned mode = 0; mode < 8; ++mode) {
            auto image = make_rom({.mapper = mapper, .submapper = mode, .prg_size = 0x40000,
                                   .chr_size = 0x8000, .flags = 1});
            Cartridge cart;
            std::string error;
            require(cart.load(image.bytes, error), error);
            const auto cpu = [&](auto addr) { return cart.peek_cpu(addr).resolve(0xff); };
            for (unsigned i = 0; i < 4; ++i)
                require(cpu(slots[i]) == initial[mode][i], "Doctor power-on submapper PRG mapping");
            require(cart.read_chr(0) == 0 && cart.nametable(0x2400) == 0x400 &&
                    cart.nametable(0x2800) == 0, "Doctor power starts at CHR bank 0 with header mirroring");
            cart.write_cpu(0x8000, 0xa7, 0);
            for (unsigned i = 0; i < 4; ++i)
                require(cpu(slots[i]) == switched[mode][i], "Doctor latch-based PRG switching");
            require(cart.read_chr(0) == chr_after[mode], "Doctor latch-based CHR switching");
            cart.write_chr(0, 0xa5);
            require(cart.read_chr(0) == (mode < 4 ? 0xa5 : chr_after[mode]), "Doctor CHR write protection");
            cart.write_cpu(0x6000, 0x6d, 0);
            require(cpu(0x6000) == 0x6d && cart.fds_disk() == nullptr, "Doctor fixed WRAM without an FDS drive");
        }
        require(!nespole::nes::find_mapper({mapper, 8}), "Undefined Doctor submapper rejected");

        auto image = make_rom({.mapper = mapper, .prg_size = 0x80000,
                               .chr_size = mapper == 562 ? 0x40000u : 0x8000u});
        Cartridge cart;
        std::string error;
        require(cart.load(image.bytes, error), error);
        const auto cpu = [&](auto addr) { return cart.peek_cpu(addr).resolve(0xff); };
        const auto write = [&](auto addr, auto value) { cart.write_cpu(addr, value, 0); };
        write(0xe000, (63 << 2) | 2);
        write(0x43fe, 0x40 | 3);
        require(cpu(0xe000) == (mapper == 562 ? 31 : 63) && cart.read_chr(0) == 24,
                "Doctor advanced PRG windows retain prior writes and see the common CHR bank");
        write(0x8000, (34 << 2) | 1);
        write(0xc000, (51 << 2) | 2);
        require(cpu(0x8000) == (mapper == 562 ? 18 : 34) && cpu(0xc000) == (mapper == 562 ? 19 : 51) &&
                cart.read_chr(0) == 16, "Bung 4M vs Venus 2M banking");
        if (mapper == 562) {
            write(0x4411, 0xc7);
            write(0x4405, 201);
            cart.ppu_bus({0x1400, PpuBusPhase::Address, PpuFetch::BackgroundPattern, 0, 0, 0});
            require(cpu(0xe000) == 63 && cpu(0x4411) == 0xc7 && cpu(0x4405) == 201 &&
                    cpu(0x4420) == 201 && cart.read_chr(0x1400) == 201,
                    "Venus 4M priority and readable 1 KiB CHR mapping");
        }
        write(0x42fc, 0x10);
        const auto bank_data = cpu(0x8000);
        write(0x8000, 0xab);
        require(cpu(0x8000) == 0xab && cart.nametable(0x2000) == 0x400 &&
                cart.nametable(0x2c00) == 0x400, "Unprotected Doctor PRG RAM and one-screen mirroring");
        cart.reset();
        require(cpu(0x8000) == 0xab, "Warm reset keeps PRG RAM and banking");
        write(0x42fe, 0x10);
        write(0x8000, bank_data << 2);
        require(cpu(0x8000) == 0xab, "Protected writes select banks without replacing loaded RAM");
        cart.power();
        require(cpu(0x8000) == 0 && cart.read_chr(0) == 0, "Power reloads Doctor PRG and CHR data");
    }
}

void game_doctor_short_dump() {
    for (const unsigned mapper : {561, 562}) {
        for (const unsigned mode : {0, 2, 5}) {
            auto image = make_rom({.mapper = mapper, .submapper = mode, .prg_size = 0x8000});
            Program program;
            program.store(0x10, 0x5a);
            program.push_back(0x02);
            boot(image, program);

            Runner run(image.bytes);
            require(run.cpu(0xfffc) == 0 && run.cpu(0xfffd) == 0xe1,
                    "Short Doctor PRG image supplies the reset vector in the fixed window");
            run.cycles(20);
            require(run.cpu(0x10) == 0x5a, "Short Doctor PRG image executes its reset handler");
        }
    }
}

void game_doctor_non_power_of_two_prg() {
    for (const unsigned mapper : {561, 562}) {
        auto image = make_rom({.mapper = mapper, .prg_size = 0x18000});
        image.prg()[0x7ffd] = 0x81;
        Program program;
        program.store(0x10, 0x5a);
        program.push_back(0x02);
        boot(image, program);

        Runner run(image.bytes);
        require(run.cpu(0xfffc) == 0 && run.cpu(0xfffd) == 0xe1,
                "A partial Doctor PRG image mirrors its last bank into the fixed window");
        run.cycles(20);
        require(run.cpu(0x10) == 0x5a, "A partial Doctor PRG image executes its reset handler");

        nespole::nes::Cartridge cart;
        std::string error;
        require(cart.load(image.bytes, error), error);
        cart.write_cpu(0xe000, 11 << 2, 0);
        cart.write_cpu(0x43fe, 0, 0);
        require(cart.peek_cpu(0xfffd).resolve(0xff) == 0xe1,
                "A partial Doctor PRG image retains its original bank layout");
    }
}

void game_doctor_irq() {
    using nespole::nes::Cartridge;
    using nespole::nes::PpuBusPhase;
    using nespole::nes::PpuFetch;
    for (const auto mapper : {561u, 562u}) {
        auto image = make_rom({.mapper = mapper, .prg_size = 0x40000});
        Cartridge cart;
        std::string error;
        require(cart.load(image.bytes, error), error);
        const auto write = [&](auto addr, auto value) { cart.write_cpu(addr, value, 0); };
        if (mapper == 561) {
            write(0x4100, 0xfe);
            write(0x4101, 0xff);
            cart.clock_m2(0);
            require(!cart.irq(), "Bung IRQ waits for counter overflow");
            cart.clock_m2(1);
            require(cart.irq(), "Bung IRQ asserts at overflow");
            write(0x4101, 0);
            require(!cart.irq(), "Bung zero high byte acknowledges IRQ");
        } else {
            const auto cpu = [&](auto addr) { return cart.peek_cpu(addr).resolve(0xff); };
            write(0x440c, 0);
            write(0x440d, 2);
            write(0x440c, 0x80);
            cart.clock_m2(0);
            require(!cart.irq() && cpu(0x440d) == 1, "Venus M2 increments the readable counter");
            cart.ppu_bus({0x1000, PpuBusPhase::Address, PpuFetch::BackgroundPattern, 0, 0, 0});
            require(cart.irq() && cpu(0x440d) == 2, "Venus PA12 rise reaches the programmed target");
            write(0x440d, 4);
            cart.ppu_bus({0x1400, PpuBusPhase::Read, PpuFetch::BackgroundPattern, 1, 0, 0});
            cart.clock_m2(1);
            require(!cart.irq() && cpu(0x440d) == 3, "Venus retarget acknowledges without resetting the counter");
            cart.clock_m2(2);
            require(cart.irq(), "Venus IRQ can fire again at a later target");
            write(0x440c, 0);
            cart.clock_m2(3);
            require(!cart.irq() && cpu(0x440c) == 0x80 && cpu(0x440d) == 0,
                    "Venus positive target disables and resets counter");
        }
        write(0x4025, 0x80);
        for (unsigned i = 0; i < 149; ++i) cart.clock_m2(i);
        require(!cart.irq(), "Doctor disk timing does not fire before the byte period");
        cart.clock_m2(149);
        require(cart.irq(), "Doctor disk timing IRQ works without a drive");
        write(0x4024, 0);
        for (unsigned i = 0; i < 148; ++i) cart.clock_m2(i);
        require(!cart.irq(), "Disk data write acknowledges the timing IRQ");
        cart.clock_m2(148);
        require(cart.irq(), "Doctor disk timing preserves fractional cycles");
        cart.reset();
        require(!cart.irq(), "Doctor warm reset clears IRQs");
    }
}

void game_doctor_trainer() {
    for (const unsigned mapper : {561, 562}) {
        for (const unsigned address : {0x0345, 0x7567}) {
            auto image = make_rom({.mapper = mapper, .prg_size = 0x20000, .chr_size = 0});
            const std::array<std::uint8_t, 6> main{0xa9, 2, 0x8d, 1, 0x60, 0x02};
            std::ranges::copy(main, image.prg().begin());
            image.prg()[0x1fffc] = 0;
            image.prg()[0x1fffd] = 0x80;
            image.bytes[14] = 1;
            const auto low = static_cast<std::uint8_t>(address);
            const auto high = static_cast<std::uint8_t>(address >> 8);
            const std::array<std::uint8_t, 10> misc{low, high, low, high, 0xa9, 1, 0x8d, 0, 0x60, 0x60};
            image.bytes.insert(image.bytes.end(), misc.begin(), misc.end());
            Runner run(image.bytes);
            const auto trace = run.cycles(60);
            std::vector<BusWrite> writes;
            std::ranges::copy_if(trace.writes, std::back_inserter(writes), [](const auto& w) { return w.address >= 0x6000; });
            require(writes.size() == 2 && writes[0].address == 0x6000 &&
                    run.cpu(0x6000) == 1 && run.cpu(0x6001) == 2,
                    "Doctor executes the arbitrary-offset trainer before the game's reset handler");
            const auto state = run.save();
            run.nes.power();
            require(run.nes.debug_write(MemorySpace::Wram, 0, 0), "Alter Doctor WRAM before restoring state");
            run.restore(state);
            require(run.cpu(0x6000) == 1 && run.cpu(0x6001) == 2, "Doctor state restores work RAM");
        }
    }
}

void game_doctor_frame_irq() {
    for (const unsigned mapper : {0, 561, 562}) {
        for (const bool write_frame_counter : {false, true}) {
            auto image = make_rom({.mapper = mapper, .prg_size = mapper ? 0x20000u : 0x8000u});
            Program program;
            if (write_frame_counter) {
                program.insert(program.end(), {0xa5, 0x11, 0xd0, 0x07, 0xe6, 0x11});
                program.store(0x4017, 0);
            }
            program.insert(program.end(), {0x58, 0x4c, std::uint8_t(program.size() + 1), 0xe1});
            boot(image, program);
            const Bytes handler{0xe6, 0x10, 0x40};
            std::ranges::copy(handler, image.prg().end() - 0x1e00);
            image.prg()[image.prg_size - 2] = 0;
            image.prg()[image.prg_size - 1] = 0xe2;

            Runner run(image.bytes);
            run.cycles(32000);
            require((run.cpu(0x10) != 0) == (mapper == 0 || write_frame_counter),
                    "Doctor boot inhibits the APU frame IRQ until the game enables it");
            require(run.nes.debug_write(MemorySpace::Cpu, 0x10, 0), "Clear the frame IRQ test marker");
            run.nes.reset();
            run.cycles(32000);
            require((run.cpu(0x10) != 0) == (mapper == 0 || write_frame_counter),
                    "Warm reset preserves the Doctor frame IRQ setting without rerunning BIOS");
        }
    }
}

void game_doctor_legacy_trainer() {
    for (const unsigned mapper : {561, 562}) {
        auto image = make_rom({.mapper = mapper, .prg_size = 0x20000, .chr_size = 0});
        const Bytes main{0xe6, 0x10, 0x02};
        boot(image, main);
        image.bytes[6] |= 4;
        image.bytes.insert(image.bytes.begin() + 16, 512, 0x02);
        const Bytes trainer{0xa9, 0x40, 0x85, 0x10, 0x60};
        std::ranges::copy(trainer, image.bytes.begin() + 16 + 3);

        Runner run(image.bytes);
        run.cycles(60);
        require(run.cpu(0x10) == 0x41, "A legacy Doctor trainer calls $7003 before the reset handler");
    }
}

void game_doctor_battery_trainer() {
    for (const unsigned mapper : {561, 562}) {
        auto image = make_rom({.mapper = mapper, .prg_size = 0x20000, .chr_size = 0, .flags = 2});
        const Bytes main{0xe6, 0x10, 0x02};
        boot(image, main);
        image.bytes[6] |= 4;
        image.bytes.insert(image.bytes.begin() + 16, 512, 0);
        const Bytes trainer{0xa9, 0x40, 0x85, 0x10, 0x60};
        std::ranges::copy(trainer, image.bytes.begin() + 16 + 3);

        Runner saved(image.bytes);
        require(saved.nes.debug_write(MemorySpace::Cpu, 0x7003, 0x02) &&
                saved.nes.debug_write(MemorySpace::Cpu, 0x6000, 0x6c),
                "Prepare battery data with a stale trainer opcode");
        for (const unsigned format : {0, 1, 2}) {
            Runner run(image.bytes);
            const auto raw = saved.nes.battery_ram();
            const bool restored = format == 0 ? run.nes.load_battery(raw) :
                format == 1 ? run.nes.load_battery_file(raw) : run.nes.load_battery_file(saved.nes.save_battery_file());
            require(restored && run.cpu(0x6000) == 0x6c && run.cpu(0x7003) == 0xa9,
                    "Battery restore preserves saved data outside the Doctor trainer");
            run.cycles(60);
            require(run.cpu(0x10) == 0x41, "The ROM trainer executes despite stale battery data");
        }
    }
}

void sachen_8259_d() {
    // Mapper 137 (8259D / The Great Wall): test erroneous 4-screen header flag ignored,
    // 4x1 KiB CHR banking + fixed last 4 KiB, upper bits in reg 4 & reg 6, simple mode, and Runner state.
    auto image = make_rom({.mapper = 137, .prg_size = 0x20000, .chr_size = 0x8000,
                           .format = RomFormat::INes, .flags = 8});
    Program program;
    program.store(0x4100, 5); program.store(0x4101, 2); // PRG bank 2
    program.store(0x4100, 0); program.store(0x4101, 3); // CHR slot 0 = 0b00011 (3)
    program.store(0x4100, 1); program.store(0x4101, 5); // CHR slot 1 low = 5
    program.store(0x4100, 2); program.store(0x4101, 2); // CHR slot 2 low = 2
    program.store(0x4100, 3); program.store(0x4101, 6); // CHR slot 3 low = 6
    program.store(0x6100, 4); program.store(0x6101, 5); // B=1, C=0, D=1 -> slot1+=16, slot2+=0, slot3+=16
    program.store(0x7f00, 6); program.store(0x7f01, 1); // E=1 -> slot3+=8
    program.store(0x4100, 7); program.store(0x4101, 2); // mm=1, s=0 -> Vertical (The Great Wall)
    program.push_back(0x02);
    // Put the same program at the start of bank 0 and bank 2 so switching PRG mid-program continues cleanly.
    boot(image, program, true);
    for (std::size_t b = 1; b < 4; ++b)
        std::copy_n(image.prg().begin(), 0x400, image.prg().begin() + static_cast<std::ptrdiff_t>(b * 0x8000));
    // Tag $C000 in each 32 KiB PRG bank so we can verify PRG bank switching cleanly.
    for (std::size_t b = 0; b < 4; ++b)
        image.prg()[b * 0x8000 + 0x4000] = static_cast<std::uint8_t>(0xa0 + b);

    Runner run(image.bytes);
    run.cycles(200);
    require(run.cpu(0xc000) == 0xa2, "8259D switches 32 KiB PRG bank via CPU program");
    require(run.ppu(0x0000) == 3 && run.ppu(0x0400) == 21 &&
            run.ppu(0x0800) == 2 && run.ppu(0x0c00) == 30,
            "8259D combines reg 0..3 with reg 4 (B/C/D) and reg 6 (E) for 1 KiB CHR banks");
    require(run.ppu(0x1000) == 28 && run.ppu(0x1400) == 29 &&
            run.ppu(0x1800) == 30 && run.ppu(0x1c00) == 31,
            "8259D fixes $1000-$1FFF to the last 4 KiB of CHR ROM");

    // Verify mirroring via PPU nametable writes (Vertical when reg 7 = 2, ignoring header 4-screen bit).
    require(run.nes.debug_write(MemorySpace::Ppu, 0x2005, 0x42) &&
            run.ppu(0x2805) == 0x42 && run.ppu(0x2405) != 0x42,
            "8259D reg 7 = 2 selects vertical mirroring even when header 4-screen bit is set");

    // Save-state round-trip, warm reset, and power cycle.
    const auto saved = run.save();
    run.nes.power();
    require(run.cpu(0xc000) == 0xa0 && run.ppu(0x0000) == 0 && run.ppu(0x0c00) == 0,
            "8259D power cycle resets PRG and CHR registers");
    run.restore(saved);
    require(run.cpu(0xc000) == 0xa2 && run.ppu(0x0400) == 21 && run.ppu(0x0c00) == 30,
            "8259D save state restores all registers");
    run.nes.reset();
    require(run.cpu(0xc000) == 0xa2 && run.ppu(0x0c00) == 30,
            "8259D warm reset preserves registers");

    // Direct Cartridge verification of all 8259D mirroring modes and simple mode upper-bit preservation.
    nespole::nes::Cartridge cart;
    std::string error;
    require(cart.load(image.bytes, error), error);
    std::uint64_t cycle = 0;
    const auto check_nt = [&](std::array<unsigned, 4> pages, std::string_view message) {
        for (unsigned i = 0; i < 4; ++i)
            require(cart.nametable(0x2000 + i * 0x400) == pages[i] * 0x400, message);
    };
    check_nt({0, 0, 1, 1}, "8259D powers on with horizontal mirroring");
    sachen_write(cart, 0x4100, 7, 2, cycle);
    check_nt({0, 1, 0, 1}, "8259D reg 7 mm=1 selects vertical mirroring");
    sachen_write(cart, 0x4100, 7, 4, cycle);
    check_nt({0, 1, 1, 1}, "8259D reg 7 mm=2 selects (0,1,1,1) mirroring");
    sachen_write(cart, 0x4100, 7, 6, cycle);
    check_nt({0, 0, 0, 0}, "8259D reg 7 mm=3 selects 1-screen A mirroring");

    // Simple mode on 8259D: forces H mirroring, reg 0 supplies low 3 bits for all 4 slots,
    // while external 74-series upper bits (reg 4 B/C/D and reg 6 E) still apply.
    sachen_write(cart, 0x4100, 0, 4, cycle);
    sachen_write(cart, 0x4100, 1, 1, cycle);
    sachen_write(cart, 0x4100, 2, 2, cycle);
    sachen_write(cart, 0x4100, 3, 3, cycle);
    sachen_write(cart, 0x4100, 4, 7, cycle); // B=1, C=1, D=1
    sachen_write(cart, 0x4100, 6, 1, cycle); // E=1
    sachen_write(cart, 0x4100, 7, 3, cycle); // mm=1, s=1 -> simple mode forces H
    check_nt({0, 0, 1, 1}, "8259D simple mode forces horizontal mirroring");
    require(cart.read_chr(0x0000) == 4 && cart.read_chr(0x0400) == 20 &&
            cart.read_chr(0x0800) == 20 && cart.read_chr(0x0c00) == 28 &&
            cart.read_chr(0x1000) == 28 && cart.read_chr(0x1c00) == 31,
            "8259D simple mode uses reg 0 for low bits while keeping external upper bits and fixed last 4 KiB");

    // Verify every 1 KiB bank 0..31 is reachable in slot 3.
    sachen_write(cart, 0x4100, 7, 0, cycle);
    for (unsigned b = 0; b < 32; ++b) {
        sachen_write(cart, 0x4100, 3, b & 7, cycle);
        sachen_write(cart, 0x4100, 6, (b >> 3) & 1, cycle);
        sachen_write(cart, 0x4100, 4, ((b >> 4) & 1) << 2, cycle);
        require(cart.read_chr(0x0c00) == b, "8259D slot 3 can address all 32 1 KiB CHR banks");
    }
}

void sachen_fixed_nametables(const nespole::nes::Cartridge& cart, bool vertical) {
    for (unsigned page = 0; page < 4; ++page)
        require(cart.nametable(0x2000 + page * 0x400) == (vertical ? page & 1 : page >> 1) * 0x400,
                "Sachen expansion board retains its header nametable wiring");
}

void sachen_discrete(unsigned mapper) {
    using nespole::nes::MapperBusTestAccess;
    const bool sa72008 = mapper == 133;
    auto image = make_rom({.mapper = mapper, .prg_size = sa72008 ? 0x10000u : 0x8000u,
                           .chr_size = sa72008 ? 0x8000u : 0x4000u, .format = RomFormat::INes,
                           .flags = unsigned(sa72008)});
    Runner run(image.bytes);
    auto& cart = MapperBusTestAccess::cartridge(run.nes);
    const auto write = [&](std::uint16_t a, std::uint8_t value) { MapperBusTestAccess::write(run.nes, a, value); };
    const auto switched = [&] { return run.cpu(0x8000) == (sa72008 ? 4 : 0) &&
                                      run.ppu(0) == (sa72008 ? 24 : 8); };

    require(run.cpu(0x8000) == 0 && run.ppu(0) == 0, "Sachen discrete latch powers on in bank zero");
    write(0x5ffc, 0xff);
    require(switched(), "Sachen discrete latch decodes a $4100 mirror and masks unused data pins");
    for (const std::uint16_t a : {0x40ff, 0x5200, 0x6100, 0xc100}) write(a, 0);
    require(switched(), "Sachen discrete latch ignores writes outside the $E100 decode");
    require(cart.peek_cpu(0x4100).mask == 0 && cart.peek_cpu(0x6000).mask == 0,
            "Sachen discrete latch leaves expansion and WRAM reads floating");
    sachen_fixed_nametables(cart, sa72008);

    const auto saved = run.save();
    run.nes.reset();
    require(switched(), "Warm reset preserves the Sachen discrete latch");
    run.nes.power();
    require(run.cpu(0x8000) == 0 && run.ppu(0) == 0, "Power cycle clears the Sachen discrete latch");
    run.restore(saved);
    require(switched(), "Save state restores the Sachen discrete latch");
}

void sachen_protection() {
    using nespole::nes::MapperBusTestAccess;
    auto image = make_rom({.mapper = 143, .flags = 1});
    Runner run(image.bytes);
    auto& cart = MapperBusTestAccess::cartridge(run.nes);
    const auto check = [&] {
        require(run.cpu(0x8000) == 0 && run.cpu(0xc000) == 2 && run.ppu(0x1c00) == 7,
                "Sachen 143 has fixed NROM-like PRG and CHR mapping");
        const auto data = cart.peek_cpu(0x5fe9);
        require(data.mask == 0x3f && data.value == 0x16,
                "Sachen 143 drives the complement of A0-A5 on D0-D5");
        MapperBusTestAccess::write(run.nes, 0, 0x80);
        require(MapperBusTestAccess::read(run.nes, 0x5fe9) == 0x96,
                "Sachen 143 leaves D6-D7 to the CPU bus");
        require(cart.peek_cpu(0x4200).mask == 0 && cart.peek_cpu(0x6100).mask == 0,
                "Sachen 143 only drives reads decoded by $E100");
        sachen_fixed_nametables(cart, true);
    };
    check();
    MapperBusTestAccess::write(run.nes, 0x4100, 0xff);
    MapperBusTestAccess::write(run.nes, 0x8000, 0xff);
    check();
    run.nes.reset();
    check();
    run.nes.power();
    check();
}

void sachen_jv001(unsigned mapper) {
    using nespole::nes::MapperBusTestAccess;
    const bool sachen3018 = mapper == 147;
    const unsigned shift = sachen3018 ? 2 : 0;
    auto image = make_rom({.mapper = mapper, .prg_size = sachen3018 ? 0x20000u : 0x10000u,
                           .chr_size = sachen3018 ? 0x20000u : 0x10000u, .flags = unsigned(sachen3018)});
    Runner run(image.bytes);
    auto& cart = MapperBusTestAccess::cartridge(run.nes);
    const auto write = [&](std::uint16_t a, unsigned value) {
        MapperBusTestAccess::write(run.nes, a, (value << shift) | (sachen3018 ? 3 : 0xc0));
    };
    const auto readback = [&](std::uint16_t a, unsigned value) {
        const auto data = cart.peek_cpu(a);
        require(data.mask == (0x3f << shift) && data.value == (value << shift) &&
                cart.read_cpu(a, 0xff).resolve(0xff) == ((value << shift) | (sachen3018 ? 3 : 0xc0)),
                "JV001 connects only its six data pins and exposes register readback on every low offset");
    };
    const auto power_banks = [&] { return run.cpu(0x8000) == 0 && run.ppu(0) == 0; };
    const auto switched = [&] { return run.cpu(0x8000) == (sachen3018 ? 12 : 4) &&
                                      run.ppu(0) == (sachen3018 ? 80 : 40); };

    require(power_banks(), "JV001 powers on in bank zero");
    readback(0x4100, 0x30);
    write(0x4101, 0);
    write(0x5ff6, 0x35);
    readback(0x4102, 0);
    write(0x6100, 0);
    readback(0x4100, 0);
    write(0x5100, 0);
    readback(0x4101, 0x35);
    require(power_banks(), "JV001 does not publish the new banks until a high write");
    write(0xe123, 0);
    require(switched(), "JV001 publishes board-specific PRG and CHR banks on a high write");
    require(cart.peek_cpu(0x6100).mask == 0 && cart.peek_cpu(0x5000).mask == 0,
            "JV001 leaves unselected expansion reads floating");
    sachen_fixed_nametables(cart, sachen3018);

    write(0x4101, 1);
    readback(0x4100, 0x05);
    write(0x4102, 0x30);
    write(0x4100, 0);
    readback(0x4102, 0x0f);
    write(0x4103, 1);
    const auto saved = run.save();
    write(0x4100, 0);
    readback(0x4103, 0);
    require(switched(), "JV001 increment and inversion do not change already-published banks");
    write(0x8000, 0);
    require(run.cpu(0x8000) == (sachen3018 ? 8 : 4) && run.ppu(0) == (sachen3018 ? 64 : 0),
            "JV001 increments modulo 16 without carrying to the upper register bits");

    run.nes.power();
    readback(0x4100, 0x30);
    require(power_banks(), "Power cycle clears JV001 output and restores inversion");
    run.restore(saved);
    run.nes.reset();
    readback(0x4103, 0x0f);
    require(switched(), "Save state and warm reset preserve the JV001 register and output latch");
    write(0x4100, 0);
    readback(0x4103, 0);
}

void sachen_3018_discrete() {
    using nespole::nes::MapperBusTestAccess;
    auto image = make_rom({.mapper = 147, .prg_size = 0x10000, .chr_size = 0x20000});
    image.prg()[0x8000 + 0x4102] = 0x18;
    Runner run(image.bytes);
    auto& cart = MapperBusTestAccess::cartridge(run.nes);
    const auto write = [&](std::uint16_t a, std::uint8_t value) { MapperBusTestAccess::write(run.nes, a, value); };

    write(0x6102, 0x7f);
    require(run.cpu(0x8000) == 4 && run.ppu(0) == 120, "64 KiB Sachen 3018 directly latches $4102 mirrors");
    write(0x4101, 0);
    write(0x4103, 0);
    write(0x8102, 0);
    require(run.cpu(0x8000) == 4 && run.ppu(0) == 120 && cart.peek_cpu(0x4102).mask == 0,
            "64 KiB Sachen 3018 ignores non-latch writes and has no protection readback");
    write(0xc102, 0xfc);
    require(run.cpu(0x8000) == 0 && run.ppu(0) == 24,
            "64 KiB Sachen 3018 ANDs high-mirror writes with the mapped PRG byte");
    sachen_fixed_nametables(cart, false);
    run.nes.reset();
    require(run.ppu(0) == 24, "Warm reset preserves 64 KiB Sachen 3018 banking");
    run.nes.power();
    require(run.ppu(0) == 0, "Power cycle clears the 64 KiB Sachen 3018 latch");
}

void sachen_high_latch(unsigned mapper) {
    using nespole::nes::MapperBusTestAccess;
    const bool sa0036 = mapper == 149;
    auto image = make_rom({.mapper = mapper, .prg_size = sa0036 ? 0x8000u : 0x10000u,
                           .chr_size = sa0036 ? 0x4000u : 0x10000u, .format = RomFormat::INes,
                           .flags = unsigned(sa0036)});
    auto prg = image.prg();
    prg[0x0123] = prg[0x8123 % prg.size()] = 0xff;
    prg[0xc456 % prg.size()] = sa0036 ? 0x7f : 0x02;
    Runner run(image.bytes);
    auto& cart = MapperBusTestAccess::cartridge(run.nes);
    const auto write = [&](std::uint16_t a, std::uint8_t value) { MapperBusTestAccess::write(run.nes, a, value); };
    const auto banks = [&](unsigned prg_bank, unsigned chr_bank) {
        return run.cpu(0x8000) == prg_bank * 4 && run.ppu(0) == chr_bank * 8;
    };
    const auto switched = [&] { return sa0036 ? banks(0, 1) : banks(1, 5); };

    require(banks(0, 0), "Sachen high latch powers on in bank zero");
    write(0x8123, 0xfd);
    require(switched(), "Sachen high latch decodes the whole PRG-ROM range");
    for (const std::uint16_t a : {0x4100, 0x5ffc, 0x6100}) write(a, 0);
    require(switched(), "Sachen high latch ignores expansion and WRAM writes");
    require(cart.peek_cpu(0x4100).mask == 0 && cart.peek_cpu(0x6000).mask == 0,
            "Sachen high latch boards have no expansion readback or PRG-RAM");
    sachen_fixed_nametables(cart, sa0036);

    const auto saved = run.save();
    run.nes.reset();
    require(switched(), "Warm reset preserves the Sachen high latch");
    write(0xc456, 0xff);
    require(sa0036 ? banks(0, 0) : banks(0, 2), "Sachen high latch ANDs writes with the mapped PRG byte");
    run.nes.power();
    require(banks(0, 0), "Power cycle clears the Sachen high latch");
    run.restore(saved);
    require(switched(), "Save state restores the Sachen high latch");
}

void sachen_street_heroes() {
    using namespace nespole::nes;
    auto image = make_rom({.mapper = 262, .prg_size = 0x80000, .chr_size = 0x80000, .flags = 8});
    std::ranges::fill(image.chr().first(0x40000), 0x20);
    std::ranges::fill(image.chr().last(0x40000), 0x30);
    Runner run(image.bytes);
    auto& cart = MapperBusTestAccess::cartridge(run.nes);
    require(cart.dip_count() == 1 && cart.peek_cpu(0x4100).resolve(0xff) == 0x7f &&
            cart.set_dip(1) && cart.read_cpu(0x4100, 0x56).resolve(0x56) == 0xd6 &&
            !cart.peek_cpu(0x4101).mask, "Street Heroes drives only the title jumper pin at $4100");
    cart.write_cpu(0x4100, 0x0a, 0);
    require(run.ppu(0x0000) == 0x30 && run.ppu(0x0800) == 0x20 &&
            run.ppu(0x1000) == 0x20 && run.ppu(0x1800) == 0x30,
            "Street Heroes applies CHR-ROM A18 to the wired 2 KiB quadrants");
    cart.write_cpu(0x8000, 0x80, 1);
    require(run.ppu(0) == 0x30 && run.ppu(0x1000) == 0x20,
            "Street Heroes outer CHR lines follow physical PPU quadrants in inverted MMC3 mode");
    cart.write_cpu(0x4100, 0x40, 2);
    cart.write_chr(0x0033, 0x12);
    cart.write_chr(0x1033, 0x34);
    require(run.ppu(0x0033) == 0x12 && run.ppu(0x1033) == 0x34,
            "Street Heroes exposes a linear 8 KiB CHR-RAM independently of MMC3 banking");
    std::array<std::uint8_t, 0x800> ciram{};
    cart.write_cpu(0xa000, 1, 3);
    for (unsigned i = 0; i < 4; ++i)
        require(cart.write_nametable(0x2000 + i * 0x400, 0x41 + i, ciram),
                "Street Heroes has four writable nametables");
    for (unsigned i = 0; i < 4; ++i)
        require(cart.read_nametable(0x2000 + i * 0x400, ciram, 0) == 0x41 + i,
                "Street Heroes ignores the MMC3 mirror register");
    const auto saved = run.save();
    cart.reset();
    require(run.ppu(0x1033) == 0x34 && cart.dip_value() == 1,
            "Street Heroes warm reset retains the expansion latch and physical jumper");
    cart.power();
    require(run.ppu(0) == 0x20, "Street Heroes powers on with CHR-ROM selected");
    run.restore(saved);
    require(run.ppu(0x1033) == 0x34, "Street Heroes save state restores the CHR-RAM selection and contents");
}

void sachen_89433() {
    using namespace nespole::nes;
    const auto image = make_rom({.mapper = 403, .prg_size = 0x100000, .chr_size = 0, .chr_ram = 9});
    Runner run(image.bytes);
    auto& cart = MapperBusTestAccess::cartridge(run.nes);
    require(cart.nametable(0x2400) == 0x400 && run.cpu(0xc000) == 2 &&
            cart.peek_cpu(0x6000).resolve(0xff) == 0,
            "Sachen 89433 powers on in vertical NROM-256 mode with a zero-filled $6000 read window");
    cart.write_cpu(0x5ffd, 2, 0);
    cart.write_chr(0x0134, 0xa2);
    cart.write_cpu(0x8000, 1, 1);
    require(run.ppu(0x0134) == 0xa2, "Sachen 89433 high CHR writes are disabled at power");
    cart.write_cpu(0x5ffc, 0x8e, 2);
    require(run.cpu(0x8000) == 12 && run.cpu(0xc000) == 14,
            "Sachen 89433 uses the PRG latch's upper bank pins in NROM-256 mode");
    cart.write_cpu(0x5ffe, 0x15, 3);
    require(run.cpu(0x8000) == 14 && run.cpu(0xc000) == 14 && cart.nametable(0x2400) == 0,
            "Sachen 89433 can mirror a 16 KiB PRG bank and horizontally mirror CIRAM");
    cart.write_cpu(0x8000, 0xfc, 4);
    require(!run.ppu(0x0134), "Sachen 89433 mode bit 2 enables high writes to the CHR latch");
    cart.write_cpu(0xffff, 0xfe, 5);
    cart.write_cpu(0x5fff, 0, 6);
    cart.write_cpu(0x4001, 0, 7);
    require(run.ppu(0x0134) == 0xa2 && run.cpu(0xc000) == 14,
            "Sachen 89433 high writes select masked CHR banks and unconnected registers are ignored");
    const auto saved = run.save();
    cart.reset();
    require(run.cpu(0xc000) == 2 && !run.ppu(0x0134) && cart.nametable(0x2400) == 0x400,
            "Sachen 89433 warm reset clears the three latches");
    run.restore(saved);
    require(run.cpu(0x8000) == 14 && run.ppu(0x0134) == 0xa2,
            "Sachen 89433 save state restores latches and CHR-RAM");
}

void sachen_zhongguo_daheng() {
    using namespace nespole::nes;
    const auto image = make_rom({.mapper = 512, .prg_size = 0x40000, .chr_size = 0x40000,
                                 .flags = 2, .prg_ram = 0x70, .chr_ram = 7});
    Runner run(image.bytes);
    auto& cart = MapperBusTestAccess::cartridge(run.nes);
    std::array<std::uint8_t, 0x800> ciram{};
    cart.write_cpu(0x8000, 2, 0);
    cart.write_cpu(0x8001, 14, 1);
    require(run.ppu(0x1000) == 14, "Sachen 512 starts in MMC3-banked CHR-ROM mode");
    cart.write_cpu(0xa001, 0, 2);
    cart.write_cpu(0x6100, 0x41, 3);
    cart.write_cpu(0xa001, 0x40, 4);
    cart.write_cpu(0x6100, 0, 5);
    require(run.cpu(0x6100) == 0x41 && !run.nes.save_battery_file().empty() && run.ppu(0x1000) == 14,
            "Sachen 512 WRAM ignores the enable bit, honors write protect, and doesn't decode as a latch");
    cart.write_cpu(0xa000, 0, 6);
    cart.write_nametable(0x2400, 0x51, ciram);
    cart.write_cpu(0x5f00, 1, 7);
    for (unsigned i = 0; i < 4; ++i)
        require(cart.write_nametable(0x2000 + i * 0x400, 0x61 + i, ciram),
                "Sachen 512 maps four separate cartridge nametables in mode 1");
    require(run.ppu(0x1000) == 14, "Sachen 512 leaves MMC3 CHR-ROM active with cartridge nametables");
    cart.write_cpu(0x4100, 3, 8);
    cart.write_chr(0x0123, 0x72);
    require(run.ppu(0x1123) == 0x72 && cart.read_nametable(0x2400, ciram, 0) == 0x51,
            "Sachen 512 CHR-RAM mode mirrors 4 KiB and restores CIRAM");
    const auto saved = run.save();
    cart.write_cpu(0x4100, 1, 9);
    for (unsigned i = 0; i < 4; ++i)
        require(cart.read_nametable(0x2000 + i * 0x400, ciram, 0) == 0x61 + i,
                "Sachen 512's cartridge nametables survive use of separate CHR-RAM");
    cart.reset();
    require(cart.read_nametable(0x2400, ciram, 0) == 0x51 && run.cpu(0x6100) == 0x41,
            "Sachen 512 warm reset restores MMC3 mode without clearing battery WRAM");
    run.restore(saved);
    require(run.ppu(0x1123) == 0x72, "Sachen 512 save state restores its CHR-RAM mode");
    cart.write_cpu(0xc000, 0, 10);
    cart.write_cpu(0xc001, 0, 11);
    cart.write_cpu(0xe001, 0, 12);
    cart.ppu_bus({0, PpuBusPhase::Address, PpuFetch::None, 39, 0, 0});
    for (unsigned cycle = 13; cycle < 16; ++cycle) cart.clock_m2(cycle);
    cart.ppu_bus({0x1000, PpuBusPhase::Address, PpuFetch::None, 48, 0, 9});
    require(cart.irq(), "Sachen 512 keeps clocking the MMC3 IRQ from PPU A12 in CHR-RAM mode");
}

void sachen_sa9602b() {
    using namespace nespole::nes;
    const auto image = make_rom({.mapper = 513, .prg_size = 0x180000, .chr_size = 0, .flags = 2, .chr_ram = 9});
    Runner run(image.bytes);
    auto& cart = MapperBusTestAccess::cartridge(run.nes);
    auto bank = [&](std::uint8_t select, std::uint8_t value) {
        cart.write_cpu(0x8000, select, 0);
        cart.write_cpu(0x8001, value, 1);
    };
    bank(6, 5);
    bank(7, 9);
    bank(2, 0x71);
    cart.write_chr(0x1000, 0xa1);
    require(run.cpu(0x8000) == 69 && run.cpu(0xa000) == 73 &&
            run.cpu(0xc000) == 62 && run.cpu(0xe000) == 63,
            "Sachen SA-9602B takes the outer PRG bank from CHR writes, excluding fixed banks");
    bank(0x42, 0xd1);
    require(run.cpu(0x8000) == 62 && run.cpu(0xa000) == 137 && run.cpu(0xc000) == 133 &&
            run.cpu(0xe000) == 63 && run.ppu(0x1000) == 0xa1,
            "Sachen SA-9602B aliases outer bank 3, honors PRG inversion, and disconnects CHR bit 5");
    bank(0x42, 0x10);
    require(run.ppu(0x1000) == 0 && run.cpu(0xc000) == 5,
            "Sachen SA-9602B switches the CHR-RAM bank independently of its outer PRG lines");
    const auto battery = run.nes.save_battery_file();
    require(!battery.empty() && run.nes.battery_ram().empty(),
            "Sachen SA-9602B persists CHR-RAM without creating PRG-RAM");
    Runner fresh(image.bytes);
    auto& fresh_cart = MapperBusTestAccess::cartridge(fresh.nes);
    require(fresh.nes.load_battery_file(battery), "Sachen SA-9602B battery file can be loaded");
    fresh_cart.write_cpu(0x8000, 2, 0);
    fresh_cart.write_cpu(0x8001, 0x91, 1);
    require(fresh.ppu(0x1000) == 0xa1, "Sachen SA-9602B restores upper CHR-RAM banks from battery");
    const auto saved = fresh.save();
    fresh_cart.power();
    require(fresh.cpu(0x8000) == 0, "Sachen SA-9602B clears outer PRG banking at power");
    fresh.restore(saved);
    require(fresh.cpu(0x8000) == 128 && fresh.ppu(0x1000) == 0xa1,
            "Sachen SA-9602B save state restores outer PRG banking and CHR RAM");
}

void racermate() {
    using namespace nespole::nes;
    const auto image = make_rom({.mapper = 168, .prg_size = 0x10000, .chr_size = 0,
                                 .format = RomFormat::INes, .flags = 2});
    Runner run(image.bytes);
    auto& cart = MapperBusTestAccess::cartridge(run.nes);
    const auto pattern_read = [&cart](std::uint16_t address) {
        return cart.read_ppu({address, PpuBusPhase::Read, PpuFetch::CpuData, 0, 0, 0}, {}, 0x6e);
    };
    cart.power();
    std::uint64_t cycle = 0;
    const auto clock = [&](unsigned count) {
        for (unsigned i = 0; i < count; ++i) cart.clock_m2(cycle++);
    };
    require(run.cpu(0x8000) == 0 && run.cpu(0xc000) == 6 && cart.peek_cpu(0x6000).mask == 0,
            "Racermate starts at PRG bank 0 with the last bank fixed and no work RAM");
    require(cart.nametable(0x2000) == cart.nametable(0x2800) &&
            cart.nametable(0x2000) != cart.nametable(0x2400), "Racermate mirroring is hardwired vertical");
    cart.write_chr(0x0023, 0x5a);
    require(pattern_read(0x1023) == 0x5a, "Racermate's two CHR windows alias bank 0 at power");
    cart.write_cpu(0x8001, 0x7f, cycle);
    require(run.cpu(0x8000) == 2 && run.cpu(0xffff) == 7 && pattern_read(0x0023) == 0x5a,
            "Racermate selects PRG through the entire lower register window without bus conflicts");
    require(!MapperBusTestAccess::write_pattern(cart, 0x1023, 0xff) && pattern_read(0x1023) == 0x6e,
            "Protected battery CHR RAM floats on reads and ignores writes");

    clock(1023);
    require(!cart.irq(), "Racermate starts counting at power but does not assert IRQ before 1024 M2 cycles");
    clock(1);
    require(cart.irq(), "Racermate asserts IRQ on the 1024th M2 cycle");
    clock(1023);
    require(cart.irq(), "Racermate IRQ remains high until bit 10 clears");
    clock(1);
    require(!cart.irq(), "Racermate IRQ auto-acknowledges after another 1024 M2 cycles");
    clock(1024);
    require(cart.irq(), "Racermate IRQ repeats while enabled");
    cart.write_cpu(0xc000, 0x04, cycle);
    require(!cart.irq(), "Racermate acknowledges IRQ immediately on D2 high, even with A7 low");
    clock(2049);
    require(!cart.irq() && pattern_read(0x1023) == 0x6e,
            "Racermate freezes IRQ at zero without unlocking RAM on the rising edge");
    cart.write_cpu(0xffff, 0x00, cycle);
    require(pattern_read(0x1023) == 0, "Racermate unlocks RAM on a D2 falling edge, even with A7 high");
    for (unsigned bank = 0; bank < 16; ++bank) {
        cart.write_cpu(0xbfff, 0x80 | bank, cycle);
        cart.write_chr(0x1023, 0x20 + bank);
    }
    for (unsigned bank = 0; bank < 16; ++bank) {
        cart.write_cpu(0x8000, 0x80 | bank, cycle);
        require(pattern_read(0x1023) == 0x20 + bank && pattern_read(0x0023) == 0x20,
                "Racermate has sixteen independent CHR banks and a fixed lower window");
    }
    clock(1000);
    cart.reset();
    require(run.cpu(0x8000) == 4 && pattern_read(0x1023) == 0x2f && !cart.irq(),
            "Racermate warm reset leaves banking and protection intact");
    const auto state = run.save();
    clock(24);
    require(cart.irq(), "Racermate warm reset leaves the M2 counter intact");
    cart.power();
    require(run.cpu(0x8000) == 0 && !cart.irq(), "Racermate power resets the latch and IRQ");
    cart.write_cpu(0x8000, 15, cycle);
    require(pattern_read(0x1023) == 0x6e, "Racermate power re-protects battery CHR RAM");
    run.restore(state);
    require(run.cpu(0x8000) == 4 && pattern_read(0x1023) == 0x2f && !cart.irq(),
            "Racermate state restores banking and writable CHR RAM");
    clock(24);
    require(cart.irq(), "Racermate state restores the M2 counter");

    const auto battery = run.nes.save_battery_file();
    Runner fresh(image.bytes);
    auto& fresh_cart = MapperBusTestAccess::cartridge(fresh.nes);
    require(fresh.nes.load_battery_file(battery) && fresh.nes.battery_ram().empty(),
            "Racermate can reload battery CHR RAM without allocating battery PRG RAM");
    fresh_cart.write_cpu(0xf080, 0xff, 0);
    fresh_cart.write_cpu(0xf000, 0, 1);
    fresh_cart.write_cpu(0x8000, 15, 2);
    require(fresh_cart.read_chr(0x1023) == 0x2f && fresh_cart.read_chr(0x0023) == 0,
            "Racermate factory jumpers only persist banks 8-15");

    const auto modified = make_rom({.mapper = 168, .prg_size = 0x10000, .chr_size = 0,
                                    .flags = 2, .chr_ram = 0xa0});
    Runner full(modified.bytes);
    auto& full_cart = MapperBusTestAccess::cartridge(full.nes);
    require(!MapperBusTestAccess::write_pattern(full_cart, 0x0023, 0xff),
            "Racermate with battery jumpers on both chips protects even the fixed bank");
    full_cart.write_cpu(0xf080, 0xff, 0);
    full_cart.write_cpu(0xf000, 0, 1);
    full_cart.write_chr(0x0023, 0x42);
    Runner full_fresh(modified.bytes);
    auto& full_fresh_cart = MapperBusTestAccess::cartridge(full_fresh.nes);
    require(full_fresh.nes.load_battery_file(full.nes.save_battery_file()),
            "Racermate can reload the 64 KiB battery layout");
    full_fresh_cart.write_cpu(0xf080, 0xff, 0);
    full_fresh_cart.write_cpu(0xf000, 0, 1);
    require(full_fresh_cart.read_chr(0x0023) == 0x42, "Racermate modified jumpers persist the fixed bank");
}

void sachen_3014() {
    using namespace nespole::nes;
    auto image = make_rom({.mapper = 533, .chr_size = 0x4000, .flags = 1});
    image.prg()[0x7fff] = 0xb3;
    image.prg()[0x6000] = 0xc4;
    image.prg()[0x6fff] = 0x75;
    image.prg()[0x7000] = 0x86;
    Runner run(image.bytes);
    auto& cart = MapperBusTestAccess::cartridge(run.nes);
    require(run.cpu(0xe000) == 0xc0 && run.ppu(0) == 0 && cart.nametable(0x2400) == 0x400,
            "Sachen 3014 powers on with a clear latch and uses hardwired mirroring");
    MapperBusTestAccess::write(run.nes, 0xffff, 0xfa);
    require(run.ppu(0) == 8 && run.cpu(0xe000) == 0xcb &&
            MapperBusTestAccess::read(run.nes, 0xefff) == 0x7b && run.cpu(0xf000) == 0x86,
            "Sachen 3014 uses raw ROM for write conflicts and substitutes the latched low nibble only at $Exxx");
    const auto saved = run.save();
    cart.reset();
    require(run.cpu(0xe000) == 0xcb, "Sachen 3014 warm reset leaves the latch intact");
    cart.power();
    require(run.cpu(0xe000) == 0xc0, "Sachen 3014 power clears the latch");
    run.restore(saved);
    require(run.cpu(0xe000) == 0xcb && run.ppu(0) == 8, "Sachen 3014 save state restores the entire nibble");
}

void sachen_3013() {
    using namespace nespole::nes;
    const auto image = make_rom({.mapper = 553, .prg_size = 0x4000, .flags = 1});
    Runner run(image.bytes);
    auto& cart = MapperBusTestAccess::cartridge(run.nes);
    MapperBusTestAccess::write(run.nes, 0xbfff, 0xff);
    require(MapperBusTestAccess::read(run.nes, 0x8000) == 0x3a && run.cpu(0xbfff) == 0x3a &&
            run.cpu(0xc000) == 0 && run.cpu(0xffff) == 1,
            "Sachen 3013 replaces the lower mirror with $3A and keeps upper 16 KiB PRG fixed");
    require(!cart.peek_cpu(0x7fff).mask && run.ppu(0x400) == 1 && cart.nametable(0x2400) == 0x400,
            "Sachen 3013 has fixed CHR, hardwired mirroring and no WRAM");
    for (const auto mapper : {262, 403, 512, 513, 533, 553})
        require(!find_mapper({unsigned(mapper), 1}), "Later Sachen mappers do not accept unknown submappers");
}

void sachen_74ls374n(unsigned mapper, std::size_t chr_size) {
    using nespole::nes::MapperBusTestAccess;
    const bool sa020a = mapper == 243;
    auto image = make_rom({.mapper = mapper, .prg_size = 0x20000, .chr_size = chr_size});
    Runner run(image.bytes);
    auto& cart = MapperBusTestAccess::cartridge(run.nes);
    std::uint64_t cycle = 1;
    const auto set = [&](std::uint16_t base, std::uint8_t reg, std::uint8_t value) {
        sachen_write(cart, base, reg, value, cycle);
    };
    const auto readback = [&](std::uint16_t base, std::uint8_t reg) {
        cart.write_cpu(base, reg, cycle++);
        return cart.peek_cpu(base | 1);
    };
    const auto nametables = [&](std::array<unsigned, 4> pages) {
        for (unsigned i = 0; i < 4; ++i)
            if (cart.nametable(0x2000 + i * 0x400) != pages[i] * 0x400) return false;
        return true;
    };
    const auto chr_bank = [&](unsigned bank) { return bank % (chr_size / 0x2000) * 8; };

    require(run.cpu(0x8000) == 0 && run.ppu(0) == 0 && nametables({0, 0, 0, 1}),
            "74LS374N powers on in bank zero with the vertically flipped L nametable layout");
    set(0x7f00, 5, 0xfb);
    require(run.cpu(0x8000) == 12 && run.cpu(0xe000) == 15, "74LS374N R5 selects a 32 KiB PRG bank");
    set(0x4100, 2, 1);
    require(run.ppu(0) == chr_bank(sa020a ? 1 : 8), "74LS374N R2 drives its board-specific CHR line");
    set(0x5100, 4, 0xfd);
    require(run.ppu(0) == chr_bank(sa020a ? 3 : 12), "74LS374N R4 drives its board-specific CHR line");
    set(0x6100, 6, 2);
    require(run.ppu(0) == chr_bank(sa020a ? 11 : 14), "74LS374N R6 drives its board-specific CHR lines");
    set(0x4100, 2, 0);
    require(run.ppu(0) == chr_bank(sa020a ? 10 : 6), "74LS374N clears a CHR line written back to zero");

    set(0x4100, 7, 2);
    require(nametables({0, 0, 1, 1}), "74LS374N R7 mode 1 selects horizontal mirroring");
    set(0x4100, 7, 4);
    require(nametables({0, 1, 0, 1}), "74LS374N R7 mode 2 selects vertical mirroring");
    set(0x4100, 7, 7);
    require(nametables({1, 1, 1, 1}), "74LS374N R7 mode 3 selects single-screen page 1");

    for (std::uint8_t reg = 0; reg < 4; ++reg) set(0x4100, reg, reg + 4);
    for (std::uint8_t reg = 0; reg < 4; ++reg) {
        const auto data = readback(0x5f00, reg);
        require(data.mask == 7 && data.value == reg + 4,
                "74LS374N reads back all three bits of every register through $C101 mirrors");
    }
    readback(0x4100, 1);
    require(cart.read_cpu(0x4101, 0xa8).resolve(0xa8) == 0xad, "74LS374N leaves D3-D7 to the CPU bus");
    require(cart.peek_cpu(0x4100).mask == 0 && cart.peek_cpu(0x4201).mask == 0 &&
            cart.peek_cpu(0x6000).mask == 0, "74LS374N only drives its data register and has no PRG-RAM");
    for (const std::uint16_t a : {0x4200, 0x4201, 0x8100, 0xc101}) cart.write_cpu(a, 0, cycle++);
    require(run.cpu(0x8000) == 12 && readback(0x4100, 0).value == 4,
            "74LS374N ignores writes outside the $C101 decode");

    require(cart.dip_count() == (sa020a ? 0u : 1u), "Only SA-015 exposes the 74LS374N D2 solder pad");
    if (!sa020a) {
        require(cart.set_dip(1), "Select the SA-015 D2-to-Vcc solder pad");
        set(0x4100, 2, 1);
        const auto data = readback(0x4100, 2);
        require(data.mask == 3 && data.value == 1, "SA-015 pad ORs D2 into writes and floats it on reads");
        require(cart.set_dip(0) && readback(0x4100, 6).value == 5 && readback(0x4100, 2).value == 6,
                "SA-015 pad redirects a write to R2 into R6");
        set(0x4100, 6, 2);
    }

    const auto saved = run.save();
    run.nes.reset();
    require(run.cpu(0x8000) == 12 && run.ppu(0) == chr_bank(sa020a ? 10 : 6) && nametables({1, 1, 1, 1}),
            "Warm reset preserves 74LS374N registers");
    run.nes.power();
    require(run.cpu(0x8000) == 0 && run.ppu(0) == 0 && nametables({0, 0, 0, 1}),
            "Power cycle clears 74LS374N registers");
    run.restore(saved);
    require(run.cpu(0x8000) == 12 && run.ppu(0) == chr_bank(sa020a ? 10 : 6) && readback(0x4100, 3).value == 7,
            "Save state restores 74LS374N registers");
    require(!nespole::nes::find_mapper({mapper, 1}), "Unknown 74LS374N submappers stay unsupported");
}
void outer_latch_380_435(unsigned mapper, unsigned submapper) {
    using namespace nespole::nes;
    const bool large = mapper == 435;
    auto image = make_rom({.mapper = mapper, .submapper = submapper,
                           .prg_size = large ? 0x200000u : 0x80000u, .chr_size = 0, .chr_ram = 7});
    for (unsigned pad = 0; pad < 16; ++pad) image.prg()[0x120 + pad] = 0x80 | pad;
    Runner run(image.bytes);
    auto& cart = MapperBusTestAccess::cartridge(run.nes);
    const auto latch = [&](std::uint16_t a) { cart.write_cpu(a, 0xff, 0); };
    const auto banks = [&](unsigned low, unsigned high) {
        return run.cpu(0x8000) == low * 2 && run.cpu(0xc000) == high * 2;
    };
    require(banks(0, 7) && cart.nametable(0x2400) == 0x400, "380/435 start in UNROM mode with vertical mirroring");
    for (unsigned slot = 0; slot < (large ? 16u : 4u); ++slot) {
        const unsigned outer = 0x8000 | ((slot & 3) << 5) | ((slot & 4) << 6) | ((slot & 8) << 7);
        latch(outer | 0x14);
        require(banks(slot * 8 + 5, slot * 8 + 7), "380/435 map UNROM inner banks in every outer slot");
        latch(outer | 0x214);
        require(banks(slot * 8 + 4, slot * 8 + 5), "380/435 replace the NROM-256 low bank bit with CPU A14");
        latch(outer | 0x215);
        require(banks(slot * 8 + 5, slot * 8 + 5), "380/435 mirror the NROM-128 bank");
    }
    if (!large && submapper == 0) {
        require(cart.dip_count() == 4 && !cart.set_dip(16), "380.0 exposes four solder pads");
        latch(0x8100);
        for (unsigned pad = 0; pad < 16; ++pad) {
            require(cart.set_dip(pad) && run.cpu(0x812f) == (0x80 | pad), "380.0 substitutes each pad setting for A3-A0");
        }
        latch(0x8000);
        require(run.cpu(0x8122) == 0x82, "380.0 passes CPU A3-A0 through with the menu latch disabled");
    } else {
        require(cart.dip_count() == 0, "380.1/435 do not have the 970630C menu pads");
        if (!large) {
            latch(0x8154);
            require(banks(21, 31), "380.1 fixes UOROM's upper window to bank 15 inside the 256 KiB block");
            latch(0x8054);
            require(banks(21, 23), "380.1 leaves PRG A17 unchanged in UNROM mode");
        }
    }
    cart.write_chr(0x1abc, 0x46);
    require(run.ppu(0x1abc) == 0x46, "380/435 CHR-RAM starts writable");
    latch(large ? 0x8a17 : 0x8297);
    cart.write_chr(0x1abc, 0x72);
    require(run.ppu(0x1abc) == 0x46 && cart.nametable(0x2400) == 0,
            "380/435 write-protect CHR-RAM without affecting reads and select horizontal mirroring");
    const auto state = run.save();
    run.nes.reset();
    cart.write_chr(0x1abc, 0x32);
    require(banks(0, 7) && cart.nametable(0x2400) == 0x400 && run.ppu(0x1abc) == 0x32 &&
            cart.dip_value() == (!large && submapper == 0 ? 15u : 0u), "380/435 reset clears the latch, not the pads");
    run.restore(state);
    cart.write_chr(0x1abc, 0x72);
    require(banks(5, 5) && run.ppu(0x1abc) == 0x46,
            "380/435 restore bank and write protection");
}

void outer_latch_416() {
    using namespace nespole::nes;
    const auto image = make_rom({.mapper = 416, .prg_size = 0x20000, .chr_size = 0x8000});
    Runner run(image.bytes);
    auto& cart = MapperBusTestAccess::cartridge(run.nes);
    const auto write = [&](std::uint16_t a, std::uint8_t v) { cart.write_cpu(a, v, 0); };
    const auto banks = [&](unsigned a, unsigned b, unsigned c, unsigned d) {
        return run.cpu(0x6000) == 7 && run.cpu(0x8000) == a && run.cpu(0xa000) == b &&
               run.cpu(0xc000) == c && run.cpu(0xe000) == d;
    };
    require(banks(0, 1, 0, 3), "416 boots Smb2J with the fixed $6000 bank and reset bank 0 at $C000");
    for (unsigned bank = 0; bank < 8; ++bank) {
        write(0x4020, ((bank & 3) << 1) | (bank >> 2));
        require(banks(0, 1, bank, 3), "416 selects all SMB2J banks at $C000");
    }
    write(0x8000, 0x2e);
    require(banks(10, 10, 10, 10) && run.ppu(0) == 24 && cart.nametable(0x2400) == 0,
            "416 NROM-064 repeats one 8 KiB bank and selects CHR/mirroring");
    write(0x8000, 0x48);
    require(banks(8, 9, 8, 9) && run.ppu(0) == 0 && cart.nametable(0x2400) == 0x400,
            "416 NROM-128 repeats one 16 KiB bank");
    write(0xffff, 0x88);
    require(banks(12, 13, 14, 15), "416 NROM-256 maps one 32 KiB bank");
    write(0x4020, 0);
    write(0x4120, 1);
    write(0x8000, 0);
    require(banks(0, 1, 7, 3), "416 SMB2J bank register is inaccessible in normal mode");
    for (unsigned i = 0; i < 4096; ++i) cart.clock_m2(i);
    require(!cart.irq(), "416 IRQ enable written in normal mode is ignored");
    write(0x4120, 1);
    for (unsigned i = 0; i < 4095; ++i) cart.clock_m2(i);
    require(!cart.irq(), "416 IRQ does not assert one cycle before overflow");
    const auto state = run.save();
    cart.clock_m2(4095);
    require(cart.irq(), "416 asserts IRQ at 12-bit overflow");
    write(0x4120, 0);
    require(!cart.irq(), "416 writing zero acknowledges IRQ and clears the counter");
    run.nes.reset();
    require(banks(0, 1, 0, 3) && !cart.irq(), "416 reset restores the menu mapping and clears IRQ");
    run.restore(state);
    cart.clock_m2(4095);
    require(cart.irq() && banks(0, 1, 7, 3), "416 restores the IRQ counter and SMB2J bank");
}

void outer_latch_428() {
    using namespace nespole::nes;
    const auto image = make_rom({.mapper = 428, .prg_size = 0x20000, .chr_size = 0x10000});
    Runner run(image.bytes);
    auto& cart = MapperBusTestAccess::cartridge(run.nes);
    const auto write = [&](std::uint16_t a, std::uint8_t v) { cart.write_cpu(a, v, 0); };
    require(cart.dip_count() == 2 && !cart.set_dip(4), "428 exposes two menu pads");
    for (unsigned pad = 0; pad < 4; ++pad)
        require(cart.set_dip(pad) && cart.peek_cpu(0x7fff).resolve(0xfc) == (0xfc | pad),
                "428 drives only two bits of the menu readback");
    for (unsigned bank = 0; bank < 8; ++bank) {
        write(0x7ffd, (bank << 5) | bank);
        require(run.cpu(0x8000) == bank * 2 && run.cpu(0xc000) == bank * 2 && run.ppu(0) == bank * 8,
                "428 selects every mirrored PRG slot and base CHR bank");
    }
    for (unsigned bank = 0; bank < 4; ++bank) {
        write(0x6001, (bank << 6) | 0x1f);
        require(run.cpu(0x8000) == bank * 4 && run.cpu(0xc000) == bank * 4 + 2 && run.ppu(0) == 56,
                "428 selects each NROM-256 slot with CNROM bits disabled");
    }
    write(0x8000, 0);
    write(0x6002, 0x40);
    require(run.ppu(0) == 48, "428 replaces one CHR bit in two-bank CNROM mode");
    write(0x7ffe, 0xc0);
    write(0xffff, 1);
    require(run.ppu(0) == 40 && cart.nametable(0x2400) == 0, "428 replaces two CHR bits and selects horizontal mirroring");
    const auto state = run.save();
    run.nes.reset();
    require(run.cpu(0x8000) == 0 && run.ppu(0) == 0 && cart.nametable(0x2400) == 0x400 && cart.dip_value() == 3,
            "428 warm reset clears bank registers while retaining the selected menu pads");
    run.restore(state);
    require(run.cpu(0x8000) == 12 && run.ppu(0) == 40, "428 restores both outer and inner registers");
}

void outer_latch_434() {
    using namespace nespole::nes;
    auto image = make_rom({.mapper = 434, .prg_size = 0x100000, .chr_size = 0, .chr_ram = 7});
    for (unsigned slot = 0; slot < 8; ++slot) image.prg()[(slot * 8 + 7) * 0x4000 + 1] = 5;
    Runner run(image.bytes);
    auto& cart = MapperBusTestAccess::cartridge(run.nes);
    require(cart.nametable(0x2400) == 0, "434 starts with horizontal mirroring");
    for (unsigned slot = 0; slot < 8; ++slot) {
        cart.write_cpu(0x7fff, 0x20 | slot, 0);
        cart.write_cpu(0xc001, 7, 0);
        require(run.cpu(0x8000) == slot * 16 + 10 && run.cpu(0xc000) == slot * 16 + 14,
                "434 selects each outer slot and resolves inner writes against the visible PRG bus");
    }
    cart.write_chr(0x123, 0x52);
    require(cart.nametable(0x2400) == 0x400 && run.ppu(0x123) == 0x52,
            "434 outer register selects vertical mirroring, and CHR-RAM remains writable");
    const auto state = run.save();
    run.nes.reset();
    require(run.cpu(0x8000) == 0 && run.cpu(0xc000) == 14 && cart.nametable(0x2400) == 0,
            "434 reset restores the boot slot and mirroring");
    run.restore(state);
    require(run.cpu(0x8000) == 122 && run.cpu(0xc000) == 126 && run.ppu(0x123) == 0x52,
            "434 restores outer and inner banks");
}

void outer_latch_438() {
    using namespace nespole::nes;
    const auto image = make_rom({.mapper = 438, .prg_size = 0x80000, .chr_size = 0x40000});
    Runner run(image.bytes);
    auto& cart = MapperBusTestAccess::cartridge(run.nes);
    for (unsigned slot = 0; slot < 32; ++slot) {
        cart.write_cpu(0xffc0 | (slot << 1), slot << 1, 0);
        require(run.cpu(0x8000) == slot * 2 && run.cpu(0xc000) == slot * 2 && run.ppu(0) == slot * 8,
                "438 selects every NROM-128 slot and CHR bank");
        cart.write_cpu(0x8001 | (slot << 1), (slot << 1) | 0xc1, 0);
        require(run.cpu(0x8000) == (slot & ~1u) * 2 && run.cpu(0xc000) == (slot | 1) * 2 &&
                run.ppu(0) == slot * 8 && cart.nametable(0x2400) == 0,
                "438 selects paired NROM-256 banks using only the wired PRG and CHR pins");
    }
    const auto state = run.save();
    run.nes.reset();
    require(run.cpu(0x8000) == 0 && run.cpu(0xc000) == 0 && run.ppu(0) == 0 && cart.nametable(0x2400) == 0x400,
            "438 warm reset clears both latches");
    run.restore(state);
    require(run.cpu(0x8000) == 60 && run.cpu(0xc000) == 62 && run.ppu(0) == 248 &&
            cart.nametable(0x2400) == 0, "438 restores both address and data latches");
}

void ball_games() {
    for (const auto sub : {0u, 1u}) {
        Runner run(make_rom({.mapper = 51, .submapper = sub, .prg_size = 0x80000, .chr_size = 0,
                             .prg_ram = 7}).bytes);
        auto& cart = nespole::nes::MapperBusTestAccess::cartridge(run.nes);
        const auto banks = [&](unsigned lo, unsigned hi, unsigned tail) {
            return run.cpu(0x8000) == lo && run.cpu(0xc000) == hi && run.cpu(0x6000) == tail;
        };
        require(banks(0, 2, 35) && cart.peek_cpu(0x5fff).mask == 0, "51 starts in menu mode with no expansion RAM");
        cart.write_chr(0x1fff, 0xa5);
        require(run.ppu(0x1fff) == 0xa5, "51 uses unbanked CHR RAM");
        if (sub == 0) {
            cart.write_cpu(0x5fff, 0x10, 0);
            require(banks(0, 2, 35), "51 does not decode mode writes below $6000");
            cart.write_cpu(0x8000, 0x06, 0);
            require(banks(24, 26, 59) && cart.nametable(0x2400) == 0x400, "51 switches 32 KiB menu banks");
            cart.write_cpu(0xc000, 0x16, 0);
            require(banks(24, 26, 59) && cart.nametable(0x2400) == 0, "51 upper PRG writes update mode bit 4");
            cart.write_cpu(0x7fff, 0, 0);
            require(banks(24, 30, 63) && cart.nametable(0x2400) == 0x400,
                    "51 switches to mirrored 128 KiB UNROM blocks and the UNROM ROM tail");
        } else {
            cart.write_cpu(0xffff, 0x54, 0);
            require(banks(40, 42, 43) && cart.nametable(0x2400) == 0x400,
                    "51.1 uses a different PRG latch without updating mirroring");
            cart.write_cpu(0x6000, 0x10, 0);
            require(banks(56, 62, 43) && cart.nametable(0x2400) == 0,
                    "51.1 selects an UNROM block with data bits 4 and 6, and can mirror horizontally");
        }
        const auto state = run.save();
        run.nes.reset();
        require(banks(0, 2, 35) && cart.nametable(0x2400) == 0x400, "51 warm reset returns to the menu");
        run.restore(state);
        require(sub ? banks(56, 62, 43) : banks(24, 30, 63), "51 restores both mode and bank latches");
    }
}

void supervision() {
    for (const unsigned layout : {0u, 1u, 2u}) {
        constexpr std::size_t games = 0x200000, menu = 0x8000;
        const bool misc = layout == 2;
        auto image = make_rom({.mapper = 53, .prg_size = games + (misc ? 0 : menu), .chr_size = 0,
                               .format = misc ? RomFormat::Nes2 : RomFormat::INes});
        if (misc) {
            image.bytes[14] = 1;
            image.bytes.resize(image.bytes.size() + menu, 0xa7);
        } else if (layout == 1) {
            for (unsigned i = 0; i < games / 0x2000; ++i)
                image.prg()[menu + i * 0x2000] = i;
            std::ranges::fill(image.prg().first(menu), 0xa7);
            // Synthetic CRC-matched menu, not bytes from the original EPROM.
            constexpr std::array<std::uint8_t, 4> suffix{0x0d, 0xeb, 0x95, 0x3f};
            std::ranges::copy(suffix, image.prg().begin() + menu - suffix.size());
        } else {
            std::ranges::fill(image.prg().last(menu), 0xa7);
        }
        Runner run(image.bytes);
        auto& cart = nespole::nes::MapperBusTestAccess::cartridge(run.nes);
        require(run.cpu(0x8000) == 0xa7 && run.cpu(0xe000) == 0xa7 && run.cpu(0x6000) == 15 &&
                cart.peek_cpu(0x5fff).mask == 0, "53 boots the menu and maps the first title's ROM at $6000");
        cart.write_chr(0, 0x35);
        require(run.ppu(0) == 0x35, "53 uses unbanked CHR RAM");
        cart.write_cpu(0x6fff, 0x2f, 0);
        require(run.cpu(0x8000) == 0xa7 && run.cpu(0x6000) == 255 && cart.nametable(0x2400) == 0,
                "53 selects the last title's tail and mirroring without paging out the menu");
        cart.write_cpu(0x7fff, 0x35, 0);
        cart.write_cpu(0xffff, 0xfc, 0);
        cart.write_cpu(0x6000, 0, 0);
        require(run.cpu(0x8000) == 88 && run.cpu(0xc000) == 94 && run.cpu(0x6000) == 95 &&
                cart.nametable(0x2400) == 0, "53 locks the outer latch and switches only the lower 16 KiB game bank");
        const auto state = run.save();
        run.nes.reset();
        require(run.cpu(0x8000) == 0xa7 && cart.nametable(0x2400) == 0x400, "53 reset unlocks the menu");
        run.restore(state);
        require(run.cpu(0x8000) == 88 && run.cpu(0xc000) == 94, "53 restores both game latches");
    }
}

void super_gk() {
    Runner run(make_rom({.mapper = 57, .prg_size = 0x20000, .chr_size = 0x20000, .prg_ram = 7}).bytes);
    auto& cart = nespole::nes::MapperBusTestAccess::cartridge(run.nes);
    cart.write_cpu(0xd7ff, 0x43, 0);
    cart.write_cpu(0xdfff, 0xae, 0);
    require(run.cpu(0x8000) == 10 && run.cpu(0xc000) == 10 && run.ppu(0) == 120 &&
            cart.nametable(0x2400) == 0, "57 A11 decodes mirrored PRG and CNROM CHR");
    cart.write_cpu(0x8000, 0xc1, 0);
    require(run.ppu(0) == 112, "57 CHR mode takes the low bank bits exclusively from the game latch");
    cart.write_cpu(0x8800, 0xf1, 0);
    cart.write_cpu(0x7fff, 0, 0);
    require(run.cpu(0x8000) == 12 && run.cpu(0xc000) == 14 && run.ppu(0) == 72 &&
            cart.nametable(0x2400) == 0x400 && cart.peek_cpu(0x7fff).mask == 0,
            "57 pairs adjacent PRG banks and ignores writes below $8000");
    const auto state = run.save();
    run.nes.power();
    require(run.cpu(0xc000) == 0 && run.ppu(0) == 0, "57 power clears both latches");
    run.restore(state);
    require(run.cpu(0xc000) == 14 && run.ppu(0) == 72, "57 restores both latches");
}

void super_gk_partial_writes() {
    Runner run(make_rom({.mapper = 57, .prg_size = 0x20000, .chr_size = 0x20000}).bytes);
    auto& cart = nespole::nes::MapperBusTestAccess::cartridge(run.nes);
    const auto banks = [&](unsigned low, unsigned high, unsigned chr) {
        return run.cpu(0x8000) == low && run.cpu(0xc000) == high && run.ppu(0) == chr &&
               cart.nametable(0x2400) == 0;
    };
    cart.write_cpu(0x8000, 0x81, 0);
    cart.write_cpu(0x8800, 0x3d, 0);
    require(banks(0, 2, 40), "57 A13-clear writes load both latches in full");
    cart.write_cpu(0xb800, 0x40, 0);
    require(banks(4, 6, 40), "57 A13-set game writes update D6 without clearing PRG mode, CHR bank or mirroring");
    cart.write_cpu(0xa000, 0x7e, 0);
    require(banks(4, 6, 104), "57 A13-set CHR writes update D6 without switching CHR mode");
    cart.write_cpu(0xf800, 0x9a, 0);
    cart.write_cpu(0xe000, 0, 0);
    require(banks(0, 2, 40), "57 A13-set mirrors can clear D6 without changing other latch bits");
}

void super_700() {
    auto image = make_rom({.mapper = 62, .prg_size = 0x200000, .chr_size = 0x100000});
    for (unsigned i = 0; i < 128; ++i) image.chr()[i * 0x2000] = i;
    Runner run(image.bytes);
    auto& cart = nespole::nes::MapperBusTestAccess::cartridge(run.nes);
    cart.write_cpu(0xc5fb, 0xfe, 0);
    require(run.cpu(0x8000) == 138 && run.cpu(0xc000) == 138 && run.ppu(0) == 110 &&
            cart.nametable(0x2400) == 0, "62 uses A6 as the high PRG bit and D0-D1 as the low CHR bits");
    cart.write_cpu(0xc550, 0xfd, 0);
    cart.write_cpu(0x7fff, 0xff, 0);
    require(run.cpu(0x8000) == 136 && run.cpu(0xc000) == 138 && run.ppu(0) == 65 &&
            cart.nametable(0x2400) == 0x400 && cart.peek_cpu(0x6000).mask == 0,
            "62 ignores A14 and writes below $8000 and pairs banks in 32 KiB mode");
    const auto state = run.save();
    run.nes.reset();
    require(run.cpu(0xc000) == 2 && run.ppu(0) == 0, "62 reset clears the address and data latches");
    run.restore(state);
    require(run.cpu(0xc000) == 138 && run.ppu(0) == 65, "62 restores both parts of the latch");
}

void magic_dragon() {
    auto image = make_rom({.mapper = 107, .prg_size = 0x400000, .chr_size = 0x200000, .flags = 1,
                           .prg_ram = 7});
    image.prg()[0x43 * 0x8000] = 0xa7;
    image.chr()[0x87 * 0x2000] = 0xbc;
    Runner run(image.bytes);
    auto& cart = nespole::nes::MapperBusTestAccess::cartridge(run.nes);
    require(run.cpu(0x8000) == 0 && run.ppu(0) == 0, "107 starts on PRG and CHR bank zero");
    cart.write_cpu(0x9009, 0x87, 0);
    cart.write_cpu(0x7fff, 0, 0);
    require(run.cpu(0x8000) == 0xa7 && run.ppu(0) == 0xbc && cart.nametable(0x2400) == 0x400 &&
            cart.peek_cpu(0x6000).mask == 0, "107 shares all upper data bits with PRG and keeps header mirroring");
    const auto state = run.save();
    run.nes.power();
    require(run.cpu(0x8000) == 0 && run.ppu(0) == 0, "107 powers on with the latch clear");
    run.restore(state);
    require(run.cpu(0x8000) == 0xa7 && run.ppu(0) == 0xbc, "107 restores the shared bank latch");
}

void future_media() {
    using namespace nespole::nes;
    Runner run(make_rom({.mapper = 117, .prg_size = 0x20000, .chr_size = 0x40000}).bytes);
    auto& cart = MapperBusTestAccess::cartridge(run.nes);
    const auto write = [&](std::uint16_t a, std::uint8_t v) { cart.write_cpu(a, v, 0); };
    const auto ppu = [&](std::uint16_t a, std::uint64_t dots) {
        cart.ppu_bus({a, PpuBusPhase::Address, PpuFetch::None, dots, 0, 0});
    };
    require(run.cpu(0x8000) == 12 && run.cpu(0xe000) == 15, "117 boots in the last four PRG banks");
    for (unsigned i = 0; i < 3; ++i) {
        write(0x8000 + i, 4 + i);
        require(run.cpu(0x8000 + i * 0x2000) == 4 + i, "117 switches each of three PRG slots independently");
    }
    write(0x8003, 8);
    write(0x9000, 8);
    require(run.cpu(0x8000) == 4 && run.cpu(0xe000) == 15 && cart.peek_cpu(0x6000).mask == 0,
            "117 ignores undocumented PRG addresses and fixes the fourth slot");
    for (unsigned i = 0; i < 8; ++i) {
        write(0xa000 + i, 0x88 + i);
        write(0xa008 + i, 1);
        require(run.ppu(i * 0x400) == 0x88 + i, "117 switches each CHR slot and ignores $A008-$A00F");
    }
    write(0xd000, 0);
    require(cart.nametable(0x2400) == 0x400, "117 value zero wires CIRAM to PPU A10");
    write(0xd000, 1);
    require(cart.nametable(0x2400) == 0, "117 value one wires CIRAM to PPU A11");

    write(0xc001, 2);
    write(0xc003, 0xff);
    ppu(0, 1);
    ppu(0x1000, 11);
    write(0xe000, 7);
    ppu(0, 12);
    ppu(0x1000, 21);
    ppu(0, 22);
    ppu(0x1000, 32);
    require(!cart.irq(), "117 ignores disabled and short A12 edges");
    ppu(0, 33);
    const auto state = run.save();
    ppu(0x1000, 43);
    require(cart.irq(), "117 asserts on the second qualified A12 rise after enabling");
    write(0xc002, 0xff);
    ppu(0, 44);
    ppu(0x1000, 54);
    require(!cart.irq(), "117 acknowledges the one-shot IRQ without rearming");
    run.restore(state);
    ppu(0x1000, 43);
    require(cart.irq(), "117 restores the partial IRQ count and A12 filter state");
    write(0xe000, 6);
    require(!cart.irq(), "117 IRQ control acknowledges and disables IRQ");
}

void rcm_outer_latches() {
    using namespace nespole::nes;
    for (const auto extra : {0, 0x4000, 0x10000}) {
        auto image = make_rom({.mapper = 274, .prg_size = std::size_t(0x200000 + extra), .chr_size = 0});
        for (int i = 0; i < extra; i += 0x4000) image.prg()[0x200000 + i] = 0xf0 + i / 0x4000;
        Runner run(image.bytes);
        auto& cart = MapperBusTestAccess::cartridge(run.nes);
        const auto write = [&](std::uint16_t a, std::uint8_t v) { cart.write_cpu(a, v, 0); };
        require(run.cpu(0x8000) == (extra ? 0xf0 : 0), "274 starts with the auxiliary chip if present");
        write(0x9fff, 0x1f);
        for (unsigned slot = 0; slot < 8; ++slot) {
            write(0xdfff, (slot << 4) | 2);
            require(run.cpu(0x8000) == slot * 32 + 30 && run.cpu(0xc000) == slot * 32 + 4,
                    "274 selects both inner banks in every main-chip slot");
        }
        const auto state = run.save();
        write(0xbfff, 0x12);
        if (extra) {
            require(run.cpu(0x8000) == 0xf0 + (extra / 0x4000 - 1) && run.cpu(0xc000) == 36,
                    "274 masks the auxiliary ROM pins and keeps upper PRG on the main chip");
        } else {
            require(run.cpu(0x8000) == 30 && run.cpu(0xc000) == 36,
                    "274 auxiliary select on the 2 MiB board wraps only the lower window to the first block");
        }
        run.nes.reset();
        require(run.cpu(0x8000) == (extra ? 0xf0 : 0) && cart.nametable(0x2400) == 0x400,
                "274 warm reset selects the boot chip and clears mirroring");
        run.restore(state);
        require(run.cpu(0x8000) == 254 && run.cpu(0xc000) == 228 && cart.nametable(0x2400) == 0,
                "274 restores both registers and the chip-select latch");
    }

    for (const auto extra : {0, 0x4000}) {
        const auto image = make_rom({.mapper = 283, .prg_size = std::size_t(0x40000 + extra), .chr_size = 0, .flags = 1});
        Runner run(image.bytes);
        auto& cart = MapperBusTestAccess::cartridge(run.nes);
        for (unsigned slot = 0; slot < 8; ++slot) {
            cart.write_cpu(0xffff, slot, 0);
            require(run.cpu(0x8000) == slot * 4 && run.cpu(0xe000) == slot * 4 + 3 &&
                    run.cpu(0x6000) == (extra ? 32 : 31), "283 selects every title without paging out the fixed chip");
        }
        const auto state = run.save();
        cart.write_cpu(0x8000, 8, 0);
        require(run.cpu(0x8000) == 0, "283 switchable PRG wraps within the main chip");
        run.nes.power();
        run.restore(state);
        require(run.cpu(0x8000) == 28 && cart.nametable(0x2400) == 0x400,
                "283 restores the bank and uses fixed header mirroring");
    }
    {
        const auto image = make_rom({.mapper = 283, .prg_size = 0xa000, .chr_size = 0});
        Runner run(image.bytes);
        require(run.cpu(0x6000) == 4 && run.cpu(0x8000) == 0, "283 detects an unpadded 8 KiB auxiliary chip");
    }

    for (unsigned submapper = 0; submapper < 2; ++submapper) {
        auto image = make_rom({.mapper = 285, .submapper = submapper, .prg_size = 0x80000, .chr_size = 0});
        auto prg = image.prg();
        prg[0x1fffc] = 0x00;
        prg[0x1fffd] = 0xe1;
        prg[0x3fffc] = 0x00;
        prg[0x3fffd] = 0xe2;
        Runner run(image.bytes);
        auto& cart = MapperBusTestAccess::cartridge(run.nes);
        cart.write_cpu(0x8000, submapper ? 0x18 : 0x28, 0);
        require(run.cpu(0xfffd) == 0xe2 && cart.nametable(0x2400) == 0, "285 selects a game's vector and mirroring");
        run.nes.reset();
        require(run.nes.debug_state().pc == 0xe100 && cart.nametable(0x2400) == 0x400,
                "285 warm reset clears the latch before fetching the menu vector");
        for (unsigned slot = 0; slot < 4; ++slot) {
            const auto outer = slot << (submapper ? 4 : 3);
            cart.write_cpu(0xa123, outer | 5, 0);
            require(run.cpu(0x8000) == slot * 16 + 10 && run.cpu(0xc000) == slot * 16 + 14,
                    "285 selects each UNROM outer slot on both submappers");
            cart.write_cpu(0xfffe, 0x40 | outer | 5, 0);
            require(run.cpu(0x8000) == slot * 16 + 8 && run.cpu(0xc000) == slot * 16 + 10,
                    "285 selects a 32 KiB pair and ignores the low bank bit");
        }
        cart.write_cpu(0x8000, 0x08, 0);
        require(cart.nametable(0x2400) == (submapper ? 0 : 0x400), "285 submappers use different H/V pins");
        cart.write_cpu(0x8000, 0x80, 0);
        require(cart.nametable(0x2c00) == 0, "285 selects the lower single-screen page");
        cart.write_cpu(0x8000, 0xa7, 0);
        const auto state = run.save();
        run.nes.power();
        run.restore(state);
        require(cart.nametable(0x2000) == 0x400 && cart.nametable(0x2c00) == 0x400 &&
                run.cpu(0x8000) == (submapper ? 46 : 14), "285 restores PRG and the upper single-screen selection");
    }

    {
        const auto image = make_rom({.mapper = 288, .prg_size = 0x20000, .chr_size = 0x10000});
        Runner run(image.bytes);
        auto& cart = MapperBusTestAccess::cartridge(run.nes);
        for (unsigned address = 0; address < 64; ++address) {
            cart.write_cpu(0xffc0 | address, 0xff, 0);
            require(run.cpu(0x8000) == ((address >> 3) & 3) * 4 && run.ppu(0) == (address & 7) * 8 &&
                    cart.nametable(0x2400) == (address & 32 ? 0 : 0x400), "288 decodes every address latch selection");
        }
        const auto state = run.save();
        run.nes.power();
        require(run.cpu(0x8000) == 0 && run.ppu(0) == 0, "288 power clears the address latch");
        run.restore(state);
        require(run.cpu(0xe000) == 15 && run.ppu(0x1fff) == 63 && cart.nametable(0x2400) == 0,
                "288 restores PRG, CHR and mirroring");
    }

    {
        const auto image = make_rom({.mapper = 289, .prg_size = 0x200000, .chr_size = 0});
        Runner run(image.bytes);
        auto& cart = MapperBusTestAccess::cartridge(run.nes);
        require(cart.dip_count() == 2 && !cart.set_dip(4), "289 exposes exactly two solder pads");
        for (unsigned pads = 0; pads < 4; ++pads) {
            require(cart.set_dip(pads) && cart.peek_cpu(0x7fff).resolve(0xaf) == (0xac | pads),
                    "289 DIP read preserves open bus above D1");
        }
        cart.write_cpu(0xffff, 5, 0);
        constexpr unsigned lower[]{3, 2, 5, 7}, upper[]{3, 3, 7, 7};
        for (unsigned slot = 0; slot < 16; ++slot) {
            cart.write_cpu(0x7fff, 0x80 | (slot << 3) | 3, 0);
            for (unsigned mode = 0; mode < 4; ++mode) {
                cart.write_cpu(0x7ffe, mode, 0);
                require(run.cpu(0x8000) == slot * 16 + lower[mode] * 2 &&
                        run.cpu(0xc000) == slot * 16 + upper[mode] * 2, "289 selects every outer slot in all PRG modes");
            }
        }
        cart.write_chr(0x1234, 0x5a);
        cart.write_cpu(0x6000, 0x0e, 0);
        cart.write_chr(0x1234, 0x69);
        require(run.ppu(0x1234) == 0x5a && cart.nametable(0x2400) == 0, "289 locks CHR writes and selects H mirroring");
        const auto state = run.save();
        run.nes.reset();
        cart.write_chr(0x1234, 0x69);
        require(run.cpu(0x8000) == 0 && run.ppu(0x1234) == 0x69, "289 reset clears bank registers and unlocks CHR");
        cart.set_dip(0);
        run.restore(state);
        cart.write_chr(0x1234, 0x69);
        require(run.cpu(0x8000) == 250 && run.cpu(0xc000) == 254 && run.ppu(0x1234) == 0x5a &&
                cart.nametable(0x2400) == 0 && cart.peek_cpu(0x6000).resolve(0xfc) == 0xff,
                "289 restores bank registers, CHR protection, mirroring and DIP settings");
    }

    {
        const auto image = make_rom({.mapper = 293, .prg_size = 0x100000, .chr_size = 0});
        Runner run(image.bytes);
        auto& cart = MapperBusTestAccess::cartridge(run.nes);
        constexpr unsigned lower[]{5, 4, 5, 4}, upper[]{7, 7, 5, 5};
        for (unsigned slot = 0; slot < 8; ++slot) {
            for (unsigned mode = 0; mode < 4; ++mode) {
                cart.write_cpu(0xbfff, 0x80 | ((mode & 1) << 6) | ((slot & 3) << 4) | (slot >> 2), 0);
                cart.write_cpu(0xdfff, ((mode & 2) << 2) | 5, 0);
                cart.write_cpu(0xffff, 0, 0);
                require(run.cpu(0x8000) == slot * 16 + lower[mode] * 2 &&
                        run.cpu(0xc000) == slot * 16 + upper[mode] * 2, "293 selects every outer slot with all four modes");
            }
        }
        const auto state = run.save();
        cart.write_cpu(0x9fff, 0x1b, 0);
        require(run.cpu(0x8000) == 86 && run.cpu(0xc000) == 86 && cart.nametable(0x2400) == 0x400,
                "293 overlapping decode sets both registers in a single write");
        run.nes.power();
        run.restore(state);
        require(run.cpu(0x8000) == 120 && run.cpu(0xc000) == 122 && cart.nametable(0x2400) == 0,
                "293 restores both independent banking registers");
    }
}

void eh8813a_outer_latch() {
    auto image = make_rom({.mapper = 519, .prg_size = 0x100000, .chr_size = 0x100000});
    for (std::size_t i = 0; i < image.chr().size(); ++i) image.chr()[i] = i / 0x2000;
    for (unsigned i = 0; i < 16; ++i) image.prg()[0x4000 * 21 + 0x10 + i] = 0xa0 | i;
    Runner run(image.bytes);
    auto& cart = nespole::nes::MapperBusTestAccess::cartridge(run.nes);
    require(run.cpu(0x8000) == 0 && run.cpu(0xc000) == 2 && run.ppu(0) == 0 &&
            cart.nametable(0x2400) == 0x400, "519 starts in the menu mapping");
    for (unsigned bank = 0; bank < 64; ++bank) {
        cart.write_cpu(0x8000 | bank, 0, 0);
        require(run.cpu(0x8000) == (bank & ~1u) * 2 && run.cpu(0xc000) == (bank | 1) * 2,
                "519 selects each 32 KiB pair, ignoring PRG bit 0");
        cart.write_cpu(0xf080 | bank, 0, 0);
        require(run.cpu(0x8000) == bank * 2 && run.cpu(0xc000) == bank * 2,
                "519 selects each mirrored 16 KiB PRG bank");
    }
    for (unsigned bank = 0; bank < 128; ++bank) {
        cart.write_cpu(0x8000, bank, 0);
        require(run.ppu(0) == bank && run.ppu(0x1fff) == bank, "519 selects each outer/inner CHR combination");
    }
    cart.write_cpu(0x7fff, 0xff, 0);
    require(run.ppu(0) == 127 && cart.nametable(0x2400) == 0x400, "519 ignores writes below PRG");
    cart.write_cpu(0x81d5, 0xb4, 0);
    require(cart.dip_count() == 4 && !cart.set_dip(16), "519 exposes exactly four DIP bits");
    for (unsigned dip = 0; dip < 16; ++dip) {
        require(cart.set_dip(dip) && run.cpu(0x801f) == (0xa0 | dip) &&
                cart.read_cpu(0xc010, 0xff).value == (0xa0 | dip), "519 replaces the low read address nibble");
    }
    for (unsigned inner = 0; inner < 4; ++inner) {
        cart.write_cpu(0x8000, 0x48 | inner, 0);
        require(run.cpu(0x8010) == 0xaf && run.cpu(0xc015) == 0xaf &&
                run.ppu(0) == 0x34 + inner && cart.nametable(0x2400) == 0,
                "519 lock holds PRG, DIP mode, CHR outer and H mirroring but leaves CHR inner writable");
    }
    const auto state = run.save();
    run.nes.reset();
    require(run.cpu(0x8000) == 0 && run.cpu(0xc000) == 2 && run.ppu(0) == 0,
            "519 reset returns to menu and disables DIP address replacement");
    cart.write_cpu(0x8083, 0x12, 0);
    require(run.cpu(0xc000) == 6 && run.ppu(0) == 0x12 && cart.nametable(0x2400) == 0x400,
            "519 reset releases the outer lock");
    run.restore(state);
    cart.write_cpu(0x8000, 0, 0);
    require(run.cpu(0x8010) == 0xaf && run.ppu(0) == 0x34 && cart.nametable(0x2400) == 0,
            "519 state restores the lock, latched banks, DIP and mirroring");
    run.nes.power();
    require(run.cpu(0xc000) == 2 && run.ppu(0) == 0, "519 power clears the latch");
}

void littlecom_outer_latch() {
    const auto image = make_rom({.mapper = 541, .prg_size = 0x100000, .chr_size = 0, .chr_ram = 7});
    Runner run(image.bytes);
    auto& cart = nespole::nes::MapperBusTestAccess::cartridge(run.nes);
    require(run.cpu(0x8000) == 0 && run.cpu(0xc000) == 2 && cart.nametable(0x2400) == 0 &&
            run.ppu(0x1234) == 0, "541 starts in the horizontal menu with empty CHR-RAM");
    cart.write_chr(0x0234, 0x14);
    cart.write_chr(0x1234, 0x41);
    for (unsigned bank = 0; bank < 64; ++bank) {
        cart.write_cpu(0xc001 | (bank << 2), 0xff, 0);
        require(run.cpu(0x8000) == (bank & ~1u) * 2 && run.cpu(0xc000) == (bank | 1) * 2 &&
                cart.nametable(0x2400) == 0x400, "541 selects each 32 KiB slot with vertical mirroring");
        cart.write_cpu(0xff02 | (bank << 2), 0xff, 0);
        require(run.cpu(0x8000) == bank * 2 && run.cpu(0xc000) == bank * 2 &&
                cart.nametable(0x2400) == 0 && run.ppu(0x0234) == 0x14 && run.ppu(0x1234) == 0x41,
                "541 selects each mirrored 16 KiB slot with horizontal mirroring and unbanked CHR-RAM");
    }
    cart.write_cpu(0xbfff, 0, 0);
    require(run.cpu(0x8000) == 126 && cart.nametable(0x2400) == 0, "541 ignores writes to $8000-$BFFF");
    const auto state = run.save();
    run.nes.reset();
    require(run.cpu(0x8000) == 0 && run.cpu(0xc000) == 2 && run.ppu(0x1234) == 0x41,
            "541 reset clears the address latch without erasing CHR-RAM");
    run.restore(state);
    require(run.cpu(0x8000) == 126 && run.cpu(0xc000) == 126, "541 restores the address latch");
    run.nes.power();
    require(run.cpu(0xc000) == 2, "541 power returns to the menu");
}

void tenchi_outer_latch() {
    const auto image = make_rom({.mapper = 546, .prg_size = 0x80000, .chr_size = 0, .prg_ram = 7, .chr_ram = 7});
    Runner run(image.bytes);
    auto& cart = nespole::nes::MapperBusTestAccess::cartridge(run.nes);
    std::uint64_t cycle = 100;
    const auto write = [&](std::uint16_t address, std::uint8_t value) {
        cart.write_cpu(address, value, cycle);
        cycle += 2;
    };
    const auto serial = [&](std::uint16_t address, unsigned value) {
        for (unsigned bit = 0; bit < 5; ++bit) write(address, (value >> bit) & 1);
    };
    require(run.cpu(0x8000) == 0 && run.cpu(0xc000) == 0 && cart.nametable(0x2c00) == 0,
            "546 starts in the mirrored menu with MMC1 lower one-screen mirroring");
    cart.write_chr(0x0234, 0x23);
    cart.write_chr(0x1234, 0x32);
    for (unsigned bank = 0; bank < 16; ++bank) {
        write(0x8000 | bank, 0x80);
        require(run.cpu(0x8000) == bank * 2 && run.cpu(0xc000) == bank * 2,
                "546 selects each mirrored 16 KiB NROM bank");
        write(0x9020 | bank, 0x80);
        require(run.cpu(0x8000) == (bank & ~1u) * 2 && run.cpu(0xc000) == (bank | 1) * 2,
                "546 selects each NROM pair through the $9000 mirror");
        write(0x8030 | bank, 0x80);
        serial(0xe000, bank);
        require(run.cpu(0x8000) == 32 + bank * 2 && run.cpu(0xc000) == 62 &&
                run.ppu(0x0234) == 0x23 && run.ppu(0x1234) == 0x32,
                "546 MMC1 mode overrides NROM and selects each bank in the upper PRG half");
    }
    write(0x8090, 0x80);
    constexpr unsigned low[]{40, 40, 32, 42}, high[]{42, 42, 42, 62};
    constexpr unsigned nt2400[]{0, 0x400, 0x400, 0}, nt2800[]{0, 0x400, 0, 0x400};
    for (unsigned mode = 0; mode < 4; ++mode) {
        serial(0x8100, 0x10 | (mode << 2) | mode);
        serial(0xa000, 0x11);
        serial(0xc000, 3);
        serial(0xe000, 5);
        require(run.cpu(0x8000) == low[mode] && run.cpu(0xc000) == high[mode] &&
                cart.nametable(0x2400) == nt2400[mode] && cart.nametable(0x2800) == nt2800[mode] &&
                run.ppu(0x0234) == 0x23 && run.ppu(0x1234) == 0x32,
                "546 runs all MMC1 PRG and mirror modes at non-latching addresses with fixed CHR-RAM");
    }
    cart.write_chr(0x1234, 0x54);
    require(run.ppu(0x1234) == 0x32, "546 can protect CHR-RAM from writes");
    write(0x6000, 0x65);
    require(run.cpu(0x6000) == 0x65, "546 CHR and WRAM enables are independent");
    serial(0xe000, 0x15);
    write(0x6000, 0x76);
    require(cart.peek_cpu(0x6000).mask == 0, "546 MMC1 PRG register can disable WRAM");
    const auto state = run.save();
    run.nes.reset();
    cart.write_chr(0x1234, 0x87);
    require(run.cpu(0x8000) == 0 && run.cpu(0xc000) == 0 && run.ppu(0x1234) == 0x87 &&
            cart.nametable(0x2c00) == 0 && run.cpu(0x6000) == 0x65,
            "546 reset clears both latches and both protections without erasing WRAM");
    run.restore(state);
    cart.write_chr(0x1234, 0x98);
    require(run.cpu(0x8000) == 42 && run.cpu(0xc000) == 62 && run.ppu(0x1234) == 0x32 &&
            cart.nametable(0x2800) == 0x400 && cart.peek_cpu(0x6000).mask == 0,
            "546 restores outer PRG and CHR protection together with MMC1 mapping");
    write(0x8000, 0x80);
    cart.write_chr(0x1234, 0x98);
    require(run.cpu(0x8000) == 0 && run.ppu(0x1234) == 0x98, "546 outer latch is rewritable");
}

void bmc_280(unsigned submapper) {
    const auto image = make_rom({.mapper = 280, .submapper = submapper,
                                 .prg_size = 0xa0000, .chr_size = 0, .chr_ram = 7});
    Runner run(image.bytes);
    auto& cart = nespole::nes::MapperBusTestAccess::cartridge(run.nes);
    require(run.cpu(0x8000) == 0 && run.cpu(0xc000) == 0 && cart.nametable(0x2400) == 0x400,
            "280 powers on in the vertical menu");
    cart.write_cpu(0x801e, 5, 0);
    cart.write_chr(0x1234, 0x35);
    require(run.cpu(0x8000) == 14 && run.cpu(0xc000) == 0 && run.ppu(0x1234) == 0x35 &&
            cart.nametable(0x2400) == 0, "280 menu mode fixes upper PRG and allows CHR writes");
    cart.write_cpu(0xff9e, 5, 0);
    cart.write_chr(0x1234, 0xff);
    require(run.cpu(0x8000) == 14 && run.cpu(0xc000) == 14 && run.ppu(0x1234) == 0x35,
            "280 game mode with A0 low mirrors one PRG bank and protects CHR-RAM");
    cart.write_cpu(0xff9d, 5, 0);
    require(run.cpu(0x8000) == 12 && run.cpu(0xc000) == 14 && cart.nametable(0x2400) == 0x400,
            "280 game mode with A0 high connects CPU A14");
    run.nes.reset();
    require(run.cpu(0x8000) == 64 && run.cpu(0xc000) == 78, "280 reset on large carts switches to UNROM");
    cart.write_cpu(0xc018, 5, 0);
    cart.write_chr(0x1234, 0x53);
    require(run.cpu(0x8000) == (submapper == 1 ? 76 : 74) && run.cpu(0xc000) == 78 &&
            run.ppu(0x1234) == 0x53 && cart.nametable(0x2400) == 0x400 &&
            cart.peek_cpu(0x6000).mask == 0, "280 UNROM variant decodes PRG, leaves CHR writable and has no WRAM");
    const auto state = run.save();
    run.nes.reset();
    require(run.cpu(0x8000) == 0 && run.cpu(0xc000) == 0, "280 next reset returns to the menu");
    run.restore(state);
    require(run.cpu(0x8000) == (submapper == 1 ? 76 : 74), "280 restores the UNROM mode and both latches");
    run.nes.power();
    require(run.cpu(0x8000) == 0 && run.cpu(0xc000) == 0, "280 power returns to the menu");

    const auto small = make_rom({.mapper = 280, .submapper = submapper,
                                 .prg_size = 0x80000, .chr_size = 0, .chr_ram = 7});
    Runner nrom(small.bytes);
    nrom.nes.reset();
    require(nrom.cpu(0x8000) == 0 && nrom.cpu(0xc000) == 0, "280 512 KiB carts stay in NROM mode on reset");
}

void hp898f() {
    const auto image = make_rom({.mapper = 319, .prg_size = 0x20000, .chr_size = 0x20000});
    Runner run(image.bytes);
    auto& cart = nespole::nes::MapperBusTestAccess::cartridge(run.nes);
    require(run.cpu(0x8000) == 0 && run.cpu(0xc000) == 0 && run.ppu(0) == 0 &&
            cart.nametable(0x2400) == 0, "319 powers on with mirrored PRG bank zero and horizontal mirroring");
    for (unsigned bank = 0; bank < 8; ++bank) {
        const auto pins = ((bank & 6) << 2) | ((bank & 1) << 5);
        cart.write_cpu(0x7fff, pins, 0);
        require(run.cpu(0x8000) == bank * 2 && run.cpu(0xc000) == bank * 2 &&
                cart.nametable(0x2400) == 0, "319 A2-high register selects a mirrored 16 KiB bank");
        cart.write_cpu(0x6004, pins | 0xc0, 0);
        require(run.cpu(0x8000) == (bank & ~1u) * 2 && run.cpu(0xc000) == (bank | 1) * 2 &&
                cart.nametable(0x2400) == 0x400, "319 PRG mode bit connects CPU A14 and bit 7 selects vertical");
    }
    for (unsigned bank = 0; bank < 16; ++bank) {
        cart.write_cpu(0x7ffb, (bank << 4) | 0x0e, 0);
        require(run.ppu(0x1fff) == bank * 8 + 7, "319 A2-low register selects an 8 KiB CHR bank");
    }
    cart.write_cpu(0x8000, 0, 0);
    cart.write_cpu(0x4004, 0, 0);
    cart.write_cpu(0x5004, 0, 0);
    require(run.ppu(0) == 120 && run.cpu(0xc000) == 14, "319 ignores writes outside $6000-$7FFF");
    require(cart.dip_count() == 1 && cart.set_dip(1) && !cart.set_dip(2) &&
            cart.peek_cpu(0x5ff0).resolve(0x85) == 0xc5 && cart.read_cpu(0x5000, 0x85).mask == 0x40 &&
            cart.peek_cpu(0x4ff0).mask == 0 && cart.peek_cpu(0x6000).mask == 0,
            "319 solder pad drives only D6 throughout $5000-$5FFF; other low windows float");
    const auto state = run.save();
    run.nes.reset();
    require(run.cpu(0xc000) == 0 && run.ppu(0) == 0 && cart.nametable(0x2400) == 0,
            "319 reset clears both registers");
    run.restore(state);
    require(run.cpu(0xc000) == 14 && run.ppu(0) == 120 && cart.nametable(0x2400) == 0x400,
            "319 restores PRG, CHR and mirroring");
}

void k3017_unsupported_submappers() {
    for (const auto& [mapper, submapper] : {std::pair{280u, 2u}, {319u, 1u}}) {
        const auto image = make_rom({.mapper = mapper, .submapper = submapper});
        nespole::nes::Cartridge cart;
        std::string error;
        require(!cart.load(image.bytes, error) &&
                error == "Unsupported NES mapper " + std::to_string(mapper) + " submapper " + std::to_string(submapper),
                "K-3017/HP-898F rejects unassigned submappers");
    }
}

void littlecom_unsupported_submappers() {
    for (const unsigned mapper : {519, 541, 546}) {
        const auto image = make_rom({.mapper = mapper, .submapper = 1});
        nespole::nes::Cartridge cart;
        std::string error;
        require(!cart.load(image.bytes, error) && error == "Unsupported NES mapper " + std::to_string(mapper) + " submapper 1",
                "LittleCom/EH8813A only registers submapper 0");
    }
}

class OuterLatchProbe : public Runner {
public:
    explicit OuterLatchProbe(RomSpec spec) : Runner(tagged_rom(spec).bytes) {}

    nespole::nes::Cartridge& cart() { return nespole::nes::MapperBusTestAccess::cartridge(nes); }
    void write(std::uint16_t a, std::uint8_t v) { cart().write_cpu(a, v, 0); }
    void prg(std::array<unsigned, 4> banks) {
        for (unsigned slot = 0; slot < banks.size(); ++slot) {
            const std::uint16_t a = 0x8000 + slot * 0x2000;
            require((cpu(a) | (unsigned(cpu(a + 1)) << 8)) == banks[slot], "Outer latch maps the expected PRG slot");
        }
    }
    void prg16(unsigned lower, unsigned upper) {
        prg({2 * lower, 2 * lower + 1, 2 * upper, 2 * upper + 1});
    }
    void mirror(bool horizontal) {
        require(cart().nametable(0x2400) == (horizontal ? 0 : 0x400) &&
                cart().nametable(0x2800) == (horizontal ? 0x400 : 0), "Outer latch selects H/V mirroring");
    }

private:
    static RomImage tagged_rom(const RomSpec& spec) {
        auto rom = make_rom(spec);
        for (std::size_t offset = 0; offset < rom.prg_size; offset += 0x2000) {
            const auto bank = offset / 0x2000;
            rom.prg()[offset + 1] = bank >> 8;
            rom.prg()[offset + 2] = 0x05;
            rom.prg()[offset + 3] = 0xff;
        }
        for (std::size_t offset = 0; offset < rom.chr().size(); offset += 0x1000)
            rom.chr()[offset] = offset / 0x1000;
        return rom;
    }
};

void outer_latch_300() {
    OuterLatchProbe f({.mapper = 300, .prg_size = 0x20000, .chr_size = 0x10000});
    f.prg16(0, 0);
    f.mirror(false);
    for (unsigned bank = 0; bank < 8; ++bank) {
        f.write(0xe002 | (bank << 2) | (bank & 1), 0xff);
        f.prg16(bank, bank);
        require(f.ppu(0) == 2 * bank && f.ppu(0x1000) == 2 * bank + 1, "300 banks PRG and CHR together");
        f.mirror(bank & 1);
    }
    f.write(0x6000, 0);
    const auto saved = f.save();
    f.nes.reset();
    f.prg16(7, 7);
    f.nes.power();
    f.prg16(0, 0);
    f.restore(saved);
    f.prg16(7, 7);
    f.mirror(true);
}

void outer_latch_310() {
    OuterLatchProbe f({.mapper = 310, .prg_size = 0x400000, .chr_size = 0, .chr_ram = 9});
    f.prg16(0, 1);
    f.cart().write_chr(0, 0xff);
    require(f.ppu(0) == 0, "310 powers on with CHR writes disabled");
    for (unsigned outer = 0; outer < 4; ++outer) {
        const unsigned bank = outer * 64 + 0x25;
        f.write(0xbfff, 0xe5);
        f.write(0xfff1 | (outer << 2), 0xfc | outer);
        f.prg16(bank, bank | 7);
        f.cart().write_chr(0, 0x10 + outer);
        f.write(0xc002 | (outer << 2), outer);
        f.prg({2 * bank + 1, 2 * bank + 1, 2 * bank + 1, 2 * bank + 1});
        f.cart().write_chr(0x1fff, 0x20 + outer);
        f.write(0xc003 | (outer << 2), outer);
        f.prg16(bank, bank);
        f.cart().write_chr(0x1fff, 0xff);
        f.write(0xc000 | (outer << 2), outer);
        f.prg16(bank & ~1u, bank | 1);
        f.cart().write_chr(0, 0xff);
        require(f.ppu(0) == 0x10 + outer && f.ppu(0x1fff) == 0x20 + outer,
                "310 selects four independent CHR-RAM banks and protects modes 0 and 3");
        f.mirror(true);
    }
    const auto saved = f.save();
    f.nes.reset();
    f.prg16(0, 1);
    f.mirror(false);
    require(f.ppu(0) == 0x10, "310 reset clears the latches but preserves CHR-RAM");
    f.nes.power();
    f.prg16(0, 1);
    f.restore(saved);
    f.prg16(228, 229);
    require(f.ppu(0) == 0x13, "310 save state restores CHR bank and contents");
}

void outer_latch_314() {
    OuterLatchProbe f({.mapper = 314, .prg_size = 0x400000, .chr_size = 0x80000});
    f.prg16(7, 7);
    f.mirror(false);
    f.write(0x5ffc, 0xa7);
    f.write(0x5ffd, 0xff);
    f.write(0x5ffe, 0xff);
    f.write(0x5fff, 0x00);
    f.write(0x6000, 0x00);
    f.prg16(254, 255);
    require(f.ppu(0) == 126 && f.ppu(0x1000) == 127, "314 combines both CHR latch fields");
    f.mirror(true);
    f.write(0x5001, 0x20);
    f.prg16(192, 192);
    f.write(0x5001, 0x60);
    f.prg16(193, 193);
    f.write(0x5000, 0x27);
    for (unsigned inner = 0; inner < 8; ++inner) {
        f.write(0x8003, inner);
        f.prg16(192 + inner, 199);
    }
    f.write(0xc002, 7);
    f.prg16(197, 199);
    const auto saved = f.save();
    f.nes.reset();
    f.prg16(197, 199);
    f.nes.power();
    f.prg16(7, 7);
    f.restore(saved);
    f.prg16(197, 199);
    require(f.ppu(0) == 126, "314 save state restores both CHR latch fields");

    OuterLatchProbe ram({.mapper = 314, .prg_size = 0x20000, .chr_size = 0, .chr_ram = 9});
    ram.write(0x5000, 0x84);
    ram.cart().write_chr(0, 0xa5);
    ram.write(0x5000, 0x80);
    require(ram.ppu(0) == 0, "314 CHR-RAM variant switches RAM banks");
    ram.write(0x5000, 0x84);
    require(ram.ppu(0) == 0xa5, "314 CHR-RAM variant keeps writable data in the selected bank");
}

void outer_latch_320() {
    OuterLatchProbe f({.mapper = 320, .prg_size = 0x200000, .chr_size = 0, .flags = 1});
    f.prg16(0, 15);
    for (unsigned outer = 0; outer < 16; ++outer) {
        f.write(0xf0e0 | outer, 0x0a);
        f.prg16((outer << 3) | 10, (outer << 3) | 15);
        f.write(0xf0df, 3);
        f.prg16((outer << 3) | 3, (outer << 3) | 15);
        f.write(0xf0f0 | outer, 0x0a);
        f.prg16((outer << 3) | 2, (outer << 3) | 7);
    }
    f.mirror(false);
    f.cart().write_chr(0x1000, 0x72);
    const auto saved = f.save();
    f.nes.reset();
    f.prg16(0, 15);
    require(f.ppu(0x1000) == 0x72, "320 unbanked CHR-RAM survives reset");
    f.nes.power();
    f.prg16(0, 15);
    f.restore(saved);
    f.prg16(122, 127);
}

void outer_latch_331() {
    OuterLatchProbe f({.mapper = 331, .prg_size = 0x80000, .chr_size = 0x80000});
    f.prg16(0, 7);
    f.write(0x9fff, 0xff);
    f.prg16(0, 7);
    f.write(0xbfff, 0x39);
    f.write(0xdfff, 0xca);
    for (unsigned outer = 0; outer < 4; ++outer) {
        const unsigned bank = outer << 3;
        f.write(0xffff, 0x04 | outer);
        require(f.cart().read_chr(0) == 32 * outer + 7, "331 maps inner register A to the first pattern table");
        f.prg16(bank + 1, bank + 7);
        require(f.ppu(0x1000) == 32 * outer + 25, "331 maps inner register B to the second pattern table");
        f.prg16(bank + 1, bank + 7);
        f.cart().read_chr(0x1000);
        f.prg16(bank + 2, bank + 7);
        f.write(0xe000, 0x08 | outer);
        f.prg16(bank + 2, bank + 3);
        f.cart().read_chr(0);
        f.prg16(bank, bank + 1);
        f.mirror(false);
    }
    f.write(0xe000, 0x0f);
    f.cart().read_chr(0x1000);
    f.mirror(true);
    const auto saved = f.save();
    f.nes.reset();
    f.prg16(26, 27);
    f.nes.power();
    f.prg16(0, 7);
    f.restore(saved);
    f.prg16(26, 27);
    require(f.ppu(0) == 103 && f.ppu(0x1000) == 121, "331 restores both latches and the last pattern read");
}

void outer_latch_335() {
    OuterLatchProbe f({.mapper = 335, .prg_size = 0x40000, .chr_size = 0x20000});
    f.prg16(0, 1);
    f.mirror(true);
    for (unsigned bank = 0; bank < 8; ++bank) {
        f.write(0xffff, 0xa8 | bank);
        f.prg16(2 * bank, 2 * bank + 1);
        f.mirror(false);
        f.write(0xc000, 0x10 | bank);
        f.prg16(2 * bank, 2 * bank);
        f.write(0xdfff, 0x18 | bank);
        f.prg16(2 * bank + 1, 2 * bank + 1);
    }
    for (unsigned chr = 0; chr < 16; ++chr) {
        f.write(0xbfff, 0xf0 | chr);
        require(f.ppu(0) == chr * 2, "335 decodes only the low four CHR bank bits");
    }
    f.write(0xc000, 0x62);
    f.write(0xe000, 0);
    f.write(0x8000, 0);
    f.prg16(4, 5);
    f.mirror(false);
    require(f.ppu(0) == 30, "335 lock blocks writes to both registers");
    const auto saved = f.save();
    f.nes.reset();
    f.write(0xf000, 0);
    f.prg16(4, 5);
    f.nes.power();
    f.prg16(0, 1);
    f.write(0xffff, 0x03);
    f.prg16(6, 7);
    f.restore(saved);
    f.write(0x8000, 0);
    f.prg16(4, 5);
    require(f.ppu(0) == 30, "335 save state restores CHR bank and write lock");
}
}

namespace {

void late_outer_latch() {
    {
        auto image = make_rom({.mapper = 449, .prg_size = 0x100000, .chr_size = 0});
        for (unsigned i = 0; i < 16; ++i) image.prg()[34 * 0x4000 + i] = i;
        Mmc1Board cart(image.bytes);
        require(cart.peek_cpu(0x8000).value == 0 && cart.peek_cpu(0xc000).value == 14, "449 starts in UNROM");
        cart.write(0x810b, 0);
        require(cart.peek_cpu(0x8010).value == 68 && cart.peek_cpu(0xc000).value == 78 &&
                cart.nametable(0x2400) == 0, "449 UNROM outer/inner banks and H mirroring");
        cart.write(0x8388, 0);
        require(cart.set_dip(13) && cart.peek_cpu(0x8002).value == 13 && cart.peek_cpu(0xc004).value == 13,
                "449 solder pads select a menu in both mirrored windows");
        cart.write(0x8189, 0);
        require(cart.peek_cpu(0xc000).value == 70 && cart.nametable(0x2400) == 0x400, "449 NROM-256 and V mirroring");
        for (unsigned i = 0; i < 4; ++i) {
            cart.write(0x8080, i);
            cart.write_chr(0x100, 0x30 + i);
        }
        for (unsigned i = 0; i < 4; ++i) {
            cart.write(0x8080, i);
            require(cart.read_chr(0x100) == 0x30 + i, "449 selects four independently writable CHR-RAM banks");
        }
        cart.reset();
        require(cart.peek_cpu(0xc000).value == 14 && cart.dip_value() == 13, "449 reset clears latches, not pads");
    }
    {
        Mmc1Board cart({.mapper = 454, .prg_size = 0x100000, .chr_size = 0});
        cart.write(0x807e, 0);
        require(cart.peek_cpu(0x8000).value == 62 && cart.peek_cpu(0xc000).value == 0 &&
                cart.nametable(0x2400) == 0, "454 inverse UNROM slot and mirroring");
        cart.write_chr(0, 0x39);
        cart.write(0x808d, 0);
        cart.write_chr(0, 0xaa);
        require(cart.peek_cpu(0x8000).value == 4 && cart.peek_cpu(0xc000).value == 6 &&
                cart.read_chr(0) == 0x39, "454 NROM-256 protects CHR-RAM");
        cart.write(0x80ac, 0);
        require(cart.peek_cpu(0x8000).value == 22 && cart.peek_cpu(0xc000).value == 22, "454 NROM-128 title");
        cart.write(0x817e, 5);
        cart.write(0x8000, 2);
        require(cart.peek_cpu(0x8000).value == 116 && cart.peek_cpu(0xc000).value == 126 &&
                cart.nametable(0x2400) == 0, "454 locks outer, mode, and mirror but not inner bank");
        cart.reset();
        cart.write(0x808d, 0);
        require(cart.peek_cpu(0xc000).value == 6 && cart.nametable(0x2400) == 0x400, "454 warm reset unlocks");
    }
    {
        Mmc1Board cart({.mapper = 462, .prg_size = 0x100000, .chr_size = 0});
        cart.write(0xa123, 0x90);
        cart.write(0xc000, 3);
        require(cart.peek_cpu(0x8000).value == 70 && cart.peek_cpu(0xc000).value == 78 &&
                cart.nametable(0x2400) == 0x400, "462 selects UNROM outer and inner banks plus V mirroring");
        cart.write(0xbfff, 0xc0);
        cart.write(0xe000, 0x15);
        require(cart.peek_cpu(0x8000).value == 116 && cart.peek_cpu(0xc000).value == 118 &&
                cart.nametable(0x2000) == 0x400, "462 selects an AOROM title and upper single screen");
        cart.write_chr(0, 0x35);
        cart.write(0x9000, 2);
        require(cart.peek_cpu(0x8000).value == 104 && cart.nametable(0x2c00) == 0 &&
                cart.read_chr(0) == 0x35, "462 AOROM lower single screen and unbanked CHR-RAM");
        cart.reset();
        require(cart.peek_cpu(0xc000).value == 14 && cart.nametable(0x2400) == 0, "462 reset returns to UNROM");
    }
    {
        Mmc1Board cart({.mapper = 463, .prg_size = 0x100000, .chr_size = 0x20000});
        cart.write(0x5001, 7);
        require(cart.peek_cpu(0x8000).value == 0, "463 ignores writes with the DIP-selected address bit low");
        for (unsigned dip = 0; dip < 8; ++dip) {
            require(cart.set_dip(dip), "463 exposes one decoder selection for each of eight DIP positions");
            const auto base = 0x5000 | (0x10 << dip);
            cart.write(base, 5);
            cart.write(base + 1, 3 + dip);
            cart.write(base + 2, dip + 1);
            require(cart.peek_cpu(0x8000).value == 2 * (dip + 3) && cart.peek_cpu(0xc000).value == 2 * (dip + 3) &&
                    cart.read_chr(0) == (dip + 1) * 8 && cart.nametable(0x2400) == 0, "463 NROM-128 and CHR slots");
        }
        cart.write(0x5800, 0);
        cart.write(0x5801, 5);
        require(cart.peek_cpu(0x8000).value == 8 && cart.peek_cpu(0xc000).value == 10 &&
                cart.nametable(0x2400) == 0x400, "463 NROM-256 and V mirroring");
        cart.reset();
        require(cart.peek_cpu(0x8000).value == 0 && cart.dip_value() == 7, "463 reset clears registers, not pads");
    }
}

void blazepro() {
    using namespace nespole::nes;
    Mmc1Board cart({.mapper = 468, .prg_size = 0x100000, .chr_size = 0, .chr_ram = 0x0b});
    cart.write(0x5701, 1);
    cart.write(0x5700, 0x9c);
    cart.write(0x8000, 3);
    require(cart.peek_cpu(0x8000).value == 38 && cart.peek_cpu(0xc000).value == 62 &&
            cart.nametable(0x2400) == 0, "468 UNROM inner and outer bank / fixed upper bank / mirroring");
    cart.write(0x5700, 0x40);
    cart.write(0x8000, 0x12);
    require(cart.peek_cpu(0x8000).value == 40 && cart.nametable(0x2000) == 0x400, "468 chooses an AxROM title");
    cart.write(0x5601, 0x80);
    cart.write(0x5700, 0x9c);
    cart.write(0x5701, 0);
    require(cart.peek_cpu(0x8000).value == 40 && cart.nametable(0x2000) == 0x400,
            "468 supervisor lock blocks both outer and mode writes");
    Bytes saved;
    StateArchive writer{&saved};
    writer.cartridge(cart, StateArchive::Layout::Controls);
    cart.reset();
    cart.write(0x5700, 0x90);
    cart.write(0x8000, 0x07);
    cart.write(0xc000, 5);
    require(cart.nametable(0x2400) == 0, "468 unlocks on reset and enters Holy Diver mode");
    StateArchive reader{nullptr, saved};
    reader.cartridge(cart, StateArchive::Layout::Controls);
    require(reader.valid && cart.peek_cpu(0x8000).value == 40, "468 restores the supervisor and its active slot");

    struct SlotTest {
        unsigned sub, selector;
        std::uint16_t address;
        unsigned value, bank;
    };
    constexpr SlotTest slots[]{
        {0, 0x00, 0xe000, 3, 6}, {0, 0x10, 0xe000, 5, 10},
        {0, 0x40, 0x8000, 3, 12}, {0, 0x58, 0xe000, 3, 12},
        {0, 0x60, 0x8000, 9, 36}, {0, 0x70, 0xe000, 3, 4},
        {0, 0x80, 0xa000, 3, 6}, {0, 0x98, 0x8000, 3, 6},
        {0, 0xa0, 0xa000, 3, 3}, {0, 0xb0, 0x8000, 3, 6},
        {0, 0xc0, 0x8000, 0x30, 12}, {0, 0xd0, 0x8000, 3, 12},
        {0, 0xe0, 0x5000, 4, 28},
        {1, 0x00, 0x8001, 3, 3}, {1, 0x10, 0x8001, 3, 3}, {1, 0x20, 0x8001, 3, 3},
        {1, 0x40, 0x8000, 3, 12}, {1, 0x58, 0xe000, 3, 12},
        {1, 0x60, 0x8000, 9, 36}, {1, 0x78, 0x8000, 3, 6},
        {1, 0xc0, 0x8000, 0x30, 12}, {1, 0xd0, 0x8000, 3, 12}, {1, 0xe0, 0x5000, 4, 28},
        {2, 0x00, 0x8000, 3, 3}, {2, 0x10, 0x8000, 3, 3},
        {2, 0x20, 0x8000, 3, 3}, {2, 0x30, 0x8000, 3, 3},
        {3, 0x00, 0x8000, 3, 6}, {3, 0x10, 0x8000, 3, 6},
        {3, 0x20, 0xe000, 3, 6}, {3, 0x78, 0x8000, 3, 6},
        {4, 0x00, 0x8000, 3, 3}, {4, 0x10, 0x8000, 3, 3}, {4, 0x40, 0xf000, 3, 6},
        {5, 0x00, 0xa000, 3, 3},
    };
    for (unsigned sub = 0; sub < 6; ++sub) {
        Mmc1Board multi({.mapper = 468, .submapper = sub, .prg_size = 0x100000, .chr_size = 0});
        multi.write(0x5701, 0);
        multi.write(0x5702, 0);
        for (const auto& test : slots) {
            if (sub != test.sub) continue;
            multi.write(0x5700, test.selector);
            if (test.address == 0xe000 && (test.selector <= 0x10 || sub == 3)) {
                multi.serial(test.address, test.value);
            } else {
                if (sub == 1 && test.selector <= 0x20) multi.write(0x8000, 6);
                if (sub == 5) multi.write(0x8000, 9);
                multi.write(test.address, test.value);
            }
            const auto actual = multi.peek_cpu(0x8000).value;
            require(actual == test.bank, "468 slot " + std::to_string(sub) + "/" +
                    std::to_string(test.selector) + " expected PRG bank " + std::to_string(test.bank) +
                    ", got " + std::to_string(actual));
        }
    }
    for (unsigned sub : {1u, 3u}) {
        Mmc1Board multi({.mapper = 468, .submapper = sub, .prg_size = 0x100000, .chr_size = 0x40000});
        for (unsigned mode = 0; mode < 2; ++mode) {
            multi.write(0x5700, mode << 4);
            if (sub == 1) {
                multi.write(0x8000, 0);
                multi.write(0x8001, 0x83);
            } else {
                multi.write(0xd000, 0x82);
            }
            require(multi.read_chr(0) == (mode == 0 ? 0x82 : 2), "468 selects 256 or 128 KiB CHR decoding");
        }
    }
    require(!find_mapper({468, 6}), "468 rejects an unassigned submapper");
}

void blazepro_fme7_window() {
    Mmc1Board cart({.mapper = 468, .submapper = 5, .prg_size = 0x100000, .chr_size = 0, .prg_ram = 7});
    cart.write(0x5701, 1);
    cart.write(0x5700, 0);
    cart.write(0x8000, 8);
    cart.write(0xa000, 5);
    require(cart.peek_cpu(0x6000).value == 37, "468 FME-7 command 8 maps PRG-ROM with the slot's outer bank");
    cart.write(0x6000, 0x66);
    require(cart.peek_cpu(0x6000).value == 37, "468 FME-7 low PRG-ROM is read-only");
    cart.write(0xa000, 0xc0);
    cart.write(0x6000, 0x55);
    require(cart.peek_cpu(0x6000).value == 0x55, "468 FME-7 command 8 enables work RAM");
    cart.write(0xa000, 0x40);
    cart.write(0x6000, 0x22);
    require(cart.peek_cpu(0x6000).mask == 0, "468 FME-7 command 8 disables the 6264 work RAM");
    cart.write(0xa000, 0xc0);
    require(cart.peek_cpu(0x6000).value == 0x55, "468 FME-7 disabled work RAM ignores writes");
}

void blazepro_ram_gates() {
    Mmc1Board mmc1({.mapper = 468, .prg_size = 0x100000, .chr_size = 0, .prg_ram = 7});
    mmc1.write(0x5700, 0);
    mmc1.write(0x6000, 0x42);
    mmc1.serial(0xe000, 0x10);
    require(mmc1.peek_cpu(0x6000).mask == 0, "468 MMC1 PRG bit 4 disables work RAM");
    mmc1.write(0x6000, 0x24);
    mmc1.serial(0xe000, 0);
    require(mmc1.peek_cpu(0x6000).value == 0x42, "468 MMC1 work RAM re-enables without accepting disabled writes");

    Mmc1Board mmc3({.mapper = 468, .submapper = 1, .prg_size = 0x100000, .chr_size = 0, .prg_ram = 7});
    mmc3.write(0x5700, 0x20);
    mmc3.write(0xa001, 0x80);
    mmc3.write(0x6000, 0x55);
    mmc3.write(0xa001, 0xc0);
    mmc3.write(0x6000, 0x33);
    require(mmc3.peek_cpu(0x6000).value == 0x55, "468 MMC3 work-RAM write-protect preserves readable data");
    mmc3.write(0xa001, 0);
    require(mmc3.peek_cpu(0x6000).mask == 0, "468 MMC3 can disable work RAM");

    Mmc1Board vrc7({.mapper = 468, .submapper = 4, .prg_size = 0x100000, .chr_size = 0, .prg_ram = 7});
    vrc7.write(0x5700, 0x10);
    require(vrc7.peek_cpu(0x6000).mask == 0, "468 VRC7 starts with work RAM disabled");
    vrc7.write(0xe000, 0x80);
    vrc7.write(0x6000, 0x99);
    require(vrc7.peek_cpu(0x6000).value == 0x99, "468 VRC7 control bit 7 enables work RAM");
    vrc7.write(0xe000, 0);
    require(vrc7.peek_cpu(0x6000).mask == 0, "468 VRC7 can disable work RAM again");
}

void blazepro_surom_ram() {
    Mmc1Board cart({.mapper = 468, .prg_size = 0x100000, .chr_size = 0, .prg_ram = 7, .chr_ram = 7});
    cart.write(0x5701, 0);
    cart.write(0x5700, 0x10);
    cart.write(0x6000, 0x42);
    cart.serial(0xa000, 0x10);
    require(cart.peek_cpu(0x8000).value == 32, "468 SUROM CHR bit 4 selects the upper PRG half");
    require(cart.peek_cpu(0x6000).value == 0x42 && cart.peek_cpu(0x6000).mask == 0xff,
            "468 SUROM CHR bit 4 does not disable work RAM");
    cart.write(0x6000, 0x24);
    cart.serial(0xe000, 0x10);
    require(cart.peek_cpu(0x6000).mask == 0, "468 SUROM PRG bit 4 still disables work RAM");
    cart.write(0x6000, 0x66);
    cart.serial(0xe000, 0);
    require(cart.peek_cpu(0x6000).value == 0x24, "468 SUROM upper PRG half preserves work RAM");
}

void blazepro_txsrom() {
    Mmc1Board cart({.mapper = 468, .submapper = 1, .prg_size = 0x100000, .chr_size = 0x40000});
    cart.write(0x5700, 0x20);
    cart.write(0x8000, 0);
    cart.write(0x8001, 0x80);
    cart.write(0x8000, 1);
    cart.write(0x8001, 0);
    cart.write(0xa000, 2);
    require(cart.nametable(0x2000) == 0x400 && cart.nametable(0x2400) == 0x400 &&
            cart.nametable(0x2800) == 0 && cart.nametable(0x2c00) == 0,
            "468 TxSROM mode 2 selects CIRAM independently from each nametable's CHR bank");
    cart.write(0x8000, 0x82);
    cart.write(0x8001, 0);
    cart.write(0x8000, 0x83);
    cart.write(0x8001, 0x80);
    require(cart.nametable(0x2000) == 0 && cart.nametable(0x2400) == 0x400,
            "468 TxSROM uses the inverted CHR-bank order for CIRAM mapping");
    cart.write(0xa000, 1);
    require(cart.nametable(0x2400) == 0 && cart.nametable(0x2800) == 0x400,
            "468 TxSROM mode 1 still uses horizontal mirroring");
}

void blazepro_vrc_prg() {
    Mmc1Board cart({.mapper = 468, .submapper = 4, .prg_size = 0x100000, .chr_size = 0});
    cart.write(0x5701, 2);
    cart.write(0x5700, 0);
    cart.write(0x8000, 0x45);
    cart.write(0xa000, 0x56);
    cart.write(0xc000, 0x67);
    require(cart.peek_cpu(0x8000).value == 0x45 && cart.peek_cpu(0xa000).value == 0x56 &&
            cart.peek_cpu(0xc000).value == 0x67 && cart.peek_cpu(0xe000).value == 0x7f,
            "468 VRC1 retains seven bank bits in the wide supervisor mode");
    cart.write(0x5700, 0x1e);
    cart.write(0x8000, 0x37);
    require(cart.peek_cpu(0x8000).value == 0x47 && cart.peek_cpu(0xe000).value == 0x4f,
            "468 VRC7 combines a narrow bank with the supervisor outer bits");
    cart.write(0x5701, 0);
    cart.write(0x5700, 0x10);
    cart.write(0x8000, 0x45);
    cart.write(0x8010, 0x56);
    cart.write(0x9000, 0x67);
    require(cart.peek_cpu(0x8000).value == 0x45 && cart.peek_cpu(0xa000).value == 0x56 &&
            cart.peek_cpu(0xc000).value == 0x67 && cart.peek_cpu(0xe000).value == 0x7f,
            "468 VRC7 retains seven bank bits in the wide supervisor mode");
}

void kkachi() {
    using namespace nespole::nes;
    Mmc1Board cart({.mapper = 517, .prg_size = 0x40000, .chr_size = 0, .flags = 1});
    auto* mic = dynamic_cast<KkachiMicrophone*>(cart.peripheral(PeripheralKind::Sensor));
    require(mic && mic->set_level(11) && !mic->set_level(64), "517 exposes a six-bit microphone peripheral");
    cart.write(0x8000, 5);
    require(cart.peek_cpu(0x8000).value == 10 && cart.peek_cpu(0xc000).value == 30 &&
            cart.nametable(0x2400) == 0x400, "517 uses conflict-free UNROM banking and header mirroring");
    require(cart.peek_cpu(0x6000).value == 0 && cart.read_cpu(0x6000).value == 0 &&
            cart.read_cpu(0x6000).value == 1, "517 ADC starts with a low-high preamble; peeks do not advance");
    require(cart.peek_cpu(0x6001).value == 0 && cart.read_cpu(0x6001).value == 0 &&
            cart.read_cpu(0x6001).value == 0 && cart.read_cpu(0x6001).value == 1,
            "517 ADC emits the coarse pulse count");
    for (unsigned i = 0; i < 50; ++i) require(cart.read_cpu(0x6000).value == 1, "517 ADC counts fine pulses");
    require(cart.read_cpu(0x6000).value == 0, "517 ADC fine pulse train ends");
    cart.write(0xf000, 6);
    cart.reset();
    require(cart.peek_cpu(0x8000).value == 12 && cart.peek_cpu(0x6001).value == 1,
            "517 bank writes outside $8xxx do not sample, and reset keeps the bank latch");
}

Bytes save_controls(Mmc1Board& cart) {
    using namespace nespole::nes;
    Bytes saved;
    StateArchive writer{&saved};
    writer.cartridge(cart, StateArchive::Layout::Controls);
    require(writer.valid, "Control state archive write succeeded");
    return saved;
}

void load_controls(Mmc1Board& cart, const Bytes& saved) {
    using namespace nespole::nes;
    StateArchive reader{nullptr, saved};
    reader.cartridge(cart, StateArchive::Layout::Controls);
    require(reader.valid, "Control state archive read succeeded");
}

void reset_multicart_59() {
    Mmc1Board cart({.mapper = 59, .prg_size = 0x20000, .chr_size = 0x10000});
    require(cart.peek_cpu(0x8000).value == 0 && cart.peek_cpu(0xc000).value == 2 &&
            cart.nametable(0x2400) == 0x400, "59 powers on in the vertical 32 KiB menu");
    cart.write(0x805e, 0xff);
    require(cart.peek_cpu(0x8000).value == 8 && cart.peek_cpu(0xc000).value == 10 &&
            cart.read_chr(0) == 48 && cart.nametable(0x2400) == 0,
            "59 selects PRG, CHR and horizontal mirroring by address");
    require(cart.dip_count() == 2 && !cart.set_dip(4), "59 has two jumper pins");
    for (unsigned dip = 0; dip < 4; ++dip) {
        require(cart.set_dip(dip), "59 accepts each menu jumper setting");
        cart.write(0x83bd, 0);
        cart.write(0x8000, 0xff);
        require(cart.peek_cpu(0x8000).mask == 3 && cart.read_cpu(0xffff, 0xa4).resolve(0xa4) == (0xa4 | dip) &&
                cart.read_chr(0) == 40, "59 exposes the jumper on D0-D1 and locks the address latch");
        const auto state = save_controls(cart);
        cart.reset();
        require(cart.peek_cpu(0x8000).value == 0 && cart.dip_value() == dip,
                "59 resets to its menu without moving the physical jumpers");
        load_controls(cart, state);
        require(cart.peek_cpu(0x8000).resolve(0xf0) == (0xf0 | dip) && cart.read_chr(0) == 40,
                "59 restores its locked jumper read mode");
        cart.reset();
    }
    cart.write(0x80b5, 0);
    require(cart.peek_cpu(0x8000).value == 6 && cart.peek_cpu(0xc000).value == 6,
            "59 mirrors the selected 16 KiB PRG bank");
    cart.power();
    require(cart.peek_cpu(0xc000).value == 2 && cart.read_chr(0) == 0, "59 power clears the address latch");
}

void reset_multicart_235() {
    constexpr unsigned sockets[] = {0x8000, 0x8100, 0x8200, 0x8300};
    for (const unsigned size : {0x100000u, 0x200000u, 0x400000u, 0x220000u}) {
        auto image = make_rom({.mapper = 235, .submapper = size == 0x220000 ? 2u : 0u,
                               .prg_size = size, .chr_size = 0, .chr_ram = 7});
        for (unsigned bank = 0; bank < size / 0x4000; ++bank)
            image.prg()[bank * 0x4000] = static_cast<std::uint8_t>(bank);
        Mmc1Board cart(image.bytes);
        for (unsigned chip = 0; chip < 4; ++chip) {
            cart.write(static_cast<std::uint16_t>(sockets[chip] + 1), 0);
            const bool populated = !chip || size == 0x400000 || (chip == 2 && size >= 0x200000);
            const unsigned first = size == 0x400000 ? chip * 64 : chip ? 64 : 0;
            require(populated ? cart.peek_cpu(0x8000).value == first + 2 &&
                                cart.peek_cpu(0xc000).value == first + 3
                              : cart.read_cpu(0x8000, 0x69).resolve(0x69) == 0x69 &&
                                cart.peek_cpu(0xc000).mask == 0,
                    "235 populated sockets map PRG and empty sockets float both halves");
        }
        cart.write(0xbc03, 0);
        require(cart.peek_cpu(0x8000).value == 7 && cart.peek_cpu(0xc000).value == 7 &&
                cart.nametable(0x2800) == 0, "235 duplicates the upper 16 KiB page and selects one screen");
        cart.write_chr(0x1234, 0x5a);
        cart.write(0xa000, 0);
        require(cart.nametable(0x2400) == 0 && cart.nametable(0x2800) == 0x400,
                "235 A13 selects horizontal mirroring");
        cart.write_chr(0x1234, 0x69);
        require(cart.read_chr(0x1234) == 0x5a, "235 horizontal mirroring protects CHR-RAM");
        cart.write(0xa400, 0);
        cart.write_chr(0x1234, 0x6b);
        require(cart.nametable(0x2800) == 0 && cart.read_chr(0x1234) == 0x6b,
                "235 one-screen mode overrides horizontal mirroring and protection");
        cart.reset();
        if (size == 0x220000) {
            require(cart.peek_cpu(0x8000).value == 128 && cart.peek_cpu(0xc000).value == 135 &&
                    cart.nametable(0x2400) == 0x400, "235 appended UNROM half boots on warm reset");
            cart.write(0xffff, 5);
            require(cart.peek_cpu(0x8000).value == 133 && cart.read_chr(0x1234) == 0x6b,
                    "235 UNROM uses the data latch and preserves CHR-RAM across reset");
            cart.write_chr(0x1234, 0x7c);
            require(cart.read_chr(0x1234) == 0x7c, "235 appended UNROM uses writable CHR-RAM");
            const auto state = save_controls(cart);
            cart.reset();
            require(cart.peek_cpu(0xc000).value == 1, "235 second reset returns to Golden Game");
            load_controls(cart, state);
            require(cart.peek_cpu(0x8000).value == 133 && cart.peek_cpu(0xc000).value == 135,
                    "235 restores the UNROM mode and its inner bank");
            cart.reset();
            require(cart.peek_cpu(0xc000).value == 1, "235 continues the reset sequence from restored state");
            cart.reset();
        } else {
            require(cart.peek_cpu(0xc000).value == 1 && cart.nametable(0x2400) == 0x400,
                    "235 Golden Game clears the address latch on reset");
        }
        cart.power();
        require(cart.peek_cpu(0x8000).value == 0 && cart.peek_cpu(0xc000).value == 1,
                "235 always powers on in the Golden Game menu");
    }

    Mmc1Board fixed({.mapper = 235, .submapper = 1, .prg_size = 0x100000, .chr_size = 0, .chr_ram = 7});
    fixed.write(0xb819, 0);
    require(fixed.peek_cpu(0x8000).value == 102 && fixed.peek_cpu(0xc000).value == 96,
            "235.1 fixes the upper window at the start of the selected UNROM block");
    fixed.write_chr(0x1234, 0x44);
    require(fixed.nametable(0x2400) == 0 && fixed.read_chr(0x1234) == 0x44,
            "235.1 fixed-upper blocks retain writable CHR-RAM in horizontal mode");
    const auto state = save_controls(fixed);
    fixed.reset();
    load_controls(fixed, state);
    require(fixed.peek_cpu(0xc000).value == 96, "235.1 restores the address latch");
}

void reset_multicart_343() {
    for (unsigned submapper = 0; submapper < 2; ++submapper) {
        auto image = make_rom({.mapper = 343, .submapper = submapper, .prg_size = 0x100000,
                               .chr_size = 0, .chr_ram = 7});
        for (unsigned bank = 0; bank < 64; ++bank)
            image.prg()[bank * 0x4000 + 1] = 0x05;
        Mmc1Board cart(image.bytes);
        const auto check_menu = [&] {
            require(cart.peek_cpu(0x8000).value == 0 && cart.peek_cpu(0xc000).value == (submapper ? 14 : 2) &&
                    cart.nametable(0x2400) == 0x400, "343 returns to the menu with both latches cleared");
        };
        check_menu();
        for (unsigned game = 0; game < 8; ++game) {
            cart.write(0x5fff, static_cast<std::uint8_t>(0x08 | game));
            cart.write(0x8001, 7);
            const unsigned base = game * 16;
            const bool nrom = !game && !submapper;
            require(cart.peek_cpu(0x8000).value == base + (nrom ? 4 : 10) &&
                    cart.peek_cpu(0xc000).value == base + (nrom ? 6 : 14) &&
                    cart.nametable(0x2400) == 0, "343 outer selector and conflict-masked inner bank");
            const auto state = save_controls(cart);
            cart.reset();
            check_menu();
            load_controls(cart, state);
            require(cart.peek_cpu(0x8000).value == base + (nrom ? 4 : 10) &&
                    cart.nametable(0x2400) == 0, "343 restores its game and mirroring");
        }
        cart.power();
        check_menu();
    }

    for (const auto size : {0x60000u, 0xe0000u}) {
        for (unsigned submapper = 0; submapper < 2; ++submapper) {
            Mmc1Board cart({.mapper = 343, .submapper = submapper, .prg_size = size, .chr_size = 0, .chr_ram = 7});
            for (unsigned game = 0; game < size / 0x20000; ++game) {
                cart.write(0x5000, static_cast<std::uint8_t>(game));
                const auto lower = cart.peek_cpu(0x8000).value;
                const auto upper = cart.peek_cpu(0xc000).value;
                require(cart.nametable(0x2400) == 0x400, "343 outer bit 3 clear selects vertical mirroring");
                cart.write(0x5000, static_cast<std::uint8_t>(game | 8));
                require(cart.peek_cpu(0x8000).value == lower && cart.peek_cpu(0xc000).value == upper &&
                        cart.nametable(0x2400) == 0, "343 outer bit 3 changes mirroring without changing PRG");
            }
        }
    }
}

void reset_multicart_381() {
    using nespole::nes::MapperBusTestAccess;
    auto image = make_rom({.mapper = 381, .prg_size = 0x80000, .chr_size = 0, .flags = 1, .chr_ram = 7});
    image.prg()[0x12] = 0x12;
    image.prg()[0x3fffc] = 0x23;
    image.prg()[0x3fffd] = 0xc1;
    image.prg()[0x7fffc] = 0x56;
    image.prg()[0x7fffd] = 0xc4;
    Runner run(image.bytes);
    const auto check = [&](bool game, unsigned inner) {
        require(run.cpu(0x8000) == inner * 2 + (game ? 32 : 0) &&
                run.cpu(0xc000) == (game ? 62 : 30) &&
                run.nes.debug_state().pc == (game ? 0xc456 : 0xc123),
                "381 boots the selected 256 KiB game with its own fixed bank");
    };
    check(false, 0);
    MapperBusTestAccess::write(run.nes, 0x8012, 0xff);
    check(false, 5);
    run.nes.reset();
    check(true, 5);
    const auto state = run.save();
    run.nes.reset();
    check(false, 5);
    run.restore(state);
    check(true, 5);
    run.nes.reset();
    check(false, 5);
    run.nes.reset();
    run.nes.power();
    check(false, 0);
}

void reset_multicart_439() {
    Mmc1Board cart({.mapper = 439, .prg_size = 0x100000, .chr_size = 0, .chr_ram = 7});
    const auto check_menu = [&] {
        require(cart.peek_cpu(0x8000).value == 0 && cart.peek_cpu(0xc000).value == 126 &&
                cart.nametable(0x2400) == 0x400, "439 resets all latches to zero");
    };
    check_menu();
    cart.write(0xffff, 0xae);
    cart.write(0x7ffe, 0x20);
    constexpr unsigned lower[] = {46, 38, 62, 54, 14, 6, 30, 22};
    constexpr unsigned upper[] = {63, 55, 63, 55, 31, 23, 31, 23};
    for (unsigned mask = 0; mask < 8; ++mask) {
        cart.write(0x6fff, static_cast<std::uint8_t>(mask << 4));
        require(cart.peek_cpu(0x8000).value == lower[mask] * 2 &&
                cart.peek_cpu(0xc000).value == upper[mask] * 2,
                "439 replaces each selected PRG bit in both windows");
    }
    cart.write(0x6001, 0xf0);
    cart.write(0x8000, 1);
    require(cart.peek_cpu(0x8000).value == 34 && cart.nametable(0x2400) == 0 &&
            !cart.peek_cpu(0x6000).mask, "439 protects mirroring without freezing the PRG latch");
    const auto state = save_controls(cart);
    cart.reset();
    check_menu();
    load_controls(cart, state);
    require(cart.peek_cpu(0x8000).value == 34 && cart.peek_cpu(0xc000).value == 46 &&
            cart.nametable(0x2400) == 0, "439 restores the outer register, mask and latch");
    cart.power();
    check_menu();
}

void reset_multicart_470() {
    Mmc1Board cart({.mapper = 470, .prg_size = 0x100000, .chr_size = 0, .chr_ram = 7});
    cart.write(0x4fff, 1);
    cart.write(0x6000, 2);
    require(cart.peek_cpu(0x8000).value == 0 && cart.nametable(0x2000) == 0,
            "470 powers on with both latches zero and ignores writes outside the outer window");
    for (unsigned outer = 0; outer < 4; ++outer) {
        cart.write(0x5fff, static_cast<std::uint8_t>(0xfc | outer));
        cart.write(0xffff, 0xbb);
        require(cart.peek_cpu(0x8000).value == outer * 32 + 12 &&
                cart.nametable(0x2000) == 0x400 && cart.nametable(0x2c00) == 0x400,
                "470 selects each outer chip and uses AxROM inner bank and mirroring");
        const auto state = save_controls(cart);
        cart.reset();
        require(cart.peek_cpu(0x8000).value == 12 && cart.nametable(0x2000) == 0x400,
                "470 warm reset clears only the outer latch");
        load_controls(cart, state);
        require(cart.peek_cpu(0x8000).value == outer * 32 + 12 && cart.nametable(0x2000) == 0x400,
                "470 restores both bank latches");
    }
    cart.power();
    require(cart.peek_cpu(0x8000).value == 0 && cart.nametable(0x2000) == 0,
            "470 power clears both the outer latch and AxROM latch");
}

void discrete_latch_216() {
    Mmc1Board cart({.mapper = 216, .prg_size = 0x10000, .chr_size = 0x10000, .flags = 1});
    require(cart.peek_cpu(0x8000).value == 0 && cart.peek_cpu(0xc000).value == 2 && cart.read_chr(0) == 0 &&
            cart.nametable(0x2400) == 0x400, "216 powers on at PRG 0, CHR 0, header mirroring");
    cart.write(0x800b, 0xff);
    require(cart.peek_cpu(0x8000).value == 4 && cart.peek_cpu(0xc000).value == 6 && cart.read_chr(0) == 40,
            "216 A0 selects 32 KiB PRG and A1-A3 select 8 KiB CHR");
    const auto reg = cart.read_cpu(0x5000);
    require(reg.value == 0 && reg.mask == 0xff && cart.read_cpu(0x5001).mask == 0 && cart.read_cpu(0x6000).mask == 0,
            "216 drives zero at $5000 and floats surrounding addresses");
    require_state_round_trip(cart, 0x800d, 0x8000, "216 state restores the latch");
    cart.write(0x8007, 0);
    cart.reset();
    require(cart.peek_cpu(0x8000).value == 4 && cart.read_chr(0) == 24, "216 keeps its latch across reset");
}

void discrete_latch_229() {
    Mmc1Board cart({.mapper = 229, .prg_size = 0x80000, .chr_size = 0x40000});
    require(cart.peek_cpu(0x8000).value == 0 && cart.peek_cpu(0xc000).value == 2 && cart.read_chr(0) == 0 &&
            cart.nametable(0x2400) == 0x400, "229 powers on in 32 KiB menu mode with vertical mirroring");
    cart.write(0x8001, 0);
    require(cart.peek_cpu(0x8000).value == 0 && cart.peek_cpu(0xc000).value == 2 && cart.read_chr(0) == 8,
            "229 keeps 32 KiB PRG banks 0/1 when A1-A4 are zero while banking CHR");
    cart.write(0x8025, 0);
    require(cart.peek_cpu(0x8000).value == 10 && cart.peek_cpu(0xc000).value == 10 && cart.read_chr(0) == 40 &&
            cart.nametable(0x2400) == 0 && cart.nametable(0x2800) == 0x400,
            "229 mirrors 16 KiB PRG bank, selects CHR from A0-A4, and sets horizontal mirroring via A5");
    cart.write(0x801f, 0);
    require(cart.peek_cpu(0x8000).value == 62 && cart.peek_cpu(0xc000).value == 62 && cart.read_chr(0) == 248 &&
            cart.nametable(0x2400) == 0x400, "229 addresses all 32 PRG/CHR banks and vertical mirroring");
    require_state_round_trip(cart, 0x802d, 0x8000, "229 state restores the latch");
}

void discrete_latch_231() {
    Mmc1Board cart({.mapper = 231, .prg_size = 0x80000, .chr_size = 0});
    require(cart.peek_cpu(0x8000).value == 0 && cart.peek_cpu(0xc000).value == 0 && cart.nametable(0x2400) == 0x400,
            "231 powers on at mirrored PRG bank 0 with vertical mirroring");
    cart.write(0x8006, 0);
    require(cart.peek_cpu(0x8000).value == 12 && cart.peek_cpu(0xc000).value == 12 && cart.nametable(0x2400) == 0x400,
            "231 A5=0 mirrors the even 16 KiB PRG bank from A1-A4");
    cart.write(0x80a6, 0);
    require(cart.peek_cpu(0x8000).value == 12 && cart.peek_cpu(0xc000).value == 14 &&
            cart.nametable(0x2400) == 0 && cart.nametable(0x2800) == 0x400,
            "231 A5=1 maps consecutive 16 KiB banks and A7 selects horizontal mirroring");
    require_state_round_trip(cart, 0x80b4, 0x8000, "231 state restores the latch");
    cart.write(0x80a6, 0);
    cart.reset();
    require(cart.peek_cpu(0x8000).value == 0 && cart.peek_cpu(0xc000).value == 0 && cart.nametable(0x2400) == 0x400,
            "231 reset returns to bank 0");
}

void vrc2_bootleg_272() {
    Mmc1Board cart({.mapper = 272, .prg_size = 0x20000, .chr_size = 0x20000});
    const auto pa13_edge = [&] {
        using namespace nespole::nes;
        cart.ppu_bus({0x2000, PpuBusPhase::Address, PpuFetch::None, 0, 0, 0});
        cart.ppu_bus({0x0000, PpuBusPhase::Address, PpuFetch::None, 0, 0, 0});
    };
    cart.write(0x8000, 3);
    cart.write(0xa000, 5);
    require(cart.peek_cpu(0x8000).value == 3 && cart.peek_cpu(0xa000).value == 5 &&
            cart.peek_cpu(0xc000).value == 14 && cart.peek_cpu(0xe000).value == 15,
            "272 maps VRC2 8 KiB PRG slots and fixed last two banks");
    cart.write(0xb000, 0x0a);
    cart.write(0xb001, 0x05);
    cart.write(0xb002, 0x03);
    cart.write(0xb003, 0x06);
    require(cart.read_chr(0x000) == 0x5a && cart.read_chr(0x400) == 0x63,
            "272 VRC2 CHR banks use A0/A1 nibble addressing");
    cart.write(0x9000, 1);
    require(cart.nametable(0x2400) == 0 && cart.nametable(0x2800) == 0x400, "272 VRC2 horizontal mirroring");
    cart.write(0x8004, 2);
    require(cart.peek_cpu(0x8000).value == 2 && cart.nametable(0x2400) == 0 && cart.nametable(0x2800) == 0,
            "272 $8004 updates both VRC2 PRG0 and PAL lower one-screen mirroring");
    cart.write(0x8004, 3);
    require(cart.nametable(0x2000) == 0x400 && cart.nametable(0x2800) == 0x400, "272 PAL upper one-screen mirroring");
    cart.write(0x8004, 0);
    require(cart.nametable(0x2400) == 0 && cart.nametable(0x2800) == 0x400,
            "272 PAL mirroring 0/1 restores VRC2 mirroring");
    cart.write(0x800c, 0);
    require(cart.irq(), "272 $800C forces IRQ");
    cart.write(0xc004, 0x07);
    require(!cart.irq() && cart.read_chr(0x800) == 0x07,
            "272 $C004 acknowledges IRQ and updates VRC2 CHR bank 2 low nibble");
    cart.write(0xc008, 0);
    for (unsigned i = 0; i < 83; ++i) pa13_edge();
    require(!cart.irq(), "272 PA13 IRQ waits for 84 falling edges");
    const auto state = save_controls(cart);
    pa13_edge();
    require(cart.irq(), "272 PA13 IRQ asserts on the 84th falling edge");
    cart.write(0xc00c, 0);
    require(!cart.irq(), "272 $C00C disables, clears, and acknowledges IRQ");
    for (unsigned i = 0; i < 90; ++i) pa13_edge();
    require(!cart.irq(), "272 PA13 counter stays cleared while disabled");
    load_controls(cart, state);
    require(!cart.irq(), "272 state restores pending PA13 counter");
    pa13_edge();
    require(cart.irq(), "272 restored counter fires on the 84th edge");
    cart.reset();
    require(!cart.irq() && cart.peek_cpu(0x8000).value == 0, "272 reset clears IRQ and VRC2 banks");
}

void vrc2_bootleg_273() {
    Mmc1Board cart({.mapper = 273, .prg_size = 0x20000, .chr_size = 0x20000});
    cart.write(0x8000, 4);
    cart.write(0xa000, 7);
    require(cart.peek_cpu(0x8000).value == 4 && cart.peek_cpu(0xa000).value == 7 &&
            cart.peek_cpu(0xc000).value == 14 && cart.peek_cpu(0xe000).value == 15,
            "273 maps VRC2 8 KiB PRG slots and fixed last two banks");
    cart.write(0xb000, 0x09);
    cart.write(0xb004, 0x03);
    cart.write(0xb008, 0x0c);
    cart.write(0xb00c, 0x04);
    require(cart.read_chr(0x000) == 0x39 && cart.read_chr(0x400) == 0x4c,
            "273 VRC2 CHR banks use A2/A3 nibble addressing");
    cart.write(0x9000, 1);
    require(cart.nametable(0x2400) == 0 && cart.nametable(0x2800) == 0x400, "273 VRC2 horizontal mirroring");
    cart.write(0xf008, 0);
    cart.write(0xf000, 0xfe);
    cart.write(0xf008, 1);
    for (unsigned i = 0; i < 255; ++i) cart.clock_m2(i);
    require(!cart.irq(), "273 IRQ ticks at prescaler 128 then 256 before counter wraps");
    const auto state = save_controls(cart);
    cart.clock_m2(0);
    require(cart.irq(), "273 IRQ asserts when counter wraps to zero");
    for (unsigned i = 0; i < 256; ++i) cart.clock_m2(i);
    require(!cart.irq(), "273 IRQ deasserts on the following prescaler overflow");
    load_controls(cart, state);
    cart.clock_m2(0);
    require(cart.irq(), "273 state restores prescaler, mask, and counter");
    cart.write(0xf000, 0x10);
    require(!cart.irq(), "273 $F000 acknowledges pending IRQ");
    cart.reset();
    require(!cart.irq() && cart.peek_cpu(0x8000).value == 0, "273 reset clears IRQ and VRC2 banks");
}

void jy_yy841157c_450() {
    Mmc1Board cart({.mapper = 450, .prg_size = 0x80000, .chr_size = 0x80000});
    cart.write(0x8000, 0x13);
    cart.write(0xa000, 5);
    cart.write(0xb000, 0x0a);
    cart.write(0xb001, 0x0f);
    require(cart.peek_cpu(0x8000).value == 3 && cart.peek_cpu(0xa000).value == 5 &&
            cart.peek_cpu(0xc000).value == 14 && cart.peek_cpu(0xe000).value == 15 && cart.read_chr(0) == 0x7a,
            "450 starts in the first 128 KiB PRG and CHR window");
    cart.write(0x9000, 1);
    require(cart.nametable(0x2400) == 0 && cart.nametable(0x2800) == 0x400, "450 VRC2 controls mirroring");
    cart.write(0x7000, 3);
    require(cart.peek_cpu(0xe000).value == 15, "450 outer register decodes only $6000-$6FFF");
    cart.write(0x6fff, 0xfd);
    require(cart.peek_cpu(0x8000).value == 0x13 && cart.peek_cpu(0xc000).value == 0x1e &&
            cart.peek_cpu(0xe000).value == 0x1f && cart.read_chr(0) == 0xfa,
            "450 outer bits 0-1 select PRG and CHR A17-A18");
    const auto state = save_controls(cart);
    cart.write(0x6000, 2);
    require(cart.peek_cpu(0xe000).value == 0x2f && cart.read_chr(0) == 0x7a, "450 outer register is not locked");
    load_controls(cart, state);
    require(cart.peek_cpu(0xe000).value == 0x1f && cart.read_chr(0) == 0xfa, "450 state restores the outer bank");
    cart.reset();
    require(cart.peek_cpu(0x8000).value == 0 && cart.peek_cpu(0xe000).value == 15, "450 reset returns to the menu");
    cart.write(0x6000, 3);
    cart.power();
    require(cart.peek_cpu(0xe000).value == 15 && cart.read_chr(0) == 0, "450 power cycle returns to the menu");
}

void jy820845c_550() {
    Mmc1Board cart({.mapper = 550, .prg_size = 0x80000, .chr_size = 0x20000, .prg_ram = 7});
    require(cart.peek_cpu(0x8000).value == 0 && cart.peek_cpu(0xe000).value == 3 && cart.read_chr(0x1c00) == 7,
            "550 powers on in MHROM mode with the first 32 KiB PRG and 8 KiB CHR banks");
    cart.write(0x8000, 0x13);
    require(cart.peek_cpu(0x8000).value == 4 && cart.read_chr(0) == 24, "550 MHROM latch selects PRG A15 and CHR A13-A14");
    cart.write(0x7005, 0x5a);
    require(cart.peek_cpu(0x8000).value == 44 && cart.read_chr(0) == 88 && cart.peek_cpu(0x7005).value == 0x5a,
            "550 outer register selects MHROM PRG A16-A18 and CHR A15-A16 and overlaps WRAM");
    cart.write(0x8000, 0x80);
    for (unsigned bit = 0; bit < 5; ++bit) cart.write(0xe000, (3 >> bit) & 1);
    require(cart.peek_cpu(0x8000).value == 40, "550 MHROM latch follows the last of the five menu writes");
    cart.write(0x7006, 0);
    require(cart.peek_cpu(0x8000).value == 0x36 && cart.peek_cpu(0xc000).value == 0x3e,
            "550 MMC1 mode uses the PRG bank the MMC1 latched during MHROM writes");
    cart.serial(0x8000, 0x13);
    cart.serial(0xa000, 5);
    cart.serial(0xc000, 0x0e);
    cart.serial(0xe000, 0x0a);
    require(cart.peek_cpu(0x8000).value == 0x34 && cart.peek_cpu(0xc000).value == 0x36 &&
            cart.read_chr(0) == 0x74 && cart.read_chr(0x1000) == 0x78 &&
            cart.nametable(0x2400) == 0 && cart.nametable(0x2800) == 0x400,
            "550 MMC1 mode masks PRG to 128 KiB and CHR to 32 KiB inside the outer window");
    cart.write(0x7007, 0);
    require(cart.peek_cpu(0x8000).value == 0x34 && cart.read_chr(0) == 0x74, "550 outer bit 0 is MHROM-only");
    cart.write(0x700f, 0);
    const auto state = save_controls(cart);
    cart.write(0x7000, 0);
    require(cart.peek_cpu(0x8000).value == 0x34, "550 lock bit freezes the outer register");
    cart.reset();
    require(cart.peek_cpu(0x8000).value == 0 && cart.peek_cpu(0xe000).value == 3, "550 reset releases the lock and returns to the menu");
    load_controls(cart, state);
    cart.write(0x7000, 0);
    require(cart.peek_cpu(0x8000).value == 0x34 && cart.read_chr(0x1000) == 0x78, "550 state restores the locked outer bank");
    cart.power();
    require(cart.peek_cpu(0x8000).value == 0 && cart.peek_cpu(0xe000).value == 3, "550 power cycle releases the lock");
}

void discrete_latch_277() {
    Mmc1Board cart({.mapper = 277, .prg_size = 0x40000, .chr_size = 0, .flags = 1});
    require(cart.peek_cpu(0x8000).value == 16 && cart.peek_cpu(0xc000).value == 18 && cart.nametable(0x2400) == 0x400,
            "277 powers on at NROM-256 bank 8/9 with vertical mirroring");
    cart.write(0x8000, 0x1b);
    require(cart.peek_cpu(0x8000).value == 22 && cart.peek_cpu(0xc000).value == 22 &&
            cart.nametable(0x2400) == 0 && cart.nametable(0x2800) == 0x400,
            "277 D3=1,D0=1 selects NROM-128 and D4 selects horizontal mirroring");
    cart.write(0x8000, 0x12);
    require(cart.peek_cpu(0x8000).value == 4 && cart.peek_cpu(0xc000).value == 14 && cart.nametable(0x2400) == 0x400,
            "277 D3=0 selects UNROM with fixed bank 7 and header solder-pad mirroring");
    cart.write(0x8000, 0x2a);
    require(cart.peek_cpu(0x8000).value == 20 && cart.peek_cpu(0xc000).value == 22 && cart.nametable(0x2400) == 0x400,
            "277 D5=1 latches NROM-256 bank 10/11 and locks further writes");
    const auto state = save_controls(cart);
    cart.write(0x8000, 0x01);
    require(cart.peek_cpu(0x8000).value == 20 && cart.peek_cpu(0xc000).value == 22, "277 lock ignores writes");
    cart.reset();
    require(cart.peek_cpu(0x8000).value == 16 && cart.peek_cpu(0xc000).value == 18,
            "277 reset unlocks and restores power-on bank 8/9");
    load_controls(cart, state);
    cart.write(0x8000, 0x01);
    require(cart.peek_cpu(0x8000).value == 20 && cart.peek_cpu(0xc000).value == 22,
            "277 state restores latch and lock");
}

void bmc_411120() {
    Mmc1Board cart({.mapper = 287, .prg_size = 0x100000, .chr_size = 0x100000, .flags = 1, .prg_ram = 7});
    cart.write(0x6ffe, 5);
    require(cart.peek_cpu(0xe000).value == 15 && cart.peek_cpu(0x6000).mask == 0,
            "287 powers on with the outer latch disabled and no mapped WRAM");
    cart.write(0xbffd, 0x80);
    cart.write(0x7ffe, 5);
    cart.write(0x8000, 6);
    cart.write(0x8001, 0x3b);
    cart.write(0x8000, 2);
    cart.write(0x8001, 0xac);
    cart.write(0xa000, 1);
    require(cart.peek_cpu(0x8000).value == 91 && cart.peek_cpu(0xe000).value == 95 &&
            cart.read_chr(0x1000) == 172 && cart.nametable(0x2400) == 0,
            "287 latches data in the entire WRAM window and preserves inner MMC3 banking and mirroring");
    cart.write(0xa001, 0xc0);
    cart.write(0x6000, 0x19);
    require(cart.peek_cpu(0x8000).value == 91, "287 respects the MMC3 WRAM write protect bit");
    cart.write(0xa001, 0x80);
    cart.write(0x6000, 0x25);
    require(cart.dip_count() == 1 && !cart.set_dip(2) && cart.peek_cpu(0x8000).value == 91 &&
            cart.set_dip(1) && cart.peek_cpu(0x8000).value == 88 && cart.peek_cpu(0xc000).value == 90,
            "287 DIP makes D2 an alternate 32 KiB-mode select without removing it from the outer bank");
    require(cart.set_dip(0), "287 accepts the open jumper setting");
    cart.write(0x6000, 0x19);
    require(cart.peek_cpu(0x8000).value == 20 && cart.peek_cpu(0xe000).value == 23,
            "287 D3 selects a linear 32 KiB bank regardless of the jumper");
    const auto state = save_controls(cart);
    cart.reset();
    require(cart.peek_cpu(0x8000).value == 20, "287 retains the bank across CPU reset");
    cart.power();
    require(cart.peek_cpu(0xe000).value == 15, "287 power clears the outer register");
    load_controls(cart, state);
    require(cart.peek_cpu(0xe000).value == 23, "287 restores the outer and MMC3 registers");
}

void bmc_ws() {
    Mmc1Board cart({.mapper = 332, .prg_size = 0x40000, .chr_size = 0x20000});
    require(cart.peek_cpu(0x8000).value == 0 && cart.peek_cpu(0xc000).value == 2 &&
            cart.read_chr(0) == 0 && cart.nametable(0x2400) == 0x400, "332 powers on in NROM-256");
    cart.write(0x5fff, 0xff);
    cart.write(0x7ffe, 0x56);
    cart.write(0x7fff, 0x44);
    cart.write(0xffff, 2);
    require(cart.peek_cpu(0x8000).value == 28 && cart.peek_cpu(0xc000).value == 30 &&
            cart.read_chr(0) == 112 && cart.nametable(0x2400) == 0,
            "332 decodes mirrored registers and shares the high PRG/CHR bit");
    require(cart.dip_count() == 2 && !cart.set_dip(4) && cart.set_dip(2) &&
            cart.peek_cpu(0x8000).mask == 0xff && cart.set_dip(1) &&
            cart.read_cpu(0x8000, 0x95).resolve(0x95) == 0x95 && cart.peek_cpu(0xffff).mask == 0,
            "332 D6 tests the corresponding solder pad and floats the entire PRG window");
    cart.write(0x6001, 0xa4);
    require(cart.read_chr(0) == 96 && cart.peek_cpu(0x8000).mask == 0xff &&
            cart.set_dip(2) && cart.peek_cpu(0x8000).mask == 0,
            "332 CNROM-128 banks only CHR A13 and D7 tests the second solder pad");
    cart.write(0x6001, 0x36);
    cart.write(0x6000, 0x6d);
    cart.write(0x7ffe, 0);
    cart.write(0x7fff, 0);
    cart.write(0x8000, 3);
    require(cart.peek_cpu(0x8000).value == 26 && cart.peek_cpu(0xc000).value == 26 &&
            cart.nametable(0x2400) == 0x400 && cart.read_chr(0) == 112,
            "332 D5 locks both outer registers, with NROM-128 PRG and fixed CHR");
    const auto state = save_controls(cart);
    cart.reset();
    cart.write(0x6000, 0x02);
    cart.write(0x8000, 3);
    require(cart.peek_cpu(0x8000).value == 4 && cart.read_chr(0) == 24 && cart.dip_value() == 2,
            "332 reset unlocks both outer registers and restores the CNROM mode without moving pads");
    cart.power();
    require(cart.peek_cpu(0xc000).value == 2 && cart.read_chr(0) == 0, "332 power clears all latches");
    load_controls(cart, state);
    cart.write(0x6000, 0);
    require(cart.peek_cpu(0x8000).value == 26 && cart.read_chr(0) == 112, "332 restores locked PRG and CHR");

    auto image = make_rom({.mapper = 332, .prg_size = 0x40000, .chr_size = 0x20000});
    Program program;
    program.store(0x8000, 3);
    program.store(0x0001, 0x5a);
    program.insert(program.end(), {0x4c, 0x0a, 0xe1});
    boot(image, program, true);
    Runner run(image.bytes);
    run.cycles(40);
    require(run.cpu(0x0001) == 0x5a && run.ppu(0) == 24, "332 synthetic ROM boots and executes a CNROM write");
}

void bmc_9999999() {
    Mmc1Board cart({.mapper = 414, .prg_size = 0x10000, .chr_size = 0x8000});
    require(cart.peek_cpu(0x8000).value == 0 && cart.peek_cpu(0xc000).value == 0 &&
            cart.read_chr(0) == 0 && cart.nametable(0x2400) == 0x400, "414 powers on in vertical NROM-128");
    cart.write(0xa005, 3);
    require(cart.peek_cpu(0x8000).value == 4 && cart.peek_cpu(0xc000).value == 6 &&
            cart.read_chr(0) == 8 && cart.nametable(0x2400) == 0,
            "414 uses A13 for NROM-256, A0 for mirroring, and the old PRG data for the CHR bus conflict");
    cart.write(0x8036, 3);
    require(cart.dip_count() == 4 && !cart.set_dip(16) && cart.set_dip(4) && cart.peek_cpu(0xc000).value == 6 &&
            cart.set_dip(2) && cart.peek_cpu(0x8000).value == 6 && cart.peek_cpu(0xc000).mask == 0 &&
            cart.read_cpu(0xffff, 0xa5).resolve(0xa5) == 0xa5,
            "414 floats only upper PRG when any selected solder pad is connected");
    const auto state = save_controls(cart);
    cart.reset();
    require(cart.dip_value() == 2 && cart.peek_cpu(0xc000).mask == 0,
            "414 CPU reset does not move the pads or clear the latch");
    cart.write(0xc126, 3);
    require(cart.peek_cpu(0xc000).value == 6 && cart.read_chr(0) == 24,
            "414 A8 bypasses pad testing and the old disabled ROM does not fight the write");
    cart.power();
    require(cart.peek_cpu(0xc000).value == 0 && cart.read_chr(0) == 0 && cart.dip_value() == 2,
            "414 power clears both latches but preserves the physical pads");
    load_controls(cart, state);
    require(cart.peek_cpu(0x8000).value == 6 && cart.peek_cpu(0xc000).mask == 0 && cart.read_chr(0) == 0,
            "414 restores the PRG address and CHR data latches");
}
void bitcorp_357() {
    auto image = make_rom({.mapper = 357, .prg_size = 0x80000, .chr_size = 0});
    image.prg()[0x10000] = 0xa1;
    image.prg()[0x10fff] = 0xb2;
    image.prg()[0x11000] = 0xc3;

    nespole::nes::Cartridge cart;
    std::string error;
    require(cart.load(image.bytes, error), error);
    require(cart.dip_count() == 2 && !cart.set_dip(4) && !cart.fds_disk() && !cart.irq() &&
            cart.nametable(0x2400) == 0x400,
            "357 powers on with 2 DIP switches, vertical mirroring, and no FDS drive or IRQ");
    require(cart.peek_cpu(0x5000).value == 0xa1 && cart.peek_cpu(0x5fff).value == 0xb2 &&
            cart.peek_cpu(0x6000).value == 2 && cart.peek_cpu(0x8000).value == 1 &&
            cart.peek_cpu(0xa000).value == 0 && cart.peek_cpu(0xc000).value == 4 &&
            cart.peek_cpu(0xe000).value == 10,
            "357 SMB2J mode maps $5000-$FFFF on power-on");

    constexpr std::array<std::uint8_t, 8> expected_c000{4, 3, 5, 3, 6, 3, 7, 3};
    for (std::uint8_t i = 0; i < 8; ++i) {
        cart.write_cpu(0x4222, static_cast<std::uint8_t>(0xf8u | i), i);
        require(cart.peek_cpu(0xc000).value == expected_c000[i],
                "357 $4022 (mask $71FF) selects the mapped 8 KiB bank at $C000");
    }

    cart.write_cpu(0x4320, 0xff, 10);
    require(cart.peek_cpu(0x6000).value == 0 && cart.peek_cpu(0x8000).value == 1 &&
            cart.peek_cpu(0xa000).value == 0 && cart.peek_cpu(0xe000).value == 0xa1 &&
            cart.peek_cpu(0xf000).value == 0xc3,
            "357 $4120 bit 0=1 maps banks 0 and 8 at $6000 and $E000");
    cart.write_cpu(0x4120, 0xfe, 11);
    require(cart.peek_cpu(0x6000).value == 2 && cart.peek_cpu(0xe000).value == 10,
            "357 $4120 bit 0=0 restores banks 2 and 10 at $6000 and $E000");

    cart.write_cpu(0xc122, 1, 12);
    for (unsigned i = 0; i < 4096; ++i) cart.clock_m2(13 + i);
    require(!cart.irq(), "357 $4122 (mask $F1FF) ignores $C122 with A15 set");

    cart.write_cpu(0x4122, 1, 5000);
    for (unsigned i = 0; i < 4095; ++i) cart.clock_m2(5001 + i);
    require(!cart.irq(), "357 12-bit M2 IRQ does not fire before 4096 cycles");
    cart.clock_m2(9096);
    require(cart.irq(), "357 12-bit M2 IRQ asserts on cycle 4096");
    cart.write_cpu(0x4322, 0, 9097);
    require(!cart.irq(), "357 $4122 alias bit 0=0 acknowledges and resets IRQ");

    cart.write_chr(0x0000, 0x5a);
    cart.write_chr(0x1fff, 0xa5);
    require(cart.read_chr(0x0000) == 0x5a && cart.read_chr(0x1fff) == 0xa5,
            "357 provides unbanked 8 KiB CHR-RAM");

    cart.write_cpu(0xc022, 2, 9098);
    require(cart.peek_cpu(0xc000).value == 5, "357 $C022 updates SMB2J bank via $71FF mask");

    for (unsigned dip = 1; dip < 4; ++dip) {
        cart.write_cpu(0xc022, 2, 9097 + dip);
        require(cart.set_dip(dip), "357 accepts DIP values 1..3");
        require(cart.peek_cpu(0x5000).mask == 0 && cart.peek_cpu(0x6000).mask == 0,
                "357 UNROM mode leaves $5000-$7FFF unmapped");
        require(cart.nametable(0x2400) == (dip == 3 ? 0u : 0x400u),
                "357 selects vertical mirroring for DIP 0..2 and horizontal for DIP 3");
        const auto base = dip << 4;
        require(cart.peek_cpu(0x8000).value == base + 4 && cart.peek_cpu(0xa000).value == base + 5 &&
                cart.peek_cpu(0xc000).value == base + 14 && cart.peek_cpu(0xe000).value == base + 15,
                "357 $C022 also latched UNROM bank 2 while fixing upper bank 7 in outer 128 KiB window");
        cart.write_cpu(0x8000, 5, 9100 + dip);
        require(cart.peek_cpu(0x8000).value == base + 10 && cart.peek_cpu(0xa000).value == base + 11 &&
                cart.peek_cpu(0xc000).value == base + 14 && cart.peek_cpu(0xe000).value == base + 15,
                "357 UNROM mode switches lower 16 KiB bank within outer 128 KiB window");
    }

    require(cart.set_dip(0), "357 returns to SMB2J mode");
    cart.write_cpu(0x4120, 1, 9200);
    cart.write_cpu(0x4122, 1, 9201);
    for (unsigned i = 0; i < 100; ++i) cart.clock_m2(9202 + i);
    Bytes state;
    {
        nespole::nes::StateArchive save{&state};
        save.cartridge(cart, nespole::nes::StateArchive::Layout::Controls);
    }
    cart.reset();
    require(cart.peek_cpu(0x6000).value == 0 && cart.peek_cpu(0xc000).value == 5,
            "357 warm reset preserves registers");
    cart.power();
    require(cart.peek_cpu(0x6000).value == 2 && cart.peek_cpu(0xc000).value == 4 && !cart.irq(),
            "357 power resets registers and IRQ");
    {
        nespole::nes::StateArchive restore{nullptr, state};
        restore.cartridge(cart, nespole::nes::StateArchive::Layout::Controls);
        require(restore.valid && restore.input.empty(), "357 control state restores cleanly");
    }
    for (unsigned i = 0; i < 3995; ++i) cart.clock_m2(9400 + i);
    require(!cart.irq(), "357 restored IRQ counter resumes from saved count");
    cart.clock_m2(13395);
    require(cart.irq() && cart.peek_cpu(0x6000).value == 0 && cart.peek_cpu(0xc000).value == 5,
            "357 restores SMB2J banks, swap bit, and IRQ counter");

    auto boot_rom = make_rom({.mapper = 357, .prg_size = 0x80000, .chr_size = 0});
    const auto write_bank = [&](unsigned bank, std::uint16_t offset, std::initializer_list<std::uint8_t> bytes) {
        std::copy(bytes.begin(), bytes.end(), boot_rom.prg().begin() + bank * 0x2000 + offset);
    };
    write_bank(10, 0x1ffa, {0x00, 0xe0, 0x00, 0xe0, 0x20, 0xe0});
    write_bank(10, 0x0000, {
        0x78,                   // SEI
        0xa9, 0x02,             // LDA #$02
        0x8d, 0x22, 0x40,       // STA $4022 (select bank 5 at $C000)
        0xad, 0x00, 0xc0,       // LDA $C000
        0x85, 0x01,             // STA $01
        0xa9, 0x01,             // LDA #$01
        0x8d, 0x22, 0x41,       // STA $4122 (enable IRQ)
        0x58,                   // CLI
        0x4c, 0x10, 0xe0,       // JMP $E010
    });
    write_bank(10, 0x0020, {
        0xa9, 0x00,             // LDA #$00
        0x8d, 0x22, 0x41,       // STA $4122 (ack/disable IRQ)
        0xa9, 0x77,             // LDA #$77
        0x85, 0x02,             // STA $02
        0x40,                   // RTI
    });
    Runner run(boot_rom.bytes);
    run.cycles(4200);
    require(run.cpu(0x0001) == 5 && run.cpu(0x0002) == 0x77 && !run.nes.mapper_irq(),
            "357 synthetic ROM boots, switches SMB2J PRG bank, and services M2 IRQ");
}

void bitcorp_360() {
    auto image = make_rom({.mapper = 360, .prg_size = 0x80000, .chr_size = 0x40000});
    nespole::nes::Cartridge cart;
    std::string error;
    require(cart.load(image.bytes, error), error);
    require(cart.dip_count() == 5 && !cart.set_dip(32) && cart.peek_cpu(0x6000).mask == 0,
            "360 exposes 5 DIP switches and no PRG-RAM");

    for (unsigned dip = 0; dip < 32; ++dip) {
        require(cart.set_dip(dip), "360 accepts DIP values 0..31");
        if (dip < 2) {
            require(cart.peek_cpu(0x8000).value == 0 && cart.peek_cpu(0xa000).value == 1 &&
                    cart.peek_cpu(0xc000).value == 2 && cart.peek_cpu(0xe000).value == 3,
                    "360 DIP 0 and 1 map 32 KiB PRG bank 0 for SMB1");
        } else {
            const auto lo = static_cast<std::uint8_t>(dip * 2);
            const auto hi = static_cast<std::uint8_t>(dip * 2 + 1);
            require(cart.peek_cpu(0x8000).value == lo && cart.peek_cpu(0xa000).value == hi &&
                    cart.peek_cpu(0xc000).value == lo && cart.peek_cpu(0xe000).value == hi,
                    "360 DIP 2..31 mirror the selected 16 KiB PRG bank");
        }
        require(cart.read_chr(0x0000) == static_cast<std::uint8_t>(dip * 8) &&
                cart.read_chr(0x1fff) == static_cast<std::uint8_t>(dip * 8 + 7),
                "360 selects 8 KiB CHR bank directly from the 5 DIP switches");
        require(cart.nametable(0x2400) == ((dip & 0x10) ? 0u : 0x400u),
                "360 DIP bit 4 selects vertical (0) or horizontal (1) mirroring");
    }

    require(cart.set_dip(21), "360 selects DIP 21");
    cart.write_cpu(0x8000, 0x00, 0);
    cart.write_cpu(0xffff, 0xff, 1);
    require(cart.peek_cpu(0x8000).value == 42 && cart.read_chr(0x0000) == 168 &&
            cart.nametable(0x2400) == 0,
            "360 ignores writes to $8000-$FFFF");

    Runner run(image.bytes);
    require(run.nes.set_dip(19), "360 sets DIP on Runner");
    const auto saved = run.save();
    require(run.nes.set_dip(0) && run.cpu(0x8000) == 0 && run.cpu(0xc000) == 2,
            "360 switches back to DIP 0 before restore");
    run.restore(saved);
    require(run.nes.dip_value() == 19 && run.cpu(0x8000) == 38 && run.cpu(0xc000) == 38 &&
            run.ppu(0x0000) == 152,
            "360 preserves DIP selection across save state round-trip");

    for (const auto& [mapper, submapper] : {std::pair{357u, 1u}, std::pair{360u, 1u}}) {
        const auto bad = make_rom({.mapper = mapper, .submapper = submapper});
        error.clear();
        require(!cart.load(bad.bytes, error) && !error.empty(),
                "BitCorp mappers reject unregistered submappers");
    }
}

void milowork_429_fcfc1() {
    auto image = make_rom({.mapper = 429, .submapper = 0, .prg_size = 0x100000, .chr_size = 0,
                           .flags = 0x03, .chr_ram = 0x90});
    Mmc1Board cart(image.bytes);
    require(cart.peek_cpu(0x8000).value == 4 && cart.peek_cpu(0xe000).value == 7 &&
            cart.peek_cpu(0x6000).mask == 0 && cart.nametable(0x2400) == 0x400,
            "429.0 boots in PRG bank 1 with no PRG RAM and fixed header mirroring");
    // Write where PRG ROM byte is 4: no bus conflicts on submapper 0.
    cart.write(0x8000, (30u << 2) | 3u);
    require(cart.peek_cpu(0x8000).value == 120 && cart.peek_cpu(0xe000).value == 123,
            "429.0 selects 32 KiB PRG banks across 1024 KiB without bus conflicts");
    for (unsigned bank = 0; bank < 4; ++bank) {
        cart.write(0x8000, (1u << 2) | bank);
        cart.write_chr(0x0010, static_cast<std::uint8_t>(0xa0 + bank));
    }
    for (unsigned bank = 0; bank < 4; ++bank) {
        cart.write(0x8000, (1u << 2) | bank);
        require(cart.read_chr(0x0010) == static_cast<std::uint8_t>(0xa0 + bank),
                "429.0 banks 32 KiB CHR NVRAM in 8 KiB pages");
    }
    cart.write(0xffff, 0xff);
    require(cart.peek_cpu(0x8000).value == 124 && cart.nametable(0x2400) == 0x400,
            "429.0 ignores bit 7 and keeps fixed mirroring");
    const auto state = save_controls(cart);
    cart.reset();
    require(cart.peek_cpu(0x8000).value == 4 && cart.read_chr(0x0010) == 0xa0,
            "429.0 warm reset restores PRG bank 1 and CHR bank 0");
    load_controls(cart, state);
    require(cart.peek_cpu(0x8000).value == 124 && cart.read_chr(0x0010) == 0xa3,
            "429.0 save state restores latch");

    // 32 KiB CHR NVRAM battery persistence across power cycles via Nes.
    auto nvram_rom = make_rom({.mapper = 429, .submapper = 0, .prg_size = 0x20000, .chr_size = 0,
                               .flags = 0x03, .chr_ram = 0x90});
    auto nv_bank1 = nvram_rom.prg().subspan(0x8000, 0x8000);
    // Select CHR bank 3 (PRG bank 1 = $07), loop forever.
    const std::uint8_t nv_code[] = {0xa9, 0x07, 0x8d, 0x00, 0x80, 0x4c, 0x05, 0x80};
    std::ranges::copy(nv_code, nv_bank1.begin());
    nv_bank1[0x7ffc] = 0x00; nv_bank1[0x7ffd] = 0x80;
    Runner nv_run(nvram_rom.bytes);
    nv_run.cycles(20);
    require(nv_run.nes.debug_write(MemorySpace::Ppu, 0x0010, 0x5c), "429.0 writes CHR NVRAM bank 3");
    const auto battery = nv_run.nes.save_battery_file();
    require(!battery.empty(), "429.0 persists 32 KiB CHR NVRAM");
    Runner nv_reloaded(nvram_rom.bytes);
    require(nv_reloaded.nes.load_battery_file(battery), "429.0 reloads 32 KiB CHR NVRAM");
    nv_reloaded.cycles(20);
    require(nv_reloaded.ppu(0x0010) == 0x5c, "429.0 reloaded CHR NVRAM keeps bank 3 data");

    // Default 32 KiB CHR RAM when header omits CHR RAM size, and 512 KiB PRG wrapping.
    auto small = make_rom({.mapper = 429, .submapper = 0, .prg_size = 0x80000, .chr_size = 0});
    Mmc1Board small_cart(small.bytes);
    small_cart.write(0x8000, (17u << 2) | 2u);
    require(small_cart.peek_cpu(0x8000).value == 4, "429.0 wraps bit 6 on 512 KiB PRG ROM");
    small_cart.write_chr(0x0000, 0x55);
    small_cart.write(0x8000, (17u << 2) | 0u);
    small_cart.write_chr(0x0000, 0x11);
    small_cart.write(0x8000, (17u << 2) | 2u);
    require(small_cart.read_chr(0x0000) == 0x55, "429.0 defaults to 32 KiB CHR RAM");
}

void milowork_429_diy() {
    auto image = make_rom({.mapper = 429, .submapper = 1, .prg_size = 0x100000, .chr_size = 0, .flags = 1});
    Mmc1Board cart(image.bytes);
    require(cart.peek_cpu(0x8000).value == 4 && cart.peek_cpu(0x6000).mask == 0 &&
            cart.nametable(0x2000) == 0 && cart.nametable(0x2400) == 0 &&
            cart.nametable(0x2800) == 0 && cart.nametable(0x2c00) == 0,
            "429.1 boots in PRG bank 1 with AxROM single-screen lower mirroring");
    cart.write(0x8000, 0x80u | (25u << 2) | 2u);
    require(cart.peek_cpu(0x8000).value == 100 &&
            cart.nametable(0x2000) == 0x400 && cart.nametable(0x2400) == 0x400 &&
            cart.nametable(0x2800) == 0x400 && cart.nametable(0x2c00) == 0x400,
            "429.1 bit 7 switches to single-screen upper mirroring");
    const auto state = save_controls(cart);
    cart.reset();
    require(cart.peek_cpu(0x8000).value == 4 && cart.nametable(0x2000) == 0,
            "429.1 warm reset restores PRG bank 1 and lower single-screen mirroring");
    load_controls(cart, state);
    require(cart.peek_cpu(0x8000).value == 100 && cart.nametable(0x2000) == 0x400,
            "429.1 save state restores PRG bank and mirroring");

    // End-to-end 6502 execution: boot from bank 1, switch to bank 2 + upper mirroring, save/restore, reset.
    auto boot = make_rom({.mapper = 429, .submapper = 1, .prg_size = 0x20000, .chr_size = 0});
    auto bank1 = boot.prg().subspan(0x8000, 0x8000);
    auto bank2 = boot.prg().subspan(0x10000, 0x8000);
    // Bank 1 @ $8000: LDA #$89 (bank 2, CHR 1, upper); STA $8000; JMP $8005
    const std::uint8_t code1[] = {0xa9, 0x89, 0x8d, 0x00, 0x80, 0x4c, 0x05, 0x80};
    std::ranges::copy(code1, bank1.begin());
    bank1[0x7ffc] = 0x00; bank1[0x7ffd] = 0x80;
    // Bank 2 @ $8005: LDA #$42; STA $00; JMP $8009
    const std::uint8_t code2[] = {0xa9, 0x42, 0x85, 0x00, 0x4c, 0x09, 0x80};
    std::ranges::copy(code2, bank2.begin() + 5);
    bank2[0x7ffc] = 0x00; bank2[0x7ffd] = 0x80;

    Runner runner(boot.bytes);
    runner.cycles(40);
    require(runner.cpu(0x0000) == 0x42 && runner.cpu(0x8005) == 0xa9,
            "429.1 executes out of initial bank 1 and switches into bank 2");
    const auto nes_state = runner.save();
    runner.nes.reset();
    require(runner.cpu(0x8000) == 0xa9 && runner.cpu(0x8001) == 0x89,
            "429.1 NES warm reset returns to bank 1");
    runner.restore(nes_state);
    require(runner.cpu(0x0000) == 0x42 && runner.cpu(0x8005) == 0xa9,
            "429.1 NES state restore keeps switched bank 2");
}

void milowork_429_810831() {
    auto image = make_rom({.mapper = 429, .submapper = 2, .prg_size = 0x20000, .chr_size = 0x10000, .flags = 0});
    // Place $ff at $8000 in each 32 KiB bank for conflict-free latch writes, and $05 at $8001 in bank 0.
    for (std::size_t bank = 0; bank < 4; ++bank) image.prg()[bank * 0x8000] = 0xff;
    image.prg()[1] = 0x05;
    Mmc1Board cart(image.bytes);
    require(cart.peek_cpu(0x8002).value == 0 && cart.read_chr(0) == 0 &&
            cart.peek_cpu(0x6000).mask == 0 && cart.nametable(0x2400) == 0,
            "429.2 boots in PRG bank 0, CHR bank 0, with fixed header mirroring");
    for (unsigned v = 0; v < 16; ++v) {
        cart.write(0x8000, static_cast<std::uint8_t>(v));
        const unsigned expected_prg = (v >> 2) & 3u;
        const unsigned expected_chr = (v & 3u) | ((v & 0x0cu) == 0x0cu ? 4u : 0u);
        require(cart.peek_cpu(0x8002).value == expected_prg * 4u &&
                cart.read_chr(0) == expected_chr * 8u,
                "429.2 decodes BACC with CHR A15 = A & B");
    }
    // Bus conflict: from bank 0, writing $0f to $8001 (ROM byte $05) latches $05 (PRG 1, CHR 1).
    cart.write(0x8000, 0x00);
    cart.write(0x8001, 0x0f);
    require(cart.peek_cpu(0x8002).value == 4 && cart.read_chr(0) == 8,
            "429.2 applies bus conflicts on $8000-$FFFF writes");
    cart.write(0x8000, 0xfd);
    require(cart.peek_cpu(0x8002).value == 12 && cart.read_chr(0) == 40,
            "429.2 ignores bits 7..4");
    const auto state = save_controls(cart);
    cart.reset();
    require(cart.peek_cpu(0x8002).value == 0 && cart.read_chr(0) == 0,
            "429.2 warm reset restores PRG bank 0 and CHR bank 0");
    load_controls(cart, state);
    require(cart.peek_cpu(0x8002).value == 12 && cart.read_chr(0) == 40,
            "429.2 save state restores BACC latch");
}

void milowork_429_identity() {
    for (unsigned sub : {0u, 1u, 2u})
        require(nespole::nes::find_mapper({429, sub}) != nullptr, "429 registers submappers 0, 1, 2");
    nespole::nes::Cartridge cart;
    std::string error;
    auto image = make_rom({.mapper = 429, .submapper = 3});
    require(!cart.load(image.bytes, error) && error == "Unsupported NES mapper 429 submapper 3",
            "429 rejects unregistered submapper 3");
}

void cm9309_461() {
    using nespole::nes::MapperBusTestAccess;
    // 256 KiB PRG (16 x 16 KiB) + 288 KiB CHR (256 KiB chip 1 + 32 KiB chip 2 = 72 x 4 KiB).
    auto image = make_rom({.mapper = 461, .prg_size = 0x40000, .chr_size = 0x48000});
    for (unsigned bank = 0; bank < 16; ++bank) image.prg()[bank * 0x4000] = bank;
    for (unsigned bank = 0; bank < 72; ++bank) image.chr()[bank * 0x1000] = bank;

    Runner run(image.bytes);
    auto& cart = MapperBusTestAccess::cartridge(run.nes);
    const auto serial = [&](std::uint16_t address, unsigned value) {
        for (unsigned bit = 0; bit < 5; ++bit) {
            MapperBusTestAccess::read(run.nes, 0x0010);
            MapperBusTestAccess::write(run.nes, address, (value >> bit) & 1);
        }
    };

    // Power-on: outer = 0 -> NROM-128 bank 0 mirrored at $8000/$C000, second 32 KiB CHR chip (0x40/0x41).
    require(run.cpu(0x8000) == 0 && run.cpu(0xc000) == 0,
            "461 powers on in NROM-128 mode at PRG bank 0");
    require(run.ppu(0x0000) == 0x40 && run.ppu(0x1000) == 0x41,
            "461 powers on selecting the second 32 KiB CHR chip");

    // NROM-128 mode (M=0) with both p=0 (banks 0..3) and p=1 (banks 8..11).
    serial(0x8000, 0x1e);  // 4 KiB CHR, MMC1 PRG mode 3, vertical mirroring
    serial(0xa000, 0x13);  // CHR bank 0 -> masked to 3 on 32 KiB chip -> 0x43
    serial(0xc000, 0x16);  // CHR bank 1 -> masked to 6 on 32 KiB chip -> 0x46
    for (unsigned outer : {0x00u, 0x01u, 0x02u, 0x03u, 0x08u, 0x09u, 0x0au, 0x0bu}) {
        MapperBusTestAccess::write(run.nes, static_cast<std::uint16_t>(0x6000 | outer), 0);
        require(run.cpu(0x8000) == outer && run.cpu(0xc000) == outer,
                "461 NROM-128 mirrors selected 16 KiB PRG bank using p and PP bits");
        require(run.ppu(0x0000) == 0x43 && run.ppu(0x1000) == 0x46,
                "461 NROM-128 maps CHR to the second 32 KiB chip");
    }
    require(cart.nametable(0x2400) == 0x400 && cart.nametable(0x2800) == 0x000,
            "461 honors MMC1 vertical mirroring");

    // MMC1 mode, p=0 (Operation Wolf): 128 KiB inner PRG (banks 0..7) and first 128 KiB of chip 1 CHR.
    MapperBusTestAccess::write(run.nes, 0x6004, 0);
    serial(0xe000, 0x05);  // PRG bank 5
    serial(0xa000, 0x19);  // CHR bank 25
    serial(0xc000, 0x0c);  // CHR bank 12
    require(run.cpu(0x8000) == 5 && run.cpu(0xc000) == 7,
            "461 MMC1 mode p=0 uses 128 KiB inner PRG (banks 0..7)");
    require(run.ppu(0x0000) == 25 && run.ppu(0x1000) == 12,
            "461 MMC1 mode p=0 selects lower 128 KiB of first CHR chip");

    // MMC1A: WRAM bit 4 cannot disable $6000-$7FFF outer register writes, and no WRAM is mapped.
    serial(0xe000, 0x1d);  // bit 4 set, bank 13 -> masked to 1 in 64 KiB window -> bank 13
    MapperBusTestAccess::write(run.nes, 0x600c, 0xab);  // p=1, M=1 (Mechanized Attack: 64 KiB inner PRG)
    require(run.cpu(0x8000) == 13 && run.cpu(0xc000) == 15,
            "461 MMC1 mode p=1 uses 64 KiB inner PRG (banks 12..15) even with WRAM disable bit set");
    require(run.ppu(0x0000) == 32 + 25 && run.ppu(0x1000) == 32 + 12,
            "461 MMC1 mode p=1 sets CHR A17 to upper 128 KiB of first CHR chip");
    require(cart.peek_cpu(0x600c).mask == 0,
            "461 $6000-$7FFF has no WRAM and reads open bus");

    // Save state round-trip and warm reset.
    const auto saved = run.save();
    run.nes.reset();
    require(run.cpu(0x8000) == 0 && run.cpu(0xc000) == 0 && run.ppu(0x0000) == 0x40,
            "461 warm reset clears outer register and MMC1 state");
    run.restore(saved);
    require(run.cpu(0x8000) == 13 && run.cpu(0xc000) == 15 &&
            run.ppu(0x0000) == 32 + 25 && run.ppu(0x1000) == 32 + 12,
            "461 save state restores outer register and MMC1 banks");
}

void ch501_543() {
    using nespole::nes::MapperBusTestAccess;
    // 2 MiB PRG (128 x 16 KiB), 64 KiB battery PRG-NVRAM (prg_ram = 0xa0), 32 KiB CHR-RAM (chr_ram = 0x09).
    auto image = make_rom({.mapper = 543, .prg_size = 0x200000, .chr_size = 0,
                           .flags = 2, .prg_ram = 0xa0, .chr_ram = 0x09});
    for (unsigned bank = 0; bank < 128; ++bank) image.prg()[bank * 0x4000] = bank;

    Runner run(image.bytes);
    auto& cart = MapperBusTestAccess::cartridge(run.nes);
    const auto mmc1_serial = [&](std::uint16_t address, unsigned value) {
        for (unsigned bit = 0; bit < 5; ++bit) {
            MapperBusTestAccess::read(run.nes, 0x0010);
            MapperBusTestAccess::write(run.nes, address, (value >> bit) & 1);
        }
    };
    const auto outer_bit = [&](std::uint16_t address, unsigned bit, bool set_d7 = false) {
        MapperBusTestAccess::write(run.nes, address,
                                   static_cast<std::uint8_t>(((bit & 1u) << 3) | (set_d7 ? 0x80u : 0x00u)));
    };
    const auto outer_serial = [&](unsigned value) {
        // Exercise $F000 mask across $5000-$5FFF and verify D7 does not reset the 4-bit shift register.
        outer_bit(0x5000, value >> 0, true);
        outer_bit(0x5123, value >> 1, false);
        outer_bit(0x5800, value >> 2, true);
        outer_bit(0x5fff, value >> 3, false);
    };

    // Power-on: outer = 0 -> PRG window 0 (banks 0..15).
    require(run.cpu(0x8000) == 0 && run.cpu(0xc000) == 15,
            "543 powers on in 256 KiB outer bank 0");

    // Partial 4-bit shift does not take effect until the 4th write.
    outer_bit(0x5000, 1);
    outer_bit(0x5000, 1);
    outer_bit(0x5000, 0);
    require(run.cpu(0x8000) == 0 && run.cpu(0xc000) == 15,
            "543 does not latch outer register before the 4th serial write");
    outer_bit(0x5000, 1);  // completes 0b1011 = 0x0B -> PRG A20..A18 = 3 -> banks 48..63
    mmc1_serial(0xe000, 0x05);
    require(run.cpu(0x8000) == 48 + 5 && run.cpu(0xc000) == 48 + 15,
            "543 latches 4-bit LSB-first serial outer register on 4th write");

    // Verify all 8 outer 256 KiB PRG windows ($08..$0F).
    for (unsigned game = 0x08u; game <= 0x0fu; ++game) {
        outer_serial(game);
        const unsigned base = (game & 7u) << 4;
        require(run.cpu(0x8000) == base + 5 && run.cpu(0xc000) == base + 15,
                "543 maps 256 KiB outer PRG bank from outer bits 2..0");
    }

    // CHR-RAM is 8 KiB used; toggling CHR A15 (bit 3) for SOROM SRAM switching must not disturb CHR.
    mmc1_serial(0x8000, 0x0c);  // 8 KiB CHR mode, PRG mode 3
    mmc1_serial(0xa000, 0x00);
    cart.write_chr(0x0000, 0x33);
    cart.write_chr(0x1000, 0x77);

    // SOROM mode (PRG A19 = 0: games $08 and $09) -> 4 independent 8 KiB banks in SRAM #1.
    for (unsigned game : {0x08u, 0x09u}) {
        outer_serial(game);
        for (unsigned chr_a15 : {0u, 1u}) {
            mmc1_serial(0xa000, chr_a15 << 3);
            const auto tag = static_cast<std::uint8_t>(0x10 + ((game & 1u) << 1) + chr_a15);
            MapperBusTestAccess::write(run.nes, 0x6000, tag);
            require(run.ppu(0x0000) == 0x33 && run.ppu(0x1000) == 0x77,
                    "543 CHR-RAM stays within 8 KiB when CHR A15 toggles");
        }
    }

    // SNROM mode (PRG A19 = 1: games $0A, $0B, $0E, $0F) -> 4 independent 8 KiB banks in SRAM #2.
    const std::array<unsigned, 4> snrom_games{0x0au, 0x0bu, 0x0eu, 0x0fu};
    for (std::size_t i = 0; i < snrom_games.size(); ++i) {
        outer_serial(snrom_games[i]);
        mmc1_serial(0xa000, 0x00);
        MapperBusTestAccess::write(run.nes, 0x6000, static_cast<std::uint8_t>(0x40 + i));
    }

    // Read back all 4 SOROM banks (SRAM #1) and verify no aliasing with SRAM #2.
    for (unsigned game : {0x08u, 0x09u}) {
        outer_serial(game);
        for (unsigned chr_a15 : {0u, 1u}) {
            mmc1_serial(0xa000, chr_a15 << 3);
            const auto expected = static_cast<std::uint8_t>(0x10 + ((game & 1u) << 1) + chr_a15);
            require(run.cpu(0x6000) == expected,
                    "543 SOROM selects SRAM #1 bank from PRG A18 and CHR A15");
        }
    }

    // Read back all 4 SNROM banks (SRAM #2) and verify CHR A15 is ignored in SNROM mode.
    for (std::size_t i = 0; i < snrom_games.size(); ++i) {
        outer_serial(snrom_games[i]);
        const auto expected = static_cast<std::uint8_t>(0x40 + i);
        mmc1_serial(0xa000, 0x00);
        require(run.cpu(0x6000) == expected, "543 SNROM selects SRAM #2 bank from PRG A20 and A18");
        mmc1_serial(0xa000, 0x08);
        require(run.cpu(0x6000) == expected, "543 SNROM ignores MMC1 CHR A15 for SRAM #2");
    }

    // MMC1B WRAM disable bit (PRG reg bit 4) disables SRAM access without losing contents.
    mmc1_serial(0xe000, 0x15);
    MapperBusTestAccess::write(run.nes, 0x6000, 0xff);
    require(cart.peek_cpu(0x6000).mask == 0,
            "543 AX5904 disables SRAM when MMC1 PRG bit 4 is set");
    mmc1_serial(0xe000, 0x05);
    require(run.cpu(0x6000) == 0x43, "543 re-enabling SRAM preserves saved contents");

    // Save state round-trip including mid-shift outer register state.
    outer_bit(0x5000, 0);  // bit 0 = 0
    outer_bit(0x5000, 1);  // bit 1 = 1
    const auto saved = run.save();
    outer_bit(0x5000, 0);
    outer_bit(0x5000, 0);
    run.restore(saved);
    outer_bit(0x5000, 1);  // bit 2 = 1
    outer_bit(0x5000, 1);  // bit 3 = 1 -> completes 0b1110 = 0x0E (PRG base 6*16 = 96, SRAM #2 bank 6 -> 0x42)
    require(run.cpu(0x8000) == 96 + 5 && run.cpu(0xc000) == 96 + 15 && run.cpu(0x6000) == 0x42,
            "543 save state restores mid-shift outer serial register and SRAM banks");

    // Warm reset clears the outer register and returns to menu bank 0.
    run.nes.reset();
    require(run.cpu(0x8000) == 0 && run.cpu(0xc000) == 15,
            "543 warm reset returns to outer bank 0 menu");
}

void pirate_mmc1_outer_identity() {
    for (unsigned mapper : {461u, 543u}) {
        require(nespole::nes::find_mapper({mapper, 0}) != nullptr, "registers submapper 0");
        nespole::nes::Cartridge cart;
        std::string error;
        auto image = make_rom({.mapper = mapper, .submapper = 1});
        require(!cart.load(image.bytes, error) &&
                error == "Unsupported NES mapper " + std::to_string(mapper) + " submapper 1",
                "rejects unregistered submapper 1");
    }
}
}

static void onebus_soc() {
    using namespace nespole::nes;
    OneBus soc(0);
    require(soc.prg_address(0xe123) == 0x7e123, "OneBus reset maps the fixed PRG bank");
    soc.write(0x4100, 0x12);
    soc.write(0x410a, 0xa0);
    soc.write(0x4109, 0x13);
    soc.write(0x410b, 0x42);
    soc.write(0x4105, 0x40);
    require(soc.prg_address(0x8000) == 0x346000 && soc.prg_address(0xa000) == 0x342000 &&
            soc.prg_address(0xc000) == 0x340000 && soc.prg_address(0xe000) == 0x35e000,
            "OneBus composes outer, middle and inner PRG with fixed $E000");
    soc.write(0x2018, 0x30);
    soc.write(0x201a, 0xc2);
    soc.write(0x2012, 0x55);
    soc.write(0x4105, 0x80);
    require(soc.chr_address(0) == 0x4f5400, "OneBus CHR inversion, middle and intermediate bank");
    soc.write(0x4105, 6);
    soc.write(0x9fff, 0x0c);
    require(soc.prg_address(0x8000) == 0x358000, "Native select controls the mirrored MMC3 data port");
    soc.write(0x410b, 0x4a);
    soc.write(0x9fff, 5);
    require(soc.prg_address(0x8000) == 0x358000, "FWEN disables MMC3 forwarding");

    soc.write(0x410b, 0);
    soc.write(0xc000, 1);
    soc.write(0xc001, 0);
    soc.write(0xe001, 0);
    const auto a12 = [&](bool high) {
        soc.ppu_bus({std::uint16_t(high ? 0x1000 : 0), PpuBusPhase::Address, PpuFetch::None, 0, 0, 0});
    };
    for (int i = 0; i < 3; ++i) soc.clock_m2();
    a12(true);
    a12(false);
    for (int i = 0; i < 2; ++i) soc.clock_m2();
    a12(true);
    require(!soc.irq(), "OneBus rejects short A12 pulses");
    a12(false);
    for (int i = 0; i < 3; ++i) soc.clock_m2();
    a12(true);
    require(soc.irq(), "MMC3-compatible IRQ uses the filtered A12 edge");

    soc.write(0x4103, 0);
    soc.write(0x410b, 0x80);
    soc.write(0x4101, 1);
    soc.write(0x4102, 0);
    soc.write(0x4104, 0);
    soc.hsync(true);
    require(!soc.irq(), "VT HSync first clocks the reload");
    soc.hsync(true);
    require(soc.irq(), "VT HSync IRQ reaches zero");
    soc.write(0xe000, 0);
    require(!soc.irq(), "MMC3 disable acknowledges the native IRQ");
}

static void onebus_wiring() {
    constexpr unsigned native[][6]{
        {4, 5, 6, 7, 0, 2}, {5, 4, 2, 0, 7, 6}, {4, 5, 6, 7, 0, 2},
        {2, 0, 7, 6, 4, 5}, {6, 2, 4, 0, 7, 5}, {5, 4, 2, 0, 0, 2},
    };
    constexpr unsigned legacy[]{0, 2, 4, 5, 6, 7};
    for (const unsigned mapper : {256u, 419u}) {
        for (const unsigned submapper : {0u, 1u, 2u, 3u, 4u, 5u, 11u, 12u, 13u, 14u, 15u}) {
            auto image = make_rom({.mapper = mapper, .submapper = submapper, .chr_size = 0x10000});
            Runner run(image.bytes);
            const auto write = [&](auto a, auto v) { MapperBusTestAccess::write(run.nes, a, v); };
            for (unsigned i = 0; i < 6; ++i) {
                write(0x2012 + i, 0x20 + i * 2);
                require(run.ppu(native[submapper <= 5 ? submapper : 0][i] * 1024) == 0x20 + i * 2,
                        "OneBus native CHR permutation");
                write(0x2052 + i, 0x10 + i * 2);
                require(run.ppu(native[submapper <= 5 ? submapper : 0][i] * 1024) == 0x10 + i * 2,
                        "OneBus A6 PPU mirrors use the native CHR permutation");
                for (unsigned mirror : {0x20, 0x60, 0x80, 0xa0, 0xc0, 0xe0}) {
                    const auto bank = mirror / 8 + i * 2;
                    write(0x2012 + mirror + i, bank);
                    require(run.ppu(native[submapper <= 5 ? submapper : 0][i] * 1024) == bank,
                            "OneBus A5 and A7 PPU mirrors use the native CHR permutation");
                }
                write(0x9ffe, i);
                write(0x9fff, 0x30 + i * 2);
                require(run.ppu(legacy[submapper == 1 ? 5 - i : i] * 1024) == 0x30 + i * 2,
                        "OneBus MMC3 CHR permutation");
            }
            write(0x4107, 2);
            write(0x4108, 3);
            require(run.cpu(0x8000) == (submapper == 2 ? 3 : 2), "OneBus native PRG permutation");
            write(0x8000, 6);
            write(0x8001, 1);
            require(run.cpu(submapper == 2 ? 0xa000 : 0x8000) == 1, "OneBus MMC3 PRG permutation");
            if (submapper == 1) {
                write(0x4105, 0);
                write(0x8001, 0x1a);
                require(run.ppu(0) == 0x1a, "Waixing VT03 does not scramble native CHR selectors");
            }
            if (submapper == 2) {
                write(0x4105, 6);
                write(0x8001, 2);
                require(run.cpu(0x8000) == 2 && run.cpu(0xa000) == 1,
                        "Power Joy Supermax does not scramble native PRG selectors");
            }
            write(0x4106, 1);
            require(MapperBusTestAccess::cartridge(run.nes).nametable(0x2400) == 0,
                    "OneBus native horizontal mirroring");
            write(0xa000, 0);
            require(MapperBusTestAccess::cartridge(run.nes).nametable(0x2400) == 0x400,
                    "OneBus compatibility vertical mirroring");
        }
    }
}

static void onebus_opcodes() {
    using namespace nespole::nes;
    for (const unsigned mapper : {256u, 419u}) {
        for (const unsigned submapper : {11u, 12u, 13u, 14u, 15u}) {
            auto image = make_rom({.mapper = mapper, .submapper = submapper, .chr_size = 0});
            constexpr std::array lda{0x99, 0x69, 0xa9, 0x69, 0xc9};
            constexpr std::array sta{0x8d, 0x4b, 0x8d, 0x4d, 0x8d};
            constexpr std::array ldx{0x92, 0x64, 0xb0, 0x62, 0xc2};
            const auto i = submapper - 11;
            const auto toggle = submapper == 13 || submapper == 15;
            Program program{std::uint8_t(ldx[i]), 0x91, std::uint8_t(lda[i]), std::uint8_t(toggle),
                            std::uint8_t(sta[i]), std::uint8_t(toggle ? 0x69 : 0x1c), 0x41};
            program.insert(program.end(), {0x86, 0x01, 0xa9, 0xa2, 0x85, 0x02, 0x4c, 0x0d, 0xe1});
            boot(image, program);
            Runner run(image.bytes);
            require(run.cpu(0xe100) == ldx[i], "Debugger reads opcode storage without decoding");
            run.cycles(28);
            require(run.cpu(1) == 0x91 && run.cpu(2) == 0xa2,
                    "Only opcode fetches are decoded, until the correct encryption register disables it");
        }
    }
    OneBus vibes(11);
    require(vibes.opcode(0x10) == 0x20 && vibes.opcode(0x82) == 0x82, "Vibes powers on with D4/D5 swapped");
    vibes.write(0x411c, 0x40);
    require(vibes.opcode(0x10) == 0x10 && vibes.opcode(0x82) == 0x44, "Vibes secondary flag");
    vibes.write(0x411c, 0x42);
    require(vibes.opcode(0x92) == 0x64, "Vibes flags can be combined");
}

static void vt32_mapper296() {
    using namespace nespole::nes;
    OneBus soc(0, OneBus::Profile::Vt32);
    soc.write(0x412c, 0xf5);
    require(soc.prg_address(0x8000) == 0x6000000 && soc.chr_address(0) == 0,
            "296 sends $412C D0/D2 only to PRG A25/A26");
    soc.write(0x412c, 0xfa);
    soc.write(0x412e, 3);
    require(soc.prg_address(0x8000) == 0x8000000 && soc.chr_address(0) == 0xe000000,
            "296 sends D1/D3 only to CHR A25/A26 and $412E D0 to both A27 lines");
    for (const auto& [plain, swapped] : {std::pair{0x0b, 0x94}, std::pair{0x20, 0x40}})
        require(soc.write(0x411e, 0xc0) && soc.pattern(plain) == swapped && soc.pattern(swapped) == plain,
                "296 CHR decryption swaps the four documented bit pairs");

    auto image = make_rom({.mapper = 296, .prg_size = 0x80000, .chr_size = 0x40000});
    Program program;
    const auto jump = [&](bool indirect, bool encrypted) {
        const auto opcode = indirect ? 0x6c : 0x4c;
        const auto target = program.size() + 3;
        program.insert(program.end(), {std::uint8_t(opcode ^ (encrypted ? 0xa1 : 0)),
                                       std::uint8_t(indirect ? 0xf0 : target),
                                       std::uint8_t(indirect ? 0 : 0xe1)});
        return target;
    };
    program.store(0x411e, 5);
    program.store(1, 0x71);
    jump(false, false);
    program.insert(program.end(), {0xa9 ^ 0xa1, 0x83, 0x85 ^ 0xa1, 2,
                                   0xa9 ^ 0xa1, 0, 0x8d ^ 0xa1, 0x1e, 0x41});
    const auto indirect_target = jump(true, true);
    program.store(3, 0x94);
    program.push_back(2);
    boot(image, program);
    Runner run(image.bytes);
    auto& cart = MapperBusTestAccess::cartridge(run.nes);
    require(run.nes.debug_write(MemorySpace::Cpu, 0xf0, indirect_target) &&
            run.nes.debug_write(MemorySpace::Cpu, 0xf1, 0xe1), "296 sets the indirect JMP pointer");
    run.cycles(50);
    require(run.cpu(1) == 0x71 && run.cpu(2) == 0x83 && run.cpu(3) == 0x94 && run.cpu(0xe10d) == 8,
            "296 changes opcode XOR after JMP only; vectors, operands and peeks stay unencrypted");

    const auto write = [&](auto address, auto value) { MapperBusTestAccess::write(run.nes, address, value); };
    write(0x0800, 0x5a);
    require(run.cpu(0x1800) == 0x5a && run.cpu(0) == run.cpu(0x1000) && run.cpu(0) != 0x5a,
            "296 exposes separate internal RAM at $0800 and mirrors 4 KiB at $1000");
    write(0x411d, 2);
    write(0x9000, 5);
    require(run.cpu(0x8000) == 10 && run.cpu(0xa000) == 11 && run.cpu(0xe000) == 63,
            "296 UNROM mode latches 16 KiB PRG and fixes the upper window");
    write(0x411d, 3);
    write(0x9000, 4);
    require(run.cpu(0x8000) == 0 && run.ppu(0) == 32 && run.ppu(0x1c00) == 39,
            "296 CNROM mode latches CHR without changing PRG");
    write(0x411d, 7);
    require(MapperBusTestAccess::write_pattern(cart, 0x15, 0x0b), "296 CHR RAM writes are enabled");
    write(0x411e, 0xc0);
    require(run.ppu(0x15) == 0x94 && cart.read_chr(0x15) == 0x94, "296 decodes strobed and peeked CHR");
    const auto state = run.save();
    write(0x411d, 1);
    write(0x411e, 0);
    std::uint64_t cycle = 0;
    for (const auto& [address, value] : {std::pair{0x8000, 0x1e}, std::pair{0xc000, 3}, std::pair{0xe000, 4}})
        for (unsigned i = 0; i < 5; ++i, cycle += 2)
            cart.write_cpu(address, (value >> i) & 1, cycle);
    require(run.cpu(0x8000) == 8, "296 MMC1A serial PRG banking");
    require(run.ppu(0x1000) == 0x0c, "296 MMC1A serial CHR banking");
    require(cart.nametable(0x2400) == 0x400, "296 MMC1A serial mirroring");
    write(0x411d, 0);
    write(0x8000, 6);
    write(0x8001, 7);
    require(run.cpu(0x8000) == 7, "296 returns to MMC3 compatibility without losing native decode");
    run.restore(state);
    require(run.ppu(0x15) == 0x94 && run.cpu(0x1800) == 0x5a, "296 saves mode, RAM and CHR encryption");
    write(0, 0xa5);
    run.nes.reset();
    require(run.cpu(0) == 0xa5 && run.cpu(0x0800) == 0x5a, "296 warm reset preserves all internal RAM");
    run.nes.power();
    require(run.cpu(0) == 0 && run.cpu(0x0800) == 0, "296 power clears both banks of internal RAM");
}

static void vt03_mapper407() {
    using namespace nespole::nes;
    require(!find_mapper({407, 0}), "407 requires the documented submapper 15");
    auto image = make_rom({.mapper = 407, .submapper = 15, .chr_size = 0});
    image.prg()[0x855] = 2;
    Program program{0xc9, 0x96, 0x85, 1, 0x02};
    boot(image, program);
    Runner run(image.bytes);
    auto& cart = MapperBusTestAccess::cartridge(run.nes);
    run.cycles(10);
    require(run.cpu(1) == 0x96 && run.cpu(0xe100) == 0xc9, "407 reuses the submapper 15 opcode-only swap");
    const auto write = [&](auto address, auto value) { cart.write_cpu(address, value, 0); };
    write(0x410b, 8);
    write(0x4100, 0x80);
    write(0x8055, 0x51);
    require(run.cpu(0x8055) == 0x51 && run.ppu(0x55) != 0x51 && !cart.peek_cpu(0x6000).mask,
            "407 CPU A24 selects RAM without affecting CHR or enabling a $6000 window");
    write(0x410b, 0);
    write(0x8055, 2);
    require(run.cpu(0x8055) == 0x51 && run.ppu(0x55) == 2,
            "407 forwards mirrored MMC3 writes without activating the RAM write strobe");
    write(0x8055, 0);
    write(0x410b, 8);
    write(0x4100, 0x88);
    require(run.ppu(0x55) == 0x51 && MapperBusTestAccess::write_pattern(cart, 0x55, 0x84) &&
            run.cpu(0x8055) == 0x84, "407 CHR A24 exposes the same RAM on both buses");
    const auto state = run.save();
    write(0x4100, 0x08);
    require(run.cpu(0x8055) != 0x84 && run.ppu(0x55) == 0x84, "407 CPU ROM can coexist with PPU RAM");
    run.restore(state);
    require(run.cpu(0x8055) == 0x84 && run.ppu(0x55) == 0x84, "407 retains the shared RAM across save/load");
    write(0x410b, 0);
    require(run.nes.debug_write(MemorySpace::Cpu, 0x8055, 0x63) &&
            run.cpu(0x8055) == 0x63 && run.ppu(0x55) == 0x63,
            "407 debugger writes update shared RAM without forwarding to MMC3");
}

static void vt369_mapper425() {
    using namespace nespole::nes;
    RomHeader header{};
    header.mapper = 425;
    header.prg_rom_size = 0x8000;
    std::string error;
    const auto board = create_mapper(header, error);
    require(bool(board), error);
    board->cpu_write(0x41e5, 3, 0);
    require(board->prg_index(0x8000) == 0 && board->chr_index(0) == 0, "425 decodes only $41E6");
    board->cpu_write(0x4100, 0x11, 1);
    for (unsigned bank = 0; bank < 4; ++bank) {
        board->cpu_write(0x41e6, 0xfc | bank, bank + 2);
        const auto offset = 0x200000 | (bank << 25);
        require(board->prg_index(0x8000) == offset && board->chr_index(0) == offset,
                "425 applies both outer bank bits to PRG and CHR without disturbing inner banking");
    }
    board->reset();
    require(board->prg_index(0x8000) == 0 && board->chr_index(0) == 0, "425 resets to the first window");
    auto image = make_rom({.mapper = 425, .chr_size = 0});
    image.bytes[14] = 1;
    image.bytes.resize(image.bytes.size() + 4096);
    Cartridge cart;
    require(!cart.load(image.bytes, error) && error == "OneBus embedded ROM requires a VT369 core",
            "425 does not accept a VT369 embedded ROM as ordinary OneBus data");

    constexpr std::size_t outer_window = 32 * 1024 * 1024;
    auto large = make_rom({.mapper = 425, .prg_size = 4 * outer_window, .chr_size = 0});
    large.prg()[0] = 0x12;
    large.prg()[3 * outer_window] = 0x34;
    require(cart.load(large.bytes, error), error);
    require(cart.read_cpu(0x8000).resolve(0) == 0x12 && cart.read_chr(0) == 0x12,
            "425 large ROM powers on in the first window");
    cart.write_cpu(0x41e6, 3, 0);
    require(cart.read_cpu(0x8000).resolve(0) == 0x34 && cart.read_chr(0) == 0x34,
            "425 large ROM reads the 96 MiB window on both buses");
}

static void vt369_mapper425_cube_tech() {
    constexpr std::size_t outer_window = 32 * 1024 * 1024;
    auto image = make_rom({.mapper = 425, .submapper = 13, .prg_size = 4 * outer_window,
                           .chr_size = 0, .console = RomConsole::Extended, .vs_type = 10});
    auto prg = image.prg();
    constexpr std::array<std::uint8_t, 5> boot{0xb0, 3, 0x9c, 0xe6, 0x41};
    std::ranges::copy(boot, prg.begin()); // Scrambled LDX #3; STX $41E6.
    prg[0x7fffc] = 0x00;
    prg[0x7fffd] = 0x80;
    auto bank = prg.subspan(3 * outer_window);
    bank[0] = 0x34;
    constexpr std::array<std::uint8_t, 16> program{
        0xb0, 0x82, 0x94, 1,         // Scrambled LDX #$82; STX $01.
        0xa9, 1, 0x8d, 0x69, 0x41,  // Disable opcode swapping at $4169.
        0xa2, 0x91, 0x86, 2,         // Plain LDX #$91; STX $02.
        0x4c, 0x12, 0x80,            // JMP $8012.
    };
    std::ranges::copy(program, bank.begin() + boot.size());

    Runner run(image.bytes);
    require(run.cpu(0x8000) == 0xb0, "425.13 boots in the first PRG window with raw opcode reads");
    run.cycles(48);
    require(run.cpu(0x8000) == 0x34 && run.ppu(0) == 0x34,
            "425.13 encrypted boot selects the 96 MiB window on both buses");
    require(run.cpu(1) == 0x82 && run.cpu(2) == 0x91,
            "425.13 runs D1/D4-swapped opcodes in the upper window until $4169 disables the swap");
}

static void vt369_mapper426() {
    using namespace nespole::nes;
    auto image = make_rom({.mapper = 426, .chr_size = 0});
    Cartridge invalid;
    std::string error;
    require(!invalid.load(image.bytes, error), "426 rejects a missing serial ROM");
    image.bytes[14] = 1;
    image.bytes.push_back(0xa6);
    image.bytes.push_back(0x80);
    require(!invalid.load(image.bytes, error), "426 rejects truncated serial ROMs");
    image.bytes.resize(image.bytes.size() + 254);
    Runner run(image.bytes);
    auto& cart = MapperBusTestAccess::cartridge(run.nes);
    const auto write = [&](auto address, auto value) { cart.write_cpu(address, value, 0); };
    const auto command = [&](std::uint8_t opcode) {
        write(0x4152, 0x10);
        write(0x4150, 0x38);
        for (int bit = 7; bit >= 0; --bit) {
            const auto data = (opcode & (1 << bit)) ? 0x20 : 0;
            write(0x4152, data);
            write(0x4152, data | 8);
        }
        write(0x4150, 0x18);
    };
    const auto read_bit = [&] {
        write(0x4152, 0);
        write(0x4153, 8);
        const auto bit = (cart.read_cpu(0x4153).value >> 5) & 1;
        require(((run.cpu(0x4153) >> 5) & 1) == bit, "426 peeks do not shift serial data");
        return bit;
    };
    const auto read_bits = [&](unsigned count) {
        unsigned result = 0;
        while (count--) result = (result << 1) | read_bit();
        return result;
    };
    command(0x31);
    require(read_bits(4) == 0xf, "426 ignores incorrect commands");
    command(0x30);
    require(run.cpu(0x4150) == 0x18 && run.cpu(0x4152) == 8 && read_bits(4) == 0xa,
            "426 reads direction/latch and shifts the serial ROM MSB first");
    const auto state = run.save();
    require(read_bits(5) == 0x0d, "426 continues across a byte boundary");
    run.restore(state);
    require(read_bits(5) == 0x0d, "426 restores in-flight serial commands and clock state");
    image.bytes[14] = 2;
    image.bytes.resize(image.bytes.size() + 4096);
    require(!invalid.load(image.bytes, error) && error == "Mapper 426 embedded ROM requires a VT369 core",
            "426 rejects embedded ROM layouts instead of shifting the wrong payload");
}

static void onebus_dma_and_hsync() {
    auto image = make_rom({.mapper = 256, .chr_size = 0});
    Program program;
    program.wait_for(ppu_ready);
    program.store(0x2001, 8);
    program.store(0x410b, 0x80);
    program.store(0x4101, 1);
    program.store(0x4102, 0);
    program.store(0x4104, 0);
    program.insert(program.end(), {0x4c, std::uint8_t(program.size()), 0xe1});
    boot(image, program);
    Runner run(image.bytes);
    warm_ppu(run);
    const auto& trace = run.frames(2);
    require(!trace.irq_edges.empty() && trace.irq_edges.front().asserted, "PPU dispatches the VT HSync IRQ");

    run.nes.reset();
    const auto write = [&](auto a, auto v) { MapperBusTestAccess::write(run.nes, a, v); };
    const auto read = [&](auto a) { return MapperBusTestAccess::read(run.nes, a); };
    for (unsigned i = 0; i <= 16; ++i) write(0x230 + i, 0xa0 + i);
    write(0x2003, 0x20);
    write(0x4034, 0x38);
    write(0x4014, 2);
    read(0);
    require(run.nes.debug_read(MemorySpace::Oam, 0x20) == 0xa0 &&
            run.nes.debug_read(MemorySpace::Oam, 0x2f) == 0xaf &&
            run.nes.debug_read(MemorySpace::Oam, 0x30) != 0xb0,
            "VT DMA starts from the configured subpage and stops after 16 OAM writes");
    write(0x2006, 0x20);
    write(0x2006, 0);
    write(0x4034, 0x39);
    write(0x4014, 2);
    read(0);
    require(run.ppu(0x2000) == 0xa0 && run.ppu(0x200f) == 0xaf && run.ppu(0x2010) == 0,
            "VT video DMA uses PPUDATA and increments its address");
}

static void onebus_board_overlays() {
    for (const unsigned submapper : {0u, 1u, 2u, 3u}) {
        auto image = make_rom({.mapper = 270, .submapper = submapper, .prg_size = 0x3000000, .chr_size = 0});
        image.prg()[0] = 0x18;
        image.prg()[0x1000000] = 0x24;
        image.prg()[0x2000000] = 0x25;
        Runner run(image.bytes);
        const auto write = [&](auto a, auto v) { MapperBusTestAccess::write(run.nes, a, v); };
        write(0x412c, 7);
        require(run.cpu(0x8000) == 0x18, "270 ignores UIO writes to input pins");
        write(0x412b, 7);
        write(0x412c, submapper == 3 ? 4 : 2);
        require(run.cpu(0x8000) == 0x24 && run.ppu(0) == 0x24, "270 UIO drives A24 on both buses");
        write(0x412c, 1);
        if (submapper == 0 || submapper == 2) {
            require(run.cpu(0x8000) == 0x25 && run.ppu(0) == 0x25, "270 A25 uses UIO D0");
            require(run.nes.set_dip(1) && (run.cpu(0x412c) & 8), "270 jumper detection uses input D3");
            write(0x4242, 1);
            require(run.nes.debug_write(MemorySpace::Ppu, 0, 0x99) && run.ppu(0) == 0x99, "270 CHR-RAM");
            write(0x4242, 0);
            require(run.ppu(0) == 0x25, "270 CHR ROM restored");
        } else require(run.cpu(0x8000) == 0x18 && !run.nes.dip_count(), "270 variant does not wire A25");
    }
    {
        auto image = make_rom({.mapper = 408, .chr_size = 0});
        image.prg()[0] = 0x46;
        Runner run(image.bytes);
        require(run.ppu(0) == 0x46, "408 shares ROM with PRG");
        MapperBusTestAccess::write(run.nes, 0x4100, 0x6a);
        require(run.nes.debug_write(MemorySpace::Ppu, 0, 0x66) && run.ppu(0) == 0x66, "408 CHR-RAM overlay");
        const auto state = run.save();
        MapperBusTestAccess::write(run.nes, 0x4100, 0);
        require(run.ppu(0) == 0x46 && !run.nes.debug_write(MemorySpace::Ppu, 0, 0x66), "408 CHR-ROM is read-only");
        run.restore(state);
        require(run.ppu(0) == 0x66, "408 RAM and overlay state round trip");
    }
    {
        auto image = make_rom({.mapper = 436, .prg_size = 0x2000000, .chr_size = 0});
        image.prg()[0x87fffc] = 0x78;
        image.prg()[0x87fffd] = 0x96;
        image.prg()[0x1800000] = 0x24;
        image.prg()[0x800000] = 0x23;
        Runner run(image.bytes);
        const auto write = [&](auto a, auto v) { MapperBusTestAccess::write(run.nes, a, v); };
        require(run.nes.debug_state().pc == 0x9678 && run.ppu(0) == 0x23, "436 resets with A23 pulled high");
        write(0x4100, 0x44);
        require(run.cpu(0x8000) == 0x24 && run.ppu(0) == 0x24, "436 relocates SoC A23 to ROM A24");
        write(0x410d, 0xc0);
        require(run.nes.prg_banks()[0] == 2048, "436 GPIO output can pull A23 low");
        write(0x410f, 0x20);
        require(run.cpu(0x8000) == 0x24, "436 GPIO output drives A23 high");
    }
}

static void onebus_tk8007_audio() {
    auto image = make_rom({.mapper = 419, .chr_size = 0});
    boot(image, Bytes{0x4c, 0x00, 0xe1});
    Runner run(image.bytes);
    auto& cart = MapperBusTestAccess::cartridge(run.nes);
    const auto write = [&](auto a, auto v) { MapperBusTestAccess::write(run.nes, a, v); };
    write(0x410d, 0x30);
    const auto send = [&](std::uint8_t value) {
        write(0x410f, value >> 4);
        write(0x4016, 4);
        require(!(run.cpu(0x4017) & 8), "TK-8007 acknowledges high nibble");
        write(0x410f, value & 15);
        write(0x4016, 0);
        require(run.cpu(0x4017) & 8, "TK-8007 acknowledges low nibble");
    };
    send(0x03);
    send(0);
    send(0x10);
    send(0x06);
    require(run.cpu(0x4017) & 0x10, "TK-8007 has room for a frame");
    for (unsigned i = 0; i < 12 * 8; ++i) send(0x49);
    require(!(run.cpu(0x4017) & 0x10), "TK-8007 lowers ready when the queue is full");
    const auto state = run.save();
    run.cycles(1800);
    require(cart.audio() == 1.f / 255, "TK-8007 clocks and decodes a sample");
    run.restore(state);
    require(cart.audio() == 0, "TK-8007 restores a queued frame before playback");
    run.cycles(1800);
    require(cart.audio() == 1.f / 255, "TK-8007 playback is deterministic after restore");
    run.cycles(38000);
    require(!(run.cpu(0x4017) & 0x10), "TK-8007 full queue ends the refill command even after a slot frees");
    send(0x06);
    require(run.cpu(0x4017) & 0x10, "TK-8007 accepts a fresh refill command");
    for (unsigned i = 0; i < 8; ++i) send(0x49);
    require(!(run.cpu(0x4017) & 0x10), "TK-8007 next refill begins at the correct frame boundary");
    send(0x55);
    send(0xaa);
    require(cart.audio() == 0 && !(run.cpu(0x4017) & 0x10), "TK-8007 resets during a command");
}

int main(int argc, char** argv) {
    try {
        if (argc == 3 && std::string_view(argv[1]) == "--make-result-fixtures") {
            make_result_fixtures(argv[2]);
            return 0;
        }
        if (argc == 4 && std::string_view(argv[1]) == "blargg") {
            const std::string_view budget = argv[3];
            unsigned frames{};
            const auto [end, error] = std::from_chars(budget.data(), budget.data() + budget.size(), frames);
            require(error == std::errc{} && end == budget.data() + budget.size() && frames, "Invalid frame limit");
            std::ifstream in(argv[2], std::ios::binary);
            require(bool(in), "Could not open fixture ROM");
            const Bytes image((std::istreambuf_iterator<char>(in)), {});
            return blargg(image, frames);
        }
        require(argc == 1, "Usage: nespole-mapper-tests [blargg ROM MAX_FRAMES]");
        const std::pair<const char*, void (*)()> tests[]{
            {"OneBus SoC banking and IRQ modes", onebus_soc},
            {"256/419 native and compatibility wiring", onebus_wiring},
            {"256/419 encrypted opcode bus", onebus_opcodes},
            {"296 VT32 modes and encryption", vt32_mapper296},
            {"407.15 VT03 shared PRG/CHR RAM", vt03_mapper407},
            {"425 VT369 outer banking", vt369_mapper425},
            {"425.13 Cube Tech encrypted boot and outer banking", vt369_mapper425_cube_tech},
            {"426 VT369 GPIO serial ROM", vt369_mapper426},
            {"256 VT DMA and PPU HSync integration", onebus_dma_and_hsync},
            {"270/408/436 OneBus board wiring", onebus_board_overlays},
            {"419 TK-8007 ADPCM data and handshake", onebus_tk8007_audio},
            {"ROM builder", builder}, {"0 NROM", nrom}, {"1 MMC1", mmc1},
            {"287 BMC-411120-C", bmc_411120}, {"332 BMC-WS", bmc_ws}, {"414 9999999-in-1", bmc_9999999},
            {"51 11-in-1 Ball Games", ball_games}, {"53 Supervision 16-in-1", supervision},
            {"57 Super GK", super_gk}, {"62 Super 700-in-1", super_700},
            {"57 ABCARD partial latch writes", super_gk_partial_writes},
            {"107 Magic Dragon", magic_dragon}, {"117 Future Media", future_media},
            {"59 T3H53/D1038", reset_multicart_59},
            {"235 Golden Game", reset_multicart_235},
            {"343 I030", reset_multicart_343},
            {"381 KN-42", reset_multicart_381},
            {"439 YS2309", reset_multicart_439},
            {"470 INX_007T_V01", reset_multicart_470},
            {"326 Gryzor bootleg", gryzor_bootleg}, {"328 RT-01 weak bits", rt01_weak_bits},
            {"330 Sangokushi II bootleg", sangokushi_bootleg}, {"355 3D-BLOCK PIC", block3d_pic},
            {"355 3D-BLOCK requires its PIC program", block3d_pic_required},
            {"417.0 Fine Studio Batman", [] { fine_studio(0); }}, {"417.1 Fine Studio RoboCop", [] { fine_studio(1); }},
            {"476 Croaky Karaoke", croaky_karaoke}, {"Bootleg ASIC unsupported submappers", bootleg_asic_unsupported_submappers},
            {"156 Daou DIS23C01", daou_dis23c01}, {"515 Family Noraebang", family_noraebang},
            {"156 General's Son mirroring", generals_son_mirroring},
            {"Daou unsupported submappers", daou_unsupported_submappers},
            {"274/283/285/288/289/293 discrete outer latches", rcm_outer_latches},
            {"380.0 970630C", [] { outer_latch_380_435(380, 0); }},
            {"380.1 KN-35A", [] { outer_latch_380_435(380, 1); }},
            {"416 N-32 4-in-1", outer_latch_416},
            {"428 KB-46/FL-14A", outer_latch_428},
            {"434 S-009", outer_latch_434},
            {"435 F-1002", [] { outer_latch_380_435(435, 0); }},
            {"438 K-3071", outer_latch_438},
            {"519 UNL-EH8813A", eh8813a_outer_latch},
            {"541 LittleCom 160-in-1", littlecom_outer_latch},
            {"546 10-in-1 Tenchi wo Kurau", tenchi_outer_latch},
            {"LittleCom/EH8813A unsupported submappers", littlecom_unsupported_submappers},
            {"449/454/462/463 discrete outer latches", late_outer_latch},
            {"468 BlazePro", blazepro}, {"468 BlazePro FME-7 window", blazepro_fme7_window}, {"517 Kkachi", kkachi},
            {"468 BlazePro work RAM gates", blazepro_ram_gates},
            {"468 BlazePro SUROM work RAM", blazepro_surom_ram},
            {"468 BlazePro TxSROM mirroring", blazepro_txsrom},
            {"468 BlazePro VRC1/VRC7 PRG banks", blazepro_vrc_prg},
            {"280.0 K-3017", [] { bmc_280(0); }},
            {"280.1 235-in-1", [] { bmc_280(1); }},
            {"319 HP-898F/KD-7/9-E", hp898f},
            {"280/319 unsupported submappers", k3017_unsupported_submappers},
            {"6/8 Magic Card latch modes", magic_card_latches},
            {"6/12.1/17 Magic Card trainers", magic_card_trainers},
            {"12.1/17 Magic Card PRG and CHR RAM", magic_card_windows},
            {"14 SL-1632", sl1632}, {"116 SOMARI and SL-FC5-1", somari}, {"208 SL-37017 and 32 KiB MMC3", gouder37017},
            {"6/17 Magic Card IRQs and state", magic_card_irqs}, {"12.0 SL-5020B", sl5020b},
            {"1 SxROM", sxrom}, {"1 trainer", mmc1_trainer}, {"1.6 2ME", network_2me},
            {"2 UxROM", uxrom}, {"180 Nichibutsu UNROM", nichibutsu_180},
            {"3 CNROM", cnrom}, {"4 MMC3", mmc3}, {"4 MMC3 variants", mmc3_variants},
            {"29 RET-CUFROM", sealie}, {"30 UNROM 512 submappers", unrom512},
            {"111 GTROM and parallel MMC1", gtrom}, {"30/111 flash and NVRAM", homebrew_flash},
            {"406/451 Impact Soft MMC3 banking and IRQ", impact_soft_mmc3_banking},
            {"406/451 Impact Soft flash", impact_soft_flash}, {"471 Impact Soft IM1", impact_soft_im1},
            {"Impact Soft unsupported headers", impact_soft_invalid_headers},
            {"71 Camerica", [] { camamerica(0); }}, {"71 legacy Fire Hawk", legacy_fire_hawk_mirroring},
            {"71.1 Fire Hawk", [] { camamerica(1); }},
            {"71.1 Fire Hawk state", fire_hawk_state}, {"104 Golden Five", golden_five},
            {"232 Quattro", [] { quattro(0); }}, {"232.1 Aladdin", [] { quattro(1); }},
            {"4.1 MMC6 RAM", mmc6_ram}, {"4.1 MMC6 legacy state", mmc6_legacy_state},
            {"64/158 RAMBO-1 banking and CIRAM", rambo1_banking}, {"64 RAMBO-1 M2/A12 IRQ traces", rambo1_irq},
            {"64 RAMBO-1 raster IRQ in vblank", rambo1_raster},
            {"158 RAMBO-1 save-state trace", rambo1_state},
            {"4.1 MMC6 trainer", mmc6_trainer}, {"7 AxROM", axrom},
            {"5 MMC5 banking", mmc5_banking}, {"5 MMC5 video", mmc5_video}, {"5 MMC5 audio/state", mmc5_audio_state},
            {"5 MMC5 battery", mmc5_battery},
            {"9 MMC2", [] { latch_mapper(9); }}, {"10 MMC4", [] { latch_mapper(10); }}, {"66 GxROM", gxrom},
            {"67 Sunsoft-3", sunsoft3}, {"68 Sunsoft-4", sunsoft4}, {"68.1 option ROM", sunsoft4_child},
            {"89/93/184 Sunsoft-1/2", sunsoft_discrete},
            {"122 JY043", jy043}, {"122 obsolete Sunsoft-1 headers", jy043_legacy_collision},
            {"11 Color Dreams", color_dreams}, {"34 NINA-001/BNROM", mapper34},
            {"144 AGCI 50282", agci_50282},
            {"38 PCI556", pci556}, {"46 Rumble Station", rumble_station},
            {"79 NINA-03/06", [] { nina03(79); }}, {"113 HES NTD-8", [] { nina03(113); }},
            {"146 Sachen 3015", [] { nina03(146); }}, {"234 AVE Maxi 15", maxi15},
            {"487.0 AVE NINA-08", [] { nina08(0); }}, {"487.1 AVE NINA-08 prototype", [] { nina08(1); }},
            {"493 AVE Maxivision prototype", maxivision_prototype},
            {"13 CPROM", cprom}, {"94 UN1ROM", un1rom}, {"185 protected CNROM", protected_cnrom},
            {"70 Bandai", [] { bandai_bank_latch(70); }}, {"70 legacy Bandai", [] { bandai_bank_latch(70, true); }},
            {"96 Oeka banking", oeka_banking}, {"96 Oeka tablet", oeka_tablet},
            {"162 FS304", [] { waixing_pattern_latch(162); }}, {"163 FC-001", [] { waixing_pattern_latch(163); }},
            {"164 PEC-9588", [] { waixing_pattern_latch(164); }}, {"164 93C66", pec9588_eeprom},
            {"177 Hengge Dianzi / Nikita", hengge_dianzi},
            {"257.0 auto Russian PEC-586", [] { dongda_educational(257, 0); }},
            {"257.0 auto Chinese PEC-586", [] { dongda_educational(257, 0, true); }},
            {"257.1 Russian PEC-586", [] { dongda_educational(257, 1); }},
            {"257.2 Chinese PEC-586", [] { dongda_educational(257, 2, true); }},
            {"329 Keyboard Transformer", keyboard_transformer},
            {"371 Spanish PEC-586", [] { dongda_educational(371, 0); }},
            {"440 Sonic REC-9388", [] { dongda_educational(440, 0); }},
            {"440 Sonic REC-9388 96 KiB PRG", sonic_rec9388_96k},
            {"442 Golden Key", golden_key},
            {"178 FS305", [] { waixing_fs305_banking(178); }}, {"178 peripherals", waixing_fs305_peripherals},
            {"551 Jncota", [] { waixing_fs305_banking(551); }},
            {"152 Bandai", [] { bandai_bank_latch(152); }}, {"188 Karaoke Studio", karaoke_studio},
            {"Bandai layouts", bandai_layouts},
            {"561/562 Doctor banking", game_doctor_banking}, {"561/562 Doctor IRQ", game_doctor_irq},
            {"561/562 Doctor short PRG", game_doctor_short_dump},
            {"561/562 Doctor partial PRG", game_doctor_non_power_of_two_prg},
            {"561/562 Doctor trainer", game_doctor_trainer},
            {"561/562 Doctor legacy trainer", game_doctor_legacy_trainer},
            {"561/562 Doctor battery trainer", game_doctor_battery_trainer},
            {"561/562 Doctor boot frame IRQ", game_doctor_frame_irq},
            {"Nintendo discrete registry", discrete_registry},
            {"32 G-101", g101}, {"65 H3001", h3001}, {"77 LROG017", lrog017},
            {"78 Cosmo Carrier and Holy Diver", mapper78}, {"97 TAM-S1", tam_s1},
            {"Homebrew mapper registry", homebrew_registry},
            {"28 Action 53", action53}, {"31 NSF cart", nsf_cart},
            {"218 Magic Floor", magic_floor}, {"324 Farid UNROM", farid_unrom},
            {"15 K-1029 / K-1030P", k1029_multicart},
            {"15 mapper hack RAM compatibility", mapper15_hack_ram},
            {"169 ambiguous mapper rejection", ambiguous_mapper169},
            {"54 Novel Diamond", novel_diamond}, {"58 NROM/CNROM multicart", mapper58},
            {"128 Super HiK", super_hik_128}, {"200.0 NROM-128 multicart", [] { mapper200(0); }},
            {"200.1 NROM-128 multicart", [] { mapper200(1); }},
            {"323 Farid SLROM", farid_slrom}, {"342 COOLGIRL", coolgirl},
            {"342 COOLGIRL MMC5 scanline", coolgirl_mmc5_scanline}, {"399 BATMAP-000", batmap},
            {"40 NTDEC 2722/2752", ntdec_2722_2752},
            {"354 FAM250 / SCHI-24", fam250_354}, {"368 Yung-08", yung08_368}, {"402 J-2282", j2282_402},
            {"415 0353", lucky_rabbit_415}, {"538 60-1064-16L", exciting_soccer_538}, {"42 FDS conversion", fds_port_42},
            {"42.2 Kaiser KS-018 and legacy detection", ks_018},
            {"43 TONY-I / YS-612", tony_i_ys_612}, {"50 N-32", n_32}, {"55 MaLee2", malee2},
            {"539 Kid Icarus FDS conversion", kid_icarus_fds_conversion},
            {"FDS port M2 IRQ and state", fds_port_irq},
            {"125 Whirlwind Manu LH32", whirlwind_lh32},
            {"522 Whirlwind Manu LH10", whirlwind_lh10},
            {"535 Whirlwind Manu LH53", whirlwind_lh53},
            {"99 VS Unisystem", vs_unisystem}, {"99 VS Unisystem layouts", vs_unisystem_layouts},
            {"105 NES-EVENT", nes_event}, {"155 MMC1A", mmc1a},
            {"24 VRC6a", [] { vrc6(24); }}, {"26 VRC6b", [] { vrc6(26); }},
            {"85 VRC7", vrc7}, {"85 VRC7 audio resampling", vrc7_audio_resampling},
            {"VRC2/VRC4 address pins and banking", vrc_addressing}, {"27 CC-21", cc21}, {"VRC2/VRC4 RAM", vrc_ram},
            {"183 Shui Guan Pipe", shui_guan_pipe}, {"222 CTC-31", ctc31}, {"382 830928C", bmc830928c},
            {"384 L1A16", l1a16}, {"520 Datach 2-in-1", datach_multicart}, {"527 UNL-AX-40G", ax40g},
            {"VRC4 legacy WRAM", vrc_legacy_ram},
            {"VRC2 legacy Microwire", vrc_legacy_microwire},
            {"VRC2/VRC4 legacy mirroring", vrc_legacy_mirroring},
            {"VRC4 IRQ cycle mode", [] { vrc_irq(true); }}, {"VRC4 IRQ scanline mode", [] { vrc_irq(false); }},
            {"266 City Fighter IV banking, IRQ and DAC", city_fighter},
            {"284 Drip readback, FIFO, IRQ and extended attributes", drip_game},
            {"284 Drip IRQ reload cycle", drip_irq_cycles},
            {"75 VRC1", vrc1}, {"75/151 VS System VRC1", vrc1_vs_system},
            {"73 VRC3", vrc3}, {"73 VRC3 IRQ 16-bit", [] { vrc3_irq(false); }},
            {"73 VRC3 IRQ 8-bit", [] { vrc3_irq(true); }},
            {"33/48 Taito banking", taito_banking}, {"33/48 Taito IRQ", taito_irq},
            {"80/82/207/552 Taito X1 banking", taito_x1_banking}, {"80/82/207/552 Taito X1 RAM", taito_x1_ram},
            {"83/264 Cony and Yoko", cony}, {"91 J.Y./Super Fighter III", super_fighter},
            {"83 legacy board detection", cony_legacy},
            {"114/215 Sugar Softec", sugar_softec},
            {"190 Zemina Magic Kid GooGoo", zemina},
            {"37 MMC3 multicart", [] { mmc3_multicart(37); }}, {"47 MMC3 multicart", [] { mmc3_multicart(47); }},
            {"106 890418 banking and IRQ", mapper106}, {"123 H2288", h2288}, {"126 TEC9719", tec9719},
            {"422 ING003C", ing003c_422}, {"430 831031C / T-308", t308_430}, {"441 841026C / 850335C", multicart_441},
            {"445 DG574B", dg574b_445}, {"447 KL-06 VRC4", kl06_447}, {"534 ING-022", ing022_534},
            {"422/430/441/445/447 synthetic menu boots", later_outer_multicart_boots},
            {"134 T4A54A", t4a54a}, {"165 MMC3 CHR latch", mmc3_chr_latch},
            {"Pirate MMC3 IRQ and registry", pirate_mmc3_irq_and_registry},
            {"182 YH-001", pirate_mmc3_182}, {"187 A98402", pirate_mmc3_187},
            {"196.0 MRCM legacy", [] { pirate_mmc3_196(0); }},
            {"196.1 MRCM A1", [] { pirate_mmc3_196(1); }},
            {"196.2 MRCM A2", [] { pirate_mmc3_196(2); }},
            {"196.3 MRCM NROM", [] { pirate_mmc3_196(3); }},
            {"238 Sakano MMC3", pirate_mmc3_238}, {"250 Nitra", pirate_mmc3_250},
            {"Pirate MMC3 iNES registration and IRQ qualification", pirate_mmc3_registry_and_irq},
            {"Pirate MMC3 cold boot selections", pirate_mmc3_cold_boots},
            {"115 Kasheng banking and solder pads", kasheng115}, {"121 Kasheng protection", kasheng121},
            {"197.0 Kasheng", [] { kasheng197(0); }}, {"197.1 Kasheng", [] { kasheng197(1); }},
            {"197.2 Kasheng", [] { kasheng197(2); }}, {"197.3 Kasheng", [] { kasheng197(3); }},
            {"197 legacy iNES", [] { kasheng197(0, RomFormat::INes); }},
            {"219 Kasheng scrambled registers", kasheng219}, {"219 Kasheng state", kasheng_state},
            {"291 Kasheng 2-in-1", kasheng291}, {"420 Kasheng A971210", kasheng420},
            {"459 Kasheng VQ-168", kasheng459},
            {"254 Pikachu Y2K WRAM XOR", pirate_mmc3_254}, {"258 UNL-158B", pirate_mmc3_258},
            {"259 BMC-F-15", pirate_mmc3_259}, {"260 BMC-HPxx", pirate_mmc3_260},
            {"263 UNL-KOF97", pirate_mmc3_263}, {"Pirate MMC3 IRQs", pirate_mmc3_irq},
            {"Kasheng MMC3 IRQ and registry", kasheng_mmc3_irq_and_registry},
            {"118 TxSROM", txsrom}, {"119 TQROM", tqrom},
            {"74 Waixing mixed CHR", [] { waixing_mixed_chr(74); }},
            {"191 Xianfeng mixed CHR", [] { waixing_mixed_chr(191); }},
            {"191.1 Xianfeng multicart", waixing_191_multicart},
            {"192 Waixing FS308", [] { waixing_mixed_chr(192); }},
            {"194 Waixing FS30x", [] { waixing_mixed_chr(194); }},
            {"195 Waixing FS303", [] { waixing_fs303(195); }}, {"245 Waixing F003", waixing_f003},
            {"195 legacy God Slayer WRAM", waixing_fs303_legacy_wram},
            {"195 patched Captain Tsubasa II CHR", waixing_fs303_patched_tsubasa},
            {"536 Waixing FS303", [] { waixing_fs303(536); }}, {"537 Waixing FS303", [] { waixing_fs303(537); }},
            {"544 Waixing FS306", waixing_fs306},
            {"198 TNROM-640", [] { waixing_tnrom(198); }}, {"199 Waixing FS309", [] { waixing_tnrom(199); }},
            {"176 8025", [] { waixing_8025(0); }}, {"176.1 FK23C", [] { waixing_8025(1); }},
            {"176 legacy FK23C detection", waixing_8025_legacy_fk23c},
            {"176.2 FS005", [] { waixing_8025(2); }}, {"176.3 JX9003B", [] { waixing_8025(3); }},
            {"176.4 GameStar", [] { waixing_8025(4); }}, {"176.5 HST-162", [] { waixing_8025(5); }},
            {"523 Jncota KT-xxx", jncota_523},
            {"242 Waixing latch / ET-113", waixing_latch_242},
            {"286 Benshieng BMC-BS-5", benshieng_bs5_286},
            {"301 GG1 / BMC-8157", bmc_8157_301},
            {"558 Yancheng YC-03-09 / Waixing", yancheng_558},
            {"44 Super Big 7-in-1", super_big_7}, {"45 GA23C", ga23c}, {"49 Super HiK 4-in-1", hik_4},
            {"396 UNROM outer latch variants", jy_latch_boards}, {"398 VRC4/GNROM board", jy_vrc4_board},
            {"404 MMC1 outer latch", jy_mmc1_board}, {"410 GA23C with switchable CHR RAM", jy_ga23c_board},
            {"269 Games Xplosion", games_xplosion_269}, {"292 Dragon Fighter", dragon_fighter_292},
            {"366 GN-45", gn45_366}, {"367 address-latched 7-in-1", address_multicart_367},
            {"370 F600", f600_370}, {"372 SFC-12", [] { sfc_outer_372_373(372); }},
            {"373 SFC-13", [] { sfc_outer_372_373(373); }},
            {"374 Reset-based SLROM multicart", reset_slrom_374},
            {"356 JY-208", jy208_356}, {"377 JY-111", jy111_377},
            {"J.Y. PCB synthetic title transitions", jy_pcb_title_boots},
            {"366/367/370/372/373 synthetic title transitions", mmc3_outer_title_boots},
            {"294 63-1601", unrom_294}, {"315 BMC-830134C", bmc_830134c_315}, {"321 BMC-820310-C", bmc_820310c_321},
            {"339 BMC-K-3006", bmc_k3006_339}, {"344 BMC-GN-26", bmc_gn26_344}, {"345 BMC-L6IN1", bmc_l6in1_345},
            {"348 BMC-830118C", bmc_830118c_348}, {"353 81-03-05-C", bmc_810305c_353},
            {"457 810431C", bmc_810431c_457}, {"458 K-3102", [] { k3102_458(0); }},
            {"458.1 GN-23", [] { k3102_458(1); }}, {"460 FC-29-40 / K-3101", k3101_460},
            {"467 47-2", bmc_47_2_467}, {"473 KJ01A-18", kj01a18_473},
            {"472 Hengge FK-206 JG", hengge_fk206_jg},
            {"K-3102/810431C mapper registration", [] {
                 for (unsigned id : {457u, 458u, 460u, 467u, 473u}) {
                     require(nespole::nes::find_mapper({id, 0}) && !nespole::nes::find_mapper({id, 2}) &&
                             bool(nespole::nes::find_mapper({id, 1})) == (id == 458u),
                             "K-3102 multicarts register only their assigned submappers");
                 }
             }},
            {"Games Xplosion/BMC outer mapper registration", [] {
                 for (unsigned id : {269u, 292u, 294u, 315u, 321u}) {
                     require(nespole::nes::find_mapper({id, 0}) && !nespole::nes::find_mapper({id, 1}),
                             "Outer multicart registrations use only the assigned submapper");
                 }
             }},
            {"391 BS-110", bs110_391}, {"392 00202650", pcb00202650_392}, {"393 820720C", bmc820720c_393},
            {"479 CoolX-Lite", coolx_lite_479}, {"516 Brilliant Com Cocoma Pack", brillante_516},
            {"545 ST-80", st80_545},
            {"267 JY-119", jy119_267}, {"351 Techline XB", techline_xb_351}, {"361 YY841101C", yy841101c_361},
            {"364 JY830832C", jy830832c_364}, {"376 YY841155C", yy841155c_376},
            {"JY outer latch mapper registration", [] {
                 for (unsigned id : {267u, 351u, 361u, 364u, 376u}) {
                     require(nespole::nes::find_mapper({id, 0}) && !nespole::nes::find_mapper({id, 1}),
                             "JY outer latch registrations use only the assigned submapper");
                 }
             }},
            {"383 YY840708C", yy840708c_383}, {"411 A88S-1", a88s1_411}, {"556 JY-215", jy215_556},
            {"401 KC885", kc885_401}, {"412 Henggedianzi MMC3 + NROM", henggedianzi_412},
            {"BS-110/KC885 mapper registration", [] {
                 for (unsigned id : {391u, 392u, 393u, 401u, 412u}) {
                     require(nespole::nes::find_mapper({id, 0}) && !nespole::nes::find_mapper({id, 1}),
                             "BS-110 multicart registrations use only the assigned submapper");
                 }
             }},
            {"322 BMC-K-3033", k3033_322}, {"325 UNL-MALISB", mali_splash_bomb_325},
            {"327 BMC-10-24-C-A1", bmc_10_24_c_a1_327}, {"333 New Star Super 8-in-1", new_star_8_in_1_333},
            {"334 5/20-in-1 1993 Copyright", copyright_multicart_334},
            {"K-3033/NewStar mapper registration", [] {
                 for (unsigned id : {322u, 325u, 327u, 333u, 334u}) {
                     require(nespole::nes::find_mapper({id, 0}) && !nespole::nes::find_mapper({id, 1}),
                             "K-3033 registrations use only the assigned submapper");
                 }
             }},
            {"52 Realtec 8213", realtec_8213}, {"205 JC-016-2", jc016}, {"313 Reset-TxROM", reset_txrom},
            {"394 Realtec HSK007", realtec_hsk007}, {"395 Realtec 8210", realtec_8210},
            {"394/395 Realtec synthetic title boots", realtec_menu_boots},
            {"432 Realtec MMC3 variants", realtec_432},
            {"432 AX5202P IRQ", [] { realtec_ax5202p_irq(432, 4); }},
            {"433 Realtec NC-20MB", realtec_433},
            {"443 NC3000M", [] { realtec_address_latch(443); }},
            {"443 AX5202P IRQ", [] { realtec_ax5202p_irq(443, 0); }},
            {"444 NC7000M/NC8000M", [] { realtec_address_latch(444); }},
            {"444 AX5202P IRQ", [] { realtec_ax5202p_irq(444, 7); }},
            {"452 RCM DS-9-27/DS-9-16", rcm_452},
            {"453 Realtec 8042", realtec_453}, {"456 Realtec K6C3001A", realtec_456},
            {"456 AX5202P IRQ", [] { realtec_ax5202p_irq(456, 0); }},
            {"18 SS88006", ss88006},
            {"72 JF-17", [] { jaleco_edge_latches(72); }},
            {"86 JF-13", [] { jaleco_discrete(86); }},
            {"87 J87", [] { jaleco_discrete(87); }},
            {"92 JF-19", [] { jaleco_edge_latches(92); }},
            {"140 JF-11/JF-14", [] { jaleco_discrete(140); }},
            {"18 speech", [] { jaleco_adpcm(18); }}, {"72 speech", [] { jaleco_adpcm(72); }},
            {"86 speech", [] { jaleco_adpcm(86); }}, {"92 speech", [] { jaleco_adpcm(92); }},
            {"86.1 speech and state", jaleco_sample_state},
            {"76 Namcot 3446", [] { namco108(76); }}, {"88 Namco CHR A16", [] { namco108(88); }},
            {"95 Namcot 3425", [] { namco108(95); }}, {"154 Namcot 3453", [] { namco108(154); }},
            {"206 DxROM", [] { namco108(206); }}, {"206.1 Namco unbanked PRG", [] { namco108(206, 1); }},
            {"Namco 108 wiring", namco108_wiring}, {"Namco 108 oversized ROMs", namco108_oversized_roms},
            {"210 Namco 175/340", namco175_340},
            {"252 Waixing VRC4", [] { waixing_vrc4(252); }}, {"253 Waixing VRC4", [] { waixing_vrc4(253); }},
            {"362 J.Y. 830506C", super_hik}, {"529 YY0807/J-2148/T-230", t230},
            {"530 UNL-AX5705", ax5705}, {"542 Mao Zedong's Birthday VRC4", mao_vrc4},
            {"103 Doki Doki Panic", doki_doki_panic}, {"103 Doki Doki Panic trainer", doki_doki_panic_trainer},
            {"108 Whirlwind Manu FDS variants", mapper108},
            {"120 LH15", lh15}, {"304 Whirlwind Manu 09-034A", whirlwind_09034a},
            {"309 LH51", lh51}, {"418 LH42", lh42}, {"548 CTC-15", ctc15},
            {"56 Kaiser SMB3", kaiser_smb3}, {"175 Kaiser 15-in-1", kaiser_15_in_1},
            {"312 Kaiser KS7013B", kaiser_ks7013b}, {"525 Kaiser KS7021A", kaiser_ks7021a},
            {"142 Kaiser KS7032", ks7032}, {"302 Kaiser KS7057", ks7057}, {"303 Kaiser KS7017", ks7017},
            {"305 Kaiser KS7031", ks7031}, {"306 Kaiser KS7016", ks7016}, {"307 Kaiser KS7037", ks7037},
            {"346 Kaiser KS7012", ks7012}, {"347 Kaiser KS7030", ks7030}, {"549 Kaiser KS7016B", ks7016b},
            {"554 Kaiser KS7010", ks7010}, {"557 NTDEC 2718", ntdec2718},
            {"138/139/141 Sachen 8259A/B/C", sachen_8259_abc},
            {"137 Sachen 8259D", sachen_8259_d},
            {"133 Sachen 72008", [] { sachen_discrete(133); }},
            {"136 Sachen 3011", [] { sachen_jv001(136); }},
            {"143 Sachen TCA-01", sachen_protection},
            {"145 Sachen 72007", [] { sachen_discrete(145); }},
            {"147 Sachen 3018 JV001", [] { sachen_jv001(147); }},
            {"147 Sachen 3018 discrete latch", sachen_3018_discrete},
            {"148 Sachen SA-008-A/Tengen 800008", [] { sachen_high_latch(148); }},
            {"149 Sachen SA-0036", [] { sachen_high_latch(149); }},
            {"150 Sachen SA-015/SA-630", [] { sachen_74ls374n(150, 0x10000); }},
            {"150 Honey Peach misfiled CHR", [] { sachen_74ls374n(150, 0x20000); }},
            {"168 Racermate", racermate},
            {"243 Sachen SA-020A", [] { sachen_74ls374n(243, 0x20000); }},
            {"262 Sachen Street Heroes", sachen_street_heroes},
            {"403 Sachen 89433", sachen_89433},
            {"512 Sachen Zhongguo Daheng", sachen_zhongguo_daheng},
            {"513 Sachen SA-9602B", sachen_sa9602b},
            {"533 Sachen 3014", sachen_3014},
            {"553 Sachen 3013", sachen_3013},
            {"224/268 AA6023 outer registers and banking", aa6023_banking},
            {"268 AA6023 CHR variants", aa6023_chr_wiring},
            {"268 AA6023 mega-UNROM PRG banking", aa6023_mega_unrom},
            {"446 SMD172B supervisor and FPGA modes", smd172b_banking},
            {"446 SMD172B SUROM PRG halves", smd172b_surom},
            {"446 SMD172B mapper 189 PRG banks", smd172b_mapper189},
            {"60 Reset-based NROM-128", [] { reset_nrom(60, 4, true); }},
            {"230 CTC-43A Contra multicart", contra_multicart},
            {"233 42-in-1 Reset Switch", reset_42_in_1},
            {"236 Realtec CHR-ROM", [] { realtec_multicart(236); }},
            {"236 Realtec 8106 CHR-RAM", realtec_8106},
            {"226 42/63/76-in-1", mapper226},
            {"227.0 FW-01", [] { mapper227(0); }},
            {"227.0 batteryless CHR-RAM protection", mapper227_batteryless_chr_protection},
            {"227.1 810449-C-A1 with solder pads", [] { mapper227(1); }},
            {"227.2 810449-C-A1 fixed outer bank", [] { mapper227(2); }},
            {"228 Active Enterprises Action 52", [] { mapper228(true); }},
            {"228 Active Enterprises Cheetahmen II", [] { mapper228(false); }},
            {"237 Teletubbies 420-in-1", mapper237},
            {"255 110-in-1", mapper255},
            {"261 810544-C-A1 / NTDEC 2746", mapper261},
            {"265 T-262", mapper265},
            {"352 Reset-based NROM-256", [] { reset_nrom(352, 3, false); }},
            {"390 Realtec 8031 alias", [] { realtec_multicart(390); }},
            {"124 Super Game Mega Type III", super_game_mega},
            {"124 Super Game Mega Type III supervisor RAM", super_game_mega_supervisor_ram},
            {"127 Double Dragon II pirate", double_dragon_ii_pirate},
            {"170 Shiko Game Syu", shiko_game_syu},
            {"186 Fukutake StudyBox BIOS", studybox_bios},
            {"202/203 address/data-latch multicarts", multicart_202_203},
            {"Synthetic latch mapper boots", own_latch_boots},
            {"201/217 address-latch multicarts", address_latch_201_217},
            {"300 Golden 190-in-1", outer_latch_300}, {"310 K-1053", outer_latch_310},
            {"314 PB011003-3x1", outer_latch_314}, {"320 Super HiK A-030", outer_latch_320},
            {"331 NS03", outer_latch_331}, {"335 CTC-09", outer_latch_335},
            {"204 64-in-1 address latch", address_latch_204},
            {"212 Super HiK 300-in-1", address_latch_212},
            {"214 Super Gun 20-in-1", address_latch_214},
            {"225 ET-4310/K-1010", address_latch_225},
            {"336 BMC-K-3046", bmc_outer_latch_336},
            {"337 BMC-CTC-12IN1", bmc_outer_latch_337},
            {"338 BMC-SA005-A", bmc_outer_latch_338},
            {"340 BMC-K-3036", bmc_outer_latch_340},
            {"341 BMC-TJ-03", bmc_outer_latch_341},
            {"349 BMC-G-146", bmc_outer_latch_349},
            {"350 BMC-891227 outer and inner bank modes", game_card_350},
            {"359 BMC-SB-5013 banking, mirroring and IRQs", sb5013_359},
            {"369 BMC-N49C-300 five modes and IRQs", n49c300_369},
            {"375 address/data latch and lock", outer_latch_375},
            {"378 AxROM/UNROM modes", outer_latch_378},
            {"379 35BH-1 PRG/CHR bank latch", outer_latch_379},
            {"216 RCM GS-2015 / Bonza", discrete_latch_216},
            {"229 BMC 31-in-1", discrete_latch_229},
            {"231 20-in-1 address latch", discrete_latch_231},
            {"272 Akumajo Special bootleg", vrc2_bootleg_272},
            {"273 Gremlins 2 bootleg", vrc2_bootleg_273},
            {"450 YY841157C", jy_yy841157c_450}, {"550 JY820845C", jy820845c_550},
            {"277 BMC-09-078 / BMC-DS-201", discrete_latch_277},
            {"495 N-46 read-triggered CHR and mirroring", n46_495},
            {"521 DREAMTECH01 two-chip PRG banking", dreamtech_521},
            {"524 BTL-900218 VRC2 and periodic IRQ", axe_of_fight_524},
            {"308 TH2131-1 VRC2 and M2 divider", pirate_timer_308},
            {"448 830768C VRC4 IRQ and discrete banking", pirate_timer_448},
            {"526 BJ-56 free-running M2 IRQ", pirate_timer_526},
            {"528 831128C mixed-size multicart and VRC IRQ", pirate_timer_528},
            {"532 CHINA_ER_SAN2 N163 mapping", china_er_san2_532},
            {"540 UNL-82112C CHR RAM banking", super_boy_540},
            {"Dreamtech/BTL exact mapper identities", dreamtech_mapper_identity},
            {"166 Subor legacy PRG wiring", [] { subor_learning_machine(166); }},
            {"167 Subor Learning Machine IV", [] { subor_learning_machine(167); }},
            {"481 Subor 045N", subor_045n},
            {"497 Subor LOGO", subor_logo},
            {"514 Subor Karaoke", [] { subor_split_chr(514); }},
            {"518 Subor V and Dance 2000", [] { subor_split_chr(518); }},
            {"518 Subor secondary RAM and expansion registers", subor_educational_memory},
            {"Subor exact mapper identities", subor_mapper_identity},
            {"240 C&E PCB decode and WRAM", cne_240},
            {"240 C&E PCB decode with patched ROM", cne_240_patched},
            {"244 C&E Decathlon bank permutations", cne_244},
            {"246 C&E G0151-1 banking, vector override and NVRAM", cne_246},
            {"357 Bit Corp 4-in-1 (4602)", bitcorp_357},
            {"360 Bit Corp 31-in-1 (3150)", bitcorp_360},
            {"429.0 Milowork FCFC1", milowork_429_fcfc1},
            {"429.1 Milowork FCFC1 DIY", milowork_429_diy},
            {"429.2 810831 PCB", milowork_429_810831},
            {"429 Milowork exact mapper identities", milowork_429_identity},
            {"461 CM-9309 6-in-1 MMC1/NROM-128", cm9309_461},
            {"543 CH-501 5-in-1 serial outer MMC1", ch501_543},
            {"461/543 exact mapper identities", pirate_mmc1_outer_identity},
        };
        for (const auto& [name, test] : tests) {
            std::cout << name << '\n';
            test();
        }
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
