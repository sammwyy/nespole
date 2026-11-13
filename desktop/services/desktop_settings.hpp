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
    // Directories & Library
    std::vector<std::filesystem::path> folders;
    std::vector<std::filesystem::path> recent;
    std::filesystem::path fds_bios;

    // Render / Video
    bool aspect_ratio{true};
    bool integer_scale{true};
    bool crop_overscan{false};
    bool smooth_filter{false};
    int window_scale{0}; // 0 = auto fit, 1..6 = fixed cap
    bool show_background{true};
    bool show_sprites{true};
    bool show_hud{false};
    bool show_statusbar{true};

    // Audio
    bool mute{false};
    double volume{0.65};
    std::uint8_t nes_channel_mute{0};
    std::uint8_t snes_channel_mute{0};

    // Emulation
    bool famicom_mode{false};
    int nes_console_model{0}; // 0=Auto, 1=NES NTSC, 2=Famicom, 3=NES PAL, 4=Dendy
    int speed_percent{100};
    int turbo_percent{400};
    int state_slot{1};
    bool pause_on_focus_loss{false};
    bool dmc_duplication{false};
    bool oam_decay{false};
    bool ppu_2000_glitch{false};
    int ram_init_pattern{0}; // 0=Zeros, 1=Ones, 2=Stripe

    // UI / Gallery
    GalleryViewMode gallery_mode{GalleryViewMode::GridCards};
    bool online_covers{true};
    bool check_updates{true};
    int card_zoom{1}; // 0 = compact, 1 = standard, 2 = large

    // Input (wxKeyCode values; defaults initialized by make_default_settings())
    std::array<std::array<int, 8>, 2> nes_keys{};
    std::array<std::array<int, 12>, 2> snes_keys{};
    int hotkey_pause{};
    int hotkey_fast_forward{};
    int hotkey_save_state{};
    int hotkey_load_state{};
    int hotkey_reset{};
    bool enable_joystick{true};

    static DesktopSettings defaults();
    void load(const std::filesystem::path& file);
    bool save(const std::filesystem::path& file) const;
};

struct DesktopLaunchRequest {
    std::filesystem::path rom;
    std::filesystem::path movie;
    std::filesystem::path state_file;
    std::filesystem::path bios;
    std::vector<std::filesystem::path> patches;
    std::vector<std::filesystem::path> extra_library_folders;
    std::vector<std::string> cheats;

    bool null_audio{};
    bool fullscreen{};
    bool start_paused{};
    std::optional<bool> mute;
    std::optional<double> volume;
    std::optional<int> speed;
    std::optional<int> scale;
    std::optional<bool> famicom;
    std::optional<int> nes_model;
    std::optional<bool> smooth_filter;
    std::optional<bool> integer_scale;
    std::optional<bool> crop_overscan;
    std::optional<bool> aspect_ratio;
    std::optional<GalleryViewMode> gallery_mode;
    std::optional<unsigned> dip;
    std::optional<std::optional<unsigned>> disk_side;

    bool open_debugger{};
    bool open_ppu_viewer{};
    bool open_memory_viewer{};
    bool open_cheats{};
    bool open_extractor{};
    std::optional<std::string> open_settings_category;
};

std::string key_code_label(int wx_key);

}
