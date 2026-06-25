#pragma once

#include "common/patch.hpp"

#include <filesystem>
#include <string_view>

namespace nespole {

std::filesystem::path config_dir();

struct Mod {
    std::filesystem::path file;
    std::string name;
    PatchFormat format;
    bool enabled;
};

class ModLibrary {
public:
    ModLibrary(const std::filesystem::path& root, std::string_view id);
    const std::filesystem::path& dir() const { return dir_; }
    std::filesystem::path battery_path(std::string_view patched_id) const;
    std::vector<Mod> list() const;
    std::vector<std::string> enabled_order() const;
    bool add(const std::filesystem::path& source, std::string& error) const;
    bool remove(std::string_view name, std::string& error) const;
    bool set_enabled(std::string_view name, bool enabled, std::string& error) const;
    // Replaces the enabled set and its application order.
    bool set_order(const std::vector<std::string>& names, std::string& error) const;
    // Applies only enabled entries, in the order supplied.
    static std::optional<std::vector<std::uint8_t>> apply(std::span<const std::uint8_t> rom,
        const std::vector<Mod>& mods, std::string& error);
private:
    std::filesystem::path dir_;
};

}
