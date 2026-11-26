#include "ui/settings_window.hpp"
#include "files/battery_file.hpp"
#include "files/mods.hpp"
#include "ui/wx_helpers.hpp"

#include <wx/button.h>
#include <wx/dialog.h>
#include <wx/dirdlg.h>
#include <wx/filedlg.h>
#include <wx/sizer.h>
#include <wx/statbox.h>
#include <wx/stattext.h>
#include <wx/utils.h>

#include <algorithm>
#include <cmath>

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
    top_row->Add(new wxStaticText(page, wxID_ANY, "Controller Port:"), 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, 8);
    wxArrayString profiles;
    profiles.Add("NES / Famicom - Port 1");
    profiles.Add("NES / Famicom - Port 2");
    profiles.Add("SNES - Port 1");
    profiles.Add("SNES - Port 2");
    ch_input_profile_ = new wxChoice(page, wxID_ANY, wxDefaultPosition, wxDefaultSize, profiles);
    ch_input_profile_->SetSelection(0);
    top_row->Add(ch_input_profile_, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, 16);

    cb_joystick_ = new wxCheckBox(page, wxID_ANY, "Enable gamepad (Port 1)");
    cb_bg_input_ = new wxCheckBox(page, wxID_ANY, "Allow gamepad while unfocused");
    top_row->Add(cb_joystick_, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, 12);
    top_row->Add(cb_bg_input_, 0, wxALIGN_CENTER_VERTICAL);
    sizer->Add(top_row, 0, wxEXPAND | wxALL, 10);

    auto* pad_box = new wxStaticBoxSizer(wxVERTICAL, page, "Button Mapping (click button to rebind)");
    input_grid_panel_ = new wxPanel(page, wxID_ANY);
    pad_box->Add(input_grid_panel_, 1, wxEXPAND | wxALL, 8);
    sizer->Add(pad_box, 1, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, 10);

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
    hk_box->Add(hk_grid, 0, wxEXPAND | wxALL, 8);

    sizer->Add(hk_box, 0, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, 10);
    page->SetSizer(sizer);

    ch_input_profile_->Bind(wxEVT_CHOICE, [this](wxCommandEvent&) { refresh_input_buttons(); });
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
    if (!input_grid_panel_) return;
    input_grid_panel_->DestroyChildren();
    auto* grid = new wxFlexGridSizer(4, 8, 12);
    grid->AddGrowableCol(1, 1);
    grid->AddGrowableCol(3, 1);

    const int prof = ch_input_profile_ ? ch_input_profile_->GetSelection() : 0;
    const bool is_snes = prof >= 2;
    const std::size_t port = static_cast<std::size_t>(prof % 2);
    const std::size_t count = is_snes ? snes_btn_names.size() : nes_btn_names.size();

    for (std::size_t i = 0; i < count; ++i) {
        const char* bname = is_snes ? snes_btn_names[i] : nes_btn_names[i];
        const int cur = is_snes ? settings_.snes_keys[port][i] : settings_.nes_keys[port][i];
        auto* lbl = new wxStaticText(input_grid_panel_, wxID_ANY, wxString(bname) + ":");
        auto* btn = new wxButton(input_grid_panel_, wxID_ANY, wx_utf8(key_code_label(cur)), wxDefaultPosition, {110, -1});
        btn->Bind(wxEVT_BUTTON, [this, is_snes, port, i, bname](wxCommandEvent&) {
            int& slot = is_snes ? settings_.snes_keys[port][i] : settings_.nes_keys[port][i];
            slot = prompt_key_capture(bname, slot);
            refresh_input_buttons();
            notify_changed();
        });
        grid->Add(lbl, 0, wxALIGN_CENTER_VERTICAL);
        grid->Add(btn, 0, wxEXPAND);
    }

    input_grid_panel_->SetSizer(grid);
    input_grid_panel_->Layout();
    input_grid_panel_->GetParent()->Layout();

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
