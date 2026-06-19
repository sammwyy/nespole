#pragma once

#include "nes/board.hpp"

namespace nespole::nes {

class Axrom final : public CloneableMapper<Axrom, DiscreteMapper> {
public:
    using CloneableMapper::CloneableMapper;
    void power() override { bank_ = 0; mirror_ = Mirror::Lower; }
    std::size_t prg_index(std::uint16_t a) const override { return bank_index(bank_, 0x8000, a); }
    void write_prg(std::uint16_t, std::uint8_t value, std::uint64_t) override;
    Mirror mirror() const override { return mirror_; }

private:
    void sync_state(StateArchive&) override;
    void restore_legacy(const LegacyMapperState& s) override { bank_ = s.bank; mirror_ = s.mirror; }
    std::uint32_t bank_{};
    Mirror mirror_{Mirror::Lower};
};

}
