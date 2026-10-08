#include "nes/board.hpp"
#include "nes/mapper_registry.hpp"
#include "nes/state_archive.hpp"

namespace nespole::nes {
namespace {

class MagicKidGooGoo final : public CloneableMapper<MagicKidGooGoo> {
public:
    using CloneableMapper::CloneableMapper;

    void power() override {
        prg_bank_ = 0;
        chr_banks_ = {};
    }
    bool accepts_memory_layout(const RomHeader& header) const override {
        return prg_size_ >= 0x4000 && prg_size_ % 0x4000 == 0 &&
               header.chr_rom_size && header.chr_rom_size % 0x800 == 0;
    }
    std::optional<std::size_t> fixed_prg_ram_size() const override { return 0x2000; }
    Mirror mirror() const override { return Mirror::Vertical; }

    std::size_t prg_index(std::uint16_t address) const override {
        return bank_index(address < 0xc000 ? prg_bank_ : 0, 0x4000, address);
    }
    std::size_t chr_index(std::uint16_t address) const override {
        return bank_index(chr_banks_[(address >> 11) & 3], 0x800, address);
    }
    void write_prg(std::uint16_t address, std::uint8_t value, std::uint64_t) override {
        switch (address & 0xe000) {
        case 0x8000: prg_bank_ = value & 7; break;
        case 0xa000: chr_banks_[address & 3] = value; break;
        case 0xc000: prg_bank_ = 8 | (value & 7); break;
        }
    }

private:
    void sync_state(StateArchive& state) override {
        state.fields(prg_bank_, chr_banks_);
        state.valid &= prg_bank_ < 16;
    }

    std::uint8_t prg_bank_{};
    std::array<std::uint8_t, 4> chr_banks_{};
};

}

std::span<const MapperRegistration> zemina_registrations() {
    static constexpr MapperRegistration entries[]{{{190, 0}, "Zemina Magic Kid GooGoo", make_mapper<MagicKidGooGoo>}};
    return entries;
}

}
