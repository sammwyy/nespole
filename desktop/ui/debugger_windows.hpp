#pragma once

#include "common/system.hpp"
#include "services/desktop_settings.hpp"

#include <wx/button.h>
#include <wx/checkbox.h>
#include <wx/choice.h>
#include <wx/frame.h>
#include <wx/gauge.h>
#include <wx/listbox.h>
#include <wx/listctrl.h>
#include <wx/notebook.h>
#include <wx/slider.h>
#include <wx/splitter.h>
#include <wx/statbmp.h>
#include <wx/stattext.h>
#include <wx/textctrl.h>

#include <array>
#include <filesystem>
#include <fstream>
#include <functional>
#include <optional>
#include <set>
#include <vector>

namespace nespole::desktop {

struct EmulatorHostBridge {
    std::function<System*()> system;
    std::function<bool()> is_paused;
    std::function<void(bool)> set_paused;
    std::function<void()> on_frame_stepped;
    std::function<float()> audio_buffer_fill;
    std::filesystem::path config_home;
    DesktopSettings* settings{};
};

class CpuDebuggerWindow final : public wxFrame {
public:
    explicit CpuDebuggerWindow(wxWindow* parent, EmulatorHostBridge host);

    InstructionHook instruction_hook(bool& paused_flag);
    void notify_resumed();
    void reset_for_new_rom();
    void refresh_view();

private:
    void toggle_trace();
    void add_or_remove_breakpoint();
    void step_over();

    EmulatorHostBridge host_;
    std::set<std::uint32_t> breakpoints_;
    bool breakpoints_dirty_{true};
    std::optional<std::uint32_t> temp_step_over_bp_;
    std::optional<std::uint32_t> hit_pc_, skip_pc_;
    std::ofstream trace_stream_;

    wxButton* btn_run_pause_{};
    wxButton* btn_trace_{};
    wxStaticText* lbl_regs_{};
    wxStaticText* lbl_timing_{};
    std::array<wxCheckBox*, 8> cb_flags_{};
    wxListView* lv_disasm_{};
    wxListBox* lb_stack_{};
    wxTextCtrl* txt_bp_addr_{};
    wxListBox* lb_breakpoints_{};
};

class MemoryViewerWindow final : public wxFrame {
public:
    explicit MemoryViewerWindow(wxWindow* parent, EmulatorHostBridge host);
    void refresh_view();

private:
    void populate_spaces(bool is_snes);
    void find_pattern();

    EmulatorHostBridge host_;
    bool last_is_snes_{false};
    int space_index_{0};
    std::uint32_t base_addr_{0};
    std::vector<std::uint32_t> watches_;
    std::string last_hex_dump_;

    wxChoice* ch_space_{};
    wxTextCtrl* txt_goto_{};
    wxTextCtrl* txt_search_{};
    wxTextCtrl* txt_hex_dump_{};
    wxTextCtrl* txt_watch_addr_{};
    wxListView* lv_watches_{};
    wxTextCtrl* txt_poke_addr_{};
    wxTextCtrl* txt_poke_val_{};
    wxStaticText* lbl_status_{};
};

class ImagePreviewCanvas;
class OscilloscopeCanvas;

class PpuViewerWindow final : public wxFrame {
public:
    explicit PpuViewerWindow(wxWindow* parent, EmulatorHostBridge host);
    void refresh_view();

private:
    void update_selected_sprite_preview();

    EmulatorHostBridge host_;
    int palette_bank_{0};
    int snes_bg_layer_{0};
    int selected_sprite_{0};
    bool show_grid_{false};

    wxNotebook* tabs_{};
    wxSlider* sl_palette_{};
    wxChoice* ch_bg_layer_{};
    wxCheckBox* cb_grid_{};
    wxStaticText* lbl_video_state_{};
    wxStaticText* lbl_hover_info_{};
    ImagePreviewCanvas* canvas_patterns_{};
    ImagePreviewCanvas* canvas_nametables_{};
    wxListView* lv_oam_{};
    wxStaticBitmap* bmp_sprite_zoom_{};
    wxStaticText* lbl_sprite_detail_{};
    ImagePreviewCanvas* canvas_palettes_{};
    wxTextCtrl* txt_palette_hex_{};
};

class ApuViewerWindow final : public wxFrame {
public:
    explicit ApuViewerWindow(wxWindow* parent, EmulatorHostBridge host, std::function<void()> on_mute_changed);
    void refresh_view();

private:
    EmulatorHostBridge host_;
    std::function<void()> on_mute_changed_;
    int last_apu_mode_{-1};
    OscilloscopeCanvas* scope_canvas_{};
    std::array<wxCheckBox*, 8> ch_enable_{};
    std::array<wxGauge*, 8> ch_meter_{};
    std::array<wxStaticText*, 8> ch_info_{};
    wxGauge* buf_meter_{};
    wxStaticText* lbl_summary_{};
};

}
