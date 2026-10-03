#include "nes/board.hpp"
#include "nes/mapper_registry.hpp"
#include "nes/mmc3_wram_overlay.hpp"
#include "nes/state_archive.hpp"

namespace nespole::nes {
namespace {

class K3033 final : public Mmc3WramOverlay<K3033> {
public:
    using Mmc3WramOverlay::Mmc3WramOverlay;

    void power() override {
        Mmc3::power();
        Mmc3::write_prg(0xa001, 0, 0);
        outer_ = 0;
    }

    bool cpu_write(std::uint16_t a, std::uint8_t, std::uint64_t) override {
        if ((a & 0xe000) != 0x6000) return false;
        if (overlay_writable()) outer_ = a & 0xff;
        return true;
    }

    std::size_t prg_index(std::uint16_t a) const override {
        if (!(outer_ & 0x20)) {
            const unsigned inner = outer_ & 7;
            const unsigned bank = inner & 3 ? (inner & 6) | ((a >> 14) & 1) : inner;
            return bank_index((outer_bank() << 3) | bank, 0x4000, a);
        }
        const unsigned bits = large_bank() ? 5 : 4;
        return bank_index((outer_bank() << bits) | (prg_bank(a, 0x3f) & ((1u << bits) - 1)), 0x2000, a);
    }

    std::size_t chr_index(std::uint16_t a) const override {
        const unsigned bits = large_bank() ? 8 : 7;
        return bank_index((outer_bank() << bits) | (chr_bank(a) & ((1u << bits) - 1)), 0x400, a);
    }

private:
    unsigned outer_bank() const { return ((outer_ >> 3) & 3) | ((outer_ >> 4) & 4); }
    bool large_bank() const { return (outer_ & 0xa0) == 0xa0; }

    void sync_state(StateArchive& state) override {
        Mmc3::sync_state(state);
        state.field(outer_);
    }

    std::uint8_t outer_{};
};

constexpr unsigned swap_bank_bits(unsigned bank, unsigned lo, unsigned hi) {
    const unsigned different = ((bank >> lo) ^ (bank >> hi)) & 1;
    return bank ^ ((different << lo) | (different << hi));
}

class MaliSplashBomb final : public CloneableMapper<MaliSplashBomb, Mmc3> {
public:
    using CloneableMapper::CloneableMapper;

    std::size_t prg_index(std::uint16_t a) const override {
        return bank_index(swap_bank_bits(prg_bank(a, 0x3f), 2, 3), 0x2000, a);
    }

    std::size_t chr_index(std::uint16_t a) const override {
        return bank_index(swap_bank_bits(chr_bank(a), 1, 5), 0x400, a);
    }

    void write_prg(std::uint16_t a, std::uint8_t value, std::uint64_t cycle) override {
        const unsigned low = ((a >> 3) | ((a & 0x4000) ? a >> 2 : 0)) & 1;
        Mmc3::write_prg((a & 0xfffe) | low, value, cycle);
    }
};

class Bmc1024CA1 final : public CloneableMapper<Bmc1024CA1, Mmc3> {
public:
    using CloneableMapper::CloneableMapper;

    void power() override {
        Mmc3::power();
        Mmc3::write_prg(0xa001, 0, 0);
        outer_ = 0;
    }

    std::optional<std::size_t> fixed_prg_ram_size() const override { return 0x2000; }

    void configure_memory(CartridgeMemory& memory) const override {
        Mmc3::configure_memory(memory);
        const auto declared = memory.bytes(MemoryRegion::ChrRam).size() +
                              memory.bytes(MemoryRegion::ChrNvram).size() +
                              memory.bytes(MemoryRegion::ChrCompatRam).size();
        if (declared < 0x2000) memory.add_board_region(MemoryRegion::Board, 0x2000 - declared, false);
    }

    std::size_t prg_index(std::uint16_t a) const override {
        const unsigned mask = outer_ & 8 ? 0x1f : 0x0f;
        return bank_index(((outer_ & 7) << 4) | (prg_bank(a, 0x3f) & mask), 0x2000, a);
    }

    std::size_t chr_index(std::uint16_t a) const override {
        const auto bank = chr_bank(a);
        if (outer_ & 0x10) return bank_index(bank & 7, 0x400, a);
        const unsigned mask = outer_ & 0x20 ? 0xff : 0x7f;
        return bank_index(((outer_ & 7) << 7) | (bank & mask), 0x400, a);
    }

    MemoryMapping chr_mapping(std::uint16_t a, const CartridgeMemory& memory, MemoryOperation op) const override {
        if (!(outer_ & 0x10)) {
            return memory.bytes(MemoryRegion::ChrRom).empty() ? MemoryMapping{} : Mmc3::chr_mapping(a, memory, op);
        }
        auto offset = chr_index(a);
        for (auto region : {MemoryRegion::ChrRam, MemoryRegion::ChrNvram, MemoryRegion::ChrCompatRam, MemoryRegion::Board}) {
            const auto size = memory.bytes(region).size();
            if (offset < size) return {region, offset, MemoryAccess::ReadWrite};
            offset -= size;
        }
        return {};
    }

    void write_memory_register(std::uint16_t a, std::uint8_t value, std::uint64_t cycle,
                               CartridgeMemory& memory) override {
        if ((a & 0xe000) == 0x6000 && ram_enabled() && !ram_write_protected() && !(outer_ & 7))
            outer_ = a & 0x3f;
        Mmc3::write_memory_register(a, value, cycle, memory);
    }

private:
    void sync_state(StateArchive& state) override {
        Mmc3::sync_state(state);
        state.field(outer_);
        state.valid &= outer_ < 0x40;
    }

    std::uint8_t outer_{};
};

class NewStar8In1 final : public CloneableMapper<NewStar8In1, Mmc3> {
public:
    using CloneableMapper::CloneableMapper;

    void power() override {
        Mmc3::power();
        outer_ = 0;
    }

    std::size_t prg_index(std::uint16_t a) const override {
        if (!(outer_ & 0x10)) return bank_index(outer_ & 0x0f, 0x8000, a);
        return bank_index(((outer_ & 0x0c) << 2) | (prg_bank(a, 0x3f) & 0x0f), 0x2000, a);
    }

    std::size_t chr_index(std::uint16_t a) const override {
        return bank_index(((outer_ & 0x0c) << 5) | (chr_bank(a) & 0x7f), 0x400, a);
    }

    void write_prg(std::uint16_t a, std::uint8_t value, std::uint64_t cycle) override {
        if (a & 0x1000) outer_ = value & 0x1f;
        else Mmc3::write_prg(a, value, cycle);
    }

private:
    void sync_state(StateArchive& state) override {
        Mmc3::sync_state(state);
        state.field(outer_);
        state.valid &= outer_ < 0x20;
    }

    std::uint8_t outer_{};
};

class CopyrightMulticart final : public Mmc3WramOverlay<CopyrightMulticart> {
public:
    using Mmc3WramOverlay::Mmc3WramOverlay;

    void power() override {
        Mmc3::power();
        Mmc3::write_prg(0xa001, 0, 0);
        prg_ = 0;
    }

    unsigned dip_count() const override { return 1; }

    std::size_t prg_index(std::uint16_t a) const override { return bank_index(prg_, 0x8000, a); }

    bool cpu_write(std::uint16_t a, std::uint8_t value, std::uint64_t) override {
        if ((a & 0xe000) != 0x6000) return false;
        if (!(a & 3) && overlay_writable()) prg_ = (value >> 1) & 3;
        return true;
    }

    CpuBusValue cpu_peek(std::uint16_t a, CpuBusValue mapped) const override {
        if ((a & 0xe003) == 0x6002 && overlay_writable())
            return {static_cast<std::uint8_t>(dip_value()), 1};
        return mapped;
    }

private:
    void sync_state(StateArchive& state) override {
        Mmc3::sync_state(state);
        state.field(prg_);
        state.valid &= prg_ < 4;
    }

    std::uint8_t prg_{};
};

}

std::span<const MapperRegistration> mmc3_k3033_registrations() {
    static constexpr MapperRegistration entries[]{
        {{322, 0}, "BMC-K-3033 (35-in-1)", make_mapper<K3033>},
        {{325, 0}, "UNL-MALISB (Super Mali Splash Bomb)", make_mapper<MaliSplashBomb>},
        {{327, 0}, "BMC-10-24-C-A1 (6-in-1)", make_mapper<Bmc1024CA1>},
        {{333, 0}, "BMC-NEWSTAR-GRM070-8IN1", make_mapper<NewStar8In1>},
        {{334, 0}, "5/20-in-1 1993 Copyright", make_mapper<CopyrightMulticart>},
    };
    return entries;
}

}
