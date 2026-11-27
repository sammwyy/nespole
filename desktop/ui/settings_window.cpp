#include "ui/settings_window.hpp"
#include "files/battery_file.hpp"
#include "files/mods.hpp"
#include "ui/wx_helpers.hpp"

#include <wx/button.h>
#include <wx/dcbuffer.h>
#include <wx/dialog.h>
#include <wx/dirdlg.h>
#include <wx/filedlg.h>
#include <wx/settings.h>
#include <wx/sizer.h>
#include <wx/statbox.h>
#include <wx/stattext.h>
#include <wx/utils.h>

#include <algorithm>
#include <cmath>
#include <unordered_set>

namespace nespole::desktop {
namespace {

constexpr std::array<const char*, 8> nes_btn_names{"A", "B", "Select", "Start", "Up", "Down", "Left", "Right"};
constexpr std::array<const char*, 12> snes_btn_names{
    "B", "Y", "Select", "Start", "Up", "Down", "Left", "Right", "A", "X", "L", "R"};
constexpr std::array<const char*, 5> nes_ch_names{"Pulse 1", "Pulse 2", "Triangle", "Noise", "DMC"};
constexpr std::array<const char*, 8> snes_ch_names{
    "SPC Voice 1", "SPC Voice 2", "SPC Voice 3", "SPC Voice 4",
    "SPC Voice 5", "SPC Voice 6", "SPC Voice 7", "SPC Voice 8"};

int normalize_captured_key(int key) {
    if (key >= 'a' && key <= 'z') return std::toupper(key);
    if (key == WXK_NUMPAD_ENTER) return WXK_RETURN;
    return key;
}

class KeyCaptureDialog final : public wxDialog {
public:
    KeyCaptureDialog(wxWindow* parent, const wxString& label, int initial)
        : wxDialog(parent, wxID_ANY, "Bind Input Key", wxDefaultPosition, {340, 150},
                   wxDEFAULT_DIALOG_STYLE | wxWANTS_CHARS),
          captured_(initial) {
        auto* sizer = new wxBoxSizer(wxVERTICAL);
        auto* prompt = new wxStaticText(this, wxID_ANY,
            "Press any key for '" + label + "'\n(or click Clear to unbind)");
        sizer->Add(prompt, 1, wxALL | wxEXPAND, 14);

        auto* row = new wxBoxSizer(wxHORIZONTAL);
        auto* clear_btn = new wxButton(this, wxID_CLEAR, "Clear");
        auto* cancel_btn = new wxButton(this, wxID_CANCEL, "Cancel");
        row->AddStretchSpacer(1);
        row->Add(clear_btn, 0, wxRIGHT, 8);
        row->Add(cancel_btn, 0);
        sizer->Add(row, 0, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, 12);
        SetSizer(sizer);

        Bind(wxEVT_CHAR_HOOK, [this](wxKeyEvent& ev) {
            const int k = normalize_captured_key(ev.GetKeyCode());
            if (k != WXK_NONE) {
                captured_ = k;
                EndModal(wxID_OK);
            }
        });
        clear_btn->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) {
            captured_ = 0;
            EndModal(wxID_OK);
        });
    }

    int captured() const { return captured_; }

private:
    int captured_;
};

}


class ControllerDiagramCanvas final : public wxPanel {
public:
    struct Hotspot {
        std::string label;
        wxRect hit;
        int* binding{};
        bool round{};
        bool turbo{};
    };

    ControllerDiagramCanvas(wxWindow* parent, DesktopSettings& settings,
                            std::function<void()> on_changed,
                            std::function<void(const wxString&)> on_status)
        : wxPanel(parent, wxID_ANY, wxDefaultPosition, {560, 226},
                  wxFULL_REPAINT_ON_RESIZE | wxWANTS_CHARS | wxBORDER_THEME),
          settings_(settings),
          on_changed_(std::move(on_changed)),
          on_status_(std::move(on_status)) {
        SetBackgroundStyle(wxBG_STYLE_PAINT);
        Bind(wxEVT_PAINT, &ControllerDiagramCanvas::OnPaint, this);
        Bind(wxEVT_SIZE, [this](wxSizeEvent& ev) { rebuild_hotspots(); Refresh(false); ev.Skip(); });
        Bind(wxEVT_MOTION, &ControllerDiagramCanvas::OnMotion, this);
        Bind(wxEVT_LEAVE_WINDOW, [this](wxMouseEvent&) {
            if (hover_idx_ != -1) { hover_idx_ = -1; Refresh(false); }
        });
        Bind(wxEVT_LEFT_DOWN, &ControllerDiagramCanvas::OnLeftDown, this);
        Bind(wxEVT_RIGHT_UP, &ControllerDiagramCanvas::OnRightUp, this);
        Bind(wxEVT_KEY_DOWN, &ControllerDiagramCanvas::OnKeyDown, this);
        Bind(wxEVT_KEY_UP, &ControllerDiagramCanvas::OnKeyUp, this);
        Bind(wxEVT_KILL_FOCUS, [this](wxFocusEvent& ev) {
            held_keys_.clear();
            if (listening_idx_ >= 0) {
                listening_idx_ = -1;
                wizard_mode_ = false;
                update_prompt();
            }
            Refresh(false);
            ev.Skip();
        });
        rebuild_hotspots();
    }

    void set_profile(int profile) {
        profile_ = std::clamp(profile, 0, 3);
        listening_idx_ = -1;
        wizard_mode_ = false;
        hover_idx_ = -1;
        rebuild_hotspots();
        update_prompt();
        Refresh(false);
    }

    void start_wizard() {
        SetFocus();
        rebuild_hotspots();
        if (spots_.empty()) return;
        wizard_mode_ = true;
        listening_idx_ = 0;
        update_prompt();
        Refresh(false);
    }

    void clear_profile_bindings() {
        const bool snes = profile_ >= 2;
        const std::size_t p = static_cast<std::size_t>(profile_ % 2);
        if (snes) {
            settings_.snes_keys[p].fill(0);
            settings_.snes_turbo_keys[p].fill(0);
        } else {
            settings_.nes_keys[p].fill(0);
            settings_.nes_turbo_keys[p].fill(0);
        }
        listening_idx_ = -1;
        wizard_mode_ = false;
        update_prompt();
        if (on_changed_) on_changed_();
        Refresh(false);
    }

private:
    void update_prompt() {
        if (!on_status_) return;
        if (listening_idx_ >= 0 && static_cast<std::size_t>(listening_idx_) < spots_.size()) {
            const auto& sp = spots_[static_cast<std::size_t>(listening_idx_)];
            on_status_(wxString::Format("Press any key for '%s'%s  (Esc to cancel)",
                wx_utf8(sp.label), wizard_mode_ ? "  [Wizard]" : ""));
        } else if (hover_idx_ >= 0 && static_cast<std::size_t>(hover_idx_) < spots_.size()) {
            const auto& sp = spots_[static_cast<std::size_t>(hover_idx_)];
            on_status_(wxString::Format("%s  ->  [%s]   (Left-click to rebind, Right-click to unbind)",
                wx_utf8(sp.label), wx_utf8(key_code_label(*sp.binding))));
        } else {
            on_status_("Click any button on the controller to bind a key, right-click to clear, or press keys to test live.");
        }
    }

    void rebuild_hotspots() {
        spots_.clear();
        const auto sz = GetClientSize();
        const bool snes = profile_ >= 2;
        const std::size_t p = static_cast<std::size_t>(profile_ % 2);

        const int cw = snes ? 470 : 456;
        const int ch = snes ? 196 : 186;
        const int x0 = std::max(8, (sz.x - cw) / 2);
        const int y0 = std::max(6, (sz.y - ch) / 2);
        body_rect_ = {x0, y0, cw, ch};

        if (!snes) {
            // NES order in wizard: Up, Down, Left, Right, Select, Start, B, A, Turbo B, Turbo A
            auto& k = settings_.nes_keys[p];
            auto& tk = settings_.nes_turbo_keys[p];
            // D-Pad cross centered around (x0 + 82, y0 + 102)
            const int dx = x0 + 46, dy = y0 + 64;
            spots_.push_back({"D-Pad Up",    {dx + 28, dy + 0,  30, 30}, &k[4], false, false});
            spots_.push_back({"D-Pad Down",  {dx + 28, dy + 58, 30, 30}, &k[5], false, false});
            spots_.push_back({"D-Pad Left",  {dx + 0,  dy + 29, 30, 30}, &k[6], false, false});
            spots_.push_back({"D-Pad Right", {dx + 56, dy + 29, 30, 30}, &k[7], false, false});

            // Select & Start pills in center recessed bay
            spots_.push_back({"Select",      {x0 + 168, y0 + 122, 52, 22}, &k[2], false, false});
            spots_.push_back({"Start",       {x0 + 232, y0 + 122, 52, 22}, &k[3], false, false});

            // Classic B & A concave buttons on right + Turbo B & Turbo A pads above them
            spots_.push_back({"B Button",    {x0 + 314, y0 + 108, 48, 48}, &k[1], true,  false});
            spots_.push_back({"A Button",    {x0 + 378, y0 + 108, 48, 48}, &k[0], true,  false});
            spots_.push_back({"Turbo B",     {x0 + 312, y0 + 54,  52, 26}, &tk[1], false, true});
            spots_.push_back({"Turbo A",     {x0 + 376, y0 + 54,  52, 26}, &tk[0], false, true});
        } else {
            // SNES: L, R, Up, Down, Left, Right, Select, Start, Y, B, X, A, Turbo Y, Turbo B, Turbo X, Turbo A
            auto& k = settings_.snes_keys[p];
            auto& tk = settings_.snes_turbo_keys[p];
            spots_.push_back({"L Shoulder",  {x0 + 38,  y0 + 6,  92, 22}, &k[10], false, false});
            spots_.push_back({"R Shoulder",  {x0 + cw - 130, y0 + 6, 92, 22}, &k[11], false, false});

            const int dx = x0 + 46, dy = y0 + 68;
            spots_.push_back({"D-Pad Up",    {dx + 28, dy + 0,  28, 28}, &k[4], false, false});
            spots_.push_back({"D-Pad Down",  {dx + 28, dy + 54, 28, 28}, &k[5], false, false});
            spots_.push_back({"D-Pad Left",  {dx + 0,  dy + 27, 28, 28}, &k[6], false, false});
            spots_.push_back({"D-Pad Right", {dx + 56, dy + 27, 28, 28}, &k[7], false, false});

            spots_.push_back({"Select",      {x0 + 172, y0 + 118, 48, 20}, &k[2], false, false});
            spots_.push_back({"Start",       {x0 + 230, y0 + 118, 48, 20}, &k[3], false, false});

            // Diamond X (top), Y (left), A (right), B (bottom)
            const int cx = x0 + 368, cy = y0 + 106;
            spots_.push_back({"Y Button",    {cx - 56, cy - 18, 36, 36}, &k[1], true, false});
            spots_.push_back({"B Button",    {cx - 18, cy + 16, 36, 36}, &k[0], true, false});
            spots_.push_back({"X Button",    {cx - 18, cy - 52, 36, 36}, &k[9], true, false});
            spots_.push_back({"A Button",    {cx + 20, cy - 18, 36, 36}, &k[8], true, false});

            // Compact Turbo row along bottom center
            spots_.push_back({"Turbo B",     {x0 + 148, y0 + 156, 44, 22}, &tk[0], false, true});
            spots_.push_back({"Turbo Y",     {x0 + 196, y0 + 156, 44, 22}, &tk[1], false, true});
            spots_.push_back({"Turbo A",     {x0 + 244, y0 + 156, 44, 22}, &tk[2], false, true});
            spots_.push_back({"Turbo X",     {x0 + 292, y0 + 156, 44, 22}, &tk[3], false, true});
        }
    }

    int hit_spot(const wxPoint& pt) const {
        for (std::size_t i = 0; i < spots_.size(); ++i) {
            if (spots_[i].hit.Contains(pt)) return static_cast<int>(i);
        }
        return -1;
    }

    void OnMotion(wxMouseEvent& ev) {
        const int idx = hit_spot(ev.GetPosition());
        if (idx != hover_idx_) {
            hover_idx_ = idx;
            SetCursor(hover_idx_ >= 0 ? wxCursor(wxCURSOR_HAND) : wxNullCursor);
            update_prompt();
            Refresh(false);
        }
        ev.Skip();
    }

    void OnLeftDown(wxMouseEvent& ev) {
        SetFocus();
        const int idx = hit_spot(ev.GetPosition());
        if (idx >= 0) {
            wizard_mode_ = false;
            listening_idx_ = idx;
        } else {
            listening_idx_ = -1;
            wizard_mode_ = false;
        }
        update_prompt();
        Refresh(false);
    }

    void OnRightUp(wxMouseEvent& ev) {
        const int idx = hit_spot(ev.GetPosition());
        if (idx >= 0 && spots_[static_cast<std::size_t>(idx)].binding) {
            *spots_[static_cast<std::size_t>(idx)].binding = 0;
            listening_idx_ = -1;
            wizard_mode_ = false;
            update_prompt();
            if (on_changed_) on_changed_();
            Refresh(false);
        }
    }

    void OnKeyDown(wxKeyEvent& ev) {
        const int k = normalize_captured_key(ev.GetKeyCode());
        if (listening_idx_ >= 0 && static_cast<std::size_t>(listening_idx_) < spots_.size()) {
            if (k == WXK_ESCAPE) {
                listening_idx_ = -1;
                wizard_mode_ = false;
            } else if (k != WXK_NONE) {
                *spots_[static_cast<std::size_t>(listening_idx_)].binding = k;
                if (on_changed_) on_changed_();
                if (wizard_mode_ && static_cast<std::size_t>(listening_idx_ + 1) < spots_.size()) {
                    ++listening_idx_;
                } else {
                    listening_idx_ = -1;
                    wizard_mode_ = false;
                }
            }
            update_prompt();
            Refresh(false);
            return;
        }
        if (k != WXK_NONE) {
            held_keys_.insert(k);
            Refresh(false);
        }
        ev.Skip();
    }

    void OnKeyUp(wxKeyEvent& ev) {
        const int k = normalize_captured_key(ev.GetKeyCode());
        if (held_keys_.erase(k)) Refresh(false);
        ev.Skip();
    }

    void OnPaint(wxPaintEvent&) {
        wxAutoBufferedPaintDC dc(this);
        const auto sz = GetClientSize();
        const wxColour win_bg = wxSystemSettings::GetColour(wxSYS_COLOUR_WINDOW);
        dc.SetBrush(wxBrush(win_bg));
        dc.SetPen(*wxTRANSPARENT_PEN);
        dc.DrawRectangle(0, 0, sz.x, sz.y);

        const bool snes = profile_ >= 2;
        const wxRect b = body_rect_;

        if (!snes) {
            // Classic NES-004 Rectangular Controller Shell
            dc.SetBrush(wxBrush(wxColour(210, 212, 216)));
            dc.SetPen(wxPen(wxColour(110, 114, 122), 2));
            dc.DrawRoundedRectangle(b, 8);

            // Inner dark charcoal faceplate
            const wxRect face(b.x + 12, b.y + 16, b.width - 24, b.height - 28);
            dc.SetBrush(wxBrush(wxColour(42, 44, 48)));
            dc.SetPen(wxPen(wxColour(25, 26, 30), 1));
            dc.DrawRoundedRectangle(face, 4);

            // Classic center horizontal silver/gray ribs + Select/Start bay
            dc.SetBrush(wxBrush(wxColour(150, 152, 158)));
            dc.SetPen(*wxTRANSPARENT_PEN);
            for (int ry : {24, 44, 64, 84}) {
                dc.DrawRoundedRectangle(b.x + 158, b.y + ry, 136, 12, 2);
            }
            // Select/Start recessed light-gray well
            dc.SetBrush(wxBrush(wxColour(198, 200, 204)));
            dc.DrawRoundedRectangle(b.x + 158, b.y + 112, 136, 42, 4);

            // Red retro accent label at top-right of faceplate
            wxFont logo_f = GetFont();
            logo_f.SetPointSize(std::max(8, logo_f.GetPointSize() - 1));
            logo_f.SetWeight(wxFONTWEIGHT_BOLD);
            dc.SetFont(logo_f);
            dc.SetTextForeground(wxColour(220, 48, 48));
            dc.DrawText(profile_ == 0 ? "NES  PORT 1" : "NES  PORT 2", b.x + 314, b.y + 24);

            // D-Pad light bezel cross + center pivot
            const int dx = b.x + 46, dy = b.y + 64;
            dc.SetBrush(wxBrush(wxColour(185, 188, 194)));
            dc.DrawRectangle(dx + 25, dy - 3, 36, 94);
            dc.DrawRectangle(dx - 3, dy + 26, 92, 36);
            dc.SetBrush(wxBrush(wxColour(54, 56, 62)));
            dc.DrawRectangle(dx + 28, dy + 29, 30, 30);

            // Light-gray square bezels around B and A
            dc.SetBrush(wxBrush(wxColour(208, 210, 214)));
            dc.DrawRoundedRectangle(b.x + 310, b.y + 104, 56, 56, 5);
            dc.DrawRoundedRectangle(b.x + 374, b.y + 104, 56, 56, 5);
        } else {
            // Classic SNS-005 Rounded SNES Controller Shell
            dc.SetBrush(wxBrush(wxColour(175, 178, 186)));
            dc.SetPen(wxPen(wxColour(105, 108, 118), 2));
            dc.DrawRoundedRectangle(b.x + 34, b.y + 2, 100, 28, 6);
            dc.DrawRoundedRectangle(b.x + b.width - 134, b.y + 2, 100, 28, 6);

            dc.SetBrush(wxBrush(wxColour(212, 214, 220)));
            dc.DrawRoundedRectangle(b.x + 56, b.y + 24, b.width - 112, b.height - 34, 18);
            dc.DrawCircle(b.x + 92, b.y + 106, 82);
            dc.DrawCircle(b.x + b.width - 92, b.y + 106, 82);
            // Re-fill center seam cleanly
            dc.SetPen(*wxTRANSPARENT_PEN);
            dc.DrawRectangle(b.x + 88, b.y + 26, b.width - 176, b.height - 38);

            // Right face dark-gray circle
            dc.SetBrush(wxBrush(wxColour(142, 145, 154)));
            dc.DrawCircle(b.x + 368, b.y + 106, 66);

            // D-Pad recessed circle + center
            dc.SetBrush(wxBrush(wxColour(192, 195, 202)));
            dc.DrawCircle(b.x + 88, b.y + 109, 54);
            dc.SetBrush(wxBrush(wxColour(58, 60, 66)));
            dc.DrawRectangle(b.x + 74, b.y + 95, 28, 28);

            wxFont logo_f = GetFont();
            logo_f.SetPointSize(std::max(8, logo_f.GetPointSize() - 1));
            logo_f.SetWeight(wxFONTWEIGHT_BOLD);
            dc.SetFont(logo_f);
            dc.SetTextForeground(wxColour(70, 72, 80));
            dc.DrawText(profile_ == 2 ? "SUPER NES  PORT 1" : "SUPER NES  PORT 2", b.x + 168, b.y + 42);
        }

        // Draw every interactive hotspot + its bound key badge
        wxFont key_f = GetFont();
        key_f.SetPointSize(std::max(8, key_f.GetPointSize() - 1));
        key_f.SetWeight(wxFONTWEIGHT_BOLD);
        dc.SetFont(key_f);

        for (std::size_t i = 0; i < spots_.size(); ++i) {
            const auto& sp = spots_[i];
            const bool is_listen = (listening_idx_ == static_cast<int>(i));
            const bool is_hover = (hover_idx_ == static_cast<int>(i));
            const int bound = sp.binding ? *sp.binding : 0;
            const bool is_pressed = bound > 0 && held_keys_.contains(bound);

            wxColour fill(62, 65, 72);
            if (sp.round) {
                if (snes && (sp.label == "X Button" || sp.label == "Y Button")) fill = wxColour(142, 126, 206);
                else if (snes) fill = wxColour(94, 68, 176);
                else fill = wxColour(208, 38, 38);
            } else if (sp.turbo) {
                fill = wxColour(178, 72, 34);
            }
            if (is_pressed) fill = wxColour(56, 208, 98);
            if (is_listen) fill = wxColour(238, 168, 34);

            const wxColour ring = is_listen ? wxColour(255, 230, 120)
                                : is_hover ? wxColour(90, 175, 255)
                                : wxColour(28, 30, 34);

            dc.SetBrush(wxBrush(fill));
            dc.SetPen(wxPen(ring, (is_listen || is_hover) ? 2 : 1));
            if (sp.round) {
                dc.DrawCircle(sp.hit.x + sp.hit.width / 2, sp.hit.y + sp.hit.height / 2, sp.hit.width / 2);
            } else {
                dc.DrawRoundedRectangle(sp.hit, sp.turbo ? 6 : 4);
            }

            wxString ktxt = is_listen ? "..." : wx_utf8(key_code_label(bound));
            if (ktxt == "Unbound") ktxt = "-";
            else if (ktxt == "Shift") ktxt = "Shf";
            else if (ktxt == "Enter") ktxt = "Ent";
            else if (ktxt == "Space") ktxt = "Spc";
            else if (ktxt == "Escape") ktxt = "Esc";
            else if (ktxt == "Backspace") ktxt = "Bksp";

            if (sp.turbo && !is_listen) ktxt = "T:" + ktxt;

            dc.SetTextForeground(*wxWHITE);
            const auto ext = dc.GetTextExtent(ktxt);
            dc.DrawText(ktxt,
                        sp.hit.x + (sp.hit.width - ext.x) / 2,
                        sp.hit.y + (sp.hit.height - ext.y) / 2);
        }
    }

    DesktopSettings& settings_;
    std::function<void()> on_changed_;
    std::function<void(const wxString&)> on_status_;
    int profile_{0};
    int hover_idx_{-1};
    int listening_idx_{-1};
    bool wizard_mode_{false};
    wxRect body_rect_{};
    std::vector<Hotspot> spots_;
    std::unordered_set<int> held_keys_;
};

SettingsCategory parse_settings_category(std::string_view name) {
    const auto n = lower_str(std::string(name));
    if (n == "audio" || n == "sound") return SettingsCategory::Audio;
    if (n == "input" || n == "controls" || n == "controllers") return SettingsCategory::Input;
    if (n == "emulation" || n == "system" || n == "console") return SettingsCategory::Emulation;
    if (n == "interface" || n == "ui" || n == "theme") return SettingsCategory::Interface;
    if (n == "gallery" || n == "library") return SettingsCategory::Library;
    if (n == "directories" || n == "folders" || n == "paths" || n == "bios") return SettingsCategory::Directories;
    return SettingsCategory::Render;
}

SettingsWindow::SettingsWindow(wxWindow* parent, DesktopSettings& settings, ChangeCallback on_change)
    : wxFrame(parent, wxID_ANY, "Preferences", wxDefaultPosition, {720, 560},
              wxDEFAULT_FRAME_STYLE),
      settings_(settings),
      on_change_(std::move(on_change)),
      gtk_themes_(discover_installed_gtk_themes()) {
    SetMinSize({620, 480});

    auto* panel = new wxPanel(this, wxID_ANY);
    auto* root = new wxBoxSizer(wxVERTICAL);

    tabs_ = new wxNotebook(panel, wxID_ANY);
    tabs_->AddPage(build_render_page(tabs_), "Video");
    tabs_->AddPage(build_audio_page(tabs_), "Audio");
    tabs_->AddPage(build_input_page(tabs_), "Input");
    tabs_->AddPage(build_emulation_page(tabs_), "Emulation");
    tabs_->AddPage(build_interface_page(tabs_), "Interface");
    tabs_->AddPage(build_library_page(tabs_), "Library");
    tabs_->AddPage(build_directories_page(tabs_), "Paths && BIOS");

    auto* footer = new wxBoxSizer(wxHORIZONTAL);
    auto* reset_btn = new wxButton(panel, wxID_RESET, "Restore Defaults");
    auto* close_btn = new wxButton(panel, wxID_CLOSE, "Close");
    footer->Add(reset_btn, 0);
    footer->AddStretchSpacer(1);
    footer->Add(close_btn, 0);

    root->Add(tabs_, 1, wxEXPAND | wxALL, 10);
    root->Add(footer, 0, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, 10);
    panel->SetSizer(root);

    auto* outer = new wxBoxSizer(wxVERTICAL);
    outer->Add(panel, 1, wxEXPAND);
    SetSizer(outer);

    reset_btn->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) {
        auto keep_folders = settings_.folders;
        auto keep_recent = settings_.recent;
        auto keep_bios = settings_.fds_bios;
        settings_ = DesktopSettings::defaults();
        settings_.folders = std::move(keep_folders);
        settings_.recent = std::move(keep_recent);
        settings_.fds_bios = std::move(keep_bios);
        refresh_from_settings();
        notify_changed(false);
    });

    close_btn->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { Hide(); });
    Bind(wxEVT_CLOSE_WINDOW, [this](wxCloseEvent& ev) {
        if (ev.CanVeto()) {
            Hide();
            ev.Veto();
        } else {
            ev.Skip();
        }
    });

    refresh_from_settings();
}

void SettingsWindow::open_category(SettingsCategory category) {
    const int idx = std::clamp(static_cast<int>(category), 0, static_cast<int>(tabs_->GetPageCount()) - 1);
    tabs_->SetSelection(static_cast<std::size_t>(idx));
    refresh_from_settings();
    Show();
    Raise();
}

void SettingsWindow::notify_changed(bool rescan) {
    if (!syncing_ && on_change_) on_change_(rescan);
}

int SettingsWindow::prompt_key_capture(const wxString& action_name, int current_key) {
    KeyCaptureDialog dlg(this, action_name, current_key);
    if (dlg.ShowModal() == wxID_OK) return dlg.captured();
    return current_key;
}

wxPanel* SettingsWindow::build_render_page(wxWindow* parent) {
    auto* page = new wxPanel(parent, wxID_ANY);
    auto* sizer = new wxBoxSizer(wxVERTICAL);

    auto* scaling_box = new wxStaticBoxSizer(wxVERTICAL, page, "Display, Aspect && Overscan");
    auto* form = new wxFlexGridSizer(2, 8, 14);
    form->AddGrowableCol(1, 1);

    wxArrayString aspects;
    aspects.Add("8:7 NTSC Pixel Aspect Ratio");
    aspects.Add("4:3 CRT TV");
    aspects.Add("1:1 Square Pixels");
    aspects.Add("Stretch to Fill Window");
    ch_aspect_mode_ = new wxChoice(page, wxID_ANY, wxDefaultPosition, wxDefaultSize, aspects);

    wxArrayString scales;
    scales.Add("Fit Window (Automatic)");
    for (int s = 1; s <= 6; ++s) scales.Add(wxString::Format("%dx Native", s));
    ch_scale_ = new wxChoice(page, wxID_ANY, wxDefaultPosition, wxDefaultSize, scales);

    auto* ov_row = new wxBoxSizer(wxHORIZONTAL);
    sp_overscan_v_ = new wxSpinCtrl(page, wxID_ANY, "0", wxDefaultPosition, {70, -1}, wxSP_ARROW_KEYS, 0, 16, 0);
    sp_overscan_h_ = new wxSpinCtrl(page, wxID_ANY, "0", wxDefaultPosition, {70, -1}, wxSP_ARROW_KEYS, 0, 16, 0);
    ov_row->Add(new wxStaticText(page, wxID_ANY, "Top/Bottom:"), 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, 6);
    ov_row->Add(sp_overscan_v_, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, 14);
    ov_row->Add(new wxStaticText(page, wxID_ANY, "Left/Right:"), 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, 6);
    ov_row->Add(sp_overscan_h_, 0, wxALIGN_CENTER_VERTICAL);

    form->Add(new wxStaticText(page, wxID_ANY, "Aspect Ratio:"), 0, wxALIGN_CENTER_VERTICAL);
    form->Add(ch_aspect_mode_, 0, wxALIGN_CENTER_VERTICAL);
    form->Add(new wxStaticText(page, wxID_ANY, "Maximum Scale:"), 0, wxALIGN_CENTER_VERTICAL);
    form->Add(ch_scale_, 0, wxALIGN_CENTER_VERTICAL);
    form->Add(new wxStaticText(page, wxID_ANY, "Overscan Crop (px):"), 0, wxALIGN_CENTER_VERTICAL);
    form->Add(ov_row, 0, wxALIGN_CENTER_VERTICAL);
    scaling_box->Add(form, 0, wxEXPAND | wxALL, 8);

    cb_integer_ = new wxCheckBox(page, wxID_ANY, "Integer pixel scaling (exact integer multiples)");
    cb_smooth_ = new wxCheckBox(page, wxID_ANY, "Bilinear smooth filtering (off = razor-sharp nearest pixels)");
    scaling_box->Add(cb_integer_, 0, wxLEFT | wxRIGHT | wxBOTTOM, 6);
    scaling_box->Add(cb_smooth_, 0, wxLEFT | wxRIGHT | wxBOTTOM, 8);

    auto* ovl_box = new wxStaticBoxSizer(wxVERTICAL, page, "In-Game Overlays && PPU Layers");
    auto* ovl_form = new wxFlexGridSizer(2, 8, 14);
    ovl_form->AddGrowableCol(1, 1);

    wxArrayString inp_modes;
    inp_modes.Add("Disabled");
    inp_modes.Add("Port 1 Controller");
    inp_modes.Add("Port 1 & Port 2 Controllers");
    ch_input_overlay_ = new wxChoice(page, wxID_ANY, wxDefaultPosition, wxDefaultSize, inp_modes);

    wxArrayString corners;
    corners.Add("Bottom-Left");
    corners.Add("Bottom-Right");
    corners.Add("Top-Left");
    corners.Add("Top-Right");
    ch_input_corner_ = new wxChoice(page, wxID_ANY, wxDefaultPosition, wxDefaultSize, corners);

    ovl_form->Add(new wxStaticText(page, wxID_ANY, "Controller Input Display:"), 0, wxALIGN_CENTER_VERTICAL);
    ovl_form->Add(ch_input_overlay_, 0, wxALIGN_CENTER_VERTICAL);
    ovl_form->Add(new wxStaticText(page, wxID_ANY, "Input Display Corner:"), 0, wxALIGN_CENTER_VERTICAL);
    ovl_form->Add(ch_input_corner_, 0, wxALIGN_CENTER_VERTICAL);
    ovl_box->Add(ovl_form, 0, wxEXPAND | wxALL, 8);

    cb_hud_ = new wxCheckBox(page, wxID_ANY, "Show on-screen FPS / frame-time / CPU / PPU telemetry HUD");
    cb_bg_layer_ = new wxCheckBox(page, wxID_ANY, "Enable PPU background layer");
    cb_spr_layer_ = new wxCheckBox(page, wxID_ANY, "Enable PPU sprite layer");
    ovl_box->Add(cb_hud_, 0, wxLEFT | wxRIGHT | wxBOTTOM, 6);
    ovl_box->Add(cb_bg_layer_, 0, wxLEFT | wxRIGHT | wxBOTTOM, 6);
    ovl_box->Add(cb_spr_layer_, 0, wxLEFT | wxRIGHT | wxBOTTOM, 8);

    sizer->Add(scaling_box, 0, wxEXPAND | wxALL, 10);
    sizer->Add(ovl_box, 0, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, 10);
    page->SetSizer(sizer);

    const auto bind_chk = [this](wxCheckBox* cb, bool& field) {
        cb->Bind(wxEVT_CHECKBOX, [this, cb, &field](wxCommandEvent&) {
            field = cb->GetValue();
            notify_changed();
        });
    };
    bind_chk(cb_integer_, settings_.integer_scale);
    bind_chk(cb_smooth_, settings_.smooth_filter);
    bind_chk(cb_bg_layer_, settings_.show_background);
    bind_chk(cb_spr_layer_, settings_.show_sprites);
    bind_chk(cb_hud_, settings_.show_hud);
    ch_aspect_mode_->Bind(wxEVT_CHOICE, [this](wxCommandEvent&) {
        settings_.aspect_mode = std::clamp(ch_aspect_mode_->GetSelection(), 0, 3);
        settings_.aspect_ratio = (settings_.aspect_mode == 0);
        notify_changed();
    });
    ch_scale_->Bind(wxEVT_CHOICE, [this](wxCommandEvent&) {
        settings_.window_scale = std::max(0, ch_scale_->GetSelection());
        notify_changed();
    });
    sp_overscan_v_->Bind(wxEVT_SPINCTRL, [this](wxSpinEvent&) {
        settings_.overscan_v = sp_overscan_v_->GetValue();
        settings_.crop_overscan = settings_.overscan_v > 0;
        notify_changed();
    });
    sp_overscan_h_->Bind(wxEVT_SPINCTRL, [this](wxSpinEvent&) {
        settings_.overscan_h = sp_overscan_h_->GetValue();
        notify_changed();
    });
    ch_input_overlay_->Bind(wxEVT_CHOICE, [this](wxCommandEvent&) {
        settings_.input_overlay_mode = std::clamp(ch_input_overlay_->GetSelection(), 0, 2);
        notify_changed();
    });
    ch_input_corner_->Bind(wxEVT_CHOICE, [this](wxCommandEvent&) {
        settings_.input_overlay_corner = std::clamp(ch_input_corner_->GetSelection(), 0, 3);
        notify_changed();
    });

    return page;
}

wxPanel* SettingsWindow::build_audio_page(wxWindow* parent) {
    auto* page = new wxPanel(parent, wxID_ANY);
    auto* sizer = new wxBoxSizer(wxVERTICAL);

    auto* out_box = new wxStaticBoxSizer(wxVERTICAL, page, "Master Output");
    cb_mute_ = new wxCheckBox(page, wxID_ANY, "Mute audio output");
    auto* vol_row = new wxBoxSizer(wxHORIZONTAL);
    vol_row->Add(new wxStaticText(page, wxID_ANY, "Master Volume (%):"), 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, 12);
    sl_volume_ = new wxSlider(page, wxID_ANY, 65, 0, 100, wxDefaultPosition, wxDefaultSize, wxSL_HORIZONTAL | wxSL_VALUE_LABEL);
    vol_row->Add(sl_volume_, 1, wxEXPAND);
    out_box->Add(cb_mute_, 0, wxALL, 8);
    out_box->Add(vol_row, 0, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, 8);

    auto* nes_box = new wxStaticBoxSizer(wxHORIZONTAL, page, "NES / Famicom APU Channels");
    for (std::size_t i = 0; i < nes_ch_names.size(); ++i) {
        cb_nes_ch_[i] = new wxCheckBox(page, wxID_ANY, nes_ch_names[i]);
        cb_nes_ch_[i]->Bind(wxEVT_CHECKBOX, [this, i](wxCommandEvent&) {
            const auto bit = static_cast<std::uint8_t>(1u << i);
            if (cb_nes_ch_[i]->GetValue()) settings_.nes_channel_mute &= ~bit;
            else settings_.nes_channel_mute |= bit;
            notify_changed();
        });
        nes_box->Add(cb_nes_ch_[i], 0, wxALL, 8);
    }

    auto* snes_box = new wxStaticBoxSizer(wxVERTICAL, page, "SNES S-DSP Voices");
    auto* snes_grid = new wxGridSizer(4, 6, 8);
    for (std::size_t i = 0; i < snes_ch_names.size(); ++i) {
        cb_snes_ch_[i] = new wxCheckBox(page, wxID_ANY, snes_ch_names[i]);
        cb_snes_ch_[i]->Bind(wxEVT_CHECKBOX, [this, i](wxCommandEvent&) {
            const auto bit = static_cast<std::uint8_t>(1u << i);
            if (cb_snes_ch_[i]->GetValue()) settings_.snes_channel_mute &= ~bit;
            else settings_.snes_channel_mute |= bit;
            notify_changed();
        });
        snes_grid->Add(cb_snes_ch_[i], 0, wxALL, 4);
    }
    snes_box->Add(snes_grid, 0, wxEXPAND | wxALL, 4);

    sizer->Add(out_box, 0, wxEXPAND | wxALL, 10);
    sizer->Add(nes_box, 0, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, 10);
    sizer->Add(snes_box, 0, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, 10);
    page->SetSizer(sizer);

    cb_mute_->Bind(wxEVT_CHECKBOX, [this](wxCommandEvent&) {
        settings_.mute = cb_mute_->GetValue();
        notify_changed();
    });
    sl_volume_->Bind(wxEVT_SLIDER, [this](wxCommandEvent&) {
        settings_.volume = sl_volume_->GetValue() / 100.0;
        notify_changed();
    });

    return page;
}

wxPanel* SettingsWindow::build_input_page(wxWindow* parent) {
    auto* page = new wxPanel(parent, wxID_ANY);
    auto* sizer = new wxBoxSizer(wxVERTICAL);

    auto* top_row = new wxBoxSizer(wxHORIZONTAL);
    top_row->Add(new wxStaticText(page, wxID_ANY, "Controller:"), 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, 6);
    wxArrayString profiles;
    profiles.Add("NES / Famicom - Port 1");
    profiles.Add("NES / Famicom - Port 2");
    profiles.Add("SNES - Port 1");
    profiles.Add("SNES - Port 2");
    ch_input_profile_ = new wxChoice(page, wxID_ANY, wxDefaultPosition, wxDefaultSize, profiles);
    ch_input_profile_->SetSelection(0);
    top_row->Add(ch_input_profile_, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, 8);

    auto* btn_wizard = new wxButton(page, wxID_ANY, "Map All Wizard");
    auto* btn_clear = new wxButton(page, wxID_ANY, "Clear Pad");
    top_row->Add(btn_wizard, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, 4);
    top_row->Add(btn_clear, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, 12);

    cb_joystick_ = new wxCheckBox(page, wxID_ANY, "Gamepad (P1)");
    cb_bg_input_ = new wxCheckBox(page, wxID_ANY, "Background input");
    top_row->Add(cb_joystick_, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, 8);
    top_row->Add(cb_bg_input_, 0, wxALIGN_CENTER_VERTICAL);
    sizer->Add(top_row, 0, wxEXPAND | wxALL, 8);

    auto* pad_box = new wxStaticBoxSizer(wxVERTICAL, page, "Interactive Controller & Rapid-Fire Mapper");
    lbl_pad_prompt_ = new wxStaticText(page, wxID_ANY,
        "Click any button on the controller to bind a key, right-click to clear, or press keys to test live.");
    pad_canvas_ = new ControllerDiagramCanvas(page, settings_,
        [this]() { notify_changed(); },
        [this](const wxString& msg) { if (lbl_pad_prompt_) lbl_pad_prompt_->SetLabel(msg); });

    auto* turbo_row = new wxBoxSizer(wxHORIZONTAL);
    turbo_row->Add(new wxStaticText(page, wxID_ANY, "Auto-Tap / Rapid-Fire Rate:"), 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, 10);
    sl_turbo_fire_ = new wxSlider(page, wxID_ANY, 2, 1, 10, wxDefaultPosition, {160, -1});
    lbl_turbo_hz_ = new wxStaticText(page, wxID_ANY, "15.0 Hz (2 frames ON / 2 OFF)");
    turbo_row->Add(sl_turbo_fire_, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, 10);
    turbo_row->Add(lbl_turbo_hz_, 1, wxALIGN_CENTER_VERTICAL);

    pad_box->Add(pad_canvas_, 1, wxEXPAND | wxALL, 6);
    pad_box->Add(lbl_pad_prompt_, 0, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, 6);
    pad_box->Add(turbo_row, 0, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, 6);
    sizer->Add(pad_box, 1, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, 8);

    auto* hk_box = new wxStaticBoxSizer(wxVERTICAL, page, "Global Shortcuts");
    auto* hk_grid = new wxFlexGridSizer(5, 4, 10);
    for (int i = 0; i < 5; ++i) hk_grid->AddGrowableCol(i, 1);
    auto make_hk = [&](const wxString& label, wxButton*& btn, int& target) {
        auto* col = new wxBoxSizer(wxVERTICAL);
        col->Add(new wxStaticText(page, wxID_ANY, label), 0, wxBOTTOM, 3);
        btn = new wxButton(page, wxID_ANY, "", wxDefaultPosition, {96, -1});
        btn->Bind(wxEVT_BUTTON, [this, label, &target](wxCommandEvent&) {
            target = prompt_key_capture(label, target);
            refresh_input_buttons();
            notify_changed();
        });
        col->Add(btn, 0, wxEXPAND);
        hk_grid->Add(col, 1, wxEXPAND);
    };
    make_hk("Pause", btn_hk_pause_, settings_.hotkey_pause);
    make_hk("Fast-Forward", btn_hk_ff_, settings_.hotkey_fast_forward);
    make_hk("Quick Save", btn_hk_save_, settings_.hotkey_save_state);
    make_hk("Quick Load", btn_hk_load_, settings_.hotkey_load_state);
    make_hk("Soft Reset", btn_hk_reset_, settings_.hotkey_reset);
    hk_box->Add(hk_grid, 0, wxEXPAND | wxALL, 6);

    sizer->Add(hk_box, 0, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, 8);
    page->SetSizer(sizer);

    ch_input_profile_->Bind(wxEVT_CHOICE, [this](wxCommandEvent&) { refresh_input_buttons(); });
    btn_wizard->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { if (pad_canvas_) pad_canvas_->start_wizard(); });
    btn_clear->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { if (pad_canvas_) pad_canvas_->clear_profile_bindings(); });
    sl_turbo_fire_->Bind(wxEVT_SLIDER, [this](wxCommandEvent&) {
        settings_.turbo_fire_frames = std::clamp(sl_turbo_fire_->GetValue(), 1, 10);
        refresh_input_buttons();
        notify_changed();
    });
    cb_joystick_->Bind(wxEVT_CHECKBOX, [this](wxCommandEvent&) {
        settings_.enable_joystick = cb_joystick_->GetValue();
        notify_changed();
    });
    cb_bg_input_->Bind(wxEVT_CHECKBOX, [this](wxCommandEvent&) {
        settings_.background_input = cb_bg_input_->GetValue();
        notify_changed();
    });

    return page;
}

void SettingsWindow::refresh_input_buttons() {
    if (pad_canvas_ && ch_input_profile_) {
        pad_canvas_->set_profile(ch_input_profile_->GetSelection());
    }
    if (sl_turbo_fire_) {
        const int f = std::clamp(settings_.turbo_fire_frames, 1, 10);
        sl_turbo_fire_->SetValue(f);
        if (lbl_turbo_hz_) {
            lbl_turbo_hz_->SetLabel(wxString::Format("%.1f Hz  (%d frame%s ON / %d OFF)",
                30.0 / f, f, f == 1 ? "" : "s", f));
        }
    }
    if (btn_hk_pause_) btn_hk_pause_->SetLabel(wx_utf8(key_code_label(settings_.hotkey_pause)));
    if (btn_hk_ff_) btn_hk_ff_->SetLabel(wx_utf8(key_code_label(settings_.hotkey_fast_forward)));
    if (btn_hk_save_) btn_hk_save_->SetLabel(wx_utf8(key_code_label(settings_.hotkey_save_state)));
    if (btn_hk_load_) btn_hk_load_->SetLabel(wx_utf8(key_code_label(settings_.hotkey_load_state)));
    if (btn_hk_reset_) btn_hk_reset_->SetLabel(wx_utf8(key_code_label(settings_.hotkey_reset)));
}

wxPanel* SettingsWindow::build_emulation_page(wxWindow* parent) {
    auto* page = new wxPanel(parent, wxID_ANY);
    auto* sizer = new wxBoxSizer(wxVERTICAL);

    auto* hw_box = new wxStaticBoxSizer(wxVERTICAL, page, "Console, Speed && Session");
    auto* form = new wxFlexGridSizer(2, 8, 14);
    form->AddGrowableCol(1, 1);

    wxArrayString models;
    models.Add("Auto (Detect from ROM / FDS Header)");
    models.Add("Nintendo Entertainment System (NTSC)");
    models.Add("Family Computer / Famicom (Expansion Audio)");
    models.Add("Nintendo Entertainment System (PAL 50 Hz)");
    models.Add("Dendy / Famiclone (Hybrid 50 Hz)");
    ch_console_ = new wxChoice(page, wxID_ANY, wxDefaultPosition, wxDefaultSize, models);

    sl_speed_ = new wxSlider(page, wxID_ANY, 100, 25, 300, wxDefaultPosition, wxDefaultSize, wxSL_HORIZONTAL | wxSL_VALUE_LABEL);
    sl_turbo_ = new wxSlider(page, wxID_ANY, 400, 150, 800, wxDefaultPosition, wxDefaultSize, wxSL_HORIZONTAL | wxSL_VALUE_LABEL);
    sp_slot_ = new wxSpinCtrl(page, wxID_ANY, "1", wxDefaultPosition, {80, -1}, wxSP_ARROW_KEYS, 1, 9, 1);

    form->Add(new wxStaticText(page, wxID_ANY, "8-bit Console Model:"), 0, wxALIGN_CENTER_VERTICAL);
    form->Add(ch_console_, 0, wxALIGN_CENTER_VERTICAL);
    form->Add(new wxStaticText(page, wxID_ANY, "Base Speed (%):"), 0, wxALIGN_CENTER_VERTICAL);
    form->Add(sl_speed_, 1, wxEXPAND);
    form->Add(new wxStaticText(page, wxID_ANY, "Fast-Forward (%):"), 0, wxALIGN_CENTER_VERTICAL);
    form->Add(sl_turbo_, 1, wxEXPAND);
    form->Add(new wxStaticText(page, wxID_ANY, "Active Save Slot:"), 0, wxALIGN_CENTER_VERTICAL);
    form->Add(sp_slot_, 0, wxALIGN_CENTER_VERTICAL);

    cb_pause_blur_ = new wxCheckBox(page, wxID_ANY, "Pause emulation when main window loses focus");
    cb_auto_resume_ = new wxCheckBox(page, wxID_ANY, "Auto-save && resume session state when closing/reopening a ROM");
    cb_confirm_close_ = new wxCheckBox(page, wxID_ANY, "Ask for confirmation before closing a running game");
    hw_box->Add(form, 0, wxEXPAND | wxALL, 8);
    hw_box->Add(cb_pause_blur_, 0, wxLEFT | wxRIGHT | wxBOTTOM, 6);
    hw_box->Add(cb_auto_resume_, 0, wxLEFT | wxRIGHT | wxBOTTOM, 6);
    hw_box->Add(cb_confirm_close_, 0, wxLEFT | wxRIGHT | wxBOTTOM, 8);

    auto* quirk_box = new wxStaticBoxSizer(wxVERTICAL, page, "Hardware Revision Quirks");
    cb_dmc_dup_ = new wxCheckBox(page, wxID_ANY, "2A03H DMC 1-byte sample duplication glitch");
    cb_oam_decay_ = new wxCheckBox(page, wxID_ANY, "2C02 OAM DRAM decay during extended forced blanking");
    cb_ppu_2000_glitch_ = new wxCheckBox(page, wxID_ANY, "2C02 $2000 dot-257 horizontal nametable scroll glitch");
    auto* ram_row = new wxBoxSizer(wxHORIZONTAL);
    ram_row->Add(new wxStaticText(page, wxID_ANY, "Power-on RAM Pattern:"), 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, 12);
    wxArrayString ram_opts;
    ram_opts.Add("All $00 (Zero Fill)");
    ram_opts.Add("All $FF");
    ram_opts.Add("6116 SRAM Stripe ($00/$FF)");
    ch_ram_init_ = new wxChoice(page, wxID_ANY, wxDefaultPosition, wxDefaultSize, ram_opts);
    ram_row->Add(ch_ram_init_, 0, wxALIGN_CENTER_VERTICAL);

    quirk_box->Add(cb_dmc_dup_, 0, wxALL, 6);
    quirk_box->Add(cb_oam_decay_, 0, wxLEFT | wxRIGHT | wxBOTTOM, 6);
    quirk_box->Add(cb_ppu_2000_glitch_, 0, wxLEFT | wxRIGHT | wxBOTTOM, 6);
    quirk_box->Add(ram_row, 0, wxLEFT | wxRIGHT | wxBOTTOM, 8);

    sizer->Add(hw_box, 0, wxEXPAND | wxALL, 10);
    sizer->Add(quirk_box, 0, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, 10);
    page->SetSizer(sizer);

    ch_console_->Bind(wxEVT_CHOICE, [this](wxCommandEvent&) {
        settings_.nes_console_model = std::clamp(ch_console_->GetSelection(), 0, 4);
        settings_.famicom_mode = settings_.nes_console_model == 2;
        notify_changed();
    });
    sl_speed_->Bind(wxEVT_SLIDER, [this](wxCommandEvent&) {
        settings_.speed_percent = sl_speed_->GetValue();
        notify_changed();
    });
    sl_turbo_->Bind(wxEVT_SLIDER, [this](wxCommandEvent&) {
        settings_.turbo_percent = sl_turbo_->GetValue();
        notify_changed();
    });
    sp_slot_->Bind(wxEVT_SPINCTRL, [this](wxSpinEvent&) {
        settings_.state_slot = sp_slot_->GetValue();
        notify_changed();
    });
    cb_pause_blur_->Bind(wxEVT_CHECKBOX, [this](wxCommandEvent&) {
        settings_.pause_on_focus_loss = cb_pause_blur_->GetValue();
        notify_changed();
    });
    cb_auto_resume_->Bind(wxEVT_CHECKBOX, [this](wxCommandEvent&) {
        settings_.auto_resume_state = cb_auto_resume_->GetValue();
        notify_changed();
    });
    cb_confirm_close_->Bind(wxEVT_CHECKBOX, [this](wxCommandEvent&) {
        settings_.confirm_close_game = cb_confirm_close_->GetValue();
        notify_changed();
    });
    cb_dmc_dup_->Bind(wxEVT_CHECKBOX, [this](wxCommandEvent&) {
        settings_.dmc_duplication = cb_dmc_dup_->GetValue();
        notify_changed();
    });
    cb_oam_decay_->Bind(wxEVT_CHECKBOX, [this](wxCommandEvent&) {
        settings_.oam_decay = cb_oam_decay_->GetValue();
        notify_changed();
    });
    cb_ppu_2000_glitch_->Bind(wxEVT_CHECKBOX, [this](wxCommandEvent&) {
        settings_.ppu_2000_glitch = cb_ppu_2000_glitch_->GetValue();
        notify_changed();
    });
    ch_ram_init_->Bind(wxEVT_CHOICE, [this](wxCommandEvent&) {
        settings_.ram_init_pattern = std::clamp(ch_ram_init_->GetSelection(), 0, 2);
        notify_changed();
    });

    return page;
}

wxPanel* SettingsWindow::build_interface_page(wxWindow* parent) {
    auto* page = new wxPanel(parent, wxID_ANY);
    auto* sizer = new wxBoxSizer(wxVERTICAL);

    auto* theme_box = new wxStaticBoxSizer(wxVERTICAL, page, "Theme && Native Appearance");
    auto* t_form = new wxFlexGridSizer(2, 8, 14);
    t_form->AddGrowableCol(1, 1);

    wxArrayString themes;
    themes.Add("System Default");
    themes.Add("Force Light (Adwaita / Breeze)");
    themes.Add("Force Dark (Adwaita-dark / Breeze-Dark)");
    themes.Add("Custom Installed GTK Theme");
    ch_theme_mode_ = new wxChoice(page, wxID_ANY, wxDefaultPosition, wxDefaultSize, themes);

    wxArrayString gtk_list;
    if (gtk_themes_.empty()) {
        gtk_list.Add("(Native OS Theme)");
    } else {
        for (const auto& t : gtk_themes_) gtk_list.Add(wx_utf8(t));
    }
    ch_gtk_theme_ = new wxChoice(page, wxID_ANY, wxDefaultPosition, wxDefaultSize, gtk_list);

    t_form->Add(new wxStaticText(page, wxID_ANY, "Appearance Mode:"), 0, wxALIGN_CENTER_VERTICAL);
    t_form->Add(ch_theme_mode_, 0, wxALIGN_CENTER_VERTICAL);
    t_form->Add(new wxStaticText(page, wxID_ANY, "Specific GTK3 Theme:"), 0, wxALIGN_CENTER_VERTICAL);
    t_form->Add(ch_gtk_theme_, 0, wxALIGN_CENTER_VERTICAL);
    theme_box->Add(t_form, 0, wxEXPAND | wxALL, 8);

    auto* chrome_box = new wxStaticBoxSizer(wxVERTICAL, page, "Toolbar && Window Chrome");
    auto* c_form = new wxFlexGridSizer(2, 8, 14);
    c_form->AddGrowableCol(1, 1);

    wxArrayString tb_styles;
    tb_styles.Add("Icons + Text Labels");
    tb_styles.Add("Compact Icons Only");
    tb_styles.Add("Text Labels Only");
    ch_toolbar_style_ = new wxChoice(page, wxID_ANY, wxDefaultPosition, wxDefaultSize, tb_styles);
    c_form->Add(new wxStaticText(page, wxID_ANY, "Toolbar Button Style:"), 0, wxALIGN_CENTER_VERTICAL);
    c_form->Add(ch_toolbar_style_, 0, wxALIGN_CENTER_VERTICAL);
    chrome_box->Add(c_form, 0, wxEXPAND | wxALL, 8);

    cb_show_toolbar_ = new wxCheckBox(page, wxID_ANY, "Show main window toolbar (Ctrl+T)");
    cb_hide_tb_ingame_ = new wxCheckBox(page, wxID_ANY, "Automatically hide toolbar while in-game");
    cb_statusbar_ = new wxCheckBox(page, wxID_ANY, "Show window status bar");
    cb_remember_size_ = new wxCheckBox(page, wxID_ANY, "Remember main window size across sessions");
    chrome_box->Add(cb_show_toolbar_, 0, wxLEFT | wxRIGHT | wxBOTTOM, 6);
    chrome_box->Add(cb_hide_tb_ingame_, 0, wxLEFT | wxRIGHT | wxBOTTOM, 6);
    chrome_box->Add(cb_statusbar_, 0, wxLEFT | wxRIGHT | wxBOTTOM, 6);
    chrome_box->Add(cb_remember_size_, 0, wxLEFT | wxRIGHT | wxBOTTOM, 8);

    auto* badge_box = new wxStaticBoxSizer(wxVERTICAL, page, "Cover Grid Mini-Badges");
    cb_badge_console_ = new wxCheckBox(page, wxID_ANY, "Show console badge (NES / FC / FDS / NSF / SNES)");
    cb_badge_region_ = new wxCheckBox(page, wxID_ANY, "Show region badge when present in ROM (NTSC / PAL / Dendy)");
    cb_badge_mapper_ = new wxCheckBox(page, wxID_ANY, "Show hardware / mapper badge (M0 / M4 / LoROM)");
    badge_box->Add(cb_badge_console_, 0, wxALL, 6);
    badge_box->Add(cb_badge_region_, 0, wxLEFT | wxRIGHT | wxBOTTOM, 6);
    badge_box->Add(cb_badge_mapper_, 0, wxLEFT | wxRIGHT | wxBOTTOM, 8);

    sizer->Add(theme_box, 0, wxEXPAND | wxALL, 10);
    sizer->Add(chrome_box, 0, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, 10);
    sizer->Add(badge_box, 0, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, 10);
    page->SetSizer(sizer);

    ch_theme_mode_->Bind(wxEVT_CHOICE, [this](wxCommandEvent&) {
        settings_.theme_mode = std::clamp(ch_theme_mode_->GetSelection(), 0, 3);
        ch_gtk_theme_->Enable(!gtk_themes_.empty() && settings_.theme_mode == 3);
        if (settings_.theme_mode == 3 && settings_.custom_gtk_theme.empty() && !gtk_themes_.empty()) {
            settings_.custom_gtk_theme = gtk_themes_.front();
        }
        notify_changed();
    });
    ch_gtk_theme_->Bind(wxEVT_CHOICE, [this](wxCommandEvent&) {
        const int sel = ch_gtk_theme_->GetSelection();
        if (sel >= 0 && static_cast<std::size_t>(sel) < gtk_themes_.size()) {
            settings_.custom_gtk_theme = gtk_themes_[static_cast<std::size_t>(sel)];
            settings_.theme_mode = 3;
            ch_theme_mode_->SetSelection(3);
            notify_changed();
        }
    });
    ch_toolbar_style_->Bind(wxEVT_CHOICE, [this](wxCommandEvent&) {
        settings_.toolbar_style = std::clamp(ch_toolbar_style_->GetSelection(), 0, 2);
        notify_changed();
    });
    cb_show_toolbar_->Bind(wxEVT_CHECKBOX, [this](wxCommandEvent&) {
        settings_.show_toolbar = cb_show_toolbar_->GetValue();
        notify_changed();
    });
    cb_hide_tb_ingame_->Bind(wxEVT_CHECKBOX, [this](wxCommandEvent&) {
        settings_.hide_toolbar_in_game = cb_hide_tb_ingame_->GetValue();
        notify_changed();
    });
    cb_statusbar_->Bind(wxEVT_CHECKBOX, [this](wxCommandEvent&) {
        settings_.show_statusbar = cb_statusbar_->GetValue();
        notify_changed();
    });
    cb_remember_size_->Bind(wxEVT_CHECKBOX, [this](wxCommandEvent&) {
        settings_.remember_window_size = cb_remember_size_->GetValue();
        notify_changed();
    });
    cb_badge_console_->Bind(wxEVT_CHECKBOX, [this](wxCommandEvent&) {
        settings_.grid_badge_console = cb_badge_console_->GetValue();
        notify_changed();
    });
    cb_badge_region_->Bind(wxEVT_CHECKBOX, [this](wxCommandEvent&) {
        settings_.grid_badge_region = cb_badge_region_->GetValue();
        notify_changed();
    });
    cb_badge_mapper_->Bind(wxEVT_CHECKBOX, [this](wxCommandEvent&) {
        settings_.grid_badge_mapper = cb_badge_mapper_->GetValue();
        notify_changed();
    });

    return page;
}

wxPanel* SettingsWindow::build_library_page(wxWindow* parent) {
    auto* page = new wxPanel(parent, wxID_ANY);
    auto* sizer = new wxBoxSizer(wxVERTICAL);

    auto* gal_box = new wxStaticBoxSizer(wxVERTICAL, page, "ROM Launcher && Metadata");
    auto* form = new wxFlexGridSizer(2, 8, 14);
    form->AddGrowableCol(1, 1);

    wxArrayString modes;
    modes.Add("Table View (Sortable Columns)");
    modes.Add("Cover Grid View");
    ch_gallery_mode_ = new wxChoice(page, wxID_ANY, wxDefaultPosition, wxDefaultSize, modes);

    wxArrayString zooms;
    zooms.Add("Compact");
    zooms.Add("Standard");
    zooms.Add("Large");
    ch_card_zoom_ = new wxChoice(page, wxID_ANY, wxDefaultPosition, wxDefaultSize, zooms);

    form->Add(new wxStaticText(page, wxID_ANY, "Default Library View:"), 0, wxALIGN_CENTER_VERTICAL);
    form->Add(ch_gallery_mode_, 0, wxALIGN_CENTER_VERTICAL);
    form->Add(new wxStaticText(page, wxID_ANY, "Cover Grid Card Size:"), 0, wxALIGN_CENTER_VERTICAL);
    form->Add(ch_card_zoom_, 0, wxALIGN_CENTER_VERTICAL);
    gal_box->Add(form, 0, wxEXPAND | wxALL, 8);

    cb_rom_sidebar_ = new wxCheckBox(page, wxID_ANY, "Show right-hand Cartridge Inspector sidebar in library");
    cb_online_covers_ = new wxCheckBox(page, wxID_ANY, "Download boxart covers automatically (Libretro Thumbnails)");
    cb_updates_ = new wxCheckBox(page, wxID_ANY, "Check GitHub Releases for new versions in background");
    gal_box->Add(cb_rom_sidebar_, 0, wxLEFT | wxRIGHT | wxBOTTOM, 6);
    gal_box->Add(cb_online_covers_, 0, wxLEFT | wxRIGHT | wxBOTTOM, 6);
    gal_box->Add(cb_updates_, 0, wxLEFT | wxRIGHT | wxBOTTOM, 8);

    sizer->Add(gal_box, 0, wxEXPAND | wxALL, 10);
    page->SetSizer(sizer);

    ch_gallery_mode_->Bind(wxEVT_CHOICE, [this](wxCommandEvent&) {
        settings_.gallery_mode = ch_gallery_mode_->GetSelection() == 0
            ? GalleryViewMode::ListView : GalleryViewMode::GridCards;
        notify_changed();
    });
    cb_rom_sidebar_->Bind(wxEVT_CHECKBOX, [this](wxCommandEvent&) {
        settings_.show_rom_sidebar = cb_rom_sidebar_->GetValue();
        notify_changed();
    });
    ch_card_zoom_->Bind(wxEVT_CHOICE, [this](wxCommandEvent&) {
        settings_.card_zoom = ch_card_zoom_->GetSelection();
        notify_changed();
    });
    cb_online_covers_->Bind(wxEVT_CHECKBOX, [this](wxCommandEvent&) {
        settings_.online_covers = cb_online_covers_->GetValue();
        notify_changed();
    });
    cb_updates_->Bind(wxEVT_CHECKBOX, [this](wxCommandEvent&) {
        settings_.check_updates = cb_updates_->GetValue();
        notify_changed();
    });

    return page;
}

wxPanel* SettingsWindow::build_directories_page(wxWindow* parent) {
    auto* page = new wxPanel(parent, wxID_ANY);
    auto* sizer = new wxBoxSizer(wxVERTICAL);

    auto* lib_box = new wxStaticBoxSizer(wxVERTICAL, page, "ROM Search Directories");
    lb_folders_ = new wxListBox(page, wxID_ANY);
    auto* btn_row = new wxBoxSizer(wxHORIZONTAL);
    auto* add_btn = new wxButton(page, wxID_ANY, "Add Folder...");
    auto* rem_btn = new wxButton(page, wxID_ANY, "Remove Selected");
    auto* open_cfg_btn = new wxButton(page, wxID_ANY, "Open Config && Saves Folder");
    btn_row->Add(add_btn, 0, wxRIGHT, 8);
    btn_row->Add(rem_btn, 0, wxRIGHT, 12);
    btn_row->AddStretchSpacer(1);
    btn_row->Add(open_cfg_btn, 0);
    lib_box->Add(lb_folders_, 1, wxEXPAND | wxALL, 8);
    lib_box->Add(btn_row, 0, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, 8);

    auto* bios_box = new wxStaticBoxSizer(wxVERTICAL, page, "Famicom Disk System BIOS (disksys.rom, 8 KiB)");
    auto* bios_row = new wxBoxSizer(wxHORIZONTAL);
    txt_bios_ = new wxTextCtrl(page, wxID_ANY, wxEmptyString, wxDefaultPosition, wxDefaultSize, wxTE_READONLY);
    auto* browse_bios = new wxButton(page, wxID_ANY, "Browse...");
    auto* clear_bios = new wxButton(page, wxID_ANY, "Clear");
    bios_row->Add(txt_bios_, 1, wxALIGN_CENTER_VERTICAL | wxRIGHT, 8);
    bios_row->Add(browse_bios, 0, wxRIGHT, 6);
    bios_row->Add(clear_bios, 0);
    bios_box->Add(bios_row, 0, wxEXPAND | wxALL, 8);

    sizer->Add(lib_box, 1, wxEXPAND | wxALL, 10);
    sizer->Add(bios_box, 0, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, 10);
    page->SetSizer(sizer);

    add_btn->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) {
        wxDirDialog dlg(this, "Choose ROM Library Folder");
        if (dlg.ShowModal() != wxID_OK) return;
        auto folder = path_from_wx(dlg.GetPath());
        std::error_code ec;
        auto canon = std::filesystem::weakly_canonical(folder, ec);
        if (!ec) folder = std::move(canon);
        if (std::find(settings_.folders.begin(), settings_.folders.end(), folder) == settings_.folders.end()) {
            settings_.folders.push_back(std::move(folder));
            refresh_directories_list();
            notify_changed(true);
        }
    });
    rem_btn->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) {
        const int sel = lb_folders_->GetSelection();
        if (sel >= 0 && static_cast<std::size_t>(sel) < settings_.folders.size()) {
            settings_.folders.erase(settings_.folders.begin() + sel);
            refresh_directories_list();
            notify_changed(true);
        }
    });
    open_cfg_btn->Bind(wxEVT_BUTTON, [](wxCommandEvent&) {
        std::error_code ec;
        const auto dir = config_dir();
        std::filesystem::create_directories(dir, ec);
        wxLaunchDefaultApplication(wx_from_path(dir));
    });
    browse_bios->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) {
        wxFileDialog dlg(this, "Select FDS BIOS (disksys.rom)", wxEmptyString, "disksys.rom",
                         "BIOS ROM (*.rom;*.bin)|*.rom;*.bin|All files (*.*)|*.*",
                         wxFD_OPEN | wxFD_FILE_MUST_EXIST);
        if (dlg.ShowModal() == wxID_OK) {
            settings_.fds_bios = path_from_wx(dlg.GetPath());
            txt_bios_->SetValue(wx_from_path(settings_.fds_bios));
            notify_changed();
        }
    });
    clear_bios->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) {
        settings_.fds_bios.clear();
        txt_bios_->SetValue(wxEmptyString);
        notify_changed();
    });

    return page;
}

void SettingsWindow::refresh_directories_list() {
    if (!lb_folders_) return;
    lb_folders_->Clear();
    for (const auto& folder : settings_.folders) {
        lb_folders_->Append(wx_from_path(folder));
    }
    if (txt_bios_) txt_bios_->SetValue(wx_from_path(settings_.fds_bios));
}

void SettingsWindow::refresh_from_settings() {
    syncing_ = true;
    ch_aspect_mode_->SetSelection(std::clamp(settings_.aspect_mode, 0, 3));
    ch_scale_->SetSelection(std::clamp(settings_.window_scale, 0, 6));
    sp_overscan_v_->SetValue(std::clamp(settings_.overscan_v, 0, 16));
    sp_overscan_h_->SetValue(std::clamp(settings_.overscan_h, 0, 16));
    cb_integer_->SetValue(settings_.integer_scale);
    cb_smooth_->SetValue(settings_.smooth_filter);
    cb_bg_layer_->SetValue(settings_.show_background);
    cb_spr_layer_->SetValue(settings_.show_sprites);
    cb_hud_->SetValue(settings_.show_hud);
    ch_input_overlay_->SetSelection(std::clamp(settings_.input_overlay_mode, 0, 2));
    ch_input_corner_->SetSelection(std::clamp(settings_.input_overlay_corner, 0, 3));

    cb_mute_->SetValue(settings_.mute);
    sl_volume_->SetValue(static_cast<int>(std::round(settings_.volume * 100.0)));
    for (std::size_t i = 0; i < cb_nes_ch_.size(); ++i)
        cb_nes_ch_[i]->SetValue((settings_.nes_channel_mute & (1u << i)) == 0);
    for (std::size_t i = 0; i < cb_snes_ch_.size(); ++i)
        cb_snes_ch_[i]->SetValue((settings_.snes_channel_mute & (1u << i)) == 0);

    cb_joystick_->SetValue(settings_.enable_joystick);
    cb_bg_input_->SetValue(settings_.background_input);
    refresh_input_buttons();

    ch_console_->SetSelection(std::clamp(settings_.nes_console_model, 0, 4));
    sl_speed_->SetValue(settings_.speed_percent);
    sl_turbo_->SetValue(settings_.turbo_percent);
    sp_slot_->SetValue(settings_.state_slot);
    cb_pause_blur_->SetValue(settings_.pause_on_focus_loss);
    cb_auto_resume_->SetValue(settings_.auto_resume_state);
    cb_confirm_close_->SetValue(settings_.confirm_close_game);
    cb_dmc_dup_->SetValue(settings_.dmc_duplication);
    cb_oam_decay_->SetValue(settings_.oam_decay);
    cb_ppu_2000_glitch_->SetValue(settings_.ppu_2000_glitch);
    ch_ram_init_->SetSelection(std::clamp(settings_.ram_init_pattern, 0, 2));

    ch_theme_mode_->SetSelection(std::clamp(settings_.theme_mode, 0, 3));
    ch_gtk_theme_->Enable(!gtk_themes_.empty() && settings_.theme_mode == 3);
    if (!gtk_themes_.empty()) {
        auto it = std::find(gtk_themes_.begin(), gtk_themes_.end(), settings_.custom_gtk_theme);
        ch_gtk_theme_->SetSelection(it != gtk_themes_.end() ? static_cast<int>(it - gtk_themes_.begin()) : 0);
    } else {
        ch_gtk_theme_->SetSelection(0);
    }
    ch_toolbar_style_->SetSelection(std::clamp(settings_.toolbar_style, 0, 2));
    cb_show_toolbar_->SetValue(settings_.show_toolbar);
    cb_hide_tb_ingame_->SetValue(settings_.hide_toolbar_in_game);
    cb_statusbar_->SetValue(settings_.show_statusbar);
    cb_remember_size_->SetValue(settings_.remember_window_size);
    cb_badge_console_->SetValue(settings_.grid_badge_console);
    cb_badge_region_->SetValue(settings_.grid_badge_region);
    cb_badge_mapper_->SetValue(settings_.grid_badge_mapper);

    ch_gallery_mode_->SetSelection(settings_.gallery_mode == GalleryViewMode::ListView ? 0 : 1);
    cb_rom_sidebar_->SetValue(settings_.show_rom_sidebar);
    ch_card_zoom_->SetSelection(std::clamp(settings_.card_zoom, 0, 2));
    cb_online_covers_->SetValue(settings_.online_covers);
    cb_updates_->SetValue(settings_.check_updates);

    refresh_directories_list();
    syncing_ = false;
}

}
