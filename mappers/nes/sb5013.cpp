#include "nes/board.hpp"
#include "nes/mapper_registry.hpp"
#include "nes/state_archive.hpp"

namespace nespole::nes {
namespace {

class Sb5013 final : public CloneableMapper<Sb5013> {
public:
    explicit Sb5013(const RomHeader& header) : CloneableMapper(header), rewired_chr_(header.mapper == 540) {
        if (rewired_chr_ && !header.chr_rom_size) chr_ram_size_ = std::max<std::size_t>(chr_ram_size_, 0x80000);
    }

    void power() override {
        prg_ = {};
        chr_ = {};
        outer_ = {};
        m2_counter_ = 0;
        scanline_counter_ = scanline_latch_ = a12_low_m2_ = irq_mode_ = 0;
        reload_ = a12_ = irq_ = false;
    }
    bool ram_enabled() const override { return false; }
    std::size_t prg_index(std::uint16_t a) const override {
        static constexpr std::array masks{0x3f, 0x1f, 0x2f, 0x0f};
        const auto slot = (a >> 13) & 3;
        const auto inner = a >= 0xe000 ? 0xff : prg_[slot];
        const auto base = (outer_[0] & 0x38) << 1;
        return bank_index(base | (inner & masks[outer_[1] & 3]), 0x2000, a);
    }
    MemoryMapping cpu_mapping(std::uint16_t a, const CartridgeMemory& memory, MemoryOperation op) const override {
        if (a >= 0x6000 && a < 0x8000)
            return {MemoryRegion::PrgRom, prg_index(a) % prg_size_};
        return Mapper::cpu_mapping(a, memory, op);
    }
    std::size_t chr_index(std::uint16_t a) const override {
        if (rewired_chr_) {
            static constexpr std::array slots{0, 1, 6, 7};
            return bank_index(chr_[slots[a >> 11]], 0x800, a);
        }
        if (chr_ram_size_) return a;
        const auto base = (outer_[3] & 3) << 7;
        const auto mask = outer_[1] & 0x40 ? 0xff : 0x7f;
        return bank_index(base | (chr_[a >> 10] & mask), 0x400, a);
    }
    Mirror mirror() const override {
        static constexpr std::array mirrors{Mirror::Horizontal, Mirror::Vertical, Mirror::Lower, Mirror::Upper};
        return mirrors[outer_[2] & 3];
    }
    void write_prg(std::uint16_t a, std::uint8_t v, std::uint64_t) override {
        switch (a >> 12) {
        case 8: prg_[a & 3] = v; break;
        case 9: outer_[a & 3] = v; break;
        case 10:
        case 11: chr_[((a >> 10) & 4) | (a & 3)] = v; break;
        case 12: write_irq(a & 3, v); break;
        }
    }
    void clock_m2(std::uint64_t) override {
        if (!a12_ && a12_low_m2_ < 3) ++a12_low_m2_;
        if (!ppu_mode() && enabled() && m2_counter_ && !--m2_counter_) irq_ = true;
    }
    void ppu_bus(const PpuBusEvent& event) override {
        const bool high = event.address & 0x1000;
        if (high && !a12_) {
            if (ppu_mode() && a12_low_m2_ == 3) {
                scanline_counter_ = reload_ || !scanline_counter_ ? scanline_latch_ : scanline_counter_ - 1;
                reload_ = false;
                if (!scanline_counter_ && enabled()) irq_ = true;
            }
            a12_low_m2_ = 0;
        }
        a12_ = high;
    }
    bool irq() const override { return irq_; }

private:
    bool enabled() const { return irq_mode_ & 1; }
    bool ppu_mode() const { return irq_mode_ & 2; }
    bool auto_enable() const { return irq_mode_ & 4; }
    void write_irq(unsigned reg, std::uint8_t v) {
        switch (reg) {
        case 0:
            if (ppu_mode()) reload_ = true;
            else m2_counter_ = (m2_counter_ & 0xff00) | v;
            if (auto_enable()) irq_mode_ &= ~1;
            break;
        case 1:
            if (ppu_mode()) scanline_latch_ = v;
            else m2_counter_ = (m2_counter_ & 0xff) | (v << 8);
            if (auto_enable()) irq_mode_ |= 1;
            break;
        case 2: irq_mode_ = v & 7; break;
        case 3:
            if (auto_enable()) return;
            irq_mode_ = (irq_mode_ & ~1) | (v & 1);
            break;
        }
        irq_ = false;
    }
    void sync_state(StateArchive& state) override {
        state.fields(prg_, chr_, outer_, m2_counter_, scanline_counter_, scanline_latch_,
                     a12_low_m2_, irq_mode_, reload_, a12_, irq_);
        state.valid &= a12_low_m2_ <= 3 && irq_mode_ <= 7;
    }

    bool rewired_chr_;
    std::array<std::uint8_t, 4> prg_{}, outer_{};
    std::array<std::uint8_t, 8> chr_{};
    std::uint16_t m2_counter_{};
    std::uint8_t scanline_counter_{}, scanline_latch_{}, a12_low_m2_{}, irq_mode_{};
    bool reload_{}, a12_{}, irq_{};
};

}

std::span<const MapperRegistration> sb5013_registrations() {
    static constexpr MapperRegistration entries[]{
        {{359, 0}, "BMC-SB-5013", make_mapper<Sb5013>},
        {{540, 0}, "UNL-82112C", make_mapper<Sb5013>},
    };
    return entries;
}

}
