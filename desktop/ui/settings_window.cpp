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

constexpr std::array<const char*, 5> nes_ch_names{"Pulse 1", "Pulse 2", "Triangle", "Noise", "DMC"};
constexpr std::array<const char*, 8> snes_ch_names{
    "SPC Voice 1", "SPC Voice 2", "SPC Voice 3", "SPC Voice 4",
    "SPC Voice 5", "SPC Voice 6", "SPC Voice 7", "SPC Voice 8"};

int normalize_captured_key(int key) {
    if (key >= 'a' && key <= 'z') return std::toupper(key);
    if (key == WXK_NUMPAD_ENTER) return WXK_RETURN;
    return key;
}

wxString short_key_badge(int bound) {
    if (bound <= 0) return "-";
    const auto s = key_code_label(bound);
    if (s == "Up") return "Up";
    if (s == "Down") return "Dn";
    if (s == "Left") return "Lt";
    if (s == "Right") return "Rt";
    if (s == "Shift") return "Shf";
    if (s == "Enter") return "Ent";
    if (s == "Space") return "Spc";
    if (s == "Escape") return "Esc";
    if (s == "Backspace") return "Bksp";
    return wx_utf8(s);
}

class KeyCaptureDialog final : public wxDialog {
public:
    KeyCaptureDialog(wxWindow* parent, const wxString& label, int initial)
        : wxDialog(parent, wxID_ANY, "Bind Shortcut Key", wxDefaultPosition, {340, 150},
                   wxDEFAULT_DIALOG_STYLE | wxWANTS_CHARS),
          captured_(initial) {
        auto* sizer = new wxBoxSizer(wxVERTICAL);
        auto* prompt = new wxStaticText(this, wxID_ANY,
            "Press any key for '" + label + "'\n(or click Unbind to clear)");
        sizer->Add(prompt, 1, wxALL | wxEXPAND, 14);

        auto* row = new wxBoxSizer(wxHORIZONTAL);
        auto* clear_btn = new wxButton(this, wxID_CLEAR, "Unbind");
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
        std::string name;
        std::string cap_label;
        int cap_pos;
        wxRect hit;
        int* binding{};
        bool round{};
        bool turbo{};
    };

    ControllerDiagramCanvas(wxWindow* parent, DesktopSettings& settings,
                            std::function<void()> on_changed,
                            std::function<void(const wxString&)> on_status)
        : wxPanel(parent, wxID_ANY, wxDefaultPosition, {560, 260},
                  wxFULL_REPAINT_ON_RESIZE | wxWANTS_CHARS | wxBORDER_THEME),
          settings_(settings),
          on_changed_(std::move(on_changed)),
          on_status_(std::move(on_status)) {
        SetBackgroundStyle(wxBG_STYLE_PAINT);
        Bind(wxEVT_PAINT, &ControllerDiagramCanvas::OnPaint, this);
        Bind(wxEVT_SIZE, [this](wxSizeEvent& ev) { rebuild_hotspots(); Refresh(false); ev.Skip(); });
        Bind(wxEVT_MOTION, &ControllerDiagramCanvas::OnMotion, this);
        Bind(wxEVT_LEAVE_WINDOW, [this](wxMouseEvent&) {
            if (hover_idx_ != -1) { hover_idx_ = -1; update_prompt(); Refresh(false); }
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
        const int clamped = std::clamp(profile, 0, 7);
        if (clamped == profile_ && !spots_.empty()) {
            Refresh(false);
            return;
        }
        profile_ = clamped;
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
        if (profile_ < 4) {
            const auto p = static_cast<std::size_t>(profile_);
            settings_.nes_keys[p].fill(0);
            settings_.nes_turbo_keys[p].fill(0);
            if (p == 1) settings_.famicom_mic_key = 0;
        } else if (profile_ < 6) {
            const auto p = static_cast<std::size_t>(profile_ - 4);
            settings_.snes_keys[p].fill(0);
            settings_.snes_turbo_keys[p].fill(0);
        } else if (profile_ == 6) {
            settings_.powerpad_keys.fill(0);
        } else {
            settings_.pointer_keys.fill(0);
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
            on_status_(wxString::Format("Press a key to bind '%s'%s  (Esc to cancel)",
                wx_utf8(sp.name), wizard_mode_ ? "  [Sequential Wizard]" : ""));
        } else if (hover_idx_ >= 0 && static_cast<std::size_t>(hover_idx_) < spots_.size()) {
            const auto& sp = spots_[static_cast<std::size_t>(hover_idx_)];
            on_status_(wxString::Format("%s  ->  Key [%s]   (Click to rebind, Right-click to clear)",
                wx_utf8(sp.name), wx_utf8(key_code_label(*sp.binding))));
        } else {
            on_status_("Click any button on the joypad to bind its key, right-click to clear, or press keys to test live.");
        }
    }

    void rebuild_hotspots() {
        spots_.clear();
        const auto sz = GetClientSize();

        if (profile_ < 4) {
            const auto p = static_cast<std::size_t>(profile_);
            const int cw = 456;
            const int ch = 180;
            const int x0 = std::max(8, (sz.x - cw) / 2);
            const int y0 = std::max(34, (sz.y - ch) / 2 + 10);
            body_rect_ = {x0, y0, cw, ch};

            auto& k = settings_.nes_keys[p];
            auto& tk = settings_.nes_turbo_keys[p];
            const int dx = x0 + 46, dy = y0 + 50;
            spots_.push_back({"D-Pad Up",    "",        0, {dx + 28, dy + 0,  30, 30}, &k[4], false, false});
            spots_.push_back({"D-Pad Down",  "",        0, {dx + 28, dy + 58, 30, 30}, &k[5], false, false});
            spots_.push_back({"D-Pad Left",  "",        0, {dx + 0,  dy + 29, 30, 30}, &k[6], false, false});
            spots_.push_back({"D-Pad Right", "",        0, {dx + 56, dy + 29, 30, 30}, &k[7], false, false});

            spots_.push_back({"Select",      "SELECT",  2, {x0 + 168, y0 + 120, 52, 20}, &k[2], false, false});
            spots_.push_back({"Start",       "START",   2, {x0 + 232, y0 + 120, 52, 20}, &k[3], false, false});

            spots_.push_back({"B Button",    "B",       1, {x0 + 314, y0 + 92, 46, 46}, &k[1], true,  false});
            spots_.push_back({"A Button",    "A",       1, {x0 + 378, y0 + 92, 46, 46}, &k[0], true,  false});

            spots_.push_back({"Rapid-Fire B", "TURBO B", 2, {x0 + 310, y0 - 28, 54, 22}, &tk[1], false, true});
            spots_.push_back({"Rapid-Fire A", "TURBO A", 2, {x0 + 374, y0 - 28, 54, 22}, &tk[0], false, true});
            if (p == 1) {
                spots_.push_back({"Famicom P2 Mic", "FC MIC", 2, {x0 + 168, y0 - 28, 60, 22}, &settings_.famicom_mic_key, false, true});
            }
        } else if (profile_ < 6) {
            const auto p = static_cast<std::size_t>(profile_ - 4);
            const int cw = 470;
            const int ch = 178;
            const int x0 = std::max(8, (sz.x - cw) / 2);
            const int y0 = std::max(6, (sz.y - ch - 34) / 2);
            body_rect_ = {x0, y0, cw, ch};

            auto& k = settings_.snes_keys[p];
            auto& tk = settings_.snes_turbo_keys[p];
            spots_.push_back({"L Shoulder",  "L",      0, {x0 + 38,  y0 + 4,  92, 22}, &k[10], false, false});
            spots_.push_back({"R Shoulder",  "R",      0, {x0 + cw - 130, y0 + 4, 92, 22}, &k[11], false, false});

            const int dx = x0 + 46, dy = y0 + 58;
            spots_.push_back({"D-Pad Up",    "",       0, {dx + 28, dy + 0,  28, 28}, &k[4], false, false});
            spots_.push_back({"D-Pad Down",  "",       0, {dx + 28, dy + 54, 28, 28}, &k[5], false, false});
            spots_.push_back({"D-Pad Left",  "",       0, {dx + 0,  dy + 27, 28, 28}, &k[6], false, false});
            spots_.push_back({"D-Pad Right", "",       0, {dx + 56, dy + 27, 28, 28}, &k[7], false, false});

            spots_.push_back({"Select",      "SELECT", 1, {x0 + 172, y0 + 104, 48, 20}, &k[2], false, false});
            spots_.push_back({"Start",       "START",  1, {x0 + 230, y0 + 104, 48, 20}, &k[3], false, false});

            const int cx = x0 + 368, cy = y0 + 98;
            spots_.push_back({"Y Button",    "Y",      0, {cx - 56, cy - 18, 36, 36}, &k[1], true, false});
            spots_.push_back({"B Button",    "B",      0, {cx - 18, cy + 16, 36, 36}, &k[0], true, false});
            spots_.push_back({"X Button",    "X",      0, {cx - 18, cy - 52, 36, 36}, &k[9], true, false});
            spots_.push_back({"A Button",    "A",      0, {cx + 20, cy - 18, 36, 36}, &k[8], true, false});

            const int ty = y0 + ch + 14;
            spots_.push_back({"Rapid-Fire B", "TURBO B", 2, {x0 + 118, ty, 54, 22}, &tk[0], false, true});
            spots_.push_back({"Rapid-Fire Y", "TURBO Y", 2, {x0 + 180, ty, 54, 22}, &tk[1], false, true});
            spots_.push_back({"Rapid-Fire A", "TURBO A", 2, {x0 + 242, ty, 54, 22}, &tk[2], false, true});
            spots_.push_back({"Rapid-Fire X", "TURBO X", 2, {x0 + 304, ty, 54, 22}, &tk[3], false, true});
        } else if (profile_ == 6) {
            const int cw = 420;
            const int ch = 204;
            const int x0 = std::max(8, (sz.x - cw) / 2);
            const int y0 = std::max(8, (sz.y - ch) / 2);
            body_rect_ = {x0, y0, cw, ch};
            for (int r = 0; r < 3; ++r) {
                for (int c = 0; c < 4; ++c) {
                    const int idx = r * 4 + c;
                    const std::string num = std::to_string(idx + 1);
                    const int bx = x0 + 36 + c * 92;
                    const int by = y0 + 20 + r * 62;
                    spots_.push_back({"Power Pad #" + num, "PAD " + num, 2, {bx, by, 42, 42},
                                      &settings_.powerpad_keys[static_cast<std::size_t>(idx)], true, false});
                }
            }
        } else {
            const int cw = 468;
            const int ch = 176;
            const int x0 = std::max(8, (sz.x - cw) / 2);
            const int y0 = std::max(12, (sz.y - ch) / 2);
            body_rect_ = {x0, y0, cw, ch};
            spots_.push_back({"Trigger / Fire Key",      "FIRE / TRIGGER", 2, {x0 + 28,  y0 + 52, 88, 28}, &settings_.pointer_keys[0], false, false});
            spots_.push_back({"Cursor / Alt Button",     "CURSOR / ALT",   2, {x0 + 132, y0 + 52, 88, 28}, &settings_.pointer_keys[1], false, false});
            spots_.push_back({"Super Scope Turbo",       "SCOPE TURBO",    2, {x0 + 236, y0 + 52, 88, 28}, &settings_.pointer_keys[2], false, true});
            spots_.push_back({"Super Scope Pause",       "SCOPE PAUSE",    2, {x0 + 340, y0 + 52, 96, 28}, &settings_.pointer_keys[3], false, false});
            spots_.push_back({"Keyboard Mode Toggle",    "KEYBOARD PASS",  2, {x0 + 160, y0 + 118, 148, 28}, &settings_.pointer_keys[4], false, true});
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
        const wxColour win_fg = wxSystemSettings::GetColour(wxSYS_COLOUR_WINDOWTEXT);
        dc.SetBrush(wxBrush(win_bg));
        dc.SetPen(*wxTRANSPARENT_PEN);
        dc.DrawRectangle(0, 0, sz.x, sz.y);

        const bool snes = profile_ == 4 || profile_ == 5;
        const wxRect b = body_rect_;

        if (profile_ < 4) {
            dc.SetBrush(wxBrush(wxColour(210, 212, 216)));
            dc.SetPen(wxPen(wxColour(110, 114, 122), 2));
            dc.DrawRoundedRectangle(b, 8);

            const wxRect face(b.x + 12, b.y + 14, b.width - 24, b.height - 26);
            dc.SetBrush(wxBrush(wxColour(42, 44, 48)));
            dc.SetPen(wxPen(wxColour(25, 26, 30), 1));
            dc.DrawRoundedRectangle(face, 4);

            dc.SetBrush(wxBrush(wxColour(148, 150, 156)));
            dc.SetPen(*wxTRANSPARENT_PEN);
            for (int ry : {18, 38, 58, 78}) {
                dc.DrawRoundedRectangle(b.x + 158, b.y + ry, 136, 12, 2);
            }
            dc.SetBrush(wxBrush(wxColour(198, 200, 204)));
            dc.DrawRoundedRectangle(b.x + 158, b.y + 100, 136, 50, 4);

            const int dx = b.x + 46, dy = b.y + 50;
            dc.SetBrush(wxBrush(wxColour(185, 188, 194)));
            dc.DrawRectangle(dx + 25, dy - 3, 36, 94);
            dc.DrawRectangle(dx - 3, dy + 26, 92, 36);
            dc.SetBrush(wxBrush(wxColour(54, 56, 62)));
            dc.DrawRectangle(dx + 28, dy + 29, 30, 30);

            dc.SetBrush(wxBrush(wxColour(208, 210, 214)));
            dc.DrawRoundedRectangle(b.x + 310, b.y + 88, 54, 54, 5);
            dc.DrawRoundedRectangle(b.x + 374, b.y + 88, 54, 54, 5);
        } else if (snes) {
            dc.SetBrush(wxBrush(wxColour(175, 178, 186)));
            dc.SetPen(wxPen(wxColour(105, 108, 118), 2));
            dc.DrawRoundedRectangle(b.x + 34, b.y + 0, 100, 28, 6);
            dc.DrawRoundedRectangle(b.x + b.width - 134, b.y + 0, 100, 28, 6);

            dc.SetBrush(wxBrush(wxColour(212, 214, 220)));
            dc.DrawRoundedRectangle(b.x + 56, b.y + 22, b.width - 112, b.height - 30, 18);
            dc.DrawCircle(b.x + 92, b.y + 98, 76);
            dc.DrawCircle(b.x + b.width - 92, b.y + 98, 76);
            dc.SetPen(*wxTRANSPARENT_PEN);
            dc.DrawRectangle(b.x + 88, b.y + 24, b.width - 176, b.height - 34);

            dc.SetBrush(wxBrush(wxColour(142, 145, 154)));
            dc.DrawCircle(b.x + 368, b.y + 98, 62);

            dc.SetBrush(wxBrush(wxColour(192, 195, 202)));
            dc.DrawCircle(b.x + 88, b.y + 99, 50);
            dc.SetBrush(wxBrush(wxColour(58, 60, 66)));
            dc.DrawRectangle(b.x + 74, b.y + 85, 28, 28);
        } else if (profile_ == 6) {
            dc.SetBrush(wxBrush(wxColour(198, 202, 210)));
            dc.SetPen(wxPen(wxColour(105, 110, 120), 2));
            dc.DrawRoundedRectangle(b, 10);
        } else {
            dc.SetBrush(wxBrush(wxSystemSettings::GetColour(wxSYS_COLOUR_BTNFACE)));
            dc.SetPen(wxPen(wxSystemSettings::GetColour(wxSYS_COLOUR_BTNSHADOW), 1));
            dc.DrawRoundedRectangle(b, 8);
            dc.SetFont(GetFont());
            dc.SetTextForeground(win_fg);
            const wxString note = "Mouse moves aim/paddle; Left-Click = Trigger/Fire, Right-Click = Offscreen/Cursor.";
            const auto ext = dc.GetTextExtent(note);
            dc.DrawText(note, b.x + (b.width - ext.x) / 2, b.y + 12);
        }

        if (!cap_font_.IsOk()) {
            cap_font_ = GetFont();
            cap_font_.SetPointSize(std::max(7, cap_font_.GetPointSize() - 2));
            cap_font_.SetWeight(wxFONTWEIGHT_BOLD);
            key_font_ = GetFont();
            key_font_.SetPointSize(std::max(8, key_font_.GetPointSize() - 1));
            key_font_.SetWeight(wxFONTWEIGHT_BOLD);
        }

        for (std::size_t i = 0; i < spots_.size(); ++i) {
            const auto& sp = spots_[i];
            const bool is_listen = (listening_idx_ == static_cast<int>(i));
            const bool is_hover = (hover_idx_ == static_cast<int>(i));
            const int bound = sp.binding ? *sp.binding : 0;
            const bool is_pressed = bound > 0 && held_keys_.contains(bound);

            if (!sp.cap_label.empty() && sp.cap_pos != 0) {
                dc.SetFont(cap_font_);
                if (sp.turbo) dc.SetTextForeground(win_fg);
                else if (!snes && (sp.cap_label == "B" || sp.cap_label == "A")) dc.SetTextForeground(wxColour(220, 52, 52));
                else dc.SetTextForeground(wxColour(95, 98, 106));

                const wxString cs = wx_utf8(sp.cap_label);
                const auto cext = dc.GetTextExtent(cs);
                const int cx = sp.hit.x + (sp.hit.width - cext.x) / 2;
                const int cy = (sp.cap_pos == 2) ? (sp.hit.y - cext.y - 2) : (sp.hit.GetBottom() + 4);
                dc.DrawText(cs, cx, cy);
            }

            wxColour fill(62, 65, 72);
            if (sp.round) {
                if (profile_ == 6) {
                    const int col = static_cast<int>(i) % 4;
                    fill = (col == 1 || col == 2) ? wxColour(208, 44, 44) : wxColour(42, 108, 196);
                } else if (snes && (sp.name == "X Button" || sp.name == "Y Button")) fill = wxColour(142, 126, 206);
                else if (snes) fill = wxColour(94, 68, 176);
                else fill = wxColour(208, 38, 38);
            } else if (sp.turbo) {
                fill = wxColour(82, 92, 108);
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
                dc.DrawRoundedRectangle(sp.hit, sp.turbo ? 5 : 4);
            }

            dc.SetFont(key_font_);
            const wxString ktxt = is_listen ? wxString("...") : short_key_badge(bound);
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
    wxFont cap_font_;
    wxFont key_font_;
    std::vector<Hotspot> spots_;
    std::unordered_set<int> held_keys_;
};

SettingsCategory parse_settings_category(std::string_view name) {
    const auto n = lower_str(std::string(name));
    if (n == "audio" || n == "sound") return SettingsCategory::Audio;
    if (n == "input" || n == "controls" || n == "controllers") return SettingsCategory::Input;
    if (n == "shortcuts" || n == "hotkeys" || n == "keys") return SettingsCategory::Shortcuts;
    if (n == "emulation" || n == "system" || n == "console") return SettingsCategory::Emulation;
    if (n == "interface" || n == "ui" || n == "theme") return SettingsCategory::Interface;
    if (n == "gallery" || n == "library") return SettingsCategory::Library;
    if (n == "directories" || n == "folders" || n == "paths" || n == "bios") return SettingsCategory::Directories;
    return SettingsCategory::Render;
}

SettingsWindow::SettingsWindow(wxWindow* parent, DesktopSettings& settings, ChangeCallback on_change)
    : wxFrame(parent, wxID_ANY, "Preferences", wxDefaultPosition, {740, 560},
              wxDEFAULT_FRAME_STYLE),
      settings_(settings),
      on_change_(std::move(on_change)),
      gtk_themes_(discover_installed_gtk_themes()) {
    SetMinSize({640, 480});

    shortcut_entries_ = {
        {"Emulation",   "Pause / Resume",           &settings_.hotkey_pause},
        {"Emulation",   "Fast-Forward (Hold)",      &settings_.hotkey_fast_forward},
        {"Emulation",   "Soft Reset Console",       &settings_.hotkey_reset},
        {"Emulation",   "Hard Power Cycle",         &settings_.hotkey_power},
        {"Emulation",   "Switch FDS Disk Side",     &settings_.hotkey_disk_side},
        {"Save States", "Quick Save to Slot",       &settings_.hotkey_save_state},
        {"Save States", "Quick Load from Slot",     &settings_.hotkey_load_state},
        {"Video/Audio", "Toggle Fullscreen",        &settings_.hotkey_fullscreen},
        {"Video/Audio", "Save PNG Screenshot",      &settings_.hotkey_screenshot},
        {"Video/Audio", "Toggle Audio Mute",        &settings_.hotkey_mute},
        {"Debug Tools", "Open CPU Debugger",        &settings_.hotkey_debugger},
        {"Debug Tools", "Open Memory Inspector",    &settings_.hotkey_memory},
    };

    auto* panel = new wxPanel(this, wxID_ANY);
    auto* root = new wxBoxSizer(wxVERTICAL);

    tabs_ = new wxNotebook(panel, wxID_ANY);
    tabs_->AddPage(build_render_page(tabs_), "Video");
    tabs_->AddPage(build_audio_page(tabs_), "Audio");
    tabs_->AddPage(build_input_page(tabs_), "Controllers");
    tabs_->AddPage(build_shortcuts_page(tabs_), "Shortcuts");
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

    auto* scaling_box = new wxStaticBoxSizer(wxVERTICAL, page, "Display && Scaling");
    auto* form = new wxFlexGridSizer(2, 10, 16);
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

    wxArrayString filters;
    for (int f = 0; f < kVideoFilterCount; ++f) {
        filters.Add(video_filter_name(static_cast<VideoFilter>(f)));
    }
    ch_filter_ = new wxChoice(page, wxID_ANY, wxDefaultPosition, wxDefaultSize, filters);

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
    form->Add(new wxStaticText(page, wxID_ANY, "Video Filter:"), 0, wxALIGN_CENTER_VERTICAL);
    form->Add(ch_filter_, 0, wxALIGN_CENTER_VERTICAL);
    form->Add(new wxStaticText(page, wxID_ANY, "Overscan Crop (px):"), 0, wxALIGN_CENTER_VERTICAL);
    form->Add(ov_row, 0, wxALIGN_CENTER_VERTICAL);
    scaling_box->Add(form, 0, wxEXPAND | wxALL, 10);

    cb_integer_ = new wxCheckBox(page, wxID_ANY, "Integer pixel scaling");
    scaling_box->Add(cb_integer_, 0, wxLEFT | wxRIGHT | wxBOTTOM, 10);

    auto* ovl_box = new wxStaticBoxSizer(wxVERTICAL, page, "Overlays && Layers");
    auto* ovl_form = new wxFlexGridSizer(2, 10, 16);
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

    ovl_form->Add(new wxStaticText(page, wxID_ANY, "Controller Input Overlay:"), 0, wxALIGN_CENTER_VERTICAL);
    ovl_form->Add(ch_input_overlay_, 0, wxALIGN_CENTER_VERTICAL);
    ovl_form->Add(new wxStaticText(page, wxID_ANY, "Overlay Corner:"), 0, wxALIGN_CENTER_VERTICAL);
    ovl_form->Add(ch_input_corner_, 0, wxALIGN_CENTER_VERTICAL);
    ovl_box->Add(ovl_form, 0, wxEXPAND | wxALL, 10);

    auto* layer_row = new wxBoxSizer(wxHORIZONTAL);
    cb_bg_layer_ = new wxCheckBox(page, wxID_ANY, "Background Layer");
    cb_spr_layer_ = new wxCheckBox(page, wxID_ANY, "Sprite Layer");
    cb_hud_ = new wxCheckBox(page, wxID_ANY, "Telemetry HUD");
    layer_row->Add(cb_bg_layer_, 0, wxRIGHT, 16);
    layer_row->Add(cb_spr_layer_, 0, wxRIGHT, 16);
    layer_row->Add(cb_hud_, 0);
    ovl_box->Add(layer_row, 0, wxLEFT | wxRIGHT | wxBOTTOM, 10);

    sizer->Add(scaling_box, 0, wxEXPAND | wxALL, 12);
    sizer->Add(ovl_box, 0, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, 12);
    page->SetSizer(sizer);

    const auto bind_chk = [this](wxCheckBox* cb, bool& field) {
        cb->Bind(wxEVT_CHECKBOX, [this, cb, &field](wxCommandEvent&) {
            field = cb->GetValue();
            notify_changed();
        });
    };
    bind_chk(cb_integer_, settings_.integer_scale);
    bind_chk(cb_bg_layer_, settings_.show_background);
    bind_chk(cb_spr_layer_, settings_.show_sprites);
    bind_chk(cb_hud_, settings_.show_hud);
    ch_filter_->Bind(wxEVT_CHOICE, [this](wxCommandEvent&) {
        settings_.video_filter = std::clamp(ch_filter_->GetSelection(), 0, kVideoFilterCount - 1);
        settings_.smooth_filter = (settings_.video_filter == static_cast<int>(VideoFilter::Bilinear));
        notify_changed();
    });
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
    out_box->Add(cb_mute_, 0, wxALL, 10);
    out_box->Add(vol_row, 0, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, 10);

    auto* nes_box = new wxStaticBoxSizer(wxHORIZONTAL, page, "NES / Famicom APU Channels");
    for (std::size_t i = 0; i < nes_ch_names.size(); ++i) {
        cb_nes_ch_[i] = new wxCheckBox(page, wxID_ANY, nes_ch_names[i]);
        cb_nes_ch_[i]->Bind(wxEVT_CHECKBOX, [this, i](wxCommandEvent&) {
            const auto bit = static_cast<std::uint8_t>(1u << i);
            if (cb_nes_ch_[i]->GetValue()) settings_.nes_channel_mute &= ~bit;
            else settings_.nes_channel_mute |= bit;
            notify_changed();
        });
        nes_box->Add(cb_nes_ch_[i], 0, wxALL, 10);
    }

    auto* snes_box = new wxStaticBoxSizer(wxVERTICAL, page, "SNES S-DSP Voices");
    auto* snes_grid = new wxGridSizer(4, 8, 10);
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
    snes_box->Add(snes_grid, 0, wxEXPAND | wxALL, 6);

    sizer->Add(out_box, 0, wxEXPAND | wxALL, 12);
    sizer->Add(nes_box, 0, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, 12);
    sizer->Add(snes_box, 0, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, 12);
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

    auto* ports_box = new wxStaticBoxSizer(wxVERTICAL, page, "Connected Console Ports && Expansion");
    auto* ports_grid = new wxFlexGridSizer(4, 6, 12);
    ports_grid->AddGrowableCol(1, 1);
    ports_grid->AddGrowableCol(3, 1);

    wxArrayString nes_devs;
    nes_devs.Add("Standard Joypad");
    nes_devs.Add("Four Score (4-Player)");
    nes_devs.Add("Zapper Light Gun");
    nes_devs.Add("Arkanoid Vaus Paddle");
    nes_devs.Add("Power Pad Mat");
    nes_devs.Add("SNES Joypad");
    nes_devs.Add("SNES Mouse");
    nes_devs.Add("None (Unplugged)");
    nes_devs.Add("Virtual Boy Pad");

    wxArrayString fc_exps;
    fc_exps.Add("None");
    fc_exps.Add("Hori 4-Players Adapter");
    fc_exps.Add("Family BASIC Keyboard");
    fc_exps.Add("Famicom Arkanoid Vaus");
    fc_exps.Add("Family Trainer Mat");
    fc_exps.Add("Famicom Zapper");
    fc_exps.Add("Konami Exciting Boxing");
    fc_exps.Add("Subor Mouse");

    wxArrayString snes_devs;
    snes_devs.Add("None (Unplugged)");
    snes_devs.Add("SNES Joypad");
    snes_devs.Add("SNES Mouse");
    snes_devs.Add("Super Scope (Port 2)");

    ch_nes_port_[0] = new wxChoice(page, wxID_ANY, wxDefaultPosition, wxDefaultSize, nes_devs);
    ch_nes_port_[1] = new wxChoice(page, wxID_ANY, wxDefaultPosition, wxDefaultSize, nes_devs);
    ch_fc_exp_ = new wxChoice(page, wxID_ANY, wxDefaultPosition, wxDefaultSize, fc_exps);
    ch_snes_port_[0] = new wxChoice(page, wxID_ANY, wxDefaultPosition, wxDefaultSize, snes_devs);
    ch_snes_port_[1] = new wxChoice(page, wxID_ANY, wxDefaultPosition, wxDefaultSize, snes_devs);

    ports_grid->Add(new wxStaticText(page, wxID_ANY, "NES Port 1:"), 0, wxALIGN_CENTER_VERTICAL);
    ports_grid->Add(ch_nes_port_[0], 0, wxEXPAND);
    ports_grid->Add(new wxStaticText(page, wxID_ANY, "NES Port 2:"), 0, wxALIGN_CENTER_VERTICAL);
    ports_grid->Add(ch_nes_port_[1], 0, wxEXPAND);

    ports_grid->Add(new wxStaticText(page, wxID_ANY, "SNES Port 1:"), 0, wxALIGN_CENTER_VERTICAL);
    ports_grid->Add(ch_snes_port_[0], 0, wxEXPAND);
    ports_grid->Add(new wxStaticText(page, wxID_ANY, "SNES Port 2:"), 0, wxALIGN_CENTER_VERTICAL);
    ports_grid->Add(ch_snes_port_[1], 0, wxEXPAND);

    ports_grid->Add(new wxStaticText(page, wxID_ANY, "FC Expansion:"), 0, wxALIGN_CENTER_VERTICAL);
    ports_grid->Add(ch_fc_exp_, 0, wxEXPAND);

    auto* gp_row = new wxBoxSizer(wxHORIZONTAL);
    cb_joystick_ = new wxCheckBox(page, wxID_ANY, "Gamepad (P1)");
    cb_bg_input_ = new wxCheckBox(page, wxID_ANY, "Background input");
    gp_row->Add(cb_joystick_, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, 10);
    gp_row->Add(cb_bg_input_, 0, wxALIGN_CENTER_VERTICAL);
    ports_grid->Add(new wxStaticText(page, wxID_ANY, "Host Input:"), 0, wxALIGN_CENTER_VERTICAL);
    ports_grid->Add(gp_row, 0, wxALIGN_CENTER_VERTICAL);

    ports_box->Add(ports_grid, 0, wxEXPAND | wxALL, 8);

    auto* top_row = new wxBoxSizer(wxHORIZONTAL);
    top_row->Add(new wxStaticText(page, wxID_ANY, "Configure Bindings:"), 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, 6);
    wxArrayString profiles;
    profiles.Add("NES / Famicom - Player 1");
    profiles.Add("NES / Famicom - Player 2 (+ FC Mic)");
    profiles.Add("NES / Famicom - Player 3 (4P)");
    profiles.Add("NES / Famicom - Player 4 (4P)");
    profiles.Add("SNES - Port 1");
    profiles.Add("SNES - Port 2");
    profiles.Add("Power Pad / Family Trainer (12-Pad Mat)");
    profiles.Add("Zapper / Super Scope / Vaus / Keyboard Mode");
    ch_input_profile_ = new wxChoice(page, wxID_ANY, wxDefaultPosition, wxDefaultSize, profiles);
    ch_input_profile_->SetSelection(0);
    top_row->Add(ch_input_profile_, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, 8);

    auto* btn_wizard = new wxButton(page, wxID_ANY, "Map All Wizard");
    auto* btn_clear = new wxButton(page, wxID_ANY, "Clear Profile");
    top_row->Add(btn_wizard, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, 6);
    top_row->Add(btn_clear, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, 14);
    top_row->AddStretchSpacer(1);

    top_row->Add(new wxStaticText(page, wxID_ANY, "Rapid-Fire:"), 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, 4);
    sl_turbo_fire_ = new wxSlider(page, wxID_ANY, 2, 1, 10, wxDefaultPosition, {96, -1});
    lbl_turbo_hz_ = new wxStaticText(page, wxID_ANY, "15.0 Hz", wxDefaultPosition, {60, -1});
    top_row->Add(sl_turbo_fire_, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, 4);
    top_row->Add(lbl_turbo_hz_, 0, wxALIGN_CENTER_VERTICAL);

    lbl_pad_prompt_ = new wxStaticText(page, wxID_ANY,
        "Click any button on the joypad to bind its key, right-click to clear, or press keys to test live.");
    pad_canvas_ = new ControllerDiagramCanvas(page, settings_,
        [this]() { notify_changed(); },
        [this](const wxString& msg) { if (lbl_pad_prompt_) lbl_pad_prompt_->SetLabel(msg); });

    sizer->Add(ports_box, 0, wxEXPAND | wxALL, 10);
    sizer->Add(top_row, 0, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, 8);
    sizer->Add(pad_canvas_, 1, wxEXPAND | wxLEFT | wxRIGHT, 10);
    sizer->Add(lbl_pad_prompt_, 0, wxEXPAND | wxALL, 8);
    page->SetSizer(sizer);

    for (int p = 0; p < 2; ++p) {
        ch_nes_port_[p]->Bind(wxEVT_CHOICE, [this, p](wxCommandEvent&) {
            const int sel = std::clamp(ch_nes_port_[p]->GetSelection(), 0, 8);
            settings_.nes_port_device[p] = sel;
            if (sel == 1) settings_.nes_port_device[1 - p] = 1;
            else if (settings_.nes_port_device[1 - p] == 1) settings_.nes_port_device[1 - p] = 0;
            ch_nes_port_[1 - p]->SetSelection(std::clamp(settings_.nes_port_device[1 - p], 0, 8));
            notify_changed();
        });
        ch_snes_port_[p]->Bind(wxEVT_CHOICE, [this, p](wxCommandEvent&) {
            settings_.snes_port_device[p] = std::clamp(ch_snes_port_[p]->GetSelection(), 0, 3);
            notify_changed();
        });
    }
    ch_fc_exp_->Bind(wxEVT_CHOICE, [this](wxCommandEvent&) {
        settings_.famicom_expansion = std::clamp(ch_fc_exp_->GetSelection(), 0, 7);
        notify_changed();
    });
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

wxPanel* SettingsWindow::build_shortcuts_page(wxWindow* parent) {
    auto* page = new wxPanel(parent, wxID_ANY);
    auto* sizer = new wxBoxSizer(wxVERTICAL);

    auto* hint = new wxStaticText(page, wxID_ANY,
        "Double-click any shortcut row (or select and click Rebind) to assign a key.");
    lv_shortcuts_ = new wxListView(page, wxID_ANY, wxDefaultPosition, wxDefaultSize,
                                   wxLC_REPORT | wxLC_SINGLE_SEL | wxLC_HRULES);
    lv_shortcuts_->AppendColumn("Category", wxLIST_FORMAT_LEFT, 130);
    lv_shortcuts_->AppendColumn("Action", wxLIST_FORMAT_LEFT, 270);
    lv_shortcuts_->AppendColumn("Bound Key", wxLIST_FORMAT_LEFT, 160);

    auto* btn_row = new wxBoxSizer(wxHORIZONTAL);
    auto* btn_rebind = new wxButton(page, wxID_ANY, "Rebind Selected...");
    auto* btn_unbind = new wxButton(page, wxID_ANY, "Unbind Selected");
    auto* btn_defaults = new wxButton(page, wxID_ANY, "Reset Default Shortcuts");
    btn_row->Add(btn_rebind, 0, wxRIGHT, 8);
    btn_row->Add(btn_unbind, 0, wxRIGHT, 12);
    btn_row->AddStretchSpacer(1);
    btn_row->Add(btn_defaults, 0);

    sizer->Add(hint, 0, wxALL, 12);
    sizer->Add(lv_shortcuts_, 1, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, 10);
    sizer->Add(btn_row, 0, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, 12);
    page->SetSizer(sizer);

    const auto rebind_selected = [this]() {
        const long sel = lv_shortcuts_->GetFirstSelected();
        if (sel < 0 || static_cast<std::size_t>(sel) >= shortcut_entries_.size()) return;
        auto& entry = shortcut_entries_[static_cast<std::size_t>(sel)];
        *entry.target = prompt_key_capture(entry.action, *entry.target);
        refresh_shortcuts_list();
        lv_shortcuts_->Select(sel);
        notify_changed();
    };

    lv_shortcuts_->Bind(wxEVT_LIST_ITEM_ACTIVATED, [rebind_selected](wxListEvent&) { rebind_selected(); });
    btn_rebind->Bind(wxEVT_BUTTON, [rebind_selected](wxCommandEvent&) { rebind_selected(); });
    btn_unbind->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) {
        const long sel = lv_shortcuts_->GetFirstSelected();
        if (sel < 0 || static_cast<std::size_t>(sel) >= shortcut_entries_.size()) return;
        *shortcut_entries_[static_cast<std::size_t>(sel)].target = 0;
        refresh_shortcuts_list();
        lv_shortcuts_->Select(sel);
        notify_changed();
    });
    btn_defaults->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) {
        const auto def = DesktopSettings::defaults();
        settings_.hotkey_pause = def.hotkey_pause;
        settings_.hotkey_fast_forward = def.hotkey_fast_forward;
        settings_.hotkey_save_state = def.hotkey_save_state;
        settings_.hotkey_load_state = def.hotkey_load_state;
        settings_.hotkey_reset = def.hotkey_reset;
        settings_.hotkey_power = def.hotkey_power;
        settings_.hotkey_fullscreen = def.hotkey_fullscreen;
        settings_.hotkey_screenshot = def.hotkey_screenshot;
        settings_.hotkey_mute = def.hotkey_mute;
        settings_.hotkey_disk_side = def.hotkey_disk_side;
        settings_.hotkey_debugger = def.hotkey_debugger;
        settings_.hotkey_memory = def.hotkey_memory;
        refresh_shortcuts_list();
        notify_changed();
    });

    return page;
}

void SettingsWindow::refresh_shortcuts_list() {
    if (!lv_shortcuts_) return;
    if (lv_shortcuts_->GetItemCount() == static_cast<int>(shortcut_entries_.size())) {
        for (std::size_t i = 0; i < shortcut_entries_.size(); ++i) {
            const auto r = static_cast<long>(i);
            const wxString key_str = wx_utf8(key_code_label(*shortcut_entries_[i].target));
            if (lv_shortcuts_->GetItemText(r, 2) != key_str) {
                lv_shortcuts_->SetItem(r, 2, key_str);
            }
        }
        return;
    }
    lv_shortcuts_->Freeze();
    lv_shortcuts_->DeleteAllItems();
    for (std::size_t i = 0; i < shortcut_entries_.size(); ++i) {
        const auto& e = shortcut_entries_[i];
        const long r = lv_shortcuts_->InsertItem(static_cast<long>(i), e.category);
        lv_shortcuts_->SetItem(r, 1, e.action);
        lv_shortcuts_->SetItem(r, 2, wx_utf8(key_code_label(*e.target)));
    }
    lv_shortcuts_->Thaw();
}

void SettingsWindow::refresh_input_buttons() {
    if (pad_canvas_ && ch_input_profile_) {
        pad_canvas_->set_profile(ch_input_profile_->GetSelection());
    }
    if (sl_turbo_fire_) {
        const int f = std::clamp(settings_.turbo_fire_frames, 1, 10);
        sl_turbo_fire_->SetValue(f);
        if (lbl_turbo_hz_) {
            lbl_turbo_hz_->SetLabel(wxString::Format("%.1f Hz", 30.0 / f));
        }
    }
}

wxPanel* SettingsWindow::build_emulation_page(wxWindow* parent) {
    auto* page = new wxPanel(parent, wxID_ANY);
    auto* sizer = new wxBoxSizer(wxVERTICAL);

    auto* hw_box = new wxStaticBoxSizer(wxVERTICAL, page, "Console, Speed && Session");
    auto* form = new wxFlexGridSizer(2, 10, 16);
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
    hw_box->Add(form, 0, wxEXPAND | wxALL, 10);
    hw_box->Add(cb_pause_blur_, 0, wxLEFT | wxRIGHT | wxBOTTOM, 6);
    hw_box->Add(cb_auto_resume_, 0, wxLEFT | wxRIGHT | wxBOTTOM, 6);
    hw_box->Add(cb_confirm_close_, 0, wxLEFT | wxRIGHT | wxBOTTOM, 10);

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

    quirk_box->Add(cb_dmc_dup_, 0, wxALL, 8);
    quirk_box->Add(cb_oam_decay_, 0, wxLEFT | wxRIGHT | wxBOTTOM, 6);
    quirk_box->Add(cb_ppu_2000_glitch_, 0, wxLEFT | wxRIGHT | wxBOTTOM, 8);
    quirk_box->Add(ram_row, 0, wxLEFT | wxRIGHT | wxBOTTOM, 10);

    sizer->Add(hw_box, 0, wxEXPAND | wxALL, 12);
    sizer->Add(quirk_box, 0, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, 12);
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

    auto* theme_box = new wxStaticBoxSizer(wxVERTICAL, page, "Theme && Appearance");
    auto* t_form = new wxFlexGridSizer(2, 10, 16);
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
    theme_box->Add(t_form, 0, wxEXPAND | wxALL, 10);

    auto* chrome_box = new wxStaticBoxSizer(wxVERTICAL, page, "Toolbar && Window Chrome");
    auto* c_form = new wxFlexGridSizer(2, 10, 16);
    c_form->AddGrowableCol(1, 1);

    wxArrayString tb_styles;
    tb_styles.Add("Icons + Text Labels");
    tb_styles.Add("Compact Icons Only");
    tb_styles.Add("Text Labels Only");
    ch_toolbar_style_ = new wxChoice(page, wxID_ANY, wxDefaultPosition, wxDefaultSize, tb_styles);
    c_form->Add(new wxStaticText(page, wxID_ANY, "Toolbar Style:"), 0, wxALIGN_CENTER_VERTICAL);
    c_form->Add(ch_toolbar_style_, 0, wxALIGN_CENTER_VERTICAL);
    chrome_box->Add(c_form, 0, wxEXPAND | wxALL, 10);

    auto* chrome_grid = new wxGridSizer(2, 6, 12);
    cb_show_toolbar_ = new wxCheckBox(page, wxID_ANY, "Show main toolbar (Ctrl+T)");
    cb_hide_tb_ingame_ = new wxCheckBox(page, wxID_ANY, "Auto-hide toolbar while in-game");
    cb_statusbar_ = new wxCheckBox(page, wxID_ANY, "Show status bar");
    cb_remember_size_ = new wxCheckBox(page, wxID_ANY, "Remember window size");
    chrome_grid->Add(cb_show_toolbar_, 0);
    chrome_grid->Add(cb_hide_tb_ingame_, 0);
    chrome_grid->Add(cb_statusbar_, 0);
    chrome_grid->Add(cb_remember_size_, 0);
    chrome_box->Add(chrome_grid, 0, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, 10);

    auto* badge_box = new wxStaticBoxSizer(wxVERTICAL, page, "Cover Grid Mini-Badges");
    cb_badge_console_ = new wxCheckBox(page, wxID_ANY, "Console badge (NES / FC / FDS / NSF / SNES)");
    cb_badge_region_ = new wxCheckBox(page, wxID_ANY, "Region badge when present in ROM (NTSC / PAL / Dendy)");
    cb_badge_mapper_ = new wxCheckBox(page, wxID_ANY, "Hardware / mapper badge (M0 / M4 / LoROM)");
    badge_box->Add(cb_badge_console_, 0, wxALL, 8);
    badge_box->Add(cb_badge_region_, 0, wxLEFT | wxRIGHT | wxBOTTOM, 6);
    badge_box->Add(cb_badge_mapper_, 0, wxLEFT | wxRIGHT | wxBOTTOM, 8);

    sizer->Add(theme_box, 0, wxEXPAND | wxALL, 12);
    sizer->Add(chrome_box, 0, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, 12);
    sizer->Add(badge_box, 0, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, 12);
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
    auto* form = new wxFlexGridSizer(2, 10, 16);
    form->AddGrowableCol(1, 1);

    wxArrayString modes;
    modes.Add("Table View (Sortable Columns)");
    modes.Add("Cover Grid View (Frameless)");
    ch_gallery_mode_ = new wxChoice(page, wxID_ANY, wxDefaultPosition, wxDefaultSize, modes);

    wxArrayString zooms;
    zooms.Add("Compact");
    zooms.Add("Standard");
    zooms.Add("Large");
    ch_card_zoom_ = new wxChoice(page, wxID_ANY, wxDefaultPosition, wxDefaultSize, zooms);

    form->Add(new wxStaticText(page, wxID_ANY, "Default Library View:"), 0, wxALIGN_CENTER_VERTICAL);
    form->Add(ch_gallery_mode_, 0, wxALIGN_CENTER_VERTICAL);
    form->Add(new wxStaticText(page, wxID_ANY, "Cover Grid Size:"), 0, wxALIGN_CENTER_VERTICAL);
    form->Add(ch_card_zoom_, 0, wxALIGN_CENTER_VERTICAL);
    gal_box->Add(form, 0, wxEXPAND | wxALL, 10);

    cb_rom_sidebar_ = new wxCheckBox(page, wxID_ANY, "Show right-hand Cartridge Inspector sidebar in library");
    cb_online_covers_ = new wxCheckBox(page, wxID_ANY, "Download boxart covers automatically (Libretro Thumbnails)");
    cb_updates_ = new wxCheckBox(page, wxID_ANY, "Check GitHub Releases for new versions in background");
    gal_box->Add(cb_rom_sidebar_, 0, wxLEFT | wxRIGHT | wxBOTTOM, 8);
    gal_box->Add(cb_online_covers_, 0, wxLEFT | wxRIGHT | wxBOTTOM, 8);
    gal_box->Add(cb_updates_, 0, wxLEFT | wxRIGHT | wxBOTTOM, 10);

    sizer->Add(gal_box, 0, wxEXPAND | wxALL, 12);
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
    lib_box->Add(lb_folders_, 1, wxEXPAND | wxALL, 10);
    lib_box->Add(btn_row, 0, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, 10);

    auto* bios_box = new wxStaticBoxSizer(wxVERTICAL, page, "Famicom Disk System BIOS (disksys.rom, 8 KiB)");
    auto* bios_row = new wxBoxSizer(wxHORIZONTAL);
    txt_bios_ = new wxTextCtrl(page, wxID_ANY, wxEmptyString, wxDefaultPosition, wxDefaultSize, wxTE_READONLY);
    auto* browse_bios = new wxButton(page, wxID_ANY, "Browse...");
    auto* clear_bios = new wxButton(page, wxID_ANY, "Clear");
    bios_row->Add(txt_bios_, 1, wxALIGN_CENTER_VERTICAL | wxRIGHT, 8);
    bios_row->Add(browse_bios, 0, wxRIGHT, 6);
    bios_row->Add(clear_bios, 0);
    bios_box->Add(bios_row, 0, wxEXPAND | wxALL, 10);

    sizer->Add(lib_box, 1, wxEXPAND | wxALL, 12);
    sizer->Add(bios_box, 0, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, 12);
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
    bool same = (lb_folders_->GetCount() == settings_.folders.size());
    if (same) {
        for (std::size_t i = 0; i < settings_.folders.size(); ++i) {
            if (lb_folders_->GetString(static_cast<unsigned>(i)) != wx_from_path(settings_.folders[i])) {
                same = false;
                break;
            }
        }
    }
    if (!same) {
        lb_folders_->Freeze();
        lb_folders_->Clear();
        for (const auto& folder : settings_.folders) {
            lb_folders_->Append(wx_from_path(folder));
        }
        lb_folders_->Thaw();
    }
    if (txt_bios_) {
        const wxString bios_str = wx_from_path(settings_.fds_bios);
        if (txt_bios_->GetValue() != bios_str) txt_bios_->ChangeValue(bios_str);
    }
}

void SettingsWindow::refresh_from_settings() {
    syncing_ = true;
    ch_aspect_mode_->SetSelection(std::clamp(settings_.aspect_mode, 0, 3));
    ch_scale_->SetSelection(std::clamp(settings_.window_scale, 0, 6));
    ch_filter_->SetSelection(std::clamp(settings_.video_filter, 0, kVideoFilterCount - 1));
    sp_overscan_v_->SetValue(std::clamp(settings_.overscan_v, 0, 16));
    sp_overscan_h_->SetValue(std::clamp(settings_.overscan_h, 0, 16));
    cb_integer_->SetValue(settings_.integer_scale);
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

    for (int p = 0; p < 2; ++p) {
        ch_nes_port_[p]->SetSelection(std::clamp(settings_.nes_port_device[p], 0, 8));
        ch_snes_port_[p]->SetSelection(std::clamp(settings_.snes_port_device[p], 0, 3));
    }
    ch_fc_exp_->SetSelection(std::clamp(settings_.famicom_expansion, 0, 7));
    cb_joystick_->SetValue(settings_.enable_joystick);
    cb_bg_input_->SetValue(settings_.background_input);
    refresh_input_buttons();
    refresh_shortcuts_list();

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
