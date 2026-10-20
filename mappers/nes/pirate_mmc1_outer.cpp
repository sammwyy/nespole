#include "nes/board.hpp"
#include "nes/mapper_registry.hpp"
#include "nes/mmc1.hpp"
#include "nes/state_archive.hpp"

namespace nespole::nes {
namespace {

// NES 2.0 Mapper 461 (CM-9309, 6-in-1 Wuzi Gun): MMC1A clone with $6000-$7FFF
// address-latched outer bank register, NROM-128 / MMC1 PRG modes, and two CHR
// ROM chips (256 KiB followed by 32 KiB).
class Cm9309 final : public CloneableMapper<Cm9309, Mmc1> {
public:
    using CloneableMapper::CloneableMapper;

    void power() override {
        Mmc1::power();
        outer_ = 0;
    }
    void reset() override { power(); }

    bool legacy_work_ram() const override { return false; }
    bool ram_enabled() const override { return true; }

    MemoryMapping cpu_mapping(std::uint16_t a, const CartridgeMemory& memory, MemoryOperation op) const override {
        return a >= 0x8000 ? Mapper::cpu_mapping(a, memory, op) : MemoryMapping{};
    }

    std::size_t prg_index(std::uint16_t a) const override {
        if (!(outer_ & 0x04u)) return bank_index(outer_ & 0x0fu, 0x4000, a);
        const unsigned mask = (outer_ & 0x08u) ? 0x03u : 0x07u;
        const unsigned base = (outer_ & 0x0cu) & ~mask;
        return bank_index(base | (prg_bank(a, banks_[2] & 0x0fu, 0x0fu) & mask), 0x4000, a);
    }

    void write_memory_register(std::uint16_t a, std::uint8_t v, std::uint64_t cycle,
                               CartridgeMemory& memory) override {
        if ((a & 0xe000) == 0x6000) {
            outer_ = a & 0x0fu;
            return;
        }
        Mmc1::write_memory_register(a, v, cycle, memory);
    }

protected:
    std::size_t map_chr_bank(std::size_t bank) const override {
        if (!(outer_ & 0x04u)) return 0x40u | (bank & 0x07u);
        return ((outer_ & 0x08u) << 2) | (bank & 0x1fu);
    }

    void sync_state(StateArchive& state) override {
        Mmc1::sync_state(state);
        state.field(outer_);
        state.valid &= outer_ < 16;
    }

private:
    std::uint8_t outer_{};
};

// NES 2.0 Mapper 543 (1996 5-in-1 CH-501): AX5904 MMC1 clone with a 4-bit
// LSB-first serial outer register at $5000-$5FFF (data bit D3), selecting
// 256 KiB outer PRG banks and two 32 KiB battery-backed SRAM chips wired as
// SOROM (PRG A19 = 0) and SNROM (PRG A19 = 1).
class Ch501 final : public CloneableMapper<Ch501, Mmc1> {
public:
    using CloneableMapper::CloneableMapper;

    void power() override {
        Mmc1::power();
        outer_ = outer_shift_ = outer_bits_ = 0;
    }
    void reset() override { power(); }

    bool ram_enabled() const override { return !(banks_[2] & 0x10u); }

    std::size_t prg_index(std::uint16_t a) const override {
        const unsigned bank = prg_bank(a, banks_[2] & 0x0fu, 0x0fu);
        return bank_index(((outer_ & 0x07u) << 4) | bank, 0x4000, a);
    }

    MemoryMapping cpu_mapping(std::uint16_t a, const CartridgeMemory& memory, MemoryOperation op) const override {
        if (a < 0x6000 || a >= 0x8000) return Mapper::cpu_mapping(a, memory, op);
        if (!ram_enabled()) return {};
        const std::size_t total = memory.bytes(MemoryRegion::PrgRam).size() +
                                  memory.bytes(MemoryRegion::PrgNvram).size();
        if (!total) return {};
        const unsigned bank = (outer_ & 0x02u)
            ? (0x04u | ((outer_ & 0x04u) >> 1) | (outer_ & 0x01u))
            : (((outer_ & 0x01u) << 1) | ((active_chr() >> 3) & 1u));
        auto offset = bank_index(bank, 0x2000, a) % total;
        for (const auto region : {MemoryRegion::PrgRam, MemoryRegion::PrgNvram}) {
            const auto size = memory.bytes(region).size();
            if (offset < size) return {region, offset, MemoryAccess::ReadWrite};
            offset -= size;
        }
        return {};
    }

    void write_memory_register(std::uint16_t a, std::uint8_t v, std::uint64_t cycle,
                               CartridgeMemory& memory) override {
        if ((a & 0xf000) == 0x5000) {
            outer_shift_ = static_cast<std::uint8_t>((outer_shift_ >> 1) | (v & 0x08u));
            if (++outer_bits_ == 4) {
                outer_ = outer_shift_;
                outer_shift_ = 0;
                outer_bits_ = 0;
            }
            return;
        }
        Mmc1::write_memory_register(a, v, cycle, memory);
    }

protected:
    std::size_t map_chr_bank(std::size_t bank) const override { return bank & 1u; }

    void sync_state(StateArchive& state) override {
        Mmc1::sync_state(state);
        state.fields(outer_, outer_shift_, outer_bits_);
        state.valid &= outer_ < 16 && outer_shift_ < 16 && outer_bits_ < 4;
    }

private:
    std::uint8_t outer_{}, outer_shift_{}, outer_bits_{};
};

}

std::span<const MapperRegistration> pirate_mmc1_outer_registrations() {
    static constexpr MapperRegistration entries[]{
        {{461, 0}, "CM-9309 6-in-1", make_mapper<Cm9309>},
        {{543, 0}, "CH-501 5-in-1", make_mapper<Ch501>},
    };
    return entries;
}

}
