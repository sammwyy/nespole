#include "nes/cartridge.hpp"
#include "nes/fds_board.hpp"
#include "nes/board.hpp"
#include "nes/mapper_registry.hpp"

#include <algorithm>
#include <bit>
#include <utility>

namespace nespole::nes {
namespace {
constexpr std::array work_ram{MemoryRegion::PrgNvram, MemoryRegion::PrgRam, MemoryRegion::TrainerRam};
constexpr std::array pattern_ram{MemoryRegion::ChrRam, MemoryRegion::ChrNvram, MemoryRegion::ChrCompatRam};

inline std::size_t fast_mod(std::size_t offset, std::size_t size) {
    return std::has_single_bit(size) ? (offset & (size - 1)) : (offset % size);
}

template<std::size_t N>
MemoryMapping mirrored(const CartridgeMemory& memory, const std::array<MemoryRegion, N>& regions,
                       std::size_t offset, MemoryAccess access) {
    if constexpr (N == 1) {
        const auto size = memory.bytes(regions.front()).size();
        return size ? MemoryMapping{regions.front(), fast_mod(offset, size), access} : MemoryMapping{};
    } else {
        std::array<std::size_t, N> sizes{};
        std::size_t total{};
        for (std::size_t i = 0; i < N; ++i) total += sizes[i] = memory.bytes(regions[i]).size();
        if (!total) return {};
        offset = fast_mod(offset, total);
        for (std::size_t i = 0; i < N; ++i) {
            if (offset < sizes[i]) return {regions[i], offset, access};
            offset -= sizes[i];
        }
        return {};
    }
}

MemoryMapping mirrored_nametable(Mirror mirror, std::uint16_t a) {
    const auto index = nametable_index(mirror, a);
    return index < 2048 ? MemoryMapping{MemoryRegion::Ciram, index, MemoryAccess::ReadWrite} :
                         MemoryMapping{MemoryRegion::CartVram, index - 2048, MemoryAccess::ReadWrite};
}
}

Mapper::Mapper(const RomHeader& header)
    : submapper_(header.format == RomFormat::Nes2 ? header.submapper : 0),
      initial_mirror_(header_mirror(header.nametable_layout)),
      prg_size_(header.prg_rom_size), chr_ram_size_(chr_ram_size(header)) {}

MemoryMapping Mapper::cpu_mapping(std::uint16_t a, const CartridgeMemory& memory, MemoryOperation) const {
    if (a >= 0x8000) return mirrored(memory, std::array{MemoryRegion::PrgRom}, prg_index(a), MemoryAccess::Read);
    if (a < 0x6000 || !ram_enabled()) return {};
    return mirrored(memory, work_ram, a - 0x6000,
                    ram_write_protected() ? MemoryAccess::Read : MemoryAccess::ReadWrite);
}

MemoryMapping Mapper::chr_mapping(std::uint16_t a, const CartridgeMemory& memory, MemoryOperation) const {
    if (!memory.bytes(MemoryRegion::ChrRom).empty())
        return mirrored(memory, std::array{MemoryRegion::ChrRom}, chr_index(a), MemoryAccess::Read);
    return mirrored(memory, pattern_ram, chr_index(a), MemoryAccess::ReadWrite);
}

MemoryMapping Mapper::nametable_mapping(std::uint16_t a, MemoryOperation) const {
    return mirrored_nametable(mirror(), a);
}

std::size_t Mapper::legacy_work_ram_size(const RomHeader& header) const {
    return legacy_work_ram() || header.battery ?
        std::max<std::size_t>(8192, header.prg_ram_size + header.prg_nvram_size) : 0;
}

Cartridge::Cartridge(const Cartridge& other)
    : memory_(other.memory_), board_(other.board_ ? other.board_->clone() : nullptr), mapper_(other.mapper_) {}

Cartridge& Cartridge::operator=(const Cartridge& other) {
    if (this != &other) *this = Cartridge(other);
    return *this;
}

bool Cartridge::load(std::span<const std::uint8_t> image, std::string& error, std::span<const std::uint8_t> original) {
    const auto parsed = parse_rom_header(image);
    if (const auto* failure = std::get_if<RomHeaderError>(&parsed)) {
        error = (*failure == RomHeaderError::TruncatedHeader || *failure == RomHeaderError::BadMagic)
            ? "Expected an iNES or NES 2.0 cartridge image" : "Truncated or unsupported NES ROM layout";
        return false;
    }
    const auto& header = std::get<RomHeader>(parsed);
    auto board = create_mapper(header, error);
    if (!board) return false;
    if (!board->accepts_memory_layout(header)) {
        error = "Truncated or unsupported NES ROM layout";
        return false;
    }

    const auto start = header.prg_rom_offset();
    const auto prg = image.subspan(start, header.prg_rom_size);
    const auto chr = image.subspan(start + prg.size(), header.chr_rom_size);
    const auto payload = image.subspan(start, prg.size() + chr.size());
    if (const auto issue = board->rom_payload_error(payload); !issue.empty()) {
        error = issue;
        return false;
    }
    const auto misc = image.subspan(start + prg.size() + chr.size());
    if (const auto issue = board->misc_rom_layout_error(header.misc_rom_count, misc.size()); !issue.empty()) {
        error = issue;
        return false;
    }
    CartridgeMemory memory;
    const auto region = [&](MemoryRegion id) -> auto& { return memory.storage_[static_cast<std::size_t>(id)]; };
    region(MemoryRegion::PrgRom).assign(prg.begin(), prg.end());
    region(MemoryRegion::ChrRom).assign(chr.begin(), chr.end());
    std::size_t prg_ram_size{};
    if (board->uses_header_ram()) {
        const bool nes2 = header.format == RomFormat::Nes2;
        const auto fixed_ram = board->fixed_prg_ram_size();
        prg_ram_size = fixed_ram ? *fixed_ram :
                       nes2 ? header.prg_ram_size + header.prg_nvram_size : board->legacy_work_ram_size(header);
        const auto prg_nvram_size = fixed_ram ? (header.battery || header.prg_nvram_size ? prg_ram_size : 0) :
                                    nes2 ? header.prg_nvram_size : header.battery ? prg_ram_size : 0;
        region(MemoryRegion::PrgNvram).resize(prg_nvram_size);
        region(MemoryRegion::PrgRam).resize(prg_ram_size - prg_nvram_size);
        region(MemoryRegion::ChrRam).resize(chr.empty() && !header.chr_ram_size && !header.chr_nvram_size ?
                                           board->chr_ram_capacity() : header.chr_ram_size);
        region(MemoryRegion::ChrNvram).resize(header.chr_nvram_size);
        if (chr.empty()) {
            const auto declared_chr_ram = header.chr_ram_size + header.chr_nvram_size;
            const auto backed_chr_ram = board->chr_ram_capacity();
            if (declared_chr_ram && declared_chr_ram < backed_chr_ram)
                region(MemoryRegion::ChrCompatRam).resize(backed_chr_ram - declared_chr_ram);
        }
    }
    region(MemoryRegion::CartVram).resize(2048);
    if (header.trainer) {
        const auto trainer = image.subspan(RomHeader::header_size).first<RomHeader::trainer_size>();
        if (!board->load_trainer(trainer)) {
            if (prg_ram_size < 8192) region(MemoryRegion::TrainerRam).resize(8192 - prg_ram_size);
            for (std::size_t i = 0; i < trainer.size(); ++i)
                memory.write(mirrored(memory, work_ram, 0x1000 + i, MemoryAccess::Write), trainer[i]);
        }
    }
    board->identify_rom(header, payload);
    const auto original_header = parse_rom_header(original);
    const auto* base = std::get_if<RomHeader>(&original_header);
    if (base && base->mapper == header.mapper && base->submapper == header.submapper)
        board->identify_rom(*base, original.subspan(base->prg_rom_offset(), base->prg_rom_size + base->chr_rom_size));
    board->configure_memory(memory);
    if (header.misc_rom_count == 1) board->load_misc_rom(misc);
    memory_ = std::move(memory);
    board_ = std::move(board);
    mapper_ = header.mapper;
    power();
    error.clear();
    return true;
}

bool Cartridge::load_fds(FdsDisk disk, std::span<const std::uint8_t> bios, std::string& error) {
    if (!validate_fds_bios(bios, error)) return false;
    RomHeader header{};
    header.format = RomFormat::Nes2;
    header.mapper = 20;
    header.prg_rom_size = fds_bios_size;
    header.prg_ram_size = 32768;
    header.chr_ram_size = 8192;
    header.nametable_layout = NametableLayout::Vertical;

    CartridgeMemory memory;
    const auto region = [&](MemoryRegion id) -> auto& { return memory.storage_[static_cast<std::size_t>(id)]; };
    region(MemoryRegion::PrgRom).assign(bios.begin(), bios.end());
    region(MemoryRegion::PrgRam).resize(32768);
    region(MemoryRegion::ChrRam).resize(8192);
    region(MemoryRegion::CartVram).resize(2048);

    auto board = std::make_unique<FdsBoard>(header, std::move(disk));
    memory_ = std::move(memory);
    board_ = std::move(board);
    mapper_ = 20;
    power();
    error.clear();
    return true;
}

bool Cartridge::load_nsf(NsfHeader nsf, bool pal_mode, std::string& error) {
    RomHeader header{};
    header.format = RomFormat::Nes2;
    header.mapper = 31;
    header.prg_rom_size = nsf.rom_data.size();
    header.chr_ram_size = 8192;
    header.nametable_layout = NametableLayout::Horizontal;

    CartridgeMemory memory;
    const auto region = [&](MemoryRegion id) -> auto& { return memory.storage_[static_cast<std::size_t>(id)]; };
    region(MemoryRegion::ChrRam).resize(8192);
    region(MemoryRegion::CartVram).resize(2048);

    auto board = std::make_unique<NsfBoard>(header, std::move(nsf), pal_mode);
    memory_ = std::move(memory);
    board_ = std::move(board);
    mapper_ = 31;
    power();
    error.clear();
    return true;
}

void Cartridge::power() {
    if (!board_) return;
    board_->power(memory_);
    std::ranges::fill(memory_.writable_bytes(MemoryRegion::CartVram), 0);
    if (board_->fds_disk()) {
        std::ranges::fill(memory_.writable_bytes(MemoryRegion::PrgRam), 0);
        std::ranges::fill(memory_.writable_bytes(MemoryRegion::ChrRam), 0);
    }
}

void Cartridge::reset() {
    if (board_) board_->reset();
}

CpuBusValue Cartridge::mapped_cpu(std::uint16_t a) const {
    if (const auto value = memory_.read(board_->cpu_mapping(a, memory_, MemoryOperation::Read)))
        return {*value, 0xff};
    return {};
}

CpuBusValue Cartridge::read_cpu(std::uint16_t a, std::uint8_t open_bus) {
    if (!board_ || (a < 0x4020 && !overrides_cpu_ram(a) && !overrides_apu_test(a))) return {};
    board_->cpu_read_strobe(a);
    return board_->cpu_read_with_open_bus(a, mapped_cpu(a), open_bus);
}

CpuBusValue Cartridge::peek_cpu(std::uint16_t a) const {
    return board_ && (a >= 0x4020 || overrides_cpu_ram(a) || overrides_apu_test(a))
        ? board_->cpu_peek(a, mapped_cpu(a)) : CpuBusValue{};
}

bool Cartridge::write_ram(std::uint16_t a, std::uint8_t value) {
    return board_ && memory_.write(board_->cpu_mapping(a, memory_, MemoryOperation::Write), value);
}

void Cartridge::write_cpu(std::uint16_t a, std::uint8_t v, std::uint64_t cycle) {
    if (!board_) return;
    if (a >= 0x8000 && board_->bus_conflicts()) v &= mapped_cpu(a).resolve(0xff);
    if (board_->cpu_write(a, v, cycle) || (a < 0x4020 && !overrides_cpu_ram(a) && !overrides_apu_test(a))) return;
    write_ram(a, v);
    board_->write_memory_register(a, v, cycle, memory_);
}

void Cartridge::clock_m2(std::uint64_t cycle, std::uint16_t address) {
    if (board_) board_->clock_m2(cycle, memory_, address);
}

std::uint8_t Cartridge::peek_chr(std::uint16_t a, std::span<const std::uint8_t> ciram) const {
    if (!board_) return 0;
    const auto value = memory_.read(board_->chr_mapping(a, memory_, MemoryOperation::Read), ciram);
    return value ? board_->decode_pattern(*value) : 0;
}

std::uint8_t Cartridge::read_chr(std::uint16_t a, std::span<const std::uint8_t> ciram, std::uint8_t open_bus) {
    if (!board_) return 0;
    const auto mapping = board_->chr_mapping(a, memory_, MemoryOperation::Read);
    const auto value = memory_.read(mapping, ciram);
    board_->chr_read(a);
    return value ? board_->decode_pattern(*value) : mapping.access == MemoryAccess::None ? open_bus : 0;
}

void Cartridge::write_chr(std::uint16_t a, std::uint8_t v, std::span<std::uint8_t> ciram) {
    write_pattern(a, v, ciram);
}

bool Cartridge::write_pattern(std::uint16_t a, std::uint8_t v, std::span<std::uint8_t> ciram) {
    return board_ && memory_.write(board_->chr_mapping(a, memory_, MemoryOperation::Write), v, ciram);
}

unsigned Cartridge::nametable(std::uint16_t a) const {
    if (!board_) return nametable_index(Mirror::Horizontal, a);
    const auto mapping = board_->nametable_mapping(a, MemoryOperation::Read);
    return mapping.offset + (mapping.region == MemoryRegion::CartVram ? 0x800 : 0);
}

std::uint8_t Cartridge::read_nametable(std::uint16_t a, std::span<const std::uint8_t> ciram,
                                      std::uint8_t open_bus) const {
    const auto mapping = board_ ? board_->nametable_mapping(a, MemoryOperation::Read) :
                                  mirrored_nametable(Mirror::Horizontal, a);
    return memory_.read(mapping, open_bus, ciram);
}

bool Cartridge::write_nametable(std::uint16_t a, std::uint8_t value, std::span<std::uint8_t> ciram) {
    const auto mapping = board_ ? board_->nametable_mapping(a, MemoryOperation::Write) :
                                  mirrored_nametable(Mirror::Horizontal, a);
    return memory_.write(mapping, value, ciram);
}

void Cartridge::ppu_bus(const PpuBusEvent& event) {
    if (board_) board_->ppu_bus(event, memory_);
}

std::uint8_t Cartridge::read_ppu(const PpuBusEvent& event, std::span<const std::uint8_t> ciram,
                                std::uint8_t open_bus) {
    ppu_bus(event);
    if (board_)
        if (const auto mapping = board_->ppu_read_mapping(event, memory_))
            return memory_.read(*mapping, 0, ciram);
    return event.address < 0x2000 ? read_chr(event.address, ciram, open_bus) :
                                    read_nametable(event.address, ciram, open_bus);
}

}
