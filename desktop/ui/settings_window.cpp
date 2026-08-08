#include "ui/settings_window.hpp"
#include "ui/wx_helpers.hpp"

#include <wx/dialog.h>
#include <wx/dirdlg.h>
#include <wx/filedlg.h>
#include <wx/sizer.h>
#include <wx/statbox.h>
#include <wx/stattext.h>

#include <algorithm>
#include <cmath>

namespace nespole::desktop {
namespace {

constexpr std::array<const char*, 5> nes_ch_names{"Pulse 1", "Pulse 2", "Triangle", "Noise", "DMC"};
constexpr std::array<const char*, 8> nes_btn_names{"A", "B", "Select", "Start", "Up", "Down", "Left", "Right"};

int normalize_captured_key(int key) {
    if (key >= 'a' && key <= 'z') return std::toupper(key);
    if (key == WXK_NUMPAD_ENTER) return WXK_RETURN;
    return key;
}

class KeyCaptureDialog final : public wxDialog {
public:
    KeyCaptureDialog(wxWindow* parent, const wxString& label, int initial)
        : wxDialog(parent, wxID_ANY, "Bind Key", wxDefaultPosition, {320, 140},
                   wxDEFAULT_DIALOG_STYLE | wxWANTS_CHARS),
          captured_(initial) {
        auto* sizer = new wxBoxSizer(wxVERTICAL);
        sizer->Add(new wxStaticText(this, wxID_ANY, "Press any key for '" + label + "'"), 1, wxALL | wxEXPAND, 14);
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

SettingsWindow::SettingsWindow(wxWindow* parent, DesktopSettings& settings, ChangeCallback on_change)
    : wxFrame(parent, wxID_ANY, "Preferences", wxDefaultPosition, {560, 440}, wxDEFAULT_FRAME_STYLE),
      settings_(settings),
      on_change_(std::move(on_change)) {
    SetMinSize({480, 380});
    auto* panel = new wxPanel(this, wxID_ANY);
    auto* root = new wxBoxSizer(wxVERTICAL);

    tabs_ = new wxNotebook(panel, wxID_ANY);
    tabs_->AddPage(build_render_page(tabs_), "Video");
    tabs_->AddPage(build_audio_page(tabs_), "Audio");
    tabs_->AddPage(build_input_page(tabs_), "Controllers");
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
        auto folders = settings_.folders;
        auto rec = settings_.recent;
        auto bios = settings_.fds_bios;
        settings_ = DesktopSettings::defaults();
        settings_.folders = std::move(folders);
        settings_.recent = std::move(rec);
        settings_.fds_bios = std::move(bios);
        refresh_from_settings();
        notify_changed(false);
    });
    close_btn->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { Hide(); });
    Bind(wxEVT_CLOSE_WINDOW, [this](wxCloseEvent& ev) {
        if (ev.CanVeto()) { Hide(); ev.Veto(); }
        else ev.Skip();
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
    return dlg.ShowModal() == wxID_OK ? dlg.captured() : current_key;
}

wxPanel* SettingsWindow::build_render_page(wxWindow* parent) {
    auto* page = new wxPanel(parent, wxID_ANY);
    auto* sizer = new wxBoxSizer(wxVERTICAL);

    auto* box = new wxStaticBoxSizer(wxVERTICAL, page, "Display && Scaling");
    auto* form = new wxFlexGridSizer(2, 8, 14);
    wxArrayString scales;
    scales.Add("Fit Window (Auto)");
    for (int s = 1; s <= 6; ++s) scales.Add(wxString::Format("%dx Native", s));
    ch_scale_ = new wxChoice(page, wxID_ANY, wxDefaultPosition, wxDefaultSize, scales);
    form->Add(new wxStaticText(page, wxID_ANY, "Maximum Scale:"), 0, wxALIGN_CENTER_VERTICAL);
    form->Add(ch_scale_, 0, wxALIGN_CENTER_VERTICAL);
    box->Add(form, 0, wxALL, 10);

    cb_aspect_ = new wxCheckBox(page, wxID_ANY, "8:7 NTSC pixel aspect ratio");
    cb_integer_ = new wxCheckBox(page, wxID_ANY, "Integer pixel scaling");
    cb_smooth_ = new wxCheckBox(page, wxID_ANY, "Bilinear filtering");
    cb_bg_layer_ = new wxCheckBox(page, wxID_ANY, "Show background layer");
    cb_spr_layer_ = new wxCheckBox(page, wxID_ANY, "Show sprite layer");
    cb_pause_blur_ = new wxCheckBox(page, wxID_ANY, "Pause emulation when window loses focus");

    for (auto* cb : {cb_aspect_, cb_integer_, cb_smooth_, cb_bg_layer_, cb_spr_layer_, cb_pause_blur_})
        box->Add(cb, 0, wxLEFT | wxRIGHT | wxBOTTOM, 8);

    sizer->Add(box, 0, wxEXPAND | wxALL, 12);
    page->SetSizer(sizer);

    ch_scale_->Bind(wxEVT_CHOICE, [this](wxCommandEvent&) { settings_.window_scale = std::max(0, ch_scale_->GetSelection()); notify_changed(); });
    cb_aspect_->Bind(wxEVT_CHECKBOX, [this](wxCommandEvent&) { settings_.aspect_ratio = cb_aspect_->GetValue(); notify_changed(); });
    cb_integer_->Bind(wxEVT_CHECKBOX, [this](wxCommandEvent&) { settings_.integer_scale = cb_integer_->GetValue(); notify_changed(); });
    cb_smooth_->Bind(wxEVT_CHECKBOX, [this](wxCommandEvent&) { settings_.smooth_filter = cb_smooth_->GetValue(); notify_changed(); });
    cb_bg_layer_->Bind(wxEVT_CHECKBOX, [this](wxCommandEvent&) { settings_.show_background = cb_bg_layer_->GetValue(); notify_changed(); });
    cb_spr_layer_->Bind(wxEVT_CHECKBOX, [this](wxCommandEvent&) { settings_.show_sprites = cb_spr_layer_->GetValue(); notify_changed(); });
    cb_pause_blur_->Bind(wxEVT_CHECKBOX, [this](wxCommandEvent&) { settings_.pause_on_focus_loss = cb_pause_blur_->GetValue(); notify_changed(); });
    return page;
}

wxPanel* SettingsWindow::build_audio_page(wxWindow* parent) {
    auto* page = new wxPanel(parent, wxID_ANY);
    auto* sizer = new wxBoxSizer(wxVERTICAL);

    auto* out_box = new wxStaticBoxSizer(wxVERTICAL, page, "Master Output");
    cb_mute_ = new wxCheckBox(page, wxID_ANY, "Mute audio output");
    auto* vol_row = new wxBoxSizer(wxHORIZONTAL);
    vol_row->Add(new wxStaticText(page, wxID_ANY, "Volume (%):"), 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, 12);
    sl_volume_ = new wxSlider(page, wxID_ANY, 65, 0, 100, wxDefaultPosition, wxDefaultSize, wxSL_HORIZONTAL | wxSL_VALUE_LABEL);
    vol_row->Add(sl_volume_, 1, wxEXPAND);
    out_box->Add(cb_mute_, 0, wxALL, 10);
    out_box->Add(vol_row, 0, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, 10);

    auto* ch_box = new wxStaticBoxSizer(wxHORIZONTAL, page, "APU Channels");
    for (std::size_t i = 0; i < nes_ch_names.size(); ++i) {
        cb_nes_ch_[i] = new wxCheckBox(page, wxID_ANY, nes_ch_names[i]);
        cb_nes_ch_[i]->Bind(wxEVT_CHECKBOX, [this, i](wxCommandEvent&) {
            const auto bit = static_cast<std::uint8_t>(1u << i);
            if (cb_nes_ch_[i]->GetValue()) settings_.nes_channel_mute &= ~bit;
            else settings_.nes_channel_mute |= bit;
            notify_changed();
        });
        ch_box->Add(cb_nes_ch_[i], 0, wxALL, 8);
    }

    sizer->Add(out_box, 0, wxEXPAND | wxALL, 12);
    sizer->Add(ch_box, 0, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, 12);
    page->SetSizer(sizer);

    cb_mute_->Bind(wxEVT_CHECKBOX, [this](wxCommandEvent&) { settings_.mute = cb_mute_->GetValue(); notify_changed(); });
    sl_volume_->Bind(wxEVT_SLIDER, [this](wxCommandEvent&) { settings_.volume = sl_volume_->GetValue() / 100.0; notify_changed(); });
    return page;
}

wxPanel* SettingsWindow::build_input_page(wxWindow* parent) {
    auto* page = new wxPanel(parent, wxID_ANY);
    auto* sizer = new wxBoxSizer(wxHORIZONTAL);

    for (std::size_t p = 0; p < 2; ++p) {
        auto* box = new wxStaticBoxSizer(wxVERTICAL, page, wxString::Format("Player %zu", p + 1));
        auto* grid = new wxFlexGridSizer(2, 6, 12);
        grid->AddGrowableCol(1, 1);
        for (std::size_t b = 0; b < 8; ++b) {
            grid->Add(new wxStaticText(page, wxID_ANY, nes_btn_names[b]), 0, wxALIGN_CENTER_VERTICAL);
            btn_keys_[p][b] = new wxButton(page, wxID_ANY, "", wxDefaultPosition, {100, -1});
            btn_keys_[p][b]->Bind(wxEVT_BUTTON, [this, p, b](wxCommandEvent&) {
                settings_.nes_keys[p][b] = prompt_key_capture(
                    wxString::Format("P%zu %s", p + 1, nes_btn_names[b]), settings_.nes_keys[p][b]);
                refresh_from_settings();
                notify_changed();
            });
            grid->Add(btn_keys_[p][b], 1, wxEXPAND);
        }
        box->Add(grid, 1, wxEXPAND | wxALL, 8);
        sizer->Add(box, 1, wxEXPAND | wxALL, 10);
    }
    page->SetSizer(sizer);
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
    btn_row->Add(add_btn, 0, wxRIGHT, 8);
    btn_row->Add(rem_btn, 0);
    lib_box->Add(lb_folders_, 1, wxEXPAND | wxALL, 10);
    lib_box->Add(btn_row, 0, wxLEFT | wxRIGHT | wxBOTTOM, 10);

    auto* bios_box = new wxStaticBoxSizer(wxVERTICAL, page, "FDS BIOS (disksys.rom)");
    auto* bios_row = new wxBoxSizer(wxHORIZONTAL);
    txt_bios_ = new wxTextCtrl(page, wxID_ANY, wxEmptyString, wxDefaultPosition, wxDefaultSize, wxTE_READONLY);
    auto* browse_bios = new wxButton(page, wxID_ANY, "Browse...");
    bios_row->Add(txt_bios_, 1, wxALIGN_CENTER_VERTICAL | wxRIGHT, 8);
    bios_row->Add(browse_bios, 0);
    bios_box->Add(bios_row, 0, wxEXPAND | wxALL, 10);

    sizer->Add(lib_box, 1, wxEXPAND | wxALL, 12);
    sizer->Add(bios_box, 0, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, 12);
    page->SetSizer(sizer);

    add_btn->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) {
        wxDirDialog dlg(this, "Choose ROM Folder");
        if (dlg.ShowModal() != wxID_OK) return;
        auto folder = path_from_wx(dlg.GetPath());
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
    browse_bios->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) {
        wxFileDialog dlg(this, "Select FDS BIOS", wxEmptyString, "disksys.rom",
                         "BIOS ROM (*.rom;*.bin)|*.rom;*.bin|All files (*.*)|*.*", wxFD_OPEN | wxFD_FILE_MUST_EXIST);
        if (dlg.ShowModal() == wxID_OK) {
            settings_.fds_bios = path_from_wx(dlg.GetPath());
            txt_bios_->SetValue(wx_from_path(settings_.fds_bios));
            notify_changed(false);
        }
    });
    return page;
}

void SettingsWindow::refresh_directories_list() {
    if (!lb_folders_) return;
    lb_folders_->Clear();
    for (const auto& f : settings_.folders) lb_folders_->Append(wx_from_path(f));
    if (txt_bios_) txt_bios_->SetValue(wx_from_path(settings_.fds_bios));
}

void SettingsWindow::refresh_from_settings() {
    syncing_ = true;
    ch_scale_->SetSelection(std::clamp(settings_.window_scale, 0, 6));
    cb_aspect_->SetValue(settings_.aspect_ratio);
    cb_integer_->SetValue(settings_.integer_scale);
    cb_smooth_->SetValue(settings_.smooth_filter);
    cb_bg_layer_->SetValue(settings_.show_background);
    cb_spr_layer_->SetValue(settings_.show_sprites);
    cb_pause_blur_->SetValue(settings_.pause_on_focus_loss);
    cb_mute_->SetValue(settings_.mute);
    sl_volume_->SetValue(static_cast<int>(std::round(settings_.volume * 100.0)));
    for (std::size_t i = 0; i < cb_nes_ch_.size(); ++i)
        cb_nes_ch_[i]->SetValue((settings_.nes_channel_mute & (1u << i)) == 0);
    for (std::size_t p = 0; p < 2; ++p)
        for (std::size_t b = 0; b < 8; ++b)
            btn_keys_[p][b]->SetLabel(wx_utf8(key_code_label(settings_.nes_keys[p][b])));
    refresh_directories_list();
    syncing_ = false;
}

}
