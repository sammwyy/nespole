#include "patch.hpp"
#include "rom_size.hpp"

#include <algorithm>
#include <array>
#include <limits>
#include <string_view>

namespace nespole {
namespace {
using Bytes = std::span<const std::uint8_t>;
using Result = std::optional<std::vector<std::uint8_t>>;

Result fail(std::string& error, const char* message) {
    error = message;
    return std::nullopt;
}

bool starts(Bytes bytes, std::string_view magic) {
    return bytes.size() >= magic.size() && std::equal(magic.begin(), magic.end(), bytes.begin());
}

std::size_t big_endian(Bytes bytes) {
    std::size_t value = 0;
    for (auto byte : bytes) value = (value << 8) | byte;
    return value;
}

std::uint32_t little_crc(Bytes bytes) {
    std::uint32_t value = 0;
    for (unsigned i = 0; i < 4; ++i) value |= std::uint32_t(bytes[i]) << (8 * i);
    return value;
}

class Reader {
public:
    explicit Reader(Bytes bytes) : bytes_(bytes) {}
    Bytes remaining() const { return bytes_; }
    bool take(std::size_t count, Bytes& bytes) {
        if (count > bytes_.size()) return false;
        bytes = bytes_.first(count);
        bytes_ = bytes_.subspan(count);
        return true;
    }
    bool number(std::size_t& value) {
        constexpr auto max = std::numeric_limits<std::size_t>::max();
        value = 0;
        std::size_t scale = 1;
        while (!bytes_.empty()) {
            const auto byte = bytes_.front();
            bytes_ = bytes_.subspan(1);
            const auto digit = std::size_t(byte & 127);
            if (digit > (max - value) / scale) return false;
            value += digit * scale;
            if (byte & 128) return true;
            if (scale > max / 128) return false;
            scale *= 128;
            if (scale > max - value) return false;
            value += scale;
        }
        return false;
    }
private:
    Bytes bytes_;
};

Result ips(Bytes rom, Bytes patch, std::string& error) {
    Reader reader(patch.subspan(5));
    std::vector<std::uint8_t> out(rom.begin(), rom.end());
    Bytes field;
    while (reader.take(3, field)) {
        if (starts(field, "EOF")) {
            if (reader.remaining().empty()) return out;
            if (reader.remaining().size() != 3) return fail(error, "Invalid IPS footer");
            out.resize(big_endian(reader.remaining()));
            return out;
        }
        const auto offset = big_endian(field);
        if (!reader.take(2, field)) break;
        auto count = big_endian(field);
        const bool rle = count == 0;
        if (rle) {
            if (!reader.take(2, field)) break;
            count = big_endian(field);
            if (count == 0) return fail(error, "Empty IPS RLE record");
        }
        if (!reader.take(rle ? 1 : count, field)) break;
        if (offset + count > out.size()) out.resize(offset + count);
        if (rle) std::fill_n(out.begin() + offset, count, field.front());
        else std::copy(field.begin(), field.end(), out.begin() + offset);
    }
    return fail(error, "Truncated IPS patch (missing record data or EOF)");
}

bool move_offset(Reader& reader, std::size_t& offset, std::size_t limit) {
    std::size_t value;
    if (!reader.number(value) || offset > limit) return false;
    const auto distance = value >> 1;
    if (value & 1) {
        if (distance > offset) return false;
        offset -= distance;
    } else {
        if (distance > limit - offset) return false;
        offset += distance;
    }
    return true;
}

Result bps(Bytes rom, Reader reader, std::size_t size, std::string& error) {
    std::size_t metadata_size;
    Bytes bytes;
    if (!reader.number(metadata_size) || !reader.take(metadata_size, bytes))
        return fail(error, "Invalid BPS metadata");

    std::vector<std::uint8_t> out;
    std::size_t source_offset = 0, target_offset = 0;
    while (out.size() < size) {
        std::size_t action;
        if (!reader.number(action)) return fail(error, "Missing or invalid BPS action");
        const auto count = (action >> 2) + 1;
        if (count > size - out.size()) return fail(error, "BPS action exceeds target size");
        switch (action & 3) {
        case 0:
            if (out.size() > rom.size() || count > rom.size() - out.size())
                return fail(error, "BPS source read exceeds ROM size");
            bytes = rom.subspan(out.size(), count);
            out.insert(out.end(), bytes.begin(), bytes.end());
            break;
        case 1:
            if (!reader.take(count, bytes)) return fail(error, "Truncated BPS target read");
            out.insert(out.end(), bytes.begin(), bytes.end());
            break;
        case 2:
            if (!move_offset(reader, source_offset, rom.size()) || count > rom.size() - source_offset)
                return fail(error, "BPS source copy exceeds ROM size");
            bytes = rom.subspan(source_offset, count);
            out.insert(out.end(), bytes.begin(), bytes.end());
            source_offset += count;
            break;
        case 3:
            if (!move_offset(reader, target_offset, out.size()) || target_offset == out.size())
                return fail(error, "BPS target copy refers to unwritten data");
            for (std::size_t i = 0; i < count; ++i) {
                const auto byte = out[target_offset++];
                out.push_back(byte);
            }
            break;
        }
    }
    if (!reader.remaining().empty()) return fail(error, "Unexpected data after BPS actions");
    return out;
}

Result ups(Bytes rom, Reader reader, std::size_t size, std::string& error) {
    std::vector<std::uint8_t> out(std::max(rom.size(), size));
    std::copy(rom.begin(), rom.end(), out.begin());
    std::size_t offset = 0;
    while (!reader.remaining().empty()) {
        std::size_t skip;
        if (!reader.number(skip) || offset >= out.size() || skip >= out.size() - offset)
            return fail(error, "UPS offset exceeds ROM bounds");
        offset += skip;
        Bytes byte;
        for (;;) {
            if (!reader.take(1, byte)) return fail(error, "Unterminated UPS XOR record");
            if (!byte.front()) {
                ++offset;
                break;
            }
            if (offset >= out.size()) return fail(error, "UPS XOR record exceeds ROM bounds");
            out[offset++] ^= byte.front();
        }
    }
    out.resize(size);
    return out;
}
}

PatchFormat detect_patch(Bytes patch) {
    if (starts(patch, "PATCH")) return PatchFormat::IPS;
    if (starts(patch, "BPS1")) return PatchFormat::BPS;
    if (starts(patch, "UPS1")) return PatchFormat::UPS;
    return PatchFormat::Unknown;
}

std::uint32_t crc32(Bytes bytes) {
    static constexpr auto table = [] {
        std::array<std::uint32_t, 256> values{};
        for (std::uint32_t i = 0; i < values.size(); ++i) {
            auto value = i;
            for (int bit = 0; bit < 8; ++bit)
                value = (value >> 1) ^ ((value & 1) ? 0xedb88320u : 0u);
            values[i] = value;
        }
        return values;
    }();
    std::uint32_t value = 0xffffffffu;
    for (auto byte : bytes) value = (value >> 8) ^ table[(value ^ byte) & 255];
    return value ^ 0xffffffffu;
}

Result apply_patch(Bytes rom, Bytes patch, std::string& error) {
    error.clear();
    if (rom.size() > max_rom_file_size) return fail(error, "Source ROM exceeds file size limit");
    const auto format = detect_patch(patch);
    if (format == PatchFormat::IPS) return ips(rom, patch, error);
    if (format == PatchFormat::Unknown) return fail(error, "Unknown patch format (expected IPS, BPS or UPS)");
    if (patch.size() < 16) return fail(error, "Truncated patch checksum footer");

    const auto footer = patch.last(12);
    if (crc32(patch.first(patch.size() - 4)) != little_crc(footer.last(4)))
        return fail(error, "Patch CRC32 mismatch");
    if (crc32(rom) != little_crc(footer.first(4)))
        return fail(error, "Patch is for a different ROM (source CRC32 mismatch)");

    Reader reader(patch.subspan(4, patch.size() - 16));
    std::size_t source, target;
    if (!reader.number(source) || !reader.number(target))
        return fail(error, "Invalid patch source or target size");
    if (source != rom.size()) return fail(error, "Patch is for a different ROM (source size mismatch)");
    if (target > max_rom_file_size) return fail(error, "Target ROM exceeds file size limit");
    auto out = format == PatchFormat::BPS ? bps(rom, reader, target, error) : ups(rom, reader, target, error);
    if (out && crc32(*out) != little_crc(footer.subspan(4, 4)))
        return fail(error, "Patched ROM CRC32 mismatch");
    return out;
}

}
