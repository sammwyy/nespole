#pragma once

#include "nes/board.hpp"

namespace nespole::nes {

class Gxrom final : public CloneableMapper<Gxrom, DiscreteMapper> {
public:
    using CloneableMapper::CloneableMapper;
    void power() override { prg_bank_ = chr_bank_ = 0; }
    bool bus_conflicts() const override { return true; }
    std::size_t prg_index(std::uint16_t a) const override { return bank_index(prg_bank_, 0x8000, a); }
    std::size_t chr_index(std::uint16_t a) const override { return chr_bank_ * 0x2000u + a; }
    void write_prg(std::uint16_t, std::uint8_t value, std::uint64_t) override;

private:
    void sync_state(StateArchive&) override;
    void restore_legacy(const LegacyMapperState& s) override { prg_bank_ = s.bank; chr_bank_ = s.banks[0]; }
    std::uint32_t prg_bank_{}, chr_bank_{};
};

}
