#pragma once

#include "nes/board.hpp"

namespace nespole::nes {

class Cnrom final : public CloneableMapper<Cnrom, DiscreteMapper> {
public:
    using CloneableMapper::CloneableMapper;
    void power() override { bank_ = 0; }
    std::size_t chr_index(std::uint16_t a) const override { return bank_ * 0x2000u + a; }
    void write_prg(std::uint16_t, std::uint8_t value, std::uint64_t) override { bank_ = value & 15; }

private:
    void sync_state(StateArchive&) override;
    void restore_legacy(const LegacyMapperState& s) override { bank_ = s.banks[0]; }
    std::uint32_t bank_{};
};

}
