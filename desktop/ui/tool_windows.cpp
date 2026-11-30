#include "ui/tool_windows.hpp"
#include "cli/png.hpp"
#include "common/rom_size.hpp"
#include "files/battery_file.hpp"
#include "nes/bandai_peripherals.hpp"
#include "nes/datach.hpp"
#include "nes/educational_peripherals.hpp"
#include "nes/nes.hpp"
#include "nes/sunsoft.hpp"
#include "nes/waixing_peripherals.hpp"
#include "snes/snes.hpp"
#include "tools/extractor.hpp"
#include "ui/wx_helpers.hpp"

#include <wx/dirdlg.h>
#include <wx/filedlg.h>
#include <wx/font.h>
#include <wx/msgdlg.h>
#include <wx/sizer.h>
#include <wx/statbox.h>

#include <algorithm>
#include <cstdio>

namespace nespole::desktop {
namespace {

wxFont mono_tool_font() {
    return wxFont(wxFontInfo(10).Family(wxFONTFAMILY_TELETYPE));
}

void hide_instead_of_destroy(wxFrame* f) {
    f->Bind(wxEVT_CLOSE_WINDOW, [f](wxCloseEvent& ev) {
        if (ev.CanVeto()) {
            f->Hide();
            ev.Veto();
        } else {
            ev.Skip();
        }
    });
}

bool parse_hex_range(const wxString& s, std::uint32_t& out) {
    auto str = s.ToStdString();
    std::erase_if(str, [](unsigned char c) { return std::isspace(c); });
    if (str.starts_with("0x") || str.starts_with("0X")) str.erase(0, 2);
    else if (str.starts_with("$")) str.erase(0, 1);
    if (str.empty()) return false;
    char* end = nullptr;
    const unsigned long v = std::strtoul(str.c_str(), &end, 16);
    if (end != str.c_str() + str.size()) return false;
    out = static_cast<std::uint32_t>(v);
    return true;
}

}

CheatsWindow::CheatsWindow(wxWindow* parent, Context ctx)
    : wxFrame(parent, wxID_ANY, "Cheats & Per-ROM Registry", wxDefaultPosition, {600, 560},
              wxDEFAULT_FRAME_STYLE),
      ctx_(std::move(ctx)) {
    auto* root = new wxBoxSizer(wxVERTICAL);

    auto* meta_box = new wxStaticBoxSizer(wxVERTICAL, this, "Cartridge Registry Profile");
    lbl_rom_info_ = new wxStaticText(this, wxID_ANY, "No ROM selected");
    cb_favorite_ = new wxCheckBox(this, wxID_ANY, "Pin cartridge as Favorite in Gallery");
    auto* notes_row = new wxBoxSizer(wxHORIZONTAL);
    notes_row->Add(new wxStaticText(this, wxID_ANY, "Notes:"), 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, 8);
    txt_notes_ = new wxTextCtrl(this, wxID_ANY, wxEmptyString);
    auto* btn_save_notes = new wxButton(this, wxID_ANY, "Save Notes");
    notes_row->Add(txt_notes_, 1, wxALIGN_CENTER_VERTICAL | wxRIGHT, 6);
    notes_row->Add(btn_save_notes, 0, wxALIGN_CENTER_VERTICAL);

    meta_box->Add(lbl_rom_info_, 0, wxALL, 6);
    meta_box->Add(cb_favorite_, 0, wxLEFT | wxRIGHT | wxBOTTOM, 6);
    meta_box->Add(notes_row, 0, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, 6);

    auto* list_box = new wxStaticBoxSizer(wxVERTICAL, this, "Registered Cheats for This ROM (Game Genie / PAR / Raw)");
    clb_cheats_ = new wxCheckListBox(this, wxID_ANY);
    clb_cheats_->SetFont(mono_tool_font());
    auto* list_btns = new wxBoxSizer(wxHORIZONTAL);
    auto* btn_remove = new wxButton(this, wxID_ANY, "Delete Selected");
    auto* btn_enable_all = new wxButton(this, wxID_ANY, "Enable All");
    auto* btn_disable_all = new wxButton(this, wxID_ANY, "Disable All");
    list_btns->Add(btn_remove, 0, wxRIGHT, 6);
    list_btns->Add(btn_enable_all, 0, wxRIGHT, 6);
    list_btns->Add(btn_disable_all, 0);
    list_box->Add(clb_cheats_, 1, wxEXPAND | wxALL, 6);
    list_box->Add(list_btns, 0, wxLEFT | wxRIGHT | wxBOTTOM, 6);

    auto* add_box = new wxStaticBoxSizer(wxVERTICAL, this, "Add Cheat Code (e.g. SXIOPO, AATOZA+075A:09, 7E0DBE:09)");
    auto* add_row = new wxBoxSizer(wxHORIZONTAL);
    txt_name_ = new wxTextCtrl(this, wxID_ANY, wxEmptyString, wxDefaultPosition, {160, -1});
    txt_name_->SetHint("Description (Infinite Lives)");
    txt_code_ = new wxTextCtrl(this, wxID_ANY, wxEmptyString, wxDefaultPosition, wxDefaultSize, wxTE_PROCESS_ENTER);
    txt_code_->SetHint("Code (SXIOPO or 075A:09)");
    txt_code_->SetFont(mono_tool_font());
    auto* btn_add = new wxButton(this, wxID_ANY, "Add Cheat");
    add_row->Add(txt_name_, 0, wxRIGHT, 6);
    add_row->Add(txt_code_, 1, wxRIGHT, 6);
    add_row->Add(btn_add, 0);
    lbl_status_ = new wxStaticText(this, wxID_ANY, "");
    add_box->Add(add_row, 0, wxEXPAND | wxALL, 6);
    add_box->Add(lbl_status_, 0, wxLEFT | wxRIGHT | wxBOTTOM, 6);

    root->Add(meta_box, 0, wxEXPAND | wxALL, 10);
    root->Add(list_box, 1, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, 10);
    root->Add(add_box, 0, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, 10);
    SetSizer(root);

    cb_favorite_->Bind(wxEVT_CHECKBOX, [this](wxCommandEvent&) {
        if (rom_id_.empty() || !ctx_.registry) return;
        ctx_.registry->toggle_favorite(rom_id_, title_, rom_path_);
        ctx_.registry->save();
        if (ctx_.on_registry_updated) ctx_.on_registry_updated();
    });
    btn_save_notes->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) {
        if (rom_id_.empty() || !ctx_.registry) return;
        const auto u8 = txt_notes_->GetValue().utf8_str();
        ctx_.registry->set_notes(rom_id_, std::string(u8.data(), u8.length()));
        ctx_.registry->save();
        lbl_status_->SetLabel("Saved ROM notes.");
        if (ctx_.on_registry_updated) ctx_.on_registry_updated();
    });

    const auto add_handler = [this](wxCommandEvent&) {
        if (rom_id_.empty()) return;
        const auto code_u8 = txt_code_->GetValue().utf8_str();
        const std::string raw_code(code_u8.data(), code_u8.length());
        std::string err;
        auto decoded = decode_cheat_code(raw_code, is_snes_, err);
        if (!decoded) {
            lbl_status_->SetLabel("Error: " + wx_utf8(err));
            return;
        }
        const auto name_u8 = txt_name_->GetValue().utf8_str();
        std::string name(name_u8.data(), name_u8.length());
        if (name.empty()) name = decoded->normalized;
        items_.push_back({std::move(name), decoded->normalized, true});
        txt_name_->Clear();
        txt_code_->Clear();
        reload_list();
        save_and_apply();
        lbl_status_->SetLabel("Added cheat: " + wx_utf8(decoded->normalized));
    };
    btn_add->Bind(wxEVT_BUTTON, add_handler);
    txt_code_->Bind(wxEVT_TEXT_ENTER, add_handler);

    clb_cheats_->Bind(wxEVT_CHECKLISTBOX, [this](wxCommandEvent& ev) {
        const int idx = ev.GetInt();
        if (idx >= 0 && static_cast<std::size_t>(idx) < items_.size()) {
            items_[static_cast<std::size_t>(idx)].enabled = clb_cheats_->IsChecked(static_cast<unsigned>(idx));
            save_and_apply();
        }
    });
    btn_remove->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) {
        const int sel = clb_cheats_->GetSelection();
        if (sel >= 0 && static_cast<std::size_t>(sel) < items_.size()) {
            items_.erase(items_.begin() + sel);
            reload_list();
            save_and_apply();
        }
    });
    btn_enable_all->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) {
        for (auto& it : items_) it.enabled = true;
        reload_list();
        save_and_apply();
    });
    btn_disable_all->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) {
        for (auto& it : items_) it.enabled = false;
        reload_list();
        save_and_apply();
    });

    hide_instead_of_destroy(this);
}

void CheatsWindow::open_for_rom(const std::string& rom_id, const std::string& title,
                                const std::filesystem::path& path, bool is_snes) {
    rom_id_ = rom_id;
    title_ = title;
    rom_path_ = path;
    is_snes_ = is_snes;

    std::uint64_t secs = 0, plays = 0;
    bool fav = false;
    std::string notes;
    if (ctx_.registry) {
        if (const auto* e = ctx_.registry->find(rom_id_)) {
            secs = e->play_seconds;
            plays = e->play_count;
            fav = e->favorite;
            notes = e->notes;
        }
    }

    lbl_rom_info_->SetLabel(wxString::Format("%s  |  ID: %s  |  Sessions: %llu (%s)",
        wx_utf8(title_), wx_utf8(rom_id_), static_cast<unsigned long long>(plays),
        wx_utf8(format_duration_short(secs))));
    cb_favorite_->SetValue(fav);
    txt_notes_->ChangeValue(wx_utf8(notes));

    CheatStore store(ctx_.config_home, rom_id_);
    items_ = store.load();
    reload_list();
    lbl_status_->SetLabel("");
    Show();
    Raise();
}

void CheatsWindow::reload_list() {
    clb_cheats_->Clear();
    for (std::size_t i = 0; i < items_.size(); ++i) {
        const auto label = wxString::Format("%-24s  [%s]", wx_utf8(items_[i].name), wx_utf8(items_[i].code));
        const unsigned pos = clb_cheats_->Append(label);
        clb_cheats_->Check(pos, items_[i].enabled);
    }
}

void CheatsWindow::save_and_apply() {
    if (rom_id_.empty()) return;
    CheatStore store(ctx_.config_home, rom_id_);
    std::string err;
    if (!store.save(items_, err)) {
        lbl_status_->SetLabel(wx_utf8(err));
        return;
    }
    if (ctx_.on_cheats_updated) ctx_.on_cheats_updated();
}

ModsWindow::ModsWindow(wxWindow* parent, std::filesystem::path config_home,
                       std::function<void(const std::filesystem::path&)> on_reload_rom)
    : wxFrame(parent, wxID_ANY, "ROM Patches & Mods Manager (IPS / BPS / UPS)", wxDefaultPosition, {560, 440},
              wxDEFAULT_FRAME_STYLE),
      config_home_(std::move(config_home)),
      on_reload_rom_(std::move(on_reload_rom)) {
    auto* root = new wxBoxSizer(wxVERTICAL);
    lbl_header_ = new wxStaticText(this, wxID_ANY, "No ROM selected");
    root->Add(lbl_header_, 0, wxALL, 10);

    auto* box = new wxStaticBoxSizer(wxVERTICAL, this, "Installed Soft-Patches (applied non-destructively in order)");
    clb_mods_ = new wxCheckListBox(this, wxID_ANY);
    auto* row = new wxBoxSizer(wxHORIZONTAL);
    auto* btn_add = new wxButton(this, wxID_ANY, "Import Patch (.ips/.bps/.ups)...");
    auto* btn_up = new wxButton(this, wxID_ANY, "Move Up");
    auto* btn_down = new wxButton(this, wxID_ANY, "Move Down");
    auto* btn_del = new wxButton(this, wxID_ANY, "Remove");
    auto* btn_apply = new wxButton(this, wxID_ANY, "Apply && Reload ROM");

    row->Add(btn_add, 0, wxRIGHT, 6);
    row->Add(btn_up, 0, wxRIGHT, 4);
    row->Add(btn_down, 0, wxRIGHT, 6);
    row->Add(btn_del, 0, wxRIGHT, 12);
    row->AddStretchSpacer(1);
    row->Add(btn_apply, 0);

    lbl_status_ = new wxStaticText(this, wxID_ANY, "");
    box->Add(clb_mods_, 1, wxEXPAND | wxALL, 6);
    box->Add(row, 0, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, 6);
    box->Add(lbl_status_, 0, wxLEFT | wxRIGHT | wxBOTTOM, 6);

    root->Add(box, 1, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, 10);
    SetSizer(root);

    btn_add->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) {
        if (rom_id_.empty()) return;
        wxFileDialog dlg(this, "Import IPS / BPS / UPS Patch", wxEmptyString, wxEmptyString,
                         "ROM Patches (*.ips;*.bps;*.ups)|*.ips;*.bps;*.ups|All files (*.*)|*.*",
                         wxFD_OPEN | wxFD_FILE_MUST_EXIST);
        if (dlg.ShowModal() != wxID_OK) return;
        std::string err;
        ModLibrary lib(config_home_, rom_id_);
        if (!lib.add(path_from_wx(dlg.GetPath()), err)) {
            lbl_status_->SetLabel(wx_utf8(err));
            return;
        }
        refresh_mods();
        lbl_status_->SetLabel("Imported patch successfully.");
    });

    clb_mods_->Bind(wxEVT_CHECKLISTBOX, [this](wxCommandEvent& ev) {
        const int idx = ev.GetInt();
        if (idx >= 0 && static_cast<std::size_t>(idx) < mods_.size()) {
            mods_[static_cast<std::size_t>(idx)].enabled = clb_mods_->IsChecked(static_cast<unsigned>(idx));
            persist_order_and_enabled();
        }
    });

    btn_up->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) {
        const int sel = clb_mods_->GetSelection();
        if (sel > 0 && static_cast<std::size_t>(sel) < mods_.size()) {
            std::swap(mods_[static_cast<std::size_t>(sel)], mods_[static_cast<std::size_t>(sel - 1)]);
            persist_order_and_enabled();
            refresh_mods();
            clb_mods_->SetSelection(sel - 1);
        }
    });
    btn_down->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) {
        const int sel = clb_mods_->GetSelection();
        if (sel >= 0 && static_cast<std::size_t>(sel + 1) < mods_.size()) {
            std::swap(mods_[static_cast<std::size_t>(sel)], mods_[static_cast<std::size_t>(sel + 1)]);
            persist_order_and_enabled();
            refresh_mods();
            clb_mods_->SetSelection(sel + 1);
        }
    });
    btn_del->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) {
        const int sel = clb_mods_->GetSelection();
        if (sel >= 0 && static_cast<std::size_t>(sel) < mods_.size()) {
            std::string err;
            ModLibrary(config_home_, rom_id_).remove(mods_[static_cast<std::size_t>(sel)].name, err);
            refresh_mods();
        }
    });
    btn_apply->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) {
        if (!rom_path_.empty() && on_reload_rom_) on_reload_rom_(rom_path_);
    });

    hide_instead_of_destroy(this);
}

void ModsWindow::open_for_rom(const std::string& base_rom_id, const std::string& title,
                              const std::filesystem::path& rom_path) {
    rom_id_ = base_rom_id;
    title_ = title;
    rom_path_ = rom_path;
    lbl_header_->SetLabel(wxString::Format("Patches for: %s  (Base ID: %s)", wx_utf8(title_), wx_utf8(rom_id_)));
    refresh_mods();
    Show();
    Raise();
}

void ModsWindow::refresh_mods() {
    clb_mods_->Clear();
    if (rom_id_.empty()) return;
    mods_ = ModLibrary(config_home_, rom_id_).list();
    for (const auto& m : mods_) {
        const char* fmt = m.format == PatchFormat::IPS ? "IPS" : m.format == PatchFormat::BPS ? "BPS" : "UPS";
        const unsigned pos = clb_mods_->Append(wxString::Format("[%s]  %s", fmt, wx_utf8(m.name)));
        clb_mods_->Check(pos, m.enabled);
    }
}

void ModsWindow::persist_order_and_enabled() {
    if (rom_id_.empty()) return;
    std::vector<std::string> enabled_names;
    for (const auto& m : mods_) {
        if (m.enabled) enabled_names.push_back(m.name);
    }
    std::string err;
    ModLibrary(config_home_, rom_id_).set_order(enabled_names, err);
}

TasPlayerWindow::TasPlayerWindow(wxWindow* parent, Bridge bridge)
    : wxFrame(parent, wxID_ANY, "TAS Movie Player (.fm2 / .bk2)", wxDefaultPosition, {480, 260},
              wxDEFAULT_FRAME_STYLE),
      bridge_(std::move(bridge)) {
    auto* root = new wxBoxSizer(wxVERTICAL);

    auto* info_box = new wxStaticBoxSizer(wxVERTICAL, this, "Active TAS Movie");
    lbl_movie_info_ = new wxStaticText(this, wxID_ANY, "No TAS movie loaded. Load an .fm2 (NES) or .bk2 (SNES) file.");
    lbl_inputs_ = new wxStaticText(this, wxID_ANY, "P1: --------    P2: --------");
    lbl_inputs_->SetFont(mono_tool_font());
    gauge_progress_ = new wxGauge(this, wxID_ANY, 1000);

    info_box->Add(lbl_movie_info_, 0, wxALL, 6);
    info_box->Add(lbl_inputs_, 0, wxLEFT | wxRIGHT | wxBOTTOM, 6);
    info_box->Add(gauge_progress_, 0, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, 6);

    auto* ctrl_row = new wxBoxSizer(wxHORIZONTAL);
    auto* btn_open = new wxButton(this, wxID_ANY, "Open Movie...");
    btn_play_pause_ = new wxButton(this, wxID_ANY, "Pause");
    auto* btn_step = new wxButton(this, wxID_ANY, "Step Frame");
    auto* btn_restart = new wxButton(this, wxID_ANY, "Restart");
    auto* btn_stop = new wxButton(this, wxID_ANY, "Stop TAS");

    ctrl_row->Add(btn_open, 0, wxRIGHT, 6);
    ctrl_row->Add(btn_play_pause_, 0, wxRIGHT, 6);
    ctrl_row->Add(btn_step, 0, wxRIGHT, 6);
    ctrl_row->Add(btn_restart, 0, wxRIGHT, 6);
    ctrl_row->AddStretchSpacer(1);
    ctrl_row->Add(btn_stop, 0);

    root->Add(info_box, 1, wxEXPAND | wxALL, 10);
    root->Add(ctrl_row, 0, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, 10);
    SetSizer(root);

    btn_open->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) {
        wxFileDialog dlg(this, "Open TAS Movie", wxEmptyString, wxEmptyString,
                         "TAS Movies (*.fm2;*.bk2)|*.fm2;*.bk2|All files (*.*)|*.*",
                         wxFD_OPEN | wxFD_FILE_MUST_EXIST);
        if (dlg.ShowModal() == wxID_OK && bridge_.start_movie) {
            bridge_.start_movie(path_from_wx(dlg.GetPath()));
            refresh_view();
        }
    });
    btn_play_pause_->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) {
        if (bridge_.set_paused && bridge_.is_paused) {
            bridge_.set_paused(!bridge_.is_paused());
            refresh_view();
        }
    });
    btn_step->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) {
        if (bridge_.step_frame) {
            bridge_.step_frame();
            refresh_view();
        }
    });
    btn_restart->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) {
        if (bridge_.restart_movie) {
            bridge_.restart_movie();
            refresh_view();
        }
    });
    btn_stop->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) {
        if (bridge_.stop_movie) {
            bridge_.stop_movie();
            refresh_view();
        }
    });

    hide_instead_of_destroy(this);
}

void TasPlayerWindow::refresh_view() {
    const auto* pb = bridge_.current_playback ? bridge_.current_playback() : nullptr;
    const wxString want_btn = (bridge_.is_paused && bridge_.is_paused()) ? "Resume" : "Pause";
    if (btn_play_pause_->GetLabel() != want_btn) btn_play_pause_->SetLabel(want_btn);
    if (!pb) {
        const wxString idle_msg = "No TAS movie active (open a ROM first, then load .fm2 / .bk2)";
        if (lbl_movie_info_->GetLabel() != idle_msg) {
            lbl_movie_info_->SetLabel(idle_msg);
            lbl_inputs_->SetLabel("Frame: -- / --");
            gauge_progress_->SetValue(0);
        }
        return;
    }

    const auto pos = pb->position();
    const auto total = std::max<std::size_t>(1, pb->movie().frame_count());
    const int permille = static_cast<int>(std::min<std::size_t>(1000, (pos * 1000) / total));
    if (gauge_progress_->GetValue() != permille) gauge_progress_->SetValue(permille);
    const wxString info_str = wxString::Format("%s TAS Movie  |  %s",
        pb->movie().is_snes() ? "BK2 (SNES)" : "FM2 (NES)",
        pb->finished() ? "Finished" : "Playing");
    if (lbl_movie_info_->GetLabel() != info_str) lbl_movie_info_->SetLabel(info_str);

    std::uint16_t b0 = 0, b1 = 0;
    if (pos > 0 && pos <= pb->movie().frame_count()) {
        const auto btns = pb->movie().frame_buttons(pos - 1);
        b0 = btns[0];
        b1 = btns[1];
    }
    const auto fmt_nes = [](std::uint16_t m) {
        constexpr char chars[] = "ABsSUDLR";
        std::string s(8, '.');
        for (int i = 0; i < 8; ++i) if (m & (1u << i)) s[i] = chars[i];
        return s;
    };
    lbl_inputs_->SetLabel(wxString::Format("Frame %zu / %zu    P1:[%s]  P2:[%s]",
                                           pos, pb->movie().frame_count(),
                                           fmt_nes(b0).c_str(), fmt_nes(b1).c_str()));
}

DecompilerExtractorWindow::DecompilerExtractorWindow(wxWindow* parent, SourceProvider provider)
    : wxFrame(parent, wxID_ANY, "Decompiler & ROM Asset Extractor", wxDefaultPosition, {880, 640},
              wxDEFAULT_FRAME_STYLE),
      provider_(std::move(provider)) {
    auto* root = new wxBoxSizer(wxVERTICAL);

    auto* top_box = new wxStaticBoxSizer(wxVERTICAL, this, "Target Cartridge Inspection");
    lbl_summary_ = new wxStaticText(this, wxID_ANY, "Active Cartridge");
    auto* asset_btns = new wxBoxSizer(wxHORIZONTAL);
    auto* btn_pick_rom = new wxButton(this, wxID_ANY, "Open ROM...");
    auto* btn_use_live = new wxButton(this, wxID_ANY, "Use Running ROM");
    auto* btn_ext_all = new wxButton(this, wxID_ANY, "Extract Bundle...");
    auto* btn_ext_prg = new wxButton(this, wxID_ANY, "Save PRG.bin");
    auto* btn_ext_chr = new wxButton(this, wxID_ANY, "Save CHR.bin");
    auto* btn_ext_png = new wxButton(this, wxID_ANY, "Save Tiles PNG");

    asset_btns->Add(btn_pick_rom, 0, wxRIGHT, 6);
    asset_btns->Add(btn_use_live, 0, wxRIGHT, 8);
    asset_btns->Add(btn_ext_all, 0, wxRIGHT, 8);
    asset_btns->Add(btn_ext_prg, 0, wxRIGHT, 6);
    asset_btns->Add(btn_ext_chr, 0, wxRIGHT, 6);
    asset_btns->Add(btn_ext_png, 0);

    top_box->Add(lbl_summary_, 0, wxALL, 6);
    top_box->Add(asset_btns, 0, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, 6);

    auto* decomp_box = new wxStaticBoxSizer(wxVERTICAL, this, "Static Disassembler && Pseudo-C Decompiler");
    auto* range_row = new wxBoxSizer(wxHORIZONTAL);
    txt_start_ = new wxTextCtrl(this, wxID_ANY, "8000", wxDefaultPosition, {80, -1});
    txt_end_ = new wxTextCtrl(this, wxID_ANY, "83FF", wxDefaultPosition, {80, -1});
    txt_start_->SetFont(mono_tool_font());
    txt_end_->SetFont(mono_tool_font());
    cb_pseudo_c_ = new wxCheckBox(this, wxID_ANY, "Structured Pseudo-C translation");
    auto* btn_refresh = new wxButton(this, wxID_ANY, "Decompile Range");
    auto* btn_save_asm = new wxButton(this, wxID_ANY, "Export Listing...");

    range_row->Add(new wxStaticText(this, wxID_ANY, "Start Hex:"), 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, 6);
    range_row->Add(txt_start_, 0, wxRIGHT, 10);
    range_row->Add(new wxStaticText(this, wxID_ANY, "End Hex:"), 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, 6);
    range_row->Add(txt_end_, 0, wxRIGHT, 12);
    range_row->Add(cb_pseudo_c_, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, 12);
    range_row->Add(btn_refresh, 0, wxRIGHT, 6);
    range_row->AddStretchSpacer(1);
    range_row->Add(btn_save_asm, 0);

    txt_code_view_ = new wxTextCtrl(this, wxID_ANY, wxEmptyString, wxDefaultPosition, wxDefaultSize,
                                    wxTE_MULTILINE | wxTE_READONLY | wxHSCROLL);
    txt_code_view_->SetFont(mono_tool_font());
    lbl_status_ = new wxStaticText(this, wxID_ANY, "Ready");

    decomp_box->Add(range_row, 0, wxEXPAND | wxALL, 6);
    decomp_box->Add(txt_code_view_, 1, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, 6);
    decomp_box->Add(lbl_status_, 0, wxLEFT | wxRIGHT | wxBOTTOM, 6);

    root->Add(top_box, 0, wxEXPAND | wxALL, 10);
    root->Add(decomp_box, 1, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, 10);
    SetSizer(root);

    btn_pick_rom->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) {
        wxFileDialog dlg(this, "Choose ROM to Inspect / Extract", wxEmptyString, wxEmptyString,
                         "Console ROMs (*.nes;*.fds;*.qd;*.nsf;*.nsfe;*.sfc;*.smc)|*.nes;*.fds;*.qd;*.nsf;*.nsfe;*.sfc;*.smc",
                         wxFD_OPEN | wxFD_FILE_MUST_EXIST);
        if (dlg.ShowModal() == wxID_OK) {
            custom_rom_path_ = path_from_wx(dlg.GetPath());
            refresh_listing();
        }
    });
    btn_use_live->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) {
        custom_rom_path_.clear();
        refresh_listing();
    });
    btn_refresh->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { refresh_listing(); });
    cb_pseudo_c_->Bind(wxEVT_CHECKBOX, [this](wxCommandEvent&) { refresh_listing(); });

    btn_save_asm->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) {
        wxFileDialog dlg(this, "Export Listing", wxEmptyString,
                         cb_pseudo_c_->GetValue() ? "decompiled.c" : "disassembly.asm",
                         "Source files (*.asm;*.c;*.txt)|*.asm;*.c;*.txt",
                         wxFD_SAVE | wxFD_OVERWRITE_PROMPT);
        if (dlg.ShowModal() == wxID_OK) {
            const auto u8 = txt_code_view_->GetValue().utf8_str();
            write_battery_file(path_from_wx(dlg.GetPath()),
                               {reinterpret_cast<const std::uint8_t*>(u8.data()), u8.length()});
            lbl_status_->SetLabel("Saved listing to " + dlg.GetPath());
        }
    });

    btn_ext_prg->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) {
        std::unique_ptr<System> tmp; std::vector<std::uint8_t> tb; System* sys{};
        std::span<const std::uint8_t> bytes; std::filesystem::path p;
        if (!ensure_target_loaded(tmp, tb, sys, bytes, p)) return;
        const auto prg = extract_prg_rom(bytes, sys->is_snes());
        if (prg.empty()) { lbl_status_->SetLabel("No standalone PRG ROM payload in this image."); return; }
        wxFileDialog dlg(this, "Save PRG ROM", wxEmptyString, "prg_rom.bin", "Binary (*.bin)|*.bin",
                         wxFD_SAVE | wxFD_OVERWRITE_PROMPT);
        if (dlg.ShowModal() == wxID_OK) {
            write_battery_file(path_from_wx(dlg.GetPath()), prg);
            lbl_status_->SetLabel(wxString::Format("Exported %zu bytes of PRG ROM.", prg.size()));
        }
    });

    btn_ext_chr->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) {
        std::unique_ptr<System> tmp; std::vector<std::uint8_t> tb; System* sys{};
        std::span<const std::uint8_t> bytes; std::filesystem::path p;
        if (!ensure_target_loaded(tmp, tb, sys, bytes, p)) return;
        auto chr = extract_chr_rom(bytes);
        if (chr.empty()) chr = dump_memory_space(*sys, MemorySpace::Ppu);
        wxFileDialog dlg(this, "Save CHR / VRAM", wxEmptyString, "chr_vram.bin", "Binary (*.bin)|*.bin",
                         wxFD_SAVE | wxFD_OVERWRITE_PROMPT);
        if (dlg.ShowModal() == wxID_OK) {
            write_battery_file(path_from_wx(dlg.GetPath()), chr);
            lbl_status_->SetLabel(wxString::Format("Exported %zu bytes of CHR/VRAM.", chr.size()));
        }
    });

    btn_ext_png->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) {
        std::unique_ptr<System> tmp; std::vector<std::uint8_t> tb; System* sys{};
        std::span<const std::uint8_t> bytes; std::filesystem::path p;
        if (!ensure_target_loaded(tmp, tb, sys, bytes, p)) return;
        const auto img = sys->is_snes() ? render_snes_tiles(*sys, 0, 0) : render_nes_pattern_tables(*sys, 0);
        if (img.width <= 0) { lbl_status_->SetLabel("No tile sheet available in current video mode."); return; }
        wxFileDialog dlg(this, "Export Tile Sheet PNG", wxEmptyString, "tiles.png", "PNG (*.png)|*.png",
                         wxFD_SAVE | wxFD_OVERWRITE_PROMPT);
        if (dlg.ShowModal() == wxID_OK) {
            write_png(path_from_wx(dlg.GetPath()), img.width, img.height, img.rgba);
            lbl_status_->SetLabel("Saved tile sheet PNG.");
        }
    });

    btn_ext_all->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) {
        std::unique_ptr<System> tmp; std::vector<std::uint8_t> tb; System* sys{};
        std::span<const std::uint8_t> bytes; std::filesystem::path p;
        if (!ensure_target_loaded(tmp, tb, sys, bytes, p)) return;
        wxDirDialog dlg(this, "Select Destination Folder for Extracted Bundle");
        if (dlg.ShowModal() != wxID_OK) return;
        const auto out = path_from_wx(dlg.GetPath());

        if (const auto prg = extract_prg_rom(bytes, sys->is_snes()); !prg.empty())
            write_battery_file(out / "prg_rom.bin", prg);
        if (!sys->is_snes()) {
            if (const auto chr = extract_chr_rom(bytes); !chr.empty())
                write_battery_file(out / "chr_rom.bin", chr);
            const auto pat = render_nes_pattern_tables(*sys, 0);
            write_png(out / "pattern_tables.png", pat.width, pat.height, pat.rgba);
            const auto nt = render_nes_nametables(*sys);
            write_png(out / "nametables.png", nt.width, nt.height, nt.rgba);
        } else {
            const auto st = render_snes_tiles(*sys, 0, 0);
            if (st.width > 0) write_png(out / "bg1_tiles.png", st.width, st.height, st.rgba);
        }
        const auto pal = render_palette_swatches(*sys);
        write_png(out / "palettes.png", pal.width, pal.height, pal.rgba);
        write_png(out / "framebuffer.png", sys->width(), sys->height(), sys->framebuffer());
        const auto asm_text = generate_disassembly_listing(*sys, 0x8000, 0xffff, false);
        write_battery_file(out / "disassembly.asm",
                           {reinterpret_cast<const std::uint8_t*>(asm_text.data()), asm_text.size()});
        const auto c_text = generate_disassembly_listing(*sys, 0x8000, 0xffff, true);
        write_battery_file(out / "decompiled_pseudo.c",
                           {reinterpret_cast<const std::uint8_t*>(c_text.data()), c_text.size()});
        lbl_status_->SetLabel("Exported complete asset & decompilation bundle to " + dlg.GetPath());
    });

    hide_instead_of_destroy(this);
}

void DecompilerExtractorWindow::open_with_target(const std::filesystem::path& optional_rom) {
    custom_rom_path_ = optional_rom;
    refresh_listing();
    Show();
    Raise();
}

bool DecompilerExtractorWindow::ensure_target_loaded(std::unique_ptr<System>& temp_owner,
                                                     std::vector<std::uint8_t>& temp_bytes,
                                                     System*& out_sys,
                                                     std::span<const std::uint8_t>& out_bytes,
                                                     std::filesystem::path& out_path) {
    if (custom_rom_path_.empty() && provider_.live_system && provider_.live_system()) {
        out_sys = provider_.live_system();
        out_bytes = provider_.live_rom_bytes ? provider_.live_rom_bytes() : std::span<const std::uint8_t>{};
        out_path = provider_.live_rom_path ? provider_.live_rom_path() : std::filesystem::path{};
        return true;
    }

    const auto target = !custom_rom_path_.empty()
        ? custom_rom_path_
        : (provider_.live_rom_path ? provider_.live_rom_path() : std::filesystem::path{});
    if (target.empty()) {
        lbl_summary_->SetLabel("Open a cartridge or click 'Select External ROM...'");
        return false;
    }

    temp_bytes = read_file_bytes(target, max_rom_file_size);
    if (temp_bytes.empty()) {
        lbl_status_->SetLabel("Could not read ROM file: " + wx_from_path(target));
        return false;
    }

    if (is_snes_file(target)) temp_owner = std::make_unique<snes::Snes>();
    else temp_owner = std::make_unique<nes::Nes>(ConsoleModel::NES_NTSC);

    if (!temp_owner->is_snes() && nes::is_fds_image(temp_bytes)) {
        const auto bios = read_file_bytes(provider_.config_home / "disksys.rom", nes::fds_bios_size + 1);
        std::string berr;
        if (!bios.empty()) temp_owner->set_fds_bios(bios, berr);
    }

    std::string err;
    if (!temp_owner->load_rom(temp_bytes, err)) {
        lbl_status_->SetLabel("ROM load error: " + wx_utf8(err));
        return false;
    }

    out_sys = temp_owner.get();
    out_bytes = temp_bytes;
    out_path = target;
    return true;
}

void DecompilerExtractorWindow::refresh_listing() {
    std::unique_ptr<System> tmp;
    std::vector<std::uint8_t> tb;
    System* sys = nullptr;
    std::span<const std::uint8_t> bytes;
    std::filesystem::path path;
    if (!ensure_target_loaded(tmp, tb, sys, bytes, path)) {
        txt_code_view_->ChangeValue("; Load a cartridge or select an external ROM to decompile and extract.");
        return;
    }

    const auto info = inspect_rom_image(bytes, path);
    lbl_summary_->SetLabel(wxControl::EscapeMnemonics(wx_from_path(path.filename()) + "  |  " + wx_utf8(info.summary)));

    std::uint32_t start_addr = 0x8000, end_addr = 0x83ff;
    parse_hex_range(txt_start_->GetValue(), start_addr);
    parse_hex_range(txt_end_->GetValue(), end_addr);
    txt_code_view_->ChangeValue(wx_utf8(generate_disassembly_listing(*sys, start_addr, end_addr, cb_pseudo_c_->GetValue())));
}

CartridgePeripheralsWindow::CartridgePeripheralsWindow(wxWindow* parent, Bridge bridge)
    : wxFrame(parent, wxID_ANY, "Cartridge & Expansion Peripherals Hub", wxDefaultPosition, {600, 560},
              wxDEFAULT_FRAME_STYLE),
      bridge_(std::move(bridge)) {
    SetMinSize({520, 460});
    auto* root = new wxBoxSizer(wxVERTICAL);

    auto* det_box = new wxStaticBoxSizer(wxVERTICAL, this, "Detected Cartridge && Expansion Hardware");
    lbl_detected_ = new wxStaticText(this, wxID_ANY, "No special cartridge peripheral active.");
    cb_kbd_pass_ = new wxCheckBox(this, wxID_ANY,
        "Keyboard Passthrough Mode (routes host keys to Family BASIC / PEC-586 / Keyboard Transformer)");
    det_box->Add(lbl_detected_, 0, wxALL, 8);
    det_box->Add(cb_kbd_pass_, 0, wxLEFT | wxRIGHT | wxBOTTOM, 8);

    auto* bc_box = new wxStaticBoxSizer(wxHORIZONTAL, this, "Datach Joint ROM Barcode Scanner && Option Sub-Cartridges");
    txt_barcode_ = new wxTextCtrl(this, wxID_ANY, "4902425617992", wxDefaultPosition, {150, -1});
    txt_barcode_->SetFont(mono_tool_font());
    btn_scan_barcode_ = new wxButton(this, wxID_ANY, "Scan Barcode");
    btn_insert_sub_ = new wxButton(this, wxID_ANY, "Insert Sub-Cartridge...");
    btn_eject_sub_ = new wxButton(this, wxID_ANY, "Eject Sub-Cart");
    bc_box->Add(txt_barcode_, 0, wxALIGN_CENTER_VERTICAL | wxALL, 6);
    bc_box->Add(btn_scan_barcode_, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, 10);
    bc_box->Add(btn_insert_sub_, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, 4);
    bc_box->Add(btn_eject_sub_, 0, wxALIGN_CENTER_VERTICAL);

    auto* sens_box = new wxStaticBoxSizer(wxVERTICAL, this, "Sensors, Microphones, Tape && Cartridge LEDs");
    auto* sens_row = new wxBoxSizer(wxHORIZONTAL);
    cb_karaoke_mic_ = new wxCheckBox(this, wxID_ANY, "Karaoke Mic");
    cb_karaoke_a_ = new wxCheckBox(this, wxID_ANY, "Karaoke Btn A");
    cb_karaoke_b_ = new wxCheckBox(this, wxID_ANY, "Karaoke Btn B");
    cb_ir_sensor_ = new wxCheckBox(this, wxID_ANY, "Waixing IR");
    cb_tape_in_ = new wxCheckBox(this, wxID_ANY, "Cassette Tape In");
    sens_row->Add(cb_karaoke_mic_, 0, wxRIGHT, 10);
    sens_row->Add(cb_karaoke_a_, 0, wxRIGHT, 10);
    sens_row->Add(cb_karaoke_b_, 0, wxRIGHT, 10);
    sens_row->Add(cb_ir_sensor_, 0, wxRIGHT, 10);
    sens_row->Add(cb_tape_in_, 0);
    lbl_tape_leds_ = new wxStaticText(this, wxID_ANY, "Cartridge LEDs: [ . . . . ]   Tape Out: 0");
    lbl_tape_leds_->SetFont(mono_tool_font());
    sens_box->Add(sens_row, 0, wxALL, 6);
    sens_box->Add(lbl_tape_leds_, 0, wxLEFT | wxRIGHT | wxBOTTOM, 6);

    auto* lcd_box = new wxStaticBoxSizer(wxVERTICAL, this, "On-Cartridge RGB565 Label Display (8-BIT XMAS)");
    wxBitmap blank_lcd(180, 200, 24);
    bmp_cart_lcd_ = new wxStaticBitmap(this, wxID_ANY, blank_lcd);
    lcd_box->Add(bmp_cart_lcd_, 0, wxALIGN_CENTER_HORIZONTAL | wxALL, 6);

    lbl_status_ = new wxStaticText(this, wxID_ANY, "Ready");

    root->Add(det_box, 0, wxEXPAND | wxALL, 8);
    root->Add(bc_box, 0, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, 8);
    root->Add(sens_box, 0, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, 8);
    root->Add(lcd_box, 1, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, 6);
    root->Add(lbl_status_, 0, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, 8);
    SetSizer(root);

    cb_kbd_pass_->Bind(wxEVT_CHECKBOX, [this](wxCommandEvent&) {
        if (bridge_.set_keyboard_passthrough) bridge_.set_keyboard_passthrough(cb_kbd_pass_->GetValue());
    });

    btn_scan_barcode_->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) {
        auto* nes_sys = dynamic_cast<nes::Nes*>(bridge_.system ? bridge_.system() : nullptr);
        auto* bc = nes_sys ? dynamic_cast<nes::BarcodeReader*>(nes_sys->peripheral(nes::PeripheralKind::BarcodeReader)) : nullptr;
        if (!bc) { lbl_status_->SetLabel("Current cartridge has no Datach barcode reader."); return; }
        const auto s = txt_barcode_->GetValue().ToStdString();
        if (bc->scan(s)) lbl_status_->SetLabel("Scanned barcode: " + txt_barcode_->GetValue());
        else lbl_status_->SetLabel("Invalid EAN-8 / EAN-13 barcode digits.");
    });

    btn_insert_sub_->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) {
        auto* nes_sys = dynamic_cast<nes::Nes*>(bridge_.system ? bridge_.system() : nullptr);
        if (!nes_sys) return;
        wxFileDialog dlg(this, "Insert Expansion Sub-Cartridge", wxEmptyString, wxEmptyString,
                         "ROM / Binary (*.nes;*.bin)|*.nes;*.bin|All files (*.*)|*.*",
                         wxFD_OPEN | wxFD_FILE_MUST_EXIST);
        if (dlg.ShowModal() != wxID_OK) return;
        auto bytes = read_file_bytes(path_from_wx(dlg.GetPath()), max_rom_file_size);
        if (bytes.empty()) return;
        if (bytes.size() > 16 && bytes[0] == 'N' && bytes[1] == 'E' && bytes[2] == 'S')
            bytes.erase(bytes.begin(), bytes.begin() + 16);
        if (auto* s4 = dynamic_cast<nes::Sunsoft4SubCartridge*>(nes_sys->peripheral(nes::PeripheralKind::SubCartridge))) {
            if (s4->insert(bytes)) lbl_status_->SetLabel("Inserted Sunsoft-4 sub-cartridge.");
            else lbl_status_->SetLabel("Invalid Sunsoft-4 option ROM size.");
        } else if (auto* ks = dynamic_cast<nes::KaraokeStudioSubCartridge*>(nes_sys->peripheral(nes::PeripheralKind::SubCartridge))) {
            if (ks->insert(bytes)) lbl_status_->SetLabel("Inserted Karaoke Studio expansion ROM.");
            else lbl_status_->SetLabel("Invalid Karaoke Studio expansion image size.");
        } else {
            lbl_status_->SetLabel("Current cartridge has no sub-cartridge slot.");
        }
        refresh_view();
    });

    btn_eject_sub_->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) {
        auto* nes_sys = dynamic_cast<nes::Nes*>(bridge_.system ? bridge_.system() : nullptr);
        if (!nes_sys) return;
        if (auto* s4 = dynamic_cast<nes::Sunsoft4SubCartridge*>(nes_sys->peripheral(nes::PeripheralKind::SubCartridge))) {
            s4->eject();
            lbl_status_->SetLabel("Ejected Sunsoft-4 sub-cartridge.");
        } else if (auto* ks = dynamic_cast<nes::KaraokeStudioSubCartridge*>(nes_sys->peripheral(nes::PeripheralKind::SubCartridge))) {
            ks->eject();
            lbl_status_->SetLabel("Ejected Karaoke Studio sub-cartridge.");
        }
        refresh_view();
    });

    const auto sync_sensors = [this](wxCommandEvent&) {
        auto* nes_sys = dynamic_cast<nes::Nes*>(bridge_.system ? bridge_.system() : nullptr);
        if (!nes_sys) return;
        if (auto* km = dynamic_cast<nes::KaraokeStudioMicrophone*>(nes_sys->peripheral(nes::PeripheralKind::Sensor))) {
            km->set_input(cb_karaoke_mic_->GetValue(), cb_karaoke_a_->GetValue(), cb_karaoke_b_->GetValue());
        }
        if (auto* ir = dynamic_cast<nes::WaixingInfraredSensor*>(nes_sys->peripheral(nes::PeripheralKind::Sensor))) {
            ir->set_input(cb_ir_sensor_->GetValue());
        }
        if (auto* tp = dynamic_cast<nes::CartridgeTape*>(nes_sys->peripheral(nes::PeripheralKind::Tape))) {
            tp->set_input(cb_tape_in_->GetValue());
        }
    };
    cb_karaoke_mic_->Bind(wxEVT_CHECKBOX, sync_sensors);
    cb_karaoke_a_->Bind(wxEVT_CHECKBOX, sync_sensors);
    cb_karaoke_b_->Bind(wxEVT_CHECKBOX, sync_sensors);
    cb_ir_sensor_->Bind(wxEVT_CHECKBOX, sync_sensors);
    cb_tape_in_->Bind(wxEVT_CHECKBOX, sync_sensors);

    hide_instead_of_destroy(this);
}

void CartridgePeripheralsWindow::refresh_view() {
    if (bridge_.keyboard_passthrough) {
        const bool kp = bridge_.keyboard_passthrough();
        if (cb_kbd_pass_->GetValue() != kp) cb_kbd_pass_->SetValue(kp);
    }

    auto* sys = bridge_.system ? bridge_.system() : nullptr;
    auto* nes_sys = dynamic_cast<nes::Nes*>(sys);
    if (!nes_sys) {
        const wxString msg = sys ? "SNES active (select SNES Joypad / Mouse / Super Scope in Controllers)."
                                 : "No cartridge loaded.";
        if (lbl_detected_->GetLabel() != msg) lbl_detected_->SetLabel(msg);
        btn_scan_barcode_->Enable(false);
        btn_insert_sub_->Enable(false);
        btn_eject_sub_->Enable(false);
        return;
    }

    std::vector<std::string> found;
    for (auto kind : {nes::PeripheralKind::BarcodeReader, nes::PeripheralKind::Keyboard,
                      nes::PeripheralKind::Sensor, nes::PeripheralKind::SubCartridge,
                      nes::PeripheralKind::Display, nes::PeripheralKind::Tape}) {
        if (const auto* p = nes_sys->peripheral(kind)) found.emplace_back(p->name());
    }
    wxString det_txt = "Standard NES/Famicom board (no special on-cartridge peripheral).";
    if (!found.empty()) {
        det_txt = "Active on-cartridge hardware: ";
        for (std::size_t i = 0; i < found.size(); ++i) {
            if (i > 0) det_txt += ", ";
            det_txt += wx_utf8(found[i]);
        }
    }
    if (lbl_detected_->GetLabel() != det_txt) lbl_detected_->SetLabel(det_txt);

    btn_scan_barcode_->Enable(nes_sys->peripheral(nes::PeripheralKind::BarcodeReader) != nullptr);
    const bool has_sub = nes_sys->peripheral(nes::PeripheralKind::SubCartridge) != nullptr;
    btn_insert_sub_->Enable(has_sub);
    btn_eject_sub_->Enable(has_sub);

    const auto* sensor = nes_sys->peripheral(nes::PeripheralKind::Sensor);
    const bool is_karaoke = dynamic_cast<const nes::KaraokeStudioMicrophone*>(sensor) != nullptr;
    const bool is_ir = dynamic_cast<const nes::WaixingInfraredSensor*>(sensor) != nullptr;
    const auto* tape = dynamic_cast<const nes::CartridgeTape*>(nes_sys->peripheral(nes::PeripheralKind::Tape));
    cb_karaoke_mic_->Enable(is_karaoke);
    cb_karaoke_a_->Enable(is_karaoke);
    cb_karaoke_b_->Enable(is_karaoke);
    cb_ir_sensor_->Enable(is_ir);
    cb_tape_in_->Enable(tape != nullptr);

    const auto leds = nes_sys->cartridge_leds();
    const wxString led_str = wxString::Format("Cartridge LEDs: [ %c %c %c %c ]   Tape Out: %d",
        (leds & 1) ? '*' : '.', (leds & 2) ? '*' : '.',
        (leds & 4) ? '*' : '.', (leds & 8) ? '*' : '.',
        tape ? int(tape->output()) : 0);
    if (lbl_tape_leds_->GetLabel() != led_str) lbl_tape_leds_->SetLabel(led_str);

    if (const auto* lcd = dynamic_cast<const nes::CartridgeDisplay*>(nes_sys->peripheral(nes::PeripheralKind::Display))) {
        const int lw = static_cast<int>(lcd->width());
        const int lh = static_cast<int>(lcd->height());
        const auto px = lcd->rgb565();
        if (lw > 0 && lh > 0 && px.size() >= static_cast<std::size_t>(lw * lh)) {
            std::vector<std::uint8_t> rgba(static_cast<std::size_t>(lw * lh * 4), 255);
            for (std::size_t i = 0; i < static_cast<std::size_t>(lw * lh); ++i) {
                const auto v = px[i];
                rgba[i * 4 + 0] = static_cast<std::uint8_t>(((v >> 11) & 31u) * 255u / 31u);
                rgba[i * 4 + 1] = static_cast<std::uint8_t>(((v >> 5) & 63u) * 255u / 63u);
                rgba[i * 4 + 2] = static_cast<std::uint8_t>((v & 31u) * 255u / 31u);
            }
            const auto bmp = bitmap_from_rgba(lw, lh, rgba);
            if (bmp.IsOk()) {
                bmp_cart_lcd_->SetBitmap(wxBitmap(bmp.ConvertToImage().Scale(150, 200, wxIMAGE_QUALITY_NEAREST)));
            }
        }
    }
}

}
