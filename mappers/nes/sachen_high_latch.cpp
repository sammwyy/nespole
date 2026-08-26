#include "nes/board.hpp"
#include "nes/mapper_registry.hpp"
#include "nes/state_archive.hpp"

namespace nespole::nes {
namespace {

// SA-008-A/Tengen 800008 (mapper 79 bit layout) and SA-0036 (mapper 145 bit layout)
// decode their latch on the PRG-ROM bus instead of $4100, so writes conflict with ROM.
class SachenHighLatch final : public CloneableMapper<SachenHighLatch> {
public:
    explicit SachenHighLatch(const RomHeader& header)
        : CloneableMapper(header), sa0036_(header.mapper == 149) {}

    void power() override { latch_ = 0; }
    bool ram_enabled() const override { return false; }
    bool bus_conflicts() const override { return true; }

    std::size_t prg_index(std::uint16_t a) const override {
        return bank_index(sa0036_ ? 0 : latch_ >> 3, 0x8000, a);
    }

    std::size_t chr_index(std::uint16_t a) const override {
        return bank_index(sa0036_ ? latch_ >> 7 : latch_ & 7, 0x2000, a);
    }

    void write_prg(std::uint16_t, std::uint8_t value, std::uint64_t) override {
        latch_ = value & data_pins();
    }

private:
    std::uint8_t data_pins() const { return sa0036_ ? 0x80 : 0x0f; }

    void sync_state(StateArchive& state) override {
        state.field(latch_);
        state.valid &= (latch_ & ~data_pins()) == 0;
    }

    const bool sa0036_;
    std::uint8_t latch_{};
};

}

std::span<const MapperRegistration> sachen_high_latch_registrations() {
    static constexpr MapperRegistration entries[]{
        {{148, 0}, "Sachen SA-008-A/Tengen 800008", make_mapper<SachenHighLatch>},
        {{149, 0}, "Sachen SA-0036", make_mapper<SachenHighLatch>},
    };
    return entries;
}

}
