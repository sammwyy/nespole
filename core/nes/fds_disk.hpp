#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace nespole::nes {

struct StateArchive;

inline constexpr std::size_t fds_bios_size = 8192;
inline constexpr std::size_t fds_header_size = 16;
inline constexpr std::size_t fds_side_size = 65500;
inline constexpr std::size_t qd_side_size = 65536;
inline constexpr unsigned fds_max_sides = 16;

enum class FdsImageFormat : std::uint8_t { FdsHeadered, FdsHeaderless, QuickDisk };

bool is_fds_image(std::span<const std::uint8_t> image);
bool validate_fds_bios(std::span<const std::uint8_t> bios, std::string& error);
std::string fds_side_label(unsigned side);
std::optional<unsigned> parse_fds_side_label(std::string_view text);

class FdsDisk {
public:
    using Side = std::array<std::uint8_t, fds_side_size>;

    static std::optional<FdsDisk> load(std::span<const std::uint8_t> image, std::string& error);

    FdsImageFormat format() const { return format_; }
    unsigned side_count() const { return static_cast<unsigned>(current_sides_.size()); }
    std::optional<unsigned> inserted_side() const { return inserted_side_; }
    unsigned last_side() const { return last_side_; }
    bool is_inserted() const { return inserted_side_.has_value(); }

    bool insert_side(unsigned side);
    bool eject();
    bool insert();
    bool next_side();

    std::span<const std::uint8_t> side_data(unsigned side) const;
    std::span<const std::uint8_t> base_side_data(unsigned side) const;
    std::span<const std::uint8_t> inserted_side_data() const;

    bool write_byte(unsigned side, std::size_t offset, std::uint8_t value);
    bool write_inserted(std::size_t offset, std::uint8_t value);
    bool dirty() const;
    void revert_to_base();

    std::uint64_t base_identity() const { return base_identity_; }
    std::size_t max_delta_size() const;
    std::vector<std::uint8_t> save_delta() const;
    bool load_delta(std::span<const std::uint8_t> input);

    void sync_state(StateArchive& archive);

private:
    FdsImageFormat format_{FdsImageFormat::FdsHeadered};
    std::shared_ptr<const std::vector<Side>> base_sides_;
    std::vector<Side> current_sides_;
    std::uint64_t base_identity_{};
    std::optional<unsigned> inserted_side_;
    unsigned last_side_{};
    bool loaded_from_delta_{};
};

}
