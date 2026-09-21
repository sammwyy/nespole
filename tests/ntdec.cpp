#include "mapper_harness.hpp"

#include <algorithm>
#include <iostream>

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

void write(Cartridge& cart, std::uint16_t address, std::uint8_t value = 0) {
    cart.write_cpu(address, value, 0);
}

std::uint8_t read(const Cartridge& cart, std::uint16_t address) {
    return cart.peek_cpu(address).resolve(0xff);
}

bool horizontal(const Cartridge& cart) { return cart.nametable(0x2400) == 0; }

void caltron() {
    auto rom = make_rom({.mapper = 41, .prg_size = 0x40000, .chr_size = 0x20000, .format = RomFormat::INes});
    rom.prg()[6 * 0x8000] = 2;
    auto cart = load(rom);
    write(cart, 0x67be, 0xff);
    require(read(cart, 0xa000) == 25 && cart.read_chr(0) == 96 && horizontal(cart),
            "Caltron outer latch selects 32 KiB PRG, upper CHR bits and CIRAM");
    write(cart, 0x8000, 3);
    require(cart.read_chr(0) == 112, "Caltron inner latch sees CPU data AND the ROM byte");
    write(cart, 0x6001);
    write(cart, 0x8000, 1);
    write(cart, 0x6807);
    require(read(cart, 0x8000) == 4 && cart.read_chr(0) == 16 && !horizontal(cart),
            "Caltron masks $6800+ and retains inner CHR bits while disabled");
    require(cart.peek_cpu(0x6001).mask == 0, "Caltron outer latch addresses do not drive reads");
    cart.reset();
    require(read(cart, 0x8000) == 0 && cart.read_chr(0) == 0 && !horizontal(cart),
            "Caltron clears both latches on warm reset");
}

void powerful() {
    for (unsigned sub : {0, 1}) {
        auto rom = make_rom({.mapper = 63, .submapper = sub, .prg_size = sub ? 0x200000u : 0x300000u,
                             .chr_size = 0, .chr_ram = 7});
        for (std::size_t bank = 0; bank < rom.prg_size / 0x4000; ++bank)
            rom.prg()[bank * 0x4000 + 1] = bank;
        auto cart = load(rom);
        write(cart, 0xf00d, 0xff);
        require(read(cart, 0x8001) == 3 && read(cart, 0xc001) == 3 && horizontal(cart),
                "Powerful board mirrors the selected 16 KiB page");
        cart.write_chr(0x1234, 0x5a);
        write(cart, 0x800e | (sub ? 0x200 : 0x400));
        cart.write_chr(0x1234, 0x66);
        require(read(cart, 0x8001) == 2 && read(cart, 0xc001) == 3 &&
                cart.read_chr(0x1234) == 0x5a && !horizontal(cart),
                "Powerful wiring variants select 32 KiB mode and protect CHR-RAM");
        write(cart, 0x820d);
        require(read(cart, 0x8001) == (sub ? 3 : 131),
                "A9 is a PRG select on 63.0 but a CHR protect bit on 63.1");
        cart.reset();
        cart.write_chr(0x1234, 0x88);
        require(read(cart, 0x8001) == 0 && cart.read_chr(0x1234) == 0x88 && !horizontal(cart),
                "Powerful reset returns to the menu and unlocks CHR RAM");
    }
    auto cart = load(make_rom({.mapper = 63, .prg_size = 0xc000, .chr_size = 0, .format = RomFormat::INes}));
    write(cart, 0x800e);
    require(read(cart, 0x8000) == 4 && cart.peek_cpu(0xc000).mask == 0 &&
            cart.read_cpu(0xc000, 0x69).resolve(0x69) == 0x69,
            "An unpopulated PRG half floats instead of wrapping to another chip");
    write(cart, 0x800c);
    require(cart.peek_cpu(0x8000).mask == 0 && cart.peek_cpu(0xffff).mask == 0,
            "A missing 16 KiB PRG page floats in both mirrored windows");
}

void super_gun() {
    auto cart = load(make_rom({.mapper = 81, .prg_size = 0x10000, .chr_size = 0x8000}));
    write(cart, 0x900b, 0);
    write(cart, 0x6000, 0xff);
    require(read(cart, 0x8000) == 4 && read(cart, 0xc000) == 6 &&
            cart.read_chr(0) == 24 && horizontal(cart),
            "Super Gun uses address pins for both banks and ignores the $6000 write and CPU data");
}

void mapper112() {
    auto rom = make_rom({.mapper = 112, .prg_size = 0x40000, .chr_size = 0x80000, .prg_ram = 7});
    auto chr = rom.chr();
    for (std::size_t bank = 0; bank < 512; ++bank) chr[bank * 0x400 + 1] = bank >> 8;
    auto cart = load(rom);
    write(cart, 0x9ffe, 0xe0);
    write(cart, 0xbffe, 0x13);
    write(cart, 0x8000, 1);
    write(cart, 0xa000, 0x16);
    write(cart, 0xa001, 0x1a);
    require(read(cart, 0x8000) == 19 && read(cart, 0xa000) == 22 &&
            read(cart, 0xc000) == 30 && read(cart, 0xffff) == 31,
            "112 uses the low selector bits, mirrors even register addresses and ignores odd writes");
    write(cart, 0x8000, 2);
    write(cart, 0xa000, 0x17);
    write(cart, 0x8000, 3);
    write(cart, 0xa000, 0x29);
    write(cart, 0xdffe, 0xa0);
    require(cart.read_chr(0) == 22 && cart.read_chr(0x400) == 23 &&
            cart.read_chr(0x800) == 40 && cart.read_chr(0xc00) == 41 &&
            cart.read_chr(0x1001) == 0 && cart.read_chr(0x1401) == 1 &&
            cart.read_chr(0x1801) == 0 && cart.read_chr(0x1c01) == 1,
            "112 aligns the two CHR pairs and supplies a distinct A18 bit to each upper slot");
    write(cart, 0xe002, 1);
    write(cart, 0x6123, 0x59);
    require(horizontal(cart) && read(cart, 0x6123) == 0x59 && !cart.irq(), "112 mirroring, work RAM and no IRQ");
    auto legacy = load(make_rom({.mapper = 112, .format = RomFormat::INes}));
    write(legacy, 0x7fff, 0x3c);
    require(read(legacy, 0x7fff) == 0x3c, "112 legacy header supplies 8 KiB work RAM");
}

void ntdec_five() {
    auto rom = make_rom({.mapper = 174, .prg_size = 0x20000, .chr_size = 0x10000});
    for (std::size_t base = 0; base < rom.prg_size; base += 0x4000) {
        const std::array<std::uint8_t, 8> program{
            0xa9, 0xff, 0x8d, 0x57, 0xff, 0x4c, 0x05, 0xe1,
        };
        std::copy(program.begin(), program.end(), rom.prg().begin() + base + 0x2100);
        rom.prg()[base + 0x3ffc] = 0x00;
        rom.prg()[base + 0x3ffd] = 0xe1;
    }
    Runner run(rom.bytes);
    const auto boot = run.save();
    const auto trace = run.cycles(18);
    require(std::ranges::any_of(trace.writes, [](auto event) {
                return event.address == 0xff57 && event.value == 0xff;
            }) && run.cpu(0x8000) == 10 && run.cpu(0xc000) == 10 && run.ppu(0) == 24,
            "174 synthetic CPU program switches both PRG windows and CHR by address");
    const auto selected = run.save();
    run.restore(boot);
    require(run.cpu(0x8000) == 0 && run.ppu(0) == 0, "174 restores power-on mapping");
    run.restore(selected);
    require(run.cpu(0xc000) == 10 && run.ppu(0) == 24 && run.cycles(12).writes.empty(),
            "174 restores the latch and resumes running in the selected bank");

    auto cart = load(rom);
    write(cart, 0xa0d7);
    require(read(cart, 0x8000) == 8 && read(cart, 0xc000) == 10 && horizontal(cart),
            "174 32 KiB mode takes CPU A14 instead of the low bank bit");
    cart.reset();
    require(read(cart, 0xc000) == 10 && horizontal(cart), "174 warm reset retains the selected game");
    cart.power();
    require(read(cart, 0xc000) == 0 && !horizontal(cart), "174 power restores menu bank and mirroring");
}

void tc112() {
    auto cart = load(make_rom({.mapper = 193, .prg_size = 0x40000, .chr_size = 0x40000, .flags = 1, .prg_ram = 7}));
    write(cart, 0x7ff8, 0x13);
    write(cart, 0x6ff9, 0x35);
    write(cart, 0x654a, 0x67);
    write(cart, 0x7003, 0xb4);
    write(cart, 0x6004, 1);
    write(cart, 0x6005, 0xff);
    write(cart, 0x8003, 0);
    require(read(cart, 0x8000) == 20 && read(cart, 0xa000) == 29 &&
            read(cart, 0xc000) == 30 && read(cart, 0xe000) == 31 &&
            cart.read_chr(0) == 16 && cart.read_chr(0xc00) == 19 &&
            cart.read_chr(0x1000) == 52 && cart.read_chr(0x1800) == 102 && horizontal(cart),
            "TC-112 decodes $6000-$7FFF mirrors and aligned 4/2/2 KiB CHR windows");
    require(cart.peek_cpu(0x7003).mask == 0 && !cart.irq(), "TC-112 has no work RAM or IRQ");
}

void n625092() {
    for (unsigned sub : {0, 1}) {
        const auto a20 = sub ? 0x100 : 0x200;
        const auto unrom = sub ? 0x200 : 0x100;
        auto cart = load(make_rom({.mapper = 221, .submapper = sub, .prg_size = 0x200000, .chr_size = 0}));
        write(cart, 0x8001 | a20 | 0x60);
        write(cart, 0xd005);
        require(read(cart, 0x8000) == 186 && read(cart, 0xc000) == 186 && horizontal(cart),
                "N625092 combines outer A17-A20 with an independent inner register");
        write(cart, 0x8002 | a20 | 0x60);
        require(read(cart, 0x8000) == 184 && read(cart, 0xc000) == 186 && !horizontal(cart),
                "N625092 NROM-256 aligns the 32 KiB window");
        write(cart, 0x8000 | a20 | unrom | 0x60);
        require(read(cart, 0xc000) == (sub ? 190 : 186),
                "N625092 variant 1 enables UNROM independently of the NROM-256 pin");
        cart.write_chr(0x1fff, 0x82);
        write(cart, 0x8002 | a20 | unrom | 0x60 | (sub ? 0x400 : 0));
        if (!sub) write(cart, 0xf00d);
        cart.write_chr(0x1fff, 0xc7);
        require(read(cart, 0x8000) == 186 && read(cart, 0xc000) == 190 && cart.read_chr(0x1fff) == 0x82,
                "N625092 UNROM fixes the last page within the selected group and CHR protection follows wiring");
        cart.reset();
        cart.write_chr(0x1fff, 0xc7);
        require(read(cart, 0x8000) == 0 && read(cart, 0xc000) == 0 && cart.read_chr(0x1fff) == 0xc7,
                "N625092 resets bank latches and releases CHR write protection");
    }
    auto cart = load(make_rom({.mapper = 221, .prg_size = 0x80000, .chr_size = 0}));
    write(cart, 0x8200);
    require(cart.peek_cpu(0x8000).mask == 0 && cart.peek_cpu(0xffff).mask == 0,
            "N625092 unpopulated outer ROM bank leaves the PRG bus floating");
}

void ntd03() {
    auto cart = load(make_rom({.mapper = 290, .prg_size = 0x80000, .chr_size = 0x40000}));
    write(cart, 0xbfc5, 0xff);
    require(read(cart, 0x8000) == 30 && read(cart, 0xc000) == 30 &&
            cart.read_chr(0) == 232 && horizontal(cart), "NTD-03 selects mirrored 16 KiB PRG and split CHR bits");
    write(cart, 0xbf45, 0);
    write(cart, 0x7fff, 0xff);
    require(read(cart, 0x8000) == 28 && read(cart, 0xc000) == 30 && cart.read_chr(0) == 232,
            "NTD-03 ignores A6 in 32 KiB mode and ignores writes below $8000");
    cart.reset();
    require(read(cart, 0x8000) == 0 && read(cart, 0xc000) == 2 && cart.read_chr(0) == 0 && !horizontal(cart),
            "NTD-03 warm reset returns to the menu");
}

void tf1201() {
    auto cart = load(make_rom({.mapper = 298, .prg_size = 0x40000, .chr_size = 0x80000}));
    write(cart, 0x8000, 5);
    write(cart, 0x9001, 2);
    write(cart, 0x9000, 1);
    write(cart, 0xb001, 3);
    write(cart, 0xb003, 0x12);
    require(read(cart, 0x8000) == 30 && read(cart, 0xc000) == 5 &&
            cart.read_chr(0x400) == 0x23 && horizontal(cart), "TF1201 uses the VRC4b PRG and CHR register pins");
    std::uint64_t cycle = 0;
    const auto irq_write = [&](std::uint16_t address, std::uint8_t value) {
        cart.write_cpu(address, value, cycle);
        cart.clock_m2(cycle++);
    };
    irq_write(0xf000, 0x0f);
    irq_write(0xf002, 0x0f);
    irq_write(0xf001, 6);
    irq_write(0xf003, 0);
    require(!cart.irq(), "TF1201 acknowledges a pending cycle IRQ");
    cart.clock_m2(cycle++);
    require(cart.irq(), "TF1201 acknowledge does not clear IRQ enable when the repeat bit is zero");
    irq_write(0xf001, 1);
    irq_write(0xf003, 0);
    cart.clock_m2(cycle++);
    require(!cart.irq(), "TF1201 acknowledge does not enable IRQ when the repeat bit is one");
    cart.reset();
    require(!cart.irq() && read(cart, 0x8000) == 0 && cart.read_chr(0x400) == 0,
            "TF1201 reset clears the VRC4 banks and IRQ");
}

void ntdec_2779() {
    auto cart = load(make_rom({.mapper = 385, .prg_size = 0x20000, .chr_size = 0, .chr_ram = 7}));
    cart.write_chr(0x1fff, 0x51);
    write(cart, 0xfaeb, 0xff);
    require(read(cart, 0x8000) == 10 && read(cart, 0xc000) == 10 && horizontal(cart) &&
            cart.read_chr(0x1fff) == 0x51, "2779 mirrors a 16 KiB bank and leaves CHR RAM unbanked");
    cart.reset();
    require(read(cart, 0xc000) == 0 && !horizontal(cart) && cart.read_chr(0x1fff) == 0x51,
            "2779 reset clears the latch without clearing CHR RAM");
}

void caltron_nine() {
    auto cart = load(make_rom({.mapper = 389, .prg_size = 0x80000, .chr_size = 0x40000}));
    write(cart, 0x8fdd, 0xff);
    write(cart, 0x9ff8, 0xff);
    write(cart, 0xaf02, 0xff);
    require(read(cart, 0x8000) == 44 && read(cart, 0xc000) == 46 &&
            cart.read_chr(0) == 240 && horizontal(cart), "Caltron 9-in-1 combines banks in NROM mode");
    write(cart, 0x9ffa);
    require(read(cart, 0x8000) == 44 && read(cart, 0xc000) == 46 && cart.read_chr(0) == 240,
            "Caltron 9-in-1 mode pin does not change the CHR bank");
    write(cart, 0xffff);
    require(read(cart, 0x8000) == 46 && read(cart, 0xc000) == 46 && cart.read_chr(0) == 248,
            "Caltron 9-in-1 selects the inner UNROM page and fixes the upper window");
    cart.reset();
    require(read(cart, 0x8000) == 0 && read(cart, 0xc000) == 2 && cart.read_chr(0) == 0 && !horizontal(cart),
            "Caltron 9-in-1 reset clears all three latches");
}

void th2348() {
    auto rom = make_rom({.mapper = 437, .prg_size = 0x100000, .chr_size = 0, .chr_ram = 7});
    rom.prg()[40 * 0x4000 + 1] = 5;
    auto cart = load(rom);
    write(cart, 0x5fbd, 0x02);
    require(read(cart, 0x8000) == 80 && read(cart, 0xc000) == 94 && horizontal(cart) &&
            !cart.peek_cpu(0x5fbd).mask, "TH2348 outer latch uses the address, with no readback");
    write(cart, 0x8001, 7);
    write(cart, 0x6ff0, 7);
    cart.write_chr(0x0123, 0x66);
    require(read(cart, 0x8000) == 90 && read(cart, 0xc000) == 94 && cart.read_chr(0x0123) == 0x66,
            "TH2348 inner latch sees the ANDed ROM and CPU data and leaves CHR RAM unbanked");
    cart.reset();
    require(read(cart, 0x8000) == 0 && read(cart, 0xc000) == 14 && !horizontal(cart) && cart.read_chr(0x0123) == 0x66,
            "TH2348 reset returns to the first UNROM block");
}

void n625836() {
    auto rom = make_rom({.mapper = 455, .prg_size = 0x80000, .chr_size = 0x80000, .flags = 1});
    for (unsigned bank = 0; bank < 512; ++bank) rom.chr()[bank * 0x400 + 1] = bank >> 8;
    auto cart = load(rom);
    write(cart, 0x8000, 6);
    write(cart, 0x8001, 5);
    write(cart, 0x8000, 2);
    write(cart, 0x8001, 0x12);
    write(cart, 0x5524);
    require(read(cart, 0x8000) == 53 && read(cart, 0xe000) == 63 &&
            cart.read_chr(0x1000) == 0x92 && cart.read_chr(0x1001) == 1,
            "N625836 uses both outer address lines for 128 KiB MMC3 windows");
    write(cart, 0x5527);
    require(read(cart, 0x8000) == 37 && read(cart, 0xe000) == 63 &&
            cart.read_chr(0x1000) == 0x12 && cart.read_chr(0x1001) == 1,
            "N625836 independently substitutes the low outer bit with MMC3 bank bits in 256 KiB mode");
    write(cart, 0x5524, 0x15);
    write(cart, 0x5424, 0xff);
    require(read(cart, 0x8000) == 58 && read(cart, 0xc000) == 58 && !cart.peek_cpu(0x5524).mask,
            "N625836 NROM-128 uses only the decoded register and has no readback");
    write(cart, 0x5524, 0x17);
    write(cart, 0xa000, 1);
    require(read(cart, 0x8000) == 56 && read(cart, 0xc000) == 58 && cart.read_chr(0x1000) == 0x92 &&
            horizontal(cart), "N625836 NROM-256 keeps MMC3 CHR banking and mirroring");
    write(cart, 0xc000, 1);
    write(cart, 0xc001);
    write(cart, 0xe001);
    const auto a12_pulse = [&](std::uint64_t cycle) {
        cart.ppu_bus({0, PpuBusPhase::Address, PpuFetch::None, 0, 0, 0});
        for (int i = 0; i < 3; ++i) cart.clock_m2(cycle + i);
        cart.ppu_bus({0x1000, PpuBusPhase::Address, PpuFetch::None, 0, 0, 0});
    };
    a12_pulse(0);
    require(!cart.irq(), "N625836 MMC3 reload does not assert IRQ until the counter reaches zero");
    a12_pulse(3);
    require(cart.irq(), "N625836 continues clocking the MMC3 IRQ in NROM mode");
    cart.reset();
    require(read(cart, 0x8000) == 0 && read(cart, 0xc000) == 14 && !cart.irq() && !horizontal(cart),
            "N625836 reset restores MMC3 mode and resets the ASIC");
}
}

int main() {
    const std::pair<std::string_view, void (*)()> tests[]{
        {"41 Caltron", caltron}, {"63.0/63.1 Powerful", powerful}, {"81 Super Gun", super_gun},
        {"112 NTDEC", mapper112}, {"174 NTDEC 5-in-1", ntdec_five}, {"193 TC-112", tc112},
        {"221.0/221.1 N625092", n625092},
        {"290 NTD-03", ntd03}, {"298 TF1201", tf1201}, {"385 NTDEC 2779", ntdec_2779},
        {"389 Caltron 9-in-1", caltron_nine}, {"437 TH2348", th2348}, {"455 N625836", n625836},
    };
    bool passed = true;
    for (const auto& [name, test] : tests) {
        try {
            test();
            std::cout << name << ": PASS\n";
        } catch (const std::exception& error) {
            std::cerr << name << ": " << error.what() << '\n';
            passed = false;
        }
    }
    return passed ? 0 : 1;
}
