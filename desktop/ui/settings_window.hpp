#pragma once

#include "services/desktop_settings.hpp"

#include <wx/button.h>
#include <wx/checkbox.h>
#include <wx/choice.h>
#include <wx/frame.h>
#include <wx/listbox.h>
#include <wx/listctrl.h>
#include <wx/notebook.h>
#include <wx/panel.h>
#include <wx/slider.h>
#include <wx/spinctrl.h>
#include <wx/stattext.h>
#include <wx/textctrl.h>

#include <array>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace nespole::desktop {

enum class SettingsCategory : int {
    Render = 0,
    Audio = 1,
    Input = 2,
    Shortcuts = 3,
    Emulation = 4,
    Interface = 5,
    Library = 6,
    Directories = 7,
};

SettingsCategory parse_settings_category(std::string_view name);

class ControllerDiagramCanvas;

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
    wxPanel* build_shortcuts_page(wxWindow* parent);
    wxPanel* build_emulation_page(wxWindow* parent);
    wxPanel* build_interface_page(wxWindow* parent);
    wxPanel* build_library_page(wxWindow* parent);
    wxPanel* build_directories_page(wxWindow* parent);

    void refresh_input_buttons();
    void refresh_shortcuts_list();
    void refresh_directories_list();
    void notify_changed(bool rescan = false);
    int prompt_key_capture(const wxString& action_name, int current_key);

    struct ShortcutEntry {
        const char* category;
        const char* action;
        int* target;
    };
    std::vector<ShortcutEntry> shortcut_entries_;

    DesktopSettings& settings_;
    ChangeCallback on_change_;
    bool syncing_{};
    std::vector<std::string> gtk_themes_;

    wxNotebook* tabs_{};

    wxChoice* ch_aspect_mode_{};
    wxChoice* ch_scale_{};
    wxSpinCtrl* sp_overscan_v_{};
    wxSpinCtrl* sp_overscan_h_{};
    wxCheckBox* cb_integer_{};
    wxCheckBox* cb_smooth_{};
    wxCheckBox* cb_bg_layer_{};
    wxCheckBox* cb_spr_layer_{};
    wxCheckBox* cb_hud_{};
    wxChoice* ch_input_overlay_{};
    wxChoice* ch_input_corner_{};

    wxCheckBox* cb_mute_{};
    wxSlider* sl_volume_{};
    std::array<wxCheckBox*, 5> cb_nes_ch_{};
    std::array<wxCheckBox*, 8> cb_snes_ch_{};

    std::array<wxChoice*, 2> ch_nes_port_{};
    wxChoice* ch_fc_exp_{};
    std::array<wxChoice*, 2> ch_snes_port_{};
    wxChoice* ch_input_profile_{};
    ControllerDiagramCanvas* pad_canvas_{};
    wxStaticText* lbl_pad_prompt_{};
    wxSlider* sl_turbo_fire_{};
    wxStaticText* lbl_turbo_hz_{};
    wxCheckBox* cb_joystick_{};
    wxCheckBox* cb_bg_input_{};

    wxListView* lv_shortcuts_{};

    wxChoice* ch_console_{};
    wxSlider* sl_speed_{};
    wxSlider* sl_turbo_{};
    wxSpinCtrl* sp_slot_{};
    wxCheckBox* cb_pause_blur_{};
    wxCheckBox* cb_auto_resume_{};
    wxCheckBox* cb_confirm_close_{};
    wxCheckBox* cb_dmc_dup_{};
    wxCheckBox* cb_oam_decay_{};
    wxCheckBox* cb_ppu_2000_glitch_{};
    wxChoice* ch_ram_init_{};

    wxChoice* ch_theme_mode_{};
    wxChoice* ch_gtk_theme_{};
    wxChoice* ch_toolbar_style_{};
    wxCheckBox* cb_show_toolbar_{};
    wxCheckBox* cb_hide_tb_ingame_{};
    wxCheckBox* cb_statusbar_{};
    wxCheckBox* cb_remember_size_{};
    wxCheckBox* cb_badge_console_{};
    wxCheckBox* cb_badge_region_{};
    wxCheckBox* cb_badge_mapper_{};

    wxChoice* ch_gallery_mode_{};
    wxCheckBox* cb_rom_sidebar_{};
    wxChoice* ch_card_zoom_{};
    wxCheckBox* cb_online_covers_{};
    wxCheckBox* cb_updates_{};

    wxListBox* lb_folders_{};
    wxTextCtrl* txt_bios_{};
};

}
