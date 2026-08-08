#pragma once

#include <array>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace nespole::desktop {

enum class GalleryViewMode : int {
    GridCards = 0,
    ListView = 1,
};

struct DesktopSettings {
    std::vector<std::filesystem::path> folders;
    std::vector<std::filesystem::path> recent;
    std::filesystem::path fds_bios;

    bool aspect_ratio{true};
    int aspect_mode{0};
    bool integer_scale{true};
    bool smooth_filter{false};
    int window_scale{0};
    bool show_background{true};
    bool show_sprites{true};

    bool mute{false};
    double volume{0.65};
    std::uint8_t nes_channel_mute{0};

    int speed_percent{100};
    int turbo_percent{400};
    int state_slot{1};
    bool pause_on_focus_loss{false};
    bool enable_joystick{true};

    GalleryViewMode gallery_mode{GalleryViewMode::ListView};
    bool online_covers{true};
    bool check_updates{true};
    int card_zoom{1};
    bool remember_window_size{true};
    int window_width{1020};
    int window_height{680};

    std::array<std::array<int, 8>, 2> nes_keys{};

    static DesktopSettings defaults();
    void load(const std::filesystem::path& file);
    bool save(const std::filesystem::path& file) const;
};

struct DesktopLaunchRequest {
    std::filesystem::path rom;
    std::filesystem::path bios;
    std::vector<std::filesystem::path> patches;
    std::vector<std::filesystem::path> extra_library_folders;
    bool null_audio{};
    bool fullscreen{};
    bool start_paused{};
};

std::string key_code_label(int wx_key);

}
