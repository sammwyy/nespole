#include "nes/board.hpp"
#include "nes/mapper_registry.hpp"
#include "nes/mmc1.hpp"
#include "nes/mmc3.hpp"
#include "nes/vrc2_vrc4.hpp"
#include "nes/state_archive.hpp"

#include <iterator>
#include <utility>

namespace nespole::nes {

std::unique_ptr<Mapper> make_blaze_vrc1(const RomHeader& header);
std::unique_ptr<Mapper> make_blaze_vrc7(const RomHeader& header);

namespace {

class BlazeMmc1 final : public CloneableMapper<BlazeMmc1, Mmc1> {
public:
    using CloneableMapper::CloneableMapper;
    unsigned surom_bank() const { return banks_[0] & 0x10; }
    bool surom_ram_enabled() const { return !(banks_[2] & 0x10); }
};

class BlazeMmc3 final : public CloneableMapper<BlazeMmc3, Mmc3> {
public:
    using CloneableMapper::CloneableMapper;
    unsigned prg_register_mask() const override { return 0x7f; }
    bool ciram_page(std::uint16_t a) const { return chr_bank(a & 0x1fff) & 0x80; }
};

enum class Slot {
    Mmc1, Surom, Axrom, Cnrom, Smb2j, Mmc4, Uxrom, Mmc2, Uorom, Gnrom, ColorDreams, Nanjing,
    Mmc3, Txsrom, Vrc2, Vrc4, Vrc6, Vrc1, Vrc7, Vrc3, Fme7,
};

Slot select_slot(unsigned submapper, unsigned mode) {
    switch ((submapper << 4) | mode) {
    case 0x00: case 0x32: return Slot::Mmc1;
    case 0x01: return Slot::Surom;
    case 0x04: case 0x06: case 0x14: case 0x16: return Slot::Axrom;
    case 0x05: case 0x15: return Slot::Cnrom;
    case 0x07: return Slot::Smb2j;
    case 0x08: return Slot::Mmc4;
    case 0x09: case 0x17: case 0x37: return Slot::Uxrom;
    case 0x0a: return Slot::Mmc2;
    case 0x0b: return Slot::Uorom;
    case 0x0c: case 0x1c: return Slot::Gnrom;
    case 0x0d: case 0x1d: return Slot::ColorDreams;
    case 0x0e: case 0x1e: return Slot::Nanjing;
    case 0x12: return Slot::Txsrom;
    case 0x20: case 0x22: return Slot::Vrc2;
    case 0x21: case 0x23: return Slot::Vrc4;
    case 0x30: case 0x31: return Slot::Vrc6;
    case 0x40: return Slot::Vrc1;
    case 0x41: return Slot::Vrc7;
    case 0x44: return Slot::Vrc3;
    case 0x50: return Slot::Fme7;
    default: return Slot::Mmc3;
    }
}

// The 509-in-1 menu's serial lookup maps runs of menu indices to contiguous title IDs.
unsigned title_id(unsigned index) {
    constexpr std::pair<unsigned, unsigned> runs[]{
        {0u, 7u}, {66u, 0u}, {68u, 73u}, {86u, 4u}, {87u, 91u}, {126u, 2u},
        {128u, 130u}, {138u, 5u}, {139u, 140u}, {236u, 238u}, {253u, 256u}, {254u, 6u},
        {255u, 257u}, {346u, 349u}, {506u, 512u}
    };
    for (auto it = std::rbegin(runs); it != std::rend(runs); ++it)
        if (index >= it->first) return it->second + (index - it->first);
    return 0;
}

class BlazePro final : public Mapper {
public:
    explicit BlazePro(const RomHeader& header) : Mapper(header), chip_header_(header) {}
    std::unique_ptr<Mapper> clone() const override { return std::make_unique<BlazePro>(*this); }
    BlazePro(const BlazePro& other)
        : Mapper(other), chip_header_(other.chip_header_), regs_(other.regs_), custom_(other.custom_),
          serial_(other.serial_), timer_(other.timer_), extra_(other.extra_), latch_(other.latch_),
          tx_mirror_(other.tx_mirror_), serial_bit_(other.serial_bit_), serial_command_(other.serial_command_),
          serial_clock_(other.serial_clock_), serial_out_(other.serial_out_), ppu_a13_(other.ppu_a13_),
          ppu_a9_(other.ppu_a9_), chip_(other.chip_ ? other.chip_->clone() : nullptr) {}

    void power() override {
        regs_ = {};
        regs_[7] = 0xff0f;
        extra_ = submapper_ == 1 ? 0x10 : 0;
        serial_bit_ = serial_command_ = 0;
        serial_clock_ = serial_out_ = false;
        activate(false);
    }
    void reset() override { power(); }
    bool legacy_work_ram() const override { return true; }
    bool ram_enabled() const override {
        switch (slot()) {
        case Slot::Surom:
            return static_cast<const BlazeMmc1&>(*chip_).surom_ram_enabled();
        case Slot::Mmc1: case Slot::Mmc3: case Slot::Txsrom: case Slot::Vrc7:
            return chip_->ram_enabled();
        default: return true;
        }
    }
    bool ram_write_protected() const override {
        return (slot() == Slot::Mmc3 || slot() == Slot::Txsrom) && chip_->ram_write_protected();
    }

    MemoryMapping cpu_mapping(std::uint16_t a, const CartridgeMemory& memory, MemoryOperation op) const override {
        if (a >= 0x6000 && a < 0x8000 && slot() == Slot::Fme7) {
            auto mapping = chip_->cpu_mapping(a, memory, op);
            if (mapping.region == MemoryRegion::PrgRom) {
                const auto mask = fme7_prg_mask();
                auto bank = ((mapping.offset >> 13) & mask) | (outer_bank() & ~mask);
                mapping.offset = bank_index(bank, 0x2000, a) % prg_size_;
            }
            return mapping;
        }
        return Mapper::cpu_mapping(a, memory, op);
    }

    std::size_t prg_index(std::uint16_t a) const override {
        const unsigned f = flags();
        const unsigned outer = outer_bank();
        const auto bank = [&](unsigned inner, unsigned mask, unsigned shift) {
            return bank_index((inner & mask) | ((outer >> shift) & ~mask), 0x2000u << shift, a);
        };
        const auto chip_bank = [&](unsigned shift) { return unsigned(chip_->prg_index(a) >> (13 + shift)); };
        switch (slot()) {
        case Slot::Mmc1: {
            const unsigned mask = f & 2 ? (f & 8 ? 3 : 7) : 15;
            return bank_index((chip_bank(1) & mask) | (((outer >> 1) | (f & 6)) & ~mask), 0x4000, a);
        }
        case Slot::Surom:
            return bank(chip_bank(1) | static_cast<const BlazeMmc1&>(*chip_).surom_bank(), 31, 1);
        case Slot::Axrom:
            return bank(latch_, (mode() == 6 || (regs_[7] & 0x20)) ? 15 : f & 2 ? 3 : 7, 2);
        case Slot::Cnrom:
            if (f & 2) return bank_index(((outer >> 1) & ~15u) | ((custom_[2] << 1) & 14) | (f & 1),
                                         0x4000, a);
            return bank_index((outer >> 2) | (custom_[2] & 7), 0x8000, a);
        case Slot::Smb2j: {
            const std::array banks{4u, 5u, custom_[2] & 7u, 7u};
            return bank_index(outer | (f & 8) | banks[(a >> 13) & 3], 0x2000, a);
        }
        case Slot::Mmc4: return bank(chip_bank(1), f & 2 ? 7 : 15, 1);
        case Slot::Uxrom: case Slot::Uorom: {
            const bool unrom = slot() == Slot::Uorom || (f & 8);
            const unsigned mask = slot() == Slot::Uorom || (submapper_ == 1 && !(f & 2)) ? 31 : f & 2 ? 7 : 15;
            return bank(a & 0x4000 ? mask : unrom ? latch_ : custom_[2], mask, 1);
        }
        case Slot::Mmc2: return bank(chip_bank(0), 15, 0);
        case Slot::Gnrom: case Slot::ColorDreams: {
            const unsigned mask = f & 8 ? 1 : 3;
            return bank_index((((outer >> 2) | ((f >> 1) & 2)) & ~mask) |
                              ((slot() == Slot::Gnrom ? latch_ >> 4 : latch_) & mask), 0x8000, a);
        }
        case Slot::Nanjing:
            return bank_index((outer >> 2) | ((custom_[2] << 4) & 0x30) | (custom_[0] & 15) |
                              (custom_[3] & 4 ? 0 : 3), 0x8000, a);
        case Slot::Mmc3: case Slot::Txsrom: {
            const unsigned mask = f & 8 ? (f & 4 ? (f & 2 ? (extra_ & 2 ? 7 : 15) : 31) : 63) : 127;
            return bank_index((chip_bank(0) & mask) | ((outer | (extra_ & 1 ? 12 : 0)) & ~mask), 0x2000, a);
        }
        case Slot::Vrc2: case Slot::Vrc4: case Slot::Vrc6:
            return bank(chip_bank(0), f & 2 ? 15 : 31, 0);
        case Slot::Vrc1: case Slot::Vrc7:
            return bank(chip_bank(0), f & 8 ? (f & 4 ? (f & 2 ? 15 : 31) : 63) : 127, 0);
        case Slot::Vrc3: return bank(chip_bank(1), 7, 1);
        case Slot::Fme7: return bank(chip_bank(0), fme7_prg_mask(), 0);
        }
        return 0;
    }

    std::size_t chr_index(std::uint16_t a) const override {
        switch (slot()) {
        case Slot::Surom: return chip_->chr_index(a) & 0x1fff;
        case Slot::Mmc3: case Slot::Vrc6:
            return chip_->chr_index(a) & ((mode() == 1) ? 0x1ffff : 0x3ffff);
        case Slot::Vrc7:
            return chip_->chr_index(a);
        case Slot::Txsrom: case Slot::Fme7:
            return chip_->chr_index(a) & ((slot() == Slot::Fme7 && (flags() & 8)) ? 0x3ffff : 0x1ffff);
        case Slot::Cnrom: return bank_index(custom_[0] & (flags() & 2 ? 3 : 15), 0x2000, a);
        case Slot::Uxrom: return bank_index(flags() & 8 ? 0 : (custom_[0] >> 1) & 15, 0x2000, a);
        case Slot::Gnrom: return bank_index(latch_ & 15, 0x2000, a);
        case Slot::ColorDreams: return bank_index(latch_ >> 4, 0x2000, a);
        default: return chip_ ? chip_->chr_index(a) : a;
        }
    }
    Mirror mirror() const override {
        switch (slot()) {
        case Slot::Axrom: return flags() & 8 ? hv_mirror(flags() >> 2) : one_screen(latch_ & 0x10);
        case Slot::Cnrom: return flags() & 8 ? hv_mirror(flags() >> 2) : one_screen(custom_[1] & 0x10);
        case Slot::Uxrom: return flags() & 8 ? hv_mirror(flags() >> 2) : hv_mirror(custom_[0]);
        case Slot::Gnrom: case Slot::ColorDreams: return hv_mirror(regs_[7] >> 4);
        case Slot::Txsrom:
            if (tx_mirror_ == 2) return one_screen(static_cast<const BlazeMmc3&>(*chip_).ciram_page(0));
            if (tx_mirror_ == 3) return Mirror::Upper;
            return hv_mirror(tx_mirror_);
        case Slot::Vrc3: case Slot::Nanjing: case Slot::Smb2j: case Slot::Uorom: return hv_mirror(flags() >> 2);
        default: return chip_ ? chip_->mirror() : Mirror::Vertical;
        }
    }
    MemoryMapping nametable_mapping(std::uint16_t a, MemoryOperation op) const override {
        if (slot() == Slot::Txsrom && tx_mirror_ == 2) {
            const auto page = static_cast<const BlazeMmc3&>(*chip_).ciram_page(a);
            return {MemoryRegion::Ciram, bank_index(page, 0x400, a), MemoryAccess::ReadWrite};
        }
        if (slot() != Slot::Vrc6) return Mapper::nametable_mapping(a, op);
        auto mapping = chip_->nametable_mapping(a, op);
        if (mapping.region == MemoryRegion::ChrRom && mode() == 1) mapping.offset &= 0x1ffff;
        return mapping;
    }
    std::optional<MemoryMapping> ppu_read_mapping(const PpuBusEvent& event, const CartridgeMemory& memory) override {
        if (slot() != Slot::Nanjing || event.address >= 0x2000 || !(custom_[0] & 0x80)) return std::nullopt;
        return chr_mapping((event.address & 0xfff) | (ppu_a9_ ? 0x1000 : 0), memory, MemoryOperation::Read);
    }

    CpuBusValue cpu_peek(std::uint16_t a, CpuBusValue mapped) const override {
        if (a == 0x5030) return {2, 0xff};
        if (a == 0x5301 || a == 0x5601) return {std::uint8_t(serial_out_ ? 0x80 : 0), 0x80};
        return mapped;
    }
    void write_memory_register(std::uint16_t a, std::uint8_t v, std::uint64_t cycle, CartridgeMemory& memory) override {
        if (a >= 0x5000 && a < 0x6000) {
            if (slot() == Slot::Nanjing && a < 0x5400) custom_[(a >> 8) & 3] = v;
            write_supervisor(a, v);
        } else if (a >= 0x8000 && chip_) {
            if ((slot() == Slot::Mmc3 || slot() == Slot::Txsrom) && (a & 0xe001) == 0xa000) tx_mirror_ = v & 3;
            chip_->write_memory_register(a, v, cycle, memory);
        } else if (a >= 0x8000) {
            write_latch(a, v);
        }
    }
    void chr_read(std::uint16_t a) override { if (chip_) chip_->chr_read(a); }
    void ppu_bus(const PpuBusEvent& event, CartridgeMemory& memory) override {
        if (chip_) chip_->ppu_bus(event, memory);
        if (slot() == Slot::Nanjing) {
            const bool a13 = event.address & 0x2000;
            if (a13 && !ppu_a13_) ppu_a9_ = event.address & 0x200;
            ppu_a13_ = a13;
        }
    }
    void clock_m2(std::uint64_t cycle, CartridgeMemory& memory) override {
        if (chip_) chip_->clock_m2(cycle, memory);
        if (slot() == Slot::Smb2j && custom_[0]) timer_ = (timer_ + 1) & 0x1fff;
    }
    bool irq() const override { return chip_ ? chip_->irq() : slot() == Slot::Smb2j && (timer_ & 0x1000); }
    float audio() const override { return chip_ ? chip_->audio() : 0.f; }
    float sample_audio() override { return chip_ ? chip_->sample_audio() : 0.f; }

private:
    unsigned flags() const { return regs_[7] & 15; }
    unsigned mode() const { return (regs_[7] >> 4) & 15; }
    Slot slot() const { return select_slot(submapper_, mode()); }
    unsigned fme7_prg_mask() const { return flags() & 2 ? (extra_ & 2 ? 7 : 15) : 31; }
    unsigned outer_bank() const {
        const unsigned high = submapper_ == 1 ? (unsigned(extra_) << 9) : (unsigned(regs_[6]) << 1);
        return (high & 0x2000) | ((regs_[7] >> 3) & 0x1fe0) | ((regs_[7] << 4) & 0x10);
    }
    static Mirror one_screen(bool upper) { return upper ? Mirror::Upper : Mirror::Lower; }

    void activate(bool keep_mirroring) {
        if (!keep_mirroring) tx_mirror_ = 0;
        custom_ = {};
        timer_ = latch_ = 0;
        ppu_a13_ = ppu_a9_ = false;
        chip_ = make_chip();
        if (chip_) {
            chip_->power();
            if (slot() == Slot::Mmc3 || slot() == Slot::Txsrom) chip_->write_prg(0xa000, tx_mirror_, 0);
        }
    }
    std::unique_ptr<Mapper> make_chip() const {
        auto h = chip_header_;
        h.format = RomFormat::Nes2;
        h.submapper = 0;
        h.prg_rom_size = 0x100000;
        h.nametable_layout = NametableLayout::Vertical;
        switch (slot()) {
        case Slot::Mmc1: case Slot::Surom:
            h.mapper = 1;
            h.prg_rom_size = 0x40000;
            return std::make_unique<BlazeMmc1>(h);
        case Slot::Mmc3: case Slot::Txsrom: h.mapper = 4; return std::make_unique<BlazeMmc3>(h);
        case Slot::Mmc2: h.mapper = 9; break;
        case Slot::Mmc4: h.mapper = 10; break;
        case Slot::Vrc2: case Slot::Vrc4: {
            const VrcPins pins = mode() & 2 ? VrcPins{2, 1} : VrcPins{1, 2};
            return std::make_unique<Vrc2Vrc4>(h, VrcBoard{pins, slot() == Slot::Vrc2 ? VrcChip::Vrc2 : VrcChip::Vrc4});
        }
        case Slot::Vrc6: h.mapper = 24; break;
        case Slot::Vrc1: h.mapper = 75; return make_blaze_vrc1(h);
        case Slot::Vrc7: h.mapper = 85; h.submapper = 2; return make_blaze_vrc7(h);
        case Slot::Vrc3: h.mapper = 73; break;
        case Slot::Fme7: h.mapper = 69; break;
        default: return {};
        }
        return find_mapper({h.mapper, h.submapper})->factory(h);
    }
    void write_latch(std::uint16_t a, std::uint8_t v) {
        switch (slot()) {
        case Slot::Cnrom:
            if ((a >> 12) == 9 && !(flags() & 8)) custom_[1] = v;
            else if (a < 0xc000) custom_[0] = v;
            else if (a >= 0xe000) custom_[2] = v;
            break;
        case Slot::Smb2j:
            if (a < 0xc000) {
                custom_[0] = (a & 0x2000) != 0;
                if (!custom_[0]) timer_ = 0;
            } else if (a >= 0xe000) custom_[2] = v;
            break;
        case Slot::Uxrom:
            if (!(flags() & 8)) {
                custom_[a < 0xc000 ? 0 : 2] = v;
                break;
            }
            [[fallthrough]];
        case Slot::Axrom: case Slot::Uorom: case Slot::Gnrom: case Slot::ColorDreams: latch_ = v; break;
        default: break;
        }
    }
    void write_supervisor(std::uint16_t a, std::uint8_t v) {
        const unsigned reg = (a >> 8) & 7;
        if (reg >= 6 && (regs_[6] & 0x8000)) return;
        if (reg == 7 && (a & 2)) {
            extra_ = v;
            return;
        }
        if (a & 1) regs_[reg] = (regs_[reg] & 0xff) | (unsigned(v) << 8);
        else regs_[reg] = (regs_[reg] & 0xff00) | v;
        if (reg == 7 && !(a & 1)) activate(true);
        if ((submapper_ == 0 && a == 0x5301) || (submapper_ == 1 && a == 0x5601))
            serial_pins(v & (submapper_ == 1 ? 0x10 : 4), v & 2, v & 1);
    }
    void serial_pins(bool deselect, bool clock, bool data) {
        if (deselect) serial_bit_ = 0;
        else if (clock && !serial_clock_) {
            if (serial_bit_ < 8) {
                serial_command_ = (serial_command_ << 1) | data;
                if (++serial_bit_ == 8 && (serial_command_ & 0xf0) != 0x50 && (serial_command_ & 0xf0) != 0xa0)
                    serial_bit_ = 0;
            } else {
                const unsigned index = serial_command_ & 15;
                const unsigned mask = 1u << (15 - serial_bit_);
                if ((serial_command_ & 0xf0) == 0xa0) {
                    const auto title = title_id(serial_[0] | serial_[1] | ((serial_[2] & 1) << 8));
                    serial_[index] = (serial_[index] & ~mask) | (data ? mask : 0);
                    serial_out_ = (title >> (index & 1 ? 0 : 8)) & mask;
                } else {
                    serial_out_ = serial_[index] & mask;
                }
                if (++serial_bit_ == 16) serial_bit_ = 0;
            }
        }
        serial_clock_ = clock;
    }
    void sync_state(StateArchive& state) override {
        state.fields(regs_, custom_, serial_, timer_, extra_, latch_, tx_mirror_, serial_bit_, serial_command_,
                     serial_clock_, serial_out_, ppu_a13_, ppu_a9_);
        state.valid &= timer_ < 0x2000 && tx_mirror_ < 4 && serial_bit_ < 16;
        if (!state.valid) return;
        if (!state.output) chip_ = make_chip();
        if (chip_) state.device_record(*chip_);
    }

    const RomHeader chip_header_;
    std::array<std::uint16_t, 8> regs_{};
    std::array<std::uint8_t, 4> custom_{};
    std::array<std::uint8_t, 16> serial_{};
    std::uint16_t timer_{};
    std::uint8_t extra_{}, latch_{}, tx_mirror_{}, serial_bit_{}, serial_command_{};
    bool serial_clock_{}, serial_out_{}, ppu_a13_{}, ppu_a9_{};
    std::unique_ptr<Mapper> chip_;
};

}

std::span<const MapperRegistration> blazepro_registrations() {
    static constexpr MapperRegistration entries[]{
        {{468, 0}, "BlazePro (Nintendo)", make_mapper<BlazePro>},
        {{468, 1}, "BlazePro (MMC3)", make_mapper<BlazePro>},
        {{468, 2}, "BlazePro (VRC2/VRC4)", make_mapper<BlazePro>},
        {{468, 3}, "BlazePro (VRC6)", make_mapper<BlazePro>},
        {{468, 4}, "BlazePro (VRC1/VRC3/VRC7)", make_mapper<BlazePro>},
        {{468, 5}, "BlazePro (FME-7)", make_mapper<BlazePro>},
    };
    return entries;
}

}
