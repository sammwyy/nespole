#include "nes/board.hpp"
#include "nes/mapper_registry.hpp"
#include "nes/mmc1.hpp"
#include "nes/vrc2_vrc4.hpp"
#include "nes/state_archive.hpp"

namespace nespole::nes {
namespace {

// YY841157C: a VRC2 whose µ-write interface latches PRG/CHR A17-A18 at $6000-$6FFF.
class Yy841157c final : public CloneableMapper<Yy841157c, Vrc2Vrc4> {
public:
    explicit Yy841157c(const RomHeader& header) : CloneableMapper(header, {{0x01, 0x02}, VrcChip::Vrc2}) {}

    void power() override { reset(); }
    void reset() override {
        Vrc2Vrc4::reset();
        outer_ = 0;
    }

    std::size_t prg_index(std::uint16_t a) const override {
        return bank_index(std::size_t(outer_) << 4 | (prg_bank(a, 15) & 15), 0x2000, a);
    }

    std::size_t chr_index(std::uint16_t a) const override {
        return bank_index(std::size_t(outer_) << 7 | (chr_banks_[(a >> 10) & 7] & 0x7f), 0x400, a);
    }

    void write_memory_register(std::uint16_t a, std::uint8_t v, std::uint64_t cycle,
                               CartridgeMemory& memory) override {
        if ((a & 0xf000) == 0x6000) outer_ = v & 3;
        Vrc2Vrc4::write_memory_register(a, v, cycle, memory);
    }

private:
    void sync_state(StateArchive& state) override {
        Vrc2Vrc4::sync_state(state);
        state.field(outer_);
    }

    std::uint8_t outer_{};
};

// JY820845C: an MMC1 plus a PAL outer bank register at $7000-$7FFF that either keeps the MMC1's
// 128 KiB PRG / 32 KiB CHR window or switches to an MHROM latch that the MMC1 still sees.
class Jy820845c final : public CloneableMapper<Jy820845c, Mmc1> {
public:
    using CloneableMapper::CloneableMapper;

    void power() override {
        Mmc1::power();
        latch_ = outer_ = 0;
    }

    void reset() override { latch_ = outer_ = 0; }

    std::size_t prg_index(std::uint16_t a) const override {
        if (mmc1_mode()) return Mmc1::prg_index(a);
        return bank_index((outer_ & 7u) << 1 | (latch_ >> 4 & 1), 0x8000, a);
    }

    std::size_t chr_index(std::uint16_t a) const override {
        if (mmc1_mode()) return Mmc1::chr_index(a);
        return bank_index((outer_ & 6u) << 1 | (latch_ & 3), 0x2000, a);
    }

    void write_memory_register(std::uint16_t a, std::uint8_t v, std::uint64_t cycle,
                               CartridgeMemory& memory) override {
        if ((a & 0xf000) == 0x7000 && !(outer_ & 8)) outer_ = a & 15;
        Mmc1::write_memory_register(a, v, cycle, memory);
    }

    void write_prg(std::uint16_t a, std::uint8_t v, std::uint64_t cycle) override {
        latch_ = v;
        Mmc1::write_prg(a, v, cycle);
    }

private:
    bool mmc1_mode() const { return (outer_ & 6) == 6; }
    std::size_t map_prg_bank(std::size_t bank) const override { return (outer_ & 6u) << 2 | (bank & 7); }
    std::size_t map_chr_bank(std::size_t bank) const override { return (outer_ & 6u) << 2 | (bank & 7); }

    void sync_state(StateArchive& state) override {
        Mmc1::sync_state(state);
        state.fields(latch_, outer_);
    }

    std::uint8_t latch_{}, outer_{};
};

}

std::span<const MapperRegistration> jy_vrc2_mmc1_registrations() {
    static constexpr MapperRegistration entries[]{
        {{450, 0}, "YY841157C", make_mapper<Yy841157c>},
        {{550, 0}, "JY820845C", make_mapper<Jy820845c>},
    };
    return entries;
}

}
