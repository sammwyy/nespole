#include "mapper_harness.hpp"
#include "nes/mapper_registry.hpp"

#include <algorithm>
#include <array>
#include <iostream>

namespace {
using namespace mapper_test;
using namespace nespole::nes;

struct Board : Cartridge {
    explicit Board(const RomImage& image) {
        std::string error;
        const auto loaded = load(image.bytes, error);
        require(loaded, error);
    }

    void write(std::uint16_t address, std::uint8_t value) { write_cpu(address, value, cycle += 2); }
    void serial(std::uint16_t address, unsigned value) {
        for (unsigned bit = 0; bit < 5; ++bit) write(address, (value >> bit) & 1);
    }

    std::uint64_t cycle{};
};

void mapper241() {
    for (auto format : {RomFormat::INes, RomFormat::Nes2}) {
        const auto image = make_rom({.mapper = 241, .prg_size = 0x80000, .chr_size = 0,
                                     .format = format, .flags = 3,
                                     .prg_ram = format == RomFormat::Nes2 ? 0x70u : 0u});
        Board cart(image);
        require(cart.peek_cpu(0x8000).value == 0 && cart.nametable(0x2400) == 0x400,
                "241 powers up in bank zero with hardwired header mirroring");
        cart.write(0x6000, 0x12);
        cart.write(0x7fff, 0x34);
        cart.write_chr(0x1fff, 0x56);
        cart.write(0x8000, 0x83);
        require(cart.peek_cpu(0x8000).value == 12 && cart.peek_cpu(0xc000).value == 14 &&
                cart.peek_cpu(0x6000).value == 0x12 && cart.peek_cpu(0x7fff).value == 0x34 &&
                cart.read_chr(0x1fff) == 0x56,
                "241 has conflict-free 32 KiB banks, fixed CHR RAM and 8 KiB WRAM");
        cart.write(0x4800, 0);
        require(cart.peek_cpu(0x8000).value == 12 && cart.peek_cpu(0x4800).mask == 0,
                "241 PRG latch does not decode expansion writes or drive readback");
        cart.reset();
        require(cart.peek_cpu(0x8000).value == 0 && cart.peek_cpu(0x6000).value == 0x12,
                "241 resets its latch without clearing WRAM");
        cart.write(0x8000, 3);
        cart.power();
        require(cart.peek_cpu(0x8000).value == 0 && cart.peek_cpu(0x6000).value == 0x12,
                "241 power-on resets the latch but keeps battery-backed RAM");
    }

    Board no_wram(make_rom({.mapper = 241, .chr_size = 0}));
    require(no_wram.peek_cpu(0x6000).mask == 0 && no_wram.peek_cpu(0x5000).mask == 0,
            "241 NES 2.0 boards without WRAM or speech leave those addresses open");

    Board educational(make_rom({.mapper = 241, .submapper = 1, .chr_size = 0, .prg_ram = 7}));
    const auto read_pattern = [&](std::uint16_t address) {
        return educational.read_ppu({address, PpuBusPhase::Read, PpuFetch::BackgroundPattern, 0, 0, 0}, {});
    };
    educational.write_chr(0x0000, 0xc0);
    educational.write_chr(0x1000, 0x45);
    educational.write_chr(0x1008, 0x67);
    educational.write(0x8000, 0x40);
    read_pattern(0x2201);
    require(read_pattern(0x0000) == 0x45 && educational.read_chr(0) == 0xc0,
            "241.1 latched nametable A9 selects a CHR plane only for strobed reads");
    educational.write(0x8000, 0x80);
    require(read_pattern(0x0000) == 0x67, "241.1 also latches A0 as CHR A3 in 1bpp mode");
    require(educational.read_cpu(0x5123).resolve(0xa5) == 0xe5, "241.1 LPC drives only ready bit D6");
    for (int i = 0; i < 32; ++i) educational.write(0x5fff, 0x50);
    require(educational.peek_cpu(0x5000).resolve(0xe5) == 0xa5, "241.1 LPC FIFO can be filled");
    educational.write(0x5000, 0x00);
    require(educational.peek_cpu(0x5000).value == 0x40, "241.1 LPC reset clears the FIFO");
    for (int i = 0; i < 32; ++i) educational.write(0x5000, 0x50);
    constexpr std::uint64_t cpu_hz = 1789773, sample_hz = 768000 / 80;
    const auto sample_cycle = [](std::uint64_t sample) { return (sample * cpu_hz + sample_hz - 1) / sample_hz; };
    std::uint64_t cycle{};
    const auto advance = [&](std::uint64_t end) {
        while (cycle < end) educational.clock_m2(++cycle);
    };
    for (auto sample : {1u, 201u}) {
        advance(sample_cycle(sample) - 1);
        require(!educational.peek_cpu(0x5000).value, "241.1 LPC keeps the FIFO full before the sample boundary");
        advance(sample_cycle(sample));
        require(educational.peek_cpu(0x5000).value == 0x40, "241.1 LPC consumes a frame at the 9.6 kHz sample rate");
        educational.write(0x5000, 0x50);
    }
}

void mapper271() {
    auto image = make_rom({.mapper = 271, .prg_size = 0x20000, .chr_size = 0x20000, .flags = 1});
    image.prg()[0x123] = 0x25;
    Board cart(image);
    require(cart.peek_cpu(0x8000).value == 0 && cart.read_chr(0) == 0 && cart.nametable(0x2400) == 0,
            "271 powers on in bank zero with horizontal mirroring");
    cart.write(0x8123, 0xff);
    require(cart.peek_cpu(0x8000).value == 8 && cart.read_chr(0) == 40 && cart.nametable(0x2400) == 0x400,
            "271 uses the old ROM byte in bus conflicts, with D5 setting mirroring");
    cart.write_chr(0, 0xab);
    require(cart.read_chr(0) == 40 && cart.peek_cpu(0x6000).mask == 0,
            "271 CHR ROM is read-only and the board has no WRAM");
    cart.reset();
    require(cart.peek_cpu(0x8000).value == 8, "271 retains its latch on warm reset");
    cart.power();
    require(cart.peek_cpu(0x8000).value == 0, "271 clears its latch at power-on");
}

void mapper297() {
    const auto image = make_rom({.mapper = 297, .prg_size = 0x40000, .chr_size = 0x40000});
    Board cart(image);
    require(cart.peek_cpu(0x8000).value == 0 && cart.peek_cpu(0xc000).value == 6,
            "297 starts in Mapper 70 mode in the first 64 KiB PRG half");
    cart.write(0x4020, 1);
    cart.write(0x6000, 1);
    require(cart.peek_cpu(0xc000).value == 6, "297 ignores writes outside its expansion decode");
    cart.write(0x5f21, 0xfe);
    require(cart.peek_cpu(0x8000).value == 8 && cart.peek_cpu(0xc000).value == 14 &&
            cart.peek_cpu(0x4120).mask == 0 && cart.peek_cpu(0x6000).mask == 0,
            "297 decodes $E100, uses D1 for PRG A16 and has no readback or WRAM");
    cart.write(0xc123, 0x3f);
    require(cart.peek_cpu(0x8000).value == 14 && cart.read_chr(0) == 120,
            "297 discrete mode banks 16 KiB PRG and 8 KiB CHR without bus conflicts");
    cart.write(0x4120, 0x21);
    require(cart.peek_cpu(0x8000).value == 16 && cart.peek_cpu(0xc000).value == 30 &&
            cart.read_chr(0) == 128, "297 MMC1 mode uses the upper halves of PRG and CHR");
    cart.serial(0x8000, 0x1c);
    cart.serial(0xa000, 0x11);
    cart.serial(0xc000, 0x1e);
    cart.serial(0xe000, 0x0d);
    require(cart.peek_cpu(0x8000).value == 26 && cart.peek_cpu(0xc000).value == 30 &&
            cart.read_chr(0) == 196 && cart.read_chr(0x1000) == 248 &&
            cart.nametable(0x2400) == 0x400 && cart.nametable(0x2800) == 0,
            "297 MMC1 banks 16 KiB PRG and split 4 KiB CHR but cannot change vertical mirroring");
    cart.write(0x4120, 2);
    require(cart.peek_cpu(0x8000).value == 14 && cart.read_chr(0) == 120,
            "297 mode switching preserves the independently clocked discrete latch");
    cart.write(0x4120, 1);
    cart.reset();
    require(cart.peek_cpu(0x8000).value == 26 && cart.read_chr(0x1000) == 248,
            "297 warm reset preserves mode and MMC1 registers");
    cart.power();
    require(cart.peek_cpu(0x8000).value == 0 && cart.peek_cpu(0xc000).value == 6,
            "297 power-on clears mode and discrete banking");
}

void mapper299() {
    const auto image = make_rom({.mapper = 299, .prg_size = 0x40000, .chr_size = 0x40000, .flags = 1});
    Board cart(image);
    require(cart.peek_cpu(0x8000).value == 0 && cart.read_chr(0) == 0 && cart.nametable(0x2400) == 0,
            "299 powers on with zero banks and horizontal mirroring");
    cart.write(0x8000, 0xf3);
    require(cart.peek_cpu(0x8000).value == 12 && cart.read_chr(0) == 120 && cart.nametable(0x2400) == 0x400,
            "299 ignores D6 and has a conflict-free latch with coupled PRG and outer CHR banks");
    cart.write_chr(0, 0x17);
    require(cart.read_chr(0) == 120 && cart.peek_cpu(0x6000).mask == 0,
            "299 CHR ROM is read-only and the board has no WRAM");
    cart.reset();
    require(cart.peek_cpu(0x8000).value == 0 && cart.read_chr(0) == 0 && cart.nametable(0x2400) == 0,
            "299 clears the latch on warm reset");
}

void run_synthetic(unsigned mapper) {
    auto image = make_rom({.mapper = mapper, .prg_size = 0x40000, .chr_size = 0x40000});
    const std::array<std::uint8_t, 13> program{
        0xa9, std::uint8_t(mapper == 297 ? 1 : 0x23),
        0x8d, 0x23, std::uint8_t(mapper == 297 ? 0x41 : 0x81),
        0xad, 0x00, 0x80, 0x85, 0x00, 0x4c, 0x0a, 0xe1,
    };
    for (std::size_t start = 0; start < image.prg_size; start += 0x4000) {
        std::copy(program.begin(), program.end(), image.prg().begin() + start + 0x2100);
        image.prg()[start + 0x0123] = 0xff;
        image.prg()[start + 0x3ffc] = 0x00;
        image.prg()[start + 0x3ffd] = 0xe1;
    }
    Runner run(image.bytes);
    run.cycles(64);
    const auto expected = mapper == 297 ? 16 : mapper == 241 ? 12 : 8;
    require(run.cpu(0) == expected, "CPU executes the mapper bank write and reads the new bank");
    const auto state = run.save();
    run.nes.power();
    require(run.cpu(0x8000) == 0, "Power clears the mapper state");
    run.restore(state);
    require(run.cpu(0x8000) == expected, "Savestate restores mapper state and the selected bank");
}
}

int main() {
    try {
        mapper241();
        mapper271();
        mapper297();
        mapper299();
        for (auto mapper : {241u, 271u, 297u, 299u}) {
            require(!find_mapper({mapper, 2}), "Undefined submapper must not be registered");
            run_synthetic(mapper);
        }
        std::cout << "TXC mapper banking, reset and synthetic ROM tests passed\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
