#include "snes/snes.hpp"

#include <cstdio>

namespace nespole::snes {
namespace {
constexpr const char* format[256] = {
"brk #$%02x","ora ($%02x,x)","cop #$%02x","ora $%02x,s","tsb $%02x","ora $%02x","asl $%02x","ora [$%02x]","php","ora #$%s","asl","phd","tsb $%04x","ora $%04x","asl $%04x","ora $%06x",
"bpl $%04x","ora ($%02x),y","ora ($%02x)","ora ($%02x,s),y","trb $%02x","ora $%02x,x","asl $%02x,x","ora [$%02x],y","clc","ora $%04x,y","inc","tcs","trb $%04x","ora $%04x,x","asl $%04x,x","ora $%06x,x",
"jsr $%04x","and ($%02x,x)","jsl $%06x","and $%02x,s","bit $%02x","and $%02x","rol $%02x","and [$%02x]","plp","and #$%s","rol","pld","bit $%04x","and $%04x","rol $%04x","and $%06x",
"bmi $%04x","and ($%02x),y","and ($%02x)","and ($%02x,s),y","bit $%02x,x","and $%02x,x","rol $%02x,x","and [$%02x],y","sec","and $%04x,y","dec","tsc","bit $%04x,x","and $%04x,x","rol $%04x,x","and $%06x,x",
"rti","eor ($%02x,x)","wdm #$%02x","eor $%02x,s","mvp $%02x, $%02x","eor $%02x","lsr $%02x","eor [$%02x]","pha","eor #$%s","lsr","phk","jmp $%04x","eor $%04x","lsr $%04x","eor $%06x",
"bvc $%04x","eor ($%02x),y","eor ($%02x)","eor ($%02x,s),y","mvn $%02x, $%02x","eor $%02x,x","lsr $%02x,x","eor [$%02x],y","cli","eor $%04x,y","phy","tcd","jml $%06x","eor $%04x,x","lsr $%04x,x","eor $%06x,x",
"rts","adc ($%02x,x)","per $%04x","adc $%02x,s","stz $%02x","adc $%02x","ror $%02x","adc [$%02x]","pla","adc #$%s","ror","rtl","jmp ($%04x)","adc $%04x","ror $%04x","adc $%06x",
"bvs $%04x","adc ($%02x),y","adc ($%02x)","adc ($%02x,s),y","stz $%02x,x","adc $%02x,x","ror $%02x,x","adc [$%02x],y","sei","adc $%04x,y","ply","tdc","jmp ($%04x,x)","adc $%04x,x","ror $%04x,x","adc $%06x,x",
"bra $%04x","sta ($%02x,x)","brl $%04x","sta $%02x,s","sty $%02x","sta $%02x","stx $%02x","sta [$%02x]","dey","bit #$%s","txa","phb","sty $%04x","sta $%04x","stx $%04x","sta $%06x",
"bcc $%04x","sta ($%02x),y","sta ($%02x)","sta ($%02x,s),y","sty $%02x,x","sta $%02x,x","stx $%02x,y","sta [$%02x],y","tya","sta $%04x,y","txs","txy","stz $%04x","sta $%04x,x","stz $%04x,x","sta $%06x,x",
"ldy #$%s","lda ($%02x,x)","ldx #$%s","lda $%02x,s","ldy $%02x","lda $%02x","ldx $%02x","lda [$%02x]","tay","lda #$%s","tax","plb","ldy $%04x","lda $%04x","ldx $%04x","lda $%06x",
"bcs $%04x","lda ($%02x),y","lda ($%02x)","lda ($%02x,s),y","ldy $%02x,x","lda $%02x,x","ldx $%02x,y","lda [$%02x],y","clv","lda $%04x,y","tsx","tyx","ldy $%04x,x","lda $%04x,x","ldx $%04x,y","lda $%06x,x",
"cpy #$%s","cmp ($%02x,x)","rep #$%02x","cmp $%02x,s","cpy $%02x","cmp $%02x","dec $%02x","cmp [$%02x]","iny","cmp #$%s","dex","wai","cpy $%04x","cmp $%04x","dec $%04x","cmp $%06x",
"bne $%04x","cmp ($%02x),y","cmp ($%02x)","cmp ($%02x,s),y","pei $%02x","cmp $%02x,x","dec $%02x,x","cmp [$%02x],y","cld","cmp $%04x,y","phx","stp","jml [$%04x]","cmp $%04x,x","dec $%04x,x","cmp $%06x,x",
"cpx #$%s","sbc ($%02x,x)","sep #$%02x","sbc $%02x,s","cpx $%02x","sbc $%02x","inc $%02x","sbc [$%02x]","inx","sbc #$%s","nop","xba","cpx $%04x","sbc $%04x","inc $%04x","sbc $%06x",
"beq $%04x","sbc ($%02x),y","sbc ($%02x)","sbc ($%02x,s),y","pea #$%04x","sbc $%02x,x","inc $%02x,x","sbc [$%02x],y","sed","sbc $%04x,y","plx","xce","jsr ($%04x,x)","sbc $%04x,x","inc $%04x,x","sbc $%06x,x"
};
constexpr int mode[256] = {
  1, 1, 1, 1, 1, 1, 1, 1, 0, 4, 0, 0, 2, 2, 2, 3,
  6, 1, 1, 1, 1, 1, 1, 1, 0, 2, 0, 0, 2, 2, 2, 3,
  2, 1, 3, 1, 1, 1, 1, 1, 0, 4, 0, 0, 2, 2, 2, 3,
  6, 1, 1, 1, 1, 1, 1, 1, 0, 2, 0, 0, 2, 2, 2, 3,
  0, 1, 1, 1, 8, 1, 1, 1, 0, 4, 0, 0, 2, 2, 2, 3,
  6, 1, 1, 1, 8, 1, 1, 1, 0, 2, 0, 0, 3, 2, 2, 3,
  0, 1, 7, 1, 1, 1, 1, 1, 0, 4, 0, 0, 2, 2, 2, 3,
  6, 1, 1, 1, 1, 1, 1, 1, 0, 2, 0, 0, 2, 2, 2, 3,
  6, 1, 7, 1, 1, 1, 1, 1, 0, 4, 0, 0, 2, 2, 2, 3,
  6, 1, 1, 1, 1, 1, 1, 1, 0, 2, 0, 0, 2, 2, 2, 3,
  5, 1, 5, 1, 1, 1, 1, 1, 0, 4, 0, 0, 2, 2, 2, 3,
  6, 1, 1, 1, 1, 1, 1, 1, 0, 2, 0, 0, 2, 2, 2, 3,
  5, 1, 1, 1, 1, 1, 1, 1, 0, 4, 0, 0, 2, 2, 2, 3,
  6, 1, 1, 1, 1, 1, 1, 1, 0, 2, 0, 0, 2, 2, 2, 3,
  5, 1, 1, 1, 1, 1, 1, 1, 0, 4, 0, 0, 2, 2, 2, 3,
  6, 1, 1, 1, 2, 1, 1, 1, 0, 2, 0, 0, 2, 2, 2, 3
};
}

Disassembly Snes::disassemble(std::uint32_t address, const CpuWidths* widths) const {
    const auto d = debug_state();
    auto w = widths ? *widths : CpuWidths{d.accumulator8,d.index8,d.emulation};
    const auto read = [&](unsigned delta) { return unsigned(peek((address & 0xff0000) | ((address + delta) & 0xffff))); };
    const auto op = read(0), lo = read(1), hi = read(2), bank = read(3);
    const auto arg = (hi << 8) | lo;
    char text[24]{}, immediate[6]{};
    unsigned size = 1;
    switch (mode[op]) {
    case 0: std::snprintf(text,sizeof text,"%s",format[op]); break;
    case 1: size = 2; std::snprintf(text,sizeof text,format[op],lo); break;
    case 2: size = 3; std::snprintf(text,sizeof text,format[op],arg); break;
    case 3: size = 4; std::snprintf(text,sizeof text,format[op],(bank << 16) | arg); break;
    case 4: case 5:
        size = (mode[op] == 4 ? w.accumulator8 : w.index8) || w.emulation ? 2 : 3;
        std::snprintf(immediate,sizeof immediate,size == 2 ? "%02x" : "%04x",size == 2 ? lo : arg);
        std::snprintf(text,sizeof text,format[op],immediate);
        break;
    case 6: size = 2; std::snprintf(text,sizeof text,format[op],(address + 2 + std::int8_t(lo)) & 0xffff); break;
    case 7: size = 3; std::snprintf(text,sizeof text,format[op],(address + 3 + arg) & 0xffff); break;
    case 8: size = 3; std::snprintf(text,sizeof text,format[op],hi,lo); break;
    }
    if ((op == 0xc2 || op == 0xe2) && !w.emulation) {
        if (lo & 0x20) w.accumulator8 = op == 0xe2;
        if (lo & 0x10) w.index8 = op == 0xe2;
    }
    return {text,size,w};
}
}
