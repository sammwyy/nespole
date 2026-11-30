#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

namespace nespole::desktop {

enum class VideoFilter : int {
    Nearest = 0,
    SharpBilinear = 1,
    Bilinear = 2,
    Scanlines = 3,
    CrtAperture = 4,
    NtscComposite = 5,
    Scale2x = 6,
    Scale3x = 7,
    SuperEagle = 8,
    Hq2x = 9,
    Count = 10,
};

inline constexpr int kVideoFilterCount = static_cast<int>(VideoFilter::Count);

inline VideoFilter clamp_video_filter(int v) noexcept {
    return static_cast<VideoFilter>(std::clamp(v, 0, kVideoFilterCount - 1));
}

inline const char* video_filter_name(VideoFilter f) noexcept {
    switch (f) {
    case VideoFilter::Nearest:       return "Nearest-Neighbor (Raw Pixels)";
    case VideoFilter::SharpBilinear: return "Sharp Bilinear (Pixellate)";
    case VideoFilter::Bilinear:      return "Bilinear (Smooth)";
    case VideoFilter::Scanlines:     return "CRT 240p Scanlines";
    case VideoFilter::CrtAperture:   return "CRT Trinitron (Aperture Grille)";
    case VideoFilter::NtscComposite: return "NTSC Composite (YIQ)";
    case VideoFilter::Scale2x:       return "Scale2x / EPX";
    case VideoFilter::Scale3x:       return "Scale3x / AdvMAME3x";
    case VideoFilter::SuperEagle:    return "Super Eagle (2xSaI)";
    case VideoFilter::Hq2x:          return "HQ2x";
    default:                         return "Nearest-Neighbor (Raw Pixels)";
    }
}

inline const char* video_filter_id(VideoFilter f) noexcept {
    switch (f) {
    case VideoFilter::Nearest:       return "nearest";
    case VideoFilter::SharpBilinear: return "sharp-bilinear";
    case VideoFilter::Bilinear:      return "bilinear";
    case VideoFilter::Scanlines:     return "scanlines";
    case VideoFilter::CrtAperture:   return "crt";
    case VideoFilter::NtscComposite: return "ntsc";
    case VideoFilter::Scale2x:       return "scale2x";
    case VideoFilter::Scale3x:       return "scale3x";
    case VideoFilter::SuperEagle:    return "eagle";
    case VideoFilter::Hq2x:          return "hq2x";
    default:                         return "nearest";
    }
}

inline std::optional<VideoFilter> parse_video_filter(std::string_view s) noexcept {
    if (s == "nearest" || s == "pixel" || s == "raw" || s == "none") return VideoFilter::Nearest;
    if (s == "sharp" || s == "sharp-bilinear" || s == "pixellate") return VideoFilter::SharpBilinear;
    if (s == "smooth" || s == "linear" || s == "bilinear") return VideoFilter::Bilinear;
    if (s == "scanline" || s == "scanlines") return VideoFilter::Scanlines;
    if (s == "crt" || s == "trinitron" || s == "aperture") return VideoFilter::CrtAperture;
    if (s == "ntsc" || s == "composite") return VideoFilter::NtscComposite;
    if (s == "scale2x" || s == "epx" || s == "advmame2x") return VideoFilter::Scale2x;
    if (s == "scale3x" || s == "advmame3x") return VideoFilter::Scale3x;
    if (s == "eagle" || s == "supereagle" || s == "2xsai") return VideoFilter::SuperEagle;
    if (s == "hq2x" || s == "hqx") return VideoFilter::Hq2x;
    return std::nullopt;
}

inline bool filter_uses_cpu_prescale(VideoFilter f) noexcept {
    return f == VideoFilter::NtscComposite ||
           f == VideoFilter::Scale2x ||
           f == VideoFilter::Scale3x ||
           f == VideoFilter::SuperEagle ||
           f == VideoFilter::Hq2x;
}

class PixelFilterProcessor {
public:
    struct Output {
        std::span<const std::uint8_t> rgba;
        int full_w{};
        int x0{};
        int w{};
        int y0{};
        int h{};
    };

    Output apply(VideoFilter filter, std::span<const std::uint8_t> src,
                 int full_w, int x0, int w, int y0, int h, bool dirty) {
        if (!filter_uses_cpu_prescale(filter) || w <= 0 || h <= 0 || full_w <= 0) {
            return {src, full_w, x0, w, y0, h};
        }

        int scale_x = 2;
        int scale_y = 2;
        if (filter == VideoFilter::NtscComposite) {
            scale_x = 2;
            scale_y = 1;
        } else if (filter == VideoFilter::Scale3x) {
            scale_x = 3;
            scale_y = 3;
        }

        const int out_w = w * scale_x;
        const int out_h = h * scale_y;
        const std::size_t bytes = static_cast<std::size_t>(out_w) * out_h * 4u;

        if (!dirty && cached_filter_ == filter && cached_x0_ == x0 && cached_y0_ == y0 &&
            cached_w_ == w && cached_h_ == h && buf_.size() == bytes) {
            return {buf_, out_w, 0, out_w, 0, out_h};
        }

        buf_.resize(bytes);
        cached_filter_ = filter;
        cached_x0_ = x0;
        cached_y0_ = y0;
        cached_w_ = w;
        cached_h_ = h;

        switch (filter) {
        case VideoFilter::Scale2x:       run_scale2x(src.data(), full_w, x0, w, y0, h, out_w); break;
        case VideoFilter::Scale3x:       run_scale3x(src.data(), full_w, x0, w, y0, h, out_w); break;
        case VideoFilter::SuperEagle:    run_super_eagle(src.data(), full_w, x0, w, y0, h, out_w); break;
        case VideoFilter::Hq2x:          run_hq2x(src.data(), full_w, x0, w, y0, h, out_w); break;
        case VideoFilter::NtscComposite: run_ntsc(src.data(), full_w, x0, w, y0, h, out_w); break;
        default: break;
        }

        return {buf_, out_w, 0, out_w, 0, out_h};
    }

private:
    static std::uint32_t load_px(const std::uint8_t* base, int stride_px, int x, int y) noexcept {
        std::uint32_t v{};
        std::memcpy(&v, base + (static_cast<std::size_t>(y) * stride_px + x) * 4u, 4);
        return v;
    }

    static void store_px(std::uint8_t* dst, std::uint32_t v) noexcept {
        std::memcpy(dst, &v, 4);
    }

    static std::uint32_t blend2(std::uint32_t a, std::uint32_t b) noexcept {
        const auto* pa = reinterpret_cast<const std::uint8_t*>(&a);
        const auto* pb = reinterpret_cast<const std::uint8_t*>(&b);
        std::uint8_t out[4]{
            static_cast<std::uint8_t>((unsigned(pa[0]) + pb[0] + 1u) >> 1),
            static_cast<std::uint8_t>((unsigned(pa[1]) + pb[1] + 1u) >> 1),
            static_cast<std::uint8_t>((unsigned(pa[2]) + pb[2] + 1u) >> 1),
            255
        };
        std::uint32_t r{};
        std::memcpy(&r, out, 4);
        return r;
    }

    static std::uint32_t blend_w(std::uint32_t c0, unsigned w0,
                                 std::uint32_t c1, unsigned w1,
                                 std::uint32_t c2, unsigned w2, unsigned shift) noexcept {
        const auto* p0 = reinterpret_cast<const std::uint8_t*>(&c0);
        const auto* p1 = reinterpret_cast<const std::uint8_t*>(&c1);
        const auto* p2 = reinterpret_cast<const std::uint8_t*>(&c2);
        const unsigned round = 1u << (shift - 1);
        std::uint8_t out[4]{
            static_cast<std::uint8_t>((p0[0] * w0 + p1[0] * w1 + p2[0] * w2 + round) >> shift),
            static_cast<std::uint8_t>((p0[1] * w0 + p1[1] * w1 + p2[1] * w2 + round) >> shift),
            static_cast<std::uint8_t>((p0[2] * w0 + p1[2] * w1 + p2[2] * w2 + round) >> shift),
            255
        };
        std::uint32_t r{};
        std::memcpy(&r, out, 4);
        return r;
    }

    static bool yuv_diff(std::uint32_t a, std::uint32_t b) noexcept {
        if (a == b) return false;
        const auto* pa = reinterpret_cast<const std::uint8_t*>(&a);
        const auto* pb = reinterpret_cast<const std::uint8_t*>(&b);
        const int dr = int(pa[0]) - int(pb[0]);
        const int dg = int(pa[1]) - int(pb[1]);
        const int db = int(pa[2]) - int(pb[2]);
        const int dy = std::abs(dr * 2 + dg * 4 + db);
        const int du = std::abs(db - dr);
        const int dv = std::abs(dr * 2 - dg * 2 - db);
        return dy > 280 || du > 48 || dv > 72;
    }

    void run_scale2x(const std::uint8_t* src, int full_w, int x0, int w, int y0, int h, int out_w) {
        const int x_max = x0 + w - 1;
        const int y_max = y0 + h - 1;
        for (int y = 0; y < h; ++y) {
            const int sy = y0 + y;
            const int ym = std::max(y0, sy - 1);
            const int yp = std::min(y_max, sy + 1);
            auto* row0 = buf_.data() + static_cast<std::size_t>(y * 2) * out_w * 4u;
            auto* row1 = buf_.data() + static_cast<std::size_t>(y * 2 + 1) * out_w * 4u;
            for (int x = 0; x < w; ++x) {
                const int sx = x0 + x;
                const int xm = std::max(x0, sx - 1);
                const int xp = std::min(x_max, sx + 1);
                const auto B = load_px(src, full_w, sx, ym);
                const auto D = load_px(src, full_w, xm, sy);
                const auto E = load_px(src, full_w, sx, sy);
                const auto F = load_px(src, full_w, xp, sy);
                const auto H = load_px(src, full_w, sx, yp);
                std::uint32_t e0 = E, e1 = E, e2 = E, e3 = E;
                if (B != H && D != F) {
                    e0 = (D == B) ? D : E;
                    e1 = (B == F) ? F : E;
                    e2 = (D == H) ? D : E;
                    e3 = (H == F) ? F : E;
                }
                store_px(row0 + x * 8, e0);
                store_px(row0 + x * 8 + 4, e1);
                store_px(row1 + x * 8, e2);
                store_px(row1 + x * 8 + 4, e3);
            }
        }
    }

    void run_scale3x(const std::uint8_t* src, int full_w, int x0, int w, int y0, int h, int out_w) {
        const int x_max = x0 + w - 1;
        const int y_max = y0 + h - 1;
        for (int y = 0; y < h; ++y) {
            const int sy = y0 + y;
            const int ym = std::max(y0, sy - 1);
            const int yp = std::min(y_max, sy + 1);
            auto* r0 = buf_.data() + static_cast<std::size_t>(y * 3) * out_w * 4u;
            auto* r1 = buf_.data() + static_cast<std::size_t>(y * 3 + 1) * out_w * 4u;
            auto* r2 = buf_.data() + static_cast<std::size_t>(y * 3 + 2) * out_w * 4u;
            for (int x = 0; x < w; ++x) {
                const int sx = x0 + x;
                const int xm = std::max(x0, sx - 1);
                const int xp = std::min(x_max, sx + 1);
                const auto A = load_px(src, full_w, xm, ym);
                const auto B = load_px(src, full_w, sx, ym);
                const auto C = load_px(src, full_w, xp, ym);
                const auto D = load_px(src, full_w, xm, sy);
                const auto E = load_px(src, full_w, sx, sy);
                const auto F = load_px(src, full_w, xp, sy);
                const auto G = load_px(src, full_w, xm, yp);
                const auto H = load_px(src, full_w, sx, yp);
                const auto I = load_px(src, full_w, xp, yp);

                std::uint32_t e0 = E, e1 = E, e2 = E, e3 = E, e4 = E, e5 = E, e6 = E, e7 = E, e8 = E;
                if (B != H && D != F) {
                    e0 = (D == B) ? D : E;
                    e1 = ((D == B && E != C) || (B == F && E != A)) ? B : E;
                    e2 = (B == F) ? F : E;
                    e3 = ((D == B && E != G) || (D == H && E != A)) ? D : E;
                    e5 = ((B == F && E != I) || (H == F && E != C)) ? F : E;
                    e6 = (D == H) ? D : E;
                    e7 = ((D == H && E != I) || (H == F && E != G)) ? H : E;
                    e8 = (H == F) ? F : E;
                }
                const int off = x * 12;
                store_px(r0 + off + 0, e0); store_px(r0 + off + 4, e1); store_px(r0 + off + 8, e2);
                store_px(r1 + off + 0, e3); store_px(r1 + off + 4, e4); store_px(r1 + off + 8, e5);
                store_px(r2 + off + 0, e6); store_px(r2 + off + 4, e7); store_px(r2 + off + 8, e8);
            }
        }
    }

    static int eagle_conc(std::uint32_t c1, std::uint32_t c2, std::uint32_t s1, std::uint32_t s2) noexcept {
        int r = 0;
        if (c1 == s1) ++r; else if (c2 == s1) --r;
        if (c1 == s2) ++r; else if (c2 == s2) --r;
        return r;
    }

    void run_super_eagle(const std::uint8_t* src, int full_w, int x0, int w, int y0, int h, int out_w) {
        const int x_max = x0 + w - 1;
        const int y_max = y0 + h - 1;
        for (int y = 0; y < h; ++y) {
            const int sy = y0 + y;
            const int ym1 = std::max(y0, sy - 1);
            const int yp1 = std::min(y_max, sy + 1);
            const int yp2 = std::min(y_max, sy + 2);
            auto* row0 = buf_.data() + static_cast<std::size_t>(y * 2) * out_w * 4u;
            auto* row1 = buf_.data() + static_cast<std::size_t>(y * 2 + 1) * out_w * 4u;
            for (int x = 0; x < w; ++x) {
                const int sx = x0 + x;
                const int xm1 = std::max(x0, sx - 1);
                const int xp1 = std::min(x_max, sx + 1);
                const int xp2 = std::min(x_max, sx + 2);

                const auto c0 = load_px(src, full_w, xm1, ym1);
                const auto c1 = load_px(src, full_w, sx,  ym1);
                const auto c2 = load_px(src, full_w, xp1, ym1);
                const auto c3 = load_px(src, full_w, xm1, sy);
                const auto c4 = load_px(src, full_w, sx,  sy);
                const auto c5 = load_px(src, full_w, xp1, sy);
                const auto d1 = load_px(src, full_w, xp2, sy);
                const auto c6 = load_px(src, full_w, xm1, yp1);
                const auto c7 = load_px(src, full_w, sx,  yp1);
                const auto c8 = load_px(src, full_w, xp1, yp1);
                const auto d2 = load_px(src, full_w, xp2, yp1);
                const auto d4 = load_px(src, full_w, sx,  yp2);
                const auto d5 = load_px(src, full_w, xp1, yp2);

                std::uint32_t p00 = c4, p10 = c4, p01 = c4, p11 = c4;
                if (c4 == c8 && c5 != c7) {
                    p10 = p01 = c4;
                    p00 = (c3 == c4 || c8 == d5) ? blend_w(c4, 3, c3, 1, 0, 0, 2) : blend2(c4, c5);
                    p11 = (c5 == d2 || c4 == c1) ? blend_w(c4, 3, c5, 1, 0, 0, 2) : blend2(c4, c7);
                } else if (c5 == c7 && c4 != c8) {
                    p10 = c5;
                    p01 = c7;
                    p00 = (c1 == c5 || c3 == c7) ? blend_w(c5, 3, c4, 1, 0, 0, 2) : blend2(c4, c5);
                    p11 = (c8 == d2 || c7 == d4) ? blend_w(c5, 3, c8, 1, 0, 0, 2) : blend2(c7, c8);
                } else if (c4 == c8 && c5 == c7) {
                    if (c4 != c5) {
                        const int r = eagle_conc(c5, c4, c6, d1) + eagle_conc(c5, c4, c2, d4) +
                                      eagle_conc(c5, c4, c3, d5) + eagle_conc(c5, c4, c0, d2);
                        if (r > 0) {
                            p10 = p01 = c5;
                            p00 = p11 = blend2(c4, c5);
                        } else if (r < 0) {
                            p00 = p11 = c4;
                            p10 = p01 = blend2(c4, c5);
                        } else {
                            p00 = p11 = c4;
                            p10 = p01 = c5;
                        }
                    }
                } else {
                    p10 = (c4 == c1 && c4 == c6 && c5 != c2 && c5 != d1) ? blend_w(c4, 3, c5, 1, 0, 0, 2) :
                          (c5 == c2 && c5 == c8 && c4 != c1 && c4 != c0) ? blend_w(c5, 3, c4, 1, 0, 0, 2) :
                          blend2(c4, c5);
                    p01 = (c4 == c3 && c4 == c2 && c7 != c6 && c7 != d4) ? blend_w(c4, 3, c7, 1, 0, 0, 2) :
                          (c7 == c6 && c7 == c8 && c4 != c3 && c4 != c0) ? blend_w(c7, 3, c4, 1, 0, 0, 2) :
                          blend2(c4, c7);
                }

                store_px(row0 + x * 8, p00);
                store_px(row0 + x * 8 + 4, p10);
                store_px(row1 + x * 8, p01);
                store_px(row1 + x * 8 + 4, p11);
            }
        }
    }

    static std::uint32_t hq_quad(std::uint32_t E, std::uint32_t H, std::uint32_t V, std::uint32_t D,
                                 bool dh, bool dv, bool dd, bool cross_diff) noexcept {
        if (!dh && !dv) {
            return dd ? blend_w(E, 6, H, 1, V, 1, 3) : blend_w(E, 2, H, 1, V, 1, 2);
        }
        if (!dh && dv) return blend_w(E, 3, H, 1, 0, 0, 2);
        if (dh && !dv) return blend_w(E, 3, V, 1, 0, 0, 2);
        if (!cross_diff) return blend_w(E, 2, H, 1, V, 1, 2);
        if (!dd) return blend_w(E, 5, D, 3, 0, 0, 3);
        return E;
    }

    void run_hq2x(const std::uint8_t* src, int full_w, int x0, int w, int y0, int h, int out_w) {
        const int x_max = x0 + w - 1;
        const int y_max = y0 + h - 1;
        for (int y = 0; y < h; ++y) {
            const int sy = y0 + y;
            const int ym = std::max(y0, sy - 1);
            const int yp = std::min(y_max, sy + 1);
            auto* row0 = buf_.data() + static_cast<std::size_t>(y * 2) * out_w * 4u;
            auto* row1 = buf_.data() + static_cast<std::size_t>(y * 2 + 1) * out_w * 4u;
            for (int x = 0; x < w; ++x) {
                const int sx = x0 + x;
                const int xm = std::max(x0, sx - 1);
                const int xp = std::min(x_max, sx + 1);

                const auto A = load_px(src, full_w, xm, ym);
                const auto B = load_px(src, full_w, sx, ym);
                const auto C = load_px(src, full_w, xp, ym);
                const auto D = load_px(src, full_w, xm, sy);
                const auto E = load_px(src, full_w, sx, sy);
                const auto F = load_px(src, full_w, xp, sy);
                const auto G = load_px(src, full_w, xm, yp);
                const auto H = load_px(src, full_w, sx, yp);
                const auto I = load_px(src, full_w, xp, yp);

                const bool dA = yuv_diff(E, A), dB = yuv_diff(E, B), dC = yuv_diff(E, C);
                const bool dD = yuv_diff(E, D), dF = yuv_diff(E, F);
                const bool dG = yuv_diff(E, G), dH = yuv_diff(E, H), dI = yuv_diff(E, I);

                const auto q0 = hq_quad(E, D, B, A, dD, dB, dA, yuv_diff(D, B));
                const auto q1 = hq_quad(E, F, B, C, dF, dB, dC, yuv_diff(F, B));
                const auto q2 = hq_quad(E, D, H, G, dD, dH, dG, yuv_diff(D, H));
                const auto q3 = hq_quad(E, F, H, I, dF, dH, dI, yuv_diff(F, H));

                store_px(row0 + x * 8, q0);
                store_px(row0 + x * 8 + 4, q1);
                store_px(row1 + x * 8, q2);
                store_px(row1 + x * 8 + 4, q3);
            }
        }
    }

    void run_ntsc(const std::uint8_t* src, int full_w, int x0, int w, int y0, int h, int out_w) {
        static constexpr std::array<float, 6> cos_tbl{1.0f, 0.5f, -0.5f, -1.0f, -0.5f, 0.5f};
        static constexpr std::array<float, 6> sin_tbl{0.0f, 0.8660254f, 0.8660254f, 0.0f, -0.8660254f, -0.8660254f};

        const int sig_len = out_w + 16;
        if (static_cast<int>(ntsc_sig_.size()) < sig_len) {
            ntsc_sig_.resize(static_cast<std::size_t>(sig_len));
            ntsc_y_.resize(static_cast<std::size_t>(sig_len));
            ntsc_i_.resize(static_cast<std::size_t>(sig_len));
            ntsc_q_.resize(static_cast<std::size_t>(sig_len));
        }

        const int x_max = x0 + w - 1;
        for (int y = 0; y < h; ++y) {
            const int sy = y0 + y;
            const auto* srow = src + static_cast<std::size_t>(sy) * full_w * 4u;
            const int line_phase = (sy * 2) % 6;

            for (int i = -8; i < out_w + 8; ++i) {
                const int sx = std::clamp(x0 + (i >> 1), x0, x_max);
                const auto* p = srow + sx * 4;
                const float r = p[0] * (1.0f / 255.0f);
                const float g = p[1] * (1.0f / 255.0f);
                const float b = p[2] * (1.0f / 255.0f);
                const float Y = 0.299f * r + 0.587f * g + 0.114f * b;
                const float I = 0.5959f * r - 0.2746f * g - 0.3213f * b;
                const float Q = 0.2115f * r - 0.5227f * g + 0.3112f * b;
                const unsigned ph = static_cast<unsigned>((i + 600 + line_phase) % 6);
                const float comp = Y + 0.72f * (I * cos_tbl[ph] + Q * sin_tbl[ph]);
                const std::size_t idx = static_cast<std::size_t>(i + 8);
                ntsc_sig_[idx] = comp;
                ntsc_i_[idx] = comp * cos_tbl[ph] * 2.0f;
                ntsc_q_[idx] = comp * sin_tbl[ph] * 2.0f;
            }

            auto* drow = buf_.data() + static_cast<std::size_t>(y) * out_w * 4u;
            for (int x = 0; x < out_w; ++x) {
                const int c = x + 8;
                const float Y = 0.12f * ntsc_sig_[c - 2] + 0.22f * ntsc_sig_[c - 1] +
                                0.32f * ntsc_sig_[c] +
                                0.22f * ntsc_sig_[c + 1] + 0.12f * ntsc_sig_[c + 2];
                float I = 0.0f;
                float Q = 0.0f;
                for (int k = -3; k <= 3; ++k) {
                    I += ntsc_i_[c + k];
                    Q += ntsc_q_[c + k];
                }
                I *= (1.0f / 7.0f) * (1.0f / 0.72f) * 0.92f;
                Q *= (1.0f / 7.0f) * (1.0f / 0.72f) * 0.92f;

                const float rf = std::clamp((Y + 0.956f * I + 0.619f * Q) * 255.0f, 0.0f, 255.0f);
                const float gf = std::clamp((Y - 0.272f * I - 0.647f * Q) * 255.0f, 0.0f, 255.0f);
                const float bf = std::clamp((Y - 1.106f * I + 1.703f * Q) * 255.0f, 0.0f, 255.0f);
                drow[x * 4 + 0] = static_cast<std::uint8_t>(rf + 0.5f);
                drow[x * 4 + 1] = static_cast<std::uint8_t>(gf + 0.5f);
                drow[x * 4 + 2] = static_cast<std::uint8_t>(bf + 0.5f);
                drow[x * 4 + 3] = 255;
            }
        }
    }

    std::vector<std::uint8_t> buf_;
    std::vector<float> ntsc_sig_, ntsc_y_, ntsc_i_, ntsc_q_;
    VideoFilter cached_filter_{VideoFilter::Nearest};
    int cached_x0_{-1}, cached_y0_{-1}, cached_w_{}, cached_h_{};
};

}
