#include "common/cheat.hpp"
#include "nes/nes.hpp"

#include <array>
#include <cassert>
#include <iostream>

int main() {
    std::string err;

    // 6-letter NES Game Genie roundtrip
    const auto gg6 = nespole::encode_nes_game_genie(0x9123, 0x42);
    assert(gg6.size() == 6);
    const auto dec6 = nespole::decode_cheat_code(gg6, false, err);
    assert(dec6.has_value());
    assert(dec6->rules.size() == 1);
    assert(dec6->rules[0].address == 0x9123);
    assert(dec6->rules[0].value == 0x42);
    assert(!dec6->rules[0].compare.has_value());

    // 8-letter NES Game Genie roundtrip
    const auto gg8 = nespole::encode_nes_game_genie(0xC456, 0xAD, 0xEA);
    assert(gg8.size() == 8);
    const auto dec8 = nespole::decode_cheat_code(gg8, false, err);
    assert(dec8.has_value());
    assert(dec8->rules.size() == 1);
    assert(dec8->rules[0].address == 0xC456);
    assert(dec8->rules[0].value == 0xAD);
    assert(dec8->rules[0].compare == 0xEA);

    // Multi-code & raw RAM override
    const auto multi = nespole::decode_cheat_code("075A:09+" + gg6, false, err);
    assert(multi.has_value());
    assert(multi->rules.size() == 2);
    assert(multi->rules[0].kind == nespole::CheatKind::RamOverride);
    assert(multi->rules[0].address == 0x075A);
    assert(multi->rules[0].value == 0x09);

    // SNES PAR & GG
    const auto snes_par = nespole::decode_cheat_code("7E0DBE09", true, err);
    assert(snes_par.has_value());
    assert(snes_par->rules[0].kind == nespole::CheatKind::RamOverride);
    assert(snes_par->rules[0].address == 0x7E0DBE);
    assert(snes_par->rules[0].value == 0x09);

    const auto snes_gg = nespole::decode_cheat_code("C222-D4DD", true, err);
    assert(snes_gg.has_value());
    assert(snes_gg->rules[0].kind == nespole::CheatKind::CpuBusOverride);

    // Live NES CPU bus override & RAM override test
    std::vector<std::uint8_t> rom(16 + 16384, 0xEA); // NOP fill
    rom[0] = 'N'; rom[1] = 'E'; rom[2] = 'S'; rom[3] = 0x1A;
    rom[4] = 1; // 16K PRG
    // Reset vector -> $8000 (mirrored at $C000)
    // At $8000: LDA $8010; STA $0010; JMP $8000
    const std::size_t base = 16;
    rom[base + 0] = 0xAD; rom[base + 1] = 0x10; rom[base + 2] = 0x80; // LDA $8010
    rom[base + 3] = 0x85; rom[base + 4] = 0x10;                       // STA $10
    rom[base + 5] = 0x4C; rom[base + 6] = 0x00; rom[base + 7] = 0x80; // JMP $8000
    rom[base + 0x10] = 0x11;                                          // Original ROM value at $8010
    rom[base + 0x3FFC] = 0x00; rom[base + 0x3FFD] = 0x80;

    nespole::nes::Nes nes;
    assert(nes.load_rom(rom, err));
    nes.run_frame();
    assert(nes.peek(0x0010) == 0x11);

    const auto patch_code = nespole::encode_nes_game_genie(0x8010, 0x77, 0x11);
    const auto patch_decoded = nespole::decode_cheat_code(patch_code + "+0020:99", false, err);
    assert(patch_decoded.has_value());
    nes.set_cheats(patch_decoded->rules);
    nes.run_frame();
    assert(nes.peek(0x0010) == 0x77);
    assert(nes.peek(0x0020) == 0x99);

    std::cout << "Cheat subsystem tests passed\n";
    return 0;
}
