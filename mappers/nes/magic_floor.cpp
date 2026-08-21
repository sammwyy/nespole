#include "nes/mapper_registry.hpp"

namespace nespole::nes {
namespace {

class MagicFloor final : public CloneableMapper<MagicFloor> {
public:
    explicit MagicFloor(const RomHeader& header)
        : CloneableMapper(header),
          ciram_line_(header.nametable_layout == NametableLayout::Alternative ||
                      header.nametable_layout == NametableLayout::FourScreen ?
                      12 + header.nametable_vertical_bit : 11 - header.nametable_vertical_bit) {}

    bool accepts_memory_layout(const RomHeader& header) const override {
        return !header.chr_rom_size && (header.prg_rom_size == 0x4000 || header.prg_rom_size == 0x8000);
    }

    MemoryMapping chr_mapping(std::uint16_t address, const CartridgeMemory&, MemoryOperation) const override {
        return ciram_mapping(address);
    }

    MemoryMapping nametable_mapping(std::uint16_t address, MemoryOperation) const override {
        return ciram_mapping(address);
    }

private:
    MemoryMapping ciram_mapping(std::uint16_t address) const {
        const auto page = (address >> ciram_line_) & 1u;
        return {MemoryRegion::Ciram, (page << 10) | (address & 0x3ff), MemoryAccess::ReadWrite};
    }

    const unsigned ciram_line_;
};

}

std::span<const MapperRegistration> magic_floor_registrations() {
    static constexpr MapperRegistration entries[]{{{218, 0}, "Magic Floor", make_mapper<MagicFloor>}};
    return entries;
}

}
