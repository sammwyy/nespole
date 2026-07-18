#include "nes/vs_unisystem.hpp"
#include "nes/mapper_registry.hpp"
#include "nes/state_archive.hpp"

namespace nespole::nes {
namespace {
constexpr std::size_t bank_size = 0x2000;
constexpr std::size_t wram_size = 0x800;
}

std::span<const MapperRegistration> vs_unisystem_registrations() {
    static constexpr MapperRegistration entries[]{
        {{99, 0}, "VS Unisystem", make_mapper<VsUnisystem>},
    };
    return entries;
}

VsUnisystem::VsUnisystem(const RomHeader& header)
    : CloneableMapper(header), battery_(header.battery), trainer_(header.trainer) {}

bool VsUnisystem::accepts_memory_layout(const RomHeader& header) const {
    const auto prg = header.prg_rom_size;
    const auto chr = header.chr_rom_size;
    const bool legacy_padding = header.format != RomFormat::Nes2 && prg == 6 * bank_size;
    return Mapper::accepts_memory_layout(header) && (prg <= 5 * bank_size || legacy_padding) &&
           (chr == bank_size || chr == 2 * bank_size);
}

void VsUnisystem::configure_memory(CartridgeMemory& memory) const {
    const auto declared = memory.bytes(MemoryRegion::PrgNvram).size() + memory.bytes(MemoryRegion::PrgRam).size();
    if (declared < wram_size)
        memory.add_board_region(MemoryRegion::Board, wram_size - declared, battery_ && !declared);
    if (trainer_) {
        for (std::uint16_t a = 0x7000; a < 0x7000 + RomHeader::trainer_size; ++a) {
            const auto source = Mapper::cpu_mapping(a, memory, MemoryOperation::Read);
            memory.write(cpu_mapping(a, memory, MemoryOperation::Write), memory.read(source, 0));
        }
    }
}

MemoryMapping VsUnisystem::cpu_mapping(std::uint16_t a, const CartridgeMemory& memory, MemoryOperation) const {
    if (a >= 0x8000) {
        const auto offset = a < 0xa000 && bank_select_ && prg_size_ > 4 * bank_size
            ? 4 * bank_size + (a - 0x8000) : a - 0x8000;
        if (offset >= prg_size_) return {};
        return {MemoryRegion::PrgRom, offset};
    }
    if (a >= 0x6000) {
        std::size_t offset = a & (wram_size - 1);
        for (auto region : {MemoryRegion::PrgNvram, MemoryRegion::PrgRam, MemoryRegion::Board}) {
            const auto size = memory.bytes(region).size();
            if (offset < size) return {region, offset, MemoryAccess::ReadWrite};
            offset -= size;
        }
    }
    return {};
}

MemoryMapping VsUnisystem::chr_mapping(std::uint16_t a, const CartridgeMemory& memory, MemoryOperation) const {
    const auto offset = bank_select_ ? bank_size + a : a;
    if (offset >= memory.bytes(MemoryRegion::ChrRom).size()) return {};
    return {MemoryRegion::ChrRom, offset};
}

bool VsUnisystem::cpu_write(std::uint16_t a, std::uint8_t value, std::uint64_t) {
    if (a == 0x4016) bank_select_ = value & 4;
    return false;
}

void VsUnisystem::sync_state(StateArchive& state) { state.field(bank_select_); }

}
