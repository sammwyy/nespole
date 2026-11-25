#pragma once

#include "tools/extractor.hpp"

#include <wx/bitmap.h>
#include <wx/colour.h>
#include <wx/image.h>
#include <wx/rawbmp.h>
#include <wx/settings.h>
#include <wx/string.h>
#include <wx/window.h>

#ifdef __WXGTK__
#include <dlfcn.h>
#endif
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

#include <cctype>
#include <cstdint>
#include <cstring>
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

inline bool is_snes_file(const std::filesystem::path& file) {
    const auto ext = lower_str(path_utf8(file.extension()));
    return ext == ".sfc" || ext == ".smc";
}

inline bool is_fds_file(const std::filesystem::path& file) {
    const auto ext = lower_str(path_utf8(file.extension()));
    return ext == ".fds" || ext == ".qd";
}

inline bool is_nsf_file(const std::filesystem::path& file) {
    const auto ext = lower_str(path_utf8(file.extension()));
    return ext == ".nsf" || ext == ".nsfe";
}

inline bool is_supported_rom(const std::filesystem::path& file) {
    const auto ext = lower_str(path_utf8(file.extension()));
    return ext == ".nes" || is_fds_file(file) || is_nsf_file(file) || is_snes_file(file);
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

inline wxBitmap bitmap_from_rgba_image(const RgbaImage& img) {
    return bitmap_from_rgba(img.width, img.height, img.rgba);
}

struct FastScalerCache {
    wxBitmap bmp;
    std::vector<int> x_lut;
    int cached_src_x0{-1};
    int cached_src_w{};
    int cached_dst_w{};
    int cached_dst_h{};

    void clear() {
        bmp = wxBitmap();
        x_lut.clear();
        cached_src_x0 = -1;
        cached_src_w = cached_dst_w = cached_dst_h = 0;
    }

    const wxBitmap& blit_nearest(std::span<const std::uint8_t> rgba, int full_w, int src_x0, int src_w,
                                 int src_y0, int src_h, int dst_w, int dst_h) {
        if (full_w <= 0 || src_w <= 0 || src_h <= 0 || dst_w <= 0 || dst_h <= 0) return bmp;
        if (!bmp.IsOk() || cached_dst_w != dst_w || cached_dst_h != dst_h) {
            bmp = wxBitmap(dst_w, dst_h, 24);
            cached_dst_w = dst_w;
            cached_dst_h = dst_h;
        }
        if (cached_src_w != src_w || cached_src_x0 != src_x0 || static_cast<int>(x_lut.size()) != dst_w) {
            cached_src_x0 = src_x0;
            cached_src_w = src_w;
            x_lut.resize(static_cast<std::size_t>(dst_w));
            for (int x = 0; x < dst_w; ++x) {
                x_lut[static_cast<std::size_t>(x)] = (src_x0 + (x * src_w) / dst_w) * 4;
            }
        }
        wxNativePixelData data(bmp);
        if (!data) return bmp;

        wxNativePixelData::Iterator row_it(data);
        std::ptrdiff_t bpp = 0;
        if (dst_w > 1) {
            auto p0 = row_it;
            auto p1 = row_it;
            ++p1;
            const auto diff = &p1.Red() - &p0.Red();
            if (diff == 3 || diff == 4) bpp = diff;
        }

        int prev_sy = -1;
        unsigned char* prev_row_ptr = nullptr;
        const int* lut = x_lut.data();
        for (int dy = 0; dy < dst_h; ++dy) {
            const int sy = src_y0 + (dy * src_h) / dst_h;
            auto px = row_it;
            unsigned char* cur_ptr = &px.Red();
            if (sy == prev_sy && prev_row_ptr && bpp > 0) {
                std::memcpy(cur_ptr, prev_row_ptr, static_cast<std::size_t>(dst_w * bpp));
            } else {
                const auto* src_row = rgba.data() + static_cast<std::size_t>(sy) * full_w * 4u;
                for (int dx = 0; dx < dst_w; ++dx) {
                    const int off = lut[dx];
                    px.Red() = src_row[off + 0];
                    px.Green() = src_row[off + 1];
                    px.Blue() = src_row[off + 2];
                    ++px;
                }
                prev_sy = sy;
                prev_row_ptr = cur_ptr;
            }
            row_it.OffsetY(data, 1);
        }
        return bmp;
    }

    const wxBitmap& blit_nearest(std::span<const std::uint8_t> rgba, int src_w, int src_y0, int src_h,
                                 int dst_w, int dst_h) {
        return blit_nearest(rgba, src_w, 0, src_w, src_y0, src_h, dst_w, dst_h);
    }

    const wxBitmap& blit_bilinear(std::span<const std::uint8_t> rgba, int full_w, int src_x0, int src_w,
                                  int src_y0, int src_h, int dst_w, int dst_h) {
        if (full_w <= 0 || src_w <= 0 || src_h <= 0 || dst_w <= 0 || dst_h <= 0) return bmp;
        wxImage img(src_w, src_h, false);
        auto* rgb = img.GetData();
        for (int y = 0; y < src_h; ++y) {
            const auto* s = rgba.data() + static_cast<std::size_t>(src_y0 + y) * full_w * 4u +
                            static_cast<std::size_t>(src_x0) * 4u;
            auto* d = rgb + static_cast<std::size_t>(y) * src_w * 3u;
            for (int x = 0; x < src_w; ++x) {
                d[x * 3 + 0] = s[x * 4 + 0];
                d[x * 3 + 1] = s[x * 4 + 1];
                d[x * 3 + 2] = s[x * 4 + 2];
            }
        }
        bmp = wxBitmap(img.Scale(dst_w, dst_h, wxIMAGE_QUALITY_BILINEAR));
        cached_dst_w = dst_w;
        cached_dst_h = dst_h;
        return bmp;
    }
};

inline std::vector<std::string> discover_installed_gtk_themes() {
    std::vector<std::string> themes;
#ifdef __WXGTK__
    std::vector<std::filesystem::path> roots{"/usr/share/themes", "/usr/local/share/themes"};
    if (const char* home = std::getenv("HOME")) {
        roots.push_back(std::filesystem::path(home) / ".local/share/themes");
        roots.push_back(std::filesystem::path(home) / ".themes");
    }
    for (const auto& root : roots) {
        std::error_code ec;
        if (!std::filesystem::is_directory(root, ec)) continue;
        for (const auto& entry : std::filesystem::directory_iterator(root, ec)) {
            if (!entry.is_directory(ec)) continue;
            if (std::filesystem::is_directory(entry.path() / "gtk-3.0", ec)) {
                const auto name = path_utf8(entry.path().filename());
                if (!name.empty() && std::find(themes.begin(), themes.end(), name) == themes.end()) {
                    themes.push_back(name);
                }
            }
        }
    }
    std::sort(themes.begin(), themes.end());
#endif
    return themes;
}

inline void apply_native_os_theme(int theme_mode, const std::string& custom_gtk_theme = {}, wxWindow* win = nullptr) {
#ifdef __WXGTK__
    static int default_gtk_dark = -1;
    static std::string default_gtk_theme;
    using GetDefaultFn = void* (*)();
    using GObjectGetFn = void (*)(void*, const char*, ...);
    using GObjectSetFn = void (*)(void*, const char*, ...);
    using GFreeFn = void (*)(void*);
    auto get_def = reinterpret_cast<GetDefaultFn>(dlsym(RTLD_DEFAULT, "gtk_settings_get_default"));
    auto g_get = reinterpret_cast<GObjectGetFn>(dlsym(RTLD_DEFAULT, "g_object_get"));
    auto g_set = reinterpret_cast<GObjectSetFn>(dlsym(RTLD_DEFAULT, "g_object_set"));
    auto g_free_fn = reinterpret_cast<GFreeFn>(dlsym(RTLD_DEFAULT, "g_free"));
    if (get_def && g_set) {
        if (void* gs = get_def()) {
            if (default_gtk_dark < 0 && g_get) {
                int cur = 0;
                char* thm = nullptr;
                g_get(gs, "gtk-application-prefer-dark-theme", &cur, "gtk-theme-name", &thm, nullptr);
                default_gtk_dark = cur ? 1 : 0;
                if (thm) {
                    default_gtk_theme = thm;
                    if (g_free_fn) g_free_fn(thm);
                }
            }
            const auto installed = discover_installed_gtk_themes();
            const auto has_theme = [&](const std::string& t) {
                return std::find(installed.begin(), installed.end(), t) != installed.end();
            };

            std::string chosen_theme = default_gtk_theme;
            int want_dark = std::max(0, default_gtk_dark);

            if (theme_mode == 3 && !custom_gtk_theme.empty()) {
                chosen_theme = custom_gtk_theme;
                want_dark = lower_str(chosen_theme).find("dark") != std::string::npos ? 1 : 0;
            } else if (theme_mode == 2) {
                want_dark = 1;
                if (lower_str(default_gtk_theme).find("dark") != std::string::npos) {
                    chosen_theme = default_gtk_theme;
                } else if (!default_gtk_theme.empty() && has_theme(default_gtk_theme + "-dark")) {
                    chosen_theme = default_gtk_theme + "-dark";
                } else if (!default_gtk_theme.empty() && has_theme(default_gtk_theme + "-Dark")) {
                    chosen_theme = default_gtk_theme + "-Dark";
                } else if (has_theme("Adwaita-dark")) {
                    chosen_theme = "Adwaita-dark";
                } else if (has_theme("Breeze-Dark")) {
                    chosen_theme = "Breeze-Dark";
                }
            } else if (theme_mode == 1) {
                want_dark = 0;
                if (lower_str(default_gtk_theme).find("dark") == std::string::npos && !default_gtk_theme.empty()) {
                    chosen_theme = default_gtk_theme;
                } else if (has_theme("Adwaita")) {
                    chosen_theme = "Adwaita";
                } else if (has_theme("Breeze")) {
                    chosen_theme = "Breeze";
                }
            }

            if (!chosen_theme.empty()) {
                g_set(gs, "gtk-theme-name", chosen_theme.c_str(),
                          "gtk-application-prefer-dark-theme", want_dark, nullptr);
            } else {
                g_set(gs, "gtk-application-prefer-dark-theme", want_dark, nullptr);
            }
        }
    }
    (void)custom_gtk_theme;
    (void)win;
#elif defined(_WIN32)
    (void)custom_gtk_theme;
    if (win && win->GetHandle()) {
        if (HMODULE dwm = GetModuleHandleW(L"dwmapi.dll")) {
            using DwmSetAttrFn = HRESULT (WINAPI*)(HWND, DWORD, LPCVOID, DWORD);
            if (auto fn = reinterpret_cast<DwmSetAttrFn>(GetProcAddress(dwm, "DwmSetWindowAttribute"))) {
                BOOL dark = (theme_mode == 2) ? TRUE : FALSE;
                fn(static_cast<HWND>(win->GetHandle()), 20, &dark, sizeof(dark));
            }
        }
    }
#else
    (void)theme_mode;
    (void)custom_gtk_theme;
    (void)win;
#endif
}

inline wxColour argb_colour(std::uint32_t argb) {
    return wxColour(
        static_cast<unsigned char>((argb >> 16) & 0xffu),
        static_cast<unsigned char>((argb >> 8) & 0xffu),
        static_cast<unsigned char>(argb & 0xffu));
}

inline std::string format_duration_short(std::uint64_t seconds) {
    if (seconds == 0) return "Never played";
    if (seconds < 60) return std::to_string(seconds) + "s";
    const auto minutes = seconds / 60;
    if (minutes < 60) return std::to_string(minutes) + "m";
    const auto hours = minutes / 60;
    const auto rem_min = minutes % 60;
    return std::to_string(hours) + "h " + std::to_string(rem_min) + "m";
}

}
