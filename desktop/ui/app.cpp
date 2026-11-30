#include "ui/app.hpp"
#include "cli/png.hpp"
#include "common/rom_id.hpp"
#include "common/rom_size.hpp"
#include "files/battery_file.hpp"
#include "files/mods.hpp"
#include "files/patch_file.hpp"
#include "files/rom_registry.hpp"
#include "files/tas_file.hpp"
#include "nes/bandai_peripherals.hpp"
#include "nes/datach.hpp"
#include "nes/educational_peripherals.hpp"
#include "nes/nes.hpp"
#include "nes/nsf.hpp"
#include "nes/rom_header.hpp"
#include "nes/sunsoft.hpp"
#include "nes/waixing_peripherals.hpp"
#include "services/audio.hpp"
#include "services/covers.hpp"
#include "services/updates.hpp"
#include "snes/snes.hpp"
#include "tools/extractor.hpp"
#include "ui/debugger_windows.hpp"
#include "ui/gallery_panel.hpp"
#include "ui/icons.hpp"
#include "ui/settings_window.hpp"
#include "ui/tool_windows.hpp"
#include "ui/wx_helpers.hpp"
#include "version.hpp"

#include <wx/app.h>
#include <wx/artprov.h>
#include <wx/dcbuffer.h>
#include <wx/dcclient.h>
#include <wx/dcmemory.h>
#include <wx/dirdlg.h>
#include <wx/display.h>
#include <wx/dnd.h>
#include <wx/filedlg.h>
#include <wx/joystick.h>
#include <wx/menu.h>
#include <wx/msgdlg.h>
#include <wx/simplebook.h>
#include <wx/sizer.h>
#include <wx/textdlg.h>
#include <wx/timer.h>
#include <wx/toolbar.h>
#include <wx/wx.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <thread>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <optional>
#include <set>
#include <sstream>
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
    IdSaveScreenshot,
    IdCloseToGallery,
    IdFullScreen,

    IdPause,
    IdSoftReset,
    IdHardPower,
    IdSaveStateSlot,
    IdLoadStateSlot,
    IdUndoState,
    IdSaveStateFile,
    IdLoadStateFile,
    IdModelAuto,
    IdModelNes,
    IdModelFamicom,
    IdModelPal,
    IdModelDendy,
    IdSpeed50,
    IdSpeed100,
    IdSpeed150,
    IdSpeed200,
    IdTurboRate1,
    IdTurboRate2,
    IdTurboRate3,
    IdTurboRate5,
    IdNextDiskSide,
    IdEjectInsertDisk,
    IdSetDipSwitches,
    IdScanBarcode,
    IdInsertSubcart,
    IdPort1Base,
    IdPort1Last = IdPort1Base + 8,
    IdPort2Base,
    IdPort2Last = IdPort2Base + 8,
    IdFcExpBase,
    IdFcExpLast = IdFcExpBase + 7,
    IdSnesPort1Base,
    IdSnesPort1Last = IdSnesPort1Base + 3,
    IdSnesPort2Base,
    IdSnesPort2Last = IdSnesPort2Base + 3,
    IdToggleKeyboardPass,
    IdToolPeripheralsHub,

    IdOptRender,
    IdOptInput,
    IdOptShortcuts,
    IdOptAudio,
    IdOptEmulation,
    IdOptDirectories,
    IdOptInterface,
    IdOptLibrary,
    IdAutoResumeToggle,
    IdAspectBase,
    IdAspectLast = IdAspectBase + 3,
    IdScaleBase,
    IdScaleLast = IdScaleBase + 6,
    IdQuickInteger,
    IdQuickCrop,
    IdQuickSmooth,
    IdQuickBgLayer,
    IdQuickSprLayer,
    IdQuickHud,
    IdInputOverlayOff,
    IdInputOverlayP1,
    IdInputOverlayP1P2,
    IdQuickMute,
    IdVol25,
    IdVol50,
    IdVol75,
    IdVol100,
    IdNesChBase,
    IdNesChLast = IdNesChBase + 4,
    IdShowToolbar,
    IdHideToolbarInGame,
    IdShowStatusBar,
    IdShowRomSidebar,
    IdViewGrid,
    IdViewList,
    IdThemeSystem,
    IdThemeLight,
    IdThemeDark,

    IdToolCpuDebugger,
    IdToolMemoryViewer,
    IdToolPpuViewer,
    IdToolApuViewer,
    IdToolCheats,
    IdToolMods,
    IdToolTasPlayer,
    IdToolExtractor,
    IdArrangeStudio,
    IdHideStudioWindows,

    IdSlotBase,
    IdSlotLast = IdSlotBase + 8,
    IdRecentBase = IdSlotLast + 1,
    IdRecentLast = IdRecentBase + 11,
};

struct StateUndoSnapshot {
    fs::path file;
    std::vector<std::uint8_t> previous_bytes;
    std::vector<std::uint8_t> written_bytes;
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
    void OnMouse(wxMouseEvent&);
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
    ~MainFrame() override;

    bool open_rom(const fs::path& file, const std::vector<fs::path>& cli_patches = {});
    void close_to_gallery();
    void draw_gameplay(wxDC& dc, const wxSize& size);
    void draw_controller_overlay(wxDC& dc, const wxSize& size) const;
    void handle_key(int key, bool down);
    void handle_tablet_mouse(const wxPoint& pt, const wxSize& view_size, bool touching, bool click, bool right_down = false);
    void clear_keys();
    void apply_launch_post_actions(const DesktopLaunchRequest& req);

private:
    friend class GameplayCanvas;
    friend class CartridgeDropTarget;

    void create_menus();
    void create_toolbar();
    void rebuild_toolbar_icons();
    void update_toolbar_visibility();
    void apply_theme();
    void create_layout();
    void arrange_studio_windows();
    void rebuild_recent_menu();
    void sync_menu_checks();
    void scan_library();
    void switch_to_gameplay_view(bool gameplay);

    void on_settings_changed(bool rescan_library);
    void sync_port_devices_to_system();
    void dispatch_peripheral_key(int key, bool down);
    void open_settings(SettingsCategory cat);
    void ensure_tool_windows();

    void prompt_open_rom();
    void prompt_add_folder();
    void save_screenshot_dialog();

    bool save_battery(bool interactive);
    void record_elapsed_playtime();
    bool configure_fds_bios(System& target, std::string& error) const;
    void apply_active_cheats();

    void set_paused(bool p);
    void toggle_pause();
    void reset_or_power(bool hard);

    fs::path slot_state_path(int slot) const;
    void save_state_slot(int slot);
    void load_state_slot(int slot);
    void undo_last_state();
    void save_state_to_file(const fs::path& file);
    bool load_state_from_file(const fs::path& file);

    bool start_tas_movie(const fs::path& movie_file);
    void stop_tas_movie();
    void restart_tas_movie();

    void cycle_fds_disk_side();
    void toggle_fds_disk_eject();
    void prompt_dip_switches();
    void prompt_barcode();
    void prompt_subcartridge();

    std::uint16_t compute_input_mask(unsigned port) const;
    std::uint16_t poll_joystick_mask(bool snes) const;
    bool is_key_down(int key) const;

    void update_framebuffer_bitmap();
    void update_timer_interval();
    void update_window_title();
    void update_status_bar();
    void show_toast(std::string msg);
    void report_error(const wxString& msg);

    void on_timer(wxTimerEvent&);
    void on_idle(wxIdleEvent&);
    void step_emulation_slice(double elapsed);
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
    GameplayCanvas* gameplay_canvas_{};
    wxMenuBar* menu_bar_{};
    wxToolBar* tool_bar_{};
    wxMenu* recent_menu_{};

    SettingsWindow* settings_win_{};
    CpuDebuggerWindow* cpu_debug_win_{};
    MemoryViewerWindow* mem_debug_win_{};
    PpuViewerWindow* ppu_debug_win_{};
    ApuViewerWindow* apu_debug_win_{};
    CheatsWindow* cheats_win_{};
    ModsWindow* mods_win_{};
    TasPlayerWindow* tas_win_{};
    DecompilerExtractorWindow* extractor_win_{};
    CartridgePeripheralsWindow* periph_win_{};

    std::unique_ptr<System> system_;
    std::unique_ptr<tas::Playback> tas_playback_;
    fs::path current_tas_path_;
    BatteryFile battery_file_;
    fs::path current_rom_path_;
    std::vector<std::uint8_t> base_rom_bytes_;
    std::vector<std::uint8_t> active_rom_bytes_;
    std::vector<std::string> runtime_cli_cheats_;
    wxPoint last_mouse_nes_{-1, -1};
    bool keyboard_passthrough_{false};
    std::string base_rom_id_;
    std::string effective_rom_id_;
    std::string current_title_;
    std::optional<StateUndoSnapshot> state_undo_;

    wxBitmap screen_bmp_;
    FastScalerCache scaler_;
    wxRect viewport_rect_{0, 0, 256, 240};
    std::array<std::uint16_t, 2> active_pad_mask_{};
    std::uint64_t turbo_tick_{};
    int cached_toolbar_style_{-1};
    bool frame_dirty_{true};
    float last_frame_ms_{};
    std::unordered_map<int, bool> keys_down_;

    wxTimer timer_;
    Clock::time_point last_tick_{Clock::now()};
    Clock::time_point session_started_{};
    Clock::time_point toast_until_{};
    std::string toast_text_;

    double frame_accum_{};
    double fps_window_sec_{};
    double debug_refresh_sec_{};
    unsigned fps_frame_counter_{};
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
    Bind(wxEVT_LEFT_DOWN, &GameplayCanvas::OnMouse, this);
    Bind(wxEVT_LEFT_UP, &GameplayCanvas::OnMouse, this);
    Bind(wxEVT_RIGHT_DOWN, &GameplayCanvas::OnMouse, this);
    Bind(wxEVT_RIGHT_UP, &GameplayCanvas::OnMouse, this);
    Bind(wxEVT_MOTION, &GameplayCanvas::OnMouse, this);
    Bind(wxEVT_LEFT_DCLICK, [this](wxMouseEvent&) {
        const bool next_fs = !owner_.IsFullScreen();
        owner_.ShowFullScreen(next_fs, wxFULLSCREEN_NOBORDER | wxFULLSCREEN_NOCAPTION);
        owner_.update_toolbar_visibility();
        owner_.sync_menu_checks();
    });
}

void GameplayCanvas::OnPaint(wxPaintEvent&) {
    wxPaintDC dc(this);
    owner_.draw_gameplay(dc, GetClientSize());
}

void GameplayCanvas::OnKey(wxKeyEvent& ev) {
    if (ev.ControlDown() || ev.AltDown()) {
        const int kc = normalize_wx_key(ev.GetKeyCode());
        if (ev.GetEventType() == wxEVT_KEY_DOWN && ev.ControlDown() && kc == 'W') {
            owner_.close_to_gallery();
            return;
        }
        ev.Skip();
        return;
    }
    owner_.handle_key(ev.GetKeyCode(), ev.GetEventType() == wxEVT_KEY_DOWN);
}

void GameplayCanvas::OnFocusLoss(wxFocusEvent& ev) {
    owner_.clear_keys();
    if (owner_.settings_.pause_on_focus_loss && owner_.system_ && !owner_.paused_) {
        owner_.set_paused(true);
    }
    ev.Skip();
}

void GameplayCanvas::OnMouse(wxMouseEvent& ev) {
    if (ev.LeftDown()) SetFocus();
    owner_.handle_tablet_mouse(ev.GetPosition(), GetClientSize(),
                               ev.Dragging() || ev.LeftIsDown(), ev.LeftIsDown(), ev.RightIsDown());
    ev.Skip();
}

bool CartridgeDropTarget::OnDropFiles(wxCoord, wxCoord, const wxArrayString& filenames) {
    if (filenames.empty()) return false;
    const auto p = path_from_wx(filenames.front());
    const auto ext = lower_str(path_utf8(p.extension()));
    if (ext == ".fm2" || ext == ".bk2") {
        return owner_.start_tas_movie(p);
    }
    if (ext == ".nsp") {
        return owner_.load_state_from_file(p);
    }
    return owner_.open_rom(p);
}

MainFrame::MainFrame(const DesktopLaunchRequest& req)
    : wxFrame(nullptr, wxID_ANY, "Nespole", wxDefaultPosition, {1180, 760}),
      registry_(config_home_),
      cover_loader_(config_home_ / "covers"),
      audio_(req.null_audio),
      timer_(this) {
    SetMinSize({760, 520});
    SetIcon(icons::app_icon());
    settings_.load(settings_file_);
    if (settings_.remember_window_size) {
        SetSize({settings_.window_width, settings_.window_height});
    }
    apply_theme();

    for (const auto& f : req.extra_library_folders) {
        std::error_code ec;
        auto canon = fs::weakly_canonical(f, ec);
        if (ec) canon = f.lexically_normal();
        if (std::find(settings_.folders.begin(), settings_.folders.end(), canon) == settings_.folders.end())
            settings_.folders.push_back(std::move(canon));
    }
    if (!req.bios.empty()) settings_.fds_bios = req.bios;
    if (req.mute) settings_.mute = *req.mute;
    if (req.volume) settings_.volume = *req.volume;
    if (req.speed) settings_.speed_percent = *req.speed;
    if (req.scale) settings_.window_scale = *req.scale;
    if (req.famicom) {
        settings_.famicom_mode = *req.famicom;
        settings_.nes_console_model = *req.famicom ? 2 : 1;
    }
    if (req.nes_model) {
        settings_.nes_console_model = std::clamp(*req.nes_model, 0, 4);
        settings_.famicom_mode = settings_.nes_console_model == 2;
    }
    if (req.smooth_filter) settings_.smooth_filter = *req.smooth_filter;
    if (req.integer_scale) settings_.integer_scale = *req.integer_scale;
    if (req.crop_overscan) settings_.crop_overscan = *req.crop_overscan;
    if (req.aspect_ratio) settings_.aspect_ratio = *req.aspect_ratio;
    if (req.gallery_mode) settings_.gallery_mode = *req.gallery_mode;
    runtime_cli_cheats_ = req.cheats;

    cover_loader_.set_online(settings_.online_covers);
    if (settings_.check_updates) update_check_ = std::make_unique<gui::UpdateCheck>();

#if wxUSE_JOYSTICK
    if (wxJoystick::GetNumberJoysticks() > 0) {
        auto js = std::make_unique<wxJoystick>(wxJOYSTICK1);
        if (js->IsOk()) joystick_ = std::move(js);
    }
#endif

    create_menus();
    create_toolbar();
    rebuild_recent_menu();
    create_layout();
    auto* sb = CreateStatusBar(4);
    const int widths[4]{-3, -2, 175, 200};
    sb->SetStatusWidths(4, widths);
    sb->Show(settings_.show_statusbar);

    SetDropTarget(new CartridgeDropTarget(*this));
    gallery_panel_->SetDropTarget(new CartridgeDropTarget(*this));
    gameplay_canvas_->SetDropTarget(new CartridgeDropTarget(*this));

    ensure_tool_windows();
    scan_library();
    switch_to_gameplay_view(false);
    sync_menu_checks();
    update_window_title();
    update_status_bar();

    Bind(wxEVT_TIMER, &MainFrame::on_timer, this);
    Bind(wxEVT_IDLE, &MainFrame::on_idle, this);
    Bind(wxEVT_CLOSE_WINDOW, &MainFrame::on_close, this);
    Bind(wxEVT_CHAR_HOOK, [this](wxKeyEvent& ev) {
        if (ev.ControlDown()) {
            const int k = normalize_wx_key(ev.GetKeyCode());
            if (k == 'W' && system_) { close_to_gallery(); return; }
            if (k == 'O') { prompt_open_rom(); return; }
            if (k == 'M') { settings_.mute = !settings_.mute; on_settings_changed(false); return; }
            if (k == ',') { open_settings(SettingsCategory::Render); return; }
        }
        ev.Skip();
    });
    update_timer_interval();
}

MainFrame::~MainFrame() {
    timer_.Stop();
}

void MainFrame::create_layout() {
    auto* root = new wxBoxSizer(wxVERTICAL);
    view_stack_ = new wxSimplebook(this, wxID_ANY);

    GalleryPanel::Callbacks cb;
    cb.on_launch_rom = [this](const fs::path& p) { open_rom(p); };
    cb.on_launch_rom_debug = [this](const fs::path& p) {
        if (open_rom(p)) {
            set_paused(true);
            ensure_tool_windows();
            cpu_debug_win_->refresh_view();
            cpu_debug_win_->Show();
            cpu_debug_win_->Raise();
        }
    };
    cb.on_open_file_dialog = [this] { prompt_open_rom(); };
    cb.on_add_folder_dialog = [this] { prompt_add_folder(); };
    cb.on_toggle_favorite = [this](const LibraryGame& g) {
        registry_.toggle_favorite(g.rom_id, g.title, g.path);
        registry_.save();
        scan_library();
    };
    cb.on_manage_cheats = [this](const LibraryGame& g) {
        ensure_tool_windows();
        cheats_win_->open_for_rom(g.rom_id, g.title, g.path, g.cover_system == gui::CoverSystem::Snes);
    };
    cb.on_manage_mods = [this](const LibraryGame& g) {
        ensure_tool_windows();
        mods_win_->open_for_rom(g.rom_id, g.title, g.path);
    };
    cb.on_extract_rom = [this](const LibraryGame& g) {
        ensure_tool_windows();
        extractor_win_->open_with_target(g.path);
    };
    cb.on_view_mode_changed = [this](GalleryViewMode m) {
        settings_.gallery_mode = m;
        settings_.save(settings_file_);
        sync_menu_checks();
    };
    cb.on_inspector_toggled = [this](bool vis) {
        settings_.show_rom_sidebar = vis;
        settings_.save(settings_file_);
        sync_menu_checks();
    };

    gallery_panel_ = new GalleryPanel(view_stack_, cover_loader_, std::move(cb));
    gallery_panel_->set_inspector_visible(settings_.show_rom_sidebar);
    gallery_panel_->set_badge_options({
        settings_.grid_badge_console,
        settings_.grid_badge_region,
        settings_.grid_badge_mapper
    });
    gameplay_canvas_ = new GameplayCanvas(*this);

    view_stack_->AddPage(gallery_panel_, "Gallery");
    view_stack_->AddPage(gameplay_canvas_, "Gameplay");

    root->Add(view_stack_, 1, wxEXPAND);
    SetSizer(root);
}

void MainFrame::ensure_tool_windows() {
    if (settings_win_) return;

    settings_win_ = new SettingsWindow(this, settings_, [this](bool rescan) {
        on_settings_changed(rescan);
    });

    EmulatorHostBridge host;
    host.system = [this]() -> System* { return system_.get(); };
    host.is_paused = [this]() { return paused_; };
    host.set_paused = [this](bool p) { set_paused(p); };
    host.on_frame_stepped = [this]() {
        update_framebuffer_bitmap();
        gameplay_canvas_->Refresh(false);
        if (ppu_debug_win_->IsShown()) ppu_debug_win_->refresh_view();
        if (mem_debug_win_->IsShown()) mem_debug_win_->refresh_view();
        if (apu_debug_win_->IsShown()) apu_debug_win_->refresh_view();
    };
    host.audio_buffer_fill = [this]() { return audio_.fill(); };
    host.config_home = config_home_;
    host.settings = &settings_;

    cpu_debug_win_ = new CpuDebuggerWindow(this, host);
    mem_debug_win_ = new MemoryViewerWindow(this, host);
    ppu_debug_win_ = new PpuViewerWindow(this, host);
    apu_debug_win_ = new ApuViewerWindow(this, host, [this]() {
        settings_.save(settings_file_);
        if (settings_win_->IsShown()) settings_win_->refresh_from_settings();
    });

    CheatsWindow::Context cctx;
    cctx.config_home = config_home_;
    cctx.registry = &registry_;
    cctx.on_cheats_updated = [this]() { apply_active_cheats(); };
    cctx.on_registry_updated = [this]() { scan_library(); };
    cheats_win_ = new CheatsWindow(this, std::move(cctx));

    mods_win_ = new ModsWindow(this, config_home_, [this](const fs::path& rom_path) {
        open_rom(rom_path);
    });

    TasPlayerWindow::Bridge tbridge;
    tbridge.start_movie = [this](const fs::path& f) { return start_tas_movie(f); };
    tbridge.stop_movie = [this]() { stop_tas_movie(); };
    tbridge.restart_movie = [this]() { restart_tas_movie(); };
    tbridge.current_playback = [this]() -> const tas::Playback* { return tas_playback_.get(); };
    tbridge.is_paused = [this]() { return paused_; };
    tbridge.set_paused = [this](bool p) { set_paused(p); };
    tbridge.step_frame = [this]() {
        if (!system_) return;
        set_paused(true);
        if (tas_playback_ && !tas_playback_->finished()) tas_playback_->run_frame();
        else system_->run_frame();
        update_framebuffer_bitmap();
        gameplay_canvas_->Refresh(false);
    };
    tas_win_ = new TasPlayerWindow(this, std::move(tbridge));

    DecompilerExtractorWindow::SourceProvider sprov;
    sprov.live_system = [this]() -> System* { return system_.get(); };
    sprov.live_rom_bytes = [this]() -> std::span<const std::uint8_t> { return active_rom_bytes_; };
    sprov.live_rom_path = [this]() { return current_rom_path_; };
    sprov.config_home = config_home_;
    extractor_win_ = new DecompilerExtractorWindow(this, std::move(sprov));

    CartridgePeripheralsWindow::Bridge pbridge;
    pbridge.system = [this]() -> System* { return system_.get(); };
    pbridge.keyboard_passthrough = [this]() { return keyboard_passthrough_; };
    pbridge.set_keyboard_passthrough = [this](bool v) {
        keyboard_passthrough_ = v;
        sync_menu_checks();
    };
    periph_win_ = new CartridgePeripheralsWindow(this, std::move(pbridge));

    const auto ic = icons::app_icon();
    for (wxFrame* w : {static_cast<wxFrame*>(settings_win_), static_cast<wxFrame*>(cpu_debug_win_),
                       static_cast<wxFrame*>(mem_debug_win_), static_cast<wxFrame*>(ppu_debug_win_),
                       static_cast<wxFrame*>(apu_debug_win_), static_cast<wxFrame*>(cheats_win_),
                       static_cast<wxFrame*>(mods_win_), static_cast<wxFrame*>(tas_win_),
                       static_cast<wxFrame*>(extractor_win_), static_cast<wxFrame*>(periph_win_)}) {
        if (w) w->SetIcon(ic);
    }
}

void MainFrame::create_menus() {
    menu_bar_ = new wxMenuBar;

    auto* file_menu = new wxMenu;
    file_menu->Append(IdOpenRom, "&Open Cartridge...\tCtrl+O");
    recent_menu_ = new wxMenu;
    file_menu->AppendSubMenu(recent_menu_, "Open &Recent");
    file_menu->Append(IdAddFolder, "Add ROM &Folder...");
    file_menu->Append(IdRefreshLibrary, "&Refresh ROM Gallery\tF5");
    file_menu->AppendSeparator();
    file_menu->Append(IdSaveScreenshot, "Save &Screenshot...\tF12");
    file_menu->Append(IdCloseToGallery, "&Close Game (Back to Library)\tCtrl+W");
    file_menu->AppendSeparator();
    file_menu->Append(IdOptRender, "&Preferences...\tCtrl+,");
    file_menu->AppendSeparator();
    file_menu->Append(wxID_EXIT, "E&xit\tAlt+F4");

    auto* emu_menu = new wxMenu;
    emu_menu->AppendCheckItem(IdPause, "&Pause Emulation\tEsc");
    emu_menu->Append(IdSoftReset, "&Soft Reset\tCtrl+R");
    emu_menu->Append(IdHardPower, "&Power Cycle\tCtrl+Shift+R");
    emu_menu->AppendSeparator();
    emu_menu->Append(IdSaveStateSlot, "&Save State to Slot\tShift+F5");
    emu_menu->Append(IdLoadStateSlot, "&Load State from Slot\tF7");
    emu_menu->Append(IdUndoState, "&Undo State Save/Load\tCtrl+Z");
    auto* slot_sub = new wxMenu;
    for (int i = 1; i <= 9; ++i)
        slot_sub->AppendRadioItem(IdSlotBase + i - 1, wxString::Format("State Slot &%d\tAlt+%d", i, i));
    emu_menu->AppendSubMenu(slot_sub, "Select State S&lot");
    emu_menu->Append(IdSaveStateFile, "Save State As File...");
    emu_menu->Append(IdLoadStateFile, "Load State From File...");
    emu_menu->AppendSeparator();
    auto* model_sub = new wxMenu;
    model_sub->AppendRadioItem(IdModelAuto, "Auto (Detect from ROM Header)");
    model_sub->AppendRadioItem(IdModelNes, "NES (NTSC)");
    model_sub->AppendRadioItem(IdModelFamicom, "Famicom (Expansion Audio)");
    model_sub->AppendRadioItem(IdModelPal, "NES (PAL 50 Hz)");
    model_sub->AppendRadioItem(IdModelDendy, "Dendy (Hybrid 50 Hz)");
    emu_menu->AppendSubMenu(model_sub, "8-bit &Console Model");
    auto* speed_sub = new wxMenu;
    speed_sub->AppendRadioItem(IdSpeed50, "50% (Half Speed)");
    speed_sub->AppendRadioItem(IdSpeed100, "100% (Native)");
    speed_sub->AppendRadioItem(IdSpeed150, "150%");
    speed_sub->AppendRadioItem(IdSpeed200, "200% (Double)");
    emu_menu->AppendSubMenu(speed_sub, "Emulation &Speed");
    auto* rapid_sub = new wxMenu;
    rapid_sub->AppendRadioItem(IdTurboRate1, "30 Hz (1 Frame ON / 1 OFF)");
    rapid_sub->AppendRadioItem(IdTurboRate2, "15 Hz (2 Frames - NES Advantage)");
    rapid_sub->AppendRadioItem(IdTurboRate3, "10 Hz (3 Frames)");
    rapid_sub->AppendRadioItem(IdTurboRate5, "6 Hz (5 Frames)");
    emu_menu->AppendSubMenu(rapid_sub, "&Rapid-Fire / Auto-Tap Speed");
    emu_menu->AppendSeparator();
    auto* cart_sub = new wxMenu;
    cart_sub->Append(IdNextDiskSide, "Switch Next FDS Disk Side\tF6");
    cart_sub->Append(IdEjectInsertDisk, "Eject / Insert FDS Disk");
    cart_sub->AppendSeparator();
    cart_sub->Append(IdSetDipSwitches, "Configure Cartridge / VS DIP Switches...");
    cart_sub->Append(IdScanBarcode, "Scan Datach Barcode...");
    cart_sub->Append(IdInsertSubcart, "Insert Sunsoft-4 Option Cartridge...");
    cart_sub->Append(IdToolPeripheralsHub, "Cartridge && Expansion Peripherals Hub...");
    cart_sub->AppendCheckItem(IdToggleKeyboardPass, "Keyboard Passthrough Mode (Family BASIC / PEC-586)");
    cart_sub->AppendSeparator();
    static constexpr const char* kPortNames[]{
        "Standard NES Joypad", "Four Score (4-Player)", "Zapper Light Gun",
        "Arkanoid Vaus Paddle", "Power Pad Mat", "SNES Joypad", "SNES Mouse",
        "None (Unplugged)", "Virtual Boy Pad"
    };
    auto* p1_sub = new wxMenu;
    auto* p2_sub = new wxMenu;
    for (int i = 0; i < 9; ++i) {
        p1_sub->AppendRadioItem(IdPort1Base + i, kPortNames[i]);
        p2_sub->AppendRadioItem(IdPort2Base + i, kPortNames[i]);
    }
    static constexpr const char* kFcExpNames[]{
        "None", "Hori 4-Players Adapter", "Family BASIC Keyboard",
        "Famicom Arkanoid Vaus", "Family Trainer Mat", "Famicom Zapper",
        "Konami Exciting Boxing", "Subor Mouse"
    };
    auto* exp_sub = new wxMenu;
    for (int i = 0; i < 8; ++i) exp_sub->AppendRadioItem(IdFcExpBase + i, kFcExpNames[i]);

    static constexpr const char* kSnesPortNames[]{
        "None (Unplugged)", "SNES Joypad", "SNES Mouse", "Super Scope (Port 2)"
    };
    auto* sp1_sub = new wxMenu;
    auto* sp2_sub = new wxMenu;
    for (int i = 0; i < 4; ++i) {
        sp1_sub->AppendRadioItem(IdSnesPort1Base + i, kSnesPortNames[i]);
        sp2_sub->AppendRadioItem(IdSnesPort2Base + i, kSnesPortNames[i]);
    }
    cart_sub->AppendSubMenu(p1_sub, "NES Port &1");
    cart_sub->AppendSubMenu(p2_sub, "NES Port &2");
    cart_sub->AppendSubMenu(exp_sub, "Famicom &Expansion Port");
    cart_sub->AppendSubMenu(sp1_sub, "SNES Port 1");
    cart_sub->AppendSubMenu(sp2_sub, "SNES Port 2");
    emu_menu->AppendSubMenu(cart_sub, "&Peripherals && Disk System");
    emu_menu->AppendSeparator();
    emu_menu->AppendCheckItem(IdAutoResumeToggle, "Auto-Save && Resume Session State");
    emu_menu->Append(IdOptEmulation, "&Emulation && Hardware Quirks...");
    emu_menu->Append(IdOptInput, "&Controller Bindings...");
    emu_menu->Append(IdOptShortcuts, "Keyboard &Shortcuts...");

    auto* video_menu = new wxMenu;
    video_menu->AppendCheckItem(IdFullScreen, "&Fullscreen\tF11");
    video_menu->AppendSeparator();
    auto* aspect_sub = new wxMenu;
    aspect_sub->AppendRadioItem(IdAspectBase + 0, "8:7 NTSC PAR");
    aspect_sub->AppendRadioItem(IdAspectBase + 1, "4:3 CRT TV");
    aspect_sub->AppendRadioItem(IdAspectBase + 2, "1:1 Square Pixels");
    aspect_sub->AppendRadioItem(IdAspectBase + 3, "Stretch to Window");
    video_menu->AppendSubMenu(aspect_sub, "&Aspect Ratio");

    auto* scale_sub = new wxMenu;
    scale_sub->AppendRadioItem(IdScaleBase + 0, "Fit Window (Auto)");
    for (int s = 1; s <= 6; ++s)
        scale_sub->AppendRadioItem(IdScaleBase + s, wxString::Format("%dx Native", s));
    video_menu->AppendSubMenu(scale_sub, "&Maximum Scale");

    video_menu->AppendCheckItem(IdQuickInteger, "&Integer Pixel Scaling");
    video_menu->AppendCheckItem(IdQuickSmooth, "&Bilinear Smooth Filter");
    video_menu->AppendCheckItem(IdQuickCrop, "&Crop Overscan (8px)");
    video_menu->AppendSeparator();
    video_menu->AppendCheckItem(IdQuickBgLayer, "Show &Background Layer");
    video_menu->AppendCheckItem(IdQuickSprLayer, "Show &Sprite Layer");
    video_menu->AppendCheckItem(IdQuickHud, "Show On-Screen &Telemetry HUD");
    auto* inp_ov_sub = new wxMenu;
    inp_ov_sub->AppendRadioItem(IdInputOverlayOff, "Off");
    inp_ov_sub->AppendRadioItem(IdInputOverlayP1, "Port 1 Controller");
    inp_ov_sub->AppendRadioItem(IdInputOverlayP1P2, "Port 1 && Port 2 Controllers");
    video_menu->AppendSubMenu(inp_ov_sub, "Controller &Input Overlay");
    video_menu->AppendSeparator();
    video_menu->Append(IdOptRender, "&Video Settings...");

    auto* audio_menu = new wxMenu;
    audio_menu->AppendCheckItem(IdQuickMute, "&Mute Audio\tCtrl+M");
    auto* vol_sub = new wxMenu;
    vol_sub->Append(IdVol25, "25% Volume");
    vol_sub->Append(IdVol50, "50% Volume");
    vol_sub->Append(IdVol75, "75% Volume");
    vol_sub->Append(IdVol100, "100% Volume");
    audio_menu->AppendSubMenu(vol_sub, "Quick &Volume");
    auto* ch_sub = new wxMenu;
    static constexpr const char* kNesChLabels[]{"Pulse 1", "Pulse 2", "Triangle", "Noise", "DMC"};
    for (int i = 0; i < 5; ++i) ch_sub->AppendCheckItem(IdNesChBase + i, kNesChLabels[i]);
    audio_menu->AppendSubMenu(ch_sub, "NES APU &Channels");
    audio_menu->AppendSeparator();
    audio_menu->Append(IdOptAudio, "&Audio && Mixer Settings...");

    auto* view_menu = new wxMenu;
    view_menu->AppendCheckItem(IdShowToolbar, "Show &Toolbar\tCtrl+T");
    view_menu->AppendCheckItem(IdHideToolbarInGame, "Auto-Hide Toolbar &In-Game");
    view_menu->AppendCheckItem(IdShowStatusBar, "Show &Status Bar");
    view_menu->AppendSeparator();
    view_menu->AppendRadioItem(IdViewList, "Library: &Table View");
    view_menu->AppendRadioItem(IdViewGrid, "Library: &Cover Grid View");
    view_menu->AppendCheckItem(IdShowRomSidebar, "Library: Show Cartridge &Inspector Sidebar");
    view_menu->AppendSeparator();
    auto* theme_sub = new wxMenu;
    theme_sub->AppendRadioItem(IdThemeSystem, "&System Default");
    theme_sub->AppendRadioItem(IdThemeLight, "&Light Appearance");
    theme_sub->AppendRadioItem(IdThemeDark, "&Dark Appearance");
    view_menu->AppendSubMenu(theme_sub, "&Appearance (GTK / OS Theme)");
    view_menu->AppendSeparator();
    view_menu->Append(IdOptInterface, "&Interface && Theme Settings...");
    view_menu->Append(IdOptLibrary, "&Library Settings...");
    view_menu->Append(IdOptDirectories, "ROM &Directories && BIOS...");

    auto* tools_menu = new wxMenu;
    tools_menu->Append(IdToolCpuDebugger, "&CPU Debugger && Stack...\tF9");
    tools_menu->Append(IdToolMemoryViewer, "&Memory Inspector && Watches...\tF10");
    tools_menu->Append(IdToolPpuViewer, "&PPU Tilemaps / Sprites / Palettes...");
    tools_menu->Append(IdToolApuViewer, "&APU Oscilloscope && Mixer...");
    tools_menu->AppendSeparator();
    tools_menu->Append(IdToolCheats, "&Cheats && ROM Notes...\tCtrl+G");
    tools_menu->Append(IdToolMods, "ROM &Patches / Mods (IPS/BPS/UPS)...");
    tools_menu->Append(IdToolTasPlayer, "&TAS Movie Player (.fm2 / .bk2)...");
    tools_menu->Append(IdToolPeripheralsHub, "Cartridge && Expansion &Peripherals Hub...");
    tools_menu->Append(IdToolExtractor, "&Decompiler && Asset Extractor...");
    tools_menu->AppendSeparator();
    tools_menu->Append(IdArrangeStudio, "&Arrange Studio Windows Around Emulator\tCtrl+Shift+A");
    tools_menu->Append(IdHideStudioWindows, "&Hide All Studio Windows");

    auto* help_menu = new wxMenu;
    help_menu->Append(wxID_ABOUT, "&About Nespole");

    menu_bar_->Append(file_menu, "&File");
    menu_bar_->Append(emu_menu, "&Emulation");
    menu_bar_->Append(video_menu, "&Video");
    menu_bar_->Append(audio_menu, "&Audio");
    menu_bar_->Append(view_menu, "&View");
    menu_bar_->Append(tools_menu, "&Tools");
    menu_bar_->Append(help_menu, "&Help");
    SetMenuBar(menu_bar_);

    Bind(wxEVT_MENU, [this](wxCommandEvent&) { prompt_open_rom(); }, IdOpenRom);
    Bind(wxEVT_MENU, [this](wxCommandEvent&) { prompt_add_folder(); }, IdAddFolder);
    Bind(wxEVT_MENU, [this](wxCommandEvent&) {
        if (system_) save_state_slot(settings_.state_slot);
        else scan_library();
    }, IdRefreshLibrary);
    Bind(wxEVT_MENU, [this](wxCommandEvent&) { save_screenshot_dialog(); }, IdSaveScreenshot);
    Bind(wxEVT_MENU, [this](wxCommandEvent&) { close_to_gallery(); }, IdCloseToGallery);
    Bind(wxEVT_MENU, [this](wxCommandEvent&) { Close(); }, wxID_EXIT);

    Bind(wxEVT_MENU, [this](wxCommandEvent&) { toggle_pause(); }, IdPause);
    Bind(wxEVT_MENU, [this](wxCommandEvent&) { reset_or_power(false); }, IdSoftReset);
    Bind(wxEVT_MENU, [this](wxCommandEvent&) { reset_or_power(true); }, IdHardPower);
    Bind(wxEVT_MENU, [this](wxCommandEvent&) { save_state_slot(settings_.state_slot); }, IdSaveStateSlot);
    Bind(wxEVT_MENU, [this](wxCommandEvent&) { load_state_slot(settings_.state_slot); }, IdLoadStateSlot);
    Bind(wxEVT_MENU, [this](wxCommandEvent&) { undo_last_state(); }, IdUndoState);
    Bind(wxEVT_MENU, [this](wxCommandEvent&) {
        if (!system_) return;
        wxFileDialog dlg(this, "Save State File", wxEmptyString, wx_utf8(current_title_ + ".nsp"),
                         "Nespole Save State (*.nsp)|*.nsp", wxFD_SAVE | wxFD_OVERWRITE_PROMPT);
        if (dlg.ShowModal() == wxID_OK) save_state_to_file(path_from_wx(dlg.GetPath()));
    }, IdSaveStateFile);
    Bind(wxEVT_MENU, [this](wxCommandEvent&) {
        if (!system_) return;
        wxFileDialog dlg(this, "Load State File", wxEmptyString, wxEmptyString,
                         "Nespole Save State (*.nsp)|*.nsp", wxFD_OPEN | wxFD_FILE_MUST_EXIST);
        if (dlg.ShowModal() == wxID_OK) load_state_from_file(path_from_wx(dlg.GetPath()));
    }, IdLoadStateFile);

    for (int i = 0; i < 9; ++i) {
        Bind(wxEVT_MENU, [this, slot = i + 1](wxCommandEvent&) {
            settings_.state_slot = slot;
            settings_.save(settings_file_);
            sync_menu_checks();
            show_toast("Selected state slot " + std::to_string(slot));
        }, IdSlotBase + i);
    }
    for (int i = 0; i < 12; ++i) {
        Bind(wxEVT_MENU, [this, i](wxCommandEvent&) {
            if (static_cast<std::size_t>(i) < settings_.recent.size())
                open_rom(settings_.recent[static_cast<std::size_t>(i)]);
        }, IdRecentBase + i);
    }

    const auto bind_model = [this](int id, int mode) {
        Bind(wxEVT_MENU, [this, mode](wxCommandEvent&) {
            settings_.nes_console_model = mode;
            settings_.famicom_mode = mode == 2;
            on_settings_changed(false);
            if (system_ && !system_->is_snes()) open_rom(current_rom_path_);
        }, id);
    };
    bind_model(IdModelAuto, 0);
    bind_model(IdModelNes, 1);
    bind_model(IdModelFamicom, 2);
    bind_model(IdModelPal, 3);
    bind_model(IdModelDendy, 4);

    Bind(wxEVT_MENU, [this](wxCommandEvent&) { settings_.speed_percent = 50; on_settings_changed(false); }, IdSpeed50);
    Bind(wxEVT_MENU, [this](wxCommandEvent&) { settings_.speed_percent = 100; on_settings_changed(false); }, IdSpeed100);
    Bind(wxEVT_MENU, [this](wxCommandEvent&) { settings_.speed_percent = 150; on_settings_changed(false); }, IdSpeed150);
    Bind(wxEVT_MENU, [this](wxCommandEvent&) { settings_.speed_percent = 200; on_settings_changed(false); }, IdSpeed200);
    Bind(wxEVT_MENU, [this](wxCommandEvent&) { settings_.turbo_fire_frames = 1; on_settings_changed(false); }, IdTurboRate1);
    Bind(wxEVT_MENU, [this](wxCommandEvent&) { settings_.turbo_fire_frames = 2; on_settings_changed(false); }, IdTurboRate2);
    Bind(wxEVT_MENU, [this](wxCommandEvent&) { settings_.turbo_fire_frames = 3; on_settings_changed(false); }, IdTurboRate3);
    Bind(wxEVT_MENU, [this](wxCommandEvent&) { settings_.turbo_fire_frames = 5; on_settings_changed(false); }, IdTurboRate5);

    Bind(wxEVT_MENU, [this](wxCommandEvent&) { cycle_fds_disk_side(); }, IdNextDiskSide);
    Bind(wxEVT_MENU, [this](wxCommandEvent&) { toggle_fds_disk_eject(); }, IdEjectInsertDisk);
    Bind(wxEVT_MENU, [this](wxCommandEvent&) { prompt_dip_switches(); }, IdSetDipSwitches);
    Bind(wxEVT_MENU, [this](wxCommandEvent&) { prompt_barcode(); }, IdScanBarcode);
    Bind(wxEVT_MENU, [this](wxCommandEvent&) { prompt_subcartridge(); }, IdInsertSubcart);
    Bind(wxEVT_MENU, [this](wxCommandEvent& e) {
        keyboard_passthrough_ = e.IsChecked();
        sync_menu_checks();
    }, IdToggleKeyboardPass);
    Bind(wxEVT_MENU, [this](wxCommandEvent&) {
        ensure_tool_windows();
        periph_win_->refresh_view();
        periph_win_->Show();
        periph_win_->Raise();
    }, IdToolPeripheralsHub);
    for (int i = 0; i < 9; ++i) {
        Bind(wxEVT_MENU, [this, i](wxCommandEvent&) {
            settings_.nes_port_device[0] = i;
            if (i == 1) settings_.nes_port_device[1] = 1;
            else if (settings_.nes_port_device[1] == 1) settings_.nes_port_device[1] = 0;
            on_settings_changed(false);
        }, IdPort1Base + i);
        Bind(wxEVT_MENU, [this, i](wxCommandEvent&) {
            settings_.nes_port_device[1] = i;
            if (i == 1) settings_.nes_port_device[0] = 1;
            else if (settings_.nes_port_device[0] == 1) settings_.nes_port_device[0] = 0;
            on_settings_changed(false);
        }, IdPort2Base + i);
    }
    for (int i = 0; i < 8; ++i) {
        Bind(wxEVT_MENU, [this, i](wxCommandEvent&) {
            settings_.famicom_expansion = i;
            on_settings_changed(false);
        }, IdFcExpBase + i);
    }
    for (int i = 0; i < 4; ++i) {
        Bind(wxEVT_MENU, [this, i](wxCommandEvent&) {
            settings_.snes_port_device[0] = i;
            on_settings_changed(false);
        }, IdSnesPort1Base + i);
        Bind(wxEVT_MENU, [this, i](wxCommandEvent&) {
            settings_.snes_port_device[1] = i;
            on_settings_changed(false);
        }, IdSnesPort2Base + i);
    }

    // Options -> SettingsWindow shortcuts
    Bind(wxEVT_MENU, [this](wxCommandEvent&) { open_settings(SettingsCategory::Render); }, IdOptRender);
    Bind(wxEVT_MENU, [this](wxCommandEvent&) { open_settings(SettingsCategory::Input); }, IdOptInput);
    Bind(wxEVT_MENU, [this](wxCommandEvent&) { open_settings(SettingsCategory::Shortcuts); }, IdOptShortcuts);
    Bind(wxEVT_MENU, [this](wxCommandEvent&) { open_settings(SettingsCategory::Audio); }, IdOptAudio);
    Bind(wxEVT_MENU, [this](wxCommandEvent&) { open_settings(SettingsCategory::Emulation); }, IdOptEmulation);
    Bind(wxEVT_MENU, [this](wxCommandEvent&) { open_settings(SettingsCategory::Directories); }, IdOptDirectories);
    Bind(wxEVT_MENU, [this](wxCommandEvent&) { open_settings(SettingsCategory::Interface); }, IdOptInterface);
    Bind(wxEVT_MENU, [this](wxCommandEvent&) { open_settings(SettingsCategory::Library); }, IdOptLibrary);

    Bind(wxEVT_MENU, [this](wxCommandEvent&) {
        const bool next_fs = !IsFullScreen();
        ShowFullScreen(next_fs, wxFULLSCREEN_NOBORDER | wxFULLSCREEN_NOCAPTION);
        update_toolbar_visibility();
        sync_menu_checks();
    }, IdFullScreen);
    Bind(wxEVT_MENU, [this](wxCommandEvent& e) {
        settings_.auto_resume_state = e.IsChecked();
        on_settings_changed(false);
    }, IdAutoResumeToggle);
    for (int a = 0; a < 4; ++a) {
        Bind(wxEVT_MENU, [this, a](wxCommandEvent&) {
            settings_.aspect_mode = a;
            settings_.aspect_ratio = (a == 0);
            on_settings_changed(false);
        }, IdAspectBase + a);
    }
    for (int s = 0; s <= 6; ++s) {
        Bind(wxEVT_MENU, [this, s](wxCommandEvent&) {
            settings_.window_scale = s;
            on_settings_changed(false);
        }, IdScaleBase + s);
    }
    Bind(wxEVT_MENU, [this](wxCommandEvent& e) { settings_.integer_scale = e.IsChecked(); on_settings_changed(false); }, IdQuickInteger);
    Bind(wxEVT_MENU, [this](wxCommandEvent& e) {
        settings_.crop_overscan = e.IsChecked();
        settings_.overscan_v = e.IsChecked() ? 8 : 0;
        update_framebuffer_bitmap();
        on_settings_changed(false);
    }, IdQuickCrop);
    Bind(wxEVT_MENU, [this](wxCommandEvent& e) { settings_.smooth_filter = e.IsChecked(); on_settings_changed(false); }, IdQuickSmooth);
    Bind(wxEVT_MENU, [this](wxCommandEvent& e) { settings_.show_background = e.IsChecked(); on_settings_changed(false); }, IdQuickBgLayer);
    Bind(wxEVT_MENU, [this](wxCommandEvent& e) { settings_.show_sprites = e.IsChecked(); on_settings_changed(false); }, IdQuickSprLayer);
    Bind(wxEVT_MENU, [this](wxCommandEvent& e) { settings_.show_hud = e.IsChecked(); on_settings_changed(false); }, IdQuickHud);
    Bind(wxEVT_MENU, [this](wxCommandEvent&) { settings_.input_overlay_mode = 0; on_settings_changed(false); }, IdInputOverlayOff);
    Bind(wxEVT_MENU, [this](wxCommandEvent&) { settings_.input_overlay_mode = 1; on_settings_changed(false); }, IdInputOverlayP1);
    Bind(wxEVT_MENU, [this](wxCommandEvent&) { settings_.input_overlay_mode = 2; on_settings_changed(false); }, IdInputOverlayP1P2);
    Bind(wxEVT_MENU, [this](wxCommandEvent& e) { settings_.mute = e.IsChecked(); on_settings_changed(false); }, IdQuickMute);
    Bind(wxEVT_MENU, [this](wxCommandEvent&) { settings_.volume = 0.25; settings_.mute = false; on_settings_changed(false); }, IdVol25);
    Bind(wxEVT_MENU, [this](wxCommandEvent&) { settings_.volume = 0.50; settings_.mute = false; on_settings_changed(false); }, IdVol50);
    Bind(wxEVT_MENU, [this](wxCommandEvent&) { settings_.volume = 0.75; settings_.mute = false; on_settings_changed(false); }, IdVol75);
    Bind(wxEVT_MENU, [this](wxCommandEvent&) { settings_.volume = 1.00; settings_.mute = false; on_settings_changed(false); }, IdVol100);
    for (int c = 0; c < 5; ++c) {
        Bind(wxEVT_MENU, [this, c](wxCommandEvent& e) {
            const auto bit = static_cast<std::uint8_t>(1u << c);
            if (e.IsChecked()) settings_.nes_channel_mute &= ~bit;
            else settings_.nes_channel_mute |= bit;
            on_settings_changed(false);
        }, IdNesChBase + c);
    }
    Bind(wxEVT_MENU, [this](wxCommandEvent& e) {
        settings_.show_toolbar = e.IsChecked();
        on_settings_changed(false);
    }, IdShowToolbar);
    Bind(wxEVT_MENU, [this](wxCommandEvent& e) {
        settings_.hide_toolbar_in_game = e.IsChecked();
        on_settings_changed(false);
    }, IdHideToolbarInGame);
    Bind(wxEVT_MENU, [this](wxCommandEvent& e) {
        settings_.show_statusbar = e.IsChecked();
        on_settings_changed(false);
    }, IdShowStatusBar);
    Bind(wxEVT_MENU, [this](wxCommandEvent& e) {
        settings_.show_rom_sidebar = e.IsChecked();
        on_settings_changed(false);
    }, IdShowRomSidebar);
    Bind(wxEVT_MENU, [this](wxCommandEvent&) { settings_.gallery_mode = GalleryViewMode::GridCards; on_settings_changed(false); }, IdViewGrid);
    Bind(wxEVT_MENU, [this](wxCommandEvent&) { settings_.gallery_mode = GalleryViewMode::ListView; on_settings_changed(false); }, IdViewList);
    Bind(wxEVT_MENU, [this](wxCommandEvent&) { settings_.theme_mode = 0; apply_theme(); on_settings_changed(false); }, IdThemeSystem);
    Bind(wxEVT_MENU, [this](wxCommandEvent&) { settings_.theme_mode = 1; apply_theme(); on_settings_changed(false); }, IdThemeLight);
    Bind(wxEVT_MENU, [this](wxCommandEvent&) { settings_.theme_mode = 2; apply_theme(); on_settings_changed(false); }, IdThemeDark);

    Bind(wxEVT_MENU, [this](wxCommandEvent&) {
        ensure_tool_windows();
        cpu_debug_win_->refresh_view();
        cpu_debug_win_->Show();
        cpu_debug_win_->Raise();
    }, IdToolCpuDebugger);
    Bind(wxEVT_MENU, [this](wxCommandEvent&) {
        ensure_tool_windows();
        mem_debug_win_->refresh_view();
        mem_debug_win_->Show();
        mem_debug_win_->Raise();
    }, IdToolMemoryViewer);
    Bind(wxEVT_MENU, [this](wxCommandEvent&) {
        ensure_tool_windows();
        ppu_debug_win_->refresh_view();
        ppu_debug_win_->Show();
        ppu_debug_win_->Raise();
    }, IdToolPpuViewer);
    Bind(wxEVT_MENU, [this](wxCommandEvent&) {
        ensure_tool_windows();
        apu_debug_win_->refresh_view();
        apu_debug_win_->Show();
        apu_debug_win_->Raise();
    }, IdToolApuViewer);
    Bind(wxEVT_MENU, [this](wxCommandEvent&) {
        ensure_tool_windows();
        if (system_) {
            cheats_win_->open_for_rom(base_rom_id_, current_title_, current_rom_path_, system_->is_snes());
        } else if (!gallery_panel_->games().empty()) {
            const auto& g = gallery_panel_->games().front();
            cheats_win_->open_for_rom(g.rom_id, g.title, g.path, g.cover_system == gui::CoverSystem::Snes);
        } else {
            wxMessageBox("Open a cartridge or add a ROM folder first to manage per-ROM cheats.",
                         "Cheats & Registry", wxOK | wxICON_INFORMATION, this);
        }
    }, IdToolCheats);
    Bind(wxEVT_MENU, [this](wxCommandEvent&) {
        ensure_tool_windows();
        if (system_) {
            mods_win_->open_for_rom(base_rom_id_, current_title_, current_rom_path_);
        } else if (!gallery_panel_->games().empty()) {
            const auto& g = gallery_panel_->games().front();
            mods_win_->open_for_rom(g.rom_id, g.title, g.path);
        } else {
            wxMessageBox("Open a cartridge or add a ROM folder first to manage soft-patches.",
                         "Patches & Mods", wxOK | wxICON_INFORMATION, this);
        }
    }, IdToolMods);
    Bind(wxEVT_MENU, [this](wxCommandEvent&) {
        ensure_tool_windows();
        tas_win_->refresh_view();
        tas_win_->Show();
        tas_win_->Raise();
    }, IdToolTasPlayer);
    Bind(wxEVT_MENU, [this](wxCommandEvent&) {
        ensure_tool_windows();
        extractor_win_->open_with_target();
    }, IdToolExtractor);
    Bind(wxEVT_MENU, [this](wxCommandEvent&) { arrange_studio_windows(); }, IdArrangeStudio);
    Bind(wxEVT_MENU, [this](wxCommandEvent&) {
        if (!settings_win_) return;
        for (wxFrame* w : {static_cast<wxFrame*>(cpu_debug_win_), static_cast<wxFrame*>(mem_debug_win_),
                           static_cast<wxFrame*>(ppu_debug_win_), static_cast<wxFrame*>(apu_debug_win_),
                           static_cast<wxFrame*>(cheats_win_), static_cast<wxFrame*>(mods_win_),
                           static_cast<wxFrame*>(tas_win_), static_cast<wxFrame*>(extractor_win_)}) {
            if (w && w->IsShown()) w->Hide();
        }
    }, IdHideStudioWindows);

    Bind(wxEVT_MENU, [this](wxCommandEvent&) {
        wxString update_line = "Up to date.";
        if (update_check_) {
            if (const auto& latest = update_check_->latest()) {
                update_line = "Update available on GitHub Releases: v" + wx_utf8(*latest);
            }
        }
        const wxString about = wxString("Nespole ") + NESPOLE_VERSION +
            "\nNES, Famicom, FDS, and SNES emulator.\n\n" +
            update_line + "\n\n"
            "Default Controls:\n"
            "  NES: X=A, Z=B, Shift=Select, Enter=Start, Arrows=D-Pad\n"
            "  SNES: X=A, Z=B, S=X, A=Y, Q/W=L/R\n"
            "  Tab=Fast-Forward, Esc=Pause, F5/F7=Quick Save/Load State, Ctrl+W=Back to Gallery";
        wxMessageBox(about, "About Nespole", wxOK | wxICON_INFORMATION, this);
    }, wxID_ABOUT);

    wxAcceleratorEntry accels[]{
        {wxACCEL_CTRL, 'O', IdOpenRom},
        {wxACCEL_CTRL, 'W', IdCloseToGallery},
        {wxACCEL_CTRL, 'R', IdSoftReset},
        {wxACCEL_CTRL | wxACCEL_SHIFT, 'R', IdHardPower},
        {wxACCEL_CTRL, 'Z', IdUndoState},
        {wxACCEL_CTRL, 'M', IdQuickMute},
        {wxACCEL_CTRL, 'T', IdShowToolbar},
        {wxACCEL_CTRL, 'G', IdToolCheats},
        {wxACCEL_CTRL, ',', IdOptRender},
        {wxACCEL_CTRL | wxACCEL_SHIFT, 'A', IdArrangeStudio},
        {wxACCEL_NORMAL, WXK_F9, IdToolCpuDebugger},
        {wxACCEL_NORMAL, WXK_F10, IdToolMemoryViewer},
        {wxACCEL_NORMAL, WXK_F11, IdFullScreen},
        {wxACCEL_NORMAL, WXK_F12, IdSaveScreenshot},
    };
    SetAcceleratorTable(wxAcceleratorTable(static_cast<int>(std::size(accels)), accels));
}

void MainFrame::create_toolbar() {
    if (tool_bar_) {
        SetToolBar(nullptr);
        tool_bar_->Destroy();
        tool_bar_ = nullptr;
    }
    long tb_flags = wxTB_HORIZONTAL | wxTB_FLAT;
    if (settings_.toolbar_style == 0) tb_flags |= wxTB_TEXT;
    else if (settings_.toolbar_style == 2) tb_flags |= wxTB_TEXT | wxTB_NOICONS;
    cached_toolbar_style_ = settings_.toolbar_style;

    tool_bar_ = CreateToolBar(tb_flags);
    const auto ic = [](icons::Id id) { return icons::toolbar_bitmap(id); };

    tool_bar_->AddTool(IdOpenRom, "Open", ic(icons::Id::Open), "Open Cartridge, Disk, or NSF (Ctrl+O)");
    tool_bar_->AddTool(IdAddFolder, "Add Folder", ic(icons::Id::AddFolder), "Add ROM Library Directory");
    tool_bar_->AddTool(IdCloseToGallery, "Library", ic(icons::Id::Library), "Close Game and Return to Library (Ctrl+W)");
    tool_bar_->AddSeparator();
    tool_bar_->AddCheckTool(IdPause, "Pause", ic(icons::Id::Pause), wxNullBitmap, "Pause / Resume Emulation (Esc)");
    tool_bar_->AddTool(IdSoftReset, "Reset", ic(icons::Id::Reset), "Soft Reset Console (Ctrl+R)");
    tool_bar_->AddTool(IdSaveStateSlot, "Save", ic(icons::Id::SaveState), "Save State to Active Slot (Shift+F5)");
    tool_bar_->AddTool(IdLoadStateSlot, "Load", ic(icons::Id::LoadState), "Load State from Active Slot (F7)");
    tool_bar_->AddTool(IdSaveScreenshot, "Shot", ic(icons::Id::Screenshot), "Save PNG Screenshot (F12)");
    tool_bar_->AddSeparator();
    tool_bar_->AddTool(IdToolCpuDebugger, "CPU", ic(icons::Id::Cpu), "CPU Debugger, Stack & Disassembler (F9)");
    tool_bar_->AddTool(IdToolMemoryViewer, "Memory", ic(icons::Id::Memory), "Memory Hex Inspector & Watches (F10)");
    tool_bar_->AddTool(IdToolPpuViewer, "PPU", ic(icons::Id::Ppu), "PPU Tilemaps, Sprites & Palettes");
    tool_bar_->AddTool(IdToolApuViewer, "APU", ic(icons::Id::Apu), "APU Oscilloscope & Channel Mixer");
    tool_bar_->AddTool(IdToolCheats, "Cheats", ic(icons::Id::Cheats), "Cheats & ROM Notes (Ctrl+G)");
    tool_bar_->AddSeparator();
    tool_bar_->AddTool(IdOptRender, "Settings", ic(icons::Id::Settings), "Preferences (Ctrl+,)");
    tool_bar_->Realize();
    update_toolbar_visibility();
}

void MainFrame::rebuild_toolbar_icons() {
    if (!tool_bar_) return;
    const auto set_ic = [&](int id, icons::Id glyph) {
        tool_bar_->SetToolNormalBitmap(id, icons::toolbar_bitmap(glyph));
    };
    set_ic(IdOpenRom, icons::Id::Open);
    set_ic(IdAddFolder, icons::Id::AddFolder);
    set_ic(IdCloseToGallery, icons::Id::Library);
    set_ic(IdPause, paused_ ? icons::Id::Play : icons::Id::Pause);
    set_ic(IdSoftReset, icons::Id::Reset);
    set_ic(IdSaveStateSlot, icons::Id::SaveState);
    set_ic(IdLoadStateSlot, icons::Id::LoadState);
    set_ic(IdSaveScreenshot, icons::Id::Screenshot);
    set_ic(IdToolCpuDebugger, icons::Id::Cpu);
    set_ic(IdToolMemoryViewer, icons::Id::Memory);
    set_ic(IdToolPpuViewer, icons::Id::Ppu);
    set_ic(IdToolApuViewer, icons::Id::Apu);
    set_ic(IdToolCheats, icons::Id::Cheats);
    set_ic(IdOptRender, icons::Id::Settings);
    tool_bar_->Realize();
}

void MainFrame::update_toolbar_visibility() {
    if (!tool_bar_) return;
    const bool visible = !IsFullScreen() && settings_.show_toolbar &&
                         !(system_ != nullptr && settings_.hide_toolbar_in_game);
    if (tool_bar_->IsShown() != visible) {
        tool_bar_->Show(visible);
        Layout();
        SendSizeEvent();
    }
}

void MainFrame::apply_theme() {
    apply_native_os_theme(settings_.theme_mode, settings_.custom_gtk_theme, this);
    if (settings_win_) {
        for (wxFrame* w : {static_cast<wxFrame*>(settings_win_), static_cast<wxFrame*>(cpu_debug_win_),
                           static_cast<wxFrame*>(mem_debug_win_), static_cast<wxFrame*>(ppu_debug_win_),
                           static_cast<wxFrame*>(apu_debug_win_), static_cast<wxFrame*>(cheats_win_),
                           static_cast<wxFrame*>(mods_win_), static_cast<wxFrame*>(tas_win_),
                           static_cast<wxFrame*>(extractor_win_)}) {
            if (w) {
                apply_native_os_theme(settings_.theme_mode, settings_.custom_gtk_theme, w);
                w->Refresh();
            }
        }
    }
    if (cached_toolbar_style_ != settings_.toolbar_style) {
        create_toolbar();
    } else {
        rebuild_toolbar_icons();
    }
    if (gallery_panel_) gallery_panel_->Refresh();
    Refresh();
}

void MainFrame::arrange_studio_windows() {
    ensure_tool_windows();
    wxDisplay disp(wxDisplay::GetFromWindow(this));
    const wxRect area = disp.IsOk() ? disp.GetClientArea() : wxRect(0, 0, 1920, 1080);

    const int left_w = std::min(760, area.width * 42 / 100);
    const int right_w = area.width - left_w;
    const int half_h = area.height / 2;

    SetPosition({area.x, area.y});
    SetSize({left_w, half_h + 40});

    cpu_debug_win_->SetPosition({area.x + left_w, area.y});
    cpu_debug_win_->SetSize({right_w / 2, half_h});
    cpu_debug_win_->refresh_view();
    cpu_debug_win_->Show();

    ppu_debug_win_->SetPosition({area.x + left_w + right_w / 2, area.y});
    ppu_debug_win_->SetSize({right_w - right_w / 2, half_h});
    ppu_debug_win_->refresh_view();
    ppu_debug_win_->Show();

    mem_debug_win_->SetPosition({area.x + left_w, area.y + half_h});
    mem_debug_win_->SetSize({right_w / 2, area.height - half_h});
    mem_debug_win_->refresh_view();
    mem_debug_win_->Show();

    apu_debug_win_->SetPosition({area.x + left_w + right_w / 2, area.y + half_h});
    apu_debug_win_->SetSize({right_w - right_w / 2, area.height - half_h});
    apu_debug_win_->refresh_view();
    apu_debug_win_->Show();
}

void MainFrame::open_settings(SettingsCategory cat) {
    ensure_tool_windows();
    settings_win_->open_category(cat);
}

void MainFrame::sync_port_devices_to_system() {
    if (!system_) return;
    if (auto* n = dynamic_cast<nes::Nes*>(system_.get())) {
        const auto ct0 = static_cast<nes::ControllerType>(std::clamp(settings_.nes_port_device[0], 0, 8));
        const auto ct1 = static_cast<nes::ControllerType>(std::clamp(settings_.nes_port_device[1], 0, 8));
        n->controllers().set_port_type(0, ct0);
        if (ct0 != nes::ControllerType::FourScore)
            n->controllers().set_port_type(1, ct1);
        n->controllers().set_expansion(static_cast<nes::ExpansionDevice>(std::clamp(settings_.famicom_expansion, 0, 7)));
    } else if (auto* s = dynamic_cast<snes::Snes*>(system_.get())) {
        s->set_port_device(0, static_cast<snes::SnesPortDevice>(std::clamp(settings_.snes_port_device[0], 0, 3)));
        s->set_port_device(1, static_cast<snes::SnesPortDevice>(std::clamp(settings_.snes_port_device[1], 0, 3)));
    }
}

void MainFrame::on_settings_changed(bool rescan_library) {
    settings_.save(settings_file_);
    sync_port_devices_to_system();
    apply_theme();
    cover_loader_.set_online(settings_.online_covers);
    if (GetStatusBar()) GetStatusBar()->Show(settings_.show_statusbar);
    update_toolbar_visibility();
    gallery_panel_->set_view_mode(settings_.gallery_mode);
    gallery_panel_->set_inspector_visible(settings_.show_rom_sidebar);
    gallery_panel_->set_badge_options({
        settings_.grid_badge_console,
        settings_.grid_badge_region,
        settings_.grid_badge_mapper
    });
    gallery_panel_->set_card_zoom(settings_.card_zoom);
    if (rescan_library) scan_library();
    if (settings_win_ && settings_win_->IsShown()) settings_win_->refresh_from_settings();
    sync_menu_checks();
    frame_dirty_ = true;
    gameplay_canvas_->Refresh(false);
    SendSizeEvent();
}

void MainFrame::sync_menu_checks() {
    if (!menu_bar_) return;
    const bool loaded = system_ != nullptr;

    menu_bar_->Enable(IdCloseToGallery, loaded);
    menu_bar_->Enable(IdSaveScreenshot, loaded);
    menu_bar_->Enable(IdPause, loaded);
    menu_bar_->Enable(IdSoftReset, loaded);
    menu_bar_->Enable(IdHardPower, loaded);
    menu_bar_->Enable(IdSaveStateSlot, loaded && !tas_playback_);
    menu_bar_->Enable(IdLoadStateSlot, loaded && !tas_playback_);
    menu_bar_->Enable(IdUndoState, loaded && state_undo_.has_value() && !tas_playback_);
    menu_bar_->Enable(IdSaveStateFile, loaded);
    menu_bar_->Enable(IdLoadStateFile, loaded && !tas_playback_);
    menu_bar_->Enable(IdNextDiskSide, loaded && system_->is_fds());
    menu_bar_->Enable(IdEjectInsertDisk, loaded && system_->is_fds());
    menu_bar_->Enable(IdSetDipSwitches, loaded && system_->dip_count() > 0);

    menu_bar_->Check(IdPause, paused_);
    menu_bar_->Check(IdModelAuto, settings_.nes_console_model == 0);
    menu_bar_->Check(IdModelNes, settings_.nes_console_model == 1);
    menu_bar_->Check(IdModelFamicom, settings_.nes_console_model == 2);
    menu_bar_->Check(IdModelPal, settings_.nes_console_model == 3);
    menu_bar_->Check(IdModelDendy, settings_.nes_console_model == 4);
    menu_bar_->Check(IdPort1Base + std::clamp(settings_.nes_port_device[0], 0, 8), true);
    menu_bar_->Check(IdPort2Base + std::clamp(settings_.nes_port_device[1], 0, 8), true);
    menu_bar_->Check(IdFcExpBase + std::clamp(settings_.famicom_expansion, 0, 7), true);
    menu_bar_->Check(IdSnesPort1Base + std::clamp(settings_.snes_port_device[0], 0, 3), true);
    menu_bar_->Check(IdSnesPort2Base + std::clamp(settings_.snes_port_device[1], 0, 3), true);
    menu_bar_->Check(IdToggleKeyboardPass, keyboard_passthrough_);
    menu_bar_->Check(IdSpeed50, settings_.speed_percent == 50);
    menu_bar_->Check(IdSpeed100, settings_.speed_percent == 100);
    menu_bar_->Check(IdSpeed150, settings_.speed_percent == 150);
    menu_bar_->Check(IdSpeed200, settings_.speed_percent == 200);
    menu_bar_->Check(IdTurboRate1, settings_.turbo_fire_frames == 1);
    menu_bar_->Check(IdTurboRate2, settings_.turbo_fire_frames == 2);
    menu_bar_->Check(IdTurboRate3, settings_.turbo_fire_frames == 3);
    menu_bar_->Check(IdTurboRate5, settings_.turbo_fire_frames >= 5);

    menu_bar_->Check(IdFullScreen, IsFullScreen());
    menu_bar_->Check(IdAutoResumeToggle, settings_.auto_resume_state);
    for (int a = 0; a < 4; ++a)
        menu_bar_->Check(IdAspectBase + a, std::clamp(settings_.aspect_mode, 0, 3) == a);
    for (int s = 0; s <= 6; ++s)
        menu_bar_->Check(IdScaleBase + s, std::clamp(settings_.window_scale, 0, 6) == s);
    menu_bar_->Check(IdQuickInteger, settings_.integer_scale);
    menu_bar_->Check(IdQuickCrop, settings_.overscan_v > 0);
    menu_bar_->Check(IdQuickSmooth, settings_.smooth_filter);
    menu_bar_->Check(IdQuickBgLayer, settings_.show_background);
    menu_bar_->Check(IdQuickSprLayer, settings_.show_sprites);
    menu_bar_->Check(IdQuickHud, settings_.show_hud);
    menu_bar_->Check(IdInputOverlayOff, settings_.input_overlay_mode == 0);
    menu_bar_->Check(IdInputOverlayP1, settings_.input_overlay_mode == 1);
    menu_bar_->Check(IdInputOverlayP1P2, settings_.input_overlay_mode == 2);
    menu_bar_->Check(IdQuickMute, settings_.mute);
    for (int c = 0; c < 5; ++c)
        menu_bar_->Check(IdNesChBase + c, (settings_.nes_channel_mute & (1u << c)) == 0);
    menu_bar_->Check(IdShowToolbar, settings_.show_toolbar);
    menu_bar_->Check(IdHideToolbarInGame, settings_.hide_toolbar_in_game);
    menu_bar_->Check(IdShowStatusBar, settings_.show_statusbar);
    menu_bar_->Check(IdShowRomSidebar, settings_.show_rom_sidebar);
    menu_bar_->Check(IdViewGrid, settings_.gallery_mode == GalleryViewMode::GridCards);
    menu_bar_->Check(IdViewList, settings_.gallery_mode == GalleryViewMode::ListView);
    menu_bar_->Check(IdThemeSystem, settings_.theme_mode == 0);
    menu_bar_->Check(IdThemeLight, settings_.theme_mode == 1);
    menu_bar_->Check(IdThemeDark, settings_.theme_mode == 2);

    const int slot = std::clamp(settings_.state_slot, 1, 9);
    menu_bar_->Check(IdSlotBase + slot - 1, true);

    if (tool_bar_) {
        tool_bar_->EnableTool(IdAddFolder, !loaded);
        tool_bar_->EnableTool(IdCloseToGallery, loaded);
        tool_bar_->EnableTool(IdPause, loaded);
        tool_bar_->ToggleTool(IdPause, loaded && paused_);
        tool_bar_->SetToolNormalBitmap(IdPause, icons::toolbar_bitmap(paused_ ? icons::Id::Play : icons::Id::Pause));
        tool_bar_->EnableTool(IdSoftReset, loaded);
        tool_bar_->EnableTool(IdSaveStateSlot, loaded && !tas_playback_);
        tool_bar_->EnableTool(IdLoadStateSlot, loaded && !tas_playback_);
        tool_bar_->EnableTool(IdSaveScreenshot, loaded);
    }
}

void MainFrame::rebuild_recent_menu() {
    while (recent_menu_->GetMenuItemCount() > 0) {
        if (auto* it = recent_menu_->FindItemByPosition(0)) recent_menu_->Destroy(it);
    }
    if (settings_.recent.empty()) {
        auto* empty = recent_menu_->Append(wxID_NONE, "(No recent cartridges)");
        empty->Enable(false);
        return;
    }
    for (std::size_t i = 0; i < settings_.recent.size() && i < 12; ++i) {
        const auto& p = settings_.recent[i];
        recent_menu_->Append(IdRecentBase + static_cast<int>(i),
                             wx_from_path(p.filename()) + "   [" + wx_from_path(p.parent_path()) + "]");
    }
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
                        const auto insp = inspect_rom_image(bytes, canon);
                        g.mapper_label = insp.is_snes ? ("SNES " + insp.mapper_name)
                            : insp.is_fds ? "FDS Disk"
                            : insp.mapper_name.empty() ? "NES Cartridge"
                            : ("Mapper " + std::to_string(insp.mapper_id) + " (" + insp.mapper_name + ")");

                        if (insp.is_snes) {
                            g.console_tag = "SNES";
                            g.mapper_tag = insp.mapper_name;
                        } else if (insp.is_fds) {
                            g.console_tag = "FDS";
                            g.region_tag = "NTSC";
                        } else if (nes::is_nsf_image(bytes)) {
                            g.console_tag = "NSF";
                            std::string nerr;
                            if (const auto nsf = nes::parse_nsf_image(bytes, nerr)) {
                                g.region_tag = (nsf->region_flags & 2) ? "MULTI"
                                             : (nsf->region_flags & 1) ? "PAL" : "NTSC";
                                if (nsf->sound_chips) g.mapper_tag = "EXP";
                            }
                        } else {
                            g.console_tag = (g.cover_system == gui::CoverSystem::Famicom) ? "FC" : "NES";
                            const auto hdr_var = nes::parse_rom_header(bytes);
                            if (const auto* hdr = std::get_if<nes::RomHeader>(&hdr_var)) {
                                if (hdr->console == nes::RomConsole::VsSystem) g.console_tag = "VS";
                                g.mapper_tag = "M" + std::to_string(hdr->mapper);
                                if (hdr->format == nes::RomFormat::Nes2) {
                                    switch (hdr->timing) {
                                    case nes::RomTiming::Ntsc: g.region_tag = "NTSC"; break;
                                    case nes::RomTiming::Pal: g.region_tag = "PAL"; break;
                                    case nes::RomTiming::MultiRegion: g.region_tag = "MULTI"; break;
                                    case nes::RomTiming::Dendy: g.region_tag = "DENDY"; break;
                                    }
                                } else if (bytes.size() >= 10 && (bytes[9] & 1u)) {
                                    g.region_tag = "PAL";
                                }
                            }
                        }
                        if (g.region_tag.empty()) {
                            const auto low_fn = lower_str(g.filename);
                            if (low_fn.find("(e)") != std::string::npos ||
                                low_fn.find("(europe") != std::string::npos ||
                                low_fn.find("(pal)") != std::string::npos ||
                                low_fn.find("(australia") != std::string::npos ||
                                low_fn.find("(germany") != std::string::npos ||
                                low_fn.find("(france") != std::string::npos ||
                                low_fn.find("(spain") != std::string::npos) {
                                g.region_tag = "PAL";
                            } else if (low_fn.find("(dendy") != std::string::npos ||
                                       low_fn.find("(russia") != std::string::npos) {
                                g.region_tag = "DENDY";
                            } else if (low_fn.find("(u)") != std::string::npos ||
                                       low_fn.find("(usa") != std::string::npos ||
                                       low_fn.find("(japan") != std::string::npos ||
                                       low_fn.find("(j)") != std::string::npos ||
                                       low_fn.find("(ntsc)") != std::string::npos ||
                                       low_fn.find("(world") != std::string::npos) {
                                g.region_tag = "NTSC";
                            }
                        }
                        if (const auto* meta = registry_.find(g.rom_id)) {
                            g.favorite = meta->favorite;
                            g.play_seconds = meta->play_seconds;
                            g.last_played = meta->last_played_epoch;
                        }
                        list.push_back(std::move(g));
                    }
                }
            }
            it.increment(ec);
        }
    }

    gallery_panel_->set_games(std::move(list), settings_.gallery_mode, settings_.card_zoom);
    update_status_bar();
}

void MainFrame::switch_to_gameplay_view(bool gameplay) {
    view_stack_->SetSelection(gameplay ? 1 : 0);
    update_toolbar_visibility();
    if (gameplay) gameplay_canvas_->SetFocus();
    Layout();
}

bool MainFrame::configure_fds_bios(System& target, std::string& error) const {
    fs::path bios_path = settings_.fds_bios;
    if (bios_path.empty()) {
        const auto fallback = config_home_ / "disksys.rom";
        std::error_code ec;
        if (fs::is_regular_file(fallback, ec)) bios_path = fallback;
    }
    if (bios_path.empty()) {
        error = "FDS BIOS (disksys.rom, 8 KiB) is not configured. Set it in Options -> Directories & BIOS.";
        return false;
    }
    const auto bios = read_file_bytes(bios_path, nes::fds_bios_size + 1);
    if (bios.empty()) {
        error = "Could not read FDS BIOS at: " + path_utf8(bios_path);
        return false;
    }
    return target.set_fds_bios(bios, error);
}

bool MainFrame::open_rom(const fs::path& file, const std::vector<fs::path>& cli_patches) {
    if (!is_supported_rom(file)) {
        report_error("Unsupported file format. Select an NES (.nes), FDS (.fds/.qd), or SNES (.sfc/.smc) image.");
        return false;
    }
    auto raw_bytes = read_file_bytes(file, max_rom_file_size);
    if (raw_bytes.empty()) {
        report_error("Could not read ROM file: " + wx_from_path(file));
        return false;
    }
    if (!save_battery(true)) return false;
    record_elapsed_playtime();

    const std::string orig_id = rom_id(raw_bytes);
    std::vector<std::uint8_t> working = raw_bytes;
    std::string patch_err;

    const auto saved_mods = ModLibrary(config_home_, orig_id).list();
    if (std::any_of(saved_mods.begin(), saved_mods.end(), [](const Mod& m) { return m.enabled; })) {
        auto patched = ModLibrary::apply(working, saved_mods, patch_err);
        if (!patched) {
            report_error("Soft-patch failed: " + wx_utf8(patch_err));
            return false;
        }
        working = std::move(*patched);
    }
    for (const auto& pfile : cli_patches) {
        auto patched = apply_patch_file(working, pfile, patch_err);
        if (!patched) {
            report_error("CLI patch failed (" + wx_from_path(pfile.filename()) + "): " + wx_utf8(patch_err));
            return false;
        }
        working = std::move(*patched);
    }

    std::unique_ptr<System> next;
    if (is_snes_file(file)) next = std::make_unique<snes::Snes>();
    else {
        ConsoleModel chosen = ConsoleModel::NES_NTSC;
        switch (settings_.nes_console_model) {
        case 0: chosen = nes::recommended_nes_model(working, ConsoleModel::NES_NTSC); break;
        case 1: chosen = ConsoleModel::NES_NTSC; break;
        case 2: chosen = ConsoleModel::Famicom; break;
        case 3: chosen = ConsoleModel::NES_PAL; break;
        case 4: chosen = ConsoleModel::Dendy; break;
        }
        auto nes_inst = std::make_unique<nes::Nes>(chosen);
        nes_inst->set_quirks({
            .dmc_sample_duplication = settings_.dmc_duplication,
            .oam_decay = settings_.oam_decay,
            .ppu_2000_scroll_glitch = settings_.ppu_2000_glitch,
            .ram_init = static_cast<nes::RamInitPattern>(std::clamp(settings_.ram_init_pattern, 0, 2)),
        });
        next = std::move(nes_inst);
    }

    std::string load_err;
    if (!next->is_snes() && (is_fds_file(file) || nes::is_fds_image(working)) && !configure_fds_bios(*next, load_err)) {
        report_error(wx_utf8(load_err));
        return false;
    }

    const std::span<const std::uint8_t> orig_span =
        (!next->is_snes() && working != raw_bytes) ? std::span<const std::uint8_t>(raw_bytes) : std::span<const std::uint8_t>{};
    if (!next->load_patched_rom(working, orig_span, load_err)) {
        report_error(wx_utf8(load_err));
        return false;
    }

    std::error_code ec;
    auto canon = fs::weakly_canonical(file, ec);
    if (ec) canon = file;

    const std::string eff_id = rom_id(working);
    fs::path sram_path = canon;
    sram_path += ".sav";
    if (eff_id != orig_id) {
        sram_path = ModLibrary(config_home_, orig_id).battery_path(eff_id);
    }
    BatteryFile battery(std::move(sram_path), *next, config_home_ / "datach.eeprom");
    if (!battery.load(*next)) {
        report_error("Corrupt or mismatched SRAM save file: " + wx_from_path(battery.path()));
        return false;
    }

    tas_playback_.reset();
    current_tas_path_.clear();
    state_undo_.reset();
    battery_file_ = std::move(battery);
    system_ = std::move(next);
    sync_port_devices_to_system();
    current_rom_path_ = canon;
    base_rom_bytes_ = std::move(raw_bytes);
    active_rom_bytes_ = std::move(working);
    base_rom_id_ = orig_id;
    effective_rom_id_ = eff_id;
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
    fps_frame_counter_ = 0;
    fps_window_sec_ = 0;
    measured_fps_ = 0;
    keys_down_.clear();
    audio_.flush();

    apply_active_cheats();
    cpu_debug_win_->reset_for_new_rom();
    update_framebuffer_bitmap();
    switch_to_gameplay_view(true);
    update_timer_interval();
    update_window_title();
    sync_menu_checks();
    update_status_bar();

    if (cheats_win_->IsShown())
        cheats_win_->open_for_rom(base_rom_id_, current_title_, current_rom_path_, system_->is_snes());
    if (mods_win_->IsShown())
        mods_win_->open_for_rom(base_rom_id_, current_title_, current_rom_path_);
    if (extractor_win_->IsShown())
        extractor_win_->refresh_listing();
    if (periph_win_->IsShown())
        periph_win_->refresh_view();

    if (settings_.auto_resume_state && !tas_playback_) {
        const auto auto_file = config_home_ / "states" / (effective_rom_id_ + ".auto.nsp");
        std::error_code ec;
        if (fs::is_regular_file(auto_file, ec)) {
            const auto st_bytes = read_file_bytes(auto_file, 16 * 1024 * 1024);
            std::string serr;
            if (!st_bytes.empty() && system_->load_state(st_bytes, serr)) {
                update_framebuffer_bitmap();
            }
        }
    }

    show_toast("Loaded " + current_title_);
    return true;
}

void MainFrame::close_to_gallery() {
    if (!system_) return;
    if (settings_.confirm_close_game) {
        const int res = wxMessageBox("Close the running game and return to the ROM library?",
                                     "Close Game", wxYES_NO | wxICON_QUESTION, this);
        if (res != wxYES) return;
    }
    if (!save_battery(true)) return;
    if (settings_.auto_resume_state && !tas_playback_ && !effective_rom_id_.empty()) {
        std::error_code ec;
        fs::create_directories(config_home_ / "states", ec);
        write_battery_file(config_home_ / "states" / (effective_rom_id_ + ".auto.nsp"), system_->save_state());
    }
    record_elapsed_playtime();

    if (IsFullScreen()) ShowFullScreen(false);
    tas_playback_.reset();
    current_tas_path_.clear();
    state_undo_.reset();
    system_.reset();
    base_rom_bytes_.clear();
    active_rom_bytes_.clear();
    current_rom_path_.clear();
    current_title_.clear();
    screen_bmp_ = wxBitmap();
    scaler_.clear();
    frame_dirty_ = true;
    paused_ = false;
    frame_accum_ = 0;
    audio_.flush();

    scan_library();
    switch_to_gameplay_view(false);
    update_timer_interval();
    update_window_title();
    sync_menu_checks();
    update_status_bar();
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

bool MainFrame::save_battery(bool interactive) {
    if (!system_ || tas_playback_) return true;
    if (battery_file_.save(*system_)) return true;
    if (interactive) report_error("Could not write battery SRAM: " + wx_from_path(battery_file_.path()));
    return false;
}

void MainFrame::apply_active_cheats() {
    if (!system_) return;
    CheatStore store(config_home_, base_rom_id_);
    auto rules = CheatStore::compile_active(store.load(), system_->is_snes());
    for (const auto& raw : runtime_cli_cheats_) {
        std::string err;
        if (auto dec = decode_cheat_code(raw, system_->is_snes(), err)) {
            rules.insert(rules.end(), dec->rules.begin(), dec->rules.end());
        }
    }
    system_->set_cheats(rules);
}

void MainFrame::apply_launch_post_actions(const DesktopLaunchRequest& req) {
    if (!req.rom.empty()) {
        if (open_rom(req.rom, req.patches)) {
            if (req.dip && system_->dip_count() > 0) {
                system_->set_dip(*req.dip);
                system_->power();
            }
            if (req.disk_side && system_->is_fds()) {
                if (*req.disk_side) system_->insert_disk_side(**req.disk_side);
                else system_->eject_disk();
            }
            if (!req.movie.empty()) start_tas_movie(req.movie);
            if (!req.state_file.empty()) load_state_from_file(req.state_file);
            if (req.start_paused) set_paused(true);
            if (req.fullscreen) ShowFullScreen(true, wxFULLSCREEN_NOBORDER | wxFULLSCREEN_NOCAPTION);
        }
    }

    ensure_tool_windows();
    if (req.open_settings_category) {
        open_settings(parse_settings_category(*req.open_settings_category));
    }
    if (req.open_debugger) { cpu_debug_win_->SetPosition({40, 60}); cpu_debug_win_->refresh_view(); cpu_debug_win_->Show(); }
    if (req.open_memory_viewer) { mem_debug_win_->SetPosition({620, 60}); mem_debug_win_->refresh_view(); mem_debug_win_->Show(); }
    if (req.open_ppu_viewer) { ppu_debug_win_->SetPosition({620, 120}); ppu_debug_win_->refresh_view(); ppu_debug_win_->Show(); }
    if (req.open_cheats && system_) {
        cheats_win_->SetPosition({80, 120});
        cheats_win_->open_for_rom(base_rom_id_, current_title_, current_rom_path_, system_->is_snes());
    }
    if (req.open_extractor) {
        extractor_win_->SetPosition({420, 180});
        extractor_win_->open_with_target();
    }
    sync_menu_checks();
}

void MainFrame::set_paused(bool p) {
    paused_ = p;
    frame_accum_ = 0;
    fps_frame_counter_ = 0;
    fps_window_sec_ = 0;
    measured_fps_ = 0;
    audio_.flush();
    if (!paused_) cpu_debug_win_->notify_resumed();
    update_timer_interval();
    sync_menu_checks();
    update_status_bar();
    gameplay_canvas_->Refresh(false);
}

void MainFrame::toggle_pause() {
    if (system_) set_paused(!paused_);
}

void MainFrame::reset_or_power(bool hard) {
    if (!system_) return;
    if (tas_playback_) {
        restart_tas_movie();
        return;
    }
    if (hard) system_->power();
    else system_->reset();
    frame_accum_ = 0;
    audio_.flush();
    update_framebuffer_bitmap();
    gameplay_canvas_->Refresh(false);
    show_toast(hard ? "Power cycled console" : "Soft reset");
}

fs::path MainFrame::slot_state_path(int slot) const {
    std::ostringstream key;
    const auto first = effective_rom_id_.find_first_not_of('0');
    key << (first == std::string::npos ? "0" : effective_rom_id_.substr(first))
        << '-' << (system_ ? static_cast<int>(system_->console_model()) : 0)
        << '-' << slot << ".nsp";
    return config_home_ / "states" / key.str();
}

void MainFrame::save_state_slot(int slot) {
    if (!system_ || tas_playback_) return;
    const auto file = slot_state_path(slot);
    std::error_code ec;
    const bool existed = fs::exists(file, ec);
    auto old_bytes = existed ? read_file_bytes(file, 64 * 1024 * 1024) : std::vector<std::uint8_t>{};
    fs::create_directories(file.parent_path(), ec);
    auto state = system_->save_state();
    if (ec || !write_battery_file(file, state)) {
        report_error("Could not save state to " + wx_from_path(file));
        return;
    }
    state_undo_ = StateUndoSnapshot{file, std::move(old_bytes), std::move(state), true, existed};
    sync_menu_checks();
    show_toast("Saved state to slot " + std::to_string(slot));
}

void MainFrame::load_state_slot(int slot) {
    if (!system_ || tas_playback_) return;
    const auto file = slot_state_path(slot);
    const auto bytes = read_file_bytes(file, 64 * 1024 * 1024);
    if (bytes.empty()) {
        show_toast("State slot " + std::to_string(slot) + " is empty");
        return;
    }
    auto prev = system_->save_state();
    std::string err;
    if (!system_->load_state(bytes, err)) {
        report_error(wx_utf8(err));
        return;
    }
    state_undo_ = StateUndoSnapshot{{}, std::move(prev), {}, false, false};
    frame_accum_ = 0;
    audio_.flush();
    update_framebuffer_bitmap();
    gameplay_canvas_->Refresh(false);
    sync_menu_checks();
    show_toast("Loaded state from slot " + std::to_string(slot));
}

void MainFrame::undo_last_state() {
    if (!system_ || !state_undo_ || tas_playback_) return;
    if (state_undo_->was_save) {
        std::error_code ec;
        if (state_undo_->existed_before) write_battery_file(state_undo_->file, state_undo_->previous_bytes);
        else fs::remove(state_undo_->file, ec);
        show_toast("Undid state save");
    } else {
        std::string err;
        if (!system_->load_state(state_undo_->previous_bytes, err)) {
            report_error(wx_utf8(err));
            return;
        }
        update_framebuffer_bitmap();
        gameplay_canvas_->Refresh(false);
        show_toast("Undid state load");
    }
    state_undo_.reset();
    sync_menu_checks();
}

void MainFrame::save_state_to_file(const fs::path& file) {
    if (!system_) return;
    if (!write_battery_file(file, system_->save_state())) {
        report_error("Failed to write save state file: " + wx_from_path(file));
        return;
    }
    show_toast("Saved state to " + path_utf8(file.filename()));
}

bool MainFrame::load_state_from_file(const fs::path& file) {
    if (!system_ || tas_playback_) return false;
    const auto bytes = read_file_bytes(file, 64 * 1024 * 1024);
    std::string err;
    if (bytes.empty() || !system_->load_state(bytes, err)) {
        report_error(bytes.empty() ? wxString("Unreadable state file") : wx_utf8(err));
        return false;
    }
    frame_accum_ = 0;
    audio_.flush();
    update_framebuffer_bitmap();
    gameplay_canvas_->Refresh(false);
    show_toast("Loaded state " + path_utf8(file.filename()));
    return true;
}

bool MainFrame::start_tas_movie(const fs::path& movie_file) {
    if (!system_) {
        report_error("Open the matching NES or SNES cartridge first before starting a TAS movie.");
        return false;
    }
    if (!save_battery(true)) return false;

    std::string err;
    auto movie = tas::load_movie_file(movie_file, err);
    if (!movie) {
        report_error(wx_utf8(err));
        return false;
    }
    if (!system_->is_snes() && movie->is_pal() != (system_->console_model() == ConsoleModel::NES_PAL)) {
        auto rebuilt = std::make_unique<nes::Nes>(movie->is_pal() ? ConsoleModel::NES_PAL : ConsoleModel::NES_NTSC);
        std::string bios_err;
        if ((is_fds_file(current_rom_path_) || nes::is_fds_image(active_rom_bytes_)) &&
            !configure_fds_bios(*rebuilt, bios_err)) {
            report_error(wx_utf8(bios_err));
            return false;
        }
        system_ = std::move(rebuilt);
    }
    const std::span<const std::uint8_t> orig_span =
        (!system_->is_snes() && active_rom_bytes_ != base_rom_bytes_)
        ? std::span<const std::uint8_t>(base_rom_bytes_) : std::span<const std::uint8_t>{};
    auto pb = tas::Playback::start(*system_, std::move(*movie), active_rom_bytes_, err, orig_span);
    if (!pb) {
        report_error(wx_utf8(err));
        return false;
    }
    tas_playback_ = std::make_unique<tas::Playback>(std::move(*pb));
    current_tas_path_ = movie_file;
    paused_ = false;
    frame_accum_ = 0;
    audio_.flush();
    sync_menu_checks();
    if (tas_win_ && tas_win_->IsShown()) tas_win_->refresh_view();
    show_toast("TAS movie started: " + path_utf8(movie_file.filename()));
    return true;
}

void MainFrame::stop_tas_movie() {
    if (!tas_playback_) return;
    tas_playback_.reset();
    current_tas_path_.clear();
    if (system_) open_rom(current_rom_path_);
    show_toast("Stopped TAS playback");
}

void MainFrame::restart_tas_movie() {
    if (!current_tas_path_.empty()) {
        const auto copy = current_tas_path_;
        start_tas_movie(copy);
    }
}

void MainFrame::cycle_fds_disk_side() {
    if (!system_ || !system_->is_fds()) return;
    const auto count = system_->disk_side_count();
    if (!count) return;
    const auto cur = system_->inserted_disk_side();
    const unsigned next = cur ? (*cur + 1) % count : 0;
    if (system_->insert_disk_side(next)) {
        show_toast("Inserted FDS Disk " + std::to_string(next / 2 + 1) + (next % 2 ? "B" : "A"));
    }
}

void MainFrame::toggle_fds_disk_eject() {
    if (!system_ || !system_->is_fds()) return;
    if (system_->inserted_disk_side()) {
        system_->eject_disk();
        show_toast("Ejected FDS disk");
    } else {
        system_->insert_disk();
        show_toast("Inserted FDS disk");
    }
}

void MainFrame::prompt_dip_switches() {
    if (!system_ || !system_->dip_count()) return;
    const unsigned max_val = (1u << system_->dip_count()) - 1u;
    wxTextEntryDialog dlg(this,
        wxString::Format("Enter DIP switch bitmask (0 .. %u):", max_val),
        "Cartridge / VS DIP Switches",
        wxString::Format("%u", system_->dip_value()));
    if (dlg.ShowModal() == wxID_OK) {
        unsigned long v{};
        if (dlg.GetValue().ToULong(&v) && system_->set_dip(static_cast<std::uint32_t>(v))) {
            system_->power();
            show_toast("Applied DIP value " + std::to_string(v));
        } else {
            report_error("DIP value out of range.");
        }
    }
}

void MainFrame::prompt_barcode() {
    auto* nes_sys = dynamic_cast<nes::Nes*>(system_.get());
    auto* reader = nes_sys ? dynamic_cast<nes::BarcodeReader*>(
        nes_sys->peripheral(nes::PeripheralKind::BarcodeReader)) : nullptr;
    if (!reader) {
        wxMessageBox("Current cartridge does not have a Datach Barcode Reader.",
                     "Datach Barcode", wxOK | wxICON_INFORMATION, this);
        return;
    }
    wxTextEntryDialog dlg(this, "Enter 7, 8, 12, or 13 EAN/JAN barcode digits:", "Scan Datach Barcode", "4902425617176");
    if (dlg.ShowModal() == wxID_OK) {
        const auto str = dlg.GetValue().ToStdString();
        if (reader->scan(str)) show_toast("Scanned barcode " + str);
        else report_error("Expected 7, 8, 12, or 13 digits.");
    }
}

void MainFrame::prompt_subcartridge() {
    auto* nes_sys = dynamic_cast<nes::Nes*>(system_.get());
    auto* slot = nes_sys ? dynamic_cast<nes::Sunsoft4SubCartridge*>(
        nes_sys->peripheral(nes::PeripheralKind::SubCartridge)) : nullptr;
    if (!slot) {
        wxMessageBox("Option subcartridge slot requires NES Mapper 68 Submapper 1 (Nantettatte!! Baseball).",
                     "Sunsoft-4 Subcartridge", wxOK | wxICON_INFORMATION, this);
        return;
    }
    wxFileDialog dlg(this, "Select Option Subcartridge PRG ROM", wxEmptyString, wxEmptyString,
                     "PRG Option ROM (*.prg;*.bin;*.nes)|*.prg;*.bin;*.nes|All files (*.*)|*.*",
                     wxFD_OPEN | wxFD_FILE_MUST_EXIST);
    if (dlg.ShowModal() == wxID_OK) {
        const auto bytes = read_file_bytes(path_from_wx(dlg.GetPath()), 256 * 1024);
        if (slot->insert(bytes)) show_toast("Inserted Sunsoft-4 option ROM");
        else report_error("Expected a raw 16, 32, 64, or 128 KiB option PRG image.");
    }
}

void MainFrame::prompt_open_rom() {
    wxFileDialog dlg(this, "Open Cartridge or Disk Image", wxEmptyString, wxEmptyString,
                     "Console ROMs (*.nes;*.fds;*.qd;*.nsf;*.nsfe;*.sfc;*.smc)|*.nes;*.fds;*.qd;*.nsf;*.nsfe;*.sfc;*.smc|All files (*.*)|*.*",
                     wxFD_OPEN | wxFD_FILE_MUST_EXIST);
    if (dlg.ShowModal() == wxID_OK) open_rom(path_from_wx(dlg.GetPath()));
}

void MainFrame::prompt_add_folder() {
    wxDirDialog dlg(this, "Add ROM Gallery Folder");
    if (dlg.ShowModal() != wxID_OK) return;
    auto folder = path_from_wx(dlg.GetPath());
    std::error_code ec;
    auto canon = fs::weakly_canonical(folder, ec);
    if (!ec) folder = std::move(canon);
    if (std::find(settings_.folders.begin(), settings_.folders.end(), folder) == settings_.folders.end()) {
        settings_.folders.push_back(std::move(folder));
        settings_.save(settings_file_);
        scan_library();
        if (settings_win_ && settings_win_->IsShown()) settings_win_->refresh_from_settings();
    }
}

void MainFrame::save_screenshot_dialog() {
    if (!system_) return;
    wxFileDialog dlg(this, "Save Framebuffer Screenshot", wxEmptyString, wx_utf8(current_title_ + ".png"),
                     "PNG image (*.png)|*.png", wxFD_SAVE | wxFD_OVERWRITE_PROMPT);
    if (dlg.ShowModal() == wxID_OK) {
        if (write_png(path_from_wx(dlg.GetPath()), system_->width(), system_->height(), system_->framebuffer()))
            show_toast("Saved screenshot");
        else
            report_error("Could not write PNG screenshot.");
    }
}

void MainFrame::dispatch_peripheral_key(int key, bool down) {
    auto* nes_sys = dynamic_cast<nes::Nes*>(system_.get());
    if (!nes_sys) return;

    struct FbKey { int k; unsigned r; unsigned c; };
    static constexpr FbKey kFbMap[]{
        {WXK_F8,0,0}, {WXK_RETURN,0,1}, {'[',0,2}, {']',0,3}, {WXK_SHIFT,0,5}, {'\\',0,6}, {WXK_END,0,7},
        {WXK_F7,1,0}, {'@',1,1}, {':',1,2}, {';',1,3}, {'_',1,4}, {'/',1,5}, {'-',1,6}, {'^',1,7},
        {WXK_F6,2,0}, {'O',2,1}, {'L',2,2}, {'K',2,3}, {'.',2,4}, {',',2,5}, {'P',2,6}, {'0',2,7},
        {WXK_F5,3,0}, {'I',3,1}, {'U',3,2}, {'J',3,3}, {'M',3,4}, {'N',3,5}, {'9',3,6}, {'8',3,7},
        {WXK_F4,4,0}, {'Y',4,1}, {'G',4,2}, {'H',4,3}, {'B',4,4}, {'V',4,5}, {'7',4,6}, {'6',4,7},
        {WXK_F3,5,0}, {'T',5,1}, {'R',5,2}, {'D',5,3}, {'F',5,4}, {'C',5,5}, {'5',5,6}, {'4',5,7},
        {WXK_F2,6,0}, {'W',6,1}, {'S',6,2}, {'A',6,3}, {'X',6,4}, {'Z',6,5}, {'E',6,6}, {'3',6,7},
        {WXK_F1,7,0}, {WXK_ESCAPE,7,1}, {'Q',7,2}, {WXK_CONTROL,7,3}, {WXK_ALT,7,4}, {'2',7,6}, {'1',7,7},
        {WXK_HOME,8,0}, {WXK_UP,8,1}, {WXK_RIGHT,8,2}, {WXK_LEFT,8,3}, {WXK_DOWN,8,4}, {' ',8,5}, {WXK_BACK,8,6}, {WXK_INSERT,8,7},
    };
    for (const auto& m : kFbMap) {
        if (m.k == key) nes_sys->controllers().set_family_basic_key(m.r, m.c, down);
    }

    if (auto* pec = dynamic_cast<nes::Pec586Keyboard*>(nes_sys->peripheral(nes::PeripheralKind::Keyboard))) {
        for (const auto& m : kFbMap) {
            if (m.k == key) pec->set_key(m.r, m.c, down);
        }
    }

    if (auto* xt = dynamic_cast<nes::TransformerKeyboard*>(nes_sys->peripheral(nes::PeripheralKind::Keyboard))) {
        struct XtKey { int k; std::uint8_t sc; };
        static constexpr XtKey kXtMap[]{
            {WXK_ESCAPE,0x01}, {'1',0x02}, {'2',0x03}, {'3',0x04}, {'4',0x05}, {'5',0x06}, {'6',0x07},
            {'7',0x08}, {'8',0x09}, {'9',0x0a}, {'0',0x0b}, {'-',0x0c}, {'=',0x0d}, {WXK_BACK,0x0e},
            {WXK_TAB,0x0f}, {'Q',0x10}, {'W',0x11}, {'E',0x12}, {'R',0x13}, {'T',0x14}, {'Y',0x15},
            {'U',0x16}, {'I',0x17}, {'O',0x18}, {'P',0x19}, {'[',0x1a}, {']',0x1b}, {WXK_RETURN,0x1c},
            {'A',0x1e}, {'S',0x1f}, {'D',0x20}, {'F',0x21}, {'G',0x22}, {'H',0x23}, {'J',0x24},
            {'K',0x25}, {'L',0x26}, {';',0x27}, {'\'',0x28}, {'Z',0x2c}, {'X',0x2d}, {'C',0x2e},
            {'V',0x2f}, {'B',0x30}, {'N',0x31}, {'M',0x32}, {',',0x33}, {'.',0x34}, {'/',0x35},
            {WXK_SHIFT,0x2a}, {' ',0x39}, {WXK_UP,0x48}, {WXK_LEFT,0x4b}, {WXK_RIGHT,0x4d}, {WXK_DOWN,0x50},
        };
        for (const auto& m : kXtMap) {
            if (m.k == key) {
                xt->submit_scancode(static_cast<std::uint8_t>(m.sc | (down ? 0x00u : 0x80u)));
                break;
            }
        }
    }
}

void MainFrame::handle_key(int key, bool down) {
    key = normalize_wx_key(key);
    if (key == WXK_NONE) return;
    keys_down_[key] = down;

    if (down && key == settings_.pointer_keys[4] && key > 0) {
        keyboard_passthrough_ = !keyboard_passthrough_;
        sync_menu_checks();
        if (periph_win_ && periph_win_->IsShown()) periph_win_->refresh_view();
        show_toast(keyboard_passthrough_ ? "Keyboard Passthrough ON" : "Keyboard Passthrough OFF");
        return;
    }

    if (keyboard_passthrough_) {
        dispatch_peripheral_key(key, down);
        return;
    }

    if (!down) return;

    if (key == settings_.hotkey_pause && key > 0) {
        if (IsFullScreen() && key == WXK_ESCAPE && paused_) {
            ShowFullScreen(false);
            update_toolbar_visibility();
            sync_menu_checks();
        } else {
            toggle_pause();
        }
    } else if (key == settings_.hotkey_save_state && key > 0) {
        save_state_slot(settings_.state_slot);
    } else if (key == settings_.hotkey_load_state && key > 0) {
        load_state_slot(settings_.state_slot);
    } else if (key == settings_.hotkey_reset && key > 0) {
        reset_or_power(false);
    } else if (key == settings_.hotkey_power && key > 0) {
        reset_or_power(true);
    } else if (key == settings_.hotkey_fullscreen && key > 0) {
        const bool next_fs = !IsFullScreen();
        ShowFullScreen(next_fs, wxFULLSCREEN_NOBORDER | wxFULLSCREEN_NOCAPTION);
        update_toolbar_visibility();
        sync_menu_checks();
    } else if (key == settings_.hotkey_screenshot && key > 0) {
        save_screenshot_dialog();
    } else if (key == settings_.hotkey_mute && key > 0) {
        settings_.mute = !settings_.mute;
        on_settings_changed(false);
    } else if (key == settings_.hotkey_disk_side && key > 0) {
        cycle_fds_disk_side();
    } else if (key == settings_.hotkey_debugger && key > 0) {
        ensure_tool_windows();
        cpu_debug_win_->refresh_view();
        cpu_debug_win_->Show();
        cpu_debug_win_->Raise();
    } else if (key == settings_.hotkey_memory && key > 0) {
        ensure_tool_windows();
        mem_debug_win_->refresh_view();
        mem_debug_win_->Show();
        mem_debug_win_->Raise();
    }
}

void MainFrame::handle_tablet_mouse(const wxPoint& pt, const wxSize& view_size, bool touching, bool click, bool right_down) {
    if (!system_) return;
    const wxRect vp = (viewport_rect_.width > 0 && viewport_rect_.height > 0)
        ? viewport_rect_ : wxRect(0, 0, std::max(1, view_size.x), std::max(1, view_size.y));
    const bool inside = vp.Contains(pt);
    const int sys_h = system_->height();
    const int nx = inside ? std::clamp((pt.x - vp.x) * 256 / vp.width, 0, 255) : -1;
    const int ny = inside ? std::clamp((pt.y - vp.y) * sys_h / vp.height, 0, sys_h - 1) : -1;
    const int cl_x = std::clamp((pt.x - vp.x) * 256 / std::max(1, vp.width), 0, 255);
    const int cl_y = std::clamp((pt.y - vp.y) * sys_h / std::max(1, vp.height), 0, sys_h - 1);
    const int dx = last_mouse_nes_.x >= 0 ? (cl_x - last_mouse_nes_.x) : 0;
    const int dy = last_mouse_nes_.y >= 0 ? (cl_y - last_mouse_nes_.y) : 0;
    last_mouse_nes_ = {cl_x, cl_y};

    const bool fire = click || is_key_down(settings_.pointer_keys[0]);
    const bool alt = right_down || is_key_down(settings_.pointer_keys[1]);

    if (auto* nes_sys = dynamic_cast<nes::Nes*>(system_.get())) {
        nes_sys->controllers().set_pointer({nx, ny, dx, dy, fire, alt});
        if (auto* tablet = dynamic_cast<nes::OekaKidsTablet*>(nes_sys->peripheral(nes::PeripheralKind::Sensor))) {
            const auto tx = static_cast<std::uint8_t>(std::clamp((pt.x - vp.x) * 240 / std::max(1, vp.width), 0, 239));
            const auto ty = static_cast<std::uint8_t>(std::clamp((pt.y - vp.y) * 256 / std::max(1, vp.height), 0, 255));
            tablet->set_input(tx, ty, touching && inside, fire && inside);
        }
    } else if (auto* snes_sys = dynamic_cast<snes::Snes*>(system_.get())) {
        const std::uint8_t btns = static_cast<std::uint8_t>(
            (fire ? 1u : 0u) |
            (alt ? 2u : 0u) |
            (is_key_down(settings_.pointer_keys[2]) ? 4u : 0u) |
            (is_key_down(settings_.pointer_keys[3]) ? 8u : 0u));
        snes_sys->set_pointer(nx, ny, dx, dy, btns);
    }
}

void MainFrame::clear_keys() {
    keys_down_.clear();
}

bool MainFrame::is_key_down(int key) const {
    if (key <= 0) return false;
    const auto it = keys_down_.find(normalize_wx_key(key));
    return it != keys_down_.end() && it->second;
}

std::uint16_t MainFrame::poll_joystick_mask(bool snes) const {
#if wxUSE_JOYSTICK
    if (!settings_.enable_joystick || !joystick_ || !joystick_->IsOk()) return 0;
    std::uint16_t mask = 0;
    const unsigned btns = static_cast<unsigned>(joystick_->GetButtonState());
    const auto pos = joystick_->GetPosition();
    const int xmin = joystick_->GetXMin(), xmax = joystick_->GetXMax();
    const int ymin = joystick_->GetYMin(), ymax = joystick_->GetYMax();
    const int xmid = (xmin + xmax) / 2, ymid = (ymin + ymax) / 2;
    const int xdead = std::max(1, (xmax - xmin) / 4);
    const int ydead = std::max(1, (ymax - ymin) / 4);

    if (pos.x < xmid - xdead) mask |= (1u << 6); // Left
    if (pos.x > xmid + xdead) mask |= (1u << 7); // Right
    if (pos.y < ymid - ydead) mask |= (1u << 4); // Up
    if (pos.y > ymid + ydead) mask |= (1u << 5); // Down

    if (!snes) {
        if (btns & 0x01u) mask |= (1u << 0); // A
        if (btns & 0x02u) mask |= (1u << 1); // B
        if (btns & 0x40u) mask |= (1u << 2); // Select
        if (btns & 0x80u) mask |= (1u << 3); // Start
    } else {
        if (btns & 0x01u) mask |= (1u << 0); // B
        if (btns & 0x04u) mask |= (1u << 1); // Y
        if (btns & 0x40u) mask |= (1u << 2); // Select
        if (btns & 0x80u) mask |= (1u << 3); // Start
        if (btns & 0x02u) mask |= (1u << 8); // A
        if (btns & 0x08u) mask |= (1u << 9); // X
        if (btns & 0x10u) mask |= (1u << 10); // L
        if (btns & 0x20u) mask |= (1u << 11); // R
    }
    return mask;
#else
    (void)snes;
    return 0;
#endif
}

std::uint16_t MainFrame::compute_input_mask(unsigned port) const {
    if (!system_ || is_key_down(WXK_CONTROL) || keyboard_passthrough_) return 0;
    const bool focused = gameplay_canvas_->HasFocus();
    const std::size_t p = port & 3u;
    const bool rapid_pulse = ((turbo_tick_ / static_cast<std::uint64_t>(std::max(1, settings_.turbo_fire_frames))) & 1u) == 0;
    std::uint16_t mask = 0;
    if (focused) {
        if (system_->is_snes()) {
            const auto& map = settings_.snes_keys[p & 1u];
            for (std::size_t i = 0; i < map.size(); ++i) {
                if (is_key_down(map[i])) mask |= static_cast<std::uint16_t>(1u << i);
            }
            if (rapid_pulse) {
                constexpr unsigned kSnesTurboBits[4]{0, 1, 8, 9};
                for (std::size_t t = 0; t < 4; ++t) {
                    if (is_key_down(settings_.snes_turbo_keys[p & 1u][t]))
                        mask |= static_cast<std::uint16_t>(1u << kSnesTurboBits[t]);
                }
            }
        } else {
            if (p < 2 && settings_.nes_port_device[p] == static_cast<int>(nes::ControllerType::PowerPad)) {
                for (std::size_t i = 0; i < 12; ++i) {
                    if (is_key_down(settings_.powerpad_keys[i])) mask |= static_cast<std::uint16_t>(1u << i);
                }
                return mask;
            }
            if (p < 2 && settings_.nes_port_device[p] == static_cast<int>(nes::ControllerType::SnesPad)) {
                const auto& map = settings_.snes_keys[p];
                for (std::size_t i = 0; i < map.size(); ++i) {
                    if (is_key_down(map[i])) mask |= static_cast<std::uint16_t>(1u << i);
                }
                return mask;
            }
            const auto& map = settings_.nes_keys[p];
            for (std::size_t i = 0; i < map.size(); ++i) {
                if (is_key_down(map[i])) mask |= static_cast<std::uint16_t>(1u << i);
            }
            if (rapid_pulse) {
                if (is_key_down(settings_.nes_turbo_keys[p][0])) mask |= (1u << 0);
                if (is_key_down(settings_.nes_turbo_keys[p][1])) mask |= (1u << 1);
            }
        }
    }
    if (port == 0 && (focused || settings_.background_input)) mask |= poll_joystick_mask(system_->is_snes());
    return mask;
}

void MainFrame::step_emulation_slice(double elapsed) {
    if (!system_ || paused_) return;

    const bool turbo = is_key_down(settings_.hotkey_fast_forward);
    const double active_speed = turbo ? settings_.turbo_percent : settings_.speed_percent;

    audio_.control(settings_.mute ? 0.f : static_cast<float>(settings_.volume),
                   static_cast<float>(active_speed / 100.0),
                   system_->sample_rate());
    system_->set_audio_mute(system_->is_snes() ? settings_.snes_channel_mute : settings_.nes_channel_mute);
    system_->set_video_layers(settings_.show_background, settings_.show_sprites);

    if (!tas_playback_) {
        active_pad_mask_[0] = compute_input_mask(0);
        active_pad_mask_[1] = compute_input_mask(1);
        system_->set_input(0, active_pad_mask_[0]);
        system_->set_input(1, active_pad_mask_[1]);
        std::uint8_t arcade = 0;
        if (is_key_down('5')) arcade |= ArcadeCoin1;
        if (is_key_down('6')) arcade |= ArcadeCoin2;
        if (is_key_down('7')) arcade |= ArcadeService;
        system_->set_arcade_input(arcade);
        if (auto* nes_sys = dynamic_cast<nes::Nes*>(system_.get())) {
            nes_sys->set_input(2, compute_input_mask(2));
            nes_sys->set_input(3, compute_input_mask(3));
            nes_sys->controllers().set_famicom_mic(!keyboard_passthrough_ && is_key_down(settings_.famicom_mic_key));
            std::uint16_t ft_mask = 0;
            for (std::size_t i = 0; i < 12; ++i) {
                if (is_key_down(settings_.powerpad_keys[i])) ft_mask |= static_cast<std::uint16_t>(1u << i);
            }
            nes_sys->controllers().set_family_trainer_buttons(ft_mask);
        }
    } else if (tas_playback_->position() > 0 && tas_playback_->position() <= tas_playback_->movie().frame_count()) {
        const auto btns = tas_playback_->movie().frame_buttons(tas_playback_->position() - 1);
        active_pad_mask_[0] = btns[0];
        active_pad_mask_[1] = btns[1];
    }

    frame_accum_ += std::min(elapsed, 0.05) * system_->frame_rate() * (active_speed / 100.0);
    auto hook = cpu_debug_win_->instruction_hook(paused_);
    unsigned ran = 0;
    while (frame_accum_ >= 1.0 && !paused_ && ran < 4) {
        const auto t0 = Clock::now();
        if (!tas_playback_) {
            active_pad_mask_[0] = compute_input_mask(0);
            active_pad_mask_[1] = compute_input_mask(1);
            system_->set_input(0, active_pad_mask_[0]);
            system_->set_input(1, active_pad_mask_[1]);
        }
        ++turbo_tick_;
        const auto prev_f = system_->debug_state().frames;
        if (tas_playback_) {
            if (tas_playback_->finished()) {
                set_paused(true);
                break;
            }
            tas_playback_->run_frame(hook);
        } else {
            system_->run_frame(hook);
        }
        last_frame_ms_ = static_cast<float>(std::chrono::duration<double, std::milli>(Clock::now() - t0).count());
        if (system_->debug_state().frames != prev_f) ++fps_frame_counter_;
        if (!paused_) audio_.push(system_->audio_samples(), system_->sample_channels());
        else audio_.flush();
        frame_accum_ -= 1.0;
        ++ran;
    }
    if (paused_) {
        frame_accum_ = 0;
        update_timer_interval();
        sync_menu_checks();
        cpu_debug_win_->refresh_view();
    }
    if (ran > 0) {
        update_framebuffer_bitmap();
        gameplay_canvas_->Refresh(false);
        gameplay_canvas_->Update();
    }

    fps_window_sec_ += elapsed;
    if (fps_window_sec_ >= 0.4) {
        measured_fps_ = static_cast<float>(fps_frame_counter_ / fps_window_sec_);
        fps_frame_counter_ = 0;
        fps_window_sec_ = 0;
        update_status_bar();
    }

    debug_refresh_sec_ += elapsed;
    if (debug_refresh_sec_ >= 0.10) {
        debug_refresh_sec_ = 0;
        if (cpu_debug_win_->IsShown() && !paused_) cpu_debug_win_->refresh_view();
        if (mem_debug_win_->IsShown()) mem_debug_win_->refresh_view();
        if (ppu_debug_win_->IsShown()) ppu_debug_win_->refresh_view();
        if (apu_debug_win_->IsShown()) apu_debug_win_->refresh_view();
        if (tas_win_->IsShown()) tas_win_->refresh_view();
        if (periph_win_->IsShown()) periph_win_->refresh_view();
    }
}

void MainFrame::on_idle(wxIdleEvent& ev) {
    if (!system_ || paused_ || closing_) return;
    const auto now = Clock::now();
    const double elapsed = std::chrono::duration<double>(now - last_tick_).count();
    last_tick_ = now;
    step_emulation_slice(elapsed);
    if (frame_accum_ < 0.85) {
        std::this_thread::sleep_for(std::chrono::microseconds(900));
    }
    ev.RequestMore(true);
}

void MainFrame::on_timer(wxTimerEvent&) {
    gallery_panel_->poll_covers();
    if (!system_ || paused_) {
        last_tick_ = Clock::now();
        update_status_bar();
        return;
    }
}

void MainFrame::update_framebuffer_bitmap() {
    frame_dirty_ = true;
}

void MainFrame::draw_gameplay(wxDC& dc, const wxSize& size) {
    if (!system_) {
        dc.SetBrush(*wxBLACK_BRUSH);
        dc.SetPen(*wxTRANSPARENT_PEN);
        dc.DrawRectangle(0, 0, size.x, size.y);
        return;
    }

    const int full_w = system_->width();
    const int full_h = system_->height();
    const int crop_v = std::clamp(settings_.overscan_v, 0, 16);
    const int crop_h = std::clamp(settings_.overscan_h, 0, 16);
    const int src_w = std::max(1, full_w - crop_h * 2);
    const int src_h = std::max(1, full_h - crop_v * 2);
    const auto pixels = system_->framebuffer();

    int draw_w = size.x;
    int draw_h = size.y;
    if (settings_.aspect_mode != 3) {
        const double base_w = (system_->is_snes() && full_w == 512) ? (src_w / 2.0) : static_cast<double>(src_w);
        double par = 1.0;
        if (settings_.aspect_mode == 0) par = 8.0 / 7.0;
        else if (settings_.aspect_mode == 1) par = (4.0 / 3.0) * (static_cast<double>(src_h) / base_w);
        const double logical_w = base_w * par;
        double factor = std::max(0.05, std::min(size.x / logical_w, size.y / static_cast<double>(src_h)));
        if (settings_.window_scale > 0) factor = std::min(factor, static_cast<double>(settings_.window_scale));
        if (settings_.integer_scale && factor >= 1.0) factor = std::floor(factor);
        draw_w = std::max(1, static_cast<int>(std::round(logical_w * factor)));
        draw_h = std::max(1, static_cast<int>(std::round(src_h * factor)));
    }
    const int draw_x = (size.x - draw_w) / 2;
    const int draw_y = (size.y - draw_h) / 2;
    viewport_rect_ = {draw_x, draw_y, draw_w, draw_h};

    dc.SetBrush(*wxBLACK_BRUSH);
    dc.SetPen(*wxTRANSPARENT_PEN);
    if (draw_y > 0) dc.DrawRectangle(0, 0, size.x, draw_y);
    if (draw_y + draw_h < size.y) dc.DrawRectangle(0, draw_y + draw_h, size.x, size.y - (draw_y + draw_h));
    if (draw_x > 0) dc.DrawRectangle(0, draw_y, draw_x, draw_h);
    if (draw_x + draw_w < size.x) dc.DrawRectangle(draw_x + draw_w, draw_y, size.x - (draw_x + draw_w), draw_h);

    if (pixels.size() >= static_cast<std::size_t>(full_w) * full_h * 4u) {
        if (frame_dirty_ || scaler_.cached_dst_w != draw_w || scaler_.cached_dst_h != draw_h ||
            scaler_.cached_src_w != src_w || scaler_.cached_src_x0 != crop_h) {
            if (settings_.smooth_filter) {
                scaler_.blit_bilinear(pixels, full_w, crop_h, src_w, crop_v, src_h, draw_w, draw_h);
            } else {
                scaler_.blit_nearest(pixels, full_w, crop_h, src_w, crop_v, src_h, draw_w, draw_h);
            }
            frame_dirty_ = false;
        }
        if (scaler_.bmp.IsOk()) {
            dc.DrawBitmap(scaler_.bmp, draw_x, draw_y, false);
        }
    }

    if (settings_.show_hud) {
        const auto d = system_->debug_state();
        dc.SetBrush(wxBrush(wxColour(0, 0, 0)));
        dc.SetPen(wxPen(wxColour(90, 90, 90)));
        dc.DrawRectangle(10, 10, 310, 68);
        wxFont hf(wxFontInfo(9).Family(wxFONTFAMILY_TELETYPE));
        dc.SetFont(hf);
        dc.SetTextForeground(*wxWHITE);
        const char* model_label = system_->is_snes() ? "SNES"
            : system_->console_model() == ConsoleModel::Famicom ? "Famicom"
            : system_->console_model() == ConsoleModel::NES_PAL ? "NES PAL"
            : system_->console_model() == ConsoleModel::Dendy ? "Dendy" : "NES";
        dc.DrawText(wxString::Format("%s | %.1f FPS (%.2f ms) | Buf %.0f%%",
            model_label, measured_fps_, last_frame_ms_, audio_.fill() * 100.f), 16, 15);
        dc.DrawText(wxString::Format(system_->is_snes()
            ? "PC:$%06X A:%04X X:%04X Y:%04X"
            : "PC:$%04X A:%02X X:%02X Y:%02X SP:%02X",
            d.pc, d.a, d.x, d.y, d.sp), 16, 35);
        dc.DrawText(wxString::Format("SL:%3d Dot:%3d Frame:%llu",
            d.scanline, d.dot, static_cast<unsigned long long>(d.frames)), 16, 54);
    }

    if (settings_.input_overlay_mode > 0) {
        draw_controller_overlay(dc, size);
    }

    if (Clock::now() < toast_until_ && !toast_text_.empty()) {
        const auto str = wx_utf8(toast_text_);
        dc.SetFont(GetFont());
        const auto ext = dc.GetTextExtent(str);
        const wxRect box(12, size.y - ext.y - 24, ext.x + 20, ext.y + 12);
        dc.SetBrush(wxBrush(wxColour(20, 20, 20)));
        dc.SetPen(wxPen(wxColour(110, 110, 110)));
        dc.DrawRectangle(box);
        dc.SetTextForeground(*wxWHITE);
        dc.DrawText(str, box.x + 10, box.y + 6);
    }
}

void MainFrame::draw_controller_overlay(wxDC& dc, const wxSize& size) const {
    if (!system_) return;
    const bool snes = system_->is_snes();
    const int pads = std::clamp(settings_.input_overlay_mode, 1, 2);
    const int pad_w = snes ? 116 : 98;
    const int pad_h = snes ? 46 : 38;
    const int gap = 8;
    const int total_w = pads * pad_w + (pads - 1) * gap;
    const int margin = 12;

    int base_x = margin;
    int base_y = size.y - pad_h - margin;
    switch (settings_.input_overlay_corner) {
    case 1: base_x = size.x - total_w - margin; base_y = size.y - pad_h - margin; break;
    case 2: base_x = margin; base_y = settings_.show_hud ? 86 : margin; break;
    case 3: base_x = size.x - total_w - margin; base_y = margin; break;
    default: break;
    }

    const wxColour shell_bg(24, 26, 30);
    const wxColour shell_border(105, 110, 120);
    const wxColour idle_btn(58, 62, 70);
    const wxColour active_red(235, 58, 58);
    const wxColour active_gold(245, 196, 66);

    for (int p = 0; p < pads; ++p) {
        const std::uint16_t m = active_pad_mask_[static_cast<std::size_t>(p)];
        const int x0 = base_x + p * (pad_w + gap);
        const int y0 = base_y;

        dc.SetBrush(wxBrush(shell_bg));
        dc.SetPen(wxPen(shell_border, 1));
        dc.DrawRectangle(x0, y0, pad_w, pad_h);

        auto draw_box = [&](int rx, int ry, int rw, int rh, bool down, bool alt_col = false) {
            dc.SetBrush(wxBrush(down ? (alt_col ? active_gold : active_red) : idle_btn));
            dc.SetPen(*wxTRANSPARENT_PEN);
            dc.DrawRectangle(x0 + rx, y0 + ry, rw, rh);
        };

        if (!snes) {
            const int dx = 10, dy = 8;
            draw_box(dx + 7, dy + 0, 7, 7, (m & (1u << 4)) != 0, true);
            draw_box(dx + 7, dy + 14, 7, 7, (m & (1u << 5)) != 0, true);
            draw_box(dx + 0, dy + 7, 7, 7, (m & (1u << 6)) != 0, true);
            draw_box(dx + 14, dy + 7, 7, 7, (m & (1u << 7)) != 0, true);
            draw_box(dx + 7, dy + 7, 7, 7, false);

            draw_box(38, 22, 9, 4, (m & (1u << 2)) != 0);
            draw_box(50, 22, 9, 4, (m & (1u << 3)) != 0);

            draw_box(66, 16, 10, 10, (m & (1u << 1)) != 0);
            draw_box(80, 16, 10, 10, (m & (1u << 0)) != 0);
        } else {
            draw_box(6, 2, 22, 4, (m & (1u << 10)) != 0, true);
            draw_box(pad_w - 28, 2, 22, 4, (m & (1u << 11)) != 0, true);

            const int dx = 10, dy = 14;
            draw_box(dx + 7, dy + 0, 7, 7, (m & (1u << 4)) != 0, true);
            draw_box(dx + 7, dy + 14, 7, 7, (m & (1u << 5)) != 0, true);
            draw_box(dx + 0, dy + 7, 7, 7, (m & (1u << 6)) != 0, true);
            draw_box(dx + 14, dy + 7, 7, 7, (m & (1u << 7)) != 0, true);
            draw_box(dx + 7, dy + 7, 7, 7, false);

            draw_box(42, 28, 10, 4, (m & (1u << 2)) != 0);
            draw_box(56, 28, 10, 4, (m & (1u << 3)) != 0);

            draw_box(86, 12, 8, 8, (m & (1u << 9)) != 0);
            draw_box(77, 21, 8, 8, (m & (1u << 1)) != 0);
            draw_box(95, 21, 8, 8, (m & (1u << 8)) != 0);
            draw_box(86, 30, 8, 8, (m & (1u << 0)) != 0);
        }
    }
}

void MainFrame::update_timer_interval() {
    if (!timer_.IsRunning() || timer_.GetInterval() != 30) timer_.Start(30);
    if (system_ && !paused_) wxWakeUpIdle();
}

void MainFrame::update_window_title() {
    if (!system_) SetTitle("Nespole");
    else SetTitle("Nespole - " + wx_utf8(current_title_));
}

void MainFrame::update_status_bar() {
    auto* sb = GetStatusBar();
    if (!sb) return;
    if (!system_) {
        if (!toast_text_.empty() && Clock::now() < toast_until_) {
            sb->SetStatusText(wx_utf8(toast_text_), 0);
        } else {
            sb->SetStatusText(wxString::Format("%zu cartridges in library", gallery_panel_->total_count()), 0);
        }
        sb->SetStatusText("Idle", 1);
        wxString upd = "Ready";
        if (update_check_) {
            if (const auto& up = update_check_->latest()) upd = "Update v" + wx_utf8(*up);
        }
        sb->SetStatusText(upd, 2);
        sb->SetStatusText(wxString::Format("Audio: %s", audio_.backend()), 3);
        return;
    }

    const bool turbo = is_key_down(settings_.hotkey_fast_forward);
    const int spd = turbo ? settings_.turbo_percent : settings_.speed_percent;
    wxString mode_str = system_->is_snes() ? "SNES"
        : system_->is_fds() ? "FDS"
        : system_->console_model() == ConsoleModel::Famicom ? "Famicom"
        : system_->console_model() == ConsoleModel::NES_PAL ? "NES PAL"
        : system_->console_model() == ConsoleModel::Dendy ? "Dendy" : "NES NTSC";
    if (tas_playback_) {
        mode_str += wxString::Format(" [TAS %zu/%zu]", tas_playback_->position(), tas_playback_->movie().frame_count());
    }

    if (!toast_text_.empty() && Clock::now() < toast_until_) {
        sb->SetStatusText(wx_utf8(toast_text_), 0);
    } else {
        sb->SetStatusText(wx_utf8(current_title_), 0);
    }
    sb->SetStatusText(wxString::Format("%s | %s (%s%d%%)",
        mode_str, paused_ ? "Paused" : "Running", turbo ? "Turbo " : "", spd), 1);
    sb->SetStatusText(wxString::Format("%.1f FPS  (%.2f ms)", measured_fps_, last_frame_ms_), 2);
    sb->SetStatusText(wxString::Format("Slot %d | %s %.0f%%",
        settings_.state_slot, settings_.mute ? "Muted" : "Audio", audio_.fill() * 100.f), 3);
}

void MainFrame::show_toast(std::string msg) {
    toast_text_ = std::move(msg);
    toast_until_ = Clock::now() + std::chrono::milliseconds(2400);
    update_status_bar();
    if (system_) gameplay_canvas_->Refresh(false);
}

void MainFrame::report_error(const wxString& msg) {
    wxMessageBox(msg, "Nespole", wxOK | wxICON_ERROR, this);
    if (GetStatusBar()) SetStatusText(msg);
}

void MainFrame::on_close(wxCloseEvent& ev) {
    if (closing_) { ev.Skip(); return; }
    if (!save_battery(false)) {
        const int res = wxMessageBox("Battery SRAM could not be written. Close Nespole anyway?",
                                     "Unsaved SRAM", wxYES_NO | wxNO_DEFAULT | wxICON_WARNING, this);
        if (res != wxYES) {
            ev.Veto();
            return;
        }
    }
    if (system_ && settings_.auto_resume_state && !tas_playback_ && !effective_rom_id_.empty()) {
        std::error_code ec;
        fs::create_directories(config_home_ / "states", ec);
        write_battery_file(config_home_ / "states" / (effective_rom_id_ + ".auto.nsp"), system_->save_state());
    }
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
#ifdef __linux__
    std::error_code exe_err;
    const auto exe = fs::read_symlink("/proc/self/exe", exe_err);
    if (!exe_err) {
        const auto schemas = exe.parent_path() / "schemas";
        std::error_code sc_err;
        if (fs::exists(schemas / "gschemas.compiled", sc_err)) {
            setenv("GSETTINGS_SCHEMA_DIR", schemas.c_str(), 0);
        }
    }
#endif
    g_launch_request = request;
    char prog[] = "nespole";
    char* argv[]{prog, nullptr};
    int argc = 1;
    return wxEntry(argc, argv);
}

}

wxIMPLEMENT_APP_NO_MAIN(nespole::desktop::NespoleDesktopApp);
