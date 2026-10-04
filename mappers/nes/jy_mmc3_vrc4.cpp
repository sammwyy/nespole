#include "nes/board.hpp"
#include "nes/mapper_registry.hpp"
#include "nes/mmc3_wram_overlay.hpp"
#include "nes/vrc2_vrc4.hpp"
#include "nes/state_archive.hpp"

namespace nespole::nes {
namespace {

class Yy840708c final : public Mmc3WramOverlay<Yy840708c> {
public:
    explicit Yy840708c(const RomHeader& header) : Mmc3WramOverlay(header, IrqRevision::Ax5202p) {}

    void power() override {
        Mmc3::power();
        outer_ = prg_a15_ = prg_a16_ = 0;
    }
    void reset() override { power(); }

    void write_prg(std::uint16_t a, std::uint8_t value, std::uint64_t cycle) override {
        if ((a & 0x8100) == 0x8100) {
            prg_a15_ = (a >> 11) & 4;
            outer_ = a & 0x30;
        }
        Mmc3::write_prg(a, value, cycle);
    }

    void cpu_read_strobe(std::uint16_t a) override {
        if (!outer_ && (a & 0xc000) == 0x8000) prg_a16_ = prg_bank(a, 0x3f) & 8;
    }

    std::size_t prg_index(std::uint16_t a) const override {
        const bool menu_window = a < 0x8000;
        const auto inner = prg_bank(menu_window ? 0xe000 : outer_ == 0x30 ? a ^ 0x4000 : a, 0x3f);
        if (!outer_) {
            const auto bank = prg_a16_ ? (inner & 7) | prg_a16_ : (inner & 3) | prg_a15_;
            return bank_index(bank, 0x2000, a);
        }
        return bank_index(outer_ | (inner & (menu_window && outer_ == 0x30 ? 0x0b : 0x0f)), 0x2000, a);
    }

    std::size_t chr_index(std::uint16_t a) const override {
        return bank_index((outer_ << 3) | (chr_bank(a) & 0x7f), 0x400, a);
    }

    MemoryMapping cpu_mapping(std::uint16_t a, const CartridgeMemory& memory, MemoryOperation op) const override {
        if (a >= 0x6000 && a < 0x8000)
            return {MemoryRegion::PrgRom, prg_index(a) % prg_size_, MemoryAccess::Read};
        return Mmc3WramOverlay::cpu_mapping(a, memory, op);
    }

private:
    void sync_state(StateArchive& state) override {
        Mmc3::sync_state(state);
        state.fields(outer_, prg_a15_, prg_a16_);
        state.valid &= !(outer_ & ~0x30) && !(prg_a15_ & ~4) && !(prg_a16_ & ~8);
    }

    std::uint8_t outer_{}, prg_a15_{}, prg_a16_{};
};

class A88s1 final : public Mmc3WramOverlay<A88s1> {
public:
    using Mmc3WramOverlay::Mmc3WramOverlay;

    void power() override {
        Mmc3::power();
        reset();
    }
    void reset() override {
        outer_ = {0x80, 0x82};
    }

    bool cpu_write(std::uint16_t a, std::uint8_t value, std::uint64_t) override {
        if ((a & 0xf000) != 0x5000) return false;
        outer_[a & 1] = value;
        return true;
    }

    std::size_t prg_index(std::uint16_t a) const override {
        const bool wide = outer_[1] & 2;
        const auto base = ((outer_[1] & 0x40) >> 1) | (!wide ? (outer_[1] & 8) << 1 : 0);
        const auto inner = prg_bank(a, 0x3f) & (wide ? 0x1f : 0x0f);
        if (!(outer_[0] & 0x40)) return bank_index(base | inner, 0x2000, a);

        const auto a14 = outer_[0] & 2 ? (a >> 13) & 2 : (outer_[0] & 1) << 1;
        const auto nrom = ((outer_[0] & 8) >> 1) | ((outer_[0] & 4) << 1) | a14 | ((a >> 13) & 1);
        return bank_index(base | (inner & 0x10) | nrom, 0x2000, a);
    }

    std::size_t chr_index(std::uint16_t a) const override {
        const bool wide = outer_[1] & 2;
        const auto base = ((outer_[0] & 0x10) << 4) | (!wide ? (outer_[1] & 4) << 5 : 0);
        return bank_index(base | (chr_bank(a) & (wide ? 0xff : 0x7f)), 0x400, a);
    }

private:
    void sync_state(StateArchive& state) override {
        Mmc3::sync_state(state);
        state.field(outer_);
    }

    std::array<std::uint8_t, 2> outer_{0x80, 0x82};
};

class Jy215 final : public CloneableMapper<Jy215, Mmc3> {
public:
    explicit Jy215(const RomHeader& header)
        : CloneableMapper(header, IrqRevision::Ax5202p),
          vrc4_(header, {{4, 8}, VrcChip::Vrc4, VrcMicrowire::Disabled,
                        header.prg_ram_size + header.prg_nvram_size >= 0x2000}) {}

    void power() override {
        Mmc3::power();
        vrc4_.reset();
        reset();
    }
    void reset() override {
        outer_ = {0, 0, 0x0f, 0};
        next_ = 0;
    }

    bool cpu_write(std::uint16_t a, std::uint8_t value, std::uint64_t) override {
        if ((a & 0xf000) != 0x5000) return false;
        if (!(outer_[3] & 0x80)) {
            outer_[next_] = value;
            next_ = (next_ + 1) & 3;
        }
        return true;
    }

    std::size_t prg_index(std::uint16_t a) const override {
        const auto mask = ~outer_[3] & 0x3f;
        const auto base = outer_[1] | ((outer_[2] & 0x40) << 2);
        const auto inner = vrc4_mode() ? vrc4_.prg_bank(a, 0x3f) : prg_bank(a, 0x3f);
        return bank_index((inner & mask) | (base & ~mask), 0x2000, a);
    }

    std::size_t chr_index(std::uint16_t a) const override {
        const auto mask = 0xffu >> (15 - (outer_[2] & 0x0f));
        const auto base = outer_[0] | ((outer_[2] & 0x30) << 4) |
                          ((outer_[1] & 0x80) << 3) | ((outer_[2] & 0x40) << 5);
        const auto inner = vrc4_mode() ? vrc4_.chr_index(a) / 0x400 : chr_bank(a);
        return bank_index((inner & mask) | (base & ~mask), 0x400, a);
    }

    MemoryMapping cpu_mapping(std::uint16_t a, const CartridgeMemory& memory, MemoryOperation op) const override {
        if (vrc4_mode() && a < 0x8000) return vrc4_.cpu_mapping(a, memory, op);
        return Mmc3::cpu_mapping(a, memory, op);
    }
    bool ram_enabled() const override { return !vrc4_mode() || vrc4_.ram_enabled(); }
    bool ram_write_protected() const override { return !vrc4_mode() && Mmc3::ram_write_protected(); }
    Mirror mirror() const override { return vrc4_mode() ? vrc4_.mirror() : Mmc3::mirror(); }
    bool irq() const override { return vrc4_mode() ? vrc4_.irq() : Mmc3::irq(); }

    void write_prg(std::uint16_t a, std::uint8_t value, std::uint64_t cycle) override {
        if (vrc4_mode()) vrc4_.write_prg(a, value, cycle);
        else Mmc3::write_prg(a, value, cycle);
    }
    void clock_m2(std::uint64_t cycle) override {
        if (vrc4_mode()) vrc4_.clock_m2(cycle);
        else Mmc3::clock_m2(cycle);
    }
    void ppu_bus(const PpuBusEvent& event) override {
        if (!vrc4_mode()) Mmc3::ppu_bus(event);
    }

private:
    bool vrc4_mode() const { return outer_[2] & 0x80; }

    void sync_state(StateArchive& state) override {
        Mmc3::sync_state(state);
        vrc4_.sync_state(state);
        state.fields(outer_, next_);
        state.valid &= next_ < outer_.size();
    }

    struct Vrc4 : Vrc2Vrc4 {
        using Vrc2Vrc4::Vrc2Vrc4;
        using Vrc2Vrc4::prg_bank;
        using Vrc2Vrc4::sync_state;
    } vrc4_;
    std::array<std::uint8_t, 4> outer_{0, 0, 0x0f, 0};
    std::uint8_t next_{};
};

}

std::span<const MapperRegistration> jy_mmc3_vrc4_registrations() {
    static constexpr MapperRegistration entries[]{
        {{383, 0}, "YY840708C", make_mapper<Yy840708c>},
        {{411, 0}, "A88S-1", make_mapper<A88s1>},
        {{556, 0}, "JY-215 / 3600049", make_mapper<Jy215>},
    };
    return entries;
}

}
