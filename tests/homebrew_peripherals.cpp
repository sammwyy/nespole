#include "mapper_harness.hpp"

#include <algorithm>
#include <iostream>

namespace nespole::nes {
struct MapperBusTestAccess {
    static void write(Nes& nes, std::uint16_t address, std::uint8_t value) { nes.write(address, value); }
};
}

namespace {
using namespace mapper_test;
using namespace nespole::nes;

Cartridge load(const RomImage& image) {
    Cartridge cart;
    std::string error;
    const auto loaded = cart.load(image.bytes, error);
    require(loaded, error);
    return cart;
}

std::uint8_t peek(const Cartridge& cart, std::uint16_t address) {
    return cart.peek_cpu(address).resolve(0xff);
}

const CartridgeDisplay& display(const Nes& nes) {
    const auto* lcd = dynamic_cast<const CartridgeDisplay*>(nes.peripheral(PeripheralKind::Display));
    require(lcd && lcd->width() == 240 && lcd->height() == 320, "Mapper 400 exposes its LCD");
    return *lcd;
}

void xmas_display() {
    auto image = make_rom({.mapper = 400, .prg_size = 0x400000, .chr_size = 0});
    for (unsigned bank = 0; bank < 256; ++bank) image.prg()[bank * 0x4000] = bank;
    image.prg()[135 * 0x4000 + 0x3ffc] = 0;
    image.prg()[135 * 0x4000 + 0x3ffd] = 0xc0;
    auto cart = load(image);
    const auto write = [&](std::uint16_t a, std::uint8_t v) { cart.write_cpu(a, v, 0); };
    require(peek(cart, 0x8000) == 0 && peek(cart, 0xc000) == 135, "Boot selects independent outer banks");
    write(0x7000, 0x18);
    write(0x7001, 0xf8);
    write(0x703f, 0xf8);
    write(0x7801, 0x28);
    write(0xc000, 0x65);
    require(peek(cart, 0x8000) == 29 && peek(cart, 0xc000) == 47, "Distinct bank latches without bus conflicts");
    require(cart.nametable(0x2400) == 0, "Upper latch selects horizontal mirroring");
    write(0x7040, 0x80);
    write(0x7800, 0x10);
    require(peek(cart, 0x8000) == 133 && peek(cart, 0xc000) == 23 && cart.nametable(0x2400) == 0x400,
            "Lower latch aliases on A5..0 and upper latch selects vertical mirroring");
    cart.write_chr(0, 0x7a);
    write(0xc000, 0);
    require(cart.read_chr(0) == 0, "Separate CHR RAM banks");
    write(0xc000, 0x60);
    require(cart.read_chr(0) == 0x7a, "Fourth CHR RAM bank");
    write(0xbfff, 0xa5);
    require(cart.cartridge_leds() == 0x5a, "Active-low cartridge LEDs");
    cart.reset();
    require(peek(cart, 0x8000) == 0 && peek(cart, 0xc000) == 135, "Reset returns to the menu banks");

    Runner run(image.bytes);
    require(run.nes.debug_state().pc == 0xc000, "CPU boots from the upper menu bank");
    const auto bus_write = [&](std::uint16_t a, std::uint8_t v) { MapperBusTestAccess::write(run.nes, a, v); };
    bus_write(0x6abc, 0);
    bus_write(0x00ff, 0x2c);
    bus_write(0x6800, 2);
    bus_write(0x00ff, 0xf8);
    const auto state = run.save();
    bus_write(0x00ff, 0x00);
    require(run.cpu(0xff) == 0 && display(run.nes).rgb565()[239] == 0xf800,
            "Big-endian pixel stream starts at the right edge without intercepting CPU RAM");
    run.restore(state);
    bus_write(0x00ff, 0x1f);
    require(display(run.nes).rgb565()[239] == 0xf81f, "Restore the LCD's in-flight high byte");
    for (unsigned i = 1; i < 240 * 320; ++i) {
        bus_write(0x00ff, 0x07);
        bus_write(0x00ff, 0xe0);
    }
    for (unsigned i = 0; i < 163840 - 240 * 320 * 2; ++i) bus_write(0x00ff, 0);
    require(display(run.nes).rgb565().front() == 0x07e0 &&
            display(run.nes).rgb565().back() == 0x07e0 && display(run.nes).rgb565()[239] == 0xf81f,
            "A padded 240x320 transfer does not wrap into the visible image");
    bus_write(0x6800, 3);
    bus_write(0x00ff, 0x2c);
    const auto completed = run.save();
    run.nes.power();
    run.restore(completed);
    require(display(run.nes).rgb565()[239] == 0xf81f, "Restore LCD pixels");
}

void dpcm_cart() {
    auto image = make_rom({.mapper = 409, .prg_size = 0x4000000, .chr_size = 0, .flags = 1});
    image.prg()[0x923 * 0x4000] = 0x47;
    image.prg()[0xfff * 0x4000] = 0x6a;
    const std::uint8_t program[]{
        0xa9, 0x00, 0x8d, 0x23, 0xc9, // STA $C923 selects PRG $923 regardless of data.
        0xad, 0x00, 0x80, 0x8d, 0x11, 0x40, // Feed the sample to the console's PCM DAC.
        0xa9, 0x00, 0x8d, 0x23, 0xd9, // Outside the documented latch window.
        0x4c, 0x10, 0xe0,
    };
    auto last = image.prg().last(0x4000);
    std::ranges::copy(program, last.begin() + 0x2000);
    last[0x3ffc] = 0x00;
    last[0x3ffd] = 0xe0;
    Runner run(image.bytes);
    const auto trace = run.cycles(200);
    require(std::ranges::any_of(trace.writes, [](const auto& w) {
                return w.address == 0x4011 && w.value == 0x47;
            }) && trace.samples > 0 && run.nes.audio_channels()[4].level == 0x47 / 127.f,
            "The CPU plays a PCM byte from a 12-bit bank through the built-in APU");
    require(run.cpu(0x8000) == 0x47 && run.cpu(0xc000) == 0x6a, "Switchable and fixed 16 KiB windows");
    require(run.nes.debug_write(MemorySpace::Ppu, 0x0123, 0x7b) && run.ppu(0x0123) == 0x7b,
            "Mapper 409 has unbanked CHR RAM");
}

void russian_roulette() {
    auto image = make_rom({.mapper = 413, .prg_size = 0x40000, .chr_size = 0x40000,
                           .flags = 1, .expansion_device = 8});
    for (unsigned bank = 0; bank < 64; ++bank) image.prg()[bank * 0x1000] = bank;
    for (unsigned bank = 0; bank < 64; ++bank) image.chr()[bank * 0x1000] = 0x80 + bank;
    constexpr std::uint8_t loop[]{0x4c, 0x00, 0xe1};
    std::ranges::copy(loop, image.prg().begin() + 0x8100);
    image.prg()[0x9ffc] = 0;
    image.prg()[0x9ffd] = 0xe1;
    image.bytes[14] = 1;
    image.bytes.insert(image.bytes.end(), {0x10, 0x21, 0x32, 0x43});
    auto cart = load(image);
    const auto write = [&](std::uint16_t a, std::uint8_t v) { cart.write_cpu(a, v, 0); };
    require(peek(cart, 0x5000) == 1 && peek(cart, 0xd000) == 7 && peek(cart, 0xe000) == 8,
            "Mapper 413 fixed PRG windows");
    write(0xe000, 0x03);
    write(0xf000, 0x44);
    write(0xe000, 0x85);
    write(0xf000, 0xc6);
    require(peek(cart, 0x6000) == 6 && peek(cart, 0x8000) == 8 && peek(cart, 0xa000) == 10 &&
            cart.read_chr(0) == 0x86 && cart.read_chr(0x1000) == 0xbd, "Four independent bank registers");

    write(0xc123, 0x80);
    require(cart.read_cpu(0x4800).value == 0x21 && cart.read_cpu(0xcfff).value == 0x21,
            "Shift in serial address MSB and read both aliases without increment");
    write(0xd000, 2);
    require(peek(cart, 0xc800) == 0x21 && peek(cart, 0x4800) == 0x21 &&
            cart.read_cpu(0xc800).value == 0x21 && cart.read_cpu(0x4800).value == 0x32 &&
            cart.read_cpu(0xc000).value == 0x43 && cart.read_cpu(0xc000).value == 0x10,
            "Side-effect-free peeks and auto-incrementing wrapped PCM reads");

    Runner run(image.bytes);
    require(run.nes.debug_state().pc == 0xe100, "CPU boots from the fixed PRG window");
    const auto bus_write = [&](std::uint16_t a, std::uint8_t v) { MapperBusTestAccess::write(run.nes, a, v); };
    bus_write(0xc000, 0x80);
    bus_write(0xd000, 2);
    bus_write(0x4010, 0x0f);
    bus_write(0x4011, 0x40);
    bus_write(0x4012, 0);
    bus_write(0x4013, 0);
    bus_write(0x4015, 0x10);
    const auto pending_dmc = run.save();
    const auto pcm = run.cycles(1200);
    require(run.cpu(0xc000) == 0x32 && run.nes.audio_channels()[4].level == 0x38 / 127.f,
            "DMC DMA fetches a byte from the serial ROM and decodes it through the APU");
    run.restore(pending_dmc);
    require(run.cpu(0xc000) == 0x21 && run.cycles(1200) == pcm && run.cpu(0xc000) == 0x32,
            "The in-flight DMA and serial ROM address replay deterministically");

    image.bytes[14] = 0;
    image.bytes.resize(image.bytes.size() - 4);
    auto empty = load(image);
    require(empty.read_cpu(0xc000, 0x61).resolve(0x61) == 0x61, "Absent PCM ROM leaves the bus floating");

    unsigned cycle = 0;
    const auto a12 = [&](bool high, unsigned m2) {
        cart.ppu_bus({std::uint16_t(high ? 0x1000 : 0), PpuBusPhase::Address, PpuFetch::None, cycle * 3, 0, 0});
        for (unsigned i = 0; i < m2; ++i) cart.clock_m2(cycle++);
    };
    write(0x8000, 1);
    write(0x9000, 0xff);
    write(0xb000, 0);
    a12(false, 5);
    a12(true, 1);
    a12(false, 4);
    a12(true, 8);
    require(!cart.irq(), "Short A12 pulses and a sustained high do not clock another count");
    a12(false, 5);
    a12(true, 1);
    require(cart.irq(), "Second qualified A12 rise fires the IRQ");
    write(0xa987, 0xff);
    require(!cart.irq(), "IRQ disable acknowledges the line");
}

void serial_flash() {
    auto image = make_rom({.mapper = 595, .prg_size = 0x80000, .chr_size = 0,
                           .flags = 0xa, .prg_ram = 7, .chr_ram = 8});
    for (unsigned bank = 0; bank < 32; ++bank) image.prg()[bank * 0x4000] = bank;
    image.prg()[3 * 0x4000 + 0x12] = 0xf3;
    image.prg()[3 * 0x4000 + 0x1012] = 0x77;
    auto cart = load(image);
    const auto write = [&](std::uint16_t a, std::uint8_t v) { cart.write_cpu(a, v, 0); };
    const auto select = [&](unsigned bank) {
        for (unsigned bit = 0; bit < 5; ++bit) write(0xffff, (bank >> bit) & 1);
    };
    require(peek(cart, 0x8000) == 0 && peek(cart, 0xc000) == 31, "Mapper 595 fixed and switchable PRG");
    write(0xc001, 0x81);
    require(peek(cart, 0x8000) == 16, "Each write immediately changes the flash bank without a reset bit");
    write(0xdfff, 0xfe);
    require(peek(cart, 0x8000) == 8, "Only bit zero shifts in");
    write(0x8000, 0x55);
    require(peek(cart, 0x8000) == 8, "Lower-window flash writes do not change the bank");
    write(0x6001, 0x37);
    require(peek(cart, 0x6001) == 0x37, "Unbanked work RAM");

    std::array<std::uint8_t, 0x800> ciram{};
    cart.write_chr(0, 0x44);
    for (unsigned i = 0; i < 4; ++i)
        require(cart.write_nametable(0x2000 + i * 0x400, 0xa0 + i, ciram), "Writable cartridge nametable");
    require(cart.write_nametable(0x3000, 0x55, ciram) && cart.read_chr(0) == 0x44,
            "Upper cartridge VRAM and pattern RAM are independent");
    for (unsigned i = 0; i < 4; ++i)
        require(cart.read_nametable(0x2000 + i * 0x400, ciram) == 0xa0 + i, "Four distinct nametables");
    require(ciram.front() == 0 && cart.read_nametable(0x3000, ciram) == 0x55, "All nametables are on cartridge");

    const auto unlock = [&] {
        select(1);
        write(0x9555, 0xaa);
        select(0);
        write(0xaaaa, 0x55);
        select(1);
    };
    unlock();
    write(0x9555, 0x90);
    require(peek(cart, 0x8000) == 0xbf && peek(cart, 0x8001) == 0xb7, "SST39SF040 software ID");
    write(0x8000, 0xf0);
    unlock();
    write(0x9555, 0xa0);
    select(3);
    write(0x8012, 0x5a);
    require(peek(cart, 0x8012) == 0x52, "Program the physical byte through the selected bank");
    Runner run(image.bytes), fresh(image.bytes);
    require(run.nes.battery_file_size() >= image.prg_size, "Flash is included in the battery format");
    const auto bus_write = [&](std::uint16_t a, std::uint8_t v) { MapperBusTestAccess::write(run.nes, a, v); };
    const auto bus_select = [&](unsigned bank) {
        for (unsigned bit = 0; bit < 5; ++bit) bus_write(0xc000, (bank >> bit) & 1);
    };
    bus_select(1); bus_write(0x9555, 0xaa);
    bus_select(0); bus_write(0xaaaa, 0x55);
    bus_select(1); bus_write(0x9555, 0xa0);
    bus_select(3);
    const auto armed = run.save();
    bus_write(0x8012, 0x00);
    run.restore(armed);
    bus_write(0x8012, 0x5a);
    require(run.cpu(0x8012) == 0x52, "Save state restores flash contents and in-flight command");
    bus_write(0x6001, 0x37);
    require(fresh.nes.load_battery_file(run.nes.save_battery_file()), "Reload flash from a battery file");
    for (unsigned bit = 0; bit < 5; ++bit) MapperBusTestAccess::write(fresh.nes, 0xc000, (3 >> bit) & 1);
    require(fresh.cpu(0x8012) == 0x52 && fresh.cpu(0x6001) == 0,
            "Programmed bytes persist after reload, but ordinary WRAM stays volatile");

    unlock();
    write(0x9555, 0x80);
    unlock();
    select(3);
    write(0x8012, 0x30);
    require(peek(cart, 0x8012) == 0xff && peek(cart, 0x9012) == 0x77, "Only the selected 4 KiB sector erases");
}
}

int main() {
    struct Test { unsigned mapper; void (*run)(); };
    constexpr Test tests[]{{400, xmas_display}, {409, dpcm_cart}, {413, russian_roulette}, {595, serial_flash}};
    bool passed = true;
    for (const auto& test : tests) {
        try {
            test.run();
            std::cout << "Mapper " << test.mapper << ": PASS\n";
        } catch (const std::exception& error) {
            std::cerr << "Mapper " << test.mapper << ": " << error.what() << '\n';
            passed = false;
        }
    }
    return passed ? 0 : 1;
}
