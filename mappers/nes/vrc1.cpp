#include "nes/board.hpp"
#include "nes/mapper_registry.hpp"
#include "nes/state_archive.hpp"

namespace nespole::nes {
namespace {

class Vrc1 final : public CloneableMapper<Vrc1> {
public:
    explicit Vrc1(const RomHeader& header, unsigned prg_mask = 0x0f)
        : CloneableMapper(header), prg_mask_(prg_mask) {
        // VS System cabinets always provide four nametable pages, whatever the header's layout bits say.
        if (header.console == RomConsole::VsSystem || header.mapper == 151) initial_mirror_ = Mirror::Four;
        power();
    }

    void power() override {
        mirror_ = initial_mirror_;
        prg_.fill(0);
        chr_.fill(0);
    }

    std::size_t prg_index(std::uint16_t a) const override {
        const unsigned slot = (a - 0x8000) >> 13;
        return bank_index(slot == 3 ? prg_size_ / 0x2000 - 1 : prg_[slot], 0x2000, a);
    }

    std::size_t chr_index(std::uint16_t a) const override { return bank_index(chr_[a >> 12], 0x1000, a); }
    Mirror mirror() const override { return mirror_; }
    bool ram_enabled() const override { return false; }

    void write_prg(std::uint16_t a, std::uint8_t value, std::uint64_t) override {
        switch (a >> 12) {
        case 0x8: prg_[0] = value & prg_mask_; break;
        case 0x9:
            // Four-screen boards (VS System) ignore the mirroring bit.
            if (initial_mirror_ != Mirror::Four) mirror_ = hv_mirror(value);
            chr_[0] = (chr_[0] & 15) | ((value & 2) << 3);
            chr_[1] = (chr_[1] & 15) | ((value & 4) << 2);
            break;
        case 0xa: prg_[1] = value & prg_mask_; break;
        case 0xc: prg_[2] = value & prg_mask_; break;
        case 0xe: chr_[0] = (chr_[0] & 16) | (value & 15); break;
        case 0xf: chr_[1] = (chr_[1] & 16) | (value & 15); break;
        }
    }

private:
    void sync_state(StateArchive& state) override {
        state.fields(mirror_, prg_, chr_);
        state.valid &= mirror_ == Mirror::Horizontal || mirror_ == Mirror::Vertical || mirror_ == Mirror::Four;
        state.valid &= std::ranges::all_of(prg_, [this](auto bank) { return bank <= prg_mask_; }) &&
                       std::ranges::all_of(chr_, [](auto bank) { return bank < 32; });
    }

    const unsigned prg_mask_;
    Mirror mirror_{};
    std::array<std::uint8_t, 3> prg_{};
    std::array<std::uint8_t, 2> chr_{};
};

}

std::unique_ptr<Mapper> make_blaze_vrc1(const RomHeader& header) {
    return std::make_unique<Vrc1>(header, 0x7f);
}

std::span<const MapperRegistration> vrc1_registrations() {
    static constexpr MapperRegistration entries[]{
        {{75, 0}, "VRC1", make_mapper<Vrc1>},
        // Legacy iNES number for the VS System VRC1 dumps; NES 2.0 uses 75 with a VS console header.
        {{151, 0}, "VRC1 (VS System legacy alias)", make_mapper<Vrc1>},
    };
    return entries;
}

}
