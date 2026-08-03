#include "files/rom_registry.hpp"
#include "files/battery_file.hpp"

#include <nlohmann/json.hpp>

#include <chrono>
#include <fstream>

namespace nespole::desktop {
namespace {
using Json = nlohmann::json;

std::string path_to_utf8(const std::filesystem::path& p) {
    const auto u8 = p.u8string();
    return {u8.begin(), u8.end()};
}

std::filesystem::path utf8_to_path(std::string_view s) {
    return std::filesystem::path(std::u8string(s.begin(), s.end()));
}
}

RomRegistry::RomRegistry(std::filesystem::path config_root)
    : file_(std::move(config_root) / "rom_registry.json") {
    load();
}

void RomRegistry::load() {
    entries_.clear();
    std::ifstream in(file_, std::ios::binary);
    if (!in) return;
    const auto doc = Json::parse(in, nullptr, false);
    if (!doc.is_object()) return;
    const auto it = doc.find("roms");
    if (it == doc.end() || !it->is_object()) return;

    for (auto& [id, val] : it->items()) {
        if (!val.is_object()) continue;
        RomMetadataEntry e;
        e.rom_id = id;
        e.title = val.value("title", std::string{});
        e.last_path = utf8_to_path(val.value("last_path", std::string{}));
        e.favorite = val.value("favorite", false);
        e.play_seconds = val.value("play_seconds", std::uint64_t{0});
        e.play_count = val.value("play_count", std::uint64_t{0});
        e.last_played_epoch = val.value("last_played_epoch", std::uint64_t{0});
        e.notes = val.value("notes", std::string{});
        entries_[id] = std::move(e);
    }
}

bool RomRegistry::save() const {
    std::error_code ec;
    std::filesystem::create_directories(file_.parent_path(), ec);
    if (ec) return false;

    Json roms = Json::object();
    for (const auto& [id, e] : entries_) {
        roms[id] = {
            {"title", e.title},
            {"last_path", path_to_utf8(e.last_path)},
            {"favorite", e.favorite},
            {"play_seconds", e.play_seconds},
            {"play_count", e.play_count},
            {"last_played_epoch", e.last_played_epoch},
            {"notes", e.notes},
        };
    }
    Json doc{{"version", 1}, {"roms", std::move(roms)}};
    const auto dumped = doc.dump(2) + "\n";
    return write_battery_file(file_, {reinterpret_cast<const std::uint8_t*>(dumped.data()), dumped.size()});
}

const RomMetadataEntry* RomRegistry::find(std::string_view rom_id) const {
    const auto it = entries_.find(std::string(rom_id));
    return it == entries_.end() ? nullptr : &it->second;
}

RomMetadataEntry& RomRegistry::touch(std::string_view rom_id, std::string_view default_title,
                                     const std::filesystem::path& path) {
    auto& e = entries_[std::string(rom_id)];
    e.rom_id = std::string(rom_id);
    if (e.title.empty()) e.title = std::string(default_title);
    if (!path.empty()) e.last_path = path;
    const auto now = std::chrono::duration_cast<std::chrono::seconds>(
        std::chrono::system_clock::now().time_since_epoch()).count();
    e.last_played_epoch = static_cast<std::uint64_t>(std::max<long long>(0, now));
    ++e.play_count;
    return e;
}

void RomRegistry::record_play_session(std::string_view rom_id, std::uint64_t elapsed_seconds) {
    auto it = entries_.find(std::string(rom_id));
    if (it != entries_.end()) {
        it->second.play_seconds += elapsed_seconds;
    }
}

bool RomRegistry::toggle_favorite(std::string_view rom_id, std::string_view default_title,
                                  const std::filesystem::path& path) {
    auto& e = entries_[std::string(rom_id)];
    e.rom_id = std::string(rom_id);
    if (e.title.empty()) e.title = std::string(default_title);
    if (!path.empty() && e.last_path.empty()) e.last_path = path;
    e.favorite = !e.favorite;
    return e.favorite;
}

void RomRegistry::set_notes(std::string_view rom_id, std::string notes) {
    auto& e = entries_[std::string(rom_id)];
    e.rom_id = std::string(rom_id);
    e.notes = std::move(notes);
}

}
