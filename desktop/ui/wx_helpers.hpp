#pragma once

#include "tools/extractor.hpp"
#include "ui/video_filters.hpp"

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
#include <wx/msw/wrapwin.h>
#endif

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <span>
#include <string>
#include <string_view>
#include <utility>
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

inline int ascii_icmp(std::string_view a, std::string_view b) noexcept {
    const std::size_t n = std::min(a.size(), b.size());
    for (std::size_t i = 0; i < n; ++i) {
        const unsigned char ca = static_cast<unsigned char>(a[i]);
        const unsigned char cb = static_cast<unsigned char>(b[i]);
        const int la = (ca >= 'A' && ca <= 'Z') ? (ca + 32) : ca;
        const int lb = (cb >= 'A' && cb <= 'Z') ? (cb + 32) : cb;
        if (la != lb) return la < lb ? -1 : 1;
    }
    return a.size() == b.size() ? 0 : (a.size() < b.size() ? -1 : 1);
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
    const auto* src = rgba.data();
    const std::size_t count = static_cast<std::size_t>(width) * height;
    for (std::size_t i = 0; i < count; ++i) {
        rgb_dst[0] = src[0];
        rgb_dst[1] = src[1];
        rgb_dst[2] = src[2];
        alpha_dst[i] = src[3];
        rgb_dst += 3;
        src += 4;
    }
    return wxBitmap(img);
}

inline wxBitmap bitmap_from_rgba_image(const RgbaImage& img) {
    return bitmap_from_rgba(img.width, img.height, img.rgba);
}

struct FastScalerCache {
    wxBitmap bmp;
    std::vector<int> x_lut;
    std::vector<int> y_lut;
    std::vector<int> bx0_lut;
    std::vector<int> bx1_lut;
    std::vector<std::uint16_t> bwx_lut;
    std::vector<int> by0_lut;
    std::vector<int> by1_lut;
    std::vector<std::uint16_t> bwy_lut;
    std::vector<std::uint16_t> hrow_buf;
    int cached_src_x0{-1};
    int cached_src_y0{-1};
    int cached_src_w{};
    int cached_src_h{};
    int cached_dst_w{};
    int cached_dst_h{};
    bool cached_smooth{};
    int cached_filter{0};
    PixelFilterProcessor filter_proc;

    void clear() {
        bmp = wxBitmap();
        x_lut.clear();
        y_lut.clear();
        bx0_lut.clear();
        bx1_lut.clear();
        bwx_lut.clear();
        by0_lut.clear();
        by1_lut.clear();
        bwy_lut.clear();
        hrow_buf.clear();
        cached_src_x0 = cached_src_y0 = -1;
        cached_src_w = cached_src_h = cached_dst_w = cached_dst_h = 0;
        cached_smooth = false;
    }

    static unsigned char* pixel_base(wxNativePixelData::Iterator& it) noexcept {
        unsigned char* r = &it.Red();
        unsigned char* g = &it.Green();
        unsigned char* b = &it.Blue();
        return std::min({r, g, b});
    }

    struct PixelLayout {
        int r_off{};
        int g_off{};
        int b_off{};
        std::ptrdiff_t bpp{3};
        bool fast_bgr24{};
        bool fast_rgb24{};
    };

    static PixelLayout detect_layout(wxNativePixelData::Iterator row_it, int dst_w) noexcept {
        PixelLayout L;
        unsigned char* base0 = pixel_base(row_it);
        L.r_off = static_cast<int>(&row_it.Red() - base0);
        L.g_off = static_cast<int>(&row_it.Green() - base0);
        L.b_off = static_cast<int>(&row_it.Blue() - base0);
        if (dst_w > 1) {
            auto p1 = row_it;
            ++p1;
            const auto diff = pixel_base(p1) - base0;
            L.bpp = (diff == 3 || diff == 4) ? diff : 0;
        }
        L.fast_bgr24 = (L.bpp == 3 && L.b_off == 0 && L.g_off == 1 && L.r_off == 2);
        L.fast_rgb24 = (L.bpp == 3 && L.r_off == 0 && L.g_off == 1 && L.b_off == 2);
        return L;
    }

    const wxBitmap& blit_nearest(std::span<const std::uint8_t> rgba, int full_w, int src_x0, int src_w,
                                 int src_y0, int src_h, int dst_w, int dst_h) {
        if (full_w <= 0 || src_w <= 0 || src_h <= 0 || dst_w <= 0 || dst_h <= 0) return bmp;
        if (!bmp.IsOk() || cached_dst_w != dst_w || cached_dst_h != dst_h) {
            bmp = wxBitmap(dst_w, dst_h, 24);
            cached_dst_w = dst_w;
            cached_dst_h = dst_h;
        }
        if (cached_smooth || cached_src_w != src_w || cached_src_x0 != src_x0 ||
            static_cast<int>(x_lut.size()) != dst_w) {
            x_lut.resize(static_cast<std::size_t>(dst_w));
            for (int x = 0; x < dst_w; ++x) {
                x_lut[static_cast<std::size_t>(x)] = (src_x0 + (x * src_w) / dst_w) * 4;
            }
        }
        if (cached_smooth || cached_src_h != src_h || cached_src_y0 != src_y0 ||
            static_cast<int>(y_lut.size()) != dst_h) {
            y_lut.resize(static_cast<std::size_t>(dst_h));
            for (int y = 0; y < dst_h; ++y) {
                y_lut[static_cast<std::size_t>(y)] = src_y0 + (y * src_h) / dst_h;
            }
        }
        cached_src_x0 = src_x0;
        cached_src_y0 = src_y0;
        cached_src_w = src_w;
        cached_src_h = src_h;
        cached_smooth = false;

        wxNativePixelData data(bmp);
        if (!data) return bmp;

        wxNativePixelData::Iterator row_it(data);
        const auto L = detect_layout(row_it, dst_w);

        int prev_sy = -1;
        unsigned char* prev_row_ptr = nullptr;
        const int* xlut = x_lut.data();
        const int* ylut = y_lut.data();
        for (int dy = 0; dy < dst_h; ++dy) {
            const int sy = ylut[dy];
            unsigned char* cur_ptr = pixel_base(row_it);
            if (sy == prev_sy && prev_row_ptr && L.bpp > 0) {
                std::memcpy(cur_ptr, prev_row_ptr, static_cast<std::size_t>(dst_w * L.bpp));
            } else {
                const auto* src_row = rgba.data() + static_cast<std::size_t>(sy) * full_w * 4u;
                if (L.fast_bgr24) {
                    unsigned char* d = cur_ptr;
                    for (int dx = 0; dx < dst_w; ++dx) {
                        const auto* s = src_row + xlut[dx];
                        d[0] = s[2]; d[1] = s[1]; d[2] = s[0];
                        d += 3;
                    }
                } else if (L.fast_rgb24) {
                    unsigned char* d = cur_ptr;
                    for (int dx = 0; dx < dst_w; ++dx) {
                        const auto* s = src_row + xlut[dx];
                        d[0] = s[0]; d[1] = s[1]; d[2] = s[2];
                        d += 3;
                    }
                } else if (L.bpp > 0) {
                    unsigned char* d = cur_ptr;
                    for (int dx = 0; dx < dst_w; ++dx) {
                        const auto* s = src_row + xlut[dx];
                        d[L.r_off] = s[0]; d[L.g_off] = s[1]; d[L.b_off] = s[2];
                        d += L.bpp;
                    }
                } else {
                    auto px = row_it;
                    for (int dx = 0; dx < dst_w; ++dx) {
                        const int off = xlut[dx];
                        px.Red() = src_row[off + 0];
                        px.Green() = src_row[off + 1];
                        px.Blue() = src_row[off + 2];
                        ++px;
                    }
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
        if (!bmp.IsOk() || cached_dst_w != dst_w || cached_dst_h != dst_h) {
            bmp = wxBitmap(dst_w, dst_h, 24);
            cached_dst_w = dst_w;
            cached_dst_h = dst_h;
        }
        if (!cached_smooth || cached_src_w != src_w || cached_src_x0 != src_x0 ||
            static_cast<int>(bx0_lut.size()) != dst_w) {
            bx0_lut.resize(static_cast<std::size_t>(dst_w));
            bx1_lut.resize(static_cast<std::size_t>(dst_w));
            bwx_lut.resize(static_cast<std::size_t>(dst_w));
            const int max_fx = (src_w - 1) * 256;
            for (int x = 0; x < dst_w; ++x) {
                const int fx = static_cast<int>((static_cast<std::int64_t>(2 * x + 1) * src_w * 128) / dst_w) - 128;
                int x0 = src_x0;
                int x1 = src_x0;
                std::uint16_t wx = 0;
                if (fx >= max_fx) {
                    x0 = x1 = src_x0 + src_w - 1;
                } else if (fx > 0) {
                    x0 = src_x0 + (fx >> 8);
                    x1 = x0 + 1;
                    wx = static_cast<std::uint16_t>(fx & 255);
                }
                bx0_lut[static_cast<std::size_t>(x)] = x0 * 4;
                bx1_lut[static_cast<std::size_t>(x)] = x1 * 4;
                bwx_lut[static_cast<std::size_t>(x)] = wx;
            }
        }
        if (!cached_smooth || cached_src_h != src_h || cached_src_y0 != src_y0 ||
            static_cast<int>(by0_lut.size()) != dst_h) {
            by0_lut.resize(static_cast<std::size_t>(dst_h));
            by1_lut.resize(static_cast<std::size_t>(dst_h));
            bwy_lut.resize(static_cast<std::size_t>(dst_h));
            const int max_fy = (src_h - 1) * 256;
            for (int y = 0; y < dst_h; ++y) {
                const int fy = static_cast<int>((static_cast<std::int64_t>(2 * y + 1) * src_h * 128) / dst_h) - 128;
                int y0 = src_y0;
                int y1 = src_y0;
                std::uint16_t wy = 0;
                if (fy >= max_fy) {
                    y0 = y1 = src_y0 + src_h - 1;
                } else if (fy > 0) {
                    y0 = src_y0 + (fy >> 8);
                    y1 = y0 + 1;
                    wy = static_cast<std::uint16_t>(fy & 255);
                }
                by0_lut[static_cast<std::size_t>(y)] = y0;
                by1_lut[static_cast<std::size_t>(y)] = y1;
                bwy_lut[static_cast<std::size_t>(y)] = wy;
            }
        }
        cached_src_x0 = src_x0;
        cached_src_y0 = src_y0;
        cached_src_w = src_w;
        cached_src_h = src_h;
        cached_smooth = true;

        const std::size_t row_elems = static_cast<std::size_t>(dst_w) * 3u;
        if (hrow_buf.size() < row_elems * 2u) hrow_buf.resize(row_elems * 2u);
        std::uint16_t* hrow0 = hrow_buf.data();
        std::uint16_t* hrow1 = hrow_buf.data() + row_elems;
        int cached_hy0 = -1;
        int cached_hy1 = -1;

        wxNativePixelData data(bmp);
        if (!data) return bmp;

        wxNativePixelData::Iterator row_it(data);
        const auto L = detect_layout(row_it, dst_w);

        const int* x0l = bx0_lut.data();
        const int* x1l = bx1_lut.data();
        const std::uint16_t* wxl = bwx_lut.data();

        auto interp_h = [&](int sy, std::uint16_t* out) {
            const auto* srow = rgba.data() + static_cast<std::size_t>(sy) * full_w * 4u;
            for (int dx = 0; dx < dst_w; ++dx) {
                const auto* p0 = srow + x0l[dx];
                const auto* p1 = srow + x1l[dx];
                const unsigned wx = wxl[dx];
                const unsigned iwx = 256u - wx;
                out[dx * 3 + 0] = static_cast<std::uint16_t>(p0[0] * iwx + p1[0] * wx);
                out[dx * 3 + 1] = static_cast<std::uint16_t>(p0[1] * iwx + p1[1] * wx);
                out[dx * 3 + 2] = static_cast<std::uint16_t>(p0[2] * iwx + p1[2] * wx);
            }
        };

        for (int dy = 0; dy < dst_h; ++dy) {
            const int y0 = by0_lut[static_cast<std::size_t>(dy)];
            const int y1 = by1_lut[static_cast<std::size_t>(dy)];
            const unsigned wy = bwy_lut[static_cast<std::size_t>(dy)];
            const unsigned iwy = 256u - wy;

            if (y0 == cached_hy1 && y0 != cached_hy0) {
                std::swap(hrow0, hrow1);
                std::swap(cached_hy0, cached_hy1);
            }
            if (cached_hy0 != y0) {
                interp_h(y0, hrow0);
                cached_hy0 = y0;
            }
            const std::uint16_t* rtop = hrow0;
            const std::uint16_t* rbot = hrow0;
            if (wy != 0 && y1 != y0) {
                if (cached_hy1 != y1) {
                    interp_h(y1, hrow1);
                    cached_hy1 = y1;
                }
                rbot = hrow1;
            }

            unsigned char* cur_ptr = pixel_base(row_it);
            if (L.fast_bgr24) {
                unsigned char* d = cur_ptr;
                for (int dx = 0; dx < dst_w; ++dx) {
                    const std::size_t o = static_cast<std::size_t>(dx) * 3u;
                    d[2] = static_cast<unsigned char>((rtop[o + 0] * iwy + rbot[o + 0] * wy + 32768u) >> 16);
                    d[1] = static_cast<unsigned char>((rtop[o + 1] * iwy + rbot[o + 1] * wy + 32768u) >> 16);
                    d[0] = static_cast<unsigned char>((rtop[o + 2] * iwy + rbot[o + 2] * wy + 32768u) >> 16);
                    d += 3;
                }
            } else if (L.fast_rgb24) {
                unsigned char* d = cur_ptr;
                for (int dx = 0; dx < dst_w; ++dx) {
                    const std::size_t o = static_cast<std::size_t>(dx) * 3u;
                    d[0] = static_cast<unsigned char>((rtop[o + 0] * iwy + rbot[o + 0] * wy + 32768u) >> 16);
                    d[1] = static_cast<unsigned char>((rtop[o + 1] * iwy + rbot[o + 1] * wy + 32768u) >> 16);
                    d[2] = static_cast<unsigned char>((rtop[o + 2] * iwy + rbot[o + 2] * wy + 32768u) >> 16);
                    d += 3;
                }
            } else if (L.bpp > 0) {
                unsigned char* d = cur_ptr;
                for (int dx = 0; dx < dst_w; ++dx) {
                    const std::size_t o = static_cast<std::size_t>(dx) * 3u;
                    d[L.r_off] = static_cast<unsigned char>((rtop[o + 0] * iwy + rbot[o + 0] * wy + 32768u) >> 16);
                    d[L.g_off] = static_cast<unsigned char>((rtop[o + 1] * iwy + rbot[o + 1] * wy + 32768u) >> 16);
                    d[L.b_off] = static_cast<unsigned char>((rtop[o + 2] * iwy + rbot[o + 2] * wy + 32768u) >> 16);
                    d += L.bpp;
                }
            } else {
                auto px = row_it;
                for (int dx = 0; dx < dst_w; ++dx) {
                    const std::size_t o = static_cast<std::size_t>(dx) * 3u;
                    px.Red() = static_cast<unsigned char>((rtop[o + 0] * iwy + rbot[o + 0] * wy + 32768u) >> 16);
                    px.Green() = static_cast<unsigned char>((rtop[o + 1] * iwy + rbot[o + 1] * wy + 32768u) >> 16);
                    px.Blue() = static_cast<unsigned char>((rtop[o + 2] * iwy + rbot[o + 2] * wy + 32768u) >> 16);
                    ++px;
                }
            }
            row_it.OffsetY(data, 1);
        }
        return bmp;
    }

    const wxBitmap& blit_filtered(VideoFilter filter, std::span<const std::uint8_t> rgba,
                                  int full_w, int src_x0, int src_w, int src_y0, int src_h,
                                  int dst_w, int dst_h, bool dirty) {
        cached_filter = static_cast<int>(filter);
        if (filter == VideoFilter::Nearest) {
            return blit_nearest(rgba, full_w, src_x0, src_w, src_y0, src_h, dst_w, dst_h);
        }
        if (filter == VideoFilter::Bilinear) {
            return blit_bilinear(rgba, full_w, src_x0, src_w, src_y0, src_h, dst_w, dst_h);
        }
        if (filter_uses_cpu_prescale(filter)) {
            const auto out = filter_proc.apply(filter, rgba, full_w, src_x0, src_w, src_y0, src_h, dirty);
            return blit_bilinear(out.rgba, out.full_w, out.x0, out.w, out.y0, out.h, dst_w, dst_h);
        }

        if (filter == VideoFilter::SharpBilinear) {
            return blit_bilinear(rgba, full_w, src_x0, src_w, src_y0, src_h, dst_w, dst_h);
        }

        blit_bilinear(rgba, full_w, src_x0, src_w, src_y0, src_h, dst_w, dst_h);
        if (!bmp.IsOk() || src_h <= 0 || dst_h <= 0) return bmp;
        wxNativePixelData data(bmp);
        if (!data) return bmp;
        wxNativePixelData::Iterator row_it(data);
        const bool aperture = (filter == VideoFilter::CrtAperture);
        for (int dy = 0; dy < dst_h; ++dy) {
            const float pos = std::fmod((static_cast<float>(dy) + 0.5f) * static_cast<float>(src_h) / static_cast<float>(dst_h), 1.0f) - 0.5f;
            const unsigned row_gain = static_cast<unsigned>(std::clamp((0.36f + 0.80f * std::exp(-pos * pos * 7.5f)) * 256.0f, 0.0f, 290.0f));
            auto px = row_it;
            for (int dx = 0; dx < dst_w; ++dx) {
                unsigned gr = row_gain, gg = row_gain, gb = row_gain;
                if (aperture) {
                    const int triad = dx % 3;
                    if (triad == 0) { gr = (gr * 290u) >> 8; gg = (gg * 228u) >> 8; gb = (gb * 228u) >> 8; }
                    else if (triad == 1) { gr = (gr * 228u) >> 8; gg = (gg * 290u) >> 8; gb = (gb * 228u) >> 8; }
                    else { gr = (gr * 228u) >> 8; gg = (gg * 228u) >> 8; gb = (gb * 290u) >> 8; }
                }
                px.Red()   = static_cast<unsigned char>(std::min(255u, (unsigned(px.Red()) * gr) >> 8));
                px.Green() = static_cast<unsigned char>(std::min(255u, (unsigned(px.Green()) * gg) >> 8));
                px.Blue()  = static_cast<unsigned char>(std::min(255u, (unsigned(px.Blue()) * gb) >> 8));
                ++px;
            }
            row_it.OffsetY(data, 1);
        }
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
            if (auto fn = reinterpret_cast<DwmSetAttrFn>(reinterpret_cast<void*>(GetProcAddress(dwm, "DwmSetWindowAttribute")))) {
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
