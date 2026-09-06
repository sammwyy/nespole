#pragma once

#include "common/system.hpp"

#include <wx/button.h>
#include <wx/choice.h>
#include <wx/frame.h>
#include <wx/listbox.h>
#include <wx/listctrl.h>
#include <wx/stattext.h>
#include <wx/textctrl.h>

#include <functional>
#include <optional>
#include <set>

namespace nespole::desktop {

struct EmulatorHostBridge {
    std::function<System*()> system;
    std::function<bool()> is_paused;
    std::function<void(bool)> set_paused;
    std::function<void()> on_frame_stepped;
};

class CpuDebuggerWindow final : public wxFrame {
public:
    explicit CpuDebuggerWindow(wxWindow* parent, EmulatorHostBridge host);

    InstructionHook instruction_hook(bool& paused_flag);
    void notify_resumed();
    void reset_for_new_rom();
    void refresh_view();

private:
    void add_or_remove_breakpoint();

    EmulatorHostBridge host_;
    std::set<std::uint32_t> breakpoints_;
    std::optional<std::uint32_t> hit_pc_, skip_pc_;

    wxButton* btn_run_pause_{};
    wxStaticText* lbl_regs_{};
    wxListView* lv_disasm_{};
    wxTextCtrl* txt_bp_addr_{};
    wxListBox* lb_breakpoints_{};
};

class MemoryViewerWindow final : public wxFrame {
public:
    explicit MemoryViewerWindow(wxWindow* parent, EmulatorHostBridge host);
    void refresh_view();

private:
    void populate_spaces(bool is_snes);

    EmulatorHostBridge host_;
    bool last_is_snes_{false};
    int space_index_{0};
    std::uint32_t base_addr_{0};

    wxChoice* ch_space_{};
    wxTextCtrl* txt_goto_{};
    wxTextCtrl* txt_hex_dump_{};
    wxTextCtrl* txt_poke_addr_{};
    wxTextCtrl* txt_poke_val_{};
};

}
