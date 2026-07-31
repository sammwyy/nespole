#pragma once

#include "common/system.hpp"
#include "nes/nes.hpp"

#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <span>
#include <system_error>
#include <utility>

namespace nespole {

inline bool write_battery_file(const std::filesystem::path& path, std::span<const std::uint8_t> bytes) {
    auto temp = path;
    temp += ".tmp";
    std::error_code ec;
    const auto status = std::filesystem::symlink_status(temp, ec);
    if (ec && ec != std::errc::no_such_file_or_directory) return false;
    if (std::filesystem::exists(status) &&
        (std::filesystem::is_directory(status) || !std::filesystem::remove(temp, ec))) return false;

    std::ofstream out(temp, std::ios::binary);
    if (!out) return false;
    out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    out.close();
    if (out) {
        std::filesystem::rename(temp, path, ec);
        if (!ec) return true;
    }
    std::filesystem::remove(temp, ec);
    return false;
}

class BatteryFile {
public:
    BatteryFile() = default;
    explicit BatteryFile(std::filesystem::path path, std::filesystem::path datach_path = {})
        : path_(std::move(path)), datach_path_(std::move(datach_path)) {}
    BatteryFile(std::filesystem::path path, const System& system, std::filesystem::path datach_path = {})
        : BatteryFile(std::move(path), std::move(datach_path)) {
        if (const auto key = system.battery_file_rom_key())
            path_.replace_extension(".flash-" + std::to_string(*key) + path_.extension().string());
    }
    const std::filesystem::path& path() const { return datach_error_ ? datach_path_ : path_; }

    bool load(System& system) {
        datach_error_ = false;
        datach_saved_.clear();
        if (!datach_path_.empty()) {
            if (auto* nes = dynamic_cast<nes::Nes*>(&system); nes && !nes->datach_base_eeprom().empty()) {
                std::error_code ec;
                if (std::filesystem::exists(datach_path_, ec)) {
                    const auto bytes = read(datach_path_, nes->datach_base_eeprom().size());
                    datach_error_ = !nes->load_datach_base_eeprom(bytes);
                } else datach_error_ = bool(ec);
                if (datach_error_) return false;
                const auto datach = nes->datach_base_eeprom();
                datach_saved_.assign(datach.begin(), datach.end());
            }
        }
        const auto limit = system.battery_file_read_limit();
        if (!limit) return true;
        std::error_code ec;
        if (!std::filesystem::exists(path_, ec)) return !ec;
        auto bytes = read(path_, limit);
        if (!system.load_battery_file(bytes)) return false;
        if (system.is_legacy_raw_battery_file(bytes)) raw_ = std::move(bytes);
        else raw_.clear();
        return true;
    }

    bool save(const System& system) {
        datach_error_ = false;
        if (!datach_path_.empty()) {
            if (const auto* nes = dynamic_cast<const nes::Nes*>(&system)) {
                const auto datach = nes->datach_base_eeprom();
                if (!datach.empty() && !std::ranges::equal(datach, datach_saved_)) {
                    datach_error_ = !save_bytes(datach_path_, datach);
                    if (!datach_error_) datach_saved_.assign(datach.begin(), datach.end());
                }
            }
        }
        const auto bytes = system.save_battery_file();
        if (bytes.empty()) return !datach_error_;
        if (!raw_.empty() && !preserve_raw()) {
            const auto name = path_.u8string();
            std::cerr << "Warning: could not back up raw SRAM: "
                      << reinterpret_cast<const char*>(name.c_str()) << '\n';
        }
        if (!save_bytes(path_, bytes)) return false;
        raw_.clear();
        return !datach_error_;
    }

private:
    static bool save_bytes(const std::filesystem::path& path, std::span<const std::uint8_t> bytes) {
        std::error_code ec;
        if (const auto parent = path.parent_path(); !parent.empty()) std::filesystem::create_directories(parent, ec);
        return !ec && write_battery_file(path, bytes);
    }

    static std::vector<std::uint8_t> read(const std::filesystem::path& path, std::size_t limit) {
        std::error_code ec;
        const auto size = std::filesystem::file_size(path, ec);
        if (ec || !size || size > limit) return {};
        std::ifstream in(path, std::ios::binary);
        std::vector<std::uint8_t> bytes(static_cast<std::size_t>(size));
        if (!in.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(size)) ||
            in.peek() != std::char_traits<char>::eof()) return {};
        return bytes;
    }

    bool preserve_raw() const {
        auto backup = path_;
        backup += ".raw.bak";
        std::error_code ec;
        const auto status = std::filesystem::symlink_status(backup, ec);
        if (ec && ec != std::errc::no_such_file_or_directory) return false;
        if (std::filesystem::exists(status)) return true;
        return write_battery_file(backup, raw_);
    }

    std::filesystem::path path_, datach_path_;
    std::vector<std::uint8_t> raw_, datach_saved_;
    bool datach_error_{};
};

}
