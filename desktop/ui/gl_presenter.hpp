#pragma once

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <GL/gl.h>
#elif defined(__EMSCRIPTEN__)
#include <GLES2/gl2.h>
#elif defined(__APPLE__)
#ifndef GL_SILENCE_DEPRECATION
#define GL_SILENCE_DEPRECATION
#endif
#include <OpenGL/gl.h>
#else
#include <GL/gl.h>
#include <dlfcn.h>
#endif

#include "ui/video_filters.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>
#include <string_view>
#include <vector>

#ifndef GL_CLAMP_TO_EDGE
#define GL_CLAMP_TO_EDGE 0x812F
#endif
#ifndef GL_ARRAY_BUFFER
#define GL_ARRAY_BUFFER 0x8892
#endif
#ifndef GL_STREAM_DRAW
#define GL_STREAM_DRAW 0x88E0
#endif
#ifndef GL_FRAGMENT_SHADER
#define GL_FRAGMENT_SHADER 0x8B30
#endif
#ifndef GL_VERTEX_SHADER
#define GL_VERTEX_SHADER 0x8B31
#endif
#ifndef GL_COMPILE_STATUS
#define GL_COMPILE_STATUS 0x8B81
#endif
#ifndef GL_LINK_STATUS
#define GL_LINK_STATUS 0x8B82
#endif
#ifndef GL_TEXTURE0
#define GL_TEXTURE0 0x84C0
#endif

#ifndef APIENTRYP
#ifdef APIENTRY
#define APIENTRYP APIENTRY *
#else
#define APIENTRYP *
#endif
#endif

namespace nespole::desktop::gl {

using GLcharCompat = char;
using GLsizeiptrCompat = std::ptrdiff_t;

struct GlProcs {
    using PFNGLCREATESHADER = GLuint(APIENTRYP)(GLenum);
    using PFNGLSHADERSOURCE = void(APIENTRYP)(GLuint, GLsizei, const GLcharCompat* const*, const GLint*);
    using PFNGLCOMPILESHADER = void(APIENTRYP)(GLuint);
    using PFNGLGETSHADERIV = void(APIENTRYP)(GLuint, GLenum, GLint*);
    using PFNGLDELETESHADER = void(APIENTRYP)(GLuint);
    using PFNGLCREATEPROGRAM = GLuint(APIENTRYP)();
    using PFNGLATTACHSHADER = void(APIENTRYP)(GLuint, GLuint);
    using PFNGLLINKPROGRAM = void(APIENTRYP)(GLuint);
    using PFNGLGETPROGRAMIV = void(APIENTRYP)(GLuint, GLenum, GLint*);
    using PFNGLUSEPROGRAM = void(APIENTRYP)(GLuint);
    using PFNGLDELETEPROGRAM = void(APIENTRYP)(GLuint);
    using PFNGLGETATTRIBLOCATION = GLint(APIENTRYP)(GLuint, const GLcharCompat*);
    using PFNGLGETUNIFORMLOCATION = GLint(APIENTRYP)(GLuint, const GLcharCompat*);
    using PFNGLUNIFORM1I = void(APIENTRYP)(GLint, GLint);
    using PFNGLUNIFORM2F = void(APIENTRYP)(GLint, GLfloat, GLfloat);
    using PFNGLGENBUFFERS = void(APIENTRYP)(GLsizei, GLuint*);
    using PFNGLDELETEBUFFERS = void(APIENTRYP)(GLsizei, const GLuint*);
    using PFNGLBINDBUFFER = void(APIENTRYP)(GLenum, GLuint);
    using PFNGLBUFFERDATA = void(APIENTRYP)(GLenum, GLsizeiptrCompat, const void*, GLenum);
    using PFNGLENABLEVERTEXATTRIBARRAY = void(APIENTRYP)(GLuint);
    using PFNGLVERTEXATTRIBPOINTER = void(APIENTRYP)(GLuint, GLint, GLenum, GLboolean, GLsizei, const void*);
    using PFNGLACTIVETEXTURE = void(APIENTRYP)(GLenum);

    PFNGLCREATESHADER CreateShader{};
    PFNGLSHADERSOURCE ShaderSource{};
    PFNGLCOMPILESHADER CompileShader{};
    PFNGLGETSHADERIV GetShaderiv{};
    PFNGLDELETESHADER DeleteShader{};
    PFNGLCREATEPROGRAM CreateProgram{};
    PFNGLATTACHSHADER AttachShader{};
    PFNGLLINKPROGRAM LinkProgram{};
    PFNGLGETPROGRAMIV GetProgramiv{};
    PFNGLUSEPROGRAM UseProgram{};
    PFNGLDELETEPROGRAM DeleteProgram{};
    PFNGLGETATTRIBLOCATION GetAttribLocation{};
    PFNGLGETUNIFORMLOCATION GetUniformLocation{};
    PFNGLUNIFORM1I Uniform1i{};
    PFNGLUNIFORM2F Uniform2f{};
    PFNGLGENBUFFERS GenBuffers{};
    PFNGLDELETEBUFFERS DeleteBuffers{};
    PFNGLBINDBUFFER BindBuffer{};
    PFNGLBUFFERDATA BufferData{};
    PFNGLENABLEVERTEXATTRIBARRAY EnableVertexAttribArray{};
    PFNGLVERTEXATTRIBPOINTER VertexAttribPointer{};
    PFNGLACTIVETEXTURE ActiveTexture{};

    static void* raw_proc(const char* name) {
#if defined(_WIN32)
        void* p = reinterpret_cast<void*>(wglGetProcAddress(name));
        const auto v = reinterpret_cast<std::uintptr_t>(p);
        if (v == 0 || v == 1 || v == 2 || v == 3 || v == static_cast<std::uintptr_t>(-1)) {
            if (HMODULE ogl = GetModuleHandleW(L"opengl32.dll")) {
                p = reinterpret_cast<void*>(GetProcAddress(ogl, name));
            } else {
                p = nullptr;
            }
        }
        return p;
#elif defined(__EMSCRIPTEN__) || defined(__APPLE__)
        (void)name;
        return nullptr;
#else
        using GetCurFn = void* (*)();
        using GetProcFn = void* (*)(const char*);
        if (auto egl_cur = reinterpret_cast<GetCurFn>(dlsym(RTLD_DEFAULT, "eglGetCurrentContext"))) {
            if (egl_cur() != nullptr) {
                if (auto egl_gpa = reinterpret_cast<GetProcFn>(dlsym(RTLD_DEFAULT, "eglGetProcAddress"))) {
                    if (void* p = egl_gpa(name)) return p;
                }
            }
        }
        if (auto glx_gpa = reinterpret_cast<GetProcFn>(dlsym(RTLD_DEFAULT, "glXGetProcAddressARB"))) {
            if (void* p = glx_gpa(name)) return p;
        }
        if (auto glx_gpa2 = reinterpret_cast<GetProcFn>(dlsym(RTLD_DEFAULT, "glXGetProcAddress"))) {
            if (void* p = glx_gpa2(name)) return p;
        }
        return dlsym(RTLD_DEFAULT, name);
#endif
    }

    template <typename Fn>
    static void load_fn(Fn& out, const char* name) {
        out = reinterpret_cast<Fn>(raw_proc(name));
    }

    bool load() {
#if defined(__EMSCRIPTEN__)
        CreateShader = &glCreateShader;
        ShaderSource = &glShaderSource;
        CompileShader = &glCompileShader;
        GetShaderiv = &glGetShaderiv;
        DeleteShader = &glDeleteShader;
        CreateProgram = &glCreateProgram;
        AttachShader = &glAttachShader;
        LinkProgram = &glLinkProgram;
        GetProgramiv = &glGetProgramiv;
        UseProgram = &glUseProgram;
        DeleteProgram = &glDeleteProgram;
        GetAttribLocation = &glGetAttribLocation;
        GetUniformLocation = &glGetUniformLocation;
        Uniform1i = &glUniform1i;
        Uniform2f = &glUniform2f;
        GenBuffers = &glGenBuffers;
        DeleteBuffers = &glDeleteBuffers;
        BindBuffer = &glBindBuffer;
        BufferData = &glBufferData;
        EnableVertexAttribArray = &glEnableVertexAttribArray;
        VertexAttribPointer = &glVertexAttribPointer;
        ActiveTexture = &glActiveTexture;
        return true;
#else
        load_fn(CreateShader, "glCreateShader");
        load_fn(ShaderSource, "glShaderSource");
        load_fn(CompileShader, "glCompileShader");
        load_fn(GetShaderiv, "glGetShaderiv");
        load_fn(DeleteShader, "glDeleteShader");
        load_fn(CreateProgram, "glCreateProgram");
        load_fn(AttachShader, "glAttachShader");
        load_fn(LinkProgram, "glLinkProgram");
        load_fn(GetProgramiv, "glGetProgramiv");
        load_fn(UseProgram, "glUseProgram");
        load_fn(DeleteProgram, "glDeleteProgram");
        load_fn(GetAttribLocation, "glGetAttribLocation");
        load_fn(GetUniformLocation, "glGetUniformLocation");
        load_fn(Uniform1i, "glUniform1i");
        load_fn(Uniform2f, "glUniform2f");
        load_fn(GenBuffers, "glGenBuffers");
        load_fn(DeleteBuffers, "glDeleteBuffers");
        load_fn(BindBuffer, "glBindBuffer");
        load_fn(BufferData, "glBufferData");
        load_fn(EnableVertexAttribArray, "glEnableVertexAttribArray");
        load_fn(VertexAttribPointer, "glVertexAttribPointer");
        load_fn(ActiveTexture, "glActiveTexture");
        return CreateShader && ShaderSource && CompileShader && GetShaderiv &&
               CreateProgram && AttachShader && LinkProgram && GetProgramiv &&
               UseProgram && GetAttribLocation && GetUniformLocation &&
               Uniform1i && Uniform2f && GenBuffers && BindBuffer && BufferData &&
               EnableVertexAttribArray && VertexAttribPointer;
#endif
    }
};

inline bool set_gl_swap_interval(int interval) {
#if defined(_WIN32)
    using WglSwapIntervalFn = BOOL(WINAPI*)(int);
    auto fn = reinterpret_cast<WglSwapIntervalFn>(GlProcs::raw_proc("wglSwapIntervalEXT"));
    return fn && fn(interval) != FALSE;
#elif !defined(__EMSCRIPTEN__) && !defined(__APPLE__)
    using EglGetDisplayFn = void* (*)();
    using EglGetCurCtxFn = void* (*)();
    using EglSwapIntervalFn = int (*)(void*, int);
    auto egl_ctx = reinterpret_cast<EglGetCurCtxFn>(dlsym(RTLD_DEFAULT, "eglGetCurrentContext"));
    auto egl_dpy = reinterpret_cast<EglGetDisplayFn>(dlsym(RTLD_DEFAULT, "eglGetCurrentDisplay"));
    auto egl_swp = reinterpret_cast<EglSwapIntervalFn>(dlsym(RTLD_DEFAULT, "eglSwapInterval"));
    if (egl_ctx && egl_dpy && egl_swp && egl_ctx() != nullptr) {
        if (void* dpy = egl_dpy()) {
            return egl_swp(dpy, interval) != 0;
        }
    }
    using GlxGetDisplayFn = void* (*)();
    using GlxGetDrawableFn = unsigned long (*)();
    using GlxSwapExtFn = void (*)(void*, unsigned long, int);
    using GlxSwapMesaFn = int (*)(unsigned int);
    auto glx_dpy = reinterpret_cast<GlxGetDisplayFn>(dlsym(RTLD_DEFAULT, "glXGetCurrentDisplay"));
    auto glx_drw = reinterpret_cast<GlxGetDrawableFn>(dlsym(RTLD_DEFAULT, "glXGetCurrentDrawable"));
    if (glx_dpy && glx_drw) {
        void* dpy = glx_dpy();
        unsigned long drw = glx_drw();
        if (dpy && drw) {
            if (auto ext = reinterpret_cast<GlxSwapExtFn>(GlProcs::raw_proc("glXSwapIntervalEXT"))) {
                ext(dpy, drw, interval);
                return true;
            }
        }
    }
    if (auto mesa = reinterpret_cast<GlxSwapMesaFn>(GlProcs::raw_proc("glXSwapIntervalMESA"))) {
        return mesa(static_cast<unsigned int>(std::max(0, interval))) == 0;
    }
    return false;
#else
    (void)interval;
    return false;
#endif
}

inline constexpr std::array<std::uint64_t, 95> kFont8x8 = {
    0x0000000000000000ULL, 0x0018180018183C18ULL, 0x0000000000246666ULL, 0x0036367F367F3636ULL, 0x00187C603C067C18ULL,
    0x00666C30180C3666ULL, 0x0076DC6876386C38ULL, 0x0000000000181818ULL, 0x000C18303030180CULL, 0x0030180C0C0C1830ULL,
    0x0000663CFF3C6600ULL, 0x000018187E181800ULL, 0x0030181800000000ULL, 0x000000007E000000ULL, 0x0000181800000000ULL,
    0x006030180C060300ULL, 0x003C66666E76663CULL, 0x007E181818183818ULL, 0x007E60300C06663CULL, 0x003C66061C06663CULL,
    0x000C0C7E6C3C1C0CULL, 0x003C6606067C607EULL, 0x003C66667C60663CULL, 0x001818180C06667EULL, 0x003C66663C66663CULL,
    0x003C66063E66663CULL, 0x0000181800181800ULL, 0x0030181800181800ULL, 0x000C18306030180CULL, 0x0000007E007E0000ULL,
    0x0030180C060C1830ULL, 0x00181800180C663CULL, 0x003C606E6E6E663CULL, 0x0066667E66663C18ULL, 0x007C66667C66667CULL,
    0x003C66606060663CULL, 0x00786C6666666C78ULL, 0x007E60607860607EULL, 0x006060607860607EULL, 0x003E66666E60663CULL,
    0x006666667E666666ULL, 0x003C18181818183CULL, 0x00386C0C0C0C0C1EULL, 0x00666C7870786C66ULL, 0x007E606060606060ULL,
    0x006363636B7F7763ULL, 0x0066666E7E766666ULL, 0x003C66666666663CULL, 0x0060607C6666667CULL, 0x00367C666666663CULL,
    0x00666C787C66667CULL, 0x003C66063C60663CULL, 0x001818181818187EULL, 0x003C666666666666ULL, 0x00183C6666666666ULL,
    0x0063777F6B636363ULL, 0x0066663C183C6666ULL, 0x001818183C666666ULL, 0x007E6030180C067EULL, 0x003C30303030303CULL,
    0x00060C1830604000ULL, 0x003C0C0C0C0C0C3CULL, 0x0000000000663C18ULL, 0x00FF000000000000ULL, 0x00000000000C1830ULL,
    0x003E663E063C0000ULL, 0x007C66667C606060ULL, 0x003C6660663C0000ULL, 0x003E66663E060606ULL, 0x003C607E663C0000ULL,
    0x0030307C30361C00ULL, 0x3C063E66663E0000ULL, 0x006666667C606060ULL, 0x003C181818001800ULL, 0x386C0C0C0C000C00ULL,
    0x00666C786C666060ULL, 0x003C181818181838ULL, 0x00636B7F7F6B0000ULL, 0x006666667C660000ULL, 0x003C6666663C0000ULL,
    0x60607C66667C0000ULL, 0x06063E66663E0000ULL, 0x00606060766C0000ULL, 0x007C063C603E0000ULL, 0x001C3630307C3010ULL,
    0x003E666666660000ULL, 0x00183C6666660000ULL, 0x00367F7F6B630000ULL, 0x00663C183C660000ULL, 0x3C063E6666660000ULL,
    0x007E30180C7E0000ULL, 0x000E18187018180EULL, 0x0018181818181818ULL, 0x007018180E181870ULL, 0x00000000003A6C00ULL,
};

struct Vertex2D {
    float x, y;
    float u, v;
    std::uint8_t r, g, b, a;
};

struct SceneParams {
    int logical_w{};
    int logical_h{};
    int physical_w{};
    int physical_h{};

    std::span<const std::uint8_t> framebuffer;
    int fb_width{};
    int fb_height{};
    bool fb_dirty{true};
    bool is_snes{};
    int crop_h{};
    int crop_v{};
    int aspect_mode{};
    int window_scale{};
    bool integer_scale{true};
    bool smooth_filter{};
    int video_filter{};

    bool show_hud{};
    std::string_view hud_line0;
    std::string_view hud_line1;
    std::string_view hud_line2;

    int input_overlay_mode{};
    int input_overlay_corner{};
    std::array<std::uint16_t, 2> pad_mask{};

    bool show_toast{};
    std::span<const std::uint8_t> toast_rgba;
    int toast_w{};
    int toast_h{};
    std::uint64_t toast_seq{};
};

struct ViewportBox {
    int x{}, y{}, w{}, h{};
};

class Presenter {
public:
    bool init() {
        if (initialized_) return valid_;
        initialized_ = true;

        has_shaders_ = procs_.load() && build_shader_program();
        build_atlas_texture();
        glGenTextures(1, &game_tex_);
        glGenTextures(1, &toast_tex_);
        valid_ = (atlas_tex_ != 0 && game_tex_ != 0);
        return valid_;
    }

    void shutdown() {
        if (!initialized_) return;
        if (game_tex_) { glDeleteTextures(1, &game_tex_); game_tex_ = 0; }
        if (atlas_tex_) { glDeleteTextures(1, &atlas_tex_); atlas_tex_ = 0; }
        if (toast_tex_) { glDeleteTextures(1, &toast_tex_); toast_tex_ = 0; }
        if (has_shaders_) {
            if (vbo_ && procs_.DeleteBuffers) { procs_.DeleteBuffers(1, &vbo_); vbo_ = 0; }
            if (program_ && procs_.DeleteProgram) { procs_.DeleteProgram(program_); program_ = 0; }
        }
        initialized_ = false;
        valid_ = false;
        has_shaders_ = false;
        tex_w_ = tex_h_ = 0;
        cached_toast_seq_ = 0;
        swap_interval_ = -999;
    }

    void set_vsync(bool enabled) {
        const int want = enabled ? 1 : 0;
        if (swap_interval_ == want) return;
        set_gl_swap_interval(want);
        swap_interval_ = want;
    }

    ViewportBox render(const SceneParams& sc) {
        ViewportBox vp_out{0, 0, std::max(1, sc.logical_w), std::max(1, sc.logical_h)};
        if (!valid_ && !init()) return vp_out;
        if (sc.logical_w <= 0 || sc.logical_h <= 0 || sc.physical_w <= 0 || sc.physical_h <= 0)
            return vp_out;

        glViewport(0, 0, sc.physical_w, sc.physical_h);
        glDisable(GL_DEPTH_TEST);
        glDisable(GL_CULL_FACE);
        glEnable(GL_BLEND);
        glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
        glClearColor(0.f, 0.f, 0.f, 1.f);
        glClear(GL_COLOR_BUFFER_BIT);

        if (sc.framebuffer.empty() || sc.fb_width <= 0 || sc.fb_height <= 0) {
            return vp_out;
        }

        const int full_w = sc.fb_width;
        const int full_h = sc.fb_height;
        const int crop_v = std::clamp(sc.crop_v, 0, 16);
        const int crop_h = std::clamp(sc.crop_h, 0, 16);
        const int src_w = std::max(1, full_w - crop_h * 2);
        const int src_h = std::max(1, full_h - crop_v * 2);

        int draw_w = sc.logical_w;
        int draw_h = sc.logical_h;
        if (sc.aspect_mode != 3) {
            const double base_w = (sc.is_snes && full_w == 512) ? (src_w / 2.0) : static_cast<double>(src_w);
            double par = 1.0;
            if (sc.aspect_mode == 0) par = 8.0 / 7.0;
            else if (sc.aspect_mode == 1) par = (4.0 / 3.0) * (static_cast<double>(src_h) / base_w);
            const double logical_w = base_w * par;
            double factor = std::max(0.05, std::min(sc.logical_w / logical_w, sc.logical_h / static_cast<double>(src_h)));
            if (sc.window_scale > 0) factor = std::min(factor, static_cast<double>(sc.window_scale));
            if (sc.integer_scale && factor >= 1.0) factor = std::floor(factor);
            draw_w = std::max(1, static_cast<int>(std::round(logical_w * factor)));
            draw_h = std::max(1, static_cast<int>(std::round(src_h * factor)));
        }
        const int draw_x = (sc.logical_w - draw_w) / 2;
        const int draw_y = (sc.logical_h - draw_h) / 2;
        vp_out = {draw_x, draw_y, draw_w, draw_h};

        begin_2d_pass(static_cast<float>(sc.logical_w), static_cast<float>(sc.logical_h));

        if (sc.framebuffer.size() >= static_cast<std::size_t>(full_w) * full_h * 4u) {
            const VideoFilter vf = clamp_video_filter(sc.video_filter);
            const auto proc = filter_proc_.apply(vf, sc.framebuffer, full_w, crop_h, src_w, crop_v, src_h, sc.fb_dirty);

            bind_tex0(game_tex_);
            const bool use_linear = (vf == VideoFilter::Bilinear ||
                                     vf == VideoFilter::SharpBilinear ||
                                     vf == VideoFilter::Scanlines ||
                                     vf == VideoFilter::CrtAperture ||
                                     vf == VideoFilter::NtscComposite ||
                                     filter_uses_cpu_prescale(vf));
            const GLint filter = use_linear ? GL_LINEAR : GL_NEAREST;
            const bool upload_dirty = sc.fb_dirty || cached_vf_ != vf ||
                                      cached_crop_h_ != crop_h || cached_crop_v_ != crop_v;
            cached_vf_ = vf;
            cached_crop_h_ = crop_h;
            cached_crop_v_ = crop_v;

            const int upload_h = filter_uses_cpu_prescale(vf) ? proc.h : full_h;
            if (tex_w_ != proc.full_w || tex_h_ != upload_h) {
                tex_w_ = proc.full_w;
                tex_h_ = upload_h;
                tex_smooth_ = use_linear;
                glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
                glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
                glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
                glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, filter);
                glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, filter);
                glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, tex_w_, tex_h_, 0,
                             GL_RGBA, GL_UNSIGNED_BYTE, proc.rgba.data());
            } else {
                if (tex_smooth_ != use_linear) {
                    tex_smooth_ = use_linear;
                    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, filter);
                    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, filter);
                }
                if (upload_dirty) {
                    glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
                    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, tex_w_, tex_h_,
                                    GL_RGBA, GL_UNSIGNED_BYTE, proc.rgba.data());
                }
            }

            const float u0 = static_cast<float>(proc.x0) / static_cast<float>(tex_w_);
            const float u1 = static_cast<float>(proc.x0 + proc.w) / static_cast<float>(tex_w_);
            const float v0 = static_cast<float>(proc.y0) / static_cast<float>(tex_h_);
            const float v1 = static_cast<float>(proc.y0 + proc.h) / static_cast<float>(tex_h_);

            int shader_mode = 0;
            if (vf == VideoFilter::SharpBilinear ||
                vf == VideoFilter::Scale2x ||
                vf == VideoFilter::Scale3x ||
                vf == VideoFilter::SuperEagle ||
                vf == VideoFilter::Hq2x) {
                shader_mode = 1;
            } else if (vf == VideoFilter::Scanlines) {
                shader_mode = 2;
            } else if (vf == VideoFilter::CrtAperture) {
                shader_mode = 3;
            }

            const float dpi_x = sc.logical_w > 0 ? static_cast<float>(sc.physical_w) / static_cast<float>(sc.logical_w) : 1.0f;
            const float dpi_y = sc.logical_h > 0 ? static_cast<float>(sc.physical_h) / static_cast<float>(sc.logical_h) : 1.0f;
            set_shader_filter(shader_mode,
                              static_cast<float>(tex_w_), static_cast<float>(tex_h_),
                              static_cast<float>(draw_w) * dpi_x, static_cast<float>(draw_h) * dpi_y,
                              static_cast<float>(tex_h_));

            verts_.clear();
            push_quad(static_cast<float>(draw_x), static_cast<float>(draw_y),
                      static_cast<float>(draw_w), static_cast<float>(draw_h),
                      u0, v0, u1, v1, 255, 255, 255, 255);
            flush_batch();
            set_shader_filter(0, 1.f, 1.f, 1.f, 1.f, 240.f);
        }

        verts_.clear();
        if (sc.show_hud) {
            append_hud_geometry(sc);
        }
        if (sc.input_overlay_mode > 0) {
            append_controller_geometry(sc);
        }
        if (!verts_.empty()) {
            bind_tex0(atlas_tex_);
            flush_batch();
        }

        if (sc.show_toast && !sc.toast_rgba.empty() && sc.toast_w > 0 && sc.toast_h > 0 &&
            sc.toast_rgba.size() >= static_cast<std::size_t>(sc.toast_w) * sc.toast_h * 4u) {
            bind_tex0(toast_tex_);
            if (cached_toast_seq_ != sc.toast_seq || toast_tex_w_ != sc.toast_w || toast_tex_h_ != sc.toast_h) {
                cached_toast_seq_ = sc.toast_seq;
                toast_tex_w_ = sc.toast_w;
                toast_tex_h_ = sc.toast_h;
                glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
                glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
                glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
                glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
                glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
                glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, sc.toast_w, sc.toast_h, 0,
                             GL_RGBA, GL_UNSIGNED_BYTE, sc.toast_rgba.data());
            }
            verts_.clear();
            push_quad(12.f, static_cast<float>(sc.logical_h - sc.toast_h - 12),
                      static_cast<float>(sc.toast_w), static_cast<float>(sc.toast_h),
                      0.f, 0.f, 1.f, 1.f, 255, 255, 255, 255);
            flush_batch();
        }

        end_2d_pass();
        return vp_out;
    }

private:
    static constexpr int kAtlasW = 128;
    static constexpr int kAtlasH = 64;

    void bind_tex0(GLuint tex) {
        if (procs_.ActiveTexture) procs_.ActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, tex);
    }

    bool build_shader_program() {
        static constexpr const char* kVertSrc =
            "#ifdef GL_ES\n"
            "precision highp float;\n"
            "#endif\n"
            "attribute vec2 a_pos;\n"
            "attribute vec2 a_uv;\n"
            "attribute vec4 a_col;\n"
            "uniform vec2 u_view;\n"
            "varying vec2 v_uv;\n"
            "varying vec4 v_col;\n"
            "void main() {\n"
            "    vec2 ndc = vec2((a_pos.x / u_view.x) * 2.0 - 1.0, 1.0 - (a_pos.y / u_view.y) * 2.0);\n"
            "    gl_Position = vec4(ndc, 0.0, 1.0);\n"
            "    v_uv = a_uv;\n"
            "    v_col = a_col;\n"
            "}\n";

        static constexpr const char* kFragSrc =
            "#ifdef GL_ES\n"
            "precision highp float;\n"
            "#endif\n"
            "uniform sampler2D u_tex;\n"
            "uniform int u_mode;\n"
            "uniform vec2 u_tex_size;\n"
            "uniform vec2 u_dst_size;\n"
            "uniform vec2 u_scan_info;\n"
            "varying vec2 v_uv;\n"
            "varying vec4 v_col;\n"
            "vec4 sample_sharp(vec2 uv) {\n"
            "    vec2 scale = max(u_dst_size / max(u_tex_size, vec2(1.0)), vec2(1.0));\n"
            "    vec2 texel = uv * u_tex_size;\n"
            "    vec2 fl = floor(texel + 0.5);\n"
            "    vec2 fr = (texel - fl) * scale;\n"
            "    vec2 sharp = fl + clamp(fr, -0.5, 0.5);\n"
            "    return texture2D(u_tex, sharp / u_tex_size);\n"
            "}\n"
            "void main() {\n"
            "    if (u_mode == 0) {\n"
            "        gl_FragColor = texture2D(u_tex, v_uv) * v_col;\n"
            "        return;\n"
            "    }\n"
            "    if (u_mode == 1) {\n"
            "        gl_FragColor = sample_sharp(v_uv) * v_col;\n"
            "        return;\n"
            "    }\n"
            "    vec2 uv = v_uv;\n"
            "    if (u_mode == 3) {\n"
            "        vec2 cc = uv * 2.0 - 1.0;\n"
            "        vec2 warp = cc * (1.0 + dot(cc.yx, cc.yx) * vec2(0.022, 0.03));\n"
            "        uv = warp * 0.5 + 0.5;\n"
            "        if (uv.x < 0.0 || uv.x > 1.0 || uv.y < 0.0 || uv.y > 1.0) {\n"
            "            gl_FragColor = vec4(0.0, 0.0, 0.0, 1.0);\n"
            "            return;\n"
            "        }\n"
            "    }\n"
            "    vec4 base = sample_sharp(uv);\n"
            "    float luma = dot(base.rgb, vec3(0.299, 0.587, 0.114));\n"
            "    float row_pos = fract(uv.y * u_scan_info.x) - 0.5;\n"
            "    float beam = exp(-row_pos * row_pos * mix(10.5, 4.2, luma));\n"
            "    vec3 col = base.rgb * mix(0.32, 1.16, beam);\n"
            "    if (u_mode == 3) {\n"
            "        float triad = mod(gl_FragCoord.x, 3.0);\n"
            "        vec3 mask = triad < 1.0 ? vec3(1.16, 0.88, 0.88) :\n"
            "                    triad < 2.0 ? vec3(0.88, 1.16, 0.88) :\n"
            "                                  vec3(0.88, 0.88, 1.16);\n"
            "        vec2 d = uv * (1.0 - uv.yx);\n"
            "        float vig = pow(clamp(d.x * d.y * 18.0, 0.0, 1.0), 0.14);\n"
            "        col *= mask * vig;\n"
            "    }\n"
            "    gl_FragColor = vec4(clamp(col, 0.0, 1.0), base.a) * v_col;\n"
            "}\n";

        auto compile = [&](GLenum type, const char* src) -> GLuint {
            GLuint s = procs_.CreateShader(type);
            if (!s) return 0;
            procs_.ShaderSource(s, 1, &src, nullptr);
            procs_.CompileShader(s);
            GLint ok = 0;
            procs_.GetShaderiv(s, GL_COMPILE_STATUS, &ok);
            if (!ok) {
                if (procs_.DeleteShader) procs_.DeleteShader(s);
                return 0;
            }
            return s;
        };

        const GLuint vs = compile(GL_VERTEX_SHADER, kVertSrc);
        const GLuint fs = compile(GL_FRAGMENT_SHADER, kFragSrc);
        if (!vs || !fs) {
            if (vs && procs_.DeleteShader) procs_.DeleteShader(vs);
            if (fs && procs_.DeleteShader) procs_.DeleteShader(fs);
            return false;
        }

        program_ = procs_.CreateProgram();
        procs_.AttachShader(program_, vs);
        procs_.AttachShader(program_, fs);
        procs_.LinkProgram(program_);
        if (procs_.DeleteShader) {
            procs_.DeleteShader(vs);
            procs_.DeleteShader(fs);
        }

        GLint linked = 0;
        procs_.GetProgramiv(program_, GL_LINK_STATUS, &linked);
        if (!linked) {
            if (procs_.DeleteProgram) procs_.DeleteProgram(program_);
            program_ = 0;
            return false;
        }

        loc_pos_ = procs_.GetAttribLocation(program_, "a_pos");
        loc_uv_ = procs_.GetAttribLocation(program_, "a_uv");
        loc_col_ = procs_.GetAttribLocation(program_, "a_col");
        loc_view_ = procs_.GetUniformLocation(program_, "u_view");
        loc_tex_ = procs_.GetUniformLocation(program_, "u_tex");
        loc_mode_ = procs_.GetUniformLocation(program_, "u_mode");
        loc_tex_size_ = procs_.GetUniformLocation(program_, "u_tex_size");
        loc_dst_size_ = procs_.GetUniformLocation(program_, "u_dst_size");
        loc_scan_info_ = procs_.GetUniformLocation(program_, "u_scan_info");
        if (loc_pos_ < 0 || loc_uv_ < 0 || loc_col_ < 0 || loc_view_ < 0) {
            if (procs_.DeleteProgram) procs_.DeleteProgram(program_);
            program_ = 0;
            return false;
        }

        procs_.GenBuffers(1, &vbo_);
        return vbo_ != 0;
    }

    void build_atlas_texture() {
        std::vector<std::uint8_t> rgba(static_cast<std::size_t>(kAtlasW * kAtlasH * 4), 0);
        auto set_px = [&](int x, int y, std::uint8_t r, std::uint8_t g, std::uint8_t b, std::uint8_t a) {
            const std::size_t o = static_cast<std::size_t>((y * kAtlasW + x) * 4);
            rgba[o + 0] = r;
            rgba[o + 1] = g;
            rgba[o + 2] = b;
            rgba[o + 3] = a;
        };

        for (int y = 0; y < 8; ++y) {
            for (int x = 0; x < 8; ++x) {
                set_px(x, y, 255, 255, 255, 255);
            }
        }

        for (std::size_t gi = 0; gi < kFont8x8.size(); ++gi) {
            const int cell = static_cast<int>(gi + 1);
            const int cx = (cell % 16) * 8;
            const int cy = (cell / 16) * 8;
            const std::uint64_t bits = kFont8x8[gi];
            for (int row = 0; row < 8; ++row) {
                const std::uint8_t row_bits = static_cast<std::uint8_t>((bits >> (row * 8)) & 0xffu);
                for (int col = 0; col < 8; ++col) {
                    if ((row_bits >> (7 - col)) & 1u) {
                        set_px(cx + col, cy + row, 255, 255, 255, 255);
                    }
                }
            }
        }

        glGenTextures(1, &atlas_tex_);
        bind_tex0(atlas_tex_);
        glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, kAtlasW, kAtlasH, 0, GL_RGBA, GL_UNSIGNED_BYTE, rgba.data());
    }

    void begin_2d_pass(float view_w, float view_h) {
        if (has_shaders_) {
            procs_.UseProgram(program_);
            procs_.Uniform2f(loc_view_, view_w, view_h);
            if (loc_tex_ >= 0) procs_.Uniform1i(loc_tex_, 0);
            set_shader_filter(0, 1.f, 1.f, 1.f, 1.f, 240.f);
            procs_.BindBuffer(GL_ARRAY_BUFFER, vbo_);
            procs_.EnableVertexAttribArray(static_cast<GLuint>(loc_pos_));
            procs_.EnableVertexAttribArray(static_cast<GLuint>(loc_uv_));
            procs_.EnableVertexAttribArray(static_cast<GLuint>(loc_col_));
        } else {
#if !defined(__EMSCRIPTEN__)
            glMatrixMode(GL_PROJECTION);
            glLoadIdentity();
            glOrtho(0.0, view_w, view_h, 0.0, -1.0, 1.0);
            glMatrixMode(GL_MODELVIEW);
            glLoadIdentity();
            glEnable(GL_TEXTURE_2D);
            glEnableClientState(GL_VERTEX_ARRAY);
            glEnableClientState(GL_TEXTURE_COORD_ARRAY);
            glEnableClientState(GL_COLOR_ARRAY);
#endif
        }
    }

    void end_2d_pass() {
        if (has_shaders_) {
            procs_.BindBuffer(GL_ARRAY_BUFFER, 0);
            procs_.UseProgram(0);
        } else {
#if !defined(__EMSCRIPTEN__)
            glDisableClientState(GL_COLOR_ARRAY);
            glDisableClientState(GL_TEXTURE_COORD_ARRAY);
            glDisableClientState(GL_VERTEX_ARRAY);
            glDisable(GL_TEXTURE_2D);
#endif
        }
    }

    void flush_batch() {
        if (verts_.empty()) return;
        if (has_shaders_) {
            procs_.BufferData(GL_ARRAY_BUFFER,
                              static_cast<GLsizeiptrCompat>(verts_.size() * sizeof(Vertex2D)),
                              verts_.data(), GL_STREAM_DRAW);
            procs_.VertexAttribPointer(static_cast<GLuint>(loc_pos_), 2, GL_FLOAT, GL_FALSE,
                                       sizeof(Vertex2D), reinterpret_cast<const void*>(offsetof(Vertex2D, x)));
            procs_.VertexAttribPointer(static_cast<GLuint>(loc_uv_), 2, GL_FLOAT, GL_FALSE,
                                       sizeof(Vertex2D), reinterpret_cast<const void*>(offsetof(Vertex2D, u)));
            procs_.VertexAttribPointer(static_cast<GLuint>(loc_col_), 4, GL_UNSIGNED_BYTE, GL_TRUE,
                                       sizeof(Vertex2D), reinterpret_cast<const void*>(offsetof(Vertex2D, r)));
            glDrawArrays(GL_TRIANGLES, 0, static_cast<GLsizei>(verts_.size()));
        } else {
#if !defined(__EMSCRIPTEN__)
            const auto* base = reinterpret_cast<const std::uint8_t*>(verts_.data());
            glVertexPointer(2, GL_FLOAT, sizeof(Vertex2D), base + offsetof(Vertex2D, x));
            glTexCoordPointer(2, GL_FLOAT, sizeof(Vertex2D), base + offsetof(Vertex2D, u));
            glColorPointer(4, GL_UNSIGNED_BYTE, sizeof(Vertex2D), base + offsetof(Vertex2D, r));
            glDrawArrays(GL_TRIANGLES, 0, static_cast<GLsizei>(verts_.size()));
#endif
        }
    }

    void push_quad(float x, float y, float w, float h,
                   float u0, float v0, float u1, float v1,
                   std::uint8_t r, std::uint8_t g, std::uint8_t b, std::uint8_t a) {
        const float x1 = x + w;
        const float y1 = y + h;
        verts_.push_back({x,  y,  u0, v0, r, g, b, a});
        verts_.push_back({x1, y,  u1, v0, r, g, b, a});
        verts_.push_back({x1, y1, u1, v1, r, g, b, a});
        verts_.push_back({x,  y,  u0, v0, r, g, b, a});
        verts_.push_back({x1, y1, u1, v1, r, g, b, a});
        verts_.push_back({x,  y1, u0, v1, r, g, b, a});
    }

    void push_solid_rect(float x, float y, float w, float h,
                         std::uint8_t r, std::uint8_t g, std::uint8_t b, std::uint8_t a = 255) {
        constexpr float u = 2.f / kAtlasW;
        constexpr float v = 2.f / kAtlasH;
        push_quad(x, y, w, h, u, v, u, v, r, g, b, a);
    }

    void push_border_rect(float x, float y, float w, float h,
                          std::uint8_t r, std::uint8_t g, std::uint8_t b, std::uint8_t a = 255) {
        push_solid_rect(x, y, w, 1.f, r, g, b, a);
        push_solid_rect(x, y + h - 1.f, w, 1.f, r, g, b, a);
        push_solid_rect(x, y + 1.f, 1.f, h - 2.f, r, g, b, a);
        push_solid_rect(x + w - 1.f, y + 1.f, 1.f, h - 2.f, r, g, b, a);
    }

    void push_text(float x, float y, std::string_view text,
                   std::uint8_t r, std::uint8_t g, std::uint8_t b, std::uint8_t a = 255) {
        float pen_x = x;
        for (unsigned char ch : text) {
            if (ch < 32 || ch > 126) ch = '?';
            if (ch != ' ') {
                const int cell = static_cast<int>(ch - 32) + 1;
                const float u0 = static_cast<float>((cell % 16) * 8) / static_cast<float>(kAtlasW);
                const float v0 = static_cast<float>((cell / 16) * 8) / static_cast<float>(kAtlasH);
                const float u1 = u0 + (8.f / static_cast<float>(kAtlasW));
                const float v1 = v0 + (8.f / static_cast<float>(kAtlasH));
                push_quad(pen_x + 1.f, y + 1.f, 8.f, 8.f, u0, v0, u1, v1, 0, 0, 0, 210);
                push_quad(pen_x, y, 8.f, 8.f, u0, v0, u1, v1, r, g, b, a);
            }
            pen_x += 8.f;
        }
    }

    void append_hud_geometry(const SceneParams& sc) {
        const std::size_t max_chars = std::max({sc.hud_line0.size(), sc.hud_line1.size(), sc.hud_line2.size()});
        const float box_w = std::max(312.f, static_cast<float>(max_chars) * 8.f + 18.f);
        const float box_h = 58.f;
        push_solid_rect(10.f, 10.f, box_w, box_h, 10, 12, 16, 224);
        push_border_rect(10.f, 10.f, box_w, box_h, 96, 102, 114, 240);
        push_text(18.f, 17.f, sc.hud_line0, 245, 248, 255, 255);
        push_text(18.f, 34.f, sc.hud_line1, 210, 224, 245, 255);
        push_text(18.f, 51.f, sc.hud_line2, 190, 205, 225, 255);
    }

    void append_controller_geometry(const SceneParams& sc) {
        const bool snes = sc.is_snes;
        const int pads = std::clamp(sc.input_overlay_mode, 1, 2);
        const int pad_w = snes ? 116 : 98;
        const int pad_h = snes ? 46 : 38;
        const int gap = 8;
        const int total_w = pads * pad_w + (pads - 1) * gap;
        const int margin = 12;

        int base_x = margin;
        int base_y = sc.logical_h - pad_h - margin;
        switch (sc.input_overlay_corner) {
        case 1: base_x = sc.logical_w - total_w - margin; base_y = sc.logical_h - pad_h - margin; break;
        case 2: base_x = margin; base_y = sc.show_hud ? 80 : margin; break;
        case 3: base_x = sc.logical_w - total_w - margin; base_y = margin; break;
        default: break;
        }

        for (int p = 0; p < pads; ++p) {
            const std::uint16_t m = sc.pad_mask[static_cast<std::size_t>(p)];
            const float x0 = static_cast<float>(base_x + p * (pad_w + gap));
            const float y0 = static_cast<float>(base_y);

            push_solid_rect(x0, y0, static_cast<float>(pad_w), static_cast<float>(pad_h), 24, 26, 30, 232);
            push_border_rect(x0, y0, static_cast<float>(pad_w), static_cast<float>(pad_h), 105, 110, 120, 245);

            auto draw_box = [&](int rx, int ry, int rw, int rh, bool down, bool alt_col = false) {
                if (down) {
                    if (alt_col) push_solid_rect(x0 + rx, y0 + ry, static_cast<float>(rw), static_cast<float>(rh), 245, 196, 66, 255);
                    else push_solid_rect(x0 + rx, y0 + ry, static_cast<float>(rw), static_cast<float>(rh), 235, 58, 58, 255);
                } else {
                    push_solid_rect(x0 + rx, y0 + ry, static_cast<float>(rw), static_cast<float>(rh), 58, 62, 70, 255);
                }
            };

            if (!snes) {
                const int dx = 10, dy = 8;
                draw_box(dx + 7, dy + 0, 7, 7, (m & (1u << 4)) != 0, true);
                draw_box(dx + 7, dy + 14, 7, 7, (m & (1u << 5)) != 0, true);
                draw_box(dx + 0, dy + 7, 7, 7, (m & (1u << 6)) != 0, true);
                draw_box(dx + 14, dy + 7, 7, 7, (m & (1u << 7)) != 0, true);
                draw_box(dx + 7, dy + 7, 7, 7, false);

                draw_box(38, 22, 9, 4, (m & (1u << 2)) != 0);
                draw_box(50, 22, 9, 4, (m & (1u << 3)) != 0);

                draw_box(66, 16, 10, 10, (m & (1u << 1)) != 0);
                draw_box(80, 16, 10, 10, (m & (1u << 0)) != 0);
            } else {
                draw_box(6, 2, 22, 4, (m & (1u << 10)) != 0, true);
                draw_box(pad_w - 28, 2, 22, 4, (m & (1u << 11)) != 0, true);

                const int dx = 10, dy = 14;
                draw_box(dx + 7, dy + 0, 7, 7, (m & (1u << 4)) != 0, true);
                draw_box(dx + 7, dy + 14, 7, 7, (m & (1u << 5)) != 0, true);
                draw_box(dx + 0, dy + 7, 7, 7, (m & (1u << 6)) != 0, true);
                draw_box(dx + 14, dy + 7, 7, 7, (m & (1u << 7)) != 0, true);
                draw_box(dx + 7, dy + 7, 7, 7, false);

                draw_box(42, 28, 10, 4, (m & (1u << 2)) != 0);
                draw_box(56, 28, 10, 4, (m & (1u << 3)) != 0);

                draw_box(86, 12, 8, 8, (m & (1u << 9)) != 0);
                draw_box(77, 21, 8, 8, (m & (1u << 1)) != 0);
                draw_box(95, 21, 8, 8, (m & (1u << 8)) != 0);
                draw_box(86, 30, 8, 8, (m & (1u << 0)) != 0);
            }
        }
    }

    void set_shader_filter(int mode, float tw, float th, float dw, float dh, float scanlines) {
        if (!has_shaders_) return;
        if (loc_mode_ >= 0) procs_.Uniform1i(loc_mode_, mode);
        if (loc_tex_size_ >= 0) procs_.Uniform2f(loc_tex_size_, tw, th);
        if (loc_dst_size_ >= 0) procs_.Uniform2f(loc_dst_size_, dw, dh);
        if (loc_scan_info_ >= 0) procs_.Uniform2f(loc_scan_info_, scanlines, 0.f);
    }

    GlProcs procs_{};
    bool initialized_{};
    bool valid_{};
    bool has_shaders_{};

    GLuint program_{};
    GLuint vbo_{};
    GLint loc_pos_{-1};
    GLint loc_uv_{-1};
    GLint loc_col_{-1};
    GLint loc_view_{-1};
    GLint loc_tex_{-1};
    GLint loc_mode_{-1};
    GLint loc_tex_size_{-1};
    GLint loc_dst_size_{-1};
    GLint loc_scan_info_{-1};

    GLuint game_tex_{};
    GLuint atlas_tex_{};
    GLuint toast_tex_{};
    int tex_w_{};
    int tex_h_{};
    bool tex_smooth_{};
    VideoFilter cached_vf_{VideoFilter::Nearest};
    int cached_crop_h_{-1};
    int cached_crop_v_{-1};
    PixelFilterProcessor filter_proc_;
    int toast_tex_w_{};
    int toast_tex_h_{};
    std::uint64_t cached_toast_seq_{};
    int swap_interval_{-999};

    std::vector<Vertex2D> verts_;
};

}
