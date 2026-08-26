#include "nes/board.hpp"
#include "nes/mapper_registry.hpp"
#include "nes/sachen.hpp"
#include "nes/state_archive.hpp"

#include <array>

namespace nespole::nes {
namespace {

unsigned chr_shift_for(unsigned mapper) {
    switch (mapper) {
    case 141: return 1;
    case 139: return 2;
    default: return 0;
    }
}

class Sachen8259 final : public CloneableMapper<Sachen8259> {
public:
    explicit Sachen8259(const RomHeader& header)
        : CloneableMapper(header),
          variant_d_(header.mapper == 137),
          shift_(chr_shift_for(header.mapper)),
          chr_size_(header.chr_rom_size) {}

    bool accepts_memory_layout(const RomHeader& header) const override {
        if (!Mapper::accepts_memory_layout(header)) return false;
        if (variant_d_ && header.chr_rom_size && header.chr_rom_size % 0x1000 != 0) return false;
        return true;
    }

    void power() override {
        select_ = 0;
        regs_ = {};
    }

    bool ram_enabled() const override { return false; }

    std::size_t prg_index(std::uint16_t a) const override {
        return bank_index(regs_[5], 0x8000, a);
    }

    std::size_t chr_index(std::uint16_t a) const override {
        if (!chr_size_ && chr_ram_size_ == 0x2000) return a & 0x1fff;
        const bool simple = (regs_[7] & 1) != 0;
        if (variant_d_) {
            if (a >= 0x1000) {
                const auto total = chr_size_ ? chr_size_ : chr_ram_size_;
                return (total - 0x1000) + (a & 0x0fff);
            }
            const unsigned slot = (a >> 10) & 3;
            unsigned bank = regs_[simple ? 0 : slot];
            switch (slot) {
            case 1: bank |= (regs_[4] & 1u) << 4; break;
            case 2: bank |= (regs_[4] & 2u) << 3; break;
            case 3: bank |= ((regs_[4] & 4u) << 2) | ((regs_[6] & 1u) << 3); break;
            default: break;
            }
            return bank_index(bank, 0x400, a);
        }
        const unsigned slot = (a >> 11) & 3;
        const unsigned bank = (unsigned(regs_[4]) << 3) | regs_[simple ? 0 : slot];
        return bank_index(bank, std::size_t{0x800} << shift_, a);
    }

    MemoryMapping nametable_mapping(std::uint16_t a, MemoryOperation) const override {
        const unsigned a10 = (a >> 10) & 1;
        const unsigned a11 = (a >> 11) & 1;
        // 8259D swaps PPU A10 and A11 at the SA8259A nametable inputs.
        const unsigned p0 = variant_d_ ? a11 : a10;
        const unsigned p1 = variant_d_ ? a10 : a11;
        unsigned page = p0;
        if (!(regs_[7] & 1)) {
            switch ((regs_[7] >> 1) & 3) {
            case 0: page = p0; break;
            case 1: page = p1; break;
            case 2: page = p0 | p1; break;
            case 3: page = 0; break;
            }
        }
        return {MemoryRegion::Ciram, bank_index(page, 0x400, a), MemoryAccess::ReadWrite};
    }

    bool cpu_write(std::uint16_t a, std::uint8_t value, std::uint64_t) override {
        if (!sachen_expansion_selected(a, 0xc100)) return false;
        if (a & 1) regs_[select_] = value & 7;
        else select_ = value & 7;
        return true;
    }

private:
    void sync_state(StateArchive& state) override {
        state.fields(select_, regs_);
        state.valid &= select_ < regs_.size();
        for (const auto reg : regs_) state.valid &= reg < 8;
    }

    const bool variant_d_{};
    const unsigned shift_{};
    const std::size_t chr_size_{};
    std::uint8_t select_{};
    std::array<std::uint8_t, 8> regs_{};
};

}

std::span<const MapperRegistration> sachen_8259_registrations() {
    static constexpr MapperRegistration entries[]{
        {{137, 0}, "Sachen 8259D", make_mapper<Sachen8259>},
        {{138, 0}, "Sachen 8259B", make_mapper<Sachen8259>},
        {{139, 0}, "Sachen 8259C", make_mapper<Sachen8259>},
        {{141, 0}, "Sachen 8259A", make_mapper<Sachen8259>},
    };
    return entries;
}

}
