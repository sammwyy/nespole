#include "services/desktop_settings.hpp"
#include "files/battery_file.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <fstream>

namespace nespole::desktop {
namespace {
using Json = nlohmann::json;

constexpr int KeyReturn = 13;
constexpr int KeyShift = 306;
constexpr int KeyLeft = 314;
constexpr int KeyUp = 315;
constexpr int KeyRight = 316;
constexpr int KeyDown = 317;
}

DesktopSettings DesktopSettings::defaults() {
    DesktopSettings s;
    s.nes_keys = {'X', 'Z', KeyShift, KeyReturn, KeyUp, KeyDown, KeyLeft, KeyRight};
    return s;
}

void DesktopSettings::load(const std::filesystem::path& file) {
    *this = defaults();
    std::ifstream in(file, std::ios::binary);
    if (!in) return;
    const auto doc = Json::parse(in, nullptr, false);
    if (!doc.is_object()) return;

    if (doc.contains("integer_scale") && doc["integer_scale"].is_boolean()) integer_scale = doc["integer_scale"].get<bool>();
    if (doc.contains("smooth_filter") && doc["smooth_filter"].is_boolean()) smooth_filter = doc["smooth_filter"].get<bool>();
    if (doc.contains("aspect_ratio") && doc["aspect_ratio"].is_boolean()) aspect_ratio = doc["aspect_ratio"].get<bool>();
    if (doc.contains("mute") && doc["mute"].is_boolean()) mute = doc["mute"].get<bool>();
    if (doc.contains("pause_on_focus_loss") && doc["pause_on_focus_loss"].is_boolean())
        pause_on_focus_loss = doc["pause_on_focus_loss"].get<bool>();
    if (doc.contains("volume") && doc["volume"].is_number())
        volume = std::clamp(doc["volume"].get<double>(), 0.0, 1.0);
    if (doc.contains("speed_percent") && doc["speed_percent"].is_number_integer())
        speed_percent = std::clamp(doc["speed_percent"].get<int>(), 25, 300);
    if (doc.contains("nes_keys") && doc["nes_keys"].is_array() && doc["nes_keys"].size() == 8) {
        for (std::size_t i = 0; i < 8; ++i) {
            if (doc["nes_keys"][i].is_number_integer()) nes_keys[i] = doc["nes_keys"][i].get<int>();
        }
    }
}

bool DesktopSettings::save(const std::filesystem::path& file) const {
    Json doc;
    doc["integer_scale"] = integer_scale;
    doc["smooth_filter"] = smooth_filter;
    doc["aspect_ratio"] = aspect_ratio;
    doc["mute"] = mute;
    doc["pause_on_focus_loss"] = pause_on_focus_loss;
    doc["volume"] = volume;
    doc["speed_percent"] = speed_percent;
    doc["nes_keys"] = nes_keys;

    std::error_code ec;
    if (!file.parent_path().empty()) std::filesystem::create_directories(file.parent_path(), ec);
    const auto text = doc.dump(2) + "\n";
    return write_battery_file(file, {reinterpret_cast<const std::uint8_t*>(text.data()), text.size()});
}

}
