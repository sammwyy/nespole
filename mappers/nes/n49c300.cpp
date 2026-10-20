#include "nes/board.hpp"
#include "nes/mapper_registry.hpp"
#include "nes/mmc3.hpp"
#include "nes/state_archive.hpp"

namespace nespole::nes {
namespace {

class N49c300 final : public CloneableMapper<N49c300, Mmc3> {
public:
    using CloneableMapper::CloneableMapper;

    void power() override {
        Mmc3::power();
        mode_ = inner_ = 0;
        m2_counter_ = 0;
        m2_enabled_ = false;
    }
    void reset() override { power(); }
    std::size_t prg_index(std::uint16_t a) const override {
        if (mode_ <= 1) return bank_index(mode_, 0x8000, a);
        if (mode_ == 0x13) {
            const std::array banks{0x0c, 0x0d, 0x08 | inner_, 0x0f};
            return bank_index(banks[(a - 0x8000) >> 13], 0x2000, a);
        }
        const auto mask = mode_ == 0x37 ? 0x0f : 0x1f;
        return bank_index((mask + 1) | (prg_bank(a, mask) & mask), 0x2000, a);
    }
    std::size_t chr_index(std::uint16_t a) const override {
        if (mode_ <= 1 || mode_ == 0x13) return bank_index(mode_ & 3, 0x2000, a);
        const auto base = mode_ == 0x37 ? 0x80 : 0x100;
        return bank_index(base | (chr_bank(a) & 0x7f), 0x400, a);
    }
    MemoryMapping cpu_mapping(std::uint16_t a, const CartridgeMemory& memory, MemoryOperation op) const override {
        if (a >= 0x6000 && a < 0x8000 && mode_ == 0x13)
            return {MemoryRegion::PrgRom, bank_index(0x0e, 0x2000, a) % prg_size_};
        return Mmc3::cpu_mapping(a, memory, op);
    }
    bool ram_enabled() const override { return mode_ == 0xff && Mmc3::ram_enabled(); }
    void write_memory_register(std::uint16_t a, std::uint8_t v, std::uint64_t cycle,
                               CartridgeMemory& memory) override {
        if ((a & 0xc100) == 0x4100) {
            if (known_mode(v)) mode_ = v;
        } else {
            Mmc3::write_memory_register(a, v, cycle, memory);
        }
    }
    void write_prg(std::uint16_t a, std::uint8_t v, std::uint64_t cycle) override {
        if (mode_ != 0x13) {
            Mmc3::write_prg(a, v, cycle);
            return;
        }
        switch (a & 0xe000) {
        case 0x8000: m2_enabled_ = false; m2_counter_ = 0; break;
        case 0xa000: m2_enabled_ = true; break;
        case 0xe000: inner_ = v & 7; break;
        }
    }
    void clock_m2(std::uint64_t cycle) override {
        if (mode_ != 0x13) Mmc3::clock_m2(cycle);
        else if (m2_enabled_ && m2_counter_ < 0x1000) ++m2_counter_;
    }
    void ppu_bus(const PpuBusEvent& event) override {
        if (mode_ != 0x13) Mmc3::ppu_bus(event);
    }
    bool irq() const override { return mode_ == 0x13 ? m2_counter_ == 0x1000 : Mmc3::irq(); }

private:
    static bool known_mode(std::uint8_t mode) {
        return mode <= 1 || mode == 0x13 || mode == 0x37 || mode == 0xff;
    }
    void sync_state(StateArchive& state) override {
        Mmc3::sync_state(state);
        state.fields(mode_, inner_, m2_counter_, m2_enabled_);
        state.valid &= known_mode(mode_) && inner_ <= 7 && m2_counter_ <= 0x1000;
    }

    std::uint8_t mode_{}, inner_{};
    std::uint16_t m2_counter_{};
    bool m2_enabled_{};
};

}

std::span<const MapperRegistration> n49c300_registrations() {
    static constexpr MapperRegistration entries[]{
        {{369, 0}, "BMC-N49C-300", make_mapper<N49c300>},
    };
    return entries;
}

}
