#include "mods.hpp"
#include "patch_file.hpp"

#include <algorithm>
#include <array>
#include <cstdlib>
#include <fstream>
#include <stdexcept>
#include <utility>

namespace nespole {
namespace {
namespace fs = std::filesystem;

fs::path env_path(const char* key) {
#ifdef _WIN32
    std::wstring wide;
    while (*key) wide.push_back(*key++);
    wchar_t* value{};
    std::size_t size{};
    _wdupenv_s(&value, &size, wide.c_str());
    const auto path = value ? fs::path(value) : fs::path{};
    std::free(value);
    return path;
#else
    if (const auto* value = std::getenv(key)) return value;
    return {};
#endif
}

bool valid_id(std::string_view id) {
    return id.size() == 16 && id.find_first_not_of("0123456789abcdef") == std::string_view::npos;
}

std::string utf8(const fs::path& path) {
    const auto value = path.u8string();
    return std::string(value.begin(), value.end());
}

PatchFormat extension_format(const fs::path& file) {
    auto ext = utf8(file.extension());
    for (auto& c : ext) if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
    if (ext == ".ips") return PatchFormat::IPS;
    if (ext == ".bps") return PatchFormat::BPS;
    if (ext == ".ups") return PatchFormat::UPS;
    return PatchFormat::Unknown;
}

bool fails(std::string& error, std::string message) {
    error = std::move(message);
    return false;
}

bool valid_name(std::string_view name) {
    return !name.empty() && name.find_first_of("\r\n") == std::string_view::npos;
}

auto find_mod(const std::vector<Mod>& mods, std::string_view name) {
    return std::find_if(mods.begin(), mods.end(), [&](const Mod& mod) { return mod.name == name; });
}
}

fs::path config_dir() {
#ifdef _WIN32
    if (auto base = env_path("APPDATA"); !base.empty()) return base / "Nespole";
    if (auto base = env_path("USERPROFILE"); !base.empty()) return base / "Nespole";
#else
    if (auto base = env_path("XDG_CONFIG_HOME"); !base.empty()) return base / "nespole";
    if (auto base = env_path("HOME"); !base.empty()) return base / ".config" / "nespole";
#endif
    return "nespole-config";
}

ModLibrary::ModLibrary(const fs::path& root, std::string_view id) {
    if (!valid_id(id)) throw std::invalid_argument("Expected a ROM ID from rom_id()");
    dir_ = root / "mods" / id;
}

fs::path ModLibrary::battery_path(std::string_view patched_id) const {
    if (!valid_id(patched_id)) throw std::invalid_argument("Expected a ROM ID from rom_id()");
    return dir_ / "saves" / (std::string(patched_id) + ".srm");
}

std::vector<std::string> ModLibrary::enabled_order() const {
    std::ifstream file(dir_ / "enabled.txt", std::ios::binary);
    std::vector<std::string> order;
    for (std::string name; std::getline(file, name);) {
        if (!name.empty() && name.back() == '\r') name.pop_back();
        if (valid_name(name) && std::find(order.begin(), order.end(), name) == order.end()) order.push_back(name);
    }
    return order;
}

std::vector<Mod> ModLibrary::list() const {
    const auto order = enabled_order();
    std::vector<Mod> mods;
    std::error_code ec;
    fs::directory_iterator it(dir_, ec), end;
    while (it != end && !ec) {
        const auto file = it->path();
        const auto format = extension_format(file);
        auto name = utf8(file.filename());
        std::error_code status;
        if (format != PatchFormat::Unknown && valid_name(name) && fs::is_regular_file(it->symlink_status(status))) {
            const bool enabled = std::find(order.begin(), order.end(), name) != order.end();
            mods.push_back({file, std::move(name), format, enabled});
        }
        it.increment(ec);
    }
    std::sort(mods.begin(), mods.end(), [](const Mod& a, const Mod& b) { return a.name < b.name; });
    return mods;
}

bool ModLibrary::add(const fs::path& source, std::string& error) const {
    error.clear();
    const auto filename = source.filename();
    const auto name = utf8(filename);
    if (!valid_name(name)) return fails(error, "Invalid patch filename");

    std::error_code ec;
    if (!fs::is_regular_file(source, ec)) return fails(error, "Could not open patch: " + name);
    std::ifstream file(source, std::ios::binary);
    std::array<std::uint8_t, 5> header{};
    if (!file) return fails(error, "Could not open patch: " + name);
    file.read(reinterpret_cast<char*>(header.data()), header.size());
    const auto format = detect_patch(std::span(header).first(static_cast<std::size_t>(file.gcount())));
    if (format == PatchFormat::Unknown) return fails(error, "Unknown patch format: " + name);
    if (extension_format(filename) != format) return fails(error, "Patch extension does not match its format: " + name);

    fs::create_directories(dir_, ec);
    if (ec) return fails(error, "Could not create mods folder: " + ec.message());
    if (!fs::copy_file(source, dir_ / filename, ec)) {
        if (ec == std::errc::file_exists) return fails(error, "A patch with that name already exists: " + name);
        return fails(error, "Could not copy patch: " + ec.message());
    }
    return true;
}

bool ModLibrary::remove(std::string_view name, std::string& error) const {
    error.clear();
    const auto mods = list();
    const auto mod = find_mod(mods, name);
    if (mod == mods.end()) return fails(error, "Patch not found: " + std::string(name));
    if (mod->enabled && !set_enabled(name, false, error)) return false;
    std::error_code ec;
    if (!fs::remove(mod->file, ec))
        return fails(error, "Could not remove patch: " + (ec ? ec.message() : std::string(name)));
    return true;
}

bool ModLibrary::set_enabled(std::string_view name, bool enabled, std::string& error) const {
    error.clear();
    const auto mods = list();
    const auto mod = find_mod(mods, name);
    if (mod == mods.end()) return fails(error, "Patch not found: " + std::string(name));
    if (mod->enabled == enabled) return true;

    auto order = enabled_order();
    std::erase_if(order, [&](const std::string& entry) { return find_mod(mods, entry) == mods.end(); });
    if (enabled) order.emplace_back(name);
    else std::erase(order, name);
    return set_order(order, error);
}

bool ModLibrary::set_order(const std::vector<std::string>& names, std::string& error) const {
    error.clear();
    const auto mods = list();
    for (auto it = names.begin(); it != names.end(); ++it) {
        if (find_mod(mods, *it) == mods.end()) return fails(error, "Patch not found: " + *it);
        if (std::find(names.begin(), it, *it) != it) return fails(error, "Duplicate patch in order: " + *it);
    }

    std::error_code ec;
    fs::create_directories(dir_, ec);
    if (ec) return fails(error, "Could not create mods folder: " + ec.message());
    const auto temp = dir_ / "enabled.txt.tmp";
    std::ofstream file(temp, std::ios::binary);
    for (const auto& name : names) file << name << '\n';
    file.close();
    if (file) fs::rename(temp, dir_ / "enabled.txt", ec);
    if (file && !ec) return true;
    fs::remove(temp, ec);
    return fails(error, "Could not save enabled patches");
}

std::optional<std::vector<std::uint8_t>> ModLibrary::apply(std::span<const std::uint8_t> rom,
    const std::vector<Mod>& mods, std::string& error) {
    error.clear();
    std::optional<std::vector<std::uint8_t>> result;
    for (const auto& mod : mods) {
        if (!mod.enabled) continue;
        auto next = apply_patch_file(result ? std::span<const std::uint8_t>(*result) : rom, mod.file, error);
        if (!next) {
            error = mod.name + ": " + error;
            return std::nullopt;
        }
        result = std::move(next);
    }
    if (!result) result.emplace(rom.begin(), rom.end());
    return result;
}

}
