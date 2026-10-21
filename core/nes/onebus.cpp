#include "nes/onebus.hpp"

#include "nes/mapper.hpp"
#include "nes/state_archive.hpp"

namespace nespole::nes {

namespace {
constexpr std::array<std::array<unsigned, 6>, 6> native_chr{{
    {{2, 3, 4, 5, 0, 1}}, {{3, 2, 1, 0, 5, 4}}, {{2, 3, 4, 5, 0, 1}},
    {{1, 0, 5, 4, 2, 3}}, {{4, 1, 2, 0, 5, 3}}, {{3, 2, 1, 0, 0, 1}},
}};

constexpr std::uint8_t swap_bits(std::uint8_t value, unsigned a, unsigned b) {
    const auto bit = ((value >> a) ^ (value >> b)) & 1;
    return value ^ ((bit << a) | (bit << b));
}
}

OneBus::OneBus(unsigned wiring, Profile profile) : wiring_(wiring), profile_(profile) { reset(); }

std::uint16_t OneBus::canonical_ppu_address(std::uint16_t address) {
    return address & ~0xe0;
}

bool OneBus::extended_ppu_register(std::uint16_t address) {
    const auto canonical = canonical_ppu_address(address);
    return canonical >= 0x2010 && canonical <= 0x201f;
}

void OneBus::reset() {
    prg_ = {0, 1, 0xfe};
    chr_ = {0, 2, 4, 5, 6, 7};
    outer_ = prg_middle_ = prg_control_ = chr_intermediate_ = chr_middle_ = select_ = 0;
    port_modes_ = port23_ = dma_control_ = 0;
    encryption_ = wiring_ == 11 ? 0x02 : wiring_ == 12 || wiring_ == 14 ? 0x40 : 0;
    mapper_configuration_ = outer_high_ = 0;
    outer_a27_ = opcode_encrypted_ = next_opcode_encrypted_ = pattern_encrypted_ = false;
    irq_latch_ = irq_count_ = a12_low_m2_ = 0;
    horizontal_ = a12_ = irq_reload_ = irq_enabled_ = irq_ = false;
}

bool OneBus::write(std::uint16_t address, std::uint8_t value) {
    if (address >= 0x8000) {
        if (!mmc3_forwarding()) return false;
        switch (address & 0xe001) {
        case 0x8000: {
            unsigned index = value & 7;
            if (wiring_ == 1 && index < 6) index = 5 - index;
            if (wiring_ == 2 && index >= 6) index ^= 1;
            select_ = (select_ & 0x20) | (value & 0xc0) | index;
            break;
        }
        case 0x8001: {
            const unsigned index = select_ & 7;
            if (index < 6) chr_[index] = value;
            else prg_[index - 6] = value;
            break;
        }
        case 0xa000: horizontal_ = value & 1; break;
        case 0xa001: return false;
        case 0xc000: irq_latch_ = value; break;
        case 0xc001: irq_reload_ = true; break;
        case 0xe000: irq_enabled_ = irq_ = false; break;
        case 0xe001: irq_enabled_ = true; break;
        }
        return true;
    }
    if (extended_ppu_register(address)) address = canonical_ppu_address(address);
    if (address >= 0x2012 && address <= 0x2017) {
        chr_[native_chr[wiring_ < native_chr.size() ? wiring_ : 0][address - 0x2012]] = value;
        return true;
    }
    if (profile_ == Profile::Vt32) {
        switch (address) {
        case 0x411d: mapper_configuration_ = value & 7; return true;
        case 0x411e:
            if ((value & 5) == 5) next_opcode_encrypted_ = true;
            else if (!(value & 5)) next_opcode_encrypted_ = false;
            if ((value & 0xc0) == 0xc0) pattern_encrypted_ = true;
            else if (!(value & 0xc0)) pattern_encrypted_ = false;
            return true;
        case 0x412c: outer_high_ = value & 15; return true;
        case 0x412e: outer_a27_ = value & 1; return true;
        }
    }
    switch (address) {
    case 0x2010: case 0x2011: case 0x2019: case 0x201b: case 0x201c: case 0x201d:
    case 0x201e: case 0x201f: break;
    case 0x2018: chr_intermediate_ = value; break;
    case 0x201a: chr_middle_ = value; break;
    case 0x4034: dma_control_ = value; break;
    case 0x4100: outer_ = value; break;
    case 0x4101: irq_latch_ = value; break;
    case 0x4102: irq_reload_ = true; break;
    case 0x4103: irq_enabled_ = irq_ = false; break;
    case 0x4104: irq_enabled_ = true; break;
    case 0x4105: select_ = value; break;
    case 0x4106: horizontal_ = value & 1; break;
    case 0x4107: case 0x4108: prg_[(address - 0x4107) ^ unsigned(wiring_ == 2)] = value; break;
    case 0x4109: prg_[2] = value; break;
    case 0x410a: prg_middle_ = value; break;
    case 0x410b: prg_control_ = value; break;
    case 0x410d: port_modes_ = value; break;
    case 0x410f: port23_ = value; break;
    case 0x411c:
        if (wiring_ == 11 || wiring_ == 12 || wiring_ == 14) encryption_ = value;
        break;
    case 0x4169:
        if (wiring_ == 13 || wiring_ == 15) encryption_ = value;
        break;
    default: return false;
    }
    return true;
}

std::size_t OneBus::prg_address(std::uint16_t address) const {
    const unsigned slot = (address >> 13) & 3;
    const unsigned index = slot ^ ((slot & 1) ? 0 : ((select_ >> 5) & 2));
    const unsigned inner = index == 3 ? 0xff : index == 2 && !(prg_control_ & 0x40) ? 0xfe : prg_[index];
    return prg_address(address, inner);
}

std::size_t OneBus::prg_address(std::uint16_t address, unsigned inner) const {
    const auto size = prg_control_ & 7;
    const unsigned mask = size == 7 ? 0xff : 0x3f >> size;
    const unsigned bank = (inner & mask) | (prg_middle_ & ~mask) | ((outer_ & 0xf0) << 4);
    return (std::size_t(outer_a27_) << 27) | (std::size_t(outer_high_ & 4) << 24) |
           (std::size_t(outer_high_ & 1) << 25) | (bank << 13) | (address & 0x1fff);
}

std::uint16_t OneBus::chr_inner_address(std::uint16_t address) const {
    return address ^ ((select_ & 0x80) << 5);
}

std::size_t OneBus::chr_address(std::uint16_t address) const {
    const unsigned slot = (chr_inner_address(address) >> 10) & 7;
    const unsigned inner = slot < 4 ? (chr_[slot / 2] & 0xfe) | (slot & 1) : chr_[slot - 2];
    return chr_address(address, inner);
}

std::size_t OneBus::chr_address(std::uint16_t address, unsigned inner) const {
    constexpr std::array shifts{0, 1, 2, 0, 3, 4, 5, 1};
    const unsigned mask = 0xff >> shifts[chr_middle_ & 7];
    const unsigned bank = (inner & mask) | (chr_middle_ & ~mask) |
                          ((chr_intermediate_ & 0x70) << 4) | ((outer_ & 15) << 11);
    return (std::size_t(outer_a27_) << 27) | (std::size_t(outer_high_ & 8) << 23) |
           (std::size_t(outer_high_ & 2) << 24) | (bank << 10) | (address & 0x3ff);
}

std::uint8_t OneBus::opcode(std::uint8_t value) const {
    if (profile_ == Profile::Vt32) return value ^ (opcode_encrypted_ ? 0xa1 : 0);
    switch (wiring_) {
    case 11:
        if (encryption_ & 0x40) value = swap_bits(swap_bits(value, 7, 6), 1, 2);
        if (encryption_ & 0x02) value = swap_bits(value, 5, 4);
        break;
    case 12:
        if (encryption_ & 0x40) value = swap_bits(swap_bits(value, 7, 6), 1, 2);
        break;
    case 13:
        if (!(encryption_ & 1)) value = swap_bits(value, 1, 4);
        break;
    case 14:
        if (encryption_ & 0x40) value = swap_bits(value, 6, 7);
        break;
    case 15:
        if (!(encryption_ & 1)) value = swap_bits(value, 5, 6);
        break;
    }
    return value;
}

std::uint8_t OneBus::pattern(std::uint8_t value) const {
    if (!pattern_encrypted_) return value;
    return swap_bits(swap_bits(swap_bits(swap_bits(value, 0, 4), 1, 2), 3, 7), 5, 6);
}

void OneBus::clock_m2() {
    if (!a12_ && a12_low_m2_ < 3) ++a12_low_m2_;
}

void OneBus::ppu_bus(const PpuBusEvent& event) {
    const bool high = event.address & 0x1000;
    if (high && !a12_) {
        if (!(prg_control_ & 0x80) && a12_low_m2_ == 3) clock_irq();
        a12_low_m2_ = 0;
    }
    a12_ = high;
}

void OneBus::hsync(bool rendering) {
    if (prg_control_ & 0x80) clock_irq(rendering);
}

void OneBus::clock_irq(bool signal) {
    irq_count_ = irq_reload_ || !irq_count_ ? irq_latch_ : irq_count_ - 1;
    irq_reload_ = false;
    if (!irq_count_ && irq_enabled_ && signal) irq_ = true;
}

void OneBus::sync_state(StateArchive& state) {
    state.fields(prg_, chr_, outer_, prg_middle_, prg_control_, chr_intermediate_, chr_middle_, select_,
                 encryption_, port_modes_, port23_, dma_control_, irq_latch_, irq_count_, a12_low_m2_,
                 horizontal_, a12_, irq_reload_, irq_enabled_, irq_);
    state.valid &= a12_low_m2_ <= 3;
    if (profile_ == Profile::Vt32) {
        state.fields(mapper_configuration_, outer_high_, outer_a27_,
                     opcode_encrypted_, next_opcode_encrypted_, pattern_encrypted_);
        state.valid &= mapper_configuration_ <= 7 && outer_high_ <= 15;
    }
}

}
