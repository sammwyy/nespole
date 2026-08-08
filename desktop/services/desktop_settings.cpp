#include "services/desktop_settings.hpp"
#include "files/battery_file.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cstdio>
#include <fstream>

namespace nespole::desktop {
namespace {
using Json = nlohmann::json;

constexpr int KeyTab = 9;
constexpr int KeyReturn = 13;
constexpr int KeyEscape = 27;
constexpr int KeyShift = 306;
constexpr int KeyLeft = 314;
constexpr int KeyUp = 315;
constexpr int KeyRight = 316;
constexpr int KeyDown = 317;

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
    if (doc.contains("aspect_ratio") && doc["aspect_ratio"].is_boolean()) aspect_ratio = doc["aspect_ratio"].get<bool>();
    if (doc.contains("integer_scale") && doc["integer_scale"].is_boolean()) integer_scale = doc["integer_scale"].get<bool>();
    if (doc.contains("smooth_filter") && doc["smooth_filter"].is_boolean()) smooth_filter = doc["smooth_filter"].get<bool>();
    if (doc.contains("window_scale") && doc["window_scale"].is_number_integer())
        window_scale = std::clamp(doc["window_scale"].get<int>(), 0, 6);
    if (doc.contains("show_background") && doc["show_background"].is_boolean()) show_background = doc["show_background"].get<bool>();
    if (doc.contains("show_sprites") && doc["show_sprites"].is_boolean()) show_sprites = doc["show_sprites"].get<bool>();
    if (doc.contains("mute") && doc["mute"].is_boolean()) mute = doc["mute"].get<bool>();
    if (doc.contains("volume") && doc["volume"].is_number())
        volume = std::clamp(doc["volume"].get<double>(), 0.0, 1.0);
    if (doc.contains("nes_channel_mute") && doc["nes_channel_mute"].is_number_unsigned())
        nes_channel_mute = static_cast<std::uint8_t>(doc["nes_channel_mute"].get<unsigned>() & 0x1fu);
    if (doc.contains("speed_percent") && doc["speed_percent"].is_number_integer())
        speed_percent = std::clamp(doc["speed_percent"].get<int>(), 25, 300);
    if (doc.contains("turbo_percent") && doc["turbo_percent"].is_number_integer())
        turbo_percent = std::clamp(doc["turbo_percent"].get<int>(), 150, 800);
    if (doc.contains("state_slot") && doc["state_slot"].is_number_integer())
        state_slot = std::clamp(doc["state_slot"].get<int>(), 1, 9);
    if (doc.contains("pause_on_focus_loss") && doc["pause_on_focus_loss"].is_boolean())
        pause_on_focus_loss = doc["pause_on_focus_loss"].get<bool>();
    if (doc.contains("enable_joystick") && doc["enable_joystick"].is_boolean())
        enable_joystick = doc["enable_joystick"].get<bool>();
    if (doc.contains("gallery_mode") && doc["gallery_mode"].is_number_integer())
        gallery_mode = doc["gallery_mode"].get<int>() == 0 ? GalleryViewMode::GridCards : GalleryViewMode::ListView;
    if (doc.contains("online_covers") && doc["online_covers"].is_boolean()) online_covers = doc["online_covers"].get<bool>();
    if (doc.contains("check_updates") && doc["check_updates"].is_boolean()) check_updates = doc["check_updates"].get<bool>();
    if (doc.contains("card_zoom") && doc["card_zoom"].is_number_integer())
        card_zoom = std::clamp(doc["card_zoom"].get<int>(), 0, 2);
    if (doc.contains("remember_window_size") && doc["remember_window_size"].is_boolean())
        remember_window_size = doc["remember_window_size"].get<bool>();
    if (doc.contains("window_width") && doc["window_width"].is_number_integer())
        window_width = std::clamp(doc["window_width"].get<int>(), 680, 3840);
    if (doc.contains("window_height") && doc["window_height"].is_number_integer())
        window_height = std::clamp(doc["window_height"].get<int>(), 480, 2160);
    if (doc.contains("nes_keys_p1") && doc["nes_keys_p1"].is_array() && doc["nes_keys_p1"].size() == 8) {
        for (std::size_t i = 0; i < 8; ++i)
            if (doc["nes_keys_p1"][i].is_number_integer()) nes_keys[0][i] = doc["nes_keys_p1"][i].get<int>();
    }
    if (doc.contains("nes_keys_p2") && doc["nes_keys_p2"].is_array() && doc["nes_keys_p2"].size() == 8) {
        for (std::size_t i = 0; i < 8; ++i)
            if (doc["nes_keys_p2"][i].is_number_integer()) nes_keys[1][i] = doc["nes_keys_p2"][i].get<int>();
    }
}

bool DesktopSettings::save(const std::filesystem::path& file) const {
    Json doc;
    Json dirs = Json::array();
    for (const auto& p : folders) dirs.push_back(to_u8(p));
    doc["folders"] = std::move(dirs);
    Json rec = Json::array();
    for (const auto& p : recent) rec.push_back(to_u8(p));
    doc["recent"] = std::move(rec);
    doc["fds_bios"] = to_u8(fds_bios);
    doc["aspect_ratio"] = aspect_ratio;
    doc["integer_scale"] = integer_scale;
    doc["smooth_filter"] = smooth_filter;
    doc["window_scale"] = window_scale;
    doc["show_background"] = show_background;
    doc["show_sprites"] = show_sprites;
    doc["mute"] = mute;
    doc["volume"] = volume;
    doc["nes_channel_mute"] = nes_channel_mute;
    doc["speed_percent"] = speed_percent;
    doc["turbo_percent"] = turbo_percent;
    doc["state_slot"] = state_slot;
    doc["pause_on_focus_loss"] = pause_on_focus_loss;
    doc["enable_joystick"] = enable_joystick;
    doc["gallery_mode"] = static_cast<int>(gallery_mode);
    doc["online_covers"] = online_covers;
    doc["check_updates"] = check_updates;
    doc["card_zoom"] = card_zoom;
    doc["remember_window_size"] = remember_window_size;
    doc["window_width"] = window_width;
    doc["window_height"] = window_height;
    doc["nes_keys_p1"] = nes_keys[0];
    doc["nes_keys_p2"] = nes_keys[1];

    std::error_code ec;
    if (!file.parent_path().empty()) std::filesystem::create_directories(file.parent_path(), ec);
    const auto text = doc.dump(2) + "\n";
    return write_battery_file(file, {reinterpret_cast<const std::uint8_t*>(text.data()), text.size()});
}

std::string key_code_label(int wx_key) {
    if (wx_key <= 0) return "Unbound";
    switch (wx_key) {
    case KeyTab: return "Tab";
    case KeyReturn: return "Enter";
    case KeyEscape: return "Escape";
    case ' ': return "Space";
    case KeyShift: return "Shift";
    case KeyLeft: return "Left";
    case KeyUp: return "Up";
    case KeyRight: return "Right";
    case KeyDown: return "Down";
    default: break;
    }
    if (wx_key >= 340 && wx_key <= 351) return "F" + std::to_string(wx_key - 339);
    if (wx_key >= 33 && wx_key <= 126) return std::string(1, static_cast<char>(wx_key));
    char buf[24]{};
    std::snprintf(buf, sizeof buf, "Key %d", wx_key);
    return buf;
}

}
