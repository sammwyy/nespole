#pragma once

#include "services/desktop_settings.hpp"

#include <wx/button.h>
#include <wx/checkbox.h>
#include <wx/choice.h>
#include <wx/frame.h>
#include <wx/listbox.h>
#include <wx/notebook.h>
#include <wx/panel.h>
#include <wx/slider.h>
#include <wx/textctrl.h>

#include <array>
#include <functional>

namespace nespole::desktop {

enum class SettingsCategory : int {
    Render = 0,
    Audio = 1,
    Input = 2,
    Directories = 3,
};

class SettingsWindow final : public wxFrame {
public:
    using ChangeCallback = std::function<void(bool rescan_library)>;

    SettingsWindow(wxWindow* parent, DesktopSettings& settings, ChangeCallback on_change);

    void open_category(SettingsCategory category);
    void refresh_from_settings();

private:
    wxPanel* build_render_page(wxWindow* parent);
    wxPanel* build_audio_page(wxWindow* parent);
    wxPanel* build_input_page(wxWindow* parent);
    wxPanel* build_directories_page(wxWindow* parent);
    void refresh_directories_list();
    void notify_changed(bool rescan = false);
    int prompt_key_capture(const wxString& action_name, int current_key);

    DesktopSettings& settings_;
    ChangeCallback on_change_;
    bool syncing_{};

    wxNotebook* tabs_{};
    wxChoice* ch_scale_{};
    wxCheckBox* cb_aspect_{};
    wxCheckBox* cb_integer_{};
    wxCheckBox* cb_smooth_{};
    wxCheckBox* cb_bg_layer_{};
    wxCheckBox* cb_spr_layer_{};
    wxCheckBox* cb_pause_blur_{};

    wxCheckBox* cb_mute_{};
    wxSlider* sl_volume_{};
    std::array<wxCheckBox*, 5> cb_nes_ch_{};

    std::array<std::array<wxButton*, 8>, 2> btn_keys_{};
    wxListBox* lb_folders_{};
    wxTextCtrl* txt_bios_{};
};

}
