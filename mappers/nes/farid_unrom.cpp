#include "nes/board.hpp"
#include "nes/mapper_registry.hpp"
#include "nes/state_archive.hpp"

namespace nespole::nes {
namespace {

class FaridUnrom final : public CloneableMapper<FaridUnrom> {
public:
    using CloneableMapper::CloneableMapper;

    void power() override { latch_ = 0; }
    void reset() override { latch_ &= 0x87; }
    bool bus_conflicts() const override { return true; }

    std::size_t prg_index(std::uint16_t address) const override {
        const unsigned outer = (latch_ & 0x70) >> 1;
        return bank_index(outer | (address < 0xc000 ? latch_ & 7 : 7), 0x4000, address);
    }

    void write_prg(std::uint16_t, std::uint8_t value, std::uint64_t) override {
        if (!(latch_ & 0x88) && (value & 0x80)) latch_ = value & 0x78;
        latch_ = (latch_ & 0x78) | (value & 0x87);
    }

private:
    void sync_state(StateArchive& state) override { state.field(latch_); }

    std::uint8_t latch_{};
};

}

std::span<const MapperRegistration> farid_unrom_registrations() {
    static constexpr MapperRegistration entries[]{{{324, 0}, "Farid UNROM 8-in-1", make_mapper<FaridUnrom>}};
    return entries;
}

}
