#include "nes/board.hpp"
#include "nes/mapper_registry.hpp"
#include "nes/sachen.hpp"
#include "nes/state_archive.hpp"

#include <array>

namespace nespole::nes {
namespace {

// Eight three-bit registers in an ASIC marked "74LS374N". SA-015/SA-630 (150) and
// SA-020A (243) wire the CHR bits differently; R0, R1 and R3 only store data.
class Sachen74ls374n final : public CloneableMapper<Sachen74ls374n> {
public:
    explicit Sachen74ls374n(const RomHeader& header)
        : CloneableMapper(header), sa020a_(header.mapper == 243) {}

    void power() override {
        select_ = 0;
        regs_ = {};
    }

    // SA-015 solder pad: set ties ASIC D2 to Vcc, so writes see D2 high and reads leave it floating.
    unsigned dip_count() const override { return sa020a_ ? 0 : 1; }
    bool ram_enabled() const override { return false; }

    std::size_t prg_index(std::uint16_t a) const override {
        return bank_index(regs_[5] & 3, 0x8000, a);
    }

    std::size_t chr_index(std::uint16_t a) const override {
        const unsigned r2 = regs_[2] & 1, r4 = regs_[4] & 1, r6 = regs_[6] & 3;
        // SA-015 stops at CHR A15; R2 as A16 serves Honey Peach dumps misfiled as mapper 150.
        const unsigned bank = sa020a_ ? r2 | (r4 << 1) | (r6 << 2) : (r2 << 3) | (r4 << 2) | r6;
        return bank_index(bank, 0x2000, a);
    }

    MemoryMapping nametable_mapping(std::uint16_t a, MemoryOperation) const override {
        const unsigned a10 = (a >> 10) & 1, a11 = (a >> 11) & 1;
        unsigned page{};
        switch ((regs_[7] >> 1) & 3) {
        case 0: page = a10 & a11; break;
        case 1: page = a11; break;
        case 2: page = a10; break;
        case 3: page = 1; break;
        }
        return {MemoryRegion::Ciram, bank_index(page, 0x400, a), MemoryAccess::ReadWrite};
    }

    CpuBusValue cpu_peek(std::uint16_t a, CpuBusValue mapped) const override {
        if (!sachen_expansion_selected(a, 0xc100) || !(a & 1)) return mapped;
        const std::uint8_t pins = d2_tied_high() ? 0x03 : 0x07;
        return {static_cast<std::uint8_t>(regs_[select_] & pins), pins};
    }

    bool cpu_write(std::uint16_t a, std::uint8_t value, std::uint64_t) override {
        if (!sachen_expansion_selected(a, 0xc100)) return false;
        if (d2_tied_high()) value |= 4;
        if (a & 1) regs_[select_] = value & 7;
        else select_ = value & 7;
        return true;
    }

private:
    bool d2_tied_high() const { return dip_value() & 1; }

    void sync_state(StateArchive& state) override {
        state.fields(select_, regs_);
        state.valid &= select_ < regs_.size();
        for (const auto reg : regs_) state.valid &= reg < 8;
    }

    const bool sa020a_;
    std::uint8_t select_{};
    std::array<std::uint8_t, 8> regs_{};
};

}

std::span<const MapperRegistration> sachen_74ls374n_registrations() {
    static constexpr MapperRegistration entries[]{
        {{150, 0}, "Sachen SA-015/SA-630 (74LS374N)", make_mapper<Sachen74ls374n>},
        {{243, 0}, "Sachen SA-020A (74LS374N)", make_mapper<Sachen74ls374n>},
    };
    return entries;
}

}
