#include "ui/app.hpp"
#include "cli/png.hpp"
#include "common/rom_id.hpp"
#include "common/rom_size.hpp"
#include "files/battery_file.hpp"
#include "files/mods.hpp"
#include "files/patch_file.hpp"
#include "files/rom_registry.hpp"
#include "nes/mapper_registry.hpp"
#include "nes/nes.hpp"
#include "snes/snes.hpp"
#include "nes/rom_header.hpp"
#include "services/audio.hpp"
#include "services/covers.hpp"
#include "services/updates.hpp"
#include "ui/debugger_windows.hpp"
#include "ui/gallery_panel.hpp"
#include "ui/settings_window.hpp"
#include "ui/wx_helpers.hpp"
#include "version.hpp"

#include <wx/app.h>
#include <wx/dcbuffer.h>
#include <wx/dcclient.h>
#include <wx/dirdlg.h>
#include <wx/dnd.h>
#include <wx/filedlg.h>
#include <wx/joystick.h>
#include <wx/menu.h>
#include <wx/msgdlg.h>
#include <wx/simplebook.h>
#include <wx/sizer.h>
#include <wx/timer.h>
#include <wx/wx.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <memory>
#include <optional>
#include <set>
#include <unordered_map>

namespace nespole::desktop {
namespace {

using Clock = std::chrono::steady_clock;
namespace fs = std::filesystem;

int normalize_wx_key(int key) {
    if (key >= 'a' && key <= 'z') return std::toupper(key);
    if (key == WXK_NUMPAD_ENTER) return WXK_RETURN;
    return key;
}

enum MenuId {
    IdOpenRom = wxID_HIGHEST + 100,
    IdAddFolder,
    IdRefreshLibrary,
    IdCloseToGallery,
    IdSaveScreenshot,
    IdPreferences,
    IdPause,
    IdSoftReset,
    IdHardPower,
    IdNextDiskSide,
    IdEjectInsertDisk,
    IdSaveStateSlot,
    IdLoadStateSlot,
    IdUndoState,
    IdSaveStateFile,
    IdLoadStateFile,
    IdFullScreen,
    IdIntegerScale,
    IdAspectRatio,
    IdSmoothFilter,
    IdMuteAudio,
    IdToolCpuDebugger,
    IdToolMemoryViewer,
    IdSlotBase,
    IdSlotLast = IdSlotBase + 8,
    IdRecentBase,
    IdRecentLast = IdRecentBase + 11,
};

struct StateUndoSnapshot {
    fs::path file;
    std::vector<std::uint8_t> previous_bytes;
    bool was_save{};
    bool existed_before{};
};

class MainFrame;

class GameplayCanvas final : public wxWindow {
public:
    explicit GameplayCanvas(MainFrame& owner);

private:
    void OnPaint(wxPaintEvent&);
    void OnKey(wxKeyEvent&);
    void OnFocusLoss(wxFocusEvent&);
    MainFrame& owner_;
};

class CartridgeDropTarget final : public wxFileDropTarget {
public:
    explicit CartridgeDropTarget(MainFrame& owner) : owner_(owner) {}
    bool OnDropFiles(wxCoord, wxCoord, const wxArrayString& filenames) override;

private:
    MainFrame& owner_;
};

class MainFrame final : public wxFrame {
public:
    explicit MainFrame(const DesktopLaunchRequest& req);
    ~MainFrame() override { timer_.Stop(); }

    bool open_rom(const fs::path& file, const std::vector<fs::path>& cli_patches = {});
    void close_to_gallery();
    bool load_state_from_file(const fs::path& file);
    void draw_gameplay(wxDC& dc, const wxSize& size);
    void handle_key(int key, bool down);
    void clear_keys() { keys_down_.clear(); }
    void apply_launch_post_actions(const DesktopLaunchRequest& req);

private:
    friend class GameplayCanvas;

    void create_menus();
    void rebuild_recent_menu();
    void sync_menu_checks();
    void scan_library();
    void prompt_open_rom();
    void prompt_add_folder();
    void save_screenshot_dialog();
    bool configure_fds_bios(System& target, std::string& error) const;
    bool save_battery(bool interactive);
    void record_elapsed_playtime();
    void set_paused(bool p);
    void reset_or_power(bool hard);
    fs::path slot_state_path(int slot) const;
    void save_state_slot(int slot);
    void load_state_slot(int slot);
    void undo_last_state();
    std::uint16_t compute_input_mask(unsigned port) const;
    bool is_key_down(int key) const;
    void on_timer(wxTimerEvent&);
    void on_close(wxCloseEvent&);

    fs::path config_home_{config_dir()};
    fs::path settings_file_{config_home_ / "desktop_settings.json"};
    DesktopSettings settings_;
    RomRegistry registry_;
    gui::CoverLoader cover_loader_;
    std::unique_ptr<gui::UpdateCheck> update_check_;
    gui::Audio audio_;
    std::unique_ptr<wxJoystick> joystick_;

    wxSimplebook* view_stack_{};
    GalleryPanel* gallery_panel_{};
    GameplayCanvas* canvas_{};
    wxMenuBar* menu_bar_{};
    wxMenu* recent_menu_{};
    SettingsWindow* settings_win_{};
    CpuDebuggerWindow* cpu_debug_win_{};
    MemoryViewerWindow* mem_debug_win_{};

    std::unique_ptr<System> system_;
    BatteryFile battery_file_;
    fs::path current_rom_path_;
    std::string base_rom_id_;
    std::string effective_rom_id_;
    std::string current_title_;
    std::optional<StateUndoSnapshot> state_undo_;
    std::unordered_map<int, bool> keys_down_;

    wxTimer timer_;
    Clock::time_point last_tick_{Clock::now()};
    Clock::time_point session_started_{};
    double frame_accum_{};
    double fps_window_sec_{};
    unsigned fps_frames_{};
    float measured_fps_{};
    bool paused_{};
    bool closing_{};
};

GameplayCanvas::GameplayCanvas(MainFrame& owner)
    : wxWindow(&owner, wxID_ANY, wxDefaultPosition, wxDefaultSize, wxWANTS_CHARS | wxFULL_REPAINT_ON_RESIZE),
      owner_(owner) {
    SetBackgroundStyle(wxBG_STYLE_PAINT);
    Bind(wxEVT_PAINT, &GameplayCanvas::OnPaint, this);
    Bind(wxEVT_KEY_DOWN, &GameplayCanvas::OnKey, this);
    Bind(wxEVT_KEY_UP, &GameplayCanvas::OnKey, this);
    Bind(wxEVT_KILL_FOCUS, &GameplayCanvas::OnFocusLoss, this);
}

void GameplayCanvas::OnFocusLoss(wxFocusEvent& ev) {
    owner_.clear_keys();
    if (owner_.settings_.pause_on_focus_loss && owner_.system_ && !owner_.paused_) {
        owner_.set_paused(true);
    }
    ev.Skip();
}

void GameplayCanvas::OnPaint(wxPaintEvent&) {
    wxAutoBufferedPaintDC dc(this);
    owner_.draw_gameplay(dc, GetClientSize());
}

void GameplayCanvas::OnKey(wxKeyEvent& ev) {
    if (ev.ControlDown() || ev.AltDown()) {
        if (ev.GetEventType() == wxEVT_KEY_DOWN && ev.ControlDown() && normalize_wx_key(ev.GetKeyCode()) == 'W') {
            owner_.close_to_gallery();
            return;
        }
        ev.Skip();
        return;
    }
    owner_.handle_key(ev.GetKeyCode(), ev.GetEventType() == wxEVT_KEY_DOWN);
}

bool CartridgeDropTarget::OnDropFiles(wxCoord, wxCoord, const wxArrayString& filenames) {
    if (filenames.empty()) return false;
    const auto p = path_from_wx(filenames.front());
    if (lower_str(path_utf8(p.extension())) == ".nsp") return owner_.load_state_from_file(p);
    return owner_.open_rom(p);
}

MainFrame::MainFrame(const DesktopLaunchRequest& req)
    : wxFrame(nullptr, wxID_ANY, "Nespole", wxDefaultPosition, {1020, 680}),
      registry_(config_home_),
      cover_loader_(config_home_ / "covers"),
      audio_(req.null_audio),
      timer_(this) {
    SetMinSize({680, 480});
    settings_.load(settings_file_);
    if (settings_.remember_window_size) SetSize({settings_.window_width, settings_.window_height});
    cover_loader_.set_online(settings_.online_covers);
    if (settings_.check_updates) update_check_ = std::make_unique<gui::UpdateCheck>();
    if (!req.bios.empty()) settings_.fds_bios = req.bios;
    for (const auto& f : req.extra_library_folders) {
        if (std::find(settings_.folders.begin(), settings_.folders.end(), f) == settings_.folders.end())
            settings_.folders.push_back(f);
    }

#if wxUSE_JOYSTICK
    if (wxJoystick::GetNumberJoysticks() > 0) {
        auto js = std::make_unique<wxJoystick>(wxJOYSTICK1);
        if (js->IsOk()) joystick_ = std::move(js);
    }
#endif

    create_menus();
    rebuild_recent_menu();

    auto* sizer = new wxBoxSizer(wxVERTICAL);
    view_stack_ = new wxSimplebook(this, wxID_ANY);

    GalleryPanel::Callbacks cb;
    cb.on_launch_rom = [this](const fs::path& p) { open_rom(p); };
    cb.on_toggle_favorite = [this](const LibraryGame& g) {
        registry_.toggle_favorite(g.rom_id, g.title, g.path);
        registry_.save();
        scan_library();
    };
    cb.on_view_mode_changed = [this](GalleryViewMode m) {
        settings_.gallery_mode = m;
        settings_.save(settings_file_);
    };
    gallery_panel_ = new GalleryPanel(view_stack_, cover_loader_, std::move(cb));
    canvas_ = new GameplayCanvas(*this);

    view_stack_->AddPage(gallery_panel_, "Library");
    view_stack_->AddPage(canvas_, "Gameplay");
    sizer->Add(view_stack_, 1, wxEXPAND);
    SetSizer(sizer);

    SetDropTarget(new CartridgeDropTarget(*this));
    gallery_panel_->SetDropTarget(new CartridgeDropTarget(*this));
    canvas_->SetDropTarget(new CartridgeDropTarget(*this));

    CreateStatusBar(3);
    scan_library();
    view_stack_->SetSelection(0);

    sync_menu_checks();
    Bind(wxEVT_TIMER, &MainFrame::on_timer, this);
    Bind(wxEVT_CLOSE_WINDOW, &MainFrame::on_close, this);
    timer_.Start(16);
}

void MainFrame::create_menus() {
    menu_bar_ = new wxMenuBar;

    auto* file_menu = new wxMenu;
    file_menu->Append(IdOpenRom, "&Open Cartridge...\tCtrl+O");
    recent_menu_ = new wxMenu;
    file_menu->AppendSubMenu(recent_menu_, "Open &Recent");
    file_menu->Append(IdAddFolder, "Add ROM &Folder...");
    file_menu->Append(IdRefreshLibrary, "&Refresh Library\tF5");
    file_menu->AppendSeparator();
    file_menu->Append(IdSaveScreenshot, "Save &Screenshot...\tF12");
    file_menu->Append(IdCloseToGallery, "&Close Game (Back to Library)\tCtrl+W");
    file_menu->AppendSeparator();
    file_menu->Append(IdPreferences, "&Preferences...\tCtrl+,");
    file_menu->AppendSeparator();
    file_menu->Append(wxID_EXIT, "E&xit\tAlt+F4");

    auto* emu_menu = new wxMenu;
    emu_menu->AppendCheckItem(IdPause, "&Pause\tEsc");
    emu_menu->Append(IdSoftReset, "&Soft Reset\tCtrl+R");
    emu_menu->Append(IdHardPower, "&Power Cycle\tCtrl+Shift+R");
    emu_menu->AppendSeparator();
    emu_menu->Append(IdSaveStateSlot, "&Save State\tShift+F5");
    emu_menu->Append(IdLoadStateSlot, "&Load State\tF7");
    emu_menu->Append(IdUndoState, "&Undo State\tCtrl+Z");
    auto* slot_sub = new wxMenu;
    for (int i = 1; i <= 9; ++i)
        slot_sub->AppendRadioItem(IdSlotBase + i - 1, wxString::Format("Slot &%d\tAlt+%d", i, i));
    emu_menu->AppendSubMenu(slot_sub, "State S&lot");
    emu_menu->Append(IdSaveStateFile, "Save State As...");
    emu_menu->Append(IdLoadStateFile, "Load State File...");
    emu_menu->AppendSeparator();
    emu_menu->Append(IdNextDiskSide, "Switch FDS Disk Side\tF6");
    emu_menu->Append(IdEjectInsertDisk, "Eject / Insert FDS Disk");

    auto* video_menu = new wxMenu;
    video_menu->AppendCheckItem(IdFullScreen, "&Fullscreen\tF11");
    video_menu->AppendSeparator();
    video_menu->AppendCheckItem(IdAspectRatio, "8:7 NTSC &Aspect Ratio");
    video_menu->AppendCheckItem(IdIntegerScale, "&Integer Pixel Scaling");
    video_menu->AppendCheckItem(IdSmoothFilter, "&Bilinear Filter");

    auto* audio_menu = new wxMenu;
    audio_menu->AppendCheckItem(IdMuteAudio, "&Mute Audio\tCtrl+M");

    auto* tools_menu = new wxMenu;
    tools_menu->Append(IdToolCpuDebugger, "&CPU Debugger...\tF9");
    tools_menu->Append(IdToolMemoryViewer, "&Memory Inspector...\tF10");

    auto* help_menu = new wxMenu;
    help_menu->Append(wxID_ABOUT, "&About Nespole");

    menu_bar_->Append(file_menu, "&File");
    menu_bar_->Append(emu_menu, "&Emulation");
    menu_bar_->Append(video_menu, "&Video");
    menu_bar_->Append(audio_menu, "&Audio");
    menu_bar_->Append(tools_menu, "&Tools");
    menu_bar_->Append(help_menu, "&Help");
    SetMenuBar(menu_bar_);

    Bind(wxEVT_MENU, [this](wxCommandEvent&) { prompt_open_rom(); }, IdOpenRom);
    Bind(wxEVT_MENU, [this](wxCommandEvent&) { prompt_add_folder(); }, IdAddFolder);
    Bind(wxEVT_MENU, [this](wxCommandEvent&) { scan_library(); }, IdRefreshLibrary);
    Bind(wxEVT_MENU, [this](wxCommandEvent&) { close_to_gallery(); }, IdCloseToGallery);
    Bind(wxEVT_MENU, [this](wxCommandEvent&) { save_screenshot_dialog(); }, IdSaveScreenshot);
    Bind(wxEVT_MENU, [this](wxCommandEvent&) {
        if (!settings_win_) {
            settings_win_ = new SettingsWindow(this, settings_, [this](bool rescan) {
                settings_.save(settings_file_);
                if (rescan) scan_library();
                sync_menu_checks();
                canvas_->Refresh(false);
            });
        }
        settings_win_->open_category(SettingsCategory::Render);
    }, IdPreferences);
    Bind(wxEVT_MENU, [this](wxCommandEvent&) { Close(); }, wxID_EXIT);
    Bind(wxEVT_MENU, [this](wxCommandEvent&) { if (system_) set_paused(!paused_); }, IdPause);
    Bind(wxEVT_MENU, [this](wxCommandEvent&) { reset_or_power(false); }, IdSoftReset);
    Bind(wxEVT_MENU, [this](wxCommandEvent&) { reset_or_power(true); }, IdHardPower);
    Bind(wxEVT_MENU, [this](wxCommandEvent&) {
        if (!system_ || !system_->is_fds() || !system_->disk_side_count()) return;
        const auto cur = system_->inserted_disk_side();
        system_->insert_disk_side(cur ? (*cur + 1) % system_->disk_side_count() : 0);
    }, IdNextDiskSide);
    Bind(wxEVT_MENU, [this](wxCommandEvent&) {
        if (!system_ || !system_->is_fds()) return;
        if (system_->inserted_disk_side()) system_->eject_disk();
        else system_->insert_disk();
    }, IdEjectInsertDisk);
    Bind(wxEVT_MENU, [this](wxCommandEvent&) { save_state_slot(settings_.state_slot); }, IdSaveStateSlot);
    Bind(wxEVT_MENU, [this](wxCommandEvent&) { load_state_slot(settings_.state_slot); }, IdLoadStateSlot);
    Bind(wxEVT_MENU, [this](wxCommandEvent&) { undo_last_state(); }, IdUndoState);
    Bind(wxEVT_MENU, [this](wxCommandEvent&) {
        if (!system_) return;
        wxFileDialog dlg(this, "Save State", wxEmptyString, wx_utf8(current_title_ + ".nsp"),
                         "Nespole State (*.nsp)|*.nsp", wxFD_SAVE | wxFD_OVERWRITE_PROMPT);
        if (dlg.ShowModal() == wxID_OK) write_battery_file(path_from_wx(dlg.GetPath()), system_->save_state());
    }, IdSaveStateFile);
    Bind(wxEVT_MENU, [this](wxCommandEvent&) {
        if (!system_) return;
        wxFileDialog dlg(this, "Load State", wxEmptyString, wxEmptyString,
                         "Nespole State (*.nsp)|*.nsp", wxFD_OPEN | wxFD_FILE_MUST_EXIST);
        if (dlg.ShowModal() == wxID_OK) load_state_from_file(path_from_wx(dlg.GetPath()));
    }, IdLoadStateFile);
    for (int i = 0; i < 9; ++i) {
        Bind(wxEVT_MENU, [this, i](wxCommandEvent&) {
            settings_.state_slot = i + 1;
            settings_.save(settings_file_);
            sync_menu_checks();
        }, IdSlotBase + i);
    }
    for (int i = 0; i < 12; ++i) {
        Bind(wxEVT_MENU, [this, i](wxCommandEvent&) {
            if (static_cast<std::size_t>(i) < settings_.recent.size()) open_rom(settings_.recent[static_cast<std::size_t>(i)]);
        }, IdRecentBase + i);
    }
    Bind(wxEVT_MENU, [this](wxCommandEvent&) {
        ShowFullScreen(!IsFullScreen(), wxFULLSCREEN_NOBORDER | wxFULLSCREEN_NOCAPTION);
        sync_menu_checks();
    }, IdFullScreen);
    Bind(wxEVT_MENU, [this](wxCommandEvent& e) { settings_.aspect_ratio = e.IsChecked(); settings_.save(settings_file_); canvas_->Refresh(false); }, IdAspectRatio);
    Bind(wxEVT_MENU, [this](wxCommandEvent& e) { settings_.integer_scale = e.IsChecked(); settings_.save(settings_file_); canvas_->Refresh(false); }, IdIntegerScale);
    Bind(wxEVT_MENU, [this](wxCommandEvent& e) { settings_.smooth_filter = e.IsChecked(); settings_.save(settings_file_); canvas_->Refresh(false); }, IdSmoothFilter);
    Bind(wxEVT_MENU, [this](wxCommandEvent& e) { settings_.mute = e.IsChecked(); settings_.save(settings_file_); }, IdMuteAudio);
    const auto ensure_debuggers = [this]() {
        if (cpu_debug_win_) return;
        EmulatorHostBridge host;
        host.system = [this]() -> System* { return system_.get(); };
        host.is_paused = [this]() { return paused_; };
        host.set_paused = [this](bool p) { set_paused(p); };
        host.on_frame_stepped = [this]() {
            canvas_->Refresh(false);
            if (mem_debug_win_ && mem_debug_win_->IsShown()) mem_debug_win_->refresh_view();
        };
        cpu_debug_win_ = new CpuDebuggerWindow(this, host);
        mem_debug_win_ = new MemoryViewerWindow(this, host);
    };
    Bind(wxEVT_MENU, [this, ensure_debuggers](wxCommandEvent&) {
        ensure_debuggers();
        cpu_debug_win_->refresh_view();
        cpu_debug_win_->Show();
        cpu_debug_win_->Raise();
    }, IdToolCpuDebugger);
    Bind(wxEVT_MENU, [this, ensure_debuggers](wxCommandEvent&) {
        ensure_debuggers();
        mem_debug_win_->refresh_view();
        mem_debug_win_->Show();
        mem_debug_win_->Raise();
    }, IdToolMemoryViewer);
    Bind(wxEVT_MENU, [this](wxCommandEvent&) {
        wxMessageBox(wxString("Nespole ") + NESPOLE_VERSION + "\nNES, Famicom, and FDS emulator.",
                     "About Nespole", wxOK | wxICON_INFORMATION, this);
    }, wxID_ABOUT);
}

void MainFrame::rebuild_recent_menu() {
    while (recent_menu_->GetMenuItemCount() > 0) {
        if (auto* it = recent_menu_->FindItemByPosition(0)) recent_menu_->Destroy(it);
    }
    if (settings_.recent.empty()) {
        recent_menu_->Append(wxID_NONE, "(No recent cartridges)")->Enable(false);
        return;
    }
    for (std::size_t i = 0; i < settings_.recent.size() && i < 12; ++i) {
        recent_menu_->Append(IdRecentBase + static_cast<int>(i), wx_from_path(settings_.recent[i].filename()));
    }
}

void MainFrame::sync_menu_checks() {
    if (!menu_bar_) return;
    const bool loaded = system_ != nullptr;
    menu_bar_->Enable(IdCloseToGallery, loaded);
    menu_bar_->Enable(IdSaveScreenshot, loaded);
    menu_bar_->Enable(IdPause, loaded);
    menu_bar_->Enable(IdSoftReset, loaded);
    menu_bar_->Enable(IdHardPower, loaded);
    menu_bar_->Enable(IdSaveStateSlot, loaded);
    menu_bar_->Enable(IdLoadStateSlot, loaded);
    menu_bar_->Enable(IdUndoState, loaded && state_undo_.has_value());
    menu_bar_->Enable(IdSaveStateFile, loaded);
    menu_bar_->Enable(IdLoadStateFile, loaded);
    menu_bar_->Enable(IdNextDiskSide, loaded && system_->is_fds());
    menu_bar_->Enable(IdEjectInsertDisk, loaded && system_->is_fds());
    menu_bar_->Check(IdPause, paused_);
    menu_bar_->Check(IdFullScreen, IsFullScreen());
    menu_bar_->Check(IdAspectRatio, settings_.aspect_ratio);
    menu_bar_->Check(IdIntegerScale, settings_.integer_scale);
    menu_bar_->Check(IdSmoothFilter, settings_.smooth_filter);
    menu_bar_->Check(IdMuteAudio, settings_.mute);
    menu_bar_->Check(IdSlotBase + std::clamp(settings_.state_slot, 1, 9) - 1, true);
}

void MainFrame::scan_library() {
    std::vector<LibraryGame> list;
    std::set<fs::path> seen;
    for (const auto& folder : settings_.folders) {
        std::error_code ec;
        fs::recursive_directory_iterator it(folder, fs::directory_options::skip_permission_denied, ec), end;
        while (it != end && !ec) {
            std::error_code st_ec;
            if (it->is_regular_file(st_ec) && is_supported_rom(it->path())) {
                auto canon = fs::weakly_canonical(it->path(), st_ec);
                if (st_ec) canon = it->path().lexically_normal();
                if (seen.insert(canon).second) {
                    const auto bytes = read_file_bytes(canon, max_rom_file_size);
                    if (!bytes.empty()) {
                        LibraryGame g;
                        g.path = canon;
                        g.rom_id = rom_id(bytes);
                        g.title = path_utf8(canon.stem());
                        g.filename = path_utf8(canon.filename());
                        g.size_bytes = bytes.size();
                        g.cover_system = gui::cover_system(lower_str(path_utf8(canon.extension())), g.title);
                        if (is_fds_file(canon) || nes::is_fds_image(bytes)) {
                            g.system_label = "FDS";
                            g.mapper_label = "FDS Disk";
                        } else {
                            g.system_label = "NES";
                            const auto hdr_var = nes::parse_rom_header(bytes);
                            if (const auto* hdr = std::get_if<nes::RomHeader>(&hdr_var)) {
                                const auto* reg = nes::find_mapper({hdr->mapper, hdr->format == nes::RomFormat::Nes2 ? hdr->submapper : 0});
                                g.mapper_label = reg ? ("Mapper " + std::to_string(hdr->mapper) + " (" + std::string(reg->name) + ")")
                                                     : ("Mapper " + std::to_string(hdr->mapper));
                            }
                        }
                        if (const auto* meta = registry_.find(g.rom_id)) {
                            g.favorite = meta->favorite;
                            g.play_seconds = meta->play_seconds;
                        }
                        list.push_back(std::move(g));
                    }
                }
            }
            it.increment(ec);
        }
    }
    gallery_panel_->set_games(std::move(list), settings_.gallery_mode);
    if (!system_) SetStatusText(wxString::Format("%zu cartridges in library", gallery_panel_->total_count()), 0);
}

bool MainFrame::configure_fds_bios(System& target, std::string& error) const {
    fs::path bios_path = settings_.fds_bios;
    if (bios_path.empty()) {
        const auto fallback = config_home_ / "disksys.rom";
        std::error_code ec;
        if (fs::is_regular_file(fallback, ec)) bios_path = fallback;
    }
    if (bios_path.empty()) {
        error = "FDS BIOS (disksys.rom) is not configured in Preferences -> Paths & BIOS.";
        return false;
    }
    const auto bios = read_file_bytes(bios_path, nes::fds_bios_size + 1);
    return !bios.empty() && target.set_fds_bios(bios, error);
}

bool MainFrame::open_rom(const fs::path& file, const std::vector<fs::path>& cli_patches) {
    auto raw_bytes = read_file_bytes(file, max_rom_file_size);
    if (raw_bytes.empty()) {
        wxMessageBox("Could not read ROM file: " + wx_from_path(file), "Nespole", wxOK | wxICON_ERROR, this);
        return false;
    }
    if (!save_battery(true)) return false;
    record_elapsed_playtime();

    const std::string orig_id = rom_id(raw_bytes);
    auto working = raw_bytes;
    std::string err;
    const auto saved_mods = ModLibrary(config_home_, orig_id).list();
    if (std::any_of(saved_mods.begin(), saved_mods.end(), [](const Mod& m) { return m.enabled; })) {
        auto patched = ModLibrary::apply(working, saved_mods, err);
        if (!patched) { wxMessageBox(wx_utf8(err), "Nespole", wxOK | wxICON_ERROR, this); return false; }
        working = std::move(*patched);
    }
    for (const auto& pfile : cli_patches) {
        auto patched = apply_patch_file(working, pfile, err);
        if (!patched) { wxMessageBox(wx_utf8(err), "Nespole", wxOK | wxICON_ERROR, this); return false; }
        working = std::move(*patched);
    }

    std::unique_ptr<System> next;
    const auto ext = lower_str(path_utf8(file.extension()));
    if (ext == ".sfc" || ext == ".smc") next = std::make_unique<snes::Snes>();
    else next = std::make_unique<nes::Nes>();
    if ((is_fds_file(file) || nes::is_fds_image(working)) && !configure_fds_bios(*next, err)) {
        wxMessageBox(wx_utf8(err), "Nespole", wxOK | wxICON_ERROR, this);
        return false;
    }
    const std::span<const std::uint8_t> orig_span = working != raw_bytes ? std::span<const std::uint8_t>(raw_bytes) : std::span<const std::uint8_t>{};
    if (!next->load_patched_rom(working, orig_span, err)) {
        wxMessageBox(wx_utf8(err), "Nespole", wxOK | wxICON_ERROR, this);
        return false;
    }

    std::error_code ec;
    auto canon = fs::weakly_canonical(file, ec);
    if (ec) canon = file;

    fs::path sram_path = canon;
    sram_path += ".sav";
    BatteryFile battery(std::move(sram_path), *next, config_home_ / "datach.eeprom");
    if (!battery.load(*next)) {
        wxMessageBox("Corrupt or mismatched SRAM save file.", "Nespole", wxOK | wxICON_ERROR, this);
        return false;
    }

    state_undo_.reset();
    battery_file_ = std::move(battery);
    system_ = std::move(next);
    current_rom_path_ = canon;
    base_rom_id_ = orig_id;
    effective_rom_id_ = rom_id(working);
    current_title_ = path_utf8(canon.stem());
    session_started_ = Clock::now();

    registry_.touch(base_rom_id_, current_title_, canon);
    registry_.save();

    std::erase(settings_.recent, canon);
    settings_.recent.insert(settings_.recent.begin(), canon);
    if (settings_.recent.size() > 12) settings_.recent.resize(12);
    settings_.save(settings_file_);
    rebuild_recent_menu();

    paused_ = false;
    frame_accum_ = 0;
    keys_down_.clear();
    audio_.flush();

    view_stack_->SetSelection(1);
    SetTitle("Nespole - " + wx_utf8(current_title_));
    SetStatusText(wx_utf8(current_title_), 0);
    SetStatusText("Running", 1);
    sync_menu_checks();
    canvas_->SetFocus();
    canvas_->Refresh(false);
    return true;
}

void MainFrame::close_to_gallery() {
    if (!system_) return;
    if (!save_battery(true)) return;
    record_elapsed_playtime();
    if (IsFullScreen()) ShowFullScreen(false);
    state_undo_.reset();
    system_.reset();
    current_rom_path_.clear();
    current_title_.clear();
    paused_ = false;
    audio_.flush();
    scan_library();
    view_stack_->SetSelection(0);
    SetTitle("Nespole");
    SetStatusText("Idle", 1);
    sync_menu_checks();
}

void MainFrame::record_elapsed_playtime() {
    if (!system_ || base_rom_id_.empty()) return;
    const auto secs = std::chrono::duration_cast<std::chrono::seconds>(Clock::now() - session_started_).count();
    if (secs > 0) {
        registry_.record_play_session(base_rom_id_, static_cast<std::uint64_t>(secs));
        registry_.save();
    }
    session_started_ = Clock::now();
}

fs::path MainFrame::slot_state_path(int slot) const {
    return config_home_ / "states" / (effective_rom_id_ + "-" + std::to_string(slot) + ".nsp");
}

void MainFrame::save_state_slot(int slot) {
    if (!system_) return;
    const auto file = slot_state_path(slot);
    std::error_code ec;
    const bool existed = fs::exists(file, ec);
    auto old = existed ? read_file_bytes(file, 64 * 1024 * 1024) : std::vector<std::uint8_t>{};
    fs::create_directories(file.parent_path(), ec);
    if (!write_battery_file(file, system_->save_state())) return;
    state_undo_ = StateUndoSnapshot{file, std::move(old), true, existed};
    sync_menu_checks();
    SetStatusText(wxString::Format("Saved slot %d", slot), 0);
}

void MainFrame::load_state_slot(int slot) {
    if (!system_) return;
    const auto bytes = read_file_bytes(slot_state_path(slot), 64 * 1024 * 1024);
    if (bytes.empty()) return;
    auto prev = system_->save_state();
    std::string err;
    if (!system_->load_state(bytes, err)) {
        wxMessageBox(wx_utf8(err), "Nespole", wxOK | wxICON_ERROR, this);
        return;
    }
    state_undo_ = StateUndoSnapshot{{}, std::move(prev), false, false};
    audio_.flush();
    sync_menu_checks();
    canvas_->Refresh(false);
    SetStatusText(wxString::Format("Loaded slot %d", slot), 0);
}

void MainFrame::undo_last_state() {
    if (!system_ || !state_undo_) return;
    if (state_undo_->was_save) {
        std::error_code ec;
        if (state_undo_->existed_before) write_battery_file(state_undo_->file, state_undo_->previous_bytes);
        else fs::remove(state_undo_->file, ec);
    } else {
        std::string err;
        if (system_->load_state(state_undo_->previous_bytes, err)) canvas_->Refresh(false);
    }
    state_undo_.reset();
    sync_menu_checks();
}

bool MainFrame::load_state_from_file(const fs::path& file) {
    if (!system_) return false;
    const auto bytes = read_file_bytes(file, 64 * 1024 * 1024);
    std::string err;
    if (bytes.empty() || !system_->load_state(bytes, err)) return false;
    audio_.flush();
    canvas_->Refresh(false);
    return true;
}

void MainFrame::apply_launch_post_actions(const DesktopLaunchRequest& req) {
    if (!req.rom.empty() && open_rom(req.rom, req.patches)) {
        if (req.start_paused) set_paused(true);
        if (req.fullscreen) ShowFullScreen(true, wxFULLSCREEN_NOBORDER | wxFULLSCREEN_NOCAPTION);
    }
    sync_menu_checks();
}

void MainFrame::prompt_open_rom() {
    wxFileDialog dlg(this, "Open Cartridge or Disk Image", wxEmptyString, wxEmptyString,
                     "NES / FDS ROMs (*.nes;*.fds;*.qd)|*.nes;*.fds;*.qd|All files (*.*)|*.*",
                     wxFD_OPEN | wxFD_FILE_MUST_EXIST);
    if (dlg.ShowModal() == wxID_OK) open_rom(path_from_wx(dlg.GetPath()));
}

void MainFrame::prompt_add_folder() {
    wxDirDialog dlg(this, "Add ROM Folder");
    if (dlg.ShowModal() != wxID_OK) return;
    auto folder = path_from_wx(dlg.GetPath());
    if (std::find(settings_.folders.begin(), settings_.folders.end(), folder) == settings_.folders.end()) {
        settings_.folders.push_back(std::move(folder));
        settings_.save(settings_file_);
        scan_library();
        if (settings_win_ && settings_win_->IsShown()) settings_win_->refresh_from_settings();
    }
}

void MainFrame::save_screenshot_dialog() {
    if (!system_) return;
    wxFileDialog dlg(this, "Save Screenshot", wxEmptyString, wx_utf8(current_title_ + ".png"),
                     "PNG image (*.png)|*.png", wxFD_SAVE | wxFD_OVERWRITE_PROMPT);
    if (dlg.ShowModal() == wxID_OK) {
        write_png(path_from_wx(dlg.GetPath()), system_->width(), system_->height(), system_->framebuffer());
    }
}

bool MainFrame::save_battery(bool interactive) {
    if (!system_) return true;
    if (battery_file_.save(*system_)) return true;
    if (interactive) wxMessageBox("Could not write battery SRAM.", "Nespole", wxOK | wxICON_ERROR, this);
    return false;
}

void MainFrame::set_paused(bool p) {
    paused_ = p;
    frame_accum_ = 0;
    audio_.flush();
    SetStatusText(paused_ ? "Paused" : "Running", 1);
    sync_menu_checks();
}

void MainFrame::reset_or_power(bool hard) {
    if (!system_) return;
    if (hard) system_->power();
    else system_->reset();
    frame_accum_ = 0;
    audio_.flush();
    canvas_->Refresh(false);
}

void MainFrame::handle_key(int key, bool down) {
    const int k = normalize_wx_key(key);
    keys_down_[k] = down;
    if (!down) return;
    if (k == WXK_ESCAPE && system_) set_paused(!paused_);
    else if (k == WXK_F5) save_state_slot(settings_.state_slot);
    else if (k == WXK_F6 && system_ && system_->is_fds() && system_->disk_side_count()) {
        const auto cur = system_->inserted_disk_side();
        system_->insert_disk_side(cur ? (*cur + 1) % system_->disk_side_count() : 0);
    } else if (k == WXK_F7) load_state_slot(settings_.state_slot);
    else if (k == WXK_F11) {
        ShowFullScreen(!IsFullScreen(), wxFULLSCREEN_NOBORDER | wxFULLSCREEN_NOCAPTION);
        sync_menu_checks();
    } else if (k == WXK_F12) {
        save_screenshot_dialog();
    }
}

bool MainFrame::is_key_down(int key) const {
    if (key <= 0) return false;
    const auto it = keys_down_.find(normalize_wx_key(key));
    return it != keys_down_.end() && it->second;
}

std::uint16_t MainFrame::compute_input_mask(unsigned port) const {
    std::uint16_t mask = 0;
    const auto& map = settings_.nes_keys[port & 1u];
    for (std::size_t i = 0; i < map.size(); ++i) {
        if (is_key_down(map[i])) mask |= static_cast<std::uint16_t>(1u << i);
    }
#if wxUSE_JOYSTICK
    if (port == 0 && settings_.enable_joystick && joystick_ && joystick_->IsOk()) {
        const unsigned btns = static_cast<unsigned>(joystick_->GetButtonState());
        const auto pos = joystick_->GetPosition();
        const int xmin = joystick_->GetXMin(), xmax = joystick_->GetXMax();
        const int ymin = joystick_->GetYMin(), ymax = joystick_->GetYMax();
        const int xmid = (xmin + xmax) / 2, ymid = (ymin + ymax) / 2;
        const int xdead = std::max(1, (xmax - xmin) / 4);
        const int ydead = std::max(1, (ymax - ymin) / 4);
        if (pos.x < xmid - xdead) mask |= (1u << 6);
        if (pos.x > xmid + xdead) mask |= (1u << 7);
        if (pos.y < ymid - ydead) mask |= (1u << 4);
        if (pos.y > ymid + ydead) mask |= (1u << 5);
        if (btns & 0x01u) mask |= (1u << 0);
        if (btns & 0x02u) mask |= (1u << 1);
        if (btns & 0x40u) mask |= (1u << 2);
        if (btns & 0x80u) mask |= (1u << 3);
    }
#endif
    return mask;
}

void MainFrame::on_timer(wxTimerEvent&) {
    gallery_panel_->poll_covers();
    const auto now = Clock::now();
    const double elapsed = std::chrono::duration<double>(now - last_tick_).count();
    last_tick_ = now;
    if (!system_ || paused_ || closing_) return;

    const bool turbo = is_key_down(WXK_TAB);
    const double active_speed = turbo ? settings_.turbo_percent : settings_.speed_percent;

    audio_.control(settings_.mute ? 0.f : static_cast<float>(settings_.volume),
                   static_cast<float>(active_speed / 100.0),
                   system_->sample_rate());
    system_->set_audio_mute(settings_.nes_channel_mute);
    system_->set_video_layers(settings_.show_background, settings_.show_sprites);

    frame_accum_ += std::min(elapsed, 0.05) * system_->frame_rate() * (active_speed / 100.0);
    unsigned ran = 0;
    InstructionHook hook;
    if (cpu_debug_win_) hook = cpu_debug_win_->instruction_hook(paused_);
    while (frame_accum_ >= 1.0 && !paused_ && ran < 4) {
        system_->set_input(0, compute_input_mask(0));
        system_->set_input(1, compute_input_mask(1));
        system_->run_frame(hook);
        if (!paused_) audio_.push(system_->audio_samples(), system_->sample_channels());
        else audio_.flush();
        frame_accum_ -= 1.0;
        ++ran;
        ++fps_frames_;
    }
    if (paused_ && cpu_debug_win_) cpu_debug_win_->refresh_view();
    if (ran > 0) canvas_->Refresh(false);

    fps_window_sec_ += elapsed;
    if (fps_window_sec_ >= 0.5) {
        measured_fps_ = static_cast<float>(fps_frames_ / fps_window_sec_);
        fps_frames_ = 0;
        fps_window_sec_ = 0;
        SetStatusText(wxString::Format("%.1f FPS | Slot %d", measured_fps_, settings_.state_slot), 2);
    }
}

void MainFrame::draw_gameplay(wxDC& dc, const wxSize& size) {
    dc.SetBrush(*wxBLACK_BRUSH);
    dc.SetPen(*wxTRANSPARENT_PEN);
    dc.DrawRectangle(0, 0, size.x, size.y);
    if (!system_) return;

    const int w = system_->width();
    const int h = system_->height();
    const auto pixels = system_->framebuffer();
    if (pixels.size() < static_cast<std::size_t>(w) * h * 4u) return;

    wxImage img(w, h, false);
    auto* dst = img.GetData();
    for (int i = 0; i < w * h; ++i) {
        dst[i * 3 + 0] = pixels[i * 4 + 0];
        dst[i * 3 + 1] = pixels[i * 4 + 1];
        dst[i * 3 + 2] = pixels[i * 4 + 2];
    }

    const double par = settings_.aspect_ratio ? (8.0 / 7.0) : 1.0;
    const double logical_w = w * par;
    double scale = std::max(0.1, std::min(size.x / logical_w, size.y / static_cast<double>(h)));
    if (settings_.window_scale > 0) scale = std::min(scale, static_cast<double>(settings_.window_scale));
    if (settings_.integer_scale && scale >= 1.0) scale = std::floor(scale);
    const int dw = std::max(1, static_cast<int>(std::round(logical_w * scale)));
    const int dh = std::max(1, static_cast<int>(std::round(h * scale)));

    const wxBitmap scaled(img.Scale(dw, dh, settings_.smooth_filter ? wxIMAGE_QUALITY_BILINEAR : wxIMAGE_QUALITY_NORMAL));
    dc.DrawBitmap(scaled, (size.x - dw) / 2, (size.y - dh) / 2, false);
}

void MainFrame::on_close(wxCloseEvent& ev) {
    if (closing_) { ev.Skip(); return; }
    save_battery(false);
    if (!IsFullScreen() && !IsMaximized()) {
        const auto sz = GetSize();
        settings_.window_width = sz.x;
        settings_.window_height = sz.y;
    }
    record_elapsed_playtime();
    settings_.save(settings_file_);
    closing_ = true;
    timer_.Stop();
    Destroy();
}

DesktopLaunchRequest g_launch_request;

}

class NespoleDesktopApp final : public wxApp {
public:
    bool OnInit() override {
        wxImage::AddHandler(new wxPNGHandler());
        auto* frame = new MainFrame(g_launch_request);
        frame->Show();
        frame->apply_launch_post_actions(g_launch_request);
        return true;
    }
};

int launch_wx_desktop(const DesktopLaunchRequest& request) {
    g_launch_request = request;
    char prog[] = "nespole";
    char* argv[]{prog, nullptr};
    int argc = 1;
    return wxEntry(argc, argv);
}

}

wxIMPLEMENT_APP_NO_MAIN(nespole::desktop::NespoleDesktopApp);
