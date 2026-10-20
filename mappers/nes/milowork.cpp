#include "nes/board.hpp"
#include "nes/mapper_registry.hpp"
#include "nes/state_archive.hpp"

namespace nespole::nes {
namespace {

// Milowork FCFC1 (A mode) and compatible multicart PCBs (NES 2.0 Mapper 429).
class Milowork429 final : public CloneableMapper<Milowork429, DiscreteMapper> {
public:
    explicit Milowork429(const RomHeader& header) : CloneableMapper(header) {
        if (!header.chr_rom_size) chr_ram_size_ = std::max<std::size_t>(chr_ram_size_, 0x8000);
    }

    void power() override { latch_ = submapper_ == 2 ? 0x00 : 0x04; }
    void reset() override { power(); }
    bool ram_enabled() const override { return false; }

    Mirror mirror() const override {
        if (submapper_ == 1) return (latch_ & 0x80u) ? Mirror::Upper : Mirror::Lower;
        return initial_mirror_;
    }

    std::size_t prg_index(std::uint16_t a) const override {
        const unsigned bank = submapper_ == 2 ? ((latch_ >> 2) & 0x03u) : ((latch_ >> 2) & 0x1fu);
        return bank_index(bank, 0x8000, a);
    }

    std::size_t chr_index(std::uint16_t a) const override {
        unsigned bank = latch_ & 0x03u;
        if (submapper_ == 2 && (latch_ & 0x0cu) == 0x0cu) bank |= 4u;
        return bank_index(bank, 0x2000, a);
    }

    void write_prg(std::uint16_t, std::uint8_t value, std::uint64_t) override {
        latch_ = value & latch_mask();
    }

private:
    std::uint8_t latch_mask() const {
        return submapper_ == 2 ? 0x0fu : submapper_ == 1 ? 0xffu : 0x7fu;
    }

    void sync_state(StateArchive& state) override {
        state.field(latch_);
        state.valid &= !(latch_ & ~latch_mask());
    }

    std::uint8_t latch_{};
};

}

std::span<const MapperRegistration> milowork_registrations() {
    static constexpr MapperRegistration entries[]{
        {{429, 0}, "Milowork FCFC1", make_mapper<Milowork429>},
        {{429, 1}, "Milowork FCFC1 DIY", make_mapper<Milowork429>},
        {{429, 2}, "810831 PCB", make_mapper<Milowork429>},
    };
    return entries;
}

}
