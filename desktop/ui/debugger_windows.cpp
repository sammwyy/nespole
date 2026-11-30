#include "ui/debugger_windows.hpp"
#include "cli/png.hpp"
#include "files/battery_file.hpp"
#include "tools/extractor.hpp"
#include "ui/wx_helpers.hpp"

#include <wx/dcbuffer.h>
#include <wx/dcmemory.h>
#include <wx/filedlg.h>
#include <wx/font.h>
#include <wx/msgdlg.h>
#include <wx/settings.h>
#include <wx/sizer.h>
#include <wx/statbox.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <iomanip>
#include <sstream>

namespace nespole::desktop {

class ImagePreviewCanvas final : public wxPanel {
public:
    using HoverCallback = std::function<void(int img_x, int img_y, std::uint8_t r, std::uint8_t g, std::uint8_t b)>;

    explicit ImagePreviewCanvas(wxWindow* parent, HoverCallback on_hover = {})
        : wxPanel(parent, wxID_ANY, wxDefaultPosition, {340, 260}, wxFULL_REPAINT_ON_RESIZE | wxBORDER_THEME),
          on_hover_(std::move(on_hover)) {
        SetBackgroundStyle(wxBG_STYLE_PAINT);
        Bind(wxEVT_PAINT, &ImagePreviewCanvas::OnPaint, this);
        Bind(wxEVT_MOTION, &ImagePreviewCanvas::OnMouseMove, this);
    }

    void set_image(RgbaImage img, std::optional<wxRect> overlay = std::nullopt, bool grid = false) {
        raw_ = std::move(img);
        overlay_ = overlay;
        grid_ = grid;
        dirty_ = true;
        Refresh(false);
    }

    const RgbaImage& raw() const { return raw_; }

private:
    void OnMouseMove(wxMouseEvent& ev) {
        if (!on_hover_ || raw_.width <= 0 || raw_.height <= 0 || !draw_rect_.Contains(ev.GetPosition())) return;
        const int ix = std::clamp((ev.GetPosition().x - draw_rect_.x) * raw_.width / std::max(1, draw_rect_.width), 0, raw_.width - 1);
        const int iy = std::clamp((ev.GetPosition().y - draw_rect_.y) * raw_.height / std::max(1, draw_rect_.height), 0, raw_.height - 1);
        const std::size_t off = (static_cast<std::size_t>(iy) * raw_.width + static_cast<std::size_t>(ix)) * 4u;
        if (off + 2 < raw_.rgba.size()) {
            on_hover_(ix, iy, raw_.rgba[off], raw_.rgba[off + 1], raw_.rgba[off + 2]);
        }
        ev.Skip();
    }

    void OnPaint(wxPaintEvent&) {
        wxAutoBufferedPaintDC dc(this);
        const auto sz = GetClientSize();
        const wxColour bg = wxSystemSettings::GetColour(wxSYS_COLOUR_WINDOW);
        const wxColour fg = wxSystemSettings::GetColour(wxSYS_COLOUR_GRAYTEXT);
        dc.SetBrush(wxBrush(bg));
        dc.SetPen(*wxTRANSPARENT_PEN);
        dc.DrawRectangle(0, 0, sz.x, sz.y);

        if (raw_.width <= 0 || raw_.height <= 0 || raw_.rgba.empty()) {
            dc.SetTextForeground(fg);
            const wxString msg = "Load a cartridge to inspect video memory";
            const auto ext = dc.GetTextExtent(msg);
            dc.DrawText(msg, (sz.x - ext.x) / 2, (sz.y - ext.y) / 2);
            draw_rect_ = {};
            return;
        }

        const double scale = std::max(0.1, std::min(static_cast<double>(sz.x - 8) / raw_.width,
                                                    static_cast<double>(sz.y - 8) / raw_.height));
        const int dw = std::max(1, static_cast<int>(std::round(raw_.width * scale)));
        const int dh = std::max(1, static_cast<int>(std::round(raw_.height * scale)));
        const int dx = (sz.x - dw) / 2;
        const int dy = (sz.y - dh) / 2;
        draw_rect_ = {dx, dy, dw, dh};

        if (dirty_ || scaler_.cached_dst_w != dw || scaler_.cached_dst_h != dh) {
            scaler_.blit_nearest(raw_.rgba, raw_.width, 0, raw_.height, dw, dh);
            dirty_ = false;
        }
        if (scaler_.bmp.IsOk()) {
            dc.DrawBitmap(scaler_.bmp, dx, dy, false);
        }

        if (grid_ && scale >= 2.0) {
            dc.SetPen(wxPen(wxColour(90, 90, 90), 1, wxPENSTYLE_DOT));
            for (int tx = 8; tx < raw_.width; tx += 8) {
                const int gx = dx + static_cast<int>(std::round(tx * scale));
                dc.DrawLine(gx, dy, gx, dy + dh);
            }
            for (int ty = 8; ty < raw_.height; ty += 8) {
                const int gy = dy + static_cast<int>(std::round(ty * scale));
                dc.DrawLine(dx, gy, dx + dw, gy);
            }
        }

        if (overlay_) {
            dc.SetBrush(*wxTRANSPARENT_BRUSH);
            dc.SetPen(wxPen(wxColour(255, 60, 60), 2));
            const int ox = dx + static_cast<int>(std::round(overlay_->x * scale));
            const int oy = dy + static_cast<int>(std::round(overlay_->y * scale));
            const int ow = static_cast<int>(std::round(overlay_->width * scale));
            const int oh = static_cast<int>(std::round(overlay_->height * scale));
            dc.SetClippingRegion(dx, dy, dw, dh);
            dc.DrawRectangle(ox, oy, ow, oh);
            if (overlay_->x + overlay_->width > raw_.width)
                dc.DrawRectangle(ox - dw, oy, ow, oh);
            if (overlay_->y + overlay_->height > raw_.height)
                dc.DrawRectangle(ox, oy - dh, ow, oh);
            if (overlay_->x + overlay_->width > raw_.width && overlay_->y + overlay_->height > raw_.height)
                dc.DrawRectangle(ox - dw, oy - dh, ow, oh);
            dc.DestroyClippingRegion();
        }
    }

    HoverCallback on_hover_;
    RgbaImage raw_;
    FastScalerCache scaler_;
    wxRect draw_rect_{};
    std::optional<wxRect> overlay_;
    bool grid_{};
    bool dirty_{true};
};

class OscilloscopeCanvas final : public wxPanel {
public:
    explicit OscilloscopeCanvas(wxWindow* parent)
        : wxPanel(parent, wxID_ANY, wxDefaultPosition, {-1, 110}, wxFULL_REPAINT_ON_RESIZE | wxBORDER_THEME) {
        SetBackgroundStyle(wxBG_STYLE_PAINT);
        samples_.assign(512, 0.f);
        Bind(wxEVT_PAINT, &OscilloscopeCanvas::OnPaint, this);
    }

    void push_samples(std::span<const float> src, unsigned channels) {
        if (src.empty() || channels == 0) return;
        const std::size_t frames = src.size() / channels;
        if (frames == 0) return;
        const std::size_t keep = frames >= samples_.size() ? 0 : (samples_.size() - frames);
        if (keep > 0) {
            std::move(samples_.end() - static_cast<std::ptrdiff_t>(keep), samples_.end(), samples_.begin());
        }
        const std::size_t start_f = frames > samples_.size() ? (frames - samples_.size()) : 0;
        for (std::size_t i = start_f; i < frames; ++i) {
            samples_[keep + (i - start_f)] = src[i * channels];
        }
        Refresh(false);
    }

private:
    void OnPaint(wxPaintEvent&) {
        wxAutoBufferedPaintDC dc(this);
        const auto sz = GetClientSize();
        dc.SetBrush(wxBrush(wxColour(18, 22, 20)));
        dc.SetPen(*wxTRANSPARENT_PEN);
        dc.DrawRectangle(0, 0, sz.x, sz.y);

        const int mid_y = sz.y / 2;
        dc.SetPen(wxPen(wxColour(45, 60, 50), 1));
        dc.DrawLine(0, mid_y, sz.x, mid_y);
        dc.DrawLine(0, sz.y / 4, sz.x, sz.y / 4);
        dc.DrawLine(0, sz.y * 3 / 4, sz.x, sz.y * 3 / 4);

        if (samples_.size() < 2 || sz.x < 4) return;

        std::size_t trig = 0;
        for (std::size_t i = 1; i + 256 < samples_.size(); ++i) {
            if (samples_[i - 1] <= 0.f && samples_[i] > 0.f) {
                trig = i;
                break;
            }
        }
        const std::size_t window = std::min<std::size_t>(256, samples_.size() - trig);
        dc.SetPen(wxPen(wxColour(80, 230, 120), 1));
        int prev_x = 0;
        int prev_y = mid_y - static_cast<int>(std::clamp(samples_[trig], -1.f, 1.f) * (sz.y * 0.44f));
        for (int x = 1; x < sz.x; ++x) {
            const std::size_t idx = trig + (static_cast<std::size_t>(x) * (window - 1)) / static_cast<std::size_t>(sz.x - 1);
            const int y = mid_y - static_cast<int>(std::clamp(samples_[idx], -1.f, 1.f) * (sz.y * 0.44f));
            dc.DrawLine(prev_x, prev_y, x, y);
            prev_x = x;
            prev_y = y;
        }
    }

    std::vector<float> samples_;
};

namespace {

wxFont mono_ui_font(int pt_delta = 0) {
    return wxFont(wxFontInfo(10 + pt_delta).Family(wxFONTFAMILY_TELETYPE));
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
        if (ev.CanVeto()) {
            frame->Hide();
            ev.Veto();
        } else {
            ev.Skip();
        }
    });
}

std::string note_name_for_hz(double hz) {
    if (hz < 20.0 || hz > 16000.0) return "";
    static constexpr const char* names[]{"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"};
    const int midi = static_cast<int>(std::round(69.0 + 12.0 * std::log2(hz / 440.0)));
    if (midi < 12 || midi > 127) return "";
    return std::string(names[midi % 12]) + std::to_string((midi / 12) - 1);
}

}

CpuDebuggerWindow::CpuDebuggerWindow(wxWindow* parent, EmulatorHostBridge host)
    : wxFrame(parent, wxID_ANY, "CPU Debugger", wxDefaultPosition, {720, 640}, wxDEFAULT_FRAME_STYLE),
      host_(std::move(host)) {
    SetMinSize({580, 480});
    auto* panel = new wxPanel(this, wxID_ANY);
    auto* root = new wxBoxSizer(wxVERTICAL);

    auto* ctrl_row = new wxBoxSizer(wxHORIZONTAL);
    btn_run_pause_ = new wxButton(panel, wxID_ANY, "Pause");
    auto* btn_step_i = new wxButton(panel, wxID_ANY, "Step Into");
    auto* btn_step_over = new wxButton(panel, wxID_ANY, "Step Over");
    auto* btn_step_s = new wxButton(panel, wxID_ANY, "Step Scanline");
    auto* btn_step_f = new wxButton(panel, wxID_ANY, "Step Frame");
    btn_trace_ = new wxButton(panel, wxID_ANY, "Record Trace");

    ctrl_row->Add(btn_run_pause_, 0, wxRIGHT, 6);
    ctrl_row->Add(btn_step_i, 0, wxRIGHT, 4);
    ctrl_row->Add(btn_step_over, 0, wxRIGHT, 4);
    ctrl_row->Add(btn_step_s, 0, wxRIGHT, 4);
    ctrl_row->Add(btn_step_f, 0, wxRIGHT, 8);
    ctrl_row->AddStretchSpacer(1);
    ctrl_row->Add(btn_trace_, 0);

    auto* reg_box = new wxStaticBoxSizer(wxVERTICAL, panel, "Registers && Timing");
    lbl_regs_ = new wxStaticText(panel, wxID_ANY, "No cartridge loaded");
    lbl_regs_->SetFont(mono_ui_font(0));
    lbl_timing_ = new wxStaticText(panel, wxID_ANY, "");
    lbl_timing_->SetFont(mono_ui_font(-1));

    auto* flags_row = new wxBoxSizer(wxHORIZONTAL);
    flags_row->Add(new wxStaticText(panel, wxID_ANY, "Flags:"), 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, 8);
    static constexpr const char* init_fnames[]{"N", "V", "-", "B", "D", "I", "Z", "C"};
    for (int i = 0; i < 8; ++i) {
        cb_flags_[i] = new wxCheckBox(panel, wxID_ANY, init_fnames[i]);
        cb_flags_[i]->Enable(false);
        flags_row->Add(cb_flags_[i], 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, 8);
    }

    reg_box->Add(lbl_regs_, 0, wxALL, 6);
    reg_box->Add(lbl_timing_, 0, wxLEFT | wxRIGHT | wxBOTTOM, 6);
    reg_box->Add(flags_row, 0, wxLEFT | wxRIGHT | wxBOTTOM, 6);

    auto* split = new wxSplitterWindow(panel, wxID_ANY, wxDefaultPosition, wxDefaultSize,
                                       wxSP_LIVE_UPDATE | wxSP_3DSASH);
    split->SetMinimumPaneSize(180);
    split->SetSashGravity(0.7);

    lv_disasm_ = new wxListView(split, wxID_ANY, wxDefaultPosition, wxDefaultSize,
                                wxLC_REPORT | wxLC_SINGLE_SEL | wxLC_HRULES);
    lv_disasm_->SetFont(mono_ui_font(0));
    lv_disasm_->AppendColumn("BP", wxLIST_FORMAT_CENTER, 38);
    lv_disasm_->AppendColumn("PC", wxLIST_FORMAT_LEFT, 78);
    lv_disasm_->AppendColumn("Bytes", wxLIST_FORMAT_LEFT, 95);
    lv_disasm_->AppendColumn("Disassembly (double-click to toggle BP)", wxLIST_FORMAT_LEFT, 240);

    auto* right_pane = new wxPanel(split, wxID_ANY);
    auto* right_sizer = new wxBoxSizer(wxVERTICAL);

    auto* stack_box = new wxStaticBoxSizer(wxVERTICAL, right_pane, "Hardware Stack ($0100)");
    lb_stack_ = new wxListBox(right_pane, wxID_ANY);
    lb_stack_->SetFont(mono_ui_font(-1));
    stack_box->Add(lb_stack_, 1, wxEXPAND | wxALL, 4);

    auto* bp_box = new wxStaticBoxSizer(wxVERTICAL, right_pane, "Breakpoints");
    auto* bp_row = new wxBoxSizer(wxHORIZONTAL);
    txt_bp_addr_ = new wxTextCtrl(right_pane, wxID_ANY, "8000", wxDefaultPosition, {72, -1}, wxTE_PROCESS_ENTER);
    txt_bp_addr_->SetFont(mono_ui_font(-1));
    auto* btn_bp_toggle = new wxButton(right_pane, wxID_ANY, "+/-", wxDefaultPosition, {44, -1});
    auto* btn_bp_clear = new wxButton(right_pane, wxID_ANY, "Clear", wxDefaultPosition, {56, -1});
    bp_row->Add(txt_bp_addr_, 1, wxRIGHT, 4);
    bp_row->Add(btn_bp_toggle, 0, wxRIGHT, 4);
    bp_row->Add(btn_bp_clear, 0);
    lb_breakpoints_ = new wxListBox(right_pane, wxID_ANY, wxDefaultPosition, {-1, 90});
    lb_breakpoints_->SetFont(mono_ui_font(-1));
    bp_box->Add(bp_row, 0, wxEXPAND | wxALL, 4);
    bp_box->Add(lb_breakpoints_, 0, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, 4);

    right_sizer->Add(stack_box, 1, wxEXPAND | wxLEFT | wxBOTTOM, 6);
    right_sizer->Add(bp_box, 0, wxEXPAND | wxLEFT, 6);
    right_pane->SetSizer(right_sizer);

    split->SplitVertically(lv_disasm_, right_pane, -210);

    root->Add(ctrl_row, 0, wxEXPAND | wxALL, 8);
    root->Add(reg_box, 0, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, 8);
    root->Add(split, 1, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, 8);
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
    btn_step_over->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { step_over(); });

    btn_trace_->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { toggle_trace(); });
    btn_bp_toggle->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { add_or_remove_breakpoint(); });
    txt_bp_addr_->Bind(wxEVT_TEXT_ENTER, [this](wxCommandEvent&) { add_or_remove_breakpoint(); });
    btn_bp_clear->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) {
        breakpoints_.clear();
        breakpoints_dirty_ = true;
        refresh_view();
    });
    lv_disasm_->Bind(wxEVT_LIST_ITEM_ACTIVATED, [this](wxListEvent& ev) {
        const long idx = ev.GetIndex();
        if (idx >= 0) {
            const wxString pc_txt = lv_disasm_->GetItemText(idx, 1);
            txt_bp_addr_->SetValue(pc_txt);
            add_or_remove_breakpoint();
        }
    });
    lb_breakpoints_->Bind(wxEVT_LISTBOX_DCLICK, [this](wxCommandEvent&) {
        const auto sel = lb_breakpoints_->GetStringSelection();
        if (!sel.empty()) {
            txt_bp_addr_->SetValue(sel);
            add_or_remove_breakpoint();
        }
    });

    bind_hide_on_close(this);
}

void CpuDebuggerWindow::step_over() {
    auto* sys = host_.system();
    if (!sys) return;
    const auto d = sys->debug_state();
    const auto op = sys->disassemble(d.pc);
    const auto opcode = sys->debug_read(MemorySpace::Cpu, d.pc);
    if (opcode == 0x20 || (sys->is_snes() && opcode == 0x22)) {
        temp_step_over_bp_ = (d.pc & 0xff0000u) | ((d.pc + op.size) & 0xffffu);
        notify_resumed();
        host_.set_paused(false);
        return;
    }
    host_.set_paused(true);
    sys->step(Step::Instruction);
    hit_pc_.reset();
    if (host_.on_frame_stepped) host_.on_frame_stepped();
    refresh_view();
}

InstructionHook CpuDebuggerWindow::instruction_hook(bool& paused_flag) {
    if (breakpoints_.empty() && !temp_step_over_bp_ && !trace_stream_.is_open()) return {};
    return [this, &paused_flag](const DebugState& d) {
        if (temp_step_over_bp_ && *temp_step_over_bp_ == d.pc) {
            temp_step_over_bp_.reset();
            paused_flag = true;
            hit_pc_ = d.pc;
            return false;
        }
        if (breakpoints_.contains(d.pc) && skip_pc_ != d.pc) {
            paused_flag = true;
            hit_pc_ = d.pc;
            Show();
            return false;
        }
        skip_pc_.reset();
        if (trace_stream_.is_open()) {
            if (auto* sys = host_.system()) {
                char line[160]{};
                const auto op = sys->disassemble(d.pc);
                std::snprintf(line, sizeof line, sys->is_snes()
                    ? "%06X  %-20s A:%04X X:%04X Y:%04X S:%04X P:%02X PPU:%3d,%3d MCLK:%llu"
                    : "%04X  %-20s A:%02X X:%02X Y:%02X S:%02X P:%02X PPU:%3d,%3d CYC:%llu",
                    d.pc, op.text.c_str(), d.a, d.x, d.y, d.sp, d.status, d.scanline, d.dot,
                    static_cast<unsigned long long>(d.cycles));
                trace_stream_ << line << '\n';
            }
        }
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
    temp_step_over_bp_.reset();
    breakpoints_.clear();
    breakpoints_dirty_ = true;
    refresh_view();
}

void CpuDebuggerWindow::toggle_trace() {
    if (trace_stream_.is_open()) {
        trace_stream_.close();
        btn_trace_->SetLabel("Record Trace");
        return;
    }
    std::error_code ec;
    std::filesystem::create_directories(host_.config_home, ec);
    const auto trace_path = host_.config_home / "trace.log";
    trace_stream_.open(trace_path, std::ios::out | std::ios::trunc);
    if (!trace_stream_) {
        wxMessageBox("Could not create trace log at " + wx_from_path(trace_path), "Trace Error", wxOK | wxICON_ERROR, this);
        return;
    }
    btn_trace_->SetLabel("Stop Trace");
}

void CpuDebuggerWindow::add_or_remove_breakpoint() {
    std::uint32_t addr{};
    if (!parse_hex_u32(txt_bp_addr_->GetValue(), addr)) return;
    const auto* sys = host_.system();
    addr &= (sys && sys->is_snes()) ? 0xffffffu : 0xffffu;
    if (!breakpoints_.erase(addr)) breakpoints_.insert(addr);
    breakpoints_dirty_ = true;
    refresh_view();
}

void CpuDebuggerWindow::refresh_view() {
    auto* sys = host_.system();
    if (!sys) {
        if (lbl_regs_->GetLabel() != "No cartridge loaded") {
            lbl_regs_->SetLabel("No cartridge loaded");
            lbl_timing_->SetLabel("");
            lv_disasm_->DeleteAllItems();
            lb_stack_->Clear();
        }
        return;
    }

    const wxString want_btn = host_.is_paused() ? "Resume" : "Pause";
    if (btn_run_pause_->GetLabel() != want_btn) btn_run_pause_->SetLabel(want_btn);

    const auto d = sys->debug_state();
    static constexpr const char* snes_f[]{"N", "V", "M", "X", "D", "I", "Z", "C"};
    static constexpr const char* nes_f[]{"N", "V", "-", "B", "D", "I", "Z", "C"};
    for (int i = 0; i < 8; ++i) {
        const wxString flbl = sys->is_snes() ? snes_f[i] : nes_f[i];
        if (cb_flags_[i]->GetLabel() != flbl) cb_flags_[i]->SetLabel(flbl);
        const bool fval = (d.status & (128 >> i)) != 0;
        if (cb_flags_[i]->GetValue() != fval) cb_flags_[i]->SetValue(fval);
    }

    char reg_buf[160]{};
    std::snprintf(reg_buf, sizeof reg_buf, sys->is_snes()
        ? "PC:$%06X   A:$%04X   X:$%04X   Y:$%04X   SP:$%04X   P:$%02X"
        : "PC:$%04X   A:$%02X   X:$%02X   Y:$%02X   SP:$%02X   P:$%02X",
        d.pc, d.a, d.x, d.y, d.sp, d.status);
    const wxString reg_str = wxString::FromAscii(reg_buf);
    if (lbl_regs_->GetLabel() != reg_str) lbl_regs_->SetLabel(reg_str);

    char ext_buf[160]{};
    if (sys->is_snes()) {
        std::snprintf(ext_buf, sizeof ext_buf, "DB:%02X  DP:%04X  PB:%02X  E:%d  |  Scanline:%3d  Dot:%3d  |  Frame:%llu",
                      d.data_bank, d.direct, d.program_bank, d.emulation, d.scanline, d.dot,
                      static_cast<unsigned long long>(d.frames));
    } else {
        const auto banks = sys->prg_banks();
        std::snprintf(ext_buf, sizeof ext_buf, "Mapper:%u  PRG:[%u,%u,%u,%u]  |  Scanline:%3d  Dot:%3d  |  Frame:%llu  Cycles:%llu",
                      sys->mapper(), banks[0], banks[1], banks[2], banks[3], d.scanline, d.dot,
                      static_cast<unsigned long long>(d.frames), static_cast<unsigned long long>(d.cycles));
    }
    const wxString ext_str = wxString::FromAscii(ext_buf);
    if (lbl_timing_->GetLabel() != ext_str) lbl_timing_->SetLabel(ext_str);

    lv_disasm_->Freeze();
    const bool reuse_rows = (lv_disasm_->GetItemCount() == 24);
    if (!reuse_rows) lv_disasm_->DeleteAllItems();
    auto start = d.pc;
    CpuWidths widths{d.accumulator8, d.index8, d.emulation};
    for (int back = 0; !sys->is_snes() && back < 4; ++back) {
        for (unsigned len = 3; len > 0; --len) {
            const auto cand = static_cast<std::uint16_t>(start - len);
            if (sys->disassemble(cand).size == len) { start = cand; break; }
        }
    }
    long pc_row = -1;
    static constexpr char kHex[] = "0123456789ABCDEF";
    for (long i = 0; i < 24; ++i) {
        const auto op = sys->disassemble(start, &widths);
        widths = op.next_widths;
        char mark_buf[4]{};
        int mi = 0;
        if (breakpoints_.contains(start)) mark_buf[mi++] = '*';
        if (start == d.pc) mark_buf[mi++] = '>';
        const wxString marker = wxString::FromAscii(mark_buf);

        char pc_buf[12]{};
        std::snprintf(pc_buf, sizeof pc_buf, sys->is_snes() ? "$%06X" : "$%04X", start);
        const wxString pc_str = wxString::FromAscii(pc_buf);

        char bytes_buf[16]{};
        const unsigned nbytes = std::clamp(op.size, 1u, 4u);
        for (unsigned b = 0; b < nbytes; ++b) {
            const auto v = sys->debug_read(MemorySpace::Cpu, start + b);
            bytes_buf[b * 3 + 0] = kHex[v >> 4];
            bytes_buf[b * 3 + 1] = kHex[v & 15];
            bytes_buf[b * 3 + 2] = ' ';
        }
        const wxString bytes_str = wxString::FromAscii(bytes_buf);
        const wxString op_str = wx_utf8(op.text);

        if (reuse_rows) {
            if (lv_disasm_->GetItemText(i, 0) != marker) lv_disasm_->SetItem(i, 0, marker);
            if (lv_disasm_->GetItemText(i, 1) != pc_str) lv_disasm_->SetItem(i, 1, pc_str);
            if (lv_disasm_->GetItemText(i, 2) != bytes_str) lv_disasm_->SetItem(i, 2, bytes_str);
            if (lv_disasm_->GetItemText(i, 3) != op_str) lv_disasm_->SetItem(i, 3, op_str);
        } else {
            const long row = lv_disasm_->InsertItem(i, marker);
            lv_disasm_->SetItem(row, 1, pc_str);
            lv_disasm_->SetItem(row, 2, bytes_str);
            lv_disasm_->SetItem(row, 3, op_str);
        }
        if (start == d.pc) pc_row = i;
        start = (start & 0xff0000u) | ((start + std::max(1u, op.size)) & 0xffffu);
    }
    if (pc_row >= 0 && lv_disasm_->GetFirstSelected() != pc_row) {
        lv_disasm_->Select(pc_row);
        lv_disasm_->EnsureVisible(pc_row);
    }
    lv_disasm_->Thaw();

    const bool reuse_stack = (lb_stack_->GetCount() == 16);
    lb_stack_->Freeze();
    if (!reuse_stack) lb_stack_->Clear();
    const std::uint32_t sp_base = sys->is_snes() ? d.sp : (0x0100u | (d.sp & 0xffu));
    for (unsigned off = 1; off <= 16; ++off) {
        const std::uint32_t addr = sys->is_snes() ? ((sp_base + off) & 0xffffu) : (0x0100u | ((d.sp + off) & 0xffu));
        const auto val = sys->debug_read(MemorySpace::Cpu, addr);
        char st_buf[24]{};
        std::snprintf(st_buf, sizeof st_buf, "$%04X:  $%02X", addr, val);
        const wxString st_str = wxString::FromAscii(st_buf);
        if (reuse_stack) {
            if (lb_stack_->GetString(off - 1) != st_str) lb_stack_->SetString(off - 1, st_str);
        } else {
            lb_stack_->Append(st_str);
        }
    }
    lb_stack_->Thaw();

    if (breakpoints_dirty_) {
        breakpoints_dirty_ = false;
        lb_breakpoints_->Freeze();
        lb_breakpoints_->Clear();
        for (const auto bp : breakpoints_) {
            lb_breakpoints_->Append(wxString::Format(sys->is_snes() ? "$%06X" : "$%04X", bp));
        }
        lb_breakpoints_->Thaw();
    }
}

MemoryViewerWindow::MemoryViewerWindow(wxWindow* parent, EmulatorHostBridge host)
    : wxFrame(parent, wxID_ANY, "Memory Inspector", wxDefaultPosition, {760, 560}, wxDEFAULT_FRAME_STYLE),
      host_(std::move(host)) {
    SetMinSize({620, 440});
    auto* panel = new wxPanel(this, wxID_ANY);
    auto* root = new wxBoxSizer(wxVERTICAL);

    auto* nav = new wxBoxSizer(wxHORIZONTAL);
    ch_space_ = new wxChoice(panel, wxID_ANY);
    populate_spaces(false);
    txt_goto_ = new wxTextCtrl(panel, wxID_ANY, "0000", wxDefaultPosition, {76, -1}, wxTE_PROCESS_ENTER);
    txt_goto_->SetFont(mono_ui_font(0));
    auto* btn_prev = new wxButton(panel, wxID_ANY, "-0x100");
    auto* btn_next = new wxButton(panel, wxID_ANY, "+0x100");
    txt_search_ = new wxTextCtrl(panel, wxID_ANY, wxEmptyString, wxDefaultPosition, {120, -1}, wxTE_PROCESS_ENTER);
    txt_search_->SetHint("Hex e.g. A9 00");
    auto* btn_find = new wxButton(panel, wxID_ANY, "Find");
    auto* btn_dump = new wxButton(panel, wxID_ANY, "Dump...");

    nav->Add(new wxStaticText(panel, wxID_ANY, "Space:"), 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, 4);
    nav->Add(ch_space_, 0, wxRIGHT, 10);
    nav->Add(new wxStaticText(panel, wxID_ANY, "Addr:"), 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, 4);
    nav->Add(txt_goto_, 0, wxRIGHT, 4);
    nav->Add(btn_prev, 0, wxRIGHT, 2);
    nav->Add(btn_next, 0, wxRIGHT, 10);
    nav->Add(txt_search_, 1, wxRIGHT, 4);
    nav->Add(btn_find, 0, wxRIGHT, 8);
    nav->Add(btn_dump, 0);

    auto* split = new wxSplitterWindow(panel, wxID_ANY, wxDefaultPosition, wxDefaultSize,
                                       wxSP_LIVE_UPDATE | wxSP_3DSASH);
    split->SetMinimumPaneSize(170);
    split->SetSashGravity(0.72);

    txt_hex_dump_ = new wxTextCtrl(split, wxID_ANY, wxEmptyString, wxDefaultPosition, wxDefaultSize,
                                   wxTE_MULTILINE | wxTE_READONLY | wxHSCROLL);
    txt_hex_dump_->SetFont(mono_ui_font(0));

    auto* watch_pane = new wxPanel(split, wxID_ANY);
    auto* watch_sizer = new wxBoxSizer(wxVERTICAL);
    auto* watch_box = new wxStaticBoxSizer(wxVERTICAL, watch_pane, "Pinned Watch Addresses");
    auto* w_row = new wxBoxSizer(wxHORIZONTAL);
    txt_watch_addr_ = new wxTextCtrl(watch_pane, wxID_ANY, "0000", wxDefaultPosition, {72, -1}, wxTE_PROCESS_ENTER);
    txt_watch_addr_->SetFont(mono_ui_font(-1));
    auto* btn_w_add = new wxButton(watch_pane, wxID_ANY, "+/-", wxDefaultPosition, {44, -1});
    auto* btn_w_clr = new wxButton(watch_pane, wxID_ANY, "Clear", wxDefaultPosition, {56, -1});
    w_row->Add(txt_watch_addr_, 1, wxRIGHT, 4);
    w_row->Add(btn_w_add, 0, wxRIGHT, 4);
    w_row->Add(btn_w_clr, 0);

    lv_watches_ = new wxListView(watch_pane, wxID_ANY, wxDefaultPosition, wxDefaultSize, wxLC_REPORT | wxLC_SINGLE_SEL);
    lv_watches_->SetFont(mono_ui_font(-1));
    lv_watches_->AppendColumn("Addr", wxLIST_FORMAT_LEFT, 68);
    lv_watches_->AppendColumn("Hex", wxLIST_FORMAT_LEFT, 48);
    lv_watches_->AppendColumn("Dec", wxLIST_FORMAT_RIGHT, 52);

    watch_box->Add(w_row, 0, wxEXPAND | wxALL, 4);
    watch_box->Add(lv_watches_, 1, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, 4);
    watch_sizer->Add(watch_box, 1, wxEXPAND | wxLEFT, 6);
    watch_pane->SetSizer(watch_sizer);

    split->SplitVertically(txt_hex_dump_, watch_pane, -205);

    auto* poke_box = new wxStaticBoxSizer(wxHORIZONTAL, panel, "Write Memory Byte");
    txt_poke_addr_ = new wxTextCtrl(panel, wxID_ANY, "0000", wxDefaultPosition, {84, -1});
    txt_poke_val_ = new wxTextCtrl(panel, wxID_ANY, "00", wxDefaultPosition, {54, -1}, wxTE_PROCESS_ENTER);
    txt_poke_addr_->SetFont(mono_ui_font(0));
    txt_poke_val_->SetFont(mono_ui_font(0));
    auto* btn_write = new wxButton(panel, wxID_ANY, "Write");
    lbl_status_ = new wxStaticText(panel, wxID_ANY, "Ready");

    poke_box->Add(new wxStaticText(panel, wxID_ANY, "Address:"), 0, wxALIGN_CENTER_VERTICAL | wxALL, 6);
    poke_box->Add(txt_poke_addr_, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, 10);
    poke_box->Add(new wxStaticText(panel, wxID_ANY, "Hex Value:"), 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, 6);
    poke_box->Add(txt_poke_val_, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, 10);
    poke_box->Add(btn_write, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, 12);
    poke_box->Add(lbl_status_, 1, wxALIGN_CENTER_VERTICAL);

    root->Add(nav, 0, wxEXPAND | wxALL, 8);
    root->Add(split, 1, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, 8);
    root->Add(poke_box, 0, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, 8);
    panel->SetSizer(root);

    auto* outer = new wxBoxSizer(wxVERTICAL);
    outer->Add(panel, 1, wxEXPAND);
    SetSizer(outer);

    ch_space_->Bind(wxEVT_CHOICE, [this](wxCommandEvent&) {
        space_index_ = std::max(0, ch_space_->GetSelection());
        base_addr_ = 0;
        txt_goto_->SetValue("0000");
        refresh_view();
    });
    txt_goto_->Bind(wxEVT_TEXT_ENTER, [this](wxCommandEvent&) {
        std::uint32_t v{};
        if (parse_hex_u32(txt_goto_->GetValue(), v)) {
            base_addr_ = v & ~15u;
            refresh_view();
        }
    });
    btn_prev->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) {
        base_addr_ = base_addr_ >= 0x100u ? base_addr_ - 0x100u : 0u;
        txt_goto_->SetValue(wxString::Format("%04X", base_addr_));
        refresh_view();
    });
    btn_next->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) {
        base_addr_ += 0x100u;
        txt_goto_->SetValue(wxString::Format("%04X", base_addr_));
        refresh_view();
    });
    btn_find->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { find_pattern(); });
    txt_search_->Bind(wxEVT_TEXT_ENTER, [this](wxCommandEvent&) { find_pattern(); });

    const auto toggle_watch = [this](wxCommandEvent&) {
        std::uint32_t a{};
        if (!parse_hex_u32(txt_watch_addr_->GetValue(), a)) return;
        auto it = std::find(watches_.begin(), watches_.end(), a);
        if (it != watches_.end()) watches_.erase(it);
        else watches_.push_back(a);
        std::sort(watches_.begin(), watches_.end());
        refresh_view();
    };
    btn_w_add->Bind(wxEVT_BUTTON, toggle_watch);
    txt_watch_addr_->Bind(wxEVT_TEXT_ENTER, toggle_watch);
    btn_w_clr->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { watches_.clear(); refresh_view(); });
    lv_watches_->Bind(wxEVT_LIST_ITEM_SELECTED, [this](wxListEvent& ev) {
        const long r = ev.GetIndex();
        if (r >= 0 && static_cast<std::size_t>(r) < watches_.size()) {
            txt_poke_addr_->SetValue(wxString::Format("%04X", watches_[static_cast<std::size_t>(r)]));
        }
    });

    const auto do_poke = [this](wxCommandEvent&) {
        auto* sys = host_.system();
        if (!sys) return;
        std::uint32_t a{}, v{};
        if (!parse_hex_u32(txt_poke_addr_->GetValue(), a) || !parse_hex_u32(txt_poke_val_->GetValue(), v) || v > 0xff) {
            lbl_status_->SetLabel("Invalid hex address or byte");
            return;
        }
        const MemorySpace spaces_nes[]{MemorySpace::Cpu, MemorySpace::Wram, MemorySpace::Ppu, MemorySpace::Oam, MemorySpace::Palette};
        const MemorySpace spaces_snes[]{MemorySpace::Cpu, MemorySpace::Wram, MemorySpace::Ppu, MemorySpace::Oam, MemorySpace::Palette, MemorySpace::Aram};
        const auto sp = sys->is_snes() ? spaces_snes[std::clamp(space_index_, 0, 5)] : spaces_nes[std::clamp(space_index_, 0, 4)];
        if (sys->debug_write(sp, a, static_cast<std::uint8_t>(v))) {
            lbl_status_->SetLabel(wxString::Format("Wrote $%02X to $%04X", v, a));
            refresh_view();
        } else {
            lbl_status_->SetLabel("Address is read-only in this space");
        }
    };
    btn_write->Bind(wxEVT_BUTTON, do_poke);
    txt_poke_val_->Bind(wxEVT_TEXT_ENTER, do_poke);

    btn_dump->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) {
        auto* sys = host_.system();
        if (!sys) return;
        wxFileDialog dlg(this, "Save Memory Region Dump", wxEmptyString, "memory_dump.bin",
                         "Binary files (*.bin)|*.bin", wxFD_SAVE | wxFD_OVERWRITE_PROMPT);
        if (dlg.ShowModal() != wxID_OK) return;
        const MemorySpace spaces_nes[]{MemorySpace::Cpu, MemorySpace::Wram, MemorySpace::Ppu, MemorySpace::Oam, MemorySpace::Palette};
        const MemorySpace spaces_snes[]{MemorySpace::Cpu, MemorySpace::Wram, MemorySpace::Ppu, MemorySpace::Oam, MemorySpace::Palette, MemorySpace::Aram};
        const auto sp = sys->is_snes() ? spaces_snes[std::clamp(space_index_, 0, 5)] : spaces_nes[std::clamp(space_index_, 0, 4)];
        const auto bytes = dump_memory_space(*sys, sp);
        write_battery_file(path_from_wx(dlg.GetPath()), bytes);
        lbl_status_->SetLabel(wxString::Format("Saved %zu bytes", bytes.size()));
    });

    bind_hide_on_close(this);
}

void MemoryViewerWindow::find_pattern() {
    auto* sys = host_.system();
    if (!sys) return;
    std::istringstream iss(txt_search_->GetValue().ToStdString());
    std::vector<std::uint8_t> needle;
    std::string tok;
    while (iss >> tok) {
        std::uint32_t b{};
        if (!parse_hex_u32(tok, b) || b > 0xff) {
            lbl_status_->SetLabel("Enter space-separated hex bytes (e.g. A9 00 8D)");
            return;
        }
        needle.push_back(static_cast<std::uint8_t>(b));
    }
    if (needle.empty()) return;

    const MemorySpace spaces_nes[]{MemorySpace::Cpu, MemorySpace::Wram, MemorySpace::Ppu, MemorySpace::Oam, MemorySpace::Palette};
    const MemorySpace spaces_snes[]{MemorySpace::Cpu, MemorySpace::Wram, MemorySpace::Ppu, MemorySpace::Oam, MemorySpace::Palette, MemorySpace::Aram};
    const auto sp = sys->is_snes() ? spaces_snes[std::clamp(space_index_, 0, 5)] : spaces_nes[std::clamp(space_index_, 0, 4)];
    const auto hay = dump_memory_space(*sys, sp);
    if (needle.size() > hay.size()) return;

    const std::size_t start_off = (base_addr_ + 16 < hay.size()) ? (base_addr_ + 16) : 0;
    for (int pass = 0; pass < 2; ++pass) {
        const std::size_t from = pass == 0 ? start_off : 0;
        const std::size_t to = pass == 0 ? hay.size() : start_off;
        if (from + needle.size() > to) continue;
        const auto it = std::search(hay.begin() + static_cast<std::ptrdiff_t>(from),
                                    hay.begin() + static_cast<std::ptrdiff_t>(to),
                                    needle.begin(), needle.end());
        if (it != hay.begin() + static_cast<std::ptrdiff_t>(to)) {
            const auto found = static_cast<std::uint32_t>(it - hay.begin());
            base_addr_ = found & ~15u;
            txt_goto_->SetValue(wxString::Format("%04X", base_addr_));
            lbl_status_->SetLabel(wxString::Format("Found match at $%04X", found));
            refresh_view();
            return;
        }
    }
    lbl_status_->SetLabel("Pattern not found in region");
}

void MemoryViewerWindow::populate_spaces(bool is_snes) {
    ch_space_->Clear();
    ch_space_->Append("CPU Bus");
    ch_space_->Append("Console WRAM");
    ch_space_->Append(is_snes ? "PPU VRAM (64 KiB)" : "PPU Bus ($0000-$3FFF)");
    ch_space_->Append("Sprite OAM");
    ch_space_->Append(is_snes ? "CGRAM Palettes" : "PPU Palettes");
    if (is_snes) ch_space_->Append("SPC700 Audio RAM");
    space_index_ = std::min(space_index_, static_cast<int>(ch_space_->GetCount()) - 1);
    ch_space_->SetSelection(space_index_);
}

void MemoryViewerWindow::refresh_view() {
    auto* sys = host_.system();
    if (!sys) {
        if (last_hex_dump_ != "<empty>") {
            last_hex_dump_ = "<empty>";
            txt_hex_dump_->ChangeValue("Load a cartridge to inspect live memory.");
        }
        return;
    }
    if (sys->is_snes() != last_is_snes_) {
        last_is_snes_ = sys->is_snes();
        populate_spaces(last_is_snes_);
    }

    constexpr std::uint32_t nes_limits[]{0xffffu, 0x7ffu, 0x3fffu, 0xffu, 0x1fu};
    constexpr std::uint32_t snes_limits[]{0xffffffu, 0x1ffffu, 0xffffu, 0x21fu, 0x1ffu, 0xffffu};
    constexpr MemorySpace nes_spaces[]{MemorySpace::Cpu, MemorySpace::Wram, MemorySpace::Ppu, MemorySpace::Oam, MemorySpace::Palette};
    constexpr MemorySpace snes_spaces[]{MemorySpace::Cpu, MemorySpace::Wram, MemorySpace::Ppu, MemorySpace::Oam, MemorySpace::Palette, MemorySpace::Aram};

    const auto sp = sys->is_snes() ? snes_spaces[std::clamp(space_index_, 0, 5)] : nes_spaces[std::clamp(space_index_, 0, 4)];
    const auto limit = sys->is_snes() ? snes_limits[std::clamp(space_index_, 0, 5)] : nes_limits[std::clamp(space_index_, 0, 4)];
    base_addr_ = std::min(base_addr_, limit) & ~15u;

    static constexpr char kHex[] = "0123456789ABCDEF";
    std::string out;
    out.reserve(1500);
    out += "Offset    00 01 02 03 04 05 06 07  08 09 0A 0B 0C 0D 0E 0F   ASCII\n"
           "-----------------------------------------------------------------------------\n";

    const std::uint32_t end = static_cast<std::uint32_t>(
        std::min<std::uint64_t>(static_cast<std::uint64_t>(limit) + 1, static_cast<std::uint64_t>(base_addr_) + 256));
    for (std::uint32_t row = base_addr_; row < end; row += 16) {
        char hdr[16]{};
        std::snprintf(hdr, sizeof hdr, sys->is_snes() ? "%06X:   " : "  %04X:   ", row);
        out += hdr;
        char ascii[17]{};
        for (std::uint32_t c = 0; c < 16; ++c) {
            if (c == 8) out.push_back(' ');
            if (row + c <= limit) {
                const auto b = sys->debug_read(sp, row + c);
                out.push_back(kHex[b >> 4]);
                out.push_back(kHex[b & 15]);
                out.push_back(' ');
                ascii[c] = (b >= 32 && b <= 126) ? static_cast<char>(b) : '.';
            } else {
                out.append("   ", 3);
                ascii[c] = ' ';
            }
        }
        out.append("  ", 2);
        out.append(ascii, 16);
        out.push_back('\n');
    }
    if (out != last_hex_dump_) {
        last_hex_dump_ = std::move(out);
        txt_hex_dump_->ChangeValue(last_hex_dump_);
    }

    const bool reuse_watches = (lv_watches_->GetItemCount() == static_cast<int>(watches_.size()));
    lv_watches_->Freeze();
    if (!reuse_watches) lv_watches_->DeleteAllItems();
    for (std::size_t i = 0; i < watches_.size(); ++i) {
        const auto a = watches_[i] & limit;
        const auto b = sys->debug_read(sp, a);
        const auto r = static_cast<long>(i);
        const wxString astr = wxString::Format("$%04X", a);
        const wxString hstr = wxString::Format("$%02X", b);
        const wxString dstr = wxString::Format("%u", b);
        if (reuse_watches) {
            if (lv_watches_->GetItemText(r, 0) != astr) lv_watches_->SetItem(r, 0, astr);
            if (lv_watches_->GetItemText(r, 1) != hstr) lv_watches_->SetItem(r, 1, hstr);
            if (lv_watches_->GetItemText(r, 2) != dstr) lv_watches_->SetItem(r, 2, dstr);
        } else {
            const long ins = lv_watches_->InsertItem(r, astr);
            lv_watches_->SetItem(ins, 1, hstr);
            lv_watches_->SetItem(ins, 2, dstr);
        }
    }
    lv_watches_->Thaw();
}

PpuViewerWindow::PpuViewerWindow(wxWindow* parent, EmulatorHostBridge host)
    : wxFrame(parent, wxID_ANY, "PPU Visual Inspector", wxDefaultPosition, {740, 620}, wxDEFAULT_FRAME_STYLE),
      host_(std::move(host)) {
    SetMinSize({600, 460});
    auto* panel = new wxPanel(this, wxID_ANY);
    auto* root = new wxBoxSizer(wxVERTICAL);

    auto* bar = new wxBoxSizer(wxHORIZONTAL);
    lbl_video_state_ = new wxStaticText(panel, wxID_ANY, "PPU Idle", wxDefaultPosition, {220, -1}, wxST_NO_AUTORESIZE);
    wxArrayString layers;
    layers.Add("BG1"); layers.Add("BG2"); layers.Add("BG3"); layers.Add("BG4");
    ch_bg_layer_ = new wxChoice(panel, wxID_ANY, wxDefaultPosition, wxDefaultSize, layers);
    ch_bg_layer_->SetSelection(0);
    sl_palette_ = new wxSlider(panel, wxID_ANY, 0, 0, 7, wxDefaultPosition, {100, -1});
    cb_grid_ = new wxCheckBox(panel, wxID_ANY, "8x8 Grid");
    auto* btn_export_png = new wxButton(panel, wxID_ANY, "Export PNG...");

    bar->Add(lbl_video_state_, 1, wxALIGN_CENTER_VERTICAL | wxRIGHT, 8);
    bar->Add(new wxStaticText(panel, wxID_ANY, "Layer:"), 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, 4);
    bar->Add(ch_bg_layer_, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, 8);
    bar->Add(new wxStaticText(panel, wxID_ANY, "Pal:"), 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, 4);
    bar->Add(sl_palette_, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, 8);
    bar->Add(cb_grid_, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, 8);
    bar->Add(btn_export_png, 0, wxALIGN_CENTER_VERTICAL);

    tabs_ = new wxNotebook(panel, wxID_ANY);

    auto* p_pat = new wxPanel(tabs_, wxID_ANY);
    auto* s_pat = new wxBoxSizer(wxVERTICAL);
    canvas_patterns_ = new ImagePreviewCanvas(p_pat, [this](int x, int y, std::uint8_t r, std::uint8_t g, std::uint8_t b) {
        const int table = x >= 128 ? 1 : 0;
        const int tx = (x % 128) / 8;
        const int ty = y / 8;
        const int tile_idx = ty * 16 + tx;
        lbl_hover_info_->SetLabel(wxString::Format(
            "Pattern Table %d ($%04X) | Tile $%02X (%d,%d) | RGB #%02X%02X%02X",
            table, table * 0x1000 + tile_idx * 16, tile_idx, tx, ty, r, g, b));
    });
    s_pat->Add(canvas_patterns_, 1, wxEXPAND | wxALL, 6);
    p_pat->SetSizer(s_pat);

    auto* p_nt = new wxPanel(tabs_, wxID_ANY);
    auto* s_nt = new wxBoxSizer(wxVERTICAL);
    canvas_nametables_ = new ImagePreviewCanvas(p_nt, [this](int x, int y, std::uint8_t r, std::uint8_t g, std::uint8_t b) {
        const int nt = (y >= 240 ? 2 : 0) + (x >= 256 ? 1 : 0);
        const int tx = (x % 256) / 8;
        const int ty = (y % 240) / 8;
        const int addr = 0x2000 + nt * 0x400 + ty * 32 + tx;
        lbl_hover_info_->SetLabel(wxString::Format(
            "Nametable %d ($%04X) | Cell (%2d,%2d) Pixel (%3d,%3d) | RGB #%02X%02X%02X",
            nt, addr, tx, ty, x, y, r, g, b));
    });
    s_nt->Add(canvas_nametables_, 1, wxEXPAND | wxALL, 6);
    p_nt->SetSizer(s_nt);

    auto* p_oam = new wxPanel(tabs_, wxID_ANY);
    auto* s_oam = new wxBoxSizer(wxHORIZONTAL);
    lv_oam_ = new wxListView(p_oam, wxID_ANY, wxDefaultPosition, wxDefaultSize,
                             wxLC_REPORT | wxLC_SINGLE_SEL | wxLC_HRULES);
    lv_oam_->SetFont(mono_ui_font(0));
    lv_oam_->AppendColumn("#", wxLIST_FORMAT_LEFT, 50);
    lv_oam_->AppendColumn("X", wxLIST_FORMAT_LEFT, 65);
    lv_oam_->AppendColumn("Y", wxLIST_FORMAT_LEFT, 65);
    lv_oam_->AppendColumn("Tile", wxLIST_FORMAT_LEFT, 70);
    lv_oam_->AppendColumn("Attr", wxLIST_FORMAT_LEFT, 70);
    lv_oam_->AppendColumn("Flags", wxLIST_FORMAT_LEFT, 130);

    auto* spr_side = new wxStaticBoxSizer(wxVERTICAL, p_oam, "Selected Sprite Zoom");
    wxBitmap empty_spr(96, 96, 24);
    bmp_sprite_zoom_ = new wxStaticBitmap(p_oam, wxID_ANY, empty_spr);
    lbl_sprite_detail_ = new wxStaticText(p_oam, wxID_ANY, "Select a sprite row");
    lbl_sprite_detail_->SetFont(mono_ui_font(-1));
    spr_side->Add(bmp_sprite_zoom_, 0, wxALIGN_CENTER_HORIZONTAL | wxALL, 10);
    spr_side->Add(lbl_sprite_detail_, 0, wxALL, 8);
    spr_side->AddStretchSpacer(1);

    s_oam->Add(lv_oam_, 1, wxEXPAND | wxALL, 6);
    s_oam->Add(spr_side, 0, wxEXPAND | wxTOP | wxRIGHT | wxBOTTOM, 6);
    p_oam->SetSizer(s_oam);

    auto* p_pal = new wxPanel(tabs_, wxID_ANY);
    auto* s_pal = new wxBoxSizer(wxVERTICAL);
    canvas_palettes_ = new ImagePreviewCanvas(p_pal, [this](int x, int y, std::uint8_t r, std::uint8_t g, std::uint8_t b) {
        const auto& raw = canvas_palettes_->raw();
        if (raw.width <= 0) return;
        const int col = x * 16 / std::max(1, raw.width);
        const int row = y * (raw.height >= 64 ? 16 : 2) / std::max(1, raw.height);
        const int idx = row * 16 + col;
        lbl_hover_info_->SetLabel(wxString::Format(
            "Palette Entry $%02X | Output RGB #%02X%02X%02X (%u, %u, %u)",
            idx, r, g, b, r, g, b));
    });
    txt_palette_hex_ = new wxTextCtrl(p_pal, wxID_ANY, wxEmptyString, wxDefaultPosition, {-1, 96},
                                      wxTE_MULTILINE | wxTE_READONLY);
    txt_palette_hex_->SetFont(mono_ui_font(0));
    s_pal->Add(canvas_palettes_, 1, wxEXPAND | wxALL, 6);
    s_pal->Add(txt_palette_hex_, 0, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, 6);
    p_pal->SetSizer(s_pal);

    tabs_->AddPage(p_pat, "Pattern Tables");
    tabs_->AddPage(p_nt, "Nametables");
    tabs_->AddPage(p_oam, "OAM Sprites");
    tabs_->AddPage(p_pal, "Palettes");

    lbl_hover_info_ = new wxStaticText(panel, wxID_ANY, "Hover over tiles, nametables, or palettes to inspect addresses and colors.");
    lbl_hover_info_->SetFont(mono_ui_font(-1));

    root->Add(bar, 0, wxEXPAND | wxALL, 8);
    root->Add(tabs_, 1, wxEXPAND | wxLEFT | wxRIGHT, 8);
    root->Add(lbl_hover_info_, 0, wxEXPAND | wxALL, 8);
    panel->SetSizer(root);

    auto* outer = new wxBoxSizer(wxVERTICAL);
    outer->Add(panel, 1, wxEXPAND);
    SetSizer(outer);

    sl_palette_->Bind(wxEVT_SLIDER, [this](wxCommandEvent&) {
        palette_bank_ = sl_palette_->GetValue();
        refresh_view();
    });
    ch_bg_layer_->Bind(wxEVT_CHOICE, [this](wxCommandEvent&) {
        snes_bg_layer_ = std::max(0, ch_bg_layer_->GetSelection());
        refresh_view();
    });
    cb_grid_->Bind(wxEVT_CHECKBOX, [this](wxCommandEvent&) {
        show_grid_ = cb_grid_->GetValue();
        refresh_view();
    });
    tabs_->Bind(wxEVT_NOTEBOOK_PAGE_CHANGED, [this](wxBookCtrlEvent&) { refresh_view(); });
    lv_oam_->Bind(wxEVT_LIST_ITEM_SELECTED, [this](wxListEvent& ev) {
        selected_sprite_ = std::max(0, static_cast<int>(ev.GetIndex()));
        update_selected_sprite_preview();
    });

    btn_export_png->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) {
        const int page = tabs_->GetSelection();
        const RgbaImage* target = nullptr;
        if (page == 0) target = &canvas_patterns_->raw();
        else if (page == 1) target = &canvas_nametables_->raw();
        else if (page == 3) target = &canvas_palettes_->raw();
        if (!target || target->width <= 0) {
            wxMessageBox("Select Pattern Tables, Nametables, or Palettes with a loaded ROM to export PNG.",
                         "Export PNG", wxOK | wxICON_INFORMATION, this);
            return;
        }
        wxFileDialog dlg(this, "Export PPU View as PNG", wxEmptyString, "ppu_export.png",
                         "PNG image (*.png)|*.png", wxFD_SAVE | wxFD_OVERWRITE_PROMPT);
        if (dlg.ShowModal() == wxID_OK) {
            write_png(path_from_wx(dlg.GetPath()), target->width, target->height, target->rgba);
        }
    });

    bind_hide_on_close(this);
}

void PpuViewerWindow::update_selected_sprite_preview() {
    auto* sys = host_.system();
    if (!sys || sys->is_snes()) {
        lbl_sprite_detail_->SetLabel(sys ? "SNES OAM entry" : "No ROM");
        return;
    }
    const unsigned idx = std::clamp(selected_sprite_, 0, 63);
    const unsigned sy = sys->debug_read(MemorySpace::Oam, idx * 4 + 0);
    const unsigned tile = sys->debug_read(MemorySpace::Oam, idx * 4 + 1);
    const unsigned attr = sys->debug_read(MemorySpace::Oam, idx * 4 + 2);
    const unsigned sx = sys->debug_read(MemorySpace::Oam, idx * 4 + 3);
    const unsigned pal = 4 + (attr & 3);
    const bool flip_h = (attr & 0x40) != 0;
    const bool flip_v = (attr & 0x80) != 0;

    wxBitmap bmp(96, 96, 24);
    wxMemoryDC dc(bmp);
    for (int r = 0; r < 8; ++r) {
        const int sr = flip_v ? (7 - r) : r;
        const auto lo = sys->debug_read(MemorySpace::Ppu, tile * 16 + sr);
        const auto hi = sys->debug_read(MemorySpace::Ppu, tile * 16 + sr + 8);
        for (int c = 0; c < 8; ++c) {
            const int sc = flip_h ? c : (7 - c);
            const unsigned px = ((lo >> sc) & 1u) | (((hi >> sc) & 1u) << 1);
            const std::uint8_t pentry = sys->debug_read(MemorySpace::Palette, px ? (pal * 4 + px) : 0);
            const auto col = argb_colour(sys->palette_color(pentry));
            dc.SetBrush(wxBrush(col));
            dc.SetPen(*wxTRANSPARENT_PEN);
            dc.DrawRectangle(c * 12, r * 12, 12, 12);
        }
    }
    dc.SelectObject(wxNullBitmap);
    bmp_sprite_zoom_->SetBitmap(bmp);
    lbl_sprite_detail_->SetLabel(wxString::Format(
        "Sprite #%02u\nPos: (%3u, %3u)\nTile: $%02X  Pal: %u\nFlipH:%d FlipV:%d\nBehind BG: %d",
        idx, sx, sy, tile, attr & 3, flip_h, flip_v, (attr & 0x20) != 0));
}

void PpuViewerWindow::refresh_view() {
    auto* sys = host_.system();
    if (!sys) {
        if (lbl_video_state_->GetLabel() != "No cartridge loaded")
            lbl_video_state_->SetLabel("No cartridge loaded");
        return;
    }

    const auto v = sys->video_debug();
    if (ch_bg_layer_->IsEnabled() != sys->is_snes()) ch_bg_layer_->Enable(sys->is_snes());
    const wxString vstate = sys->is_snes()
        ? wxString::Format("SNES Mode %u | %dx%d | Scroll %u,%u",
                           v.mode, sys->width(), sys->height(),
                           v.layers[snes_bg_layer_].x, v.layers[snes_bg_layer_].y)
        : wxString::Format("NES PPU | Scroll %u,%u | BG $%04X",
                           v.scroll_x, v.scroll_y, v.background_pattern);
    if (lbl_video_state_->GetLabel() != vstate) lbl_video_state_->SetLabel(vstate);

    const int tab = tabs_->GetSelection();
    if (tab == 0) {
        canvas_patterns_->set_image(sys->is_snes()
            ? render_snes_tiles(*sys, snes_bg_layer_, palette_bank_)
            : render_nes_pattern_tables(*sys, palette_bank_), std::nullopt, show_grid_);
    } else if (tab == 1) {
        if (sys->is_snes()) {
            canvas_nametables_->set_image(render_snes_tilemap(*sys, snes_bg_layer_), std::nullopt, show_grid_);
        } else {
            wxRect vp(static_cast<int>(v.scroll_x % 512), static_cast<int>(v.scroll_y % 480), 256, 240);
            canvas_nametables_->set_image(render_nes_nametables(*sys), vp, show_grid_);
        }
    } else if (tab == 2) {
        const unsigned count = sys->is_snes() ? 128u : 64u;
        const bool reuse_oam = (lv_oam_->GetItemCount() == static_cast<int>(count));
        lv_oam_->Freeze();
        if (!reuse_oam) lv_oam_->DeleteAllItems();
        for (unsigned i = 0; i < count; ++i) {
            const auto row = static_cast<long>(i);
            if (!reuse_oam) lv_oam_->InsertItem(row, wxString::Format("%02u", i));
            const auto order = sys->is_snes() ? std::array{0u, 1u, 2u, 3u} : std::array{3u, 0u, 1u, 2u};
            unsigned attr_val = 0;
            for (unsigned col = 0; col < 4; ++col) {
                unsigned val = sys->debug_read(MemorySpace::Oam, i * 4 + order[col]);
                if (col == 3) attr_val = val;
                if (sys->is_snes() && col == 0)
                    val |= ((sys->debug_read(MemorySpace::Oam, 512 + i / 4) >> ((i % 4) * 2)) & 1u) << 8;
                const wxString cstr = wxString::Format((sys->is_snes() && col == 0) ? "$%03X" : "$%02X", val);
                if (!reuse_oam || lv_oam_->GetItemText(row, static_cast<int>(col + 1)) != cstr)
                    lv_oam_->SetItem(row, static_cast<int>(col + 1), cstr);
            }
            const wxString fstr = sys->is_snes()
                ? wxString()
                : wxString::Format("P%u %s%s%s",
                    attr_val & 3u,
                    (attr_val & 0x40) ? "H " : "",
                    (attr_val & 0x80) ? "V " : "",
                    (attr_val & 0x20) ? "BG" : "FG");
            if (!reuse_oam || lv_oam_->GetItemText(row, 5) != fstr)
                lv_oam_->SetItem(row, 5, fstr);
        }
        lv_oam_->Thaw();
        update_selected_sprite_preview();
    } else if (tab == 3) {
        canvas_palettes_->set_image(render_palette_swatches(*sys));
        std::ostringstream hex;
        const unsigned total = sys->is_snes() ? 256u : 32u;
        for (unsigned i = 0; i < total; ++i) {
            if (i % 16 == 0) hex << std::hex << std::uppercase << std::setw(2) << std::setfill('0') << i << ": ";
            const unsigned vcol = sys->is_snes() ? i : sys->debug_read(MemorySpace::Palette, i);
            hex << std::hex << std::uppercase << std::setw(2) << std::setfill('0') << vcol << ' ';
            if (i % 16 == 15) hex << '\n';
        }
        const wxString pstr = wxString::FromAscii(hex.str().c_str());
        if (txt_palette_hex_->GetValue() != pstr) txt_palette_hex_->ChangeValue(pstr);
    }
}

ApuViewerWindow::ApuViewerWindow(wxWindow* parent, EmulatorHostBridge host, std::function<void()> on_mute_changed)
    : wxFrame(parent, wxID_ANY, "APU & Audio Oscilloscope", wxDefaultPosition, {560, 540}, wxDEFAULT_FRAME_STYLE),
      host_(std::move(host)),
      on_mute_changed_(std::move(on_mute_changed)) {
    SetMinSize({480, 460});
    auto* panel = new wxPanel(this, wxID_ANY);
    auto* root = new wxBoxSizer(wxVERTICAL);

    lbl_summary_ = new wxStaticText(panel, wxID_ANY, "Audio Synthesis Channels");
    root->Add(lbl_summary_, 0, wxALL, 8);

    auto* scope_box = new wxStaticBoxSizer(wxVERTICAL, panel, "Live Output Waveform (Zero-Crossing Trigger)");
    scope_canvas_ = new OscilloscopeCanvas(panel);
    scope_box->Add(scope_canvas_, 0, wxEXPAND | wxALL, 6);

    auto* box = new wxStaticBoxSizer(wxVERTICAL, panel, "Channel Mixer && Pitch Telemetry");
    for (std::size_t i = 0; i < 8; ++i) {
        auto* row = new wxBoxSizer(wxHORIZONTAL);
        ch_enable_[i] = new wxCheckBox(panel, wxID_ANY, wxString::Format("Ch %zu", i + 1), wxDefaultPosition, {100, -1});
        ch_meter_[i] = new wxGauge(panel, wxID_ANY, 100, wxDefaultPosition, {150, 16});
        ch_info_[i] = new wxStaticText(panel, wxID_ANY, "---", wxDefaultPosition, {230, -1});
        ch_info_[i]->SetFont(mono_ui_font(-1));

        ch_enable_[i]->Bind(wxEVT_CHECKBOX, [this, i](wxCommandEvent&) {
            if (!host_.settings) return;
            const auto* sys = host_.system();
            const bool is_snes = sys && sys->is_snes();
            auto& mask = is_snes ? host_.settings->snes_channel_mute : host_.settings->nes_channel_mute;
            const auto bit = static_cast<std::uint8_t>(1u << i);
            if (ch_enable_[i]->GetValue()) mask &= ~bit;
            else mask |= bit;
            if (on_mute_changed_) on_mute_changed_();
        });

        row->Add(ch_enable_[i], 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, 8);
        row->Add(ch_meter_[i], 1, wxALIGN_CENTER_VERTICAL | wxRIGHT, 10);
        row->Add(ch_info_[i], 0, wxALIGN_CENTER_VERTICAL);
        box->Add(row, 0, wxEXPAND | wxALL, 4);
    }

    auto* buf_box = new wxStaticBoxSizer(wxHORIZONTAL, panel, "Audio Ringbuffer Fill");
    buf_meter_ = new wxGauge(panel, wxID_ANY, 100);
    buf_box->Add(buf_meter_, 1, wxEXPAND | wxALL, 6);

    root->Add(scope_box, 0, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, 8);
    root->Add(box, 1, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, 8);
    root->Add(buf_box, 0, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, 8);
    panel->SetSizer(root);

    auto* outer = new wxBoxSizer(wxVERTICAL);
    outer->Add(panel, 1, wxEXPAND);
    SetSizer(outer);

    bind_hide_on_close(this);
}

void ApuViewerWindow::refresh_view() {
    auto* sys = host_.system();
    const float fill = host_.audio_buffer_fill ? host_.audio_buffer_fill() : 0.f;
    const int fill_pct = std::clamp(static_cast<int>(std::round(fill * 100.f)), 0, 100);
    if (buf_meter_->GetValue() != fill_pct) buf_meter_->SetValue(fill_pct);

    if (!sys) {
        if (lbl_summary_->GetLabel() != "No cartridge loaded")
            lbl_summary_->SetLabel("No cartridge loaded");
        return;
    }

    scope_canvas_->push_samples(sys->audio_samples(), sys->sample_channels());

    constexpr std::array<const char*, 5> nes_names{"Pulse 1", "Pulse 2", "Triangle", "Noise", "DMC"};
    const bool snes = sys->is_snes();
    const int cur_mode = snes ? 1 : 0;
    const bool mode_changed = (cur_mode != last_apu_mode_);
    last_apu_mode_ = cur_mode;

    const auto chans = sys->audio_channels();
    const auto mute_mask = host_.settings ? (snes ? host_.settings->snes_channel_mute : host_.settings->nes_channel_mute) : 0;
    const double cpu_hz = sys->console_model() == ConsoleModel::NES_PAL ? 1662607.0
                        : sys->console_model() == ConsoleModel::Dendy ? 1773448.0 : 1789773.0;

    const wxString sum_str = wxString::Format("%s Synthesis @ %u Hz", snes ? "SNES S-DSP" : "NES APU + Expansion", sys->sample_rate());
    if (lbl_summary_->GetLabel() != sum_str) lbl_summary_->SetLabel(sum_str);

    for (std::size_t i = 0; i < 8; ++i) {
        const bool active_slot = snes || i < 5;
        if (mode_changed) {
            ch_enable_[i]->Show(active_slot);
            ch_meter_[i]->Show(active_slot);
            ch_info_[i]->Show(active_slot);
        }
        if (!active_slot) continue;

        if (mode_changed) {
            ch_enable_[i]->SetLabel(snes ? wxString::Format("Voice %zu", i + 1) : wxString(nes_names[i]));
        }
        const bool want_en = (mute_mask & (1u << i)) == 0;
        if (ch_enable_[i]->GetValue() != want_en) ch_enable_[i]->SetValue(want_en);

        const int lvl = std::clamp(static_cast<int>(std::round(chans[i].level * 100.f)), 0, 100);
        if (ch_meter_[i]->GetValue() != lvl) ch_meter_[i]->SetValue(lvl);

        char ibuf[48]{};
        if (snes) {
            std::snprintf(ibuf, sizeof ibuf, "Pitch:$%04X  Env:%3u", chans[i].period, chans[i].remaining);
        } else if (i < 3 && chans[i].period >= 2 && chans[i].remaining > 0) {
            const double div = (i == 2 ? 32.0 : 16.0) * (chans[i].period + 1.0);
            const double hz = cpu_hz / div;
            const auto note = note_name_for_hz(hz);
            std::snprintf(ibuf, sizeof ibuf, "%6.1f Hz %-3s  Len:%03u", hz, note.c_str(), chans[i].remaining);
        } else {
            std::snprintf(ibuf, sizeof ibuf, "Per:%04u       Len:%03u", chans[i].period, chans[i].remaining);
        }
        const wxString istr = wxString::FromAscii(ibuf);
        if (ch_info_[i]->GetLabel() != istr) ch_info_[i]->SetLabel(istr);
    }
    if (mode_changed) Layout();
}

}
