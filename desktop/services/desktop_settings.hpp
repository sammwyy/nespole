#pragma once

#include <array>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <vector>

namespace nespole::desktop {

struct DesktopSettings {
    bool integer_scale{true};
    bool smooth_filter{false};
    bool aspect_ratio{true};
    bool mute{false};
    bool pause_on_focus_loss{false};
    double volume{0.65};
    int speed_percent{100};
    std::array<int, 8> nes_keys{};

    static DesktopSettings defaults();
    void load(const std::filesystem::path& file);
    bool save(const std::filesystem::path& file) const;
};

struct DesktopLaunchRequest {
    std::filesystem::path rom;
    std::vector<std::filesystem::path> patches;
    bool null_audio{};
    bool fullscreen{};
    bool start_paused{};
};

}
