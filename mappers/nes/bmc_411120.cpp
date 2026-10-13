#include "nes/board.hpp"
#include "nes/mapper_registry.hpp"
#include "nes/mmc3_wram_overlay.hpp"
#include "nes/state_archive.hpp"

namespace nespole::nes {
namespace {

class Bmc411120 final : public Mmc3WramOverlay<Bmc411120> {
public:
    using Mmc3WramOverlay::Mmc3WramOverlay;

    void power() override {
        Mmc3::power();
        Mmc3::write_prg(0xa001, 0, 0);
        outer_ = 0;
    }
    unsigned dip_count() const override { return 1; }

    bool cpu_write(std::uint16_t a, std::uint8_t value, std::uint64_t) override {
        if ((a & 0xe000) != 0x6000) return false;
        if (overlay_writable()) outer_ = value & 0x3f;
        return true;
    }

    std::size_t prg_index(std::uint16_t a) const override {
        const unsigned outer = outer_ & 7;
        if (outer_ & (dip_value() ? 0x0c : 0x08))
            return bank_index((outer << 2) | (outer_ >> 4), 0x8000, a);
        return bank_index((outer << 4) | (prg_bank(a, 0x0f) & 0x0f), 0x2000, a);
    }
    std::size_t chr_index(std::uint16_t a) const override {
        return bank_index(((outer_ & 7) << 7) | (chr_bank(a) & 0x7f), 0x400, a);
    }

private:
    void sync_state(StateArchive& state) override {
        Mmc3::sync_state(state);
        state.field(outer_);
        state.valid &= outer_ < 0x40;
    }

    std::uint8_t outer_{};
};

}

std::span<const MapperRegistration> bmc_411120_registrations() {
    static constexpr MapperRegistration entries[]{
        {{287, 0}, "BMC-411120-C / BMC-K-3088", make_mapper<Bmc411120>},
    };
    return entries;
}

}
