#include "nes/board.hpp"
#include "nes/mapper_registry.hpp"
#include "nes/vrc2_vrc4.hpp"

namespace nespole::nes {

namespace {
constexpr std::array mirror_modes{Mirror::Vertical, Mirror::Horizontal, Mirror::Lower, Mirror::Upper};

class Th21311 final : public CloneableMapper<Th21311, Vrc2Vrc4> {
public:
    explicit Th21311(const RomHeader& header)
        : CloneableMapper(header, {{1, 2}, VrcChip::Vrc2, VrcMicrowire::Loopback}) {}

    void power() override {
        Vrc2Vrc4::reset();
        low_ = high_ = 0;
        enabled_ = pending_ = false;
    }
    void reset() override {}

    void write_prg(std::uint16_t a, std::uint8_t value, std::uint64_t cycle) override {
        switch (a & 0xf003) {
        case 0xf000: enabled_ = pending_ = false; low_ = 0; break;
        case 0xf001: enabled_ = true; break;
        case 0xf002: break;
        case 0xf003: high_ = value >> 4; break;
        default: Vrc2Vrc4::write_prg(a, value, cycle); break;
        }
    }

    void clock_m2(std::uint64_t) override {
        if (!enabled_) return;
        low_ = (low_ + 1) & 0x0fff;
        if (low_ == 0x0800) high_ = (high_ - 1) & 15;
        if (!high_ && low_ < 0x0800) pending_ = true;
    }
    bool irq() const override { return pending_; }

private:
    void sync_state(StateArchive& state) override {
        Vrc2Vrc4::sync_state(state);
        state.fields(low_, high_, enabled_, pending_);
        state.valid &= low_ < 0x1000 && high_ < 16;
    }

    std::uint16_t low_{};
    std::uint8_t high_{};
    bool enabled_{}, pending_{};
};

class SuperSixInOne final : public CloneableMapper<SuperSixInOne, Vrc2Vrc4> {
public:
    explicit SuperSixInOne(const RomHeader& header)
        : CloneableMapper(header, {{4, 8}, VrcChip::Vrc4}) {}

    bool accepts_memory_layout(const RomHeader& header) const override {
        return !header.chr_rom_size && Vrc2Vrc4::accepts_memory_layout(header);
    }
    void power() override { reset(); }
    void reset() override {
        Vrc2Vrc4::reset();
        Vrc2Vrc4::write_prg(0x9008, 1, 0);
        outer_ = axrom_latch_ = 0;
    }

    std::size_t prg_index(std::uint16_t a) const override {
        if (axrom()) return bank_index(((outer_ & 3) << 3) | (axrom_latch_ & 7), 0x8000, a);
        const unsigned mask = (outer_ & 4) ? 15 : 7;
        const unsigned base = ((outer_ & 7) << 3) & ~mask;
        return bank_index(base | (a < 0xc000 ? (prg_banks_[0] & mask) : mask), 0x4000, a);
    }
    std::size_t chr_index(std::uint16_t a) const override { return a; }
    Mirror mirror() const override {
        if (!axrom()) return Vrc2Vrc4::mirror();
        return (axrom_latch_ & 0x10) ? Mirror::Upper : Mirror::Lower;
    }

    MemoryMapping cpu_mapping(std::uint16_t a, const CartridgeMemory& memory, MemoryOperation op) const override {
        return Mapper::cpu_mapping(a, memory, op);
    }
    void write_memory_register(std::uint16_t a, std::uint8_t value, std::uint64_t cycle,
                               CartridgeMemory& memory) override {
        if (a >= 0x6000 && a < 0x8000 && ram_enabled()) outer_ = a & 15;
        Vrc2Vrc4::write_memory_register(a, value, cycle, memory);
    }
    void write_prg(std::uint16_t a, std::uint8_t value, std::uint64_t cycle) override {
        axrom_latch_ = value & 0x17;
        Vrc2Vrc4::write_prg(a, value, cycle);
    }

private:
    bool axrom() const { return outer_ & 8; }
    void sync_state(StateArchive& state) override {
        Vrc2Vrc4::sync_state(state);
        state.fields(outer_, axrom_latch_);
        state.valid &= outer_ < 16 && !(axrom_latch_ & ~0x17);
    }

    std::uint8_t outer_{}, axrom_latch_{};
};

class Bj56 final : public CloneableMapper<Bj56> {
public:
    using CloneableMapper::CloneableMapper;
    bool accepts_memory_layout(const RomHeader& header) const override {
        return header.prg_rom_size >= 0x8000 && Mapper::accepts_memory_layout(header);
    }
    std::optional<std::size_t> fixed_prg_ram_size() const override { return 0x2000; }
    void power() override {
        const auto count = prg_size_ / 0x2000;
        for (unsigned slot = 0; slot < prg_.size(); ++slot) prg_[slot] = count - 4 + slot;
        chr_.fill(0);
        counter_ = 0;
    }
    Mirror mirror() const override { return Mirror::Vertical; }
    std::size_t prg_index(std::uint16_t a) const override { return bank_index(prg_[(a >> 13) & 3], 0x2000, a); }
    std::size_t chr_index(std::uint16_t a) const override { return bank_index(chr_[a >> 10], 0x400, a); }

    void write_prg(std::uint16_t a, std::uint8_t value, std::uint64_t) override {
        if ((a & 0xf000) != 0x8000) return;
        const unsigned reg = a & 15;
        if (reg < 8) chr_[reg] = value;
        else if (reg < 12) prg_[reg - 8] = value;
        // The separate acknowledge/reset roles are unknown; both writes clear the counter.
        else if (reg == 13 || reg == 15) counter_ = 0;
    }
    void clock_m2(std::uint64_t) override { counter_ = (counter_ + 1) & 0x1fff; }
    bool irq() const override { return counter_ & 0x1000; }

private:
    void sync_state(StateArchive& state) override {
        state.fields(prg_, chr_, counter_);
        state.valid &= counter_ < 0x2000;
    }

    std::array<std::uint8_t, 4> prg_{};
    std::array<std::uint8_t, 8> chr_{};
    std::uint16_t counter_{};
};

class RugbyTwoInOne final : public CloneableMapper<RugbyTwoInOne> {
public:
    using CloneableMapper::CloneableMapper;
    std::optional<std::size_t> fixed_prg_ram_size() const override { return 0x2000; }
    void power() override {
        prg_ = {0, 1};
        for (unsigned slot = 0; slot < chr_.size(); ++slot) chr_[slot] = slot;
        window_ = mirroring_ = 0;
        second_game_ = false;
        irq_ = {};
        irq_write_.reset();
    }

    std::size_t prg_index(std::uint16_t a) const override {
        const unsigned slot = (a - 0x8000) >> 13;
        const unsigned bank = slot < 2 ? prg_[slot] : 0xfc + slot;
        return program_offset(bank, a);
    }
    std::size_t chr_index(std::uint16_t a) const override {
        return bank_index((second_game_ ? 0x100 : 0) + chr_[a >> 10], 0x400, a);
    }
    Mirror mirror() const override { return mirror_modes[mirroring_]; }
    MemoryMapping cpu_mapping(std::uint16_t a, const CartridgeMemory& memory, MemoryOperation op) const override {
        if (a >= 0x6000 && a < 0x8000 && window_ != 1)
            return {MemoryRegion::PrgRom, program_offset(window_, a) % prg_size_, MemoryAccess::Read};
        return Mapper::cpu_mapping(a, memory, op);
    }

    void write_prg(std::uint16_t a, std::uint8_t value, std::uint64_t) override {
        const auto page = a & 0xf000;
        if (page != 0xa000 && page != 0xc000) return;
        second_game_ = page == 0xc000;
        const unsigned reg = a & 15;
        if (reg < 8) chr_[reg] = value;
        else if (reg == 8) window_ = value;
        else if (reg < 11) prg_[reg - 9] = value;
        else if (reg == 12) mirroring_ = value & 3;
        else if (reg >= 13) irq_write_ = IrqWrite{reg, value};
    }
    void clock_m2(std::uint64_t) override {
        irq_.clock();
        if (!irq_write_) return;
        const auto [reg, value] = *irq_write_;
        irq_write_.reset();
        if (reg == 13) irq_.control(value);
        else if (reg == 14) irq_.acknowledge();
        else irq_.set_latch(value);
    }
    bool irq() const override { return irq_.pending(); }

private:
    struct IrqWrite {
        unsigned reg;
        std::uint8_t value;
    };

    std::size_t program_offset(unsigned bank, std::uint16_t a) const {
        const unsigned mask = second_game_ ? 31 : 15;
        return bank_index((second_game_ ? 16 : 0) + (bank & mask), 0x2000, a);
    }
    void sync_state(StateArchive& state) override {
        state.fields(prg_, chr_, window_, mirroring_, second_game_);
        irq_.sync_state(state);
        state.valid &= mirroring_ < mirror_modes.size();
    }

    std::array<std::uint8_t, 2> prg_{};
    std::array<std::uint8_t, 8> chr_{};
    std::uint8_t window_{}, mirroring_{};
    bool second_game_{};
    VrcIrq irq_;
    std::optional<IrqWrite> irq_write_;
};
}

std::span<const MapperRegistration> pirate_timer_registrations() {
    static constexpr MapperRegistration entries[]{
        {{308, 0}, "UNL-TH2131-1", make_mapper<Th21311>},
        {{448, 0}, "830768C", make_mapper<SuperSixInOne>},
        {{526, 0}, "UNL-BJ-56", make_mapper<Bj56>},
        {{528, 0}, "UNL-831128C", make_mapper<RugbyTwoInOne>},
    };
    return entries;
}

}
