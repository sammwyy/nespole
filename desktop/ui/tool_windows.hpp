#pragma once

#include "common/system.hpp"
#include "common/tas.hpp"
#include "files/mods.hpp"
#include "files/rom_registry.hpp"

#include <wx/button.h>
#include <wx/checkbox.h>
#include <wx/checklst.h>
#include <wx/frame.h>
#include <wx/gauge.h>
#include <wx/statbmp.h>
#include <wx/stattext.h>
#include <wx/textctrl.h>

#include <filesystem>
#include <functional>
#include <span>
#include <string>
#include <vector>

namespace nespole::desktop {

class CheatsWindow final : public wxFrame {
public:
    struct Context {
        std::filesystem::path config_home;
        RomRegistry* registry{};
        std::function<void()> on_cheats_updated;
        std::function<void()> on_registry_updated;
    };

    CheatsWindow(wxWindow* parent, Context ctx);

    void open_for_rom(const std::string& rom_id, const std::string& title,
                      const std::filesystem::path& path, bool is_snes);

private:
    void reload_list();
    void save_and_apply();

    Context ctx_;
    std::string rom_id_;
    std::string title_;
    std::filesystem::path rom_path_;
    bool is_snes_{};
    std::vector<CheatItem> items_;

    wxStaticText* lbl_rom_info_{};
    wxCheckBox* cb_favorite_{};
    wxTextCtrl* txt_notes_{};
    wxCheckListBox* clb_cheats_{};
    wxTextCtrl* txt_name_{};
    wxTextCtrl* txt_code_{};
    wxStaticText* lbl_status_{};
};

class ModsWindow final : public wxFrame {
public:
    ModsWindow(wxWindow* parent, std::filesystem::path config_home,
               std::function<void(const std::filesystem::path&)> on_reload_rom);

    void open_for_rom(const std::string& base_rom_id, const std::string& title,
                      const std::filesystem::path& rom_path);

private:
    void refresh_mods();
    void persist_order_and_enabled();

    std::filesystem::path config_home_;
    std::function<void(const std::filesystem::path&)> on_reload_rom_;
    std::string rom_id_;
    std::string title_;
    std::filesystem::path rom_path_;
    std::vector<Mod> mods_;

    wxStaticText* lbl_header_{};
    wxCheckListBox* clb_mods_{};
    wxStaticText* lbl_status_{};
};

class TasPlayerWindow final : public wxFrame {
public:
    struct Bridge {
        std::function<bool(const std::filesystem::path&)> start_movie;
        std::function<void()> stop_movie;
        std::function<void()> restart_movie;
        std::function<const tas::Playback*()> current_playback;
        std::function<bool()> is_paused;
        std::function<void(bool)> set_paused;
        std::function<void()> step_frame;
    };

    TasPlayerWindow(wxWindow* parent, Bridge bridge);
    void refresh_view();

private:
    Bridge bridge_;
    wxStaticText* lbl_movie_info_{};
    wxStaticText* lbl_inputs_{};
    wxGauge* gauge_progress_{};
    wxButton* btn_play_pause_{};
};

class DecompilerExtractorWindow final : public wxFrame {
public:
    struct SourceProvider {
        std::function<System*()> live_system;
        std::function<std::span<const std::uint8_t>()> live_rom_bytes;
        std::function<std::filesystem::path()> live_rom_path;
        std::filesystem::path config_home;
    };

    DecompilerExtractorWindow(wxWindow* parent, SourceProvider provider);

    void open_with_target(const std::filesystem::path& optional_rom = {});
    void refresh_listing();

private:
    bool ensure_target_loaded(std::unique_ptr<System>& temp_owner,
                              std::vector<std::uint8_t>& temp_bytes,
                              System*& out_sys,
                              std::span<const std::uint8_t>& out_bytes,
                              std::filesystem::path& out_path);

    SourceProvider provider_;
    std::filesystem::path custom_rom_path_;

    wxStaticText* lbl_summary_{};
    wxTextCtrl* txt_start_{};
    wxTextCtrl* txt_end_{};
    wxCheckBox* cb_pseudo_c_{};
    wxTextCtrl* txt_code_view_{};
    wxStaticText* lbl_status_{};
};

class CartridgePeripheralsWindow final : public wxFrame {
public:
    struct Bridge {
        std::function<System*()> system;
        std::function<bool()> keyboard_passthrough;
        std::function<void(bool)> set_keyboard_passthrough;
    };

    explicit CartridgePeripheralsWindow(wxWindow* parent, Bridge bridge);
    void refresh_view();

private:
    Bridge bridge_;
    wxStaticText* lbl_detected_{};
    wxCheckBox* cb_kbd_pass_{};
    wxTextCtrl* txt_barcode_{};
    wxButton* btn_scan_barcode_{};
    wxButton* btn_insert_sub_{};
    wxButton* btn_eject_sub_{};
    wxCheckBox* cb_karaoke_mic_{};
    wxCheckBox* cb_karaoke_a_{};
    wxCheckBox* cb_karaoke_b_{};
    wxCheckBox* cb_ir_sensor_{};
    wxCheckBox* cb_tape_in_{};
    wxStaticText* lbl_tape_leds_{};
    wxStaticBitmap* bmp_cart_lcd_{};
    wxStaticText* lbl_status_{};
};

}
