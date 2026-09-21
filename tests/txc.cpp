#include "mapper_harness.hpp"
#include "nes/mapper_registry.hpp"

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

void install_boot(RomImage& image, std::span<const std::uint8_t> program, bool all_32k_banks = false) {
    const auto put = [&](std::span<std::uint8_t> tail) {
        std::copy(program.begin(), program.end(), tail.begin() + 0x100);
        tail[0x1ffc] = 0x00;
        tail[0x1ffd] = 0xe1;
    };
    if (all_32k_banks) {
        for (std::size_t end = 0x8000; end <= image.prg_size; end += 0x8000)
            put(image.prg().subspan(end - 0x2000, 0x2000));
    } else {
        put(image.prg().last(0x2000));
    }
}

void mapper_36() {
    auto rom = make_rom({.mapper = 36, .prg_size = 0x20000, .chr_size = 0x20000, .format = RomFormat::INes});
    auto cart = load(rom);

    // Power-on defaults: PRG bank 0, CHR bank 0, readback mask 0x30 (bits 4-5 only).
    require(read(cart, 0x8000) == 0 && cart.read_chr(0) == 0, "Mapper 36 starts on PRG/CHR bank 0");
    require(cart.peek_cpu(0x4100).mask == 0x30 && cart.peek_cpu(0x4100).resolve(0xaa) == 0x8a,
            "Mapper 36 $4100 drives only D4..D5 and leaves other bits open bus");
    require(cart.peek_cpu(0x6000).mask == 0, "Mapper 36 has no PRG-RAM");

    // CHR banking via $4200 (mask $E200).
    write(cart, 0x4200, 0x05);
    require(cart.read_chr(0) == 40, "Mapper 36 $4200 selects 8 KiB CHR bank");
    write(cart, 0x52ff, 0x0b);
    require(cart.read_chr(0) == 88, "Mapper 36 decodes $4200 with mask $E200");

    // Staging ($4102) -> copy ($4100) -> latch PRG ($8000).
    write(cart, 0x4102, 0x20);  // PP = 2
    require((cart.peek_cpu(0x4100).value & 0x30) == 0x00, "Mapper 36 $4102 does not expose PP before $4100 write");
    write(cart, 0x4100, 0x00);  // RR = PP = 2
    require(cart.peek_cpu(0x51ff).resolve(0x00) == 0x20, "Mapper 36 $4100 read returns RR on D4..D5");
    require(read(cart, 0x8000) == 0, "Mapper 36 PRG bank waits for $8000 write");
    write(cart, 0x8000, 0x00);
    require(read(cart, 0x8000) == 8, "Mapper 36 $8000 latches RR into 32 KiB PRG bank 2");

    // Invert mode ($4101 bit 4): RR = ~PP & 3 = ~2 & 3 = 1.
    write(cart, 0x4101, 0x10);
    write(cart, 0x4100, 0x00);
    require(cart.peek_cpu(0x4100).resolve(0x00) == 0x10, "Mapper 36 invert mode copies ~PP to RR");

    // Increment mode ($4103 bit 4): RR = (1 + 1) & 3 = 2, then 3, then wraps to 0.
    write(cart, 0x4103, 0x10);
    write(cart, 0x4100, 0x00);
    require(cart.peek_cpu(0x4100).resolve(0x00) == 0x20, "Mapper 36 increment mode advances RR");
    write(cart, 0x4100, 0x00);
    require(cart.peek_cpu(0x4100).resolve(0x00) == 0x30, "Mapper 36 increment mode reaches 3");
    write(cart, 0x8000, 0x00);
    require(read(cart, 0x8000) == 12, "Mapper 36 latches PRG bank 3");
    write(cart, 0x4100, 0x00);
    require(cart.peek_cpu(0x4100).resolve(0x00) == 0x00, "Mapper 36 RR wraps mod 4");

    // Overlapping decode ($4302 matches both $E200==$4200 and $E100==$4100).
    write(cart, 0x4302, 0x17);
    require(cart.read_chr(0) == 56, "Mapper 36 $4302 updates independent 74175 CHR latch");

    // End-to-end CPU execution + save/restore state.
    const std::vector<std::uint8_t> prog{
        0xa9, 0x03, 0x8d, 0x00, 0x42,  // LDA #$03; STA $4200 -> CHR bank 3
        0xa9, 0x20, 0x8d, 0x02, 0x41,  // LDA #$20; STA $4102 -> PP = 2
        0x8d, 0x00, 0x41,              // STA $4100 -> RR = 2
        0x8d, 0x00, 0x80,              // STA $8000 -> PRG bank 2
        0xad, 0x00, 0x41,              // LDA $4100 -> $20 | open_bus($41 & ~0x30) = $61
        0x85, 0x10,                    // STA $10
        0x4c, 0x15, 0xe1,              // JMP $E115
    };
    install_boot(rom, prog, true);
    Runner run(rom.bytes);
    run.cycles(64);
    require(run.cpu(0x8000) == 8 && run.ppu(0) == 24 && (run.cpu(0x10) & 0x30) == 0x20,
            "Mapper 36 runs end-to-end banking and readback");
    const auto saved = run.save();
    run.nes.power();
    run.restore(saved);
    require(run.cpu(0x8000) == 8 && run.ppu(0) == 24, "Mapper 36 preserves banks across savestate");
}

void mapper_61() {
    // Submapper 0: NTDEC 0324 (128 KiB CHR-ROM, CCCC = bits 11..8, bit 6 ignored).
    {
        auto rom = make_rom({.mapper = 61, .submapper = 0, .prg_size = 0x80000, .chr_size = 0x20000});
        for (std::size_t bank = 0; bank < rom.prg_size / 0x4000; ++bank)
            rom.prg()[bank * 0x4000] = static_cast<std::uint8_t>(bank);
        auto cart = load(rom);
        require(read(cart, 0x8000) == 0 && read(cart, 0xc000) == 1 && !horizontal(cart),
                "Mapper 61.0 starts on NROM-256 bank 0 with vertical mirroring");

        // NROM-256 (N=0), PRG=5, CHR=9, M=1 (Horizontal), c=1 (ignored in submapper 0).
        write(cart, 0x89c5);
        require(read(cart, 0x8000) == 10 && read(cart, 0xc000) == 11 &&
                cart.read_chr(0) == 72 && horizontal(cart),
                "Mapper 61.0 NROM-256 selects 32 KiB PRG, 4-bit CHR, and horizontal mirroring");

        // NROM-128 (N=1), p=1, PRG=3 -> 16 KiB bank 7 mirrored at $8000 and $C000, M=0 (Vertical).
        write(cart, 0x8433);
        require(read(cart, 0x8000) == 7 && read(cart, 0xc000) == 7 &&
                cart.read_chr(0) == 32 && !horizontal(cart),
                "Mapper 61.0 NROM-128 mirrors selected 16 KiB bank and sets vertical mirroring");

        // Warm reset clears address latch.
        cart.reset();
        require(read(cart, 0x8000) == 0 && read(cart, 0xc000) == 1 &&
                cart.read_chr(0) == 0 && !horizontal(cart),
                "Mapper 61.0 warm reset returns to menu bank 0");
    }

    // Submapper 1: NTDEC BS-N032 (256 KiB CHR-ROM, CHR A13 = address bit 6).
    {
        auto rom = make_rom({.mapper = 61, .submapper = 1, .prg_size = 0x80000, .chr_size = 0x40000});
        auto cart = load(rom);
        // CCCC = 6 (bits 11..8), c = 1 (bit 6) -> 8 KiB CHR bank = (6 << 1) | 1 = 13 -> 1 KiB bank 104.
        write(cart, 0x8640);
        require(cart.read_chr(0) == 104, "Mapper 61.1 uses address bit 6 as CHR A13");
        write(cart, 0x8600);
        require(cart.read_chr(0) == 96, "Mapper 61.1 clears CHR A13 when bit 6 is 0");
    }

    // GS-2017 variant with 8 KiB CHR-RAM + savestate round-trip.
    {
        auto rom = make_rom({.mapper = 61, .submapper = 0, .prg_size = 0x40000, .chr_size = 0, .chr_ram = 7});
        const std::vector<std::uint8_t> prog{
            0x8d, 0x92, 0x80,  // STA $8092 -> N=1, p=0, M=1 (H), PRG=2 -> 16 KiB bank 4
            0x4c, 0x03, 0xe1,  // JMP $E103
        };
        install_boot(rom, prog, true);
        Runner run(rom.bytes);
        run.cycles(32);
        require(run.cpu(0x8000) == 8 && run.cpu(0xc000) == 8, "Mapper 61 runs NROM-128 banking on CPU");
        const auto saved = run.save();
        run.nes.reset();
        require(run.cpu(0x8000) == 0 && run.cpu(0xc000) == 2, "Mapper 61 reset restores NROM-256 bank 0");
        run.restore(saved);
        require(run.cpu(0x8000) == 8 && run.cpu(0xc000) == 8, "Mapper 61 savestate restores latch");
    }
}

void mapper_132() {
    auto rom = make_rom({.mapper = 132, .prg_size = 0x10000, .chr_size = 0x8000, .format = RomFormat::INes});
    auto cart = load(rom);

    require(read(cart, 0x8000) == 0 && cart.read_chr(0) == 0, "Mapper 132 starts on bank 0");
    require(cart.peek_cpu(0x4100).mask == 0x0f, "Mapper 132 $4100 drives D0..D3");

    // Write $4102: S=1 (bit 3), PPP=5 (0b101) -> S is immediately visible, RRR still 0.
    write(cart, 0x4102, 0x0d);
    require(cart.peek_cpu(0x4100).resolve(0xa0) == 0xa8,
            "Mapper 132 $4102 exposes S immediately while PPP awaits $4100 write");

    // Set Invert=1 ($4101): S^V flips bit 3 immediately (1 ^ 1 = 0).
    write(cart, 0x4101, 0x01);
    require(cart.peek_cpu(0x4100).resolve(0x00) == 0x00, "Mapper 132 readback XORs S with Invert");

    // Copy with Invert=1: RRR = ~5 & 7 = 2; S unchanged (S^V = 0).
    write(cart, 0x4100, 0x00);
    require(cart.peek_cpu(0x4100).resolve(0x00) == 0x02, "Mapper 132 $4100 copies ~PPP when Invert=1");

    // Clear Invert=0: S^V becomes 1 -> readback 0x0a.
    write(cart, 0x4101, 0x00);
    require(cart.peek_cpu(0x51ff).resolve(0x00) == 0x0a, "Mapper 132 clearing Invert updates S^V immediately");

    // Increment mode ($4103=1): RRR advances 2 -> 3 -> 4 -> 5 -> 6 (PRG=1, CHR=2), S unchanged.
    write(cart, 0x4103, 0x01);
    for (int i = 0; i < 4; ++i) write(cart, 0x4100, 0x00);
    require(cart.peek_cpu(0x4100).resolve(0x00) == 0x0e, "Mapper 132 increment mode advances RRR leaving S intact");

    // Latch at $8000: Output = 6 -> PRG A15 = 1 (bank 1), CHR = 2 (1 KiB bank 16).
    write(cart, 0x8000, 0x00);
    require(read(cart, 0x8000) == 4 && cart.read_chr(0) == 16,
            "Mapper 132 $8000 maps Output bit 2 to PRG A15 and bits 1..0 to CHR A14..A13");

    // Savestate round-trip via Runner.
    const std::vector<std::uint8_t> prog{
        0xa9, 0x07, 0x8d, 0x02, 0x41,  // PPP = 7, S = 0
        0x8d, 0x00, 0x41,              // RRR = 7
        0x8d, 0x00, 0x80,              // Output = 7 -> PRG 1, CHR 3
        0x4c, 0x0b, 0xe1,
    };
    install_boot(rom, prog, true);
    Runner run(rom.bytes);
    run.cycles(48);
    require(run.cpu(0x8000) == 4 && run.ppu(0) == 24, "Mapper 132 executes banking on CPU");
    const auto saved = run.save();
    run.nes.power();
    run.restore(saved);
    require(run.cpu(0x8000) == 4 && run.ppu(0) == 24, "Mapper 132 preserves state across savestate");
}

void mapper_172() {
    auto rom = make_rom({.mapper = 172, .prg_size = 0x8000, .chr_size = 0x8000, .format = RomFormat::INes});
    auto cart = load(rom);

    require(cart.peek_cpu(0x4100).mask == 0x3f && cart.peek_cpu(0x4103).mask == 0x3f,
            "Mapper 172 $4100-$4103 drives D0..D5 with D6..D7 open bus");

    // Write Input via $4102: CPU 0b00'100110 (0x26) -> reversed 6-bit chip order = 0b011001 (0x19: hi=1, lo=9).
    write(cart, 0x4102, 0x26);
    require(cart.peek_cpu(0x4100).resolve(0xc0) == 0xc0,
            "Mapper 172 $4102 does not update Register before $4100 write");

    // Mode=0, Invert=0: $4100 copies Input -> Register (0x19); readback reverses back to 0x26.
    write(cart, 0x4100, 0x00);
    require(cart.peek_cpu(0x4100).resolve(0xc0) == 0xe6, "Mapper 172 $4100 readback reverses D0..D5");

    // Invert=1 ($4101 bit 5): readback inverts chip bits 4-5 (0x19 ^ 0x30 = 0x29 -> rev6 = 0b100101 = 0x25).
    write(cart, 0x4101, 0x20);
    require(cart.peek_cpu(0x4102).resolve(0x00) == 0x25, "Mapper 172 Invert flips chip bits 4-5 on read");

    // Copy with Mode=0, Invert=1: chip bits 0-3 inverted (~9 & 15 = 6), bits 4-5 = 1 -> reg = 0x16.
    // Readback with Invert=1: (0x16 ^ 0x30) = 0x26 -> rev6 = 0b011001 = 0x19.
    write(cart, 0x4100, 0x00);
    require(cart.peek_cpu(0x4100).resolve(0x00) == 0x19, "Mapper 172 $4100 inverts chip bits 0-3 when Invert=1");

    // Latch at $8000 with Invert=1 -> Output = 0x16 (CHR bank = 0x16 & 3 = 2 -> 1 KiB bank 16), Vertical mirroring.
    write(cart, 0x8000, 0x00);
    require(cart.read_chr(0) == 16 && !horizontal(cart),
            "Mapper 172 $8000 latches CHR bank (Output & 3) and Vertical mirroring when Invert=1");

    // Mode=1 ($4103 bit 5), Invert=0: $4100 increments chip bits 0-3 (6 -> 7) leaving bits 4-5 = 1 -> reg = 0x17.
    write(cart, 0x4101, 0x00);
    write(cart, 0x4103, 0x20);
    write(cart, 0x4100, 0x00);
    // Latch at $8000 with Invert=0 -> Output = 0x17 (CHR bank = 3 -> 1 KiB bank 24), Horizontal mirroring.
    write(cart, 0xffff, 0x00);
    require(cart.read_chr(0) == 24 && horizontal(cart),
            "Mapper 172 increment advances CHR bank and $8000 sets Horizontal mirroring when Invert=0");

    // Savestate round-trip via Runner.
    const std::vector<std::uint8_t> prog{
        0xa9, 0x20, 0x8d, 0x02, 0x41,  // Input = rev6(0x20) = 0x01
        0x8d, 0x00, 0x41,              // Register = 0x01
        0x8d, 0x00, 0x80,              // Output = 0x01 -> CHR bank 1, Horizontal
        0x4c, 0x0b, 0xe1,
    };
    install_boot(rom, prog);
    Runner run(rom.bytes);
    run.cycles(48);
    require(run.ppu(0) == 8, "Mapper 172 executes CHR banking on CPU");
    const auto saved = run.save();
    run.nes.power();
    run.restore(saved);
    require(run.ppu(0) == 8, "Mapper 172 preserves state across savestate");
}

void mapper_173() {
    auto rom = make_rom({.mapper = 173, .prg_size = 0x8000, .chr_size = 0x10000, .format = RomFormat::INes});
    auto cart = load(rom);

    // At power-on: Output=0, Invert=0 -> ~Invert = 1 -> CHR bank = (0 & 1) | (1 << 1) = 2 (1 KiB bank 16).
    require(cart.read_chr(0) == 16, "Mapper 173 starts with Invert=0 selecting CHR A14=1 (bank 2)");

    // Setting Invert=1 immediately switches CHR A14 to 0 -> bank 0 (no $8000 write needed).
    write(cart, 0x4101, 0x01);
    require(cart.read_chr(0) == 0, "Mapper 173 $4101 Invert immediately controls ~CHR A14");

    // Stage PPP=3, S=1; Invert=0 -> RRR=3, latch $8000 -> Output=3:
    // bit 0 = 1 (CHR A13), ~Invert = 1 (CHR A14), bit 1 = 1 (CHR A15) -> bank 7 (1 KiB bank 56).
    write(cart, 0x4101, 0x00);
    write(cart, 0x4102, 0x0b);
    require(cart.peek_cpu(0x4100).resolve(0x00) == 0x08, "Mapper 173 exposes S immediately on $4100");
    write(cart, 0x4100, 0x00);
    require(cart.peek_cpu(0x4100).resolve(0x00) == 0x0b, "Mapper 173 reads back SRRR on $4100");
    write(cart, 0x8000, 0x00);
    require(cart.read_chr(0) == 56, "Mapper 173 maps Output bit 0 -> A13, ~Invert -> A14, Output bit 1 -> A15");

    // Flipping Invert=1 switches bank 7 -> bank 5 (1 KiB bank 40) immediately.
    write(cart, 0x4101, 0x01);
    require(cart.read_chr(0) == 40 && cart.peek_cpu(0x4100).resolve(0x00) == 0x03,
            "Mapper 173 toggling Invert updates CHR A14 and S^V readback together");

    // 8 KiB CHR-ROM variant (Xiao Mali): Invert=1 disables CHR-ROM (PPU open bus returns low address byte).
    {
        auto small_chr = make_rom({.mapper = 173, .prg_size = 0x8000, .chr_size = 0x2000, .format = RomFormat::INes});
        small_chr.chr()[0x0123] = 0x99;
        auto small_cart = load(small_chr);
        require(small_cart.read_chr(0x0123) == 0x99, "Mapper 173 8 KiB CHR-ROM reads normally when Invert=0");
        write(small_cart, 0x4101, 0x01);
        require(small_cart.read_chr(0x0123) == 0x23, "Mapper 173 8 KiB CHR-ROM disconnects when Invert=1");
        write(small_cart, 0x4101, 0x00);
        require(small_cart.read_chr(0x0123) == 0x99, "Mapper 173 8 KiB CHR-ROM re-enables when Invert=0");
    }

    // Savestate round-trip via Runner.
    const std::vector<std::uint8_t> prog{
        0xa9, 0x01, 0x8d, 0x02, 0x41,  // PPP = 1
        0x8d, 0x00, 0x41,              // RRR = 1
        0x8d, 0x00, 0x80,              // Output = 1 -> bank (1 | 2) = 3 (1 KiB bank 24)
        0x4c, 0x0b, 0xe1,
    };
    install_boot(rom, prog);
    Runner run(rom.bytes);
    run.cycles(48);
    require(run.ppu(0) == 24, "Mapper 173 executes CHR banking on CPU");
    const auto saved = run.save();
    run.nes.power();
    run.restore(saved);
    require(run.ppu(0) == 24, "Mapper 173 preserves state across savestate");
}

void mapper_189() {
    auto rom = make_rom({.mapper = 189, .prg_size = 0x40000, .chr_size = 0x20000, .format = RomFormat::INes});
    auto cart = load(rom);

    require(read(cart, 0x8000) == 0 && read(cart, 0xe000) == 3, "Mapper 189 starts on 32 KiB PRG bank 0");
    require(cart.peek_cpu(0x6000).mask == 0, "Mapper 189 does not map WRAM at $6000-$7FFF");

    // Original / oversize TXC write at $4132 (upper nibble).
    write(cart, 0x4132, 0x30);
    require(read(cart, 0x8000) == 12 && read(cart, 0xe000) == 15,
            "Mapper 189 $4132 upper nibble selects 32 KiB PRG bank 3");
    write(cart, 0x4132, 0x60);
    require(read(cart, 0x8000) == 24 && read(cart, 0xe000) == 27,
            "Mapper 189 supports oversize 256 KiB PRG via upper nibble");

    // Pirate board writes at $6000-$7FFF (lower nibble or bitwise OR of nibbles).
    write(cart, 0x6000, 0x05);
    require(read(cart, 0x8000) == 20, "Mapper 189 $6000 lower nibble selects 32 KiB PRG bank 5");
    write(cart, 0x7fff, 0x21);
    require(read(cart, 0x8000) == 12, "Mapper 189 ORs upper and lower nibbles for $4020-$7FFF writes");

    // MMC3 CHR banking and mirroring still work.
    write(cart, 0x8000, 0x00);
    write(cart, 0x8001, 0x14);  // 2 KiB bank at $0000 -> 1 KiB banks 20, 21
    write(cart, 0x8000, 0x02);
    write(cart, 0x8001, 0x2a);  // 1 KiB bank at $1000 -> 1 KiB bank 42
    write(cart, 0xa000, 0x01);  // Horizontal mirroring
    require(cart.read_chr(0x0000) == 20 && cart.read_chr(0x0400) == 21 &&
            cart.read_chr(0x1000) == 42 && horizontal(cart),
            "Mapper 189 retains MMC3 CHR banking and mirroring");

    // MMC3 scanline IRQ + savestate round-trip via Runner.
    const std::vector<std::uint8_t> prog{
        0x78,                          // SEI
        0xa9, 0x40, 0x8d, 0x32, 0x41,  // STA $4132 -> PRG bank 4
        0xa9, 0x02, 0x8d, 0x00, 0xc0,  // IRQ latch = 2
        0x8d, 0x01, 0xc0,              // IRQ reload
        0x8d, 0x01, 0xe0,              // IRQ enable
        0xa9, 0x08, 0x8d, 0x00, 0x20,  // PPUCTRL: sprite table $1000 so A12 rises per scanline
        0xa9, 0x18, 0x8d, 0x01, 0x20,  // PPUMASK: enable BG + sprites (takes effect after PPU warmup)
        0x4c, 0x11, 0xe1,              // JMP $E111 (re-writes $2000/$2001 until after warmup)
    };
    install_boot(rom, prog, true);
    Runner run(rom.bytes);
    const auto trace = run.frames(4);
    require(run.cpu(0x8000) == 16 && !trace.irq_edges.empty() && trace.final_irq,
            "Mapper 189 fires MMC3 scanline IRQ while keeping 32 KiB PRG bank");
    const auto saved = run.save();
    run.nes.power();
    run.restore(saved);
    require(run.cpu(0x8000) == 16 && run.nes.mapper_irq(),
            "Mapper 189 preserves PRG bank and IRQ state across savestate");
}

void registry_check() {
    for (MapperKey key : {MapperKey{36, 0}, {61, 0}, {61, 1}, {132, 0}, {172, 0}, {173, 0}, {189, 0}})
        require(find_mapper(key) != nullptr, "Expected TXC batch B75 mapper in registry");
}

}

int main() {
    try {
        registry_check();
        mapper_36();
        mapper_61();
        mapper_132();
        mapper_172();
        mapper_173();
        mapper_189();
        std::cout << "All TXC mapper tests passed.\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "FAIL: " << e.what() << '\n';
        return 1;
    }
}
