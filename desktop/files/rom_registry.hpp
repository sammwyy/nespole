#pragma once

#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace nespole::desktop {

struct RomMetadataEntry {
    std::string rom_id;
    std::string title;
    std::filesystem::path last_path;
    bool favorite{};
    std::uint64_t play_seconds{};
    std::uint64_t play_count{};
    std::uint64_t last_played_epoch{};
    std::string notes;
};

class RomRegistry {
public:
    explicit RomRegistry(std::filesystem::path config_root);

    void load();
    bool save() const;

    const RomMetadataEntry* find(std::string_view rom_id) const;
    RomMetadataEntry& touch(std::string_view rom_id, std::string_view default_title,
                            const std::filesystem::path& path);
    void record_play_session(std::string_view rom_id, std::uint64_t elapsed_seconds);
    bool toggle_favorite(std::string_view rom_id, std::string_view default_title,
                         const std::filesystem::path& path);
    void set_notes(std::string_view rom_id, std::string notes);
    const std::unordered_map<std::string, RomMetadataEntry>& entries() const { return entries_; }

private:
    std::filesystem::path file_;
    std::unordered_map<std::string, RomMetadataEntry> entries_;
};

}
