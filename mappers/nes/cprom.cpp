#include "nes/board.hpp"
#include "nes/mapper_registry.hpp"
#include "nes/state_archive.hpp"

namespace nespole::nes {
namespace {

class Cprom final : public CloneableMapper<Cprom> {
public:
    using CloneableMapper::CloneableMapper;

    void power() override { bank_ = 0; }
    Mirror mirror() const override { return Mirror::Vertical; }
    bool bus_conflicts() const override { return true; }
    bool accepts_memory_layout(const RomHeader& header) const override {
        return header.prg_rom_size == 0x8000 && !header.chr_rom_size;
    }

    void configure_memory(CartridgeMemory& memory) const override {
        if (chr_ram_size_ < 0x4000) memory.add_board_region(extra_chr_ram, 0x4000 - chr_ram_size_, false);
    }

    std::size_t chr_index(std::uint16_t address) const override {
        return address < 0x1000 ? address : bank_index(bank_, 0x1000, address);
    }

    MemoryMapping chr_mapping(std::uint16_t address, const CartridgeMemory& memory,
                              MemoryOperation operation) const override {
        const auto index = chr_index(address);
        if (index >= chr_ram_size_) return {extra_chr_ram, index - chr_ram_size_, MemoryAccess::ReadWrite};
        return Mapper::chr_mapping(address, memory, operation);
    }

    void write_prg(std::uint16_t, std::uint8_t value, std::uint64_t) override { bank_ = value & 3; }

private:
    static constexpr auto extra_chr_ram = MemoryRegion::Board;

    void sync_state(StateArchive& state) override {
        state.field(bank_);
        state.valid &= bank_ < 4;
    }

    std::uint8_t bank_{};
};

}

std::span<const MapperRegistration> cprom_registrations() {
    static constexpr MapperRegistration entries[]{
        {{13, 0}, "CPROM", make_mapper<Cprom>},
    };
    return entries;
}

}
