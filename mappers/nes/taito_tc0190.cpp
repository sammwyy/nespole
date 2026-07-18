#include "nes/board.hpp"
#include "nes/mapper_registry.hpp"
#include "nes/state_archive.hpp"

namespace nespole::nes {
namespace {

constexpr std::uint8_t a12_filter_m2 = 3;

class TaitoTc0190 final : public CloneableMapper<TaitoTc0190> {
public:
    explicit TaitoTc0190(const RomHeader& header)
        : CloneableMapper(header), tc0690_(header.mapper == 48) { power(); }

    void power() override {
        mirror_ = initial_mirror_;
        prg_ = {0, 1};
        chr_ = {0, 1, 4, 5, 6, 7};
        irq_latch_ = irq_counter_ = a12_low_m2_ = irq_delay_ = 0;
        a12_ = irq_reload_ = irq_enabled_ = irq_ = false;
    }

    std::size_t prg_index(std::uint16_t address) const override {
        const unsigned slot = (address - 0x8000) >> 13;
        const auto bank = slot < 2 ? prg_[slot] : prg_size_ / 0x2000 - (4 - slot);
        return bank_index(bank, 0x2000, address);
    }

    std::size_t chr_index(std::uint16_t address) const override {
        if (address < 0x1000) return bank_index(chr_[address >> 11], 0x800, address);
        return bank_index(chr_[(address >> 10) - 2], 0x400, address);
    }

    Mirror mirror() const override { return mirror_; }
    bool irq() const override { return irq_; }

    void write_prg(std::uint16_t address, std::uint8_t value, std::uint64_t) override {
        const auto reg = address & 0xe003;
        switch (reg) {
        case 0x8000:
            if (!tc0690_) mirror_ = hv_mirror(value >> 6);
            [[fallthrough]];
        case 0x8001: prg_[reg & 1] = value & 0x3f; return;
        case 0x8002: case 0x8003: chr_[reg & 1] = value; return;
        case 0xa000: case 0xa001: case 0xa002: case 0xa003: chr_[2 + (reg & 3)] = value; return;
        }
        if (!tc0690_) return;

        switch (reg) {
        case 0xc000:
            irq_latch_ = (value ^ 0xff) + (submapper_ == 1);
            acknowledge_irq();
            break;
        case 0xc001:
            irq_reload_ = true;
            acknowledge_irq();
            break;
        case 0xc002: irq_enabled_ = true; break;
        case 0xc003:
            irq_enabled_ = false;
            acknowledge_irq();
            break;
        case 0xe000: mirror_ = hv_mirror(value >> 6); break;
        }
    }

    void clock_m2(std::uint64_t) override {
        if (!tc0690_) return;
        if (!a12_ && a12_low_m2_ < a12_filter_m2) ++a12_low_m2_;
        if (irq_delay_ && !--irq_delay_) irq_ = true;
    }

    void ppu_bus(const PpuBusEvent& event) override {
        if (!tc0690_) return;
        const bool high = event.address & 0x1000;
        if (high && !a12_) {
            if (a12_low_m2_ == a12_filter_m2) clock_irq_counter();
            a12_low_m2_ = 0;
        }
        a12_ = high;
    }

protected:
    void sync_state(StateArchive& state) override {
        state.fields(mirror_, prg_, chr_);
        state.valid &= mirror_ == Mirror::Horizontal || mirror_ == Mirror::Vertical || mirror_ == Mirror::Four;
        state.valid &= prg_[0] <= 0x3f && prg_[1] <= 0x3f;
        if (tc0690_) {
            state.fields(irq_latch_, irq_counter_, a12_low_m2_, irq_delay_, a12_, irq_reload_, irq_enabled_, irq_);
            state.valid &= a12_low_m2_ <= a12_filter_m2 && irq_delay_ <= irq_latency() + 1;
        }
    }

private:
    // Mesen's TC0690 timing profiles, including the NES 2.0 Jetsons variant.
    unsigned irq_latency() const { return submapper_ == 1 ? 6 : 22; }

    void clock_irq_counter() {
        irq_counter_ = irq_reload_ || !irq_counter_ ? irq_latch_ : irq_counter_ - 1;
        irq_reload_ = false;
        // The first M2 tick is on the cycle containing the A12 edge.
        if (!irq_counter_ && irq_enabled_ && !irq_delay_) irq_delay_ = irq_latency() + 1;
    }

    void acknowledge_irq() {
        irq_delay_ = 0;
        irq_ = false;
    }

    bool tc0690_;
    Mirror mirror_{};
    std::array<std::uint8_t, 2> prg_{};
    std::array<std::uint8_t, 6> chr_{};
    std::uint8_t irq_latch_{}, irq_counter_{}, a12_low_m2_{}, irq_delay_{};
    bool a12_{}, irq_reload_{}, irq_enabled_{}, irq_{};
};

}

std::span<const MapperRegistration> taito_registrations() {
    static constexpr MapperRegistration entries[]{
        {{33, 0}, "Taito TC0190/TC0350", make_mapper<TaitoTc0190>},
        {{48, 0}, "Taito TC0690/TC0190+PAL16R4", make_mapper<TaitoTc0190>},
        {{48, 1}, "Taito TC0690 (alternate IRQ timing)", make_mapper<TaitoTc0190>},
    };
    return entries;
}

}
