#include "nes/board.hpp"
#include "nes/mapper_registry.hpp"
#include "nes/mmc3_banking.hpp"
#include "nes/state_archive.hpp"

namespace nespole::nes {
namespace {

constexpr unsigned a12_filter_length = 16;
constexpr unsigned cpu_irq_divider = 4;
constexpr unsigned prg_bank_mask = 0x1f;

class Rambo1 final : public CloneableMapper<Rambo1> {
public:
    explicit Rambo1(const RomHeader& header) : CloneableMapper(header), chr_ciram_(header.mapper == 158) { power(); }

    void power() override {
        banks_.fill(0);
        banks_[6] = banks_[7] = banks_[15] = prg_bank_mask;
        select_ = 0x20;
        mirror_ = Mirror::Vertical;
        irq_latch_ = 0xff;
        a12_low_m2_ = irq_counter_ = cpu_reload_m2_ = 0;
        cpu_expiry_m2_ = 1018;
        cpu_mode_ = irq_ = true;
        a12_ = irq_reload_ = irq_pending_ = irq_enabled_ = false;
    }

    std::size_t prg_index(std::uint16_t a) const override {
        const unsigned slot = (a >> 13) & 3;
        const unsigned outer = select_ & 0x40 ? 2 : 0;
        const auto bank = slot == 3 ? prg_bank_mask :
                          slot == 1 ? banks_[7] : banks_[slot == outer ? 6 : 15];
        return bank_index(bank, 0x2000, a);
    }

    std::size_t chr_index(std::uint16_t a) const override {
        return bank_index(chr_bank(a), 0x400, a);
    }

    MemoryMapping nametable_mapping(std::uint16_t a, MemoryOperation op) const override {
        if (!chr_ciram_) return Mapper::nametable_mapping(a, op);
        const auto bank = chr_bank(a & 0x1fff) >> 7;
        return {MemoryRegion::Ciram, bank_index(bank, 0x400, a), MemoryAccess::ReadWrite};
    }

    Mirror mirror() const override { return mirror_; }
    bool ram_enabled() const override { return false; }
    bool irq() const override { return irq_; }

    void write_prg(std::uint16_t a, std::uint8_t value, std::uint64_t) override {
        switch (a & 0xe001) {
        case 0x8000: select_ = value; break;
        case 0x8001: {
            const unsigned reg = select_ & 0xf;
            if (reg == 6 || reg == 7 || reg == 15) banks_[reg] = value & prg_bank_mask;
            else if (reg <= 9) banks_[reg] = value;
            break;
        }
        case 0xa000: if (!chr_ciram_) mirror_ = hv_mirror(value); break;
        case 0xc000: irq_latch_ = value; break;
        case 0xc001: restart_irq(value & 1); break;
        case 0xe000: irq_enabled_ = irq_ = false; break;
        case 0xe001: irq_enabled_ = true; break;
        }
    }

    void ppu_bus(const PpuBusEvent& event) override { a12_ = event.address & 0x1000; }

    void clock_m2(std::uint64_t) override {
        if (irq_pending_ && irq_enabled_) irq_ = true;
        irq_pending_ = false;
        if (a12_) {
            if (!cpu_mode_ && a12_low_m2_ == a12_filter_length) clock_a12_irq();
            a12_low_m2_ = 0;
        } else if (a12_low_m2_ < a12_filter_length) {
            ++a12_low_m2_;
        }
        if (!cpu_mode_) return;
        if (cpu_reload_m2_) {
            if (!--cpu_reload_m2_) cpu_expiry_m2_ = cpu_irq_divider * irq_latch_ + 1;
        } else if (!--cpu_expiry_m2_) {
            if (irq_enabled_) irq_ = true;
            cpu_expiry_m2_ = cpu_irq_divider * (irq_latch_ + 1);
        }
    }

protected:
    void sync_state(StateArchive& state) override {
        state.fields(banks_, select_, mirror_, irq_latch_, irq_counter_, a12_low_m2_, cpu_reload_m2_, cpu_expiry_m2_,
                     a12_, cpu_mode_, irq_reload_, irq_pending_, irq_enabled_, irq_);
        state.valid &= (mirror_ == Mirror::Horizontal || mirror_ == Mirror::Vertical) &&
                       banks_[6] <= prg_bank_mask && banks_[7] <= prg_bank_mask && banks_[15] <= prg_bank_mask &&
                       a12_low_m2_ <= a12_filter_length + 1 && cpu_reload_m2_ <= 6 &&
                       cpu_expiry_m2_ <= cpu_irq_divider * 256 &&
                       (cpu_mode_ ? ((cpu_reload_m2_ != 0) != (cpu_expiry_m2_ != 0))
                                  : (!cpu_reload_m2_ && !cpu_expiry_m2_));
    }

private:
    unsigned chr_bank(std::uint16_t a) const {
        const unsigned slot = mmc3_chr_slot(a, select_);
        if (slot >= 4) return banks_[slot - 2];
        if (!(select_ & 0x20)) return mmc3_chr_pair_bank(banks_[slot >> 1], slot);
        return banks_[(slot & 1 ? 8 : 0) + (slot >> 1)];
    }

    void restart_irq(bool cpu_mode) {
        const bool early = cpu_mode && !cpu_mode_ && a12_low_m2_ < a12_filter_length;
        cpu_mode_ = cpu_mode;
        irq_pending_ = false;
        cpu_expiry_m2_ = 0;
        if (cpu_mode_) {
            // Include the M2 fall of the write cycle before sampling the latch on fall 1 or 5.
            cpu_reload_m2_ = early ? 2 : 6;
        } else {
            cpu_reload_m2_ = 0;
            irq_reload_ = true;
            if (a12_low_m2_ == a12_filter_length) ++a12_low_m2_;
        }
    }

    void clock_a12_irq() {
        if (irq_reload_) {
            irq_counter_ = irq_latch_;
            irq_reload_ = false;
            irq_pending_ = !irq_counter_;
        } else if (!irq_counter_) {
            irq_counter_ = irq_latch_;
        } else {
            irq_pending_ = !--irq_counter_;
        }
    }

    const bool chr_ciram_;
    Mirror mirror_{};
    std::array<std::uint8_t, 16> banks_{};
    std::uint16_t cpu_expiry_m2_{};
    std::uint8_t select_{}, irq_latch_{}, irq_counter_{}, a12_low_m2_{}, cpu_reload_m2_{};
    bool a12_{}, cpu_mode_{}, irq_reload_{}, irq_pending_{}, irq_enabled_{}, irq_{};
};

}

std::span<const MapperRegistration> rambo1_registrations() {
    static constexpr MapperRegistration entries[]{
        {{64, 0}, "Tengen RAMBO-1", make_mapper<Rambo1>},
        {{158, 0}, "Tengen RAMBO-1 (CHR-controlled CIRAM)", make_mapper<Rambo1>},
    };
    return entries;
}

}
