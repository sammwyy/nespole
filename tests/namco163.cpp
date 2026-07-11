#include "mapper_harness.hpp"
#include "nes/cartridge.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <iostream>

namespace {
using namespace mapper_test;
using nespole::nes::Cartridge;

Cartridge cartridge(const RomImage& rom) {
    Cartridge cart;
    std::string error;
    const auto loaded = cart.load(rom.bytes, error);
    require(loaded, error);
    return cart;
}

void write(Cartridge& cart, std::uint16_t address, std::uint8_t data) {
    cart.write_cpu(address, data, 0);
}

std::uint8_t read(const Cartridge& cart, std::uint16_t address) {
    return cart.peek_cpu(address).resolve(0xbb);
}

void chip_ram(Cartridge& cart, std::uint8_t address, std::uint8_t value) {
    write(cart, 0xffff, address);
    write(cart, 0x4fff, value);
}

void variants_and_persistence() {
    for (unsigned submapper = 0; submapper <= 5; ++submapper)
        cartridge(make_rom({.mapper = 19, .submapper = submapper}));
    Cartridge unsupported;
    std::string error;
    require(!unsupported.load(make_rom({.mapper = 19, .submapper = 6}).bytes, error) &&
            error.find("submapper 6") != std::string::npos, "Reject unassigned submapper IDs");

    const auto exercise = [](const RomImage& rom, bool external) {
        auto cart = cartridge(rom);
        require((cart.peek_cpu(0x6000).mask == 0xff) == external, "External WRAM presence");
        chip_ram(cart, 0x04, 0x12);
        chip_ram(cart, 0x7e, 0x34);
        chip_ram(cart, 0xff, 0x56);
        write(cart, 0x4800, 0x78);
        require(read(cart, 0x4fff) == 0x78, "Auto-increment saturates at $7F on write");
        write(cart, 0xf800, 0xfe);
        require(read(cart, 0x4800) == 0x34 && read(cart, 0x4800) == 0x34,
                "Debugger peeks do not increment the address");
        require(cart.read_cpu(0x4abc).value == 0x34 &&
                cart.read_cpu(0x4800).value == 0x78 && cart.read_cpu(0x4fff).value == 0x78,
                "Mirrored data reads increment then saturate");

        Runner run(rom.bytes);
        const auto battery = run.nes.save_battery_file();
        require(battery.size() == (external ? 8u + 0x2000u : 0u) + 8u + 0x80u + 16u,
                "Battery includes internal RAM as a separate region");
        auto cart2 = cart;
        write(cart, 0x4800, 0x99);
        require(read(cart2, 0x4800) == 0x78, "Cloning copies internal RAM independently");
        cart2.power();
        write(cart2, 0xf800, 0x7f);
        require(read(cart2, 0x4800) == 0x78, "Power preserves battery-backed internal RAM");
    };
    exercise(make_rom({.mapper = 19, .submapper = 1}), false);
    exercise(make_rom({.mapper = 19, .submapper = 2, .flags = 2}), false);
    exercise(make_rom({.mapper = 19, .submapper = 3, .flags = 2, .prg_ram = 0x70}), true);
    exercise(make_rom({.mapper = 19, .format = RomFormat::INes, .flags = 2}), true);

    auto nonbattery = cartridge(make_rom({.mapper = 19, .submapper = 2}));
    chip_ram(nonbattery, 0x04, 0x95);
    nonbattery.reset();
    require(read(nonbattery, 0x4800) == 0x95, "Warm reset preserves internal RAM and port address");
    nonbattery.power();
    write(nonbattery, 0xf800, 0x04);
    require(read(nonbattery, 0x4800) == 0, "Volatile internal RAM has a deterministic cold-boot value");

    auto legacy = cartridge(make_rom({.mapper = 19, .format = RomFormat::INes}));
    write(legacy, 0xf800, 0x40);
    write(legacy, 0x6000, 0x06);
    write(legacy, 0x7800, 0x19);
    require(read(legacy, 0x6000) == 0x06 && read(legacy, 0x7800) == 0x19,
            "Legacy iNES with byte 8 zero infers a full 8 KiB of WRAM");
}

void banks_and_wram() {
    auto cart = cartridge(make_rom({.mapper = 19, .prg_size = 0x80000, .chr_size = 0x40000,
                                    .prg_ram = 7}));
    write(cart, 0xe5ff, 0x43);
    write(cart, 0xefff, 0xc4);
    write(cart, 0xf7ff, 0xc5);
    require(read(cart, 0x9fff) == 3 && read(cart, 0xa000) == 4 &&
            read(cart, 0xc000) == 5 && read(cart, 0xffff) == 63, "Three independent PRG banks and fixed last bank");

    write(cart, 0x8000, 0xe0);
    write(cart, 0xa000, 0xe1);
    require(cart.read_chr(0) == 0xe0 && cart.read_chr(0x1000) == 0xe1,
            "Both pattern halves can select the high CHR ROM banks");
    write(cart, 0xc000, 0xe0);
    write(cart, 0xc800, 0xe1);
    write(cart, 0xd000, 0xdf);
    write(cart, 0xd800, 0x19);
    std::array<std::uint8_t, 0x800> ciram{};
    require(cart.write_nametable(0x2003, 0x5a, ciram) && cart.write_nametable(0x2403, 0x83, ciram),
            "Nametables can write either CIRAM page");
    require(!cart.write_nametable(0x2803, 0x11, ciram) && cart.read_nametable(0x2803, ciram) == 0xdf &&
            cart.read_nametable(0x2c03, ciram) == 0x19 && cart.read_nametable(0x3003, ciram) == 0x5a,
            "Nametables can select read-only CHR and mirror at $3000");

    write(cart, 0xf800, 0x40);
    for (unsigned i = 0; i < 4; ++i) write(cart, 0x6000 + i * 0x800, 0x50 + i);
    write(cart, 0xf800, 0x4a);
    for (unsigned i = 0; i < 4; ++i) write(cart, 0x6000 + i * 0x800, 0x60 + i);
    require(read(cart, 0x6000) == 0x60 && read(cart, 0x6800) == 0x51 &&
            read(cart, 0x7000) == 0x62 && read(cart, 0x7800) == 0x53,
            "Write protect independently gates all four 2 KiB windows");
    write(cart, 0xf800, 0xc0);
    write(cart, 0x6000, 0x99);
    require(read(cart, 0x6000) == 0x60, "Auto-increment latch does not match the $4x RAM write key");

    auto small = cartridge(make_rom({.mapper = 19, .prg_ram = 5}));
    write(small, 0xf800, 0x41);
    write(small, 0x6801, 0x53);
    write(small, 0x6001, 0x51);
    require(read(small, 0x6001) == 0x53 && read(small, 0x7801) == 0x53,
            "Small external RAM mirrors physically but each window still controls writes");

    auto mixed = cartridge(make_rom({.mapper = 19, .chr_size = 0x40000, .chr_ram = 5}));
    write(mixed, 0x8000, 0xe0);
    write(mixed, 0xc000, 0xe2);
    mixed.write_chr(0x0003, 0x62, ciram);
    require(mixed.read_nametable(0x2003, ciram) == 0x62 && ciram[3] == 0x5a,
            "With mixed CHR, the high-bank override selects mirrored external CHR RAM rather than CIRAM");
    write(mixed, 0xe800, 0x40);
    require(mixed.read_chr(0x0003, ciram) == 0xe0 && mixed.read_nametable(0x2003, ciram) == 0x62,
            "The pattern-only override returns the high ROM banks without changing nametable routing");
}

void irq() {
    auto cart = cartridge(make_rom({.mapper = 19}));
    write(cart, 0x57ff, 0xfd);
    write(cart, 0x5fff, 0xff);
    cart.clock_m2(0);
    require(!cart.irq() && read(cart, 0x5000) == 0xfe && read(cart, 0x5800) == 0x7f,
            "IRQ counter advances on CPU cycles; commercial pin 22 is grounded");
    write(cart, 0xe000, 0x80);
    cart.clock_m2(1);
    require(cart.irq() && cart.read_cpu(0x5fff).value == 0x7f && cart.irq(),
            "IRQ asserts at $7FFF and reading high counter does not acknowledge");
    cart.clock_m2(2);
    require(read(cart, 0x57ff) == 0xff && cart.irq(), "IRQ counter saturates");
    write(cart, 0x5000, 0xff);
    cart.clock_m2(3);
    require(!cart.irq(), "Acknowledge at saturation, with no new edge until the counter advances");
    write(cart, 0x5800, 0x7e);
    cart.clock_m2(4);
    require(read(cart, 0x5800) == 0x7e && read(cart, 0x5000) == 0xff && !cart.irq(),
            "IRQ stops counting when disabled");
}

void dac() {
    constexpr std::array gains{12.f, 0.f, 0.f, 12.f, 16.5f, 18.75f};
    for (unsigned submapper = 0; submapper < gains.size(); ++submapper) {
        auto cart = cartridge(make_rom({.mapper = 19, .submapper = submapper}));
        chip_ram(cart, 0x00, 0x0f);
        chip_ram(cart, 0x70, 0x03);
        chip_ram(cart, 0x76, 0x01);
        chip_ram(cart, 0x77, 0x0f);
        chip_ram(cart, 0x78, 0x01);
        chip_ram(cart, 0x7f, 0x1f);
        auto level = gains[submapper] == 0 ? 0.f : std::pow(10.f, gains[submapper] / 20);
        write(cart, 0xe000, 0);
        for (unsigned i = 0; i < 14; ++i) cart.clock_m2(i);
        require(cart.audio() == 0.f, "Initial DAC output held until the first 15-cycle update");
        cart.clock_m2(14);
        require(std::abs(cart.audio() - 7.f / 15 * level) < 0.00001f, "Channel 8 drives the DAC first");
        for (unsigned i = 15; i < 29; ++i) cart.clock_m2(i);
        require(std::abs(cart.audio() - 7.f / 15 * level) < 0.00001f, "DAC holds output between updates");
        cart.clock_m2(29);
        require(std::abs(cart.audio() + 8.f / 15 * level) < 0.00001f, "Channel 7 drives the DAC next");
        write(cart, 0xe000, 0x40);
        for (unsigned i = 30; i < 61; ++i) cart.clock_m2(i);
        write(cart, 0xf800, 0x79);
        require(cart.audio() == 0.f && read(cart, 0x4800) == 1, "Disabling audio mutes DAC and halts phase");
        write(cart, 0xf800, 0x71);
        require(read(cart, 0x4800) == 3, "Phase is written back to shared RAM on each channel slot");
    }

    auto cart = cartridge(make_rom({.mapper = 19, .submapper = 3}));
    chip_ram(cart, 0x00, 0x02);
    chip_ram(cart, 0x7c, 0xfd);
    chip_ram(cart, 0x7d, 4);
    chip_ram(cart, 0x7e, 0xff);
    chip_ram(cart, 0x7f, 0x0f);
    for (unsigned i = 0; i < 15; ++i) cart.clock_m2(i);
    write(cart, 0xf800, 0x7d);
    require(read(cart, 0x4800) == 1 && cart.audio() < 0,
            "Phase wraps to the four-sample wavelength and wavetable offset wraps at 256 nibbles");
}

void audio_resampling() {
    const auto rms = [](Cartridge& cart, float expected_mean) {
        nespole::nes::Apu apu;
        const auto gain = std::pow(10.f, 12.f / 20);
        double squared = 0;
        unsigned count = 0;
        for (unsigned cycle = 0; cycle < 90000; ++cycle) {
            cart.clock_m2(cycle);
            if (!apu.sample_due()) continue;
            const auto sample = cart.sample_audio() / gain;
            if (cycle < 1024) continue;
            const auto centered = sample - expected_mean;
            squared += centered * centered;
            ++count;
        }
        return std::sqrt(squared / count);
    };
    auto switching = cartridge(make_rom({.mapper = 19, .submapper = 3}));
    chip_ram(switching, 0, 0x1f); // Fixed nibbles +7, -7 (relative to the DAC midpoint).
    chip_ram(switching, 0x7f, 0x2f);
    chip_ram(switching, 0x76, 1);
    chip_ram(switching, 0x77, 0x0f);
    chip_ram(switching, 0x6f, 0x0f);
    const auto switching_rms = rms(switching, 7.f / 45);
    std::cout << "Three-channel switching residual (normalized RMS): " << switching_rms << '\n';
    require(switching_rms < 0.005, "The mixer preserves the mean without folding 39.8 kHz switching into 8.2 kHz");

    auto audible = cartridge(make_rom({.mapper = 19, .submapper = 3}));
    for (unsigned i = 0; i < 16; ++i) chip_ram(audible, i, i < 8 ? 0xff : 0x11);
    chip_ram(audible, 0x7a, 1); // Advance one nibble per slot: 3.73 kHz for a 32-sample wave.
    chip_ram(audible, 0x7c, 0xe0);
    chip_ram(audible, 0x7f, 0x0f);
    require(rms(audible, 0) > 0.40, "Genuine audible waveform survives anti-alias filtering");
}

void replay() {
    auto rom = make_rom({.mapper = 19, .submapper = 3, .flags = 2, .prg_ram = 0x70});
    Bytes program;
    const auto store = [&](std::uint16_t address, std::uint8_t value) {
        program.insert(program.end(), {0xa9, value, 0x8d, std::uint8_t(address), std::uint8_t(address >> 8)});
    };
    store(0xf800, 0x2e);
    program.insert(program.end(), {0xad, 0x00, 0x48, 0x85, 0x00}); // Read the prior battery value into CPU RAM.
    store(0xe000, 0x40);
    store(0xf800, 0x80);
    store(0x4800, 0xf0);
    store(0x4800, 0xf0);
    store(0xf800, 0xae);
    store(0x4800, 0x67);
    store(0xf800, 0xf8);
    for (auto value : {0, 0, 8, 0, 0xfc, 0, 0, 15}) store(0x4800, std::uint8_t(value));
    store(0xf800, 0x40);
    store(0x6000, 0x89);
    store(0xc000, 0xe1);
    store(0x8000, 0xe1);
    store(0xe000, 0);
    store(0x5000, 0x20);
    store(0x5800, 0xff);
    const auto loop = 0xe000 + program.size();
    program.insert(program.end(), {0x4c, std::uint8_t(loop), std::uint8_t(loop >> 8)});
    auto fixed = rom.prg().last(0x2000);
    std::copy(program.begin(), program.end(), fixed.begin());
    fixed[0x1ffc] = 0x00;
    fixed[0x1ffd] = 0xe0;
    Runner run(rom.bytes);
    run.cycles(245);
    const auto state = run.save();
    const auto trace = run.cycles(4000);
    const auto end = run.save();
    require(trace.irq_edges.size() == 1 && trace.final_irq && trace.samples > 100,
            "CPU-written IRQ asserts while the APU emits expansion samples");
    run.restore(state);
    require(run.cycles(4000) == trace && run.save() == end, "Save state replays audio, mapper IRQ, and RAM");
    run.restore(state);
    run.nes.set_audio_mute(32);
    const auto muted = run.cycles(4000);
    require(muted.audio_hash != trace.audio_hash && muted.irq_edges == trace.irq_edges,
            "Expansion-only mute changes emitted samples but not board timing");
    require(run.nes.debug_write(MemorySpace::Ppu, 0x2003, 0x33) && run.ppu(0x0003) == 0x33 &&
            run.nes.debug_write(MemorySpace::Ppu, 0x0003, 0x44) && run.ppu(0x2003) == 0x44,
            "The PPU uses the same CIRAM for pattern and nametable routing");

    Runner fresh(rom.bytes);
    require(fresh.nes.load_battery_file(run.nes.save_battery_file()) && fresh.cpu(0x6000) == 0x89,
            "Battery restores external WRAM to a fresh console");
    fresh.cycles(30);
    require(fresh.cpu(0) == 0x67, "CPU reads restored internal RAM from the same battery file");
}

}

int main() {
    try {
        variants_and_persistence();
        banks_and_wram();
        irq();
        dac();
        audio_resampling();
        replay();
        std::cout << "Namco 129/163: banking, IRQ, battery RAM, DAC, and save-state replay passed\n";
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
