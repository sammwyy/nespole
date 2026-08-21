#include "nes/board.hpp"
#include "nes/mapper_registry.hpp"
#include "nes/state_archive.hpp"

namespace nespole::nes {
namespace {

class Sealie final : public CloneableMapper<Sealie> {
public:
    explicit Sealie(const RomHeader& header) : CloneableMapper(header) {
        if (!header.chr_rom_size) chr_ram_size_ = std::max<std::size_t>(chr_ram_size_, 0x8000);
    }

    void power() override { latch_ = 0; }
    bool accepts_memory_layout(const RomHeader& header) const override {
        return !header.chr_rom_size && prg_size_ >= 0x4000 && prg_size_ <= 0x20000 && prg_size_ % 0x4000 == 0;
    }
    bool legacy_work_ram() const override { return true; }
    Mirror mirror() const override { return Mirror::Vertical; }

    void configure_memory(CartridgeMemory& memory) const override {
        const auto backed = memory.bytes(MemoryRegion::PrgRam).size() + memory.bytes(MemoryRegion::PrgNvram).size() +
                            memory.bytes(MemoryRegion::TrainerRam).size();
        if (backed < 0x2000) memory.add_board_region(MemoryRegion::Board, 0x2000 - backed, false);
    }

    MemoryMapping cpu_mapping(std::uint16_t a, const CartridgeMemory& memory, MemoryOperation op) const override {
        if (a < 0x6000 || a >= 0x8000) return Mapper::cpu_mapping(a, memory, op);
        auto offset = std::size_t(a & 0x1fff);
        for (auto region : {MemoryRegion::PrgNvram, MemoryRegion::PrgRam, MemoryRegion::TrainerRam, MemoryRegion::Board}) {
            const auto size = memory.bytes(region).size();
            if (offset < size) return {region, offset, MemoryAccess::ReadWrite};
            offset -= size;
        }
        return {};
    }

    std::size_t prg_index(std::uint16_t a) const override {
        return bank_index(a < 0xc000 ? (latch_ >> 2) & 7 : prg_size_ / 0x4000 - 1, 0x4000, a);
    }
    std::size_t chr_index(std::uint16_t a) const override { return bank_index(latch_ & 3, 0x2000, a); }
    void write_prg(std::uint16_t, std::uint8_t value, std::uint64_t) override { latch_ = value; }

private:
    void sync_state(StateArchive& state) override { state.field(latch_); }
    std::uint8_t latch_{};
};

}

std::span<const MapperRegistration> sealie_registrations() {
    static constexpr MapperRegistration entries[]{{{29, 0}, "Sealie Computing RET-CUFROM", make_mapper<Sealie>}};
    return entries;
}

}
