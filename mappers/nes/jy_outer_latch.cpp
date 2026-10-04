#include "nes/board.hpp"
#include "nes/mapper_registry.hpp"
#include "nes/mmc1.hpp"
#include "nes/mmc3_wram_overlay.hpp"
#include "nes/vrc2_vrc4.hpp"
#include "nes/state_archive.hpp"

#include <array>

namespace nespole::nes {
namespace {

enum class JyLatchBoard { Jy119, Jy111 };

template<JyLatchBoard Board>
class JyOuterLatch final : public Mmc3WramOverlay<JyOuterLatch<Board>> {
    static constexpr bool jy111 = Board == JyLatchBoard::Jy111;
    using IrqRevision = Mmc3::IrqRevision;

public:
    explicit JyOuterLatch(const RomHeader& header)
        : Mmc3WramOverlay<JyOuterLatch<Board>>(header, jy111 ? IrqRevision::Ax5202p : IrqRevision::Standard) {}

    void power() override {
        Mmc3::power();
        outer_ = 0;
    }
    void reset() override { power(); }

    bool cpu_write(std::uint16_t a, std::uint8_t value, std::uint64_t) override {
        if ((a & 0xe000) != 0x6000) return false;
        if (!jy111 || !(outer_ & 0x80)) outer_ = value;
        return true;
    }

    std::size_t prg_index(std::uint16_t a) const override {
        constexpr unsigned inner_bits = jy111 ? 4 : 5;
        return bank_index((outer_bank() << inner_bits) | (this->prg_bank(a, 0x3f) & ((1u << inner_bits) - 1)),
                          0x2000, a);
    }
    std::size_t chr_index(std::uint16_t a) const override {
        return bank_index((outer_bank() << 7) | (this->chr_bank(a) & 0x7f), 0x400, a);
    }

private:
    unsigned outer_bank() const { return ((outer_ >> 1) & 3) | ((outer_ >> 3) & 4); }

    void sync_state(StateArchive& state) override {
        Mmc3::sync_state(state);
        state.field(outer_);
    }

    std::uint8_t outer_{};
};

// Mapper 361: YY841101C; $7000-$7FFF selects a 128 KiB PRG and CHR outer bank regardless of A001.
class Yy841101c final : public Mmc3WramOverlay<Yy841101c> {
public:
    explicit Yy841101c(const RomHeader& header) : Mmc3WramOverlay(header, IrqRevision::Ax5202p) {}

    void power() override {
        Mmc3::power();
        outer_ = 0;
    }
    void reset() override { power(); }

    bool cpu_write(std::uint16_t a, std::uint8_t value, std::uint64_t) override {
        if ((a & 0xe000) != 0x6000) return false;
        if (a & 0x1000) outer_ = value >> 4;
        return true;
    }

    std::size_t prg_index(std::uint16_t a) const override {
        return bank_index((outer_ << 4) | (prg_bank(a, 0x3f) & 0x0f), 0x2000, a);
    }
    std::size_t chr_index(std::uint16_t a) const override {
        return bank_index((outer_ << 7) | (chr_bank(a) & 0x7f), 0x400, a);
    }

private:
    void sync_state(StateArchive& state) override {
        Mmc3::sync_state(state);
        state.field(outer_);
        state.valid &= outer_ < 0x10;
    }

    std::uint8_t outer_{};
};

// Mapper 364: JY830832C; $6000-$7FFF selects PRG/CHR A18 and can force A17 low regardless of A001.
class Jy830832c final : public Mmc3WramOverlay<Jy830832c> {
public:
    using Mmc3WramOverlay::Mmc3WramOverlay;

    void power() override {
        Mmc3::power();
        outer_ = 0;
    }
    void reset() override { power(); }

    bool cpu_write(std::uint16_t a, std::uint8_t value, std::uint64_t) override {
        if ((a & 0xe000) != 0x6000) return false;
        outer_ = value & 0x70;
        return true;
    }

    std::size_t prg_index(std::uint16_t a) const override {
        const unsigned mask = force_a17_low() ? 0x0f : 0x1f;
        return bank_index(((outer_ & 0x40) >> 1) | (prg_bank(a, 0x3f) & mask), 0x2000, a);
    }
    std::size_t chr_index(std::uint16_t a) const override {
        const unsigned mask = force_a17_low() ? 0x7f : 0xff;
        return bank_index(((outer_ & 0x10) << 4) | (chr_bank(a) & mask), 0x400, a);
    }

private:
    bool force_a17_low() const { return outer_ & 0x20; }

    void sync_state(StateArchive& state) override {
        Mmc3::sync_state(state);
        state.field(outer_);
        state.valid &= !(outer_ & ~0x70);
    }

    std::uint8_t outer_{};
};

// Mapper 376: YY841155C; $7000/$7001 select PRG/CHR A17-A18 and an NROM PRG mode.
class Yy841155c final : public Mmc3WramOverlay<Yy841155c> {
public:
    using Mmc3WramOverlay::Mmc3WramOverlay;

    void power() override {
        Mmc3::power();
        outer_ = {};
    }
    void reset() override { power(); }

    bool cpu_write(std::uint16_t a, std::uint8_t value, std::uint64_t) override {
        if ((a & 0xe000) != 0x6000) return false;
        if (a & 0x1000) outer_[a & 1] = value;
        return true;
    }

    std::size_t prg_index(std::uint16_t a) const override {
        if (!(outer_[0] & 0x80)) return bank_index((outer_bank() << 4) | (prg_bank(a, 0x3f) & 0x0f), 0x2000, a);
        const unsigned bank = (outer_bank() << 3) | (outer_[0] & 7);
        return outer_[0] & 0x20 ? bank_index(bank >> 1, 0x8000, a) : bank_index(bank, 0x4000, a);
    }
    std::size_t chr_index(std::uint16_t a) const override {
        return bank_index((outer_bank() << 7) | (chr_bank(a) & 0x7f), 0x400, a);
    }

private:
    unsigned outer_bank() const { return ((outer_[0] >> 6) & 1) | ((outer_[1] & 1) << 1); }

    void sync_state(StateArchive& state) override {
        Mmc3::sync_state(state);
        state.field(outer_);
    }

    std::array<std::uint8_t, 2> outer_{};
};

class TechlineVrc4 final : public Vrc2Vrc4 {
public:
    explicit TechlineVrc4(const RomHeader& header) : Vrc2Vrc4(header, {{0x04, 0x08}, VrcChip::Vrc4}) {}

    unsigned chr_bank(std::uint16_t a) const { return chr_banks_[(a >> 10) & 7]; }
    using Vrc2Vrc4::prg_bank;
    using Vrc2Vrc4::sync_state;
};

class TechlineMmc1 final : public Mmc1 {
public:
    using Mmc1::Mmc1;

    unsigned prg_page(std::uint16_t a) const { return prg_bank(a, banks_[2] & 15, 15); }
    unsigned chr_page(std::uint16_t a) const {
        const unsigned slot = (a >> 12) & 1;
        return control_ & 16 ? banks_[slot] : (banks_[0] & ~1u) + slot;
    }
    using Mmc1::sync_state;
};

// Mapper 351: Techline XB; $5000-$5002 pick the MMC3, MMC1 or VRC4 core, outer banks and NROM modes.
class TechlineXb final : public CloneableMapper<TechlineXb, Mmc3> {
public:
    explicit TechlineXb(const RomHeader& header) : CloneableMapper(header), vrc4_(header), mmc1_(header) { power(); }

    void power() override {
        Mmc3::power();
        vrc4_.reset();
        mmc1_.power();
        regs_ = {};
    }
    void reset() override { power(); }

    bool cpu_write(std::uint16_t a, std::uint8_t value, std::uint64_t cycle) override {
        if (a == 0x4025) {
            Mmc3::write_prg(0xa000, (value >> 3) & 1, cycle);
            return true;
        }
        if ((a & 0xf000) != 0x5000) return false;
        if ((a & 3) < regs_.size()) regs_[a & 3] = value;
        return true;
    }

    void write_prg(std::uint16_t a, std::uint8_t value, std::uint64_t cycle) override {
        switch (mode()) {
        case Mode::Mmc3: Mmc3::write_prg(a, value, cycle); break;
        case Mode::Mmc1: mmc1_.write_prg(a, value, cycle); break;
        case Mode::Vrc4:
            if (a & 0x800) a = (a & ~0x0cu) | ((a >> 1) & 4) | ((a << 1) & 8);
            vrc4_.write_prg(a, value, cycle);
            break;
        }
    }

    std::size_t prg_index(std::uint16_t a) const override {
        return bank_index(prg_bank8(a), 0x2000, a) % prg_size_;
    }

    MemoryMapping cpu_mapping(std::uint16_t a, const CartridgeMemory& memory, MemoryOperation op) const override {
        if (a < 0x8000) return Mapper::cpu_mapping(a, memory, op);
        const auto chr_rom = memory.bytes(MemoryRegion::ChrRom).size();
        const auto total = prg_size_ + (chr_ram_mode(memory) ? chr_rom : 0);
        const auto offset = bank_index(prg_bank8(a), 0x2000, a) % total;
        if (offset < prg_size_) return {MemoryRegion::PrgRom, offset, MemoryAccess::Read};
        return {MemoryRegion::ChrRom, offset - prg_size_, MemoryAccess::Read};
    }

    std::size_t chr_index(std::uint16_t a) const override {
        const unsigned mask = chr_mask();
        const unsigned base = (regs_[0] << 1) & ~mask;
        if (regs_[2] & 0x40) return bank_index(base >> 3, 0x2000, a);
        switch (mode()) {
        case Mode::Mmc3: return bank_index(base | (chr_bank(a) & mask), 0x400, a);
        case Mode::Vrc4: return bank_index(base | (vrc4_.chr_bank(a) & mask), 0x400, a);
        case Mode::Mmc1: return bank_index((base >> 2) | (mmc1_.chr_page(a) & (mask >> 2)), 0x1000, a);
        }
        return a;
    }

    MemoryMapping chr_mapping(std::uint16_t a, const CartridgeMemory& memory, MemoryOperation op) const override {
        if (chr_ram_mode(memory)) return {MemoryRegion::ChrRam, a & 0x1fffu, MemoryAccess::ReadWrite};
        return Mmc3::chr_mapping(a, memory, op);
    }

    Mirror mirror() const override {
        switch (mode()) {
        case Mode::Mmc3: return Mmc3::mirror();
        case Mode::Mmc1: return mmc1_.mirror();
        case Mode::Vrc4: return vrc4_.mirror();
        }
        return initial_mirror_;
    }

    bool legacy_work_ram() const override { return false; }
    bool ram_enabled() const override {
        switch (mode()) {
        case Mode::Mmc3: return Mmc3::ram_enabled();
        case Mode::Mmc1: return mmc1_.ram_enabled();
        case Mode::Vrc4: return vrc4_.ram_enabled();
        }
        return false;
    }
    bool ram_write_protected() const override { return mode() == Mode::Mmc3 && Mmc3::ram_write_protected(); }

    void clock_m2(std::uint64_t cycle) override {
        Mmc3::clock_m2(cycle);
        if (mode() == Mode::Vrc4) vrc4_.clock_m2(cycle);
    }

    void ppu_bus(const PpuBusEvent& event) override {
        mmc1_.ppu_bus(event);
        if (mode() == Mode::Mmc3) Mmc3::ppu_bus(event);
    }

    bool irq() const override {
        return mode() == Mode::Mmc3 ? Mmc3::irq() : mode() == Mode::Vrc4 && vrc4_.irq();
    }

private:
    enum class Mode { Mmc3, Mmc1, Vrc4 };

    Mode mode() const { return !(regs_[0] & 2) ? Mode::Mmc3 : regs_[0] & 1 ? Mode::Vrc4 : Mode::Mmc1; }
    bool nrom() const { return regs_[2] & 0x10; }
    bool chr_ram_mode(const CartridgeMemory& memory) const {
        return (regs_[2] & 1) && !memory.bytes(MemoryRegion::ChrRam).empty();
    }
    unsigned prg_mask() const { return nrom() ? 0 : regs_[2] & 4 ? 0x0f : 0x1f; }
    unsigned chr_mask() const {
        return regs_[2] & 0x40 ? 0 : regs_[2] & 0x20 ? 0x7f : regs_[2] & 0x10 ? 0x1f : 0xff;
    }

    std::size_t prg_bank8(std::uint16_t a) const {
        const unsigned mask = prg_mask();
        const unsigned base = (regs_[1] >> 1) & ~mask;
        const unsigned slot = (a >> 13) & 3;
        if (nrom()) {
            if (regs_[2] & 8) return base;
            return regs_[2] & 4 ? (base & ~1u) | (slot & 1) : (base & ~3u) | slot;
        }
        switch (mode()) {
        case Mode::Mmc3: return base | (prg_bank(a, 0x3f) & mask);
        case Mode::Vrc4: return base | (vrc4_.prg_bank(a, 0x3f) & mask);
        case Mode::Mmc1: return (((base >> 1) | (mmc1_.prg_page(a) & (mask >> 1))) << 1) | (slot & 1);
        }
        return base;
    }

    void sync_state(StateArchive& state) override {
        Mmc3::sync_state(state);
        vrc4_.sync_state(state);
        mmc1_.sync_state(state);
        state.field(regs_);
    }

    TechlineVrc4 vrc4_;
    TechlineMmc1 mmc1_;
    std::array<std::uint8_t, 3> regs_{};
};

}

std::span<const MapperRegistration> jy_outer_latch_registrations() {
    static constexpr MapperRegistration entries[]{
        {{267, 0}, "JY-119", make_mapper<JyOuterLatch<JyLatchBoard::Jy119>>},
        {{351, 0}, "Techline XB", make_mapper<TechlineXb>},
        {{361, 0}, "YY841101C", make_mapper<Yy841101c>},
        {{364, 0}, "JY830832C", make_mapper<Jy830832c>},
        {{376, 0}, "YY841155C", make_mapper<Yy841155c>},
        {{377, 0}, "JY-111 / EL860947C", make_mapper<JyOuterLatch<JyLatchBoard::Jy111>>},
    };
    return entries;
}

}
