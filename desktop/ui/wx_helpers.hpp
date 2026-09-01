#pragma once

#include <wx/bitmap.h>
#include <wx/image.h>
#include <wx/string.h>

#include <cctype>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace nespole::desktop {

inline std::string path_utf8(const std::filesystem::path& path) {
    const auto value = path.u8string();
    return {value.begin(), value.end()};
}

inline std::filesystem::path utf8_path(std::string_view text) {
    return std::filesystem::path(std::u8string(text.begin(), text.end()));
}

inline wxString wx_utf8(std::string_view text) {
    return wxString::FromUTF8(text.data(), text.size());
}

inline wxString wx_from_path(const std::filesystem::path& path) {
    return wx_utf8(path_utf8(path));
}

inline std::filesystem::path path_from_wx(const wxString& str) {
    const auto bytes = str.utf8_str();
    return utf8_path(std::string_view(bytes.data(), bytes.length()));
}

inline std::string lower_str(std::string input) {
    for (auto& ch : input) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    return input;
}

inline bool is_fds_file(const std::filesystem::path& file) {
    const auto ext = lower_str(path_utf8(file.extension()));
    return ext == ".fds" || ext == ".qd";
}

inline bool is_supported_rom(const std::filesystem::path& file) {
    const auto ext = lower_str(path_utf8(file.extension()));
    return ext == ".nes" || is_fds_file(file) || ext == ".sfc" || ext == ".smc";
}

inline std::vector<std::uint8_t> read_file_bytes(const std::filesystem::path& path, std::uintmax_t limit) {
    std::error_code ec;
    const auto size = std::filesystem::file_size(path, ec);
    if (ec || !size || size > limit) return {};
    std::ifstream in(path, std::ios::binary);
    std::vector<std::uint8_t> bytes(static_cast<std::size_t>(size));
    if (!in.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(size))) return {};
    return bytes;
}

inline wxBitmap bitmap_from_rgba(int width, int height, std::span<const std::uint8_t> rgba) {
    if (width <= 0 || height <= 0 || rgba.size() < static_cast<std::size_t>(width) * height * 4)
        return wxBitmap();
    wxImage img(width, height, false);
    img.InitAlpha();
    auto* rgb_dst = img.GetData();
    auto* alpha_dst = img.GetAlpha();
    const std::size_t count = static_cast<std::size_t>(width) * height;
    for (std::size_t i = 0; i < count; ++i) {
        rgb_dst[i * 3 + 0] = rgba[i * 4 + 0];
        rgb_dst[i * 3 + 1] = rgba[i * 4 + 1];
        rgb_dst[i * 3 + 2] = rgba[i * 4 + 2];
        alpha_dst[i] = rgba[i * 4 + 3];
    }
    return wxBitmap(img);
}

inline std::string format_duration_short(std::uint64_t seconds) {
    if (seconds == 0) return "Never played";
    if (seconds < 60) return std::to_string(seconds) + "s";
    const auto minutes = seconds / 60;
    if (minutes < 60) return std::to_string(minutes) + "m";
    return std::to_string(minutes / 60) + "h " + std::to_string(minutes % 60) + "m";
}

}
