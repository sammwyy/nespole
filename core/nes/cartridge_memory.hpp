#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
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

    MemoryMapping map(std::size_t address) const;
};

class CartridgeMemory {
public:
    std::span<const std::uint8_t> bytes(MemoryRegion region) const;
    void set_chr_rom(std::vector<std::uint8_t> bytes);
    bool add_board_region(MemoryRegion id, std::size_t size, bool persistent);
    void set_raw_prg_extension(MemoryRegion region) { raw_prg_extension_ = region; }
    void set_padded_raw_prg_size(std::size_t size) { padded_raw_prg_size_ = size; }
    std::optional<std::uint8_t> read(MemoryMapping, std::span<const std::uint8_t> ciram = {}) const;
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
    std::uint64_t battery_checksum(std::span<const std::uint8_t>) const;
    std::span<std::uint8_t> writable_bytes(MemoryRegion region);
    std::array<std::vector<std::uint8_t>, static_cast<std::size_t>(MemoryRegion::Ciram)> storage_;
    std::map<MemoryRegion, BoardRegion> board_;
    MemoryRegion raw_prg_extension_{MemoryRegion::None};
    std::size_t padded_raw_prg_size_{};
};

}
