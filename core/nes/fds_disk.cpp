#include "nes/fds_disk.hpp"
#include "nes/state_archive.hpp"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <cstring>

namespace nespole::nes {
namespace {
constexpr std::array<std::uint8_t, 4> fds_magic{'F', 'D', 'S', 0x1a};
constexpr std::array<std::uint8_t, 4> nes_magic{'N', 'E', 'S', 0x1a};
constexpr std::string_view nintendo_verification = "*NINTENDO-HVC*";
constexpr std::uint32_t delta_signature = 0x31534446; // FDS1
constexpr std::size_t delta_header_size = 20;
constexpr std::size_t delta_span_header_size = 10;
constexpr std::size_t delta_trailer_size = 8;

struct DeltaSpan {
    std::uint16_t side{};
    std::uint32_t offset{};
    std::uint32_t length{};
};

std::uint64_t fnv1a(std::span<const std::uint8_t> bytes, std::uint64_t hash = 14695981039346656037ull) {
    for (auto byte : bytes) hash = (hash ^ byte) * 1099511628211ull;
    return hash;
}

bool has_block1_signature(std::span<const std::uint8_t> side) {
    if (side.size() < 1 + nintendo_verification.size() || side[0] != 0x01) return false;
    return std::equal(nintendo_verification.begin(), nintendo_verification.end(),
                      reinterpret_cast<const char*>(side.data() + 1));
}

bool convert_qd_side(std::span<const std::uint8_t> qd, FdsDisk::Side& out, std::string& error) {
    out.fill(0);
    if (qd.size() != qd_side_size || !has_block1_signature(qd)) {
        error = "Invalid Quick Disk side header";
        return false;
    }
    constexpr std::size_t block1_size = 56;
    constexpr std::size_t crc_size = 2;
    std::size_t src = 0, dst = 0;
    if (src + block1_size + crc_size > qd.size()) {
        error = "Truncated Quick Disk info block";
        return false;
    }
    std::copy_n(qd.data() + src, block1_size, out.data() + dst);
    src += block1_size + crc_size;
    dst += block1_size;

    if (src < qd.size() && qd[src] == 0x02) {
        constexpr std::size_t block2_size = 2;
        if (src + block2_size + crc_size > qd.size() || dst + block2_size > out.size()) {
            error = "Truncated Quick Disk file count block";
            return false;
        }
        std::copy_n(qd.data() + src, block2_size, out.data() + dst);
        src += block2_size + crc_size;
        dst += block2_size;

        while (src < qd.size() && qd[src] == 0x03) {
            constexpr std::size_t block3_size = 16;
            if (src + block3_size + crc_size > qd.size() || dst + block3_size > out.size()) {
                error = "Truncated Quick Disk file header block";
                return false;
            }
            const std::size_t file_size = static_cast<std::size_t>(qd[src + 13]) |
                                          (static_cast<std::size_t>(qd[src + 14]) << 8);
            std::copy_n(qd.data() + src, block3_size, out.data() + dst);
            src += block3_size + crc_size;
            dst += block3_size;

            if (src >= qd.size() || qd[src] != 0x04) {
                error = "Missing Quick Disk file data block";
                return false;
            }
            const std::size_t block4_size = 1 + file_size;
            if (src + block4_size + crc_size > qd.size() || dst + block4_size > out.size()) {
                error = "Truncated Quick Disk file data block";
                return false;
            }
            std::copy_n(qd.data() + src, block4_size, out.data() + dst);
            src += block4_size + crc_size;
            dst += block4_size;
        }
    }
    return true;
}

std::vector<DeltaSpan> collect_deltas(const std::vector<FdsDisk::Side>& base,
                                      const std::vector<FdsDisk::Side>& current) {
    std::vector<DeltaSpan> spans;
    for (std::size_t s = 0; s < current.size(); ++s) {
        std::size_t i = 0;
        while (i < fds_side_size) {
            if (current[s][i] == base[s][i]) {
                ++i;
                continue;
            }
            const std::size_t start = i;
            std::size_t end = i + 1;
            ++i;
            while (i < fds_side_size) {
                if (current[s][i] != base[s][i]) {
                    end = i + 1;
                    ++i;
                } else if (i - end < delta_span_header_size) {
                    ++i;
                } else {
                    break;
                }
            }
            spans.push_back({static_cast<std::uint16_t>(s), static_cast<std::uint32_t>(start),
                             static_cast<std::uint32_t>(end - start)});
        }
    }
    return spans;
}
}

bool is_fds_image(std::span<const std::uint8_t> image) {
    if (image.size() >= fds_header_size &&
        std::equal(fds_magic.begin(), fds_magic.end(), image.begin())) {
        return true;
    }
    if (image.size() >= fds_side_size && image.size() % fds_side_size == 0 && has_block1_signature(image)) {
        return true;
    }
    if (image.size() >= qd_side_size && image.size() % qd_side_size == 0 && has_block1_signature(image)) {
        return true;
    }
    return false;
}

bool validate_fds_bios(std::span<const std::uint8_t> bios, std::string& error) {
    if (bios.size() != fds_bios_size) {
        error = "FDS BIOS must be exactly 8192 bytes (8 KiB)";
        return false;
    }
    if (std::equal(nes_magic.begin(), nes_magic.end(), bios.begin()) ||
        std::equal(fds_magic.begin(), fds_magic.end(), bios.begin())) {
        error = "Expected a raw 8 KiB FDS BIOS (disksys.rom), not an iNES or FDS disk image";
        return false;
    }
    const bool all_same = std::all_of(bios.begin(), bios.end(),
                                      [first = bios.front()](std::uint8_t b) { return b == first; });
    if (all_same) {
        error = "FDS BIOS image appears empty or uninitialized";
        return false;
    }
    const std::uint16_t reset_vector = static_cast<std::uint16_t>(bios[0x1ffc]) |
                                       (static_cast<std::uint16_t>(bios[0x1ffd]) << 8);
    if (reset_vector < 0xe000) {
        error = "FDS BIOS has an invalid reset vector outside $E000-$FFFF";
        return false;
    }
    error.clear();
    return true;
}

std::string fds_side_label(unsigned side) {
    return "Disk " + std::to_string(side / 2 + 1) + " Side " + (side % 2 ? "B" : "A");
}

std::optional<unsigned> parse_fds_side_label(std::string_view text) {
    if (text.empty()) return std::nullopt;
    std::string compact;
    compact.reserve(text.size());
    for (char ch : text) {
        if (!std::isspace(static_cast<unsigned char>(ch)))
            compact.push_back(static_cast<char>(std::toupper(static_cast<unsigned char>(ch))));
    }
    if (compact.empty()) return std::nullopt;
    std::string_view view = compact;
    if (view.starts_with("DISK")) view.remove_prefix(4);
    const char last = view.empty() ? '\0' : view.back();
    if (last == 'A' || last == 'B') {
        auto prefix = view.substr(0, view.size() - 1);
        if (prefix.ends_with("SIDE")) prefix.remove_suffix(4);
        unsigned disk = 0;
        const auto res = std::from_chars(prefix.data(), prefix.data() + prefix.size(), disk);
        if (res.ec != std::errc{} || res.ptr != prefix.data() + prefix.size() || disk == 0)
            return std::nullopt;
        const unsigned side = (disk - 1) * 2 + (last == 'B' ? 1u : 0u);
        return side < fds_max_sides ? std::optional<unsigned>(side) : std::nullopt;
    }
    unsigned index = 0;
    const auto res = std::from_chars(view.data(), view.data() + view.size(), index);
    if (res.ec != std::errc{} || res.ptr != view.data() + view.size() || index == 0 || index > fds_max_sides)
        return std::nullopt;
    return index - 1;
}

std::optional<FdsDisk> FdsDisk::load(std::span<const std::uint8_t> image, std::string& error) {
    FdsImageFormat format{};
    unsigned sides = 0;
    auto base = std::make_shared<std::vector<Side>>();

    if (image.size() >= fds_header_size && std::equal(fds_magic.begin(), fds_magic.end(), image.begin())) {
        format = FdsImageFormat::FdsHeadered;
        sides = image[4];
        if (sides == 0 || sides > fds_max_sides) {
            error = "Unsupported FDS disk side count";
            return std::nullopt;
        }
        const std::size_t expected = fds_header_size + static_cast<std::size_t>(sides) * fds_side_size;
        if (image.size() != expected) {
            error = "Truncated or malformed FDS disk image";
            return std::nullopt;
        }
        base->resize(sides);
        for (unsigned s = 0; s < sides; ++s) {
            const auto src = image.subspan(fds_header_size + static_cast<std::size_t>(s) * fds_side_size,
                                           fds_side_size);
            std::copy(src.begin(), src.end(), (*base)[s].begin());
        }
    } else if (image.size() >= fds_side_size && image.size() % fds_side_size == 0 && has_block1_signature(image)) {
        format = FdsImageFormat::FdsHeaderless;
        const std::size_t count = image.size() / fds_side_size;
        if (count == 0 || count > fds_max_sides) {
            error = "Unsupported FDS disk side count";
            return std::nullopt;
        }
        sides = static_cast<unsigned>(count);
        base->resize(sides);
        for (unsigned s = 0; s < sides; ++s) {
            const auto src = image.subspan(static_cast<std::size_t>(s) * fds_side_size, fds_side_size);
            std::copy(src.begin(), src.end(), (*base)[s].begin());
        }
    } else if (image.size() >= qd_side_size && image.size() % qd_side_size == 0 && has_block1_signature(image)) {
        format = FdsImageFormat::QuickDisk;
        const std::size_t count = image.size() / qd_side_size;
        if (count == 0 || count > fds_max_sides) {
            error = "Unsupported Quick Disk side count";
            return std::nullopt;
        }
        sides = static_cast<unsigned>(count);
        base->resize(sides);
        for (unsigned s = 0; s < sides; ++s) {
            const auto src = image.subspan(static_cast<std::size_t>(s) * qd_side_size, qd_side_size);
            if (!convert_qd_side(src, (*base)[s], error)) return std::nullopt;
        }
    } else {
        error = "Expected an FDS (.fds) or Quick Disk (.qd) image";
        return std::nullopt;
    }

    FdsDisk disk;
    disk.format_ = format;
    disk.base_sides_ = base;
    disk.current_sides_ = *base;
    std::uint64_t hash = 14695981039346656037ull;
    for (const auto& side : *base) hash = fnv1a(side, hash);
    disk.base_identity_ = hash;
    disk.inserted_side_ = 0;
    disk.last_side_ = 0;
    error.clear();
    return disk;
}

bool FdsDisk::insert_side(unsigned side) {
    if (side >= side_count()) return false;
    inserted_side_ = side;
    last_side_ = side;
    return true;
}

bool FdsDisk::eject() {
    if (current_sides_.empty()) return false;
    inserted_side_.reset();
    return true;
}

bool FdsDisk::insert() {
    return insert_side(last_side_);
}

bool FdsDisk::next_side() {
    if (current_sides_.empty()) return false;
    const unsigned target = inserted_side_ ? (*inserted_side_ + 1) % side_count() : last_side_;
    return insert_side(target);
}

std::span<const std::uint8_t> FdsDisk::side_data(unsigned side) const {
    if (side >= current_sides_.size()) return {};
    return current_sides_[side];
}

std::span<const std::uint8_t> FdsDisk::base_side_data(unsigned side) const {
    if (!base_sides_ || side >= base_sides_->size()) return {};
    return (*base_sides_)[side];
}

std::span<const std::uint8_t> FdsDisk::inserted_side_data() const {
    return inserted_side_ ? side_data(*inserted_side_) : std::span<const std::uint8_t>{};
}

bool FdsDisk::write_byte(unsigned side, std::size_t offset, std::uint8_t value) {
    if (side >= current_sides_.size() || offset >= fds_side_size) return false;
    current_sides_[side][offset] = value;
    return true;
}

bool FdsDisk::write_inserted(std::size_t offset, std::uint8_t value) {
    if (!inserted_side_) return false;
    return write_byte(*inserted_side_, offset, value);
}

bool FdsDisk::dirty() const {
    if (!base_sides_ || base_sides_->size() != current_sides_.size()) return false;
    for (std::size_t s = 0; s < current_sides_.size(); ++s) {
        if (current_sides_[s] != (*base_sides_)[s]) return true;
    }
    return false;
}

void FdsDisk::revert_to_base() {
    if (base_sides_) current_sides_ = *base_sides_;
}

std::size_t FdsDisk::max_delta_size() const {
    return delta_header_size + current_sides_.size() * (delta_span_header_size + fds_side_size) + delta_trailer_size;
}

std::vector<std::uint8_t> FdsDisk::save_delta() const {
    if (!base_sides_) return {};
    const auto spans = collect_deltas(*base_sides_, current_sides_);
    if (spans.empty() && !loaded_from_delta_) return {};

    std::vector<std::uint8_t> output;
    std::size_t total = delta_header_size + delta_trailer_size;
    for (const auto& span : spans) total += delta_span_header_size + span.length;
    output.reserve(total);

    StateArchive archive{&output};
    auto magic = delta_signature;
    auto identity = base_identity_;
    auto sides = static_cast<std::uint32_t>(current_sides_.size());
    auto count = static_cast<std::uint32_t>(spans.size());
    archive.fields(magic, identity, sides, count);
    for (auto span : spans) {
        archive.fields(span.side, span.offset, span.length);
        const auto& src = current_sides_[span.side];
        output.insert(output.end(), src.begin() + span.offset, src.begin() + span.offset + span.length);
    }
    auto hash = fnv1a(output);
    archive.field(hash);
    return output;
}

bool FdsDisk::load_delta(std::span<const std::uint8_t> input) {
    if (!base_sides_ || input.size() < delta_header_size + delta_trailer_size || input.size() > max_delta_size())
        return false;
    std::uint64_t expected_hash{};
    StateArchive trailer{nullptr, input.last(delta_trailer_size)};
    trailer.field(expected_hash);
    const auto body = input.first(input.size() - delta_trailer_size);
    if (!trailer.valid || fnv1a(body) != expected_hash) return false;

    StateArchive archive{nullptr, body};
    std::uint32_t magic{}, sides{}, count{};
    std::uint64_t identity{};
    archive.fields(magic, identity, sides, count);
    if (!archive.valid || magic != delta_signature || identity != base_identity_ ||
        sides != current_sides_.size() || count > archive.input.size() / delta_span_header_size) {
        return false;
    }

    auto next = *base_sides_;
    for (std::uint32_t i = 0; i < count; ++i) {
        DeltaSpan span{};
        archive.fields(span.side, span.offset, span.length);
        if (!archive.valid || span.side >= next.size() || !span.length ||
            span.offset > fds_side_size || span.length > fds_side_size - span.offset ||
            span.length > archive.input.size()) {
            return false;
        }
        std::copy_n(archive.input.data(), span.length, next[span.side].data() + span.offset);
        archive.input = archive.input.subspan(span.length);
    }
    if (!archive.input.empty()) return false;
    current_sides_ = std::move(next);
    loaded_from_delta_ = true;
    return true;
}

void FdsDisk::sync_state(StateArchive& archive) {
    if (!base_sides_) {
        archive.valid = false;
        return;
    }
    bool inserted = inserted_side_.has_value();
    std::uint32_t side = inserted_side_.value_or(0);
    std::uint32_t last = last_side_;
    archive.fields(inserted, side, last, loaded_from_delta_);
    if (!archive.output) {
        if (!archive.valid || last >= current_sides_.size() || (inserted && side >= current_sides_.size())) {
            archive.valid = false;
            return;
        }
        inserted_side_ = inserted ? std::optional<unsigned>(side) : std::nullopt;
        last_side_ = last;
    }

    if (archive.output) {
        const auto spans = collect_deltas(*base_sides_, current_sides_);
        auto count = static_cast<std::uint32_t>(spans.size());
        archive.field(count);
        for (auto span : spans) {
            archive.fields(span.side, span.offset, span.length);
            const auto& src = current_sides_[span.side];
            archive.output->insert(archive.output->end(),
                                   src.begin() + span.offset, src.begin() + span.offset + span.length);
        }
    } else {
        std::uint32_t count{};
        archive.field(count);
        if (!archive.valid || count > archive.input.size() / delta_span_header_size) {
            archive.valid = false;
            return;
        }
        auto next = *base_sides_;
        for (std::uint32_t i = 0; i < count; ++i) {
            DeltaSpan span{};
            archive.fields(span.side, span.offset, span.length);
            if (!archive.valid || span.side >= next.size() || !span.length ||
                span.offset > fds_side_size || span.length > fds_side_size - span.offset ||
                span.length > archive.input.size()) {
                archive.valid = false;
                return;
            }
            std::copy_n(archive.input.data(), span.length, next[span.side].data() + span.offset);
            archive.input = archive.input.subspan(span.length);
        }
        if (archive.valid) current_sides_ = std::move(next);
    }
}

}
