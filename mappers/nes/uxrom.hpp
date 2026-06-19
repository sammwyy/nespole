#pragma once

#include "nes/board.hpp"

namespace nespole::nes {

class Uxrom final : public CloneableMapper<Uxrom, DiscreteMapper> {
public:
    explicit Uxrom(const RomHeader& header)
        : CloneableMapper(header), un1rom_(header.mapper == 94), fixed_first_bank_(header.mapper == 180) {}
    void power() override { bank_ = 0; }
    bool accepts_memory_layout(const RomHeader& header) const override {
        return header.prg_rom_size >= 0x4000 && header.prg_rom_size % 0x4000 == 0;
    }
    bool bus_conflicts() const override { return un1rom_ || fixed_first_bank_ || DiscreteMapper::bus_conflicts(); }
    std::size_t prg_index(std::uint16_t a) const override;
    void write_prg(std::uint16_t, std::uint8_t value, std::uint64_t) override {
        if (un1rom_) bank_ = (value >> 2) & 7;
        else if (fixed_first_bank_) bank_ = value & 7;
        else bank_ = value;
    }

private:
    void sync_state(StateArchive&) override;
    void restore_legacy(const LegacyMapperState& s) override { bank_ = s.bank; }
    bool un1rom_{}, fixed_first_bank_{};
    std::uint32_t bank_{};
};

}
