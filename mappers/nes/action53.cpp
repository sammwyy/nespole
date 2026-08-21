#include "nes/board.hpp"
#include "nes/mapper_registry.hpp"
#include "nes/state_archive.hpp"

namespace nespole::nes {
namespace {

class Action53 final : public CloneableMapper<Action53> {
public:
    using CloneableMapper::CloneableMapper;

    bool accepts_memory_layout(const RomHeader& header) const override {
        const auto size = header.prg_rom_size;
        return size && size <= 0x800000 && size % 0x4000 == 0;
    }

    void power() override {
        select_ = chr_ = inner_ = 0;
        mode_ = (prg_size_ & 0x4000) ? 8 : 0;
        outer_ = (prg_size_ - 1) / 0x8000;
    }

    std::size_t prg_index(std::uint16_t address) const override {
        const unsigned half = (address >> 14) & 1;
        const unsigned prg_mode = (mode_ >> 2) & 3;
        const unsigned outer = unsigned(outer_) << 1;
        if ((prg_mode ^ half) == 2) return bank_index(outer | half, 0x4000, address);
        const unsigned mask = (2u << (mode_ >> 4)) - 1;
        const unsigned inner = (prg_mode & 2) ? inner_ : (unsigned(inner_) << 1) | half;
        return bank_index((outer & ~mask) | (inner & mask), 0x4000, address);
    }

    std::size_t chr_index(std::uint16_t address) const override { return bank_index(chr_, 0x2000, address); }

    Mirror mirror() const override {
        constexpr std::array modes{Mirror::Lower, Mirror::Upper, Mirror::Vertical, Mirror::Horizontal};
        return modes[mode_ & 3];
    }

    void write_memory_register(std::uint16_t address, std::uint8_t value, std::uint64_t,
                               CartridgeMemory&) override {
        if (address >= 0x5000 && address < 0x6000) {
            select_ = value & 0x81;
        } else if (address >= 0x8000) {
            if (!(select_ & 0x80) && !(mode_ & 2))
                mode_ = (mode_ & ~1) | ((value >> 4) & 1);
            switch (select_) {
            case 0x00: chr_ = value & 3; break;
            case 0x01: inner_ = value & 15; break;
            case 0x80: mode_ = value & 0x3f; break;
            case 0x81: outer_ = value; break;
            }
        }
    }

private:
    void sync_state(StateArchive& state) override {
        state.fields(select_, chr_, inner_, mode_, outer_);
        state.valid &= !(select_ & 0x7e) && chr_ < 4 && inner_ < 16 && mode_ < 64;
    }

    std::uint8_t select_{}, chr_{}, inner_{}, mode_{}, outer_{};
};

}

std::span<const MapperRegistration> action53_registrations() {
    static constexpr MapperRegistration entries[]{{{28, 0}, "Action 53", make_mapper<Action53>}};
    return entries;
}

}
