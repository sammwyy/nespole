#include "nes/cpu.hpp"
#include "nes/nes.hpp"

#include <array>
#include <cstdio>

namespace nespole::nes {
namespace {
enum Flag { C=1, Z=2, I=4, D=8, B=16, U=32, V=64, N=128 };
enum Mode { IMP, ACC, IMM, ZP, ZPX, ZPY, ABS, ABX, ABY, IX, IY, REL, IND };
enum Op {
    BRK, ORA, KIL, SLO, NOP, ASL, PHP, ANC, BPL, CLC, JSR, AND, RLA, BIT, ROL, PLP,
    BMI, SEC, RTI, EOR, SRE, LSR, PHA, ALR, JMP, BVC, CLI, RTS, ADC, RRA, ROR, PLA,
    ARR, BVS, SEI, STA, SAX, STY, STX, DEY, TXA, XAA, BCC, AHX, TYA, TXS, TAS, SHY,
    SHX, LDY, LDA, LDX, LAX, TAY, TAX, LXA, BCS, CLV, TSX, LAS, CPY, CMP, DCP, DEC,
    INY, DEX, AXS, BNE, CLD, CPX, SBC, ISC, INC, INX, BEQ, SED
};
struct Instruction { Op op; Mode mode; };
#define O(op, mode) Instruction{op, mode}
constexpr std::array instructions{
    O(BRK,IMP), O(ORA,IX),  O(KIL,IMP), O(SLO,IX), O(NOP,ZP),  O(ORA,ZP),  O(ASL,ZP),  O(SLO,ZP),
    O(PHP,IMP), O(ORA,IMM), O(ASL,ACC), O(ANC,IMM),O(NOP,ABS), O(ORA,ABS), O(ASL,ABS), O(SLO,ABS),
    O(BPL,REL), O(ORA,IY),  O(KIL,IMP), O(SLO,IY), O(NOP,ZPX), O(ORA,ZPX), O(ASL,ZPX), O(SLO,ZPX),
    O(CLC,IMP), O(ORA,ABY), O(NOP,IMP), O(SLO,ABY),O(NOP,ABX), O(ORA,ABX), O(ASL,ABX), O(SLO,ABX),
    O(JSR,ABS), O(AND,IX),  O(KIL,IMP), O(RLA,IX), O(BIT,ZP),  O(AND,ZP),  O(ROL,ZP),  O(RLA,ZP),
    O(PLP,IMP), O(AND,IMM), O(ROL,ACC), O(ANC,IMM),O(BIT,ABS), O(AND,ABS), O(ROL,ABS), O(RLA,ABS),
    O(BMI,REL), O(AND,IY),  O(KIL,IMP), O(RLA,IY), O(NOP,ZPX), O(AND,ZPX), O(ROL,ZPX), O(RLA,ZPX),
    O(SEC,IMP), O(AND,ABY), O(NOP,IMP), O(RLA,ABY),O(NOP,ABX), O(AND,ABX), O(ROL,ABX), O(RLA,ABX),
    O(RTI,IMP), O(EOR,IX),  O(KIL,IMP), O(SRE,IX), O(NOP,ZP),  O(EOR,ZP),  O(LSR,ZP),  O(SRE,ZP),
    O(PHA,IMP), O(EOR,IMM), O(LSR,ACC), O(ALR,IMM),O(JMP,ABS), O(EOR,ABS), O(LSR,ABS), O(SRE,ABS),
    O(BVC,REL), O(EOR,IY),  O(KIL,IMP), O(SRE,IY), O(NOP,ZPX), O(EOR,ZPX), O(LSR,ZPX), O(SRE,ZPX),
    O(CLI,IMP), O(EOR,ABY), O(NOP,IMP), O(SRE,ABY),O(NOP,ABX), O(EOR,ABX), O(LSR,ABX), O(SRE,ABX),
    O(RTS,IMP), O(ADC,IX),  O(KIL,IMP), O(RRA,IX), O(NOP,ZP),  O(ADC,ZP),  O(ROR,ZP),  O(RRA,ZP),
    O(PLA,IMP), O(ADC,IMM), O(ROR,ACC), O(ARR,IMM),O(JMP,IND), O(ADC,ABS), O(ROR,ABS), O(RRA,ABS),
    O(BVS,REL), O(ADC,IY),  O(KIL,IMP), O(RRA,IY), O(NOP,ZPX), O(ADC,ZPX), O(ROR,ZPX), O(RRA,ZPX),
    O(SEI,IMP), O(ADC,ABY), O(NOP,IMP), O(RRA,ABY),O(NOP,ABX), O(ADC,ABX), O(ROR,ABX), O(RRA,ABX),
    O(NOP,IMM), O(STA,IX),  O(NOP,IMM), O(SAX,IX), O(STY,ZP),  O(STA,ZP),  O(STX,ZP),  O(SAX,ZP),
    O(DEY,IMP), O(NOP,IMM), O(TXA,IMP), O(XAA,IMM),O(STY,ABS), O(STA,ABS), O(STX,ABS), O(SAX,ABS),
    O(BCC,REL), O(STA,IY),  O(KIL,IMP), O(AHX,IY), O(STY,ZPX), O(STA,ZPX), O(STX,ZPY), O(SAX,ZPY),
    O(TYA,IMP), O(STA,ABY), O(TXS,IMP), O(TAS,ABY),O(SHY,ABX), O(STA,ABX), O(SHX,ABY), O(AHX,ABY),
    O(LDY,IMM), O(LDA,IX),  O(LDX,IMM), O(LAX,IX), O(LDY,ZP),  O(LDA,ZP),  O(LDX,ZP),  O(LAX,ZP),
    O(TAY,IMP), O(LDA,IMM), O(TAX,IMP), O(LXA,IMM),O(LDY,ABS), O(LDA,ABS), O(LDX,ABS), O(LAX,ABS),
    O(BCS,REL), O(LDA,IY),  O(KIL,IMP), O(LAX,IY), O(LDY,ZPX), O(LDA,ZPX), O(LDX,ZPY), O(LAX,ZPY),
    O(CLV,IMP), O(LDA,ABY), O(TSX,IMP), O(LAS,ABY),O(LDY,ABX), O(LDA,ABX), O(LDX,ABY), O(LAX,ABY),
    O(CPY,IMM), O(CMP,IX),  O(NOP,IMM), O(DCP,IX), O(CPY,ZP),  O(CMP,ZP),  O(DEC,ZP),  O(DCP,ZP),
    O(INY,IMP), O(CMP,IMM), O(DEX,IMP), O(AXS,IMM),O(CPY,ABS), O(CMP,ABS), O(DEC,ABS), O(DCP,ABS),
    O(BNE,REL), O(CMP,IY),  O(KIL,IMP), O(DCP,IY), O(NOP,ZPX), O(CMP,ZPX), O(DEC,ZPX), O(DCP,ZPX),
    O(CLD,IMP), O(CMP,ABY), O(NOP,IMP), O(DCP,ABY),O(NOP,ABX), O(CMP,ABX), O(DEC,ABX), O(DCP,ABX),
    O(CPX,IMM), O(SBC,IX),  O(NOP,IMM), O(ISC,IX), O(CPX,ZP),  O(SBC,ZP),  O(INC,ZP),  O(ISC,ZP),
    O(INX,IMP), O(SBC,IMM), O(NOP,IMP), O(SBC,IMM),O(CPX,ABS), O(SBC,ABS), O(INC,ABS), O(ISC,ABS),
    O(BEQ,REL), O(SBC,IY),  O(KIL,IMP), O(ISC,IY), O(NOP,ZPX), O(SBC,ZPX), O(INC,ZPX), O(ISC,ZPX),
    O(SED,IMP), O(SBC,ABY), O(NOP,IMP), O(ISC,ABY),O(NOP,ABX), O(SBC,ABX), O(INC,ABX), O(ISC,ABX)
};
#undef O
constexpr std::array mnemonics{
    "BRK","ORA","KIL","SLO","NOP","ASL","PHP","ANC","BPL","CLC","JSR","AND","RLA","BIT","ROL","PLP",
    "BMI","SEC","RTI","EOR","SRE","LSR","PHA","ALR","JMP","BVC","CLI","RTS","ADC","RRA","ROR","PLA",
    "ARR","BVS","SEI","STA","SAX","STY","STX","DEY","TXA","XAA","BCC","AHX","TYA","TXS","TAS","SHY",
    "SHX","LDY","LDA","LDX","LAX","TAY","TAX","LXA","BCS","CLV","TSX","LAS","CPY","CMP","DCP","DEC",
    "INY","DEX","AXS","BNE","CLD","CPX","SBC","ISC","INC","INX","BEQ","SED"
};

bool rmw(Op op) {
    switch (op) {
    case ASL: case LSR: case ROL: case ROR: case INC: case DEC:
    case SLO: case SRE: case RLA: case RRA: case ISC: case DCP: return true;
    default: return false;
    }
}
bool store(Op op) {
    switch (op) {
    case STA: case STX: case STY: case SAX: case SHX: case SHY: case AHX: case TAS: return true;
    default: return false;
    }
}
}

Disassembly Nes::disassemble(std::uint32_t address, const CpuWidths*) const {
    const auto [op, mode] = instructions[peek(address)];
    constexpr std::array sizes{1u,1u,2u,2u,2u,2u,3u,3u,3u,2u,2u,2u,3u};
    constexpr std::array operands{"", " A", " #$%02X", " $%02X", " $%02X,X", " $%02X,Y",
                                  " $%04X", " $%04X,X", " $%04X,Y", " ($%02X,X)",
                                  " ($%02X),Y", " $%04X", " ($%04X)"};
    unsigned value = sizes[mode] > 1 ? peek(address + 1) : 0;
    if (sizes[mode] == 3) value |= unsigned(peek(address + 2)) << 8;
    if (mode == REL) value = (address + 2 + value - (value >= 128 ? 256 : 0)) & 0xffff;
    char operand[24]{};
    if (mode == ACC) operand[1] = 'A', operand[0] = ' ';
    else if (sizes[mode] > 1) std::snprintf(operand, sizeof operand, operands[mode], value);
    return {std::string(mnemonics[op]) + operand, sizes[mode]};
}

void Cpu::power() {
    const bool decimal_enabled = decimal_enabled_;
    *this = {};
    decimal_enabled_ = decimal_enabled;
    p = U | I;
}
void Cpu::sample(Nes& bus) {
    pending_ = sampled_;
    nmi_sample_ = bus.nmi();
    sampled_ = nmi_sample_ || (bus.irq() && !(p & I));
}

std::uint8_t Cpu::read(Nes& bus, std::uint16_t address, bool allow_dma) {
    const auto value = bus.read(address, allow_dma || bus.model() != ConsoleModel::NES_PAL);
    sample(bus);
    return value;
}
void Cpu::write(Nes& bus, std::uint16_t address, std::uint8_t value) {
    bus.write(address, value);
    sample(bus);
}
std::uint8_t Cpu::next(Nes& bus) { return read(bus, pc++); }
void Cpu::push(Nes& bus, std::uint8_t value) { write(bus, 0x100 | sp--, value); }
std::uint8_t Cpu::pop(Nes& bus) { return read(bus, 0x100 | ++sp); }

void Cpu::reset(Nes& bus) {
    jammed = false;
    p |= I;
    read(bus, pc);
    read(bus, pc);
    for (int i = 0; i < 3; ++i) read(bus, 0x100 | sp--);
    const auto lo = read(bus, 0xfffc);
    pc = lo | (read(bus, 0xfffd) << 8);
    pending_ = sampled_ = nmi_sample_ = false;
}

void Cpu::interrupt(Nes& bus, bool brk) {
    if (brk) next(bus);
    else {
        read(bus, pc, true);
        read(bus, pc);
    }
    push(bus, pc >> 8);
    push(bus, pc);
    const bool nmi = bus.nmi();
    if (nmi) bus.clear_nmi();
    push(bus, p | (brk ? B : 0));
    p |= I;
    const auto vector = nmi ? 0xfffa : 0xfffe;
    const auto lo = read(bus, vector);
    pc = lo | (read(bus, vector + 1) << 8);
    pending_ = false;
}

void Cpu::flag(unsigned bit, bool state) {
    if (state) p |= bit;
    else p &= ~bit;
}

void Cpu::nz(std::uint8_t v) {
    p = (p & ~(N | Z)) | (v & N) | (v == 0 ? Z : 0);
}

void Cpu::adc(std::uint8_t v) {
    const unsigned sum = unsigned(a) + v + (p & C);
    if (decimal_enabled_ && (p & D)) {
        unsigned low = (a & 0xf) + (v & 0xf) + (p & C);
        if (low > 9) low += 6;
        unsigned high = (a >> 4) + (v >> 4) + (low > 0xf);
        flag(Z, std::uint8_t(sum) == 0);
        flag(N, high & 8);
        flag(V, (~(a ^ v) & (a ^ (high << 4)) & 0x80) != 0);
        if (high > 9) high += 6;
        flag(C, high > 0xf);
        a = (high << 4) | (low & 0xf);
        return;
    }
    flag(V, (~(a ^ v) & (a ^ sum) & 128) != 0);
    flag(C, sum > 255);
    a = sum;
    nz(a);
}

void Cpu::sbc(std::uint8_t v) {
    if (!decimal_enabled_ || !(p & D)) {
        adc(~v);
        return;
    }
    const int borrow = !(p & C);
    const int diff = int(a) - v - borrow;
    int low = (a & 0xf) - (v & 0xf) - borrow;
    int high = (a >> 4) - (v >> 4) - (low < 0);
    flag(C, diff >= 0);
    flag(V, ((a ^ v) & (a ^ diff) & 0x80) != 0);
    nz(diff);
    if (low < 0) low -= 6;
    if (high < 0) high -= 6;
    a = high * 16 + (low & 0xf);
}

void Cpu::compare(std::uint8_t lhs, std::uint8_t rhs) {
    flag(C, lhs >= rhs);
    nz(lhs - rhs);
}

void Cpu::step(Nes& bus) {
    if (jammed) { read(bus, 0xffff); return; }
    if (pending_) { interrupt(bus, false); return; }

    const auto opcode = read(bus, pc++, true);
    const auto [op, mode] = instructions[bus.decode_opcode(opcode)];
    const auto absolute = [&]() {
        const auto lo = next(bus);
        return std::uint16_t(lo | (next(bus) << 8));
    };
    switch (op) {
    case BRK: interrupt(bus, true); return;
    case KIL: read(bus, pc); jammed = true; return;
    case JSR: {
        const auto lo = next(bus);
        read(bus, 0x100 | sp);
        push(bus, pc >> 8);
        push(bus, pc);
        pc = lo | (next(bus) << 8);
        return;
    }
    case JMP: {
        const auto addr = absolute();
        if (mode == ABS) pc = addr;
        else {
            const auto lo = read(bus, addr);
            pc = lo | (read(bus, (addr & 0xff00) | std::uint8_t(addr + 1)) << 8);
        }
        bus.cpu_jumped();
        return;
    }
    case RTS: case RTI: {
        read(bus, pc);
        read(bus, 0x100 | sp);
        if (op == RTI) p = (pop(bus) & ~B) | U;
        const auto lo = pop(bus);
        pc = lo | (pop(bus) << 8);
        if (op == RTS) next(bus);
        return;
    }
    case PHA: case PHP:
        read(bus, pc); push(bus, op == PHA ? a : p | B); return;
    case PLA: case PLP:
        read(bus, pc);
        read(bus, 0x100 | sp);
        if (op == PLA) { a = pop(bus); nz(a); }
        else p = (pop(bus) & ~B) | U;
        return;
    default: break;
    }

    if (mode == REL) {
        const auto displacement = std::int8_t(next(bus));
        const bool take = op == BPL ? !(p & N) : op == BMI ? p & N :
                          op == BVC ? !(p & V) : op == BVS ? p & V :
                          op == BCC ? !(p & C) : op == BCS ? p & C :
                          op == BNE ? !(p & Z) : p & Z;
        if (take) {
            const auto target = std::uint16_t(pc + displacement);
            const bool before = pending_;
            read(bus, pc);
            if ((pc ^ target) & 0xff00) {
                read(bus, (pc & 0xff00) | (target & 255));
                pending_ = pending_ || before;
            }
            else pending_ = before;
            pc = target;
        }
        return;
    }

    const bool wr = store(op), modify = rmw(op);
    std::uint16_t address = 0, base = 0;
    bool crossed = false, dma_dummy = false;
    std::uint8_t val = 0;
    const auto index = [&](std::uint16_t start, std::uint8_t offset) {
        base = start;
        const auto target = std::uint16_t(start + offset);
        crossed = ((target ^ start) & 0xff00) != 0;
        if (crossed || wr || modify) {
            const auto before = bus.cycles();
            read(bus, (start & 0xff00) | (target & 255));
            dma_dummy = bus.cycles() - before > 1;
        }
        return target;
    };
    switch (mode) {
    case IMP: case ACC: read(bus, pc); val = a; break;
    case IMM: val = next(bus); break;
    case ZP: address = next(bus); break;
    case ZPX: case ZPY:
        address = next(bus); read(bus, address);
        address = std::uint8_t(address + (mode == ZPX ? x : y));
        break;
    case ABS: address = absolute(); break;
    case ABX: case ABY: address = index(absolute(), mode == ABX ? x : y); break;
    case IX: case IY: {
        auto ptr = next(bus);
        if (mode == IX) { read(bus, ptr); ptr += x; }
        const auto lo = read(bus, ptr);
        const auto addr = std::uint16_t(lo | (read(bus, std::uint8_t(ptr + 1)) << 8));
        address = mode == IX ? addr : index(addr, y);
        break;
    }
    default: break;
    }
    if (wr) {
        switch (op) {
        case STA: val = a; break;
        case STX: val = x; break;
        case STY: val = y; break;
        case SAX: val = a & x; break;
        default:
            if (op == TAS) sp = a & x;
            val = op == SHX ? x : op == SHY ? y : a & x;
            if (!dma_dummy) val &= (base >> 8) + 1;
            if (crossed) address = (std::uint16_t(val) << 8) | (address & 255);
            break;
        }
        write(bus, address, val);
        return;
    }
    if (mode != IMM && mode != IMP && mode != ACC) {
        val = read(bus, address);
        if (modify) write(bus, address, val);
    }

    if (modify) {
        const auto carry = p & C;
        switch (op) {
        case ASL: case SLO: case ROL: case RLA:
            flag(C, val & 128);
            val = (val << 1) | ((op == ROL || op == RLA) ? carry : 0);
            break;
        case LSR: case SRE: case ROR: case RRA:
            flag(C, val & 1);
            val = (val >> 1) | ((op == ROR || op == RRA) ? carry << 7 : 0);
            break;
        case DEC: case DCP: --val; break;
        default: ++val; break;
        }
        if (mode == ACC) a = val;
        else write(bus, address, val);
        switch (op) {
        case SLO: a |= val; nz(a); break;
        case SRE: a ^= val; nz(a); break;
        case RLA: a &= val; nz(a); break;
        case RRA: adc(val); break;
        case ISC: sbc(val); break;
        case DCP: compare(a, val); break;
        default: nz(val); break;
        }
        return;
    }

    switch (op) {
    case LDA: a = val; nz(a); break;
    case LDX: x = val; nz(x); break;
    case LDY: y = val; nz(y); break;
    case LAX:
    case LXA: a = x = val; nz(a); break;
    case LAS: a = x = sp = val & sp; nz(a); break;
    case ORA: a |= val; nz(a); break;
    case AND: a &= val; nz(a); break;
    case EOR: a ^= val; nz(a); break;
    case ADC: adc(val); break;
    case SBC: sbc(val); break;
    case CMP: compare(a, val); break;
    case CPX: compare(x, val); break;
    case CPY: compare(y, val); break;
    case BIT: p = (p & ~(N | V | Z)) | (val & (N | V)) | ((a & val) ? 0 : Z); break;
    case ANC: a &= val; nz(a); flag(C, a & N); break;
    case ALR: a &= val; flag(C, a & 1); a >>= 1; nz(a); break;
    case ARR: {
        const auto masked = a & val;
        a = (masked >> 1) | ((p & C) << 7);
        nz(a);
        flag(V, (masked ^ a) & 0x40);
        if (decimal_enabled_ && (p & D)) {
            if ((masked & 0xf) >= 5) a = (a & 0xf0) | ((a + 6) & 0xf);
            const bool carry = (masked & 0xf0) >= 0x50;
            if (carry) a += 0x60;
            flag(C, carry);
        } else flag(C, a & 0x40);
        break;
    }
    case XAA: a = (a | 0xee) & x & val; nz(a); break;
    case AXS: { const auto ax = a & x; flag(C, ax >= val); x = ax - val; nz(x); break; }
    case TAX: x = a; nz(x); break;
    case TAY: y = a; nz(y); break;
    case TSX: x = sp; nz(x); break;
    case TXA: a = x; nz(a); break;
    case TYA: a = y; nz(a); break;
    case TXS: sp = x; break;
    case DEX: --x; nz(x); break;
    case DEY: --y; nz(y); break;
    case INX: ++x; nz(x); break;
    case INY: ++y; nz(y); break;
    case CLC: p &= ~C; break;
    case CLD: p &= ~D; break;
    case CLI: p &= ~I; break;
    case CLV: p &= ~V; break;
    case SEC: p |= C; break;
    case SED: p |= D; break;
    case SEI: p |= I; break;
    default: break;
    }
}

}
