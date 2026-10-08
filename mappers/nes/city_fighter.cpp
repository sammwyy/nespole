#include "nes/board.hpp"
#include "nes/mapper_registry.hpp"
#include "nes/vrc2_vrc4.hpp"

namespace nespole::nes {
namespace {

constexpr std::uint16_t swap_a13_a14(std::uint16_t a) {
    return (a & 0x9fff) | ((a & 0x2000) << 1) | ((a & 0x4000) >> 1);
}

class CityFighter final : public CloneableMapper<CityFighter, Vrc2Vrc4> {
public:
    explicit CityFighter(const RomHeader& header) : CloneableMapper(header, {{4, 8}, VrcChip::Vrc4}) {}

    void power() override {
        Vrc2Vrc4::reset();
        outer_ = dac_ = 0;
    }
    void reset() override {}

    bool ram_enabled() const override { return false; }

    std::size_t prg_index(std::uint16_t a) const override {
        const auto inner = prg_bank(swap_a13_a14(a), 3) & 3;
        return bank_index(outer_ * 4 + inner, 0x2000, a);
    }

    void write_prg(std::uint16_t a, std::uint8_t value, std::uint64_t cycle) override {
        switch (a & 0xf80c) {
        case 0x900c: outer_ = (value >> 2) & 3; return;
        case 0x980c: dac_ = value & 15; return;
        default: Vrc2Vrc4::write_prg(swap_a13_a14(a), value, cycle); break;
        }
    }

    // The ladder's absolute level relative to an APU pulse is not calibrated.
    float audio() const override { return dac_ / 15.f; }

private:
    void sync_state(StateArchive& state) override {
        Vrc2Vrc4::sync_state(state);
        state.fields(outer_, dac_);
        state.valid &= outer_ <= 3 && dac_ <= 15;
    }

    std::uint8_t outer_{}, dac_{};
};

}

std::span<const MapperRegistration> city_fighter_registrations() {
    static constexpr MapperRegistration entries[]{
        {{266, 0}, "UNL-CITYFIGHT", make_mapper<CityFighter>},
    };
    return entries;
}

}
