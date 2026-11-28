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
    int aspect_mode{0}; // 0 = 8:7 NTSC, 1 = 4:3 CRT, 2 = 1:1 Square, 3 = Stretch
    bool integer_scale{true};
    bool crop_overscan{false};
    int overscan_v{0}; // 0..16 top/bottom scanlines
    int overscan_h{0}; // 0..16 left/right columns
    bool smooth_filter{false};
    int window_scale{0}; // 0 = auto fit, 1..6 = fixed cap
    bool show_background{true};
    bool show_sprites{true};
    bool show_hud{false};
    int input_overlay_mode{0};   // 0 = Off, 1 = Port 1, 2 = Ports 1 & 2
    int input_overlay_corner{0}; // 0 = Bottom-Left, 1 = Bottom-Right, 2 = Top-Left, 3 = Top-Right
    bool show_statusbar{true};
    bool show_toolbar{true};
    bool hide_toolbar_in_game{false};
    int toolbar_style{0};        // 0 = Icons + Text, 1 = Icons Only, 2 = Text Only
    int theme_mode{0};           // 0 = System Default, 1 = Light, 2 = Dark, 3 = Custom GTK Theme
    std::string custom_gtk_theme;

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
    bool auto_resume_state{false};
    bool confirm_close_game{false};
    bool background_input{false};
    bool dmc_duplication{false};
    bool oam_decay{false};
    bool ppu_2000_glitch{false};
    int ram_init_pattern{0}; // 0=Zeros, 1=Ones, 2=Stripe

    // UI / Gallery
    GalleryViewMode gallery_mode{GalleryViewMode::ListView};
    bool show_rom_sidebar{true};
    bool grid_badge_console{true};
    bool grid_badge_region{true};
    bool grid_badge_mapper{false};
    bool online_covers{true};
    bool check_updates{true};
    int card_zoom{1}; // 0 = compact, 1 = standard, 2 = large
    bool remember_window_size{true};
    int window_width{1060};
    int window_height{700};

    // Input (wxKeyCode values; defaults initialized by make_default_settings())
    std::array<std::array<int, 8>, 2> nes_keys{};
    std::array<std::array<int, 2>, 2> nes_turbo_keys{};  // [port][0=Turbo A, 1=Turbo B]
    std::array<std::array<int, 12>, 2> snes_keys{};
    std::array<std::array<int, 4>, 2> snes_turbo_keys{}; // [port][0=Turbo B, 1=Turbo Y, 2=Turbo A, 3=Turbo X]
    int turbo_fire_frames{2};                            // half-period in frames: 1=30Hz, 2=15Hz, 3=10Hz, ...
    int hotkey_pause{};
    int hotkey_fast_forward{};
    int hotkey_save_state{};
    int hotkey_load_state{};
    int hotkey_reset{};
    int hotkey_power{};
    int hotkey_fullscreen{};
    int hotkey_screenshot{};
    int hotkey_mute{};
    int hotkey_disk_side{};
    int hotkey_debugger{};
    int hotkey_memory{};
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
