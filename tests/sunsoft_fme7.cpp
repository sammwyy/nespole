#include "mapper_harness.hpp"

#include <algorithm>
#include <cmath>
#include <iostream>

namespace {
using namespace mapper_test;
using nespole::nes::Cartridge;

struct Board {
    explicit Board(const RomImage& image) {
        std::string error;
        const bool loaded = cart.load(image.bytes, error);
        require(loaded, error);
    }

    void write(std::uint16_t address, std::uint8_t value) { cart.write_cpu(address, value, cycle); }
    void command(std::uint8_t reg, std::uint8_t value) {
        write(0x9fff, reg | 0xf0);
        write(0xbfff, value);
    }
    void sound(std::uint8_t reg, std::uint8_t value) {
        write(0xdfff, reg);
        write(0xffff, value);
    }
    void clocks(unsigned count) {
        while (count--) cart.clock_m2(cycle++);
    }

    Cartridge cart;
    std::uint64_t cycle{};
};

void banking() {
    Board board(make_rom({.mapper = 69, .prg_size = 0x80000, .chr_size = 0x40000, .prg_ram = 7}));
    const auto cpu = [&](std::uint16_t address) { return board.cart.read_cpu(address).resolve(0x5a); };
    board.command(8, 0xa3);
    board.command(9, 0xe4);
    board.command(10, 0xc5);
    board.command(11, 0x86);
    require(cpu(0x6000) == 0x23 && cpu(0x8000) == 0x24 && cpu(0xa000) == 5 &&
            cpu(0xc000) == 6 && cpu(0xe000) == 63, "Six PRG bank bits, ROM window and fixed last bank");
    board.write(0x6000, 0xff);
    require(cpu(0x6000) == 0x23, "PRG ROM window cannot be written");
    for (unsigned slot = 0; slot < 8; ++slot) {
        board.command(slot, 0xf8 + slot);
        require(board.cart.read_chr(0x400 * slot + 0x3ff) == 0xf8 + slot, "Eight full-width CHR banks");
    }
    constexpr unsigned pages[4][4]{{0, 1, 0, 1}, {0, 0, 1, 1}, {0, 0, 0, 0}, {1, 1, 1, 1}};
    for (unsigned mode = 0; mode < 4; ++mode) {
        board.command(12, 0xfc | mode);
        for (unsigned page = 0; page < 4; ++page)
            require(board.cart.nametable(0x2000 + page * 1024 + 9) == pages[mode][page] * 1024 + 9,
                    "Register C drives CIRAM A10 from PPU A10, A11, 0 or 1");
    }
    board.command(8, 0xc0);
    board.write(0x6000, 0xb7);
    board.command(8, 0x41);
    require(board.cart.read_cpu(0x6000).mask == 0 && cpu(0x6000) == 0x5a, "Disabled 8 KiB RAM floats");
    board.write(0x6000, 0xaa);
    board.command(8, 0xc3);
    require(cpu(0x6000) == 0xb7, "8 KiB RAM mirrors and ignores writes when disabled");
    board.cart.reset();
    require(cpu(0x8000) == 0x24 && cpu(0x6000) == 0xb7, "Warm reset preserves board registers");
    board.cart.power();
    require(cpu(0x6000) == 0 && cpu(0xe000) == 63, "Power restores boot mapping");

    Board legacy(make_rom({.mapper = 69, .format = RomFormat::INes}));
    legacy.command(8, 0xc0);
    legacy.write(0x6000, 0x5b);
    require(legacy.cart.read_cpu(0x6000).resolve(0) == 0x5b, "Legacy default supplies 8 KiB WRAM");
    Board rom_only(make_rom({.mapper = 69}));
    rom_only.command(8, 0xc0);
    require(rom_only.cart.read_cpu(0x6000).mask == 0, "NES 2.0 without RAM leaves window open");

    Board large(make_rom({.mapper = 69, .flags = 2, .prg_ram = 0x89}));
    for (unsigned bank = 0; bank < 6; ++bank) {
        large.command(8, 0xc0 | bank);
        large.write(0x6012, 0xa0 | bank);
    }
    for (unsigned bank = 0; bank < 6; ++bank) {
        large.command(8, 0xc0 | bank);
        require(large.cart.read_cpu(0x6012).resolve(0) == (0xa0 | bank),
                "Volatile and nonvolatile WRAM form distinct selectable banks");
    }
    Board ram32(make_rom({.mapper = 69, .prg_ram = 9}));
    ram32.command(8, 0x41);
    ram32.write(0x6000, 0x25);
    ram32.command(8, 0xc5);
    require(ram32.cart.read_cpu(0x6000).resolve(0) == 0x25, "62256 has no active-high enable pin");
}

void irq() {
    Board board(make_rom({.mapper = 69}));
    for (auto ack : {0x00, 0x01, 0x80, 0x81}) {
        board.command(13, 0);
        board.command(14, 2);
        board.command(15, 0);
        board.command(13, 0x81);
        board.clocks(2);
        require(!board.cart.irq(), "Zero count has not underflowed");
        board.clocks(1);
        require(board.cart.irq(), "Third M2 clock underflows and asserts IRQ");
        board.command(14, 0xff);
        board.command(15, 0xff);
        board.clocks(17);
        require(board.cart.irq(), "Counter writes do not acknowledge a held IRQ");
        board.command(13, ack);
        require(!board.cart.irq(), "Every control write acknowledges IRQ");
    }
    board.command(14, 0);
    board.command(15, 0);
    board.command(13, 0x01);
    board.clocks(9);
    require(!board.cart.irq(), "IRQ-enable alone does not clock the counter");
    board.command(13, 0x80);
    board.clocks(1);
    require(!board.cart.irq(), "Counting without IRQ enable wraps silently");
    board.command(13, 0x81);
    board.clocks(65535);
    require(!board.cart.irq(), "Wrapped counter does not assert before next underflow");
    board.clocks(1);
    require(board.cart.irq(), "Counter free-runs through the full 16-bit range");
}

void psg() {
    const auto image = make_rom({.mapper = 69});
    Board tone(image);
    tone.sound(7, 0x3e);
    tone.sound(8, 15);
    tone.sound(0, 2);
    tone.sound(1, 0xf0);
    const auto start = tone.cart.audio();
    tone.clocks(31);
    require(tone.cart.audio() == start, "Tone half-wave is 16 M2 clocks per period unit");
    tone.clocks(1);
    require(tone.cart.audio() != start, "Unused tone period bits are ignored");
    tone.sound(8, 0);
    tone.clocks(32);
    tone.sound(8, 15);
    require(tone.cart.audio() == start, "Muted tones still advance");
    tone.sound(0, 0);
    tone.clocks(16);
    require(tone.cart.audio() != start, "Zero tone period behaves as one");
    tone.sound(0, 20);
    tone.clocks(5 * 16);
    tone.sound(0, 1);
    tone.clocks(16);
    require(tone.cart.audio() == start, "Shortening a tone period uses the current phase");

    Board dac(image);
    dac.sound(7, 0x3f);
    dac.sound(8, 15);
    require(dac.cart.audio() == 2.f, "One full-scale 5B channel is two native pulse units");
    dac.sound(9, 15);
    dac.sound(10, 15);
    require(dac.cart.audio() == 6.f, "Three channels sum linearly");
    dac.sound(0x18, 0);
    require(dac.cart.audio() == 6.f, "Nonzero register-select high nibble blocks writes");
    dac.sound(8, 14);
    require(std::abs((dac.cart.audio() - 4.f) / 2.f - 0.707946f) < 0.00001f, "Fixed DAC levels are 3 dB apart");

    Board noise(image);
    noise.sound(7, 0x37);
    noise.sound(8, 15);
    noise.sound(6, 0xe0);
    unsigned ones{}, zeros{};
    const auto first = noise.cart.audio();
    for (unsigned i = 0; i < 131071; ++i) {
        const auto before = noise.cart.audio();
        noise.clocks(31);
        require(noise.cart.audio() == before, "Noise output is stable between /32 clocks");
        noise.clocks(1);
        if (noise.cart.audio() != 0) ++ones;
        else ++zeros;
    }
    require(ones == 65536 && zeros == 65535 && noise.cart.audio() == first,
            "Noise has the full 17-bit sequence and zero period equals one");

    constexpr int endpoint[16]{0, 0, 0, 0, 0, 0, 0, 0, 31, 0, 0, 31, 0, 31, 31, 0};
    for (unsigned shape = 0; shape < 16; ++shape) {
        Board envelope(image);
        envelope.sound(7, 0x3f);
        envelope.sound(8, 0x10);
        envelope.clocks(7);
        envelope.sound(13, shape);
        const auto first_step = envelope.cart.audio();
        require(first_step == ((shape & 4) ? 0.f : 2.f), "Shape sets envelope attack direction");
        envelope.clocks(15);
        require(envelope.cart.audio() == first_step, "Shape write resets the complete envelope clock phase");
        envelope.clocks(32 * 16 - 15);
        require(envelope.cart.audio() == (endpoint[shape] ? 2.f : 0.f), "Envelope wrap/hold after 32 steps");
        envelope.sound(13, shape);
        require(envelope.cart.audio() == first_step, "Rewriting the same shape retriggers it");
    }

    Board silent(make_rom({.mapper = 69, .prg_size = 0x80000}));
    silent.sound(7, 0x3f);
    silent.sound(8, 15);
    require(silent.cart.audio() == 0.f, "512 KiB PRG boards cannot be Sunsoft 5B");
}

void integrated() {
    auto image = make_rom({.mapper = 69, .flags = 2, .prg_ram = 0x90});
    Bytes program;
    const auto store = [&](std::uint16_t address, std::uint8_t value) {
        program.insert(program.end(), {0xa9, value, 0x8d, std::uint8_t(address), std::uint8_t(address >> 8)});
    };
    const auto mapper = [&](std::uint8_t reg, std::uint8_t value) { store(0x8000, reg); store(0xa000, value); };
    const auto sound = [&](std::uint8_t reg, std::uint8_t value) { store(0xc000, reg); store(0xe000, value); };
    mapper(8, 0xc2);
    store(0x6000, 0x69);
    sound(7, 0x1e);
    sound(0, 87);
    sound(8, 15);
    sound(9, 16);
    sound(10, 12);
    sound(6, 23);
    sound(11, 59);
    sound(13, 10);
    mapper(14, 125);
    mapper(15, 0);
    mapper(13, 0x81);
    store(0x4014, 0);
    const auto loop = 0xe100 + program.size();
    program.insert(program.end(), {0x4c, std::uint8_t(loop), std::uint8_t(loop >> 8)});
    auto prg = image.prg().last(8192);
    std::copy(program.begin(), program.end(), prg.begin() + 0x100);
    prg[0x1ffc] = 0;
    prg[0x1ffd] = 0xe1;

    Runner run(image.bytes);
    const auto initial = run.cycles(650);
    const auto dma = std::find_if(initial.writes.begin(), initial.writes.end(),
                                  [](const auto& write) { return write.address == 0x4014; });
    require(dma != initial.writes.end() && initial.irq_edges.size() == 1 &&
            initial.irq_edges[0].asserted && initial.irq_edges[0].cycle > dma->cycle &&
            initial.irq_edges[0].cycle < dma->cycle + 513, "IRQ counts M2 during OAM DMA");
    require(run.cpu(0x6000) == 0x69 && run.nes.battery_ram()[0x4000] == 0x69,
            "Selected PRG NVRAM bank persists at its own battery offset");
    Runner reloaded(image.bytes);
    require(reloaded.nes.load_battery_file(run.nes.save_battery_file()) &&
            reloaded.nes.battery_ram()[0x4000] == 0x69, "Reload preserves banked battery data");
    const auto checkpoint = run.save();
    const auto mixed = run.frames(2);
    const auto end = run.save();
    run.restore(checkpoint);
    require(run.frames(2) == mixed && run.save() == end, "Restore reproduces the audio phase, IRQ and RAM");
    run.restore(checkpoint);
    run.nes.set_audio_mute(nespole::nes::Apu::expansion_mute);
    const auto muted = run.frames(2);
    require(muted.samples == mixed.samples && muted.audio_hash != mixed.audio_hash, "Expansion reaches APU mix");
}
}

int main() {
    try {
        banking();
        irq();
        psg();
        integrated();
        std::cout << "Sunsoft 69 banking, IRQ, PSG and mixed audio passed\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
