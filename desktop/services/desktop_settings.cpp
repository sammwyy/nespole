#include "services/desktop_settings.hpp"
#include "files/battery_file.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cstdio>
#include <fstream>

namespace nespole::desktop {
namespace {
using Json = nlohmann::json;

// Matches wx/defs.h keycodes so CLI tests do not pull in wx headers.
constexpr int KeyTab = 9;
constexpr int KeyReturn = 13;
constexpr int KeyEscape = 27;
constexpr int KeyShift = 306;
constexpr int KeyScroll = 307;
constexpr int KeyLeft = 314;
constexpr int KeyUp = 315;
constexpr int KeyRight = 316;
constexpr int KeyDown = 317;
constexpr int KeyF5 = 344;
constexpr int KeyF6 = 345;
constexpr int KeyF7 = 346;
constexpr int KeyF8 = 347;
constexpr int KeyF9 = 348;
constexpr int KeyF10 = 349;
constexpr int KeyF11 = 350;
constexpr int KeyF12 = 351;

std::string to_u8(const std::filesystem::path& p) {
    const auto s = p.u8string();
    return {s.begin(), s.end()};
}

std::filesystem::path from_u8(std::string_view s) {
    return std::filesystem::path(std::u8string(s.begin(), s.end()));
}
}

DesktopSettings DesktopSettings::defaults() {
    DesktopSettings s;
    s.nes_keys[0] = {'X', 'Z', KeyShift, KeyReturn, KeyUp, KeyDown, KeyLeft, KeyRight};
    s.nes_keys[1] = {'K', 'J', 'U', 'I', 'W', 'S', 'A', 'D'};
    s.nes_keys[2] = {0, 0, 0, 0, 0, 0, 0, 0};
    s.nes_keys[3] = {0, 0, 0, 0, 0, 0, 0, 0};
    s.nes_turbo_keys[0] = {'S', 'A'};
    s.nes_turbo_keys[1] = {'O', 'L'};
    s.nes_turbo_keys[2] = {0, 0};
    s.nes_turbo_keys[3] = {0, 0};
    s.snes_keys[0] = {'Z', 'A', KeyShift, KeyReturn, KeyUp, KeyDown, KeyLeft, KeyRight, 'X', 'S', 'Q', 'W'};
    s.snes_keys[1] = {'J', 'H', 'U', 'I', 'W', 'S', 'A', 'D', 'K', 'L', 'Y', 'O'};
    s.snes_turbo_keys[0] = {'C', 'D', 'V', 'F'};
    s.snes_turbo_keys[1] = {0, 0, 0, 0};
    s.powerpad_keys = {'1', '2', '3', '4', 'Q', 'W', 'E', 'R', 'A', 'S', 'D', 'F'};
    s.pointer_keys = {' ', 'C', 'T', 'P', KeyScroll};
    s.famicom_mic_key = 'M';
    s.turbo_fire_frames = 2;
    s.hotkey_pause = KeyEscape;
    s.hotkey_fast_forward = KeyTab;
    s.hotkey_save_state = KeyF5;
    s.hotkey_load_state = KeyF7;
    s.hotkey_reset = KeyF8;
    s.hotkey_power = 0;
    s.hotkey_fullscreen = KeyF11;
    s.hotkey_screenshot = KeyF12;
    s.hotkey_mute = 0;
    s.hotkey_disk_side = KeyF6;
    s.hotkey_debugger = KeyF9;
    s.hotkey_memory = KeyF10;
    return s;
}

void DesktopSettings::load(const std::filesystem::path& file) {
    *this = defaults();
    std::ifstream in(file, std::ios::binary);
    if (!in) return;
    const auto doc = Json::parse(in, nullptr, false);
    if (!doc.is_object()) return;

    const auto read_paths = [&](const char* key, std::vector<std::filesystem::path>& out) {
        if (const auto it = doc.find(key); it != doc.end() && it->is_array()) {
            out.clear();
            for (const auto& item : *it) {
                if (item.is_string()) {
                    const auto str = item.get<std::string>();
                    if (!str.empty()) out.push_back(from_u8(str));
                }
            }
        }
    };

    read_paths("folders", folders);
    read_paths("recent", recent);
    if (doc.contains("fds_bios") && doc["fds_bios"].is_string()) {
        const auto b = doc["fds_bios"].get<std::string>();
        if (!b.empty()) fds_bios = from_u8(b);
    }

    aspect_ratio = doc.value("aspect_ratio", aspect_ratio);
    aspect_mode = std::clamp(doc.value("aspect_mode", aspect_ratio ? 0 : 2), 0, 3);
    integer_scale = doc.value("integer_scale", integer_scale);
    crop_overscan = doc.value("crop_overscan", crop_overscan);
    overscan_v = std::clamp(doc.value("overscan_v", crop_overscan ? 8 : 0), 0, 16);
    overscan_h = std::clamp(doc.value("overscan_h", 0), 0, 16);
    crop_overscan = overscan_v > 0;
    smooth_filter = doc.value("smooth_filter", smooth_filter);
    if (doc.contains("video_filter") && doc["video_filter"].is_number_integer()) {
        video_filter = std::clamp(doc["video_filter"].get<int>(), 0, 9);
    } else {
        video_filter = smooth_filter ? 2 : 0;
    }
    smooth_filter = (video_filter == 2);
    window_scale = std::clamp(doc.value("window_scale", window_scale), 0, 6);
    show_background = doc.value("show_background", show_background);
    show_sprites = doc.value("show_sprites", show_sprites);
    show_hud = doc.value("show_hud", show_hud);
    input_overlay_mode = std::clamp(doc.value("input_overlay_mode", input_overlay_mode), 0, 2);
    input_overlay_corner = std::clamp(doc.value("input_overlay_corner", input_overlay_corner), 0, 3);
    show_statusbar = doc.value("show_statusbar", show_statusbar);
    show_toolbar = doc.value("show_toolbar", show_toolbar);
    hide_toolbar_in_game = doc.value("hide_toolbar_in_game", hide_toolbar_in_game);
    toolbar_style = std::clamp(doc.value("toolbar_style", toolbar_style), 0, 2);
    theme_mode = std::clamp(doc.value("theme_mode", theme_mode), 0, 3);
    custom_gtk_theme = doc.value("custom_gtk_theme", custom_gtk_theme);

    mute = doc.value("mute", mute);
    volume = std::clamp(doc.value("volume", volume), 0.0, 1.0);
    nes_channel_mute = static_cast<std::uint8_t>(doc.value("nes_channel_mute", int(nes_channel_mute)) & 0x1f);
    snes_channel_mute = static_cast<std::uint8_t>(doc.value("snes_channel_mute", int(snes_channel_mute)) & 0xff);

    famicom_mode = doc.value("famicom_mode", famicom_mode);
    if (doc.contains("nes_console_model") && doc["nes_console_model"].is_number_integer()) {
        nes_console_model = std::clamp(doc["nes_console_model"].get<int>(), 0, 4);
        famicom_mode = nes_console_model == 2;
    } else if (famicom_mode) {
        nes_console_model = 2;
    }
    speed_percent = std::clamp(doc.value("speed_percent", speed_percent), 25, 400);
    turbo_percent = std::clamp(doc.value("turbo_percent", turbo_percent), 150, 800);
    state_slot = std::clamp(doc.value("state_slot", state_slot), 1, 9);
    pause_on_focus_loss = doc.value("pause_on_focus_loss", pause_on_focus_loss);
    auto_resume_state = doc.value("auto_resume_state", auto_resume_state);
    confirm_close_game = doc.value("confirm_close_game", confirm_close_game);
    background_input = doc.value("background_input", background_input);
    dmc_duplication = doc.value("dmc_duplication", dmc_duplication);
    oam_decay = doc.value("oam_decay", oam_decay);
    ppu_2000_glitch = doc.value("ppu_2000_glitch", ppu_2000_glitch);
    ram_init_pattern = std::clamp(doc.value("ram_init_pattern", ram_init_pattern), 0, 2);

    gallery_mode = doc.value("gallery_mode", int(gallery_mode)) == 1
        ? GalleryViewMode::ListView : GalleryViewMode::GridCards;
    show_rom_sidebar = doc.value("show_rom_sidebar", show_rom_sidebar);
    grid_badge_console = doc.value("grid_badge_console", grid_badge_console);
    grid_badge_region = doc.value("grid_badge_region", grid_badge_region);
    grid_badge_mapper = doc.value("grid_badge_mapper", grid_badge_mapper);
    online_covers = doc.value("online_covers", online_covers);
    check_updates = doc.value("check_updates", check_updates);
    card_zoom = std::clamp(doc.value("card_zoom", card_zoom), 0, 2);
    remember_window_size = doc.value("remember_window_size", remember_window_size);
    window_width = std::clamp(doc.value("window_width", window_width), 640, 4096);
    window_height = std::clamp(doc.value("window_height", window_height), 480, 4096);

    if (doc.contains("nes_port_device") && doc["nes_port_device"].is_array() && doc["nes_port_device"].size() == 2) {
        for (std::size_t p = 0; p < 2; ++p)
            if (doc["nes_port_device"][p].is_number_integer())
                nes_port_device[p] = std::clamp(doc["nes_port_device"][p].get<int>(), 0, 8);
    }
    famicom_expansion = std::clamp(doc.value("famicom_expansion", famicom_expansion), 0, 7);
    if (doc.contains("snes_port_device") && doc["snes_port_device"].is_array() && doc["snes_port_device"].size() == 2) {
        for (std::size_t p = 0; p < 2; ++p)
            if (doc["snes_port_device"][p].is_number_integer())
                snes_port_device[p] = std::clamp(doc["snes_port_device"][p].get<int>(), 0, 3);
    }

    if (doc.contains("nes_keys") && doc["nes_keys"].is_array()) {
        const std::size_t n = std::min<std::size_t>(4, doc["nes_keys"].size());
        for (std::size_t p = 0; p < n; ++p) {
            const auto& arr = doc["nes_keys"][p];
            if (arr.is_array() && arr.size() == 8) {
                for (std::size_t i = 0; i < 8; ++i) if (arr[i].is_number_integer()) nes_keys[p][i] = arr[i].get<int>();
            }
        }
    }
    if (doc.contains("nes_turbo_keys") && doc["nes_turbo_keys"].is_array()) {
        const std::size_t n = std::min<std::size_t>(4, doc["nes_turbo_keys"].size());
        for (std::size_t p = 0; p < n; ++p) {
            const auto& arr = doc["nes_turbo_keys"][p];
            if (arr.is_array() && arr.size() == 2) {
                for (std::size_t i = 0; i < 2; ++i) if (arr[i].is_number_integer()) nes_turbo_keys[p][i] = arr[i].get<int>();
            }
        }
    }
    if (doc.contains("powerpad_keys") && doc["powerpad_keys"].is_array() && doc["powerpad_keys"].size() == 12) {
        for (std::size_t i = 0; i < 12; ++i)
            if (doc["powerpad_keys"][i].is_number_integer()) powerpad_keys[i] = doc["powerpad_keys"][i].get<int>();
    }
    if (doc.contains("pointer_keys") && doc["pointer_keys"].is_array() && doc["pointer_keys"].size() == 5) {
        for (std::size_t i = 0; i < 5; ++i)
            if (doc["pointer_keys"][i].is_number_integer()) pointer_keys[i] = doc["pointer_keys"][i].get<int>();
    }
    famicom_mic_key = doc.value("famicom_mic_key", famicom_mic_key);
    if (doc.contains("snes_keys") && doc["snes_keys"].is_array() && doc["snes_keys"].size() == 2) {
        for (std::size_t p = 0; p < 2; ++p) {
            const auto& arr = doc["snes_keys"][p];
            if (arr.is_array() && arr.size() == 12) {
                for (std::size_t i = 0; i < 12; ++i) if (arr[i].is_number_integer()) snes_keys[p][i] = arr[i].get<int>();
            }
        }
    }
    if (doc.contains("snes_turbo_keys") && doc["snes_turbo_keys"].is_array() && doc["snes_turbo_keys"].size() == 2) {
        for (std::size_t p = 0; p < 2; ++p) {
            const auto& arr = doc["snes_turbo_keys"][p];
            if (arr.is_array() && arr.size() == 4) {
                for (std::size_t i = 0; i < 4; ++i) if (arr[i].is_number_integer()) snes_turbo_keys[p][i] = arr[i].get<int>();
            }
        }
    }
    turbo_fire_frames = std::clamp(doc.value("turbo_fire_frames", turbo_fire_frames), 1, 12);

    hotkey_pause = doc.value("hotkey_pause", hotkey_pause);
    hotkey_fast_forward = doc.value("hotkey_fast_forward", hotkey_fast_forward);
    hotkey_save_state = doc.value("hotkey_save_state", hotkey_save_state);
    hotkey_load_state = doc.value("hotkey_load_state", hotkey_load_state);
    hotkey_reset = doc.value("hotkey_reset", hotkey_reset);
    hotkey_power = doc.value("hotkey_power", hotkey_power);
    hotkey_fullscreen = doc.value("hotkey_fullscreen", hotkey_fullscreen);
    hotkey_screenshot = doc.value("hotkey_screenshot", hotkey_screenshot);
    hotkey_mute = doc.value("hotkey_mute", hotkey_mute);
    hotkey_disk_side = doc.value("hotkey_disk_side", hotkey_disk_side);
    hotkey_debugger = doc.value("hotkey_debugger", hotkey_debugger);
    hotkey_memory = doc.value("hotkey_memory", hotkey_memory);
    enable_joystick = doc.value("enable_joystick", enable_joystick);
}

bool DesktopSettings::save(const std::filesystem::path& file) const {
    std::error_code ec;
    std::filesystem::create_directories(file.parent_path(), ec);
    if (ec) return false;

    const auto pack_paths = [](const std::vector<std::filesystem::path>& in) {
        Json arr = Json::array();
        for (const auto& p : in) arr.push_back(to_u8(p));
        return arr;
    };

    Json doc{
        {"folders", pack_paths(folders)},
        {"recent", pack_paths(recent)},
        {"fds_bios", to_u8(fds_bios)},
        {"aspect_ratio", aspect_ratio},
        {"aspect_mode", aspect_mode},
        {"integer_scale", integer_scale},
        {"crop_overscan", crop_overscan},
        {"overscan_v", overscan_v},
        {"overscan_h", overscan_h},
        {"smooth_filter", video_filter == 2},
        {"video_filter", video_filter},
        {"window_scale", window_scale},
        {"show_background", show_background},
        {"show_sprites", show_sprites},
        {"show_hud", show_hud},
        {"input_overlay_mode", input_overlay_mode},
        {"input_overlay_corner", input_overlay_corner},
        {"show_statusbar", show_statusbar},
        {"show_toolbar", show_toolbar},
        {"hide_toolbar_in_game", hide_toolbar_in_game},
        {"toolbar_style", toolbar_style},
        {"theme_mode", theme_mode},
        {"custom_gtk_theme", custom_gtk_theme},
        {"mute", mute},
        {"volume", volume},
        {"nes_channel_mute", nes_channel_mute},
        {"snes_channel_mute", snes_channel_mute},
        {"famicom_mode", famicom_mode},
        {"nes_console_model", nes_console_model},
        {"speed_percent", speed_percent},
        {"turbo_percent", turbo_percent},
        {"state_slot", state_slot},
        {"pause_on_focus_loss", pause_on_focus_loss},
        {"auto_resume_state", auto_resume_state},
        {"confirm_close_game", confirm_close_game},
        {"background_input", background_input},
        {"dmc_duplication", dmc_duplication},
        {"oam_decay", oam_decay},
        {"ppu_2000_glitch", ppu_2000_glitch},
        {"ram_init_pattern", ram_init_pattern},
        {"gallery_mode", static_cast<int>(gallery_mode)},
        {"show_rom_sidebar", show_rom_sidebar},
        {"grid_badge_console", grid_badge_console},
        {"grid_badge_region", grid_badge_region},
        {"grid_badge_mapper", grid_badge_mapper},
        {"online_covers", online_covers},
        {"check_updates", check_updates},
        {"card_zoom", card_zoom},
        {"remember_window_size", remember_window_size},
        {"window_width", window_width},
        {"window_height", window_height},
        {"nes_port_device", nes_port_device},
        {"famicom_expansion", famicom_expansion},
        {"snes_port_device", snes_port_device},
        {"nes_keys", nes_keys},
        {"nes_turbo_keys", nes_turbo_keys},
        {"snes_keys", snes_keys},
        {"snes_turbo_keys", snes_turbo_keys},
        {"powerpad_keys", powerpad_keys},
        {"pointer_keys", pointer_keys},
        {"famicom_mic_key", famicom_mic_key},
        {"turbo_fire_frames", turbo_fire_frames},
        {"hotkey_pause", hotkey_pause},
        {"hotkey_fast_forward", hotkey_fast_forward},
        {"hotkey_save_state", hotkey_save_state},
        {"hotkey_load_state", hotkey_load_state},
        {"hotkey_reset", hotkey_reset},
        {"hotkey_power", hotkey_power},
        {"hotkey_fullscreen", hotkey_fullscreen},
        {"hotkey_screenshot", hotkey_screenshot},
        {"hotkey_mute", hotkey_mute},
        {"hotkey_disk_side", hotkey_disk_side},
        {"hotkey_debugger", hotkey_debugger},
        {"hotkey_memory", hotkey_memory},
        {"enable_joystick", enable_joystick},
    };
    const auto dumped = doc.dump(2) + "\n";
    return write_battery_file(file, {reinterpret_cast<const std::uint8_t*>(dumped.data()), dumped.size()});
}

std::string key_code_label(int k) {
    if (k <= 0) return "Unbound";
    if (k == 8) return "Backspace";
    if (k == 9) return "Tab";
    if (k == 13 || k == 370) return "Enter";
    if (k == 27) return "Escape";
    if (k == 32) return "Space";
    if (k >= 33 && k <= 126) return std::string(1, static_cast<char>(k));
    if (k == 306) return "Shift";
    if (k == 307) return "Alt";
    if (k == 308) return "Ctrl";
    if (k == 314) return "Left";
    if (k == 315) return "Up";
    if (k == 316) return "Right";
    if (k == 317) return "Down";
    if (k >= 340 && k <= 363) return "F" + std::to_string(k - 339);
    char buf[24]{};
    std::snprintf(buf, sizeof buf, "Key %d", k);
    return buf;
}

}
