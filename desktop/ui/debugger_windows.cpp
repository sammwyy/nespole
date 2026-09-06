#include "ui/debugger_windows.hpp"
#include "ui/wx_helpers.hpp"

#include <wx/font.h>
#include <wx/panel.h>
#include <wx/sizer.h>
#include <wx/statbox.h>

#include <algorithm>
#include <cstdio>
#include <sstream>

namespace nespole::desktop {
namespace {

wxFont mono_font() {
    return wxFont(wxFontInfo(10).Family(wxFONTFAMILY_TELETYPE));
}

bool parse_hex_u32(const wxString& str, std::uint32_t& out) {
    auto s = str.ToStdString();
    std::erase_if(s, [](unsigned char c) { return std::isspace(c); });
    if (s.starts_with("0x") || s.starts_with("0X")) s.erase(0, 2);
    else if (s.starts_with("$")) s.erase(0, 1);
    if (s.empty()) return false;
    char* end = nullptr;
    const unsigned long val = std::strtoul(s.c_str(), &end, 16);
    if (end != s.c_str() + s.size()) return false;
    out = static_cast<std::uint32_t>(val);
    return true;
}

void bind_hide_on_close(wxFrame* frame) {
    frame->Bind(wxEVT_CLOSE_WINDOW, [frame](wxCloseEvent& ev) {
        if (ev.CanVeto()) { frame->Hide(); ev.Veto(); }
        else ev.Skip();
    });
}

}

CpuDebuggerWindow::CpuDebuggerWindow(wxWindow* parent, EmulatorHostBridge host)
    : wxFrame(parent, wxID_ANY, "CPU Debugger", wxDefaultPosition, {640, 540}, wxDEFAULT_FRAME_STYLE),
      host_(std::move(host)) {
    auto* panel = new wxPanel(this, wxID_ANY);
    auto* root = new wxBoxSizer(wxVERTICAL);

    auto* ctrl_row = new wxBoxSizer(wxHORIZONTAL);
    btn_run_pause_ = new wxButton(panel, wxID_ANY, "Pause");
    auto* btn_step_i = new wxButton(panel, wxID_ANY, "Step Into");
    auto* btn_step_s = new wxButton(panel, wxID_ANY, "Step Scanline");
    auto* btn_step_f = new wxButton(panel, wxID_ANY, "Step Frame");
    ctrl_row->Add(btn_run_pause_, 0, wxRIGHT, 6);
    ctrl_row->Add(btn_step_i, 0, wxRIGHT, 4);
    ctrl_row->Add(btn_step_s, 0, wxRIGHT, 4);
    ctrl_row->Add(btn_step_f, 0);

    lbl_regs_ = new wxStaticText(panel, wxID_ANY, "No cartridge loaded");
    lbl_regs_->SetFont(mono_font());

    lv_disasm_ = new wxListView(panel, wxID_ANY, wxDefaultPosition, wxDefaultSize,
                                wxLC_REPORT | wxLC_SINGLE_SEL | wxLC_HRULES);
    lv_disasm_->SetFont(mono_font());
    lv_disasm_->AppendColumn("BP", wxLIST_FORMAT_CENTER, 38);
    lv_disasm_->AppendColumn("PC", wxLIST_FORMAT_LEFT, 78);
    lv_disasm_->AppendColumn("Bytes", wxLIST_FORMAT_LEFT, 95);
    lv_disasm_->AppendColumn("Instruction", wxLIST_FORMAT_LEFT, 240);

    auto* bp_row = new wxBoxSizer(wxHORIZONTAL);
    txt_bp_addr_ = new wxTextCtrl(panel, wxID_ANY, "8000", wxDefaultPosition, {80, -1}, wxTE_PROCESS_ENTER);
    txt_bp_addr_->SetFont(mono_font());
    auto* btn_bp = new wxButton(panel, wxID_ANY, "Toggle BP");
    lb_breakpoints_ = new wxListBox(panel, wxID_ANY, wxDefaultPosition, {-1, 70});
    lb_breakpoints_->SetFont(mono_font());
    bp_row->Add(new wxStaticText(panel, wxID_ANY, "Breakpoint:"), 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, 6);
    bp_row->Add(txt_bp_addr_, 0, wxRIGHT, 6);
    bp_row->Add(btn_bp, 0);

    root->Add(ctrl_row, 0, wxEXPAND | wxALL, 8);
    root->Add(lbl_regs_, 0, wxLEFT | wxRIGHT | wxBOTTOM, 8);
    root->Add(lv_disasm_, 1, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, 8);
    root->Add(bp_row, 0, wxLEFT | wxRIGHT | wxBOTTOM, 4);
    root->Add(lb_breakpoints_, 0, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, 8);
    panel->SetSizer(root);

    auto* outer = new wxBoxSizer(wxVERTICAL);
    outer->Add(panel, 1, wxEXPAND);
    SetSizer(outer);

    btn_run_pause_->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) {
        if (!host_.system()) return;
        const bool next = !host_.is_paused();
        host_.set_paused(next);
        if (!next) notify_resumed();
        refresh_view();
    });
    const auto bind_step = [this](wxButton* btn, Step unit) {
        btn->Bind(wxEVT_BUTTON, [this, unit](wxCommandEvent&) {
            auto* sys = host_.system();
            if (!sys) return;
            host_.set_paused(true);
            sys->step(unit);
            hit_pc_.reset();
            if (host_.on_frame_stepped) host_.on_frame_stepped();
            refresh_view();
        });
    };
    bind_step(btn_step_i, Step::Instruction);
    bind_step(btn_step_s, Step::Scanline);
    bind_step(btn_step_f, Step::Frame);
    btn_bp->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { add_or_remove_breakpoint(); });
    txt_bp_addr_->Bind(wxEVT_TEXT_ENTER, [this](wxCommandEvent&) { add_or_remove_breakpoint(); });

    bind_hide_on_close(this);
}

InstructionHook CpuDebuggerWindow::instruction_hook(bool& paused_flag) {
    if (breakpoints_.empty()) return {};
    return [this, &paused_flag](const DebugState& d) {
        if (breakpoints_.contains(d.pc) && skip_pc_ != d.pc) {
            paused_flag = true;
            hit_pc_ = d.pc;
            Show();
            return false;
        }
        skip_pc_.reset();
        return true;
    };
}

void CpuDebuggerWindow::notify_resumed() {
    skip_pc_ = hit_pc_;
    hit_pc_.reset();
}

void CpuDebuggerWindow::reset_for_new_rom() {
    hit_pc_.reset();
    skip_pc_.reset();
    breakpoints_.clear();
    refresh_view();
}

void CpuDebuggerWindow::add_or_remove_breakpoint() {
    std::uint32_t addr{};
    if (!parse_hex_u32(txt_bp_addr_->GetValue(), addr)) return;
    const auto* sys = host_.system();
    addr &= (sys && sys->is_snes()) ? 0xffffffu : 0xffffu;
    if (!breakpoints_.erase(addr)) breakpoints_.insert(addr);
    refresh_view();
}

void CpuDebuggerWindow::refresh_view() {
    auto* sys = host_.system();
    if (!sys) {
        lbl_regs_->SetLabel("No cartridge loaded");
        lv_disasm_->DeleteAllItems();
        return;
    }
    btn_run_pause_->SetLabel(host_.is_paused() ? "Resume" : "Pause");
    const auto d = sys->debug_state();
    char buf[160]{};
    std::snprintf(buf, sizeof buf, sys->is_snes()
        ? "PC:$%06X  A:$%04X  X:$%04X  Y:$%04X  SP:$%04X  P:$%02X  SL:%d"
        : "PC:$%04X  A:$%02X  X:$%02X  Y:$%02X  SP:$%02X  P:$%02X  SL:%d",
        d.pc, d.a, d.x, d.y, d.sp, d.status, d.scanline);
    lbl_regs_->SetLabel(buf);

    lv_disasm_->Freeze();
    lv_disasm_->DeleteAllItems();
    auto start = d.pc;
    CpuWidths widths{d.accumulator8, d.index8, d.emulation};
    for (long i = 0; i < 20; ++i) {
        const auto op = sys->disassemble(start, &widths);
        widths = op.next_widths;
        const long row = lv_disasm_->InsertItem(i, wxString::Format("%s%s", breakpoints_.contains(start) ? "*" : "", start == d.pc ? ">" : ""));
        lv_disasm_->SetItem(row, 1, wxString::Format(sys->is_snes() ? "$%06X" : "$%04X", start));
        std::string bstr;
        for (unsigned b = 0; b < std::clamp(op.size, 1u, 4u); ++b) {
            char hx[4]{};
            std::snprintf(hx, sizeof hx, "%02X ", sys->debug_read(MemorySpace::Cpu, start + b));
            bstr += hx;
        }
        lv_disasm_->SetItem(row, 2, bstr);
        lv_disasm_->SetItem(row, 3, wx_utf8(op.text));
        start = (start & 0xff0000u) | ((start + std::max(1u, op.size)) & 0xffffu);
    }
    lv_disasm_->Thaw();

    lb_breakpoints_->Clear();
    for (const auto bp : breakpoints_)
        lb_breakpoints_->Append(wxString::Format(sys->is_snes() ? "$%06X" : "$%04X", bp));
}

MemoryViewerWindow::MemoryViewerWindow(wxWindow* parent, EmulatorHostBridge host)
    : wxFrame(parent, wxID_ANY, "Memory Inspector", wxDefaultPosition, {680, 500}, wxDEFAULT_FRAME_STYLE),
      host_(std::move(host)) {
    auto* panel = new wxPanel(this, wxID_ANY);
    auto* root = new wxBoxSizer(wxVERTICAL);

    auto* nav = new wxBoxSizer(wxHORIZONTAL);
    ch_space_ = new wxChoice(panel, wxID_ANY);
    populate_spaces(false);
    txt_goto_ = new wxTextCtrl(panel, wxID_ANY, "0000", wxDefaultPosition, {80, -1}, wxTE_PROCESS_ENTER);
    txt_goto_->SetFont(mono_font());
    nav->Add(new wxStaticText(panel, wxID_ANY, "Space:"), 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, 4);
    nav->Add(ch_space_, 0, wxRIGHT, 12);
    nav->Add(new wxStaticText(panel, wxID_ANY, "Addr:"), 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, 4);
    nav->Add(txt_goto_, 0);

    txt_hex_dump_ = new wxTextCtrl(panel, wxID_ANY, wxEmptyString, wxDefaultPosition, wxDefaultSize,
                                   wxTE_MULTILINE | wxTE_READONLY | wxHSCROLL);
    txt_hex_dump_->SetFont(mono_font());

    auto* poke_row = new wxBoxSizer(wxHORIZONTAL);
    txt_poke_addr_ = new wxTextCtrl(panel, wxID_ANY, "0000", wxDefaultPosition, {80, -1});
    txt_poke_val_ = new wxTextCtrl(panel, wxID_ANY, "00", wxDefaultPosition, {54, -1});
    auto* btn_write = new wxButton(panel, wxID_ANY, "Write Byte");
    poke_row->Add(new wxStaticText(panel, wxID_ANY, "Write Addr:"), 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, 6);
    poke_row->Add(txt_poke_addr_, 0, wxRIGHT, 8);
    poke_row->Add(new wxStaticText(panel, wxID_ANY, "Hex:"), 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, 6);
    poke_row->Add(txt_poke_val_, 0, wxRIGHT, 8);
    poke_row->Add(btn_write, 0);

    root->Add(nav, 0, wxEXPAND | wxALL, 8);
    root->Add(txt_hex_dump_, 1, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, 8);
    root->Add(poke_row, 0, wxLEFT | wxRIGHT | wxBOTTOM, 8);
    panel->SetSizer(root);

    auto* outer = new wxBoxSizer(wxVERTICAL);
    outer->Add(panel, 1, wxEXPAND);
    SetSizer(outer);

    ch_space_->Bind(wxEVT_CHOICE, [this](wxCommandEvent&) {
        space_index_ = std::max(0, ch_space_->GetSelection());
        base_addr_ = 0;
        refresh_view();
    });
    txt_goto_->Bind(wxEVT_TEXT_ENTER, [this](wxCommandEvent&) {
        std::uint32_t v{};
        if (parse_hex_u32(txt_goto_->GetValue(), v)) { base_addr_ = v & ~15u; refresh_view(); }
    });
    btn_write->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) {
        auto* sys = host_.system();
        if (!sys) return;
        std::uint32_t a{}, v{};
        if (!parse_hex_u32(txt_poke_addr_->GetValue(), a) || !parse_hex_u32(txt_poke_val_->GetValue(), v) || v > 0xff) return;
        constexpr MemorySpace nes_sp[]{MemorySpace::Cpu, MemorySpace::Wram, MemorySpace::Ppu, MemorySpace::Oam, MemorySpace::Palette};
        constexpr MemorySpace snes_sp[]{MemorySpace::Cpu, MemorySpace::Wram, MemorySpace::Ppu, MemorySpace::Oam, MemorySpace::Palette, MemorySpace::Aram};
        const auto sp = sys->is_snes() ? snes_sp[std::clamp(space_index_, 0, 5)] : nes_sp[std::clamp(space_index_, 0, 4)];
        if (sys->debug_write(sp, a, static_cast<std::uint8_t>(v))) refresh_view();
    });

    bind_hide_on_close(this);
}

void MemoryViewerWindow::populate_spaces(bool is_snes) {
    ch_space_->Clear();
    ch_space_->Append("CPU Bus");
    ch_space_->Append("Console WRAM");
    ch_space_->Append("PPU / VRAM");
    ch_space_->Append("Sprite OAM");
    ch_space_->Append("Palettes");
    if (is_snes) ch_space_->Append("SPC700 ARAM");
    space_index_ = std::min(space_index_, static_cast<int>(ch_space_->GetCount()) - 1);
    ch_space_->SetSelection(space_index_);
}

void MemoryViewerWindow::refresh_view() {
    auto* sys = host_.system();
    if (!sys) { txt_hex_dump_->ChangeValue("Load a cartridge to inspect memory."); return; }
    if (sys->is_snes() != last_is_snes_) { last_is_snes_ = sys->is_snes(); populate_spaces(last_is_snes_); }

    constexpr std::uint32_t nes_limits[]{0xffffu, 0x7ffu, 0x3fffu, 0xffu, 0x1fu};
    constexpr std::uint32_t snes_limits[]{0xffffffu, 0x1ffffu, 0xffffu, 0x21fu, 0x1ffu, 0xffffu};
    constexpr MemorySpace nes_sp[]{MemorySpace::Cpu, MemorySpace::Wram, MemorySpace::Ppu, MemorySpace::Oam, MemorySpace::Palette};
    constexpr MemorySpace snes_sp[]{MemorySpace::Cpu, MemorySpace::Wram, MemorySpace::Ppu, MemorySpace::Oam, MemorySpace::Palette, MemorySpace::Aram};
    const auto sp = sys->is_snes() ? snes_sp[std::clamp(space_index_, 0, 5)] : nes_sp[std::clamp(space_index_, 0, 4)];
    const auto limit = sys->is_snes() ? snes_limits[std::clamp(space_index_, 0, 5)] : nes_limits[std::clamp(space_index_, 0, 4)];
    base_addr_ = std::min(base_addr_, limit) & ~15u;

    std::ostringstream out;
    const std::uint32_t end = std::min<std::uint64_t>(static_cast<std::uint64_t>(limit) + 1, static_cast<std::uint64_t>(base_addr_) + 256);
    for (std::uint32_t row = base_addr_; row < end; row += 16) {
        char hdr[16]{};
        std::snprintf(hdr, sizeof hdr, sys->is_snes() ? "%06X:  " : "%04X:  ", row);
        out << hdr;
        std::string ascii;
        for (std::uint32_t c = 0; c < 16; ++c) {
            if (row + c <= limit) {
                const auto b = sys->debug_read(sp, row + c);
                char hx[4]{};
                std::snprintf(hx, sizeof hx, "%02X ", b);
                out << hx;
                ascii.push_back((b >= 32 && b <= 126) ? static_cast<char>(b) : '.');
            }
        }
        out << " " << ascii << '\n';
    }
    txt_hex_dump_->ChangeValue(out.str());
}

}
