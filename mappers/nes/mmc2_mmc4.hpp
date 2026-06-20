#pragma once

#include "nes/mapper.hpp"

namespace nespole::nes {

class Mmc2Mmc4 final : public CloneableMapper<Mmc2Mmc4> {
public:
    Mmc2Mmc4(const RomHeader& header, bool mmc4);
    void power() override;
    bool accepts_memory_layout(const RomHeader& header) const override;
    std::size_t prg_index(std::uint16_t a) const override;
    std::size_t chr_index(std::uint16_t a) const override;
    void write_prg(std::uint16_t a, std::uint8_t value, std::uint64_t) override;
    void chr_read(std::uint16_t a) override;
    Mirror mirror() const override { return mirror_; }
    bool legacy_work_ram() const override { return legacy_work_ram_; }

private:
    void sync_state(StateArchive&) override;
    void restore_legacy(const LegacyMapperState&) override;

    bool mmc4_{};
    bool legacy_work_ram_{};
    Mirror mirror_{};
    std::uint32_t bank_{};
    std::array<std::uint32_t, 4> chr_banks_{};
    bool latch0_{}, latch1_{};
};

}
