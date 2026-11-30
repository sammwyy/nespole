#pragma once

#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <map>
#include <optional>
#include <span>
#include <vector>

namespace nespole::nes {

enum class MemoryRegion : std::uint32_t {
    None, PrgRom, PrgRam, PrgNvram, ChrRom, ChrRam, ChrNvram, TrainerRam, CartVram,
    ChrCompatRam, Ciram, Fill, Board = 0x100, PrgFlash = 0x200, PrgDram = 0x300
};
enum class MemoryAccess { None, Read, Write, ReadWrite };
enum class MemoryOperation { Read, Write };

struct MemoryMapping {
    MemoryRegion region{};
    std::size_t offset{};
    MemoryAccess access{MemoryAccess::Read};
};

struct BankWindow {
    MemoryRegion region{};
    std::size_t start{}, size{}, bank{}, bank_size{};
    MemoryAccess access{MemoryAccess::Read};

    MemoryMapping map(std::size_t address) const {
        if (address < start || address - start >= size || !bank_size) return {};
        if (std::has_single_bit(bank_size)) {
            const unsigned shift = std::countr_zero(bank_size);
            const auto offset = (address - start) & (bank_size - 1);
            if (bank > ((std::numeric_limits<std::size_t>::max() - offset) >> shift)) return {};
            return {region, (bank << shift) + offset, access};
        }
        const auto offset = (address - start) % bank_size;
        if (bank > (std::numeric_limits<std::size_t>::max() - offset) / bank_size) return {};
        return {region, bank * bank_size + offset, access};
    }
};

class CartridgeMemory {
public:
    std::span<const std::uint8_t> bytes(MemoryRegion region) const {
        const auto index = static_cast<std::size_t>(region);
        if (index < storage_.size()) return storage_[index];
        return board_bytes(region);
    }
    void set_chr_rom(std::vector<std::uint8_t> bytes);
    bool add_board_region(MemoryRegion id, std::size_t size, bool persistent);
    void set_raw_prg_extension(MemoryRegion region) { raw_prg_extension_ = region; }
    void set_padded_raw_prg_size(std::size_t size) { padded_raw_prg_size_ = size; }
    std::optional<std::uint8_t> read(MemoryMapping mapping, std::span<const std::uint8_t> ciram = {}) const {
        if (mapping.access != MemoryAccess::Read && mapping.access != MemoryAccess::ReadWrite) return std::nullopt;
        if (mapping.region == MemoryRegion::Fill) return static_cast<std::uint8_t>(mapping.offset);
        const auto source = mapping.region == MemoryRegion::Ciram ? ciram : bytes(mapping.region);
        if (mapping.offset < source.size()) return source[mapping.offset];
        return std::nullopt;
    }
    std::uint8_t read(MemoryMapping mapping, std::uint8_t fallback,
                      std::span<const std::uint8_t> ciram = {}) const {
        return read(mapping, ciram).value_or(fallback);
    }
    bool write(MemoryMapping, std::uint8_t, std::span<std::uint8_t> ciram = {});

    std::size_t battery_file_size() const;
    std::size_t battery_file_read_limit() const;
    bool is_legacy_raw_battery_file(std::span<const std::uint8_t>) const;
    std::vector<std::uint8_t> save_battery() const;
    bool load_battery(std::span<const std::uint8_t>);

private:
    friend class Cartridge;
    friend class Nes;
    friend struct StateArchive;

    struct BoardRegion {
        std::vector<std::uint8_t> bytes;
        bool persistent{};
    };
    std::span<const std::uint8_t> board_bytes(MemoryRegion region) const;
    std::uint64_t battery_checksum(std::span<const std::uint8_t>) const;
    std::span<std::uint8_t> writable_bytes(MemoryRegion region);
    std::array<std::vector<std::uint8_t>, static_cast<std::size_t>(MemoryRegion::Ciram)> storage_;
    std::map<MemoryRegion, BoardRegion> board_;
    MemoryRegion raw_prg_extension_{MemoryRegion::None};
    std::size_t padded_raw_prg_size_{};
};

}
