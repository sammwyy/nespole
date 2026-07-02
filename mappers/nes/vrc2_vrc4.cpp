#include "nes/vrc2_vrc4.hpp"
#include "nes/board.hpp"
#include "nes/mapper_registry.hpp"
#include "nes/state_archive.hpp"

namespace nespole::nes {

namespace {
constexpr VrcPins vrc4a{0x02, 0x04}, vrc4b{0x02, 0x01}, vrc4c{0x40, 0x80},
                  vrc4d{0x08, 0x04}, vrc4e{0x04, 0x08}, vrc4f{0x01, 0x02};

constexpr VrcPins either(VrcPins a, VrcPins b) {
    return {std::uint16_t(a.a0 | b.a0), std::uint16_t(a.a1 | b.a1)};
}

template<VrcPins Pins, VrcChip Chip = VrcChip::Vrc4, VrcMicrowire Microwire = VrcMicrowire::Disabled,
         bool ExternalWram = false>
std::unique_ptr<Mapper> make_vrc(const RomHeader& header) {
    return std::make_unique<Vrc2Vrc4>(header, VrcBoard{Pins, Chip, Microwire, ExternalWram});
}

class Cc21 final : public CloneableMapper<Cc21> {
public:
    explicit Cc21(const RomHeader& header) : CloneableMapper(header), overdump_(header.chr_rom_size == 0x4000) {}

    static bool matches_layout(const RomHeader& header) {
        return header.prg_rom_size == 0x8000 && (header.chr_rom_size == 0x2000 || header.chr_rom_size == 0x4000);
    }
    bool accepts_memory_layout(const RomHeader& header) const override { return matches_layout(header); }
    void reset() override { upper_ = false; }
    std::size_t chr_index(std::uint16_t a) const override { return bank_index(upper_, overdump_ ? 0x2000 : 0x1000, a); }
    Mirror mirror() const override { return upper_ ? Mirror::Upper : Mirror::Lower; }
    bool ram_enabled() const override { return false; }
    void write_prg(std::uint16_t a, std::uint8_t value, std::uint64_t) override {
        upper_ = (a == 0x8000 ? value : a) & 1;
    }

private:
    void sync_state(StateArchive& state) override { state.fields(upper_); }

    bool overdump_, upper_{};
};

std::unique_ptr<Mapper> make_mapper27(const RomHeader& header) {
    // Old iNES headers also used 27 for World Hero, whose ROMs exceed CC-21's layout.
    if (header.format != RomFormat::Nes2 && !Cc21::matches_layout(header)) return make_vrc<vrc4f>(header);
    return std::make_unique<Cc21>(header);
}

class AxeOfFight final : public CloneableMapper<AxeOfFight, Vrc2Vrc4> {
public:
    explicit AxeOfFight(const RomHeader& header) : CloneableMapper(header, {vrc4e, VrcChip::Vrc2}) {}

    void power() override {
        Vrc2Vrc4::reset();
        mirror_ = initial_mirror_;
        counter_ = 0;
        counting_ = false;
    }
    void reset() override {}
    bool ram_enabled() const override { return false; }
    Mirror mirror() const override { return mirror_; }
    void write_prg(std::uint16_t a, std::uint8_t value, std::uint64_t cycle) override {
        switch (a & 0xf00c) {
        case 0xf008: counting_ = true; return;
        case 0xf00c: counting_ = false; counter_ = 0; return;
        case 0x9000: case 0x9004: {
            static constexpr std::array modes{Mirror::Vertical, Mirror::Horizontal, Mirror::Lower, Mirror::Upper};
            mirror_ = modes[value & 3];
            return;
        }
        case 0x9008: case 0x900c: return;
        default: Vrc2Vrc4::write_prg(a, value, cycle);
        }
    }
    void clock_m2(std::uint64_t) override {
        if (counting_) counter_ = (counter_ + 1) & 0x7ff;
    }
    bool irq() const override { return counter_ & 0x400; }

private:
    void sync_state(StateArchive& state) override {
        Vrc2Vrc4::sync_state(state);
        state.fields(mirror_, counter_, counting_);
        state.valid &= mirror_ >= Mirror::Horizontal && mirror_ <= Mirror::Four && counter_ <= 0x7ff;
    }

    Mirror mirror_{};
    std::uint16_t counter_{};
    bool counting_{};
};
}

std::span<const MapperRegistration> vrc2_vrc4_registrations() {
    static constexpr MapperRegistration entries[]{
        {{21, 0}, "VRC4a/c", make_vrc<either(vrc4a, vrc4c)>},
        {{21, 1}, "VRC4a", make_vrc<vrc4a>},
        {{21, 2}, "VRC4c", make_vrc<vrc4c>},
        {{22, 0}, "VRC2a", make_vrc<vrc4b, VrcChip::Vrc2a, VrcMicrowire::Ground>},
        {{23, 0}, "VRC2b/VRC4e/f", make_vrc<either(vrc4f, vrc4e), VrcChip::Vrc4, VrcMicrowire::Loopback>},
        {{23, 1}, "VRC4f", make_vrc<vrc4f>},
        {{23, 2}, "VRC4e", make_vrc<vrc4e>},
        {{23, 3}, "VRC2b", make_vrc<vrc4f, VrcChip::Vrc2, VrcMicrowire::Loopback>},
        {{25, 0}, "VRC2c/VRC4b/d", make_vrc<either(vrc4b, vrc4d), VrcChip::Vrc4, VrcMicrowire::Disabled, true>},
        {{25, 1}, "VRC4b", make_vrc<vrc4b>},
        {{25, 2}, "VRC4d", make_vrc<vrc4d>},
        {{25, 3}, "VRC2c", make_vrc<vrc4b, VrcChip::Vrc2>},
        {{27, 0}, "CC-21 / legacy VRC4", make_mapper27},
        {{524, 0}, "BTL-900218", make_mapper<AxeOfFight>},
    };
    return entries;
}

Vrc2Vrc4::Vrc2Vrc4(const RomHeader& header, VrcBoard board)
    : CloneableMapper(header), board_(board),
      wram_size_(header.prg_ram_size + header.prg_nvram_size),
      legacy_wram_(header.format != RomFormat::Nes2 && vrc4()),
      legacy_vrc2_mirroring_(submapper_ == 0 && (header.mapper == 23 || header.mapper == 25)) {
    if (header.format != RomFormat::Nes2 && (header.battery || (legacy_wram_ && header.trainer)))
        wram_size_ = std::max<std::size_t>(wram_size_, 8192);
    reset();
}

void Vrc2Vrc4::reset() {
    mirror_ = initial_mirror_;
    prg_banks_.fill(0);
    chr_banks_.fill(0);
    swap_prg_ = microwire_latch_ = false;
    // On ambiguous boards with no declared RAM, leave the Microwire pin visible until WRAM is enabled.
    wram_enabled_ = legacy_wram_ && !has_microwire_fallback();
    reset_irq();
}

void Vrc2Vrc4::reset_irq() {
    irq_ = {};
    irq_write_.reset();
}

bool Vrc2Vrc4::accepts_memory_layout(const RomHeader& header) const {
    return header.prg_rom_size >= 0x4000 && Mapper::accepts_memory_layout(header);
}

std::size_t Vrc2Vrc4::prg_index(std::uint16_t a) const {
    return bank_index(prg_bank(a, prg_size_ / 0x2000 - 1), 0x2000, a);
}

std::size_t Vrc2Vrc4::prg_bank(std::uint16_t a, std::size_t last_bank) const {
    const unsigned slot = (a - 0x8000) >> 13;
    if (slot == 3) return last_bank;
    if (slot == 1) return prg_banks_[1];
    return slot == (swap_prg_ ? 2u : 0u) ? prg_banks_[0] : last_bank - 1;
}

std::size_t Vrc2Vrc4::chr_index(std::uint16_t a) const {
    return bank_index(chr_banks_[(a >> 10) & 7] >> (board_.chip == VrcChip::Vrc2a), 0x400, a);
}

MemoryMapping Vrc2Vrc4::cpu_mapping(std::uint16_t a, const CartridgeMemory& memory, MemoryOperation op) const {
    // The VRC4's own RAM decoder covers $6000-$6FFF; 8 KiB boards decode the full window externally.
    if (vrc4() && !board_.external_wram && wram_size_ == 2048 && a >= 0x7000 && a < 0x8000)
        return {};
    return Mapper::cpu_mapping(a, memory, op);
}

CpuBusValue Vrc2Vrc4::cpu_peek(std::uint16_t a, CpuBusValue mapped) const {
    if (a >= 0x6000 && a < 0x7000 && !mapped.mask && has_microwire_fallback())
        return {std::uint8_t(board_.microwire == VrcMicrowire::Loopback && microwire_latch_), 1};
    return mapped;
}

void Vrc2Vrc4::write_memory_register(std::uint16_t a, std::uint8_t value, std::uint64_t cycle,
                                    CartridgeMemory& memory) {
    if (a >= 0x6000 && a < 0x7000 && has_microwire_fallback() && board_.microwire == VrcMicrowire::Loopback &&
        !memory.read(cpu_mapping(a, memory, MemoryOperation::Read)))
        microwire_latch_ = value & 1;
    Mapper::write_memory_register(a, value, cycle, memory);
}

void Vrc2Vrc4::write_prg(std::uint16_t a, std::uint8_t value, std::uint64_t) {
    const unsigned reg = board_.pins.select(a);
    switch (a >> 12) {
    case 8: prg_banks_[0] = value & 31; break;
    case 9:
        if (!vrc4()) mirror_ = hv_mirror(value);
        else if (reg == 0 || (reg == 1 && board_.mirror_on_reg1)) {
            constexpr Mirror modes[]{Mirror::Vertical, Mirror::Horizontal, Mirror::Lower, Mirror::Upper};
            // Wai Wai World writes $FF on VRC2; keep normal one-screen values on ambiguous boards.
            mirror_ = legacy_vrc2_mirroring_ && value == 0xff ? hv_mirror(value) : modes[value & 3];
        } else if (reg == 2) {
            wram_enabled_ = value & 1;
            swap_prg_ = value & 2;
        }
        break;
    case 10: prg_banks_[1] = value & 31; break;
    case 11: case 12: case 13: case 14:
        write_chr_bank(a, value, vrc4() ? 31 : 15);
        break;
    case 15:
        if (vrc4()) irq_write_ = IrqWrite{reg, value};
        break;
    }
}

unsigned Vrc2Vrc4::write_chr_bank(std::uint16_t a, std::uint8_t value, unsigned high_mask) {
    const auto reg = board_.pins.select(a);
    const auto slot = 2 * ((a >> 12) - 11) + (reg >> 1);
    auto& bank = chr_banks_[slot];
    if (reg & 1) bank = (bank & 15) | ((value & high_mask) << 4);
    else bank = (bank & ~15u) | (value & 15);
    return slot;
}

void Vrc2Vrc4::clock_m2(std::uint64_t) {
    irq_.clock();
    // Register writes take effect after the counter tick on the write cycle.
    if (!irq_write_) return;
    const auto [reg, value] = *irq_write_;
    const bool scanline_only = board_.irq_wiring == VrcIrqWiring::Scanline;
    switch (reg) {
    case 0:
        irq_.set_latch_low(value);
        if (scanline_only) irq_.acknowledge(false);
        break;
    case 1:
        irq_.set_latch_high(value);
        if (scanline_only) irq_.acknowledge(false);
        break;
    case 2: irq_.control(scanline_only ? value & 2 : value); break;
    case 3:
        if (!scanline_only) irq_.acknowledge(board_.irq_wiring == VrcIrqWiring::Standard);
        break;
    }
    irq_write_.reset();
}

void Vrc2Vrc4::sync_state(StateArchive& state) {
    state.fields(mirror_, prg_banks_, chr_banks_, swap_prg_, wram_enabled_, microwire_latch_);
    irq_.sync_state(state);
    state.valid &= mirror_ >= Mirror::Horizontal && mirror_ <= Mirror::Four;
}

}
