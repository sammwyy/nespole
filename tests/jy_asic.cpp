#include "mapper_harness.hpp"
#include "nes/cartridge.hpp"
#include "nes/jy_asic.hpp"

#include <algorithm>
#include <iostream>

namespace {
using namespace mapper_test;
using namespace nespole::nes;

Cartridge load(const RomSpec& spec) {
    Cartridge cart;
    std::string error;
    const auto loaded = cart.load(make_rom(spec).bytes, error);
    require(loaded, error);
    return cart;
}

void write(Cartridge& cart, std::uint16_t a, std::uint8_t v) { cart.write_cpu(a, v, 0); }
std::uint8_t read(const Cartridge& cart, std::uint16_t a) { return cart.peek_cpu(a).value; }

void banking() {
    auto cart = load({.mapper = 209, .prg_size = 0x200000, .chr_size = 0x100000, .prg_ram = 7});
    require(read(cart, 0x8000) == 60 && read(cart, 0xffff) == 63, "Power-on fixed 32 KiB PRG bank");
    write(cart, 0x6000, 0x48);
    write(cart, 0x87fd, 5);
    write(cart, 0x8000, 2);
    write(cart, 0x8002, 8);
    write(cart, 0x8003, 3);
    write(cart, 0xd003, 0x17);
    write(cart, 0xd000, 0x84);
    require(read(cart, 0x8000) == 204 && read(cart, 0xffff) == 207 && read(cart, 0x6000) == 207,
            "32 KiB switchable PRG and $6000 mapping in the fourth outer bank");
    write(cart, 0xd000, 0x85);
    require(read(cart, 0x8000) == 202 && read(cart, 0xbfff) == 203 && read(cart, 0xc000) == 198 &&
            read(cart, 0x6000) == 199, "16 KiB PRG banks and $6000 mapping");
    write(cart, 0xd000, 0x82);
    write(cart, 0xd800, 0x87);
    write(cart, 0x8800, 0x3f);
    require(read(cart, 0x8000) == 194 && read(cart, 0xa000) == 197 && read(cart, 0xc000) == 200 &&
            read(cart, 0xffff) == 255 && read(cart, 0x6000) == 195, "8 KiB PRG with fixed last bank and A11 decode");
    write(cart, 0xd000, 0x07);
    require(read(cart, 0x8000) == 224 && read(cart, 0xc000) == 200 && read(cart, 0xffff) == 224 &&
            read(cart, 0x6000) == 0x48, "Reversed PRG bits and return to WRAM");

    write(cart, 0x9000, 2);
    write(cart, 0x9001, 3);
    write(cart, 0x9002, 5);
    write(cart, 0x9004, 7);
    write(cart, 0x9006, 9);
    write(cart, 0x9800, 0xff);
    write(cart, 0xd000, 0x00);
    require(cart.read_chr(0x1fff) == 23, "8 KiB CHR mapping uses register 0");
    write(cart, 0xd000, 0x08);
    require(cart.read_chr(0x0fff) == 11 && cart.read_chr(0x1000) == 28, "Independent 4 KiB CHR banks");
    write(cart, 0xd003, 0x97);
    require(cart.read_chr(0x0fe9) == 11 && cart.read_chr(0) == 20 && cart.read_chr(0x1fed) == 31 &&
            cart.read_chr(0x1000) == 36 && cart.read_chr(0x0fda) == 23 && cart.read_chr(0) == 8,
            "MMC4-style reads update separate latches after reading the triggering byte");
    write(cart, 0xd003, 0x17);
    require(cart.read_chr(0x1000) == 28, "Clearing latch mode selects ordinary 4 KiB registers");
    write(cart, 0xd000, 0x10);
    require(cart.read_chr(0x0fff) == 11 && cart.read_chr(0x1800) == 18, "2 KiB CHR banks use even registers");
    write(cart, 0xd000, 0x18);
    require(cart.read_chr(0x0400) == 3 && cart.read_chr(0x0800) == 5, "Independent 1 KiB CHR banks");

    const auto small = jy_base_outer_banks(0x1f, 0);
    require(small.prg.select(0xff) == 255 && small.chr.select(0xffff) == 2047 &&
            small.chr.select(0) == 1792, "Base decoder maps all outer PRG and CHR pins");
    const auto large = jy_base_outer_banks(0x29, 3);
    require(large.chr.select(0) == 512 && large.chr.select(0xffff) == 1023,
            "512 KiB CHR mode ignores C and retains the ninth inner bank bit");
    constexpr JyBoardConfig config{.outer_banks = [](std::uint8_t d003, unsigned chr_mode) -> JyOuterBanks {
        return {{d003 & 1u ? 32u : 0u, 31}, {chr_mode << 7, 127}};
    }};
    auto board = make_jy_asic({}, config);
    CartridgeMemory memory;
    board->write_memory_register(0xd003, 1, 0, memory);
    board->write_memory_register(0xd000, 0x18, 0, memory);
    require(board->prg_index(0xe000) == 63 * 0x2000 && board->chr_index(0) == 384 * 0x400,
            "Shared ASIC uses a board-supplied decoder for both bank windows");
}

Cartridge load_multicart(unsigned mapper, unsigned prg_size = 0x100000) {
    auto rom = make_rom({.mapper = mapper, .prg_size = prg_size, .chr_size = 0x100000});
    auto chr = rom.chr();
    for (unsigned page = 0; page < chr.size() / 0x400; ++page) chr[page * 0x400 + 1] = page >> 8;
    Cartridge cart;
    std::string error;
    const auto loaded = cart.load(rom.bytes, error);
    require(loaded, error);
    return cart;
}

unsigned chr_page(Cartridge& cart) {
    return cart.read_chr(0) | (unsigned(cart.read_chr(1)) << 8);
}

void sc871115c_banking() {
    auto cart = load_multicart(421, 0x200000);
    require(read(cart, 0x8000) == 28 && read(cart, 0xffff) == 31, "421 boots in its first 256 KiB window");
    write(cart, 0xd000, 0x7a);
    write(cart, 0x8000, 0x35);
    write(cart, 0x9000, 0x73);
    write(cart, 0xb000, 0x73);
    write(cart, 0xd003, 0x0b);
    require(read(cart, 0x8000) == 181 && read(cart, 0xffff) == 191 &&
            chr_page(cart) == 883 && cart.read_nametable(0x2001, {}) == 3,
            "421 applies the 256 KiB PRG mask and the shared CHR/nametable outer bits");
    write(cart, 0xd003, 0x09);
    require(read(cart, 0x8000) == 149 && read(cart, 0xffff) == 159, "421 256 KiB mode masks inner PRG A18");
    write(cart, 0xd003, 0x0d);
    require(read(cart, 0x8000) == 245 && read(cart, 0xffff) == 255 && chr_page(cart) == 371,
            "421 D003 bit 2 enables a 512 KiB PRG window and keeps inner PRG A18");
    write(cart, 0xd003, 0x02);
    write(cart, 0xa000, 1);
    require(chr_page(cart) == 883, "421 ORs the CHR outer bits without discarding CHR bit 8");
    write(cart, 0xd000, 0x1a);
    write(cart, 0xd001, 1);
    require(cart.nametable(0x2400) == 0, "421 ASIC selects horizontal mirroring");
    cart.reset();
    require(chr_page(cart) == 883 && read(cart, 0x8000) == 53, "421 warm reset preserves the bank registers");
    cart.power();
    require(read(cart, 0x8000) == 28 && chr_page(cart) == 0, "421 power-on clears the bank registers");
}

void sc871115c_warm_reset() {
    auto cart = load_multicart(421);
    write(cart, 0xd000, 0x08);
    write(cart, 0xd003, 0x81);
    write(cart, 0x9000, 1);
    write(cart, 0x9002, 2);
    write(cart, 0x9004, 3);
    write(cart, 0x9006, 4);
    cart.read_chr(0x0fe8);
    cart.read_chr(0x1fe8);
    require(chr_page(cart) == 264 && cart.read_chr(0x1000) == 16,
            "421 latches the alternate CHR bank in both windows");
    write(cart, 0xc001, 0x44);
    write(cart, 0xc004, 7);
    write(cart, 0xc005, 0xff);
    write(cart, 0xc003, 0);
    cart.clock_m2(1);
    require(cart.irq(), "421 has a pending IRQ before reset");

    cart.reset();
    require(chr_page(cart) == 260 && cart.read_chr(0x1000) == 12 && !cart.irq(),
            "421 warm reset restores both default latch selections and releases the IRQ line");
    for (unsigned cycle = 2; cycle < 2049; ++cycle) cart.clock_m2(cycle);
    require(!cart.irq(), "421 IRQ counter retains its state without firing early");
    cart.clock_m2(2049);
    require(cart.irq(), "421 warm reset leaves the IRQ counter enabled");
}

void sc871115c_nametable_writes() {
    auto cart = load_multicart(421);
    std::array<std::uint8_t, 2048> ciram{};
    write(cart, 0xb000, 0x81);
    write(cart, 0xb001, 0x01);
    write(cart, 0xd000, 0x20);
    require(cart.write_nametable(0x2400, 0x34, ciram), "421 still writes to a CIRAM-selected nametable");
    require(cart.read_nametable(0x2000, ciram) == 0x81 && cart.read_nametable(0x2400, ciram) == 0x34,
            "421 selects ROM and CIRAM independently");
    require(!cart.write_nametable(0x2000, 0x52, ciram) && cart.read_nametable(0x2400, ciram) == 0x34,
            "421 ROM writes cannot clobber the CIRAM nametable sharing the same page bit");
    write(cart, 0xd000, 0x60);
    require(!cart.write_nametable(0x2400, 0x53, ciram) && cart.read_nametable(0x2400, ciram) == 0x01,
            "421 ignores writes in global ROM nametable mode");
    write(cart, 0xd000, 0x20);
    require(cart.read_nametable(0x2400, ciram) == 0x34, "421 global ROM writes leave CIRAM intact");
}

void multicart_banking() {
    constexpr struct {
        unsigned mapper;
        std::uint8_t outer, prg, fixed, prg_at_6000;
        unsigned chr;
    } cases[]{
        {281, 0x07, 117, 127, 118, 925},
        {282, 0x0d,  85,  95,  86, 413}, // Bit 4 gates CHR A19.
        {282, 0x1d,  85,  95,  86, 925},
        {282, 0x3c,  85,  95,  86, 925}, // In 512 KiB mode, use the inner A18.
        {295, 0x01,  21,  31,  22, 157},
        {295, 0x07, 117, 127, 118, 925},
        {358, 0x03,  53,  63,  54, 413}, // Bit 1 is PRG-only.
        {358, 0x07, 117, 127, 118, 925}, // Bit 2 feeds PRG A19 and CHR A19.
        {358, 0x24,  85,  95,  86, 925},
        {358, 0x25,  85,  95,  86, 925},
        {386, 0x02,  53,  63,  54, 157},
        {386, 0x0d,  85,  95,  86, 925},
        {386, 0x1d,  85,  95,  86, 925},
        {386, 0x2c,  85,  95,  86, 925},
        {387, 0x02,  21,  31,  22, 157},
        {387, 0x0d,  37,  47,  38, 925},
        {387, 0x3c,  37,  47,  38, 925},
        {397, 0x04,  85,  95,  86, 541}, // PRG keeps A17 while CHR masks it.
        {397, 0x05,  85,  95,  86, 669},
    };
    for (const auto& test : cases) {
        auto cart = load_multicart(test.mapper);
        const auto context = "Mapper " + std::to_string(test.mapper) + ", D003=" + std::to_string(test.outer);
        write(cart, 0xd000, 0xfa); // Fixed last PRG bank, ROM at $6000, 1 KiB CHR and ROM nametables.
        write(cart, 0x8000, 0x35);
        write(cart, 0x8003, 0x76);
        write(cart, 0x9000, 0x9d);
        write(cart, 0xa000, 0x01);
        write(cart, 0xb000, 0x9d);
        write(cart, 0xb004, 0x01);
        write(cart, 0xd7ff, test.outer);
        require(read(cart, 0x8000) == test.prg && read(cart, 0xffff) == test.fixed &&
                read(cart, 0x6000) == test.prg_at_6000, context + ": wrong PRG window");
        require(chr_page(cart) == test.chr, context + ": wrong CHR window");
        const unsigned nt = cart.read_nametable(0x2000, {}) | (unsigned(cart.read_nametable(0x2001, {})) << 8);
        require(nt == test.chr, context + ": ROM nametable did not follow the CHR window");
        write(cart, 0xd000, 0x22); // Only nametables with differing bit 7 use ROM.
        write(cart, 0xd002, 0x80);
        std::array<std::uint8_t, 2048> ciram{};
        ciram[1024] = 0x63;
        require(cart.read_nametable(0x2000, ciram) == 0x63,
                context + ": ROM banking changed CIRAM selection");
    }
}

void multicart_388_banking() {
    auto cart = load_multicart(388);
    write(cart, 0xd000, 0x7a); // Independently switch PRG and CHR; attempt to force ROM nametables.
    write(cart, 0xd001, 0x09); // Horizontal mirroring; attempt to route CIRAM per nametable.
    write(cart, 0x8000, 0x35);
    write(cart, 0x9000, 0x9d);
    write(cart, 0xa000, 0x01);
    write(cart, 0xb000, 1);
    write(cart, 0xd003, 0x05);
    require(read(cart, 0x8000) == 53 && read(cart, 0xffff) == 63 && chr_page(cart) == 413,
            "388 wires bit 2 to PRG A18 and bit 0 to CHR A18");
    write(cart, 0xd003, 0x2a);
    require(read(cart, 0x8000) == 85 && read(cart, 0xffff) == 95 && chr_page(cart) == 925,
            "388 wires bits 3/1 to PRG/CHR A19 and 512 KiB CHR keeps the inner A18");
    write(cart, 0xd003, 0x2b);
    require(chr_page(cart) == 925, "388 ignores outer CHR A18 in 512 KiB mode");
    std::array<std::uint8_t, 2048> ciram{};
    ciram[0] = 0x65;
    ciram[1024] = 0xc3;
    require(cart.read_nametable(0x2000, ciram) == 0x65 && cart.read_nametable(0x2400, ciram) == 0x65 &&
            cart.read_nametable(0x2800, ciram) == 0xc3, "388 inhibits ROM nametables and extended mirroring");
}

void multicart_358_sizes() {
    auto cart = load_multicart(358, 0x80000); // The JY-016/JY-113 PCB has 512 KiB of PRG-ROM.
    write(cart, 0xd003, 7);
    write(cart, 0xd803, 0);
    require(read(cart, 0xffff) == 63, "Mapper 358 mirrors its fixed bank on a 512 KiB ROM");
    write(cart, 0x9000, 0x9d);
    write(cart, 0xa000, 1);
    constexpr unsigned small[]{1000, 884, 826, 925};
    constexpr unsigned large[]{744, 628, 826, 925};
    for (unsigned mode = 0; mode < 4; ++mode) {
        write(cart, 0xd000, mode << 3);
        write(cart, 0xd003, 7);
        require(chr_page(cart) == small[mode], "Mapper 358 applies the 256 KiB CHR mask after mode scaling");
        write(cart, 0xd003, 0x27);
        require(chr_page(cart) == large[mode], "Mapper 358 applies the 512 KiB CHR mask after mode scaling");
    }
}

void chr_latches_across_modes() {
    auto cart = load({.mapper = 209, .chr_size = 0x8000});
    write(cart, 0x9002, 1);
    write(cart, 0x9004, 2);
    write(cart, 0x9006, 3);
    write(cart, 0xd003, 0x80);
    const auto read_ppu = [&](std::uint16_t address) {
        return cart.read_ppu({address, PpuBusPhase::Read, PpuFetch::CpuData, 0, 0, 0}, {});
    };

    require(read_ppu(0x0fe8) == 3 && read_ppu(0x1fef) == 7,
            "Latch triggers still read through the current 8 KiB CHR bank");
    write(cart, 0xd000, 0x08);
    require(read_ppu(0x0000) == 4 && read_ppu(0x1000) == 12,
            "Returning to 4 KiB banking uses the latches set in 8 KiB mode");

    write(cart, 0xd000, 0x10);
    read_ppu(0x0fdf);
    read_ppu(0x1fd8);
    write(cart, 0xd000, 0x08);
    require(read_ppu(0x0000) == 0 && read_ppu(0x1000) == 8,
            "Returning to 4 KiB banking uses the latches cleared in 2 KiB mode");
}

void nametables_and_ram() {
    for (const auto mapper : {35u, 90u, 209u, 211u}) {
        auto cart = load({.mapper = mapper, .chr_size = 0x40000, .format = RomFormat::INes});
        require((cart.peek_cpu(0x6000).mask != 0) == (mapper == 35), "Only legacy mapper 35 implies WRAM");
        write(cart, 0xd001, 0x01);
        write(cart, 0xb000, 0x89);
        write(cart, 0xb001, 0x00);
        std::array<std::uint8_t, 2048> ciram{};
        ciram[0] = 0x34;
        ciram[1024] = 0x48;
        require(cart.read_nametable(0x2000, ciram) == (mapper == 211 ? 0x89 : 0x34),
                "Mapper 211 alone forces advanced nametables without enabling them");
        write(cart, 0xd001, 0x09);
        require(cart.read_nametable(0x2000, ciram) == (mapper == 90 ? 0x34 : mapper == 211 ? 0x89 : 0x48),
                "Extended mirroring routes CIRAM independently of nametable ROM");
        write(cart, 0xd000, 0x20);
        require(cart.read_nametable(0x2000, ciram) == (mapper == 90 ? 0x34 : 0x89) &&
                cart.read_nametable(0x2400, ciram) == 0x34, "Selected ROM nametables except on mapper 90");
        write(cart, 0xd002, 0x80);
        require(cart.read_nametable(0x2000, ciram) == (mapper == 90 ? 0x34 : 0x48),
                "D002 bit 7 inverts the per-table CIRAM/ROM selector");
        write(cart, 0xd000, 0x60);
        require(cart.write_nametable(0x2000, 0x52, ciram), "ROM nametable writes still reach CIRAM");
        require(cart.read_nametable(0x2000, ciram) == (mapper == 90 ? 0x52 : 0x89) &&
                ciram[mapper == 90 ? 0 : 1024] == 0x52, "Global ROM reads with separate CIRAM write mapping");
    }
    auto cart = load({.mapper = 35, .chr_size = 0, .chr_ram = 7});
    require(cart.peek_cpu(0x6000).mask == 0, "NES 2.0 mapper 35 uses the NES 2.0 PRG-RAM fields");
    cart.write_chr(0, 0x7c);
    require(cart.read_chr(0) == 0, "CHR-RAM is protected on power");
    write(cart, 0xd002, 0x40);
    cart.write_chr(0, 0x7c);
    require(cart.read_chr(0) == 0x7c, "D002 enables CHR-RAM writes");
    for (const auto mapper : {35u, 90u, 209u, 211u}) {
        std::string error;
        require(!cart.load(make_rom({.mapper = mapper, .submapper = 1}).bytes, error) &&
                error.ends_with("submapper 1"), "Unassigned submapper is rejected");
    }
}

void misc_registers() {
    auto cart = load({.mapper = 90});
    require(cart.dip_count() == 2 && cart.set_dip(2) && !cart.set_dip(4), "Two configurable DIP bits");
    for (const auto a : {0x5000, 0x5400, 0x5c00})
        require(cart.peek_cpu(a).resolve(0x55) == 0x95, "DIP aliases drive only D7 and D6");
    require(cart.peek_cpu(0x5004).mask == 0, "Other DIP addresses are not decoded");
    write(cart, 0x5bf8, 0xc7);
    write(cart, 0x5801, 0xab);
    for (unsigned i = 0; i < 7; ++i) cart.clock_m2(i);
    require(read(cart, 0x5801) != (0xc7 * 0xab >> 8), "Multiplier has not completed after seven M2 cycles");
    cart.clock_m2(7);
    require(read(cart, 0x5800) == (0xc7 * 0xab & 0xff) && read(cart, 0x5801) == (0xc7 * 0xab >> 8),
            "Multiplier exposes both bytes after eight M2 cycles");
    write(cart, 0x5802, 0xff);
    write(cart, 0x5802, 3);
    require(read(cart, 0x5802) == 2, "Accumulator wraps at eight bits");
    write(cart, 0x5803, 0x9b);
    cart.reset();
    require(read(cart, 0x5803) == 0x9b && read(cart, 0x5802) == 0, "Test register clears accumulator and survives reset");
    cart.power();
    require(read(cart, 0x5803) == 0, "Cold power clears test register");
}

void irq_sources() {
    for (unsigned source = 0; source < 4; ++source) {
        auto cart = load({.mapper = 209});
        const auto ppu = [&](unsigned address, PpuBusPhase phase) {
            cart.ppu_bus({std::uint16_t(address), phase, PpuFetch::CpuData, 0, 0, 0});
        };
        write(cart, 0xc801, 0x44 | source);
        write(cart, 0xc006, 0xa5);
        write(cart, 0xc004, 0xa3);
        write(cart, 0xc005, 0x5a);
        write(cart, 0xc003, 0);
        unsigned m2_cycle = 1;
        const auto clock = [&] {
            switch (source) {
            case 0: cart.clock_m2(m2_cycle++); break;
            case 1: ppu(0, PpuBusPhase::Address); ppu(0x1000, PpuBusPhase::Address); break;
            case 2: ppu(0x0030, PpuBusPhase::Read); break;
            case 3: write(cart, 0x0010, 0x11); break;
            }
        };
        clock();
        ppu(0x1000, PpuBusPhase::Write);
        ppu(0x1000, PpuBusPhase::Address);
        if (source != 0) cart.clock_m2(0);
        if (source != 3) write(cart, 0x0010, 0x11);
        require(!cart.irq(), "Only the selected source clocks the prescaler");
        clock();
        require(cart.irq(), "The second selected event overflows the IRQ counter");
        write(cart, 0xc802, 0xff);
        require(!cart.irq(), "C002 acknowledges a level IRQ");
    }
    auto cart = load({.mapper = 211});
    write(cart, 0xc001, 0x80);
    write(cart, 0xc004, 1);
    write(cart, 0xc005, 0);
    cart.clock_m2(0);
    write(cart, 0xc000, 1);
    cart.clock_m2(1);
    require(!cart.irq(), "Disabled counter does not advance; decrement to zero is not underflow");
    cart.clock_m2(2);
    require(cart.irq(), "Down mode wraps the full prescaler and IRQ counter");
    write(cart, 0xc000, 0);
    write(cart, 0xc001, 0x40);
    write(cart, 0xc005, 0xff);
    write(cart, 0xc003, 0);
    cart.clock_m2(3);
    require(!cart.irq(), "Disabling the IRQ clears both the IRQ line and prescaler");
}

void m2_enable_edge() {
    for (const std::uint8_t reg : {0, 3}) {
        auto rom = make_rom({.mapper = 209});
        std::ranges::copy(Bytes{
            0xa9, 0x44, 0x8d, 0x01, 0xc0, // Count up, 3-bit prescaler, M2 source
            0xa9, 0x07, 0x8d, 0x04, 0xc0,
            0xa9, 0xff, 0x8d, 0x05, 0xc0,
            0xa9, 0x01, 0x8d, reg, 0xc0,  // One M2 rise from overflow
            0xea, 0xea, 0x4c, 0x16, 0x80
        }, rom.prg().begin());
        rom.prg()[0x7ffc] = 0;
        rom.prg()[0x7ffd] = 0x80;
        Runner run(rom.bytes);
        const auto trace = run.cycles(28);
        const auto enable = std::ranges::find(trace.writes, 0xc000 + reg, &BusWrite::address);
        require(enable != trace.writes.end() && trace.irq_edges.size() == 1 &&
                trace.irq_edges.front() == IrqEdge{enable->cycle + 1, true},
                "A preloaded M2 timer asserts on the cycle after the enable write");
    }
}

void save_state() {
    auto rom = make_rom({.mapper = 209});
    std::ranges::copy(Bytes{
        0xa9, 0x18, 0x8d, 0x00, 0xd0, // CHR mode 3
        0xa9, 0x04, 0x8d, 0x00, 0x90, // CHR bank 4
        0xa9, 0xc7, 0x8d, 0x00, 0x58,
        0xa9, 0xab, 0x8d, 0x01, 0x58,
        0xea, 0xea, 0xea, 0xea, 0xea, 0x4c, 0x19, 0x80
    }, rom.prg().begin());
    rom.prg()[0x7ffc] = 0;
    rom.prg()[0x7ffd] = 0x80;
    Runner run(rom.bytes);
    run.cycles(25);
    require(run.ppu(0) == 4 && run.nes.set_dip(3), "Program changed CHR bank and ASIC exposes DIP settings");
    const auto checkpoint = run.save();
    run.cycles(16);
    const auto later = run.save();
    const auto product = run.cpu(0x5801);
    require(product == (0xc7 * 0xab >> 8), "Synthetic CPU program completed multiplication");
    require(run.nes.set_dip(0), "DIP setting can be changed");
    run.restore(checkpoint);
    require(run.nes.dip_value() == 3 && run.ppu(0) == 4, "State restores DIP settings and CHR banking");
    run.cycles(16);
    require(run.cpu(0x5801) == product && run.save() == later, "In-flight multiplier state replays exactly");
}
}

int main() {
    try {
        banking();
        multicart_banking();
        multicart_388_banking();
        sc871115c_banking();
        sc871115c_warm_reset();
        sc871115c_nametable_writes();
        multicart_358_sizes();
        chr_latches_across_modes();
        nametables_and_ram();
        misc_registers();
        irq_sources();
        m2_enable_edge();
        save_state();
        std::cout << "J.Y. ASIC mapper tests passed\n";
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
