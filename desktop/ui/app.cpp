#include "ui/app.hpp"
#include "cli/png.hpp"
#include "common/rom_id.hpp"
#include "common/rom_size.hpp"
#include "files/battery_file.hpp"
#include "files/mods.hpp"
#include "files/patch_file.hpp"
#include "nes/nes.hpp"
#include "services/audio.hpp"
#include "ui/wx_helpers.hpp"
#include "version.hpp"

#include <wx/app.h>
#include <wx/dcbuffer.h>
#include <wx/dcclient.h>
#include <wx/filedlg.h>
#include <wx/menu.h>
#include <wx/msgdlg.h>
#include <wx/sizer.h>
#include <wx/timer.h>
#include <wx/wx.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <memory>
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
    IdSaveScreenshot,
    IdPause,
    IdSoftReset,
    IdHardPower,
    IdFullScreen,
    IdIntegerScale,
    IdAspectRatio,
    IdSmoothFilter,
    IdMuteAudio,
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

class MainFrame final : public wxFrame {
public:
    explicit MainFrame(const DesktopLaunchRequest& req);
    ~MainFrame() override { timer_.Stop(); }

    bool open_rom(const fs::path& file, const std::vector<fs::path>& cli_patches = {});
    void draw_gameplay(wxDC& dc, const wxSize& size);
    void handle_key(int key, bool down);
    void clear_keys() { keys_down_.clear(); }
    void apply_launch_post_actions(const DesktopLaunchRequest& req);

private:
    friend class GameplayCanvas;

    void create_menus();
    void sync_menu_checks();
    void prompt_open_rom();
    void save_screenshot_dialog();
    bool save_battery(bool interactive);
    void set_paused(bool p);
    void reset_or_power(bool hard);
    std::uint16_t compute_input_mask() const;
    bool is_key_down(int key) const;
    void on_timer(wxTimerEvent&);
    void on_close(wxCloseEvent&);

    fs::path config_home_{config_dir()};
    fs::path settings_file_{config_home_ / "desktop_settings.json"};
    DesktopSettings settings_;
    gui::Audio audio_;
    GameplayCanvas* canvas_{};
    wxMenuBar* menu_bar_{};

    std::unique_ptr<System> system_;
    BatteryFile battery_file_;
    fs::path current_rom_path_;
    std::string current_title_;
    std::unordered_map<int, bool> keys_down_;

    wxTimer timer_;
    Clock::time_point last_tick_{Clock::now()};
    double frame_accum_{};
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
        ev.Skip();
        return;
    }
    owner_.handle_key(ev.GetKeyCode(), ev.GetEventType() == wxEVT_KEY_DOWN);
}

MainFrame::MainFrame(const DesktopLaunchRequest& req)
    : wxFrame(nullptr, wxID_ANY, "Nespole", wxDefaultPosition, {900, 720}),
      audio_(req.null_audio),
      timer_(this) {
    SetMinSize({540, 440});
    settings_.load(settings_file_);

    create_menus();
    auto* sizer = new wxBoxSizer(wxVERTICAL);
    canvas_ = new GameplayCanvas(*this);
    sizer->Add(canvas_, 1, wxEXPAND);
    SetSizer(sizer);

    CreateStatusBar(2);
    SetStatusText("Ready", 0);

    sync_menu_checks();
    Bind(wxEVT_TIMER, &MainFrame::on_timer, this);
    Bind(wxEVT_CLOSE_WINDOW, &MainFrame::on_close, this);
    timer_.Start(16);
}

void MainFrame::create_menus() {
    menu_bar_ = new wxMenuBar;

    auto* file_menu = new wxMenu;
    file_menu->Append(IdOpenRom, "&Open ROM...\tCtrl+O");
    file_menu->Append(IdSaveScreenshot, "Save &Screenshot...\tF12");
    file_menu->AppendSeparator();
    file_menu->Append(wxID_EXIT, "E&xit\tAlt+F4");

    auto* emu_menu = new wxMenu;
    emu_menu->AppendCheckItem(IdPause, "&Pause\tEsc");
    emu_menu->Append(IdSoftReset, "&Soft Reset\tCtrl+R");
    emu_menu->Append(IdHardPower, "&Power Cycle\tCtrl+Shift+R");

    auto* video_menu = new wxMenu;
    video_menu->AppendCheckItem(IdFullScreen, "&Fullscreen\tF11");
    video_menu->AppendSeparator();
    video_menu->AppendCheckItem(IdAspectRatio, "8:7 NTSC &Aspect Ratio");
    video_menu->AppendCheckItem(IdIntegerScale, "&Integer Pixel Scaling");
    video_menu->AppendCheckItem(IdSmoothFilter, "&Bilinear Filter");

    auto* audio_menu = new wxMenu;
    audio_menu->AppendCheckItem(IdMuteAudio, "&Mute Audio\tCtrl+M");

    auto* help_menu = new wxMenu;
    help_menu->Append(wxID_ABOUT, "&About Nespole");

    menu_bar_->Append(file_menu, "&File");
    menu_bar_->Append(emu_menu, "&Emulation");
    menu_bar_->Append(video_menu, "&Video");
    menu_bar_->Append(audio_menu, "&Audio");
    menu_bar_->Append(help_menu, "&Help");
    SetMenuBar(menu_bar_);

    Bind(wxEVT_MENU, [this](wxCommandEvent&) { prompt_open_rom(); }, IdOpenRom);
    Bind(wxEVT_MENU, [this](wxCommandEvent&) { save_screenshot_dialog(); }, IdSaveScreenshot);
    Bind(wxEVT_MENU, [this](wxCommandEvent&) { Close(); }, wxID_EXIT);
    Bind(wxEVT_MENU, [this](wxCommandEvent&) { if (system_) set_paused(!paused_); }, IdPause);
    Bind(wxEVT_MENU, [this](wxCommandEvent&) { reset_or_power(false); }, IdSoftReset);
    Bind(wxEVT_MENU, [this](wxCommandEvent&) { reset_or_power(true); }, IdHardPower);
    Bind(wxEVT_MENU, [this](wxCommandEvent&) {
        ShowFullScreen(!IsFullScreen(), wxFULLSCREEN_NOBORDER | wxFULLSCREEN_NOCAPTION);
        sync_menu_checks();
    }, IdFullScreen);
    Bind(wxEVT_MENU, [this](wxCommandEvent& e) {
        settings_.aspect_ratio = e.IsChecked();
        settings_.save(settings_file_);
        canvas_->Refresh(false);
    }, IdAspectRatio);
    Bind(wxEVT_MENU, [this](wxCommandEvent& e) {
        settings_.integer_scale = e.IsChecked();
        settings_.save(settings_file_);
        canvas_->Refresh(false);
    }, IdIntegerScale);
    Bind(wxEVT_MENU, [this](wxCommandEvent& e) {
        settings_.smooth_filter = e.IsChecked();
        settings_.save(settings_file_);
        canvas_->Refresh(false);
    }, IdSmoothFilter);
    Bind(wxEVT_MENU, [this](wxCommandEvent& e) {
        settings_.mute = e.IsChecked();
        settings_.save(settings_file_);
    }, IdMuteAudio);
    Bind(wxEVT_MENU, [this](wxCommandEvent&) {
        wxMessageBox(wxString("Nespole ") + NESPOLE_VERSION + "\nNES / Famicom emulator.",
                     "About Nespole", wxOK | wxICON_INFORMATION, this);
    }, wxID_ABOUT);
}

void MainFrame::sync_menu_checks() {
    if (!menu_bar_) return;
    const bool loaded = system_ != nullptr;
    menu_bar_->Enable(IdSaveScreenshot, loaded);
    menu_bar_->Enable(IdPause, loaded);
    menu_bar_->Enable(IdSoftReset, loaded);
    menu_bar_->Enable(IdHardPower, loaded);
    menu_bar_->Check(IdPause, paused_);
    menu_bar_->Check(IdFullScreen, IsFullScreen());
    menu_bar_->Check(IdAspectRatio, settings_.aspect_ratio);
    menu_bar_->Check(IdIntegerScale, settings_.integer_scale);
    menu_bar_->Check(IdSmoothFilter, settings_.smooth_filter);
    menu_bar_->Check(IdMuteAudio, settings_.mute);
}

bool MainFrame::open_rom(const fs::path& file, const std::vector<fs::path>& cli_patches) {
    auto raw_bytes = read_file_bytes(file, max_rom_file_size);
    if (raw_bytes.empty()) {
        wxMessageBox("Could not read ROM file: " + wx_from_path(file), "Nespole", wxOK | wxICON_ERROR, this);
        return false;
    }
    if (!save_battery(true)) return false;

    auto working = raw_bytes;
    std::string err;
    for (const auto& pfile : cli_patches) {
        auto patched = apply_patch_file(working, pfile, err);
        if (!patched) {
            wxMessageBox(wx_utf8(err), "Nespole", wxOK | wxICON_ERROR, this);
            return false;
        }
        working = std::move(*patched);
    }

    auto next = std::make_unique<nes::Nes>();
    const std::span<const std::uint8_t> orig_span = working != raw_bytes ? std::span<const std::uint8_t>(raw_bytes) : std::span<const std::uint8_t>{};
    if (!next->load_patched_rom(working, orig_span, err)) {
        wxMessageBox(wx_utf8(err), "Nespole", wxOK | wxICON_ERROR, this);
        return false;
    }

    fs::path sram_path = file;
    sram_path += ".sav";
    BatteryFile battery(std::move(sram_path), *next);
    if (!battery.load(*next)) {
        wxMessageBox("Corrupt or mismatched SRAM save file.", "Nespole", wxOK | wxICON_ERROR, this);
        return false;
    }

    battery_file_ = std::move(battery);
    system_ = std::move(next);
    current_rom_path_ = file;
    current_title_ = path_utf8(file.stem());
    paused_ = false;
    frame_accum_ = 0;
    keys_down_.clear();
    audio_.flush();

    SetTitle("Nespole - " + wx_utf8(current_title_));
    SetStatusText(wx_utf8(current_title_), 0);
    SetStatusText("Running", 1);
    sync_menu_checks();
    canvas_->SetFocus();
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
    wxFileDialog dlg(this, "Open NES Cartridge", wxEmptyString, wxEmptyString,
                     "NES ROMs (*.nes)|*.nes|All files (*.*)|*.*", wxFD_OPEN | wxFD_FILE_MUST_EXIST);
    if (dlg.ShowModal() == wxID_OK) open_rom(path_from_wx(dlg.GetPath()));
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
    if (down && k == WXK_ESCAPE && system_) set_paused(!paused_);
    else if (down && k == WXK_F11) {
        ShowFullScreen(!IsFullScreen(), wxFULLSCREEN_NOBORDER | wxFULLSCREEN_NOCAPTION);
        sync_menu_checks();
    } else if (down && k == WXK_F12) {
        save_screenshot_dialog();
    }
}

bool MainFrame::is_key_down(int key) const {
    if (key <= 0) return false;
    const auto it = keys_down_.find(normalize_wx_key(key));
    return it != keys_down_.end() && it->second;
}

std::uint16_t MainFrame::compute_input_mask() const {
    std::uint16_t mask = 0;
    for (std::size_t i = 0; i < settings_.nes_keys.size(); ++i) {
        if (is_key_down(settings_.nes_keys[i])) mask |= static_cast<std::uint16_t>(1u << i);
    }
    return mask;
}

void MainFrame::on_timer(wxTimerEvent&) {
    const auto now = Clock::now();
    const double elapsed = std::chrono::duration<double>(now - last_tick_).count();
    last_tick_ = now;
    if (!system_ || paused_ || closing_) return;

    audio_.control(settings_.mute ? 0.f : static_cast<float>(settings_.volume),
                   static_cast<float>(settings_.speed_percent / 100.0),
                   system_->sample_rate());

    frame_accum_ += std::min(elapsed, 0.05) * system_->frame_rate() * (settings_.speed_percent / 100.0);
    unsigned ran = 0;
    while (frame_accum_ >= 1.0 && ran < 4) {
        system_->set_input(0, compute_input_mask());
        system_->run_frame();
        audio_.push(system_->audio_samples(), system_->sample_channels());
        frame_accum_ -= 1.0;
        ++ran;
    }
    if (ran > 0) canvas_->Refresh(false);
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
    if (settings_.integer_scale && scale >= 1.0) scale = std::floor(scale);
    const int dw = std::max(1, static_cast<int>(std::round(logical_w * scale)));
    const int dh = std::max(1, static_cast<int>(std::round(h * scale)));

    const wxBitmap scaled(img.Scale(dw, dh, settings_.smooth_filter ? wxIMAGE_QUALITY_BILINEAR : wxIMAGE_QUALITY_NORMAL));
    dc.DrawBitmap(scaled, (size.x - dw) / 2, (size.y - dh) / 2, false);
}

void MainFrame::on_close(wxCloseEvent& ev) {
    if (closing_) { ev.Skip(); return; }
    save_battery(false);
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
