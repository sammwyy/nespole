#include "nes/cartridge_memory.hpp"
#include "nes/state_archive.hpp"

#include <algorithm>
#include <bit>
#include <limits>
#include <utility>

namespace nespole::nes {
namespace {
constexpr std::uint32_t battery_signature = 0x3156534e; // NSV1
constexpr std::size_t header_size = 8, record_size = 8, trailer_size = 8;
constexpr std::array nvram{MemoryRegion::PrgNvram, MemoryRegion::ChrNvram};

std::uint64_t checksum(std::span<const std::uint8_t> bytes, std::uint64_t hash = 14695981039346656037ull) {
    for (auto byte : bytes) hash = (hash ^ byte) * 1099511628211ull;
    return hash;
}
}

MemoryMapping BankWindow::map(std::size_t address) const {
    if (address < start || address - start >= size || !bank_size) return {};
    const auto offset = (address - start) % bank_size;
    if (bank > (std::numeric_limits<std::size_t>::max() - offset) / bank_size) return {};
    return {region, bank * bank_size + offset, access};
}

std::span<const std::uint8_t> CartridgeMemory::bytes(MemoryRegion region) const {
    const auto index = static_cast<std::size_t>(region);
    if (index < storage_.size()) return storage_[index];
    const auto it = board_.find(region);
    return it == board_.end() ? std::span<const std::uint8_t>{} : std::span<const std::uint8_t>(it->second.bytes);
}

void CartridgeMemory::set_chr_rom(std::vector<std::uint8_t> bytes) {
    storage_[static_cast<std::size_t>(MemoryRegion::ChrRom)] = std::move(bytes);
}

std::span<std::uint8_t> CartridgeMemory::writable_bytes(MemoryRegion region) {
    if (region == MemoryRegion::PrgRom || region == MemoryRegion::ChrRom) return {};
    const auto index = static_cast<std::size_t>(region);
    if (index < storage_.size()) return storage_[index];
    const auto it = board_.find(region);
    return it == board_.end() ? std::span<std::uint8_t>{} : std::span<std::uint8_t>(it->second.bytes);
}

bool CartridgeMemory::add_board_region(MemoryRegion id, std::size_t size, bool persistent) {
    if (id < MemoryRegion::Board || !size || size > std::numeric_limits<std::uint32_t>::max() ||
        board_.contains(id)) return false;
    board_.emplace(id, BoardRegion{std::vector<std::uint8_t>(size), persistent});
    return true;
}

std::optional<std::uint8_t> CartridgeMemory::read(MemoryMapping mapping, std::span<const std::uint8_t> ciram) const {
    if (mapping.access != MemoryAccess::Read && mapping.access != MemoryAccess::ReadWrite) return std::nullopt;
    if (mapping.region == MemoryRegion::Fill) return static_cast<std::uint8_t>(mapping.offset);
    const auto source = mapping.region == MemoryRegion::Ciram ? ciram : bytes(mapping.region);
    if (mapping.offset < source.size()) return source[mapping.offset];
    return std::nullopt;
}

bool CartridgeMemory::write(MemoryMapping mapping, std::uint8_t value, std::span<std::uint8_t> ciram) {
    if (mapping.access != MemoryAccess::Write && mapping.access != MemoryAccess::ReadWrite) return false;
    auto target = mapping.region == MemoryRegion::Ciram ? ciram : writable_bytes(mapping.region);
    if (mapping.offset >= target.size()) return false;
    target[mapping.offset] = value;
    return true;
}

std::size_t CartridgeMemory::battery_file_size() const {
    std::size_t payload{};
    for (auto region : nvram)
        if (const auto size = bytes(region).size()) payload += record_size + size;
    for (const auto& [id, region] : board_)
        if (region.persistent) payload += record_size + region.bytes.size();
    return payload ? header_size + payload + trailer_size : 0;
}

std::size_t CartridgeMemory::battery_file_read_limit() const {
    return bytes(MemoryRegion::PrgNvram).empty() ? battery_file_size() :
           std::max(battery_file_size(), padded_raw_prg_size_);
}

std::uint64_t CartridgeMemory::battery_checksum(std::span<const std::uint8_t> data) const {
    if (!board_.contains(MemoryRegion::PrgFlash)) return checksum(data);
    return checksum(data, checksum(bytes(MemoryRegion::PrgRom)));
}

std::vector<std::uint8_t> CartridgeMemory::save_battery() const {
    const auto size = battery_file_size();
    if (!size) return {};
    std::vector<std::uint8_t> output;
    output.reserve(size);
    StateArchive archive{&output};
    auto magic = battery_signature;
    std::uint32_t count{};
    for (auto region : nvram) count += !bytes(region).empty();
    for (const auto& [id, region] : board_) count += region.persistent;
    archive.fields(magic, count);
    const auto append = [&](MemoryRegion id, std::span<const std::uint8_t> data) {
        auto length = static_cast<std::uint32_t>(data.size());
        archive.fields(id, length);
        output.insert(output.end(), data.begin(), data.end());
    };
    for (auto region : nvram)
        if (const auto data = bytes(region); !data.empty()) append(region, data);
    for (const auto& [id, region] : board_)
        if (region.persistent) append(id, region.bytes);
    auto hash = battery_checksum(output);
    archive.field(hash);
    return output;
}

bool CartridgeMemory::is_legacy_raw_battery_file(std::span<const std::uint8_t> input) const {
    const auto prg_size = bytes(MemoryRegion::PrgNvram).size();
    if (!prg_size) return false;
    const auto extension = board_.find(raw_prg_extension_);
    if (extension == board_.end() || !extension->second.persistent)
        return input.size() == prg_size || (padded_raw_prg_size_ > prg_size && input.size() == padded_raw_prg_size_);
    if (!std::has_single_bit(input.size()) || input.size() < prg_size ||
        input.size() - prg_size > extension->second.bytes.size()) return false;
    std::uint32_t magic{};
    StateArchive header{nullptr, input};
    header.field(magic);
    return magic != battery_signature;
}

bool CartridgeMemory::load_battery(std::span<const std::uint8_t> input) {
    if (is_legacy_raw_battery_file(input)) {
        auto prg_nvram = writable_bytes(MemoryRegion::PrgNvram);
        auto extension = writable_bytes(raw_prg_extension_);
        std::ranges::copy(input.first(prg_nvram.size()), prg_nvram.begin());
        if (!extension.empty()) {
            const auto end = std::ranges::copy(input.subspan(prg_nvram.size()), extension.begin()).out;
            std::fill(end, extension.end(), 0);
        }
        return true;
    }
    if (input.empty() || input.size() != battery_file_size()) return false;
    std::uint64_t hash{};
    StateArchive trailer{nullptr, input.last(trailer_size)};
    trailer.field(hash);
    input = input.first(input.size() - trailer_size);
    if (battery_checksum(input) != hash) return false;
    StateArchive archive{nullptr, input};
    std::uint32_t magic{}, count{};
    archive.fields(magic, count);
    if (magic != battery_signature || count > archive.input.size() / record_size) return false;
    using RegionCopy = std::pair<std::span<std::uint8_t>, std::span<const std::uint8_t>>;
    std::map<MemoryRegion, RegionCopy> copies;
    for (std::uint32_t i = 0; i < count; ++i) {
        MemoryRegion id{};
        std::uint32_t length{};
        archive.fields(id, length);
        const auto entry = board_.find(id);
        if (id != MemoryRegion::PrgNvram && id != MemoryRegion::ChrNvram &&
            (entry == board_.end() || !entry->second.persistent)) return false;
        const auto target = writable_bytes(id);
        if (!archive.valid || !length || length != target.size() || length > archive.input.size() ||
            !copies.emplace(id, RegionCopy{target, archive.input.first(length)}).second) return false;
        archive.input = archive.input.subspan(length);
    }
    if (!archive.input.empty()) return false;
    for (const auto& [id, copy] : copies)
        std::copy(copy.second.begin(), copy.second.end(), copy.first.begin());
    return true;
}

}
