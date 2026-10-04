#include "common/patch.hpp"
#include "nes/board.hpp"
#include "nes/mapper_registry.hpp"
#include "nes/state_archive.hpp"

namespace nespole::nes {
namespace {

class Jy043 final : public CloneableMapper<Jy043> {
public:
    using CloneableMapper::CloneableMapper;

    bool accepts_memory_layout(const RomHeader& header) const override {
        return header.prg_rom_size == 0x8000 && header.chr_rom_size == 0x8000 &&
               (header.nametable_layout == NametableLayout::Horizontal ||
                header.nametable_layout == NametableLayout::Vertical);
    }
    bool uses_header_ram() const override { return false; }
    bool ram_enabled() const override { return false; }

    std::string_view rom_payload_error(std::span<const std::uint8_t> rom) const override {
        // MesenNesDB lists these same-size Sunsoft-1 dumps under mapper 184.
        switch (crc32(rom)) {
        case 0x3a8f81b0:
        case 0x62217ba7:
        case 0x6d94bc4f:
            return "Sunsoft-1 ROM uses obsolete mapper 122; use mapper 184";
        default:
            return {};
        }
    }

    void power() override { chr_banks_ = {}; }

    void write_prg(std::uint16_t address, std::uint8_t value, std::uint64_t) override {
        chr_banks_[address & 1] = value & 7;
    }

    std::size_t chr_index(std::uint16_t address) const override {
        return bank_index(chr_banks_[(address >> 12) & 1], 0x1000, address);
    }

private:
    void sync_state(StateArchive& state) override {
        state.field(chr_banks_);
        state.valid &= chr_banks_[0] < 8 && chr_banks_[1] < 8;
    }

    std::array<std::uint8_t, 2> chr_banks_{};
};

}

std::span<const MapperRegistration> jy043_registrations() {
    static constexpr MapperRegistration entries[]{
        {{122, 0}, "JY043", make_mapper<Jy043>},
    };
    return entries;
}

}
