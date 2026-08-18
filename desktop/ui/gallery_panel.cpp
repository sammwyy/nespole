#include "ui/gallery_panel.hpp"
#include "ui/wx_helpers.hpp"

#include <wx/dcbuffer.h>
#include <wx/menu.h>
#include <wx/settings.h>
#include <wx/sizer.h>

#include <algorithm>
#include <cmath>

namespace nespole::desktop {
namespace {

wxBitmap scale_cover_fit(const wxBitmap& src, int max_w, int max_h) {
    if (!src.IsOk() || src.GetWidth() <= 0 || src.GetHeight() <= 0) return wxBitmap();
    const double s = std::min(static_cast<double>(max_w) / src.GetWidth(),
                              static_cast<double>(max_h) / src.GetHeight());
    const int dw = std::max(1, static_cast<int>(std::round(src.GetWidth() * s)));
    const int dh = std::max(1, static_cast<int>(std::round(src.GetHeight() * s)));
    return wxBitmap(src.ConvertToImage().Scale(dw, dh, wxIMAGE_QUALITY_BILINEAR));
}

}

class GalleryGridCanvas final : public wxScrolledWindow {
public:
    GalleryGridCanvas(wxWindow* parent, GalleryPanel& owner)
        : wxScrolledWindow(parent, wxID_ANY, wxDefaultPosition, wxDefaultSize, wxFULL_REPAINT_ON_RESIZE | wxBORDER_THEME),
          owner_(owner) {
        SetBackgroundStyle(wxBG_STYLE_PAINT);
        SetScrollRate(0, 24);
        Bind(wxEVT_PAINT, &GalleryGridCanvas::OnPaint, this);
        Bind(wxEVT_SIZE, [this](wxSizeEvent& ev) { update_virtual_height(); ev.Skip(); });
        Bind(wxEVT_LEFT_DCLICK, &GalleryGridCanvas::OnLeftDClick, this);
    }

    void update_virtual_height() {
        const int cols = std::max(1, (GetClientSize().x - 16) / 168);
        const int rows = (static_cast<int>(owner_.filtered_indices().size()) + cols - 1) / cols;
        SetVirtualSize(GetClientSize().x, rows * 210 + 24);
        Refresh(false);
    }

private:
    void OnLeftDClick(wxMouseEvent& ev) {
        int ux{}, uy{};
        CalcUnscrolledPosition(ev.GetX(), ev.GetY(), &ux, &uy);
        const int cols = std::max(1, (GetClientSize().x - 16) / 168);
        const auto& filt = owner_.filtered_indices();
        for (std::size_t i = 0; i < filt.size(); ++i) {
            const wxRect r(14 + static_cast<int>(i % cols) * 168, 14 + static_cast<int>(i / cols) * 210, 152, 194);
            if (r.Contains(ux, uy)) {
                owner_.activate_filtered_index(i);
                return;
            }
        }
    }

    void OnPaint(wxPaintEvent&) {
        wxAutoBufferedPaintDC dc(this);
        DoPrepareDC(dc);
        const auto sz = GetClientSize();
        int vx{}, vy{};
        CalcUnscrolledPosition(0, 0, &vx, &vy);
        dc.SetBrush(wxBrush(wxSystemSettings::GetColour(wxSYS_COLOUR_WINDOW)));
        dc.SetPen(*wxTRANSPARENT_PEN);
        dc.DrawRectangle(vx, vy, sz.x, sz.y);

        const int cols = std::max(1, (sz.x - 16) / 168);
        const auto& filt = owner_.filtered_indices();
        const auto& games = owner_.games();
        for (std::size_t i = 0; i < filt.size(); ++i) {
            const wxRect r(14 + static_cast<int>(i % cols) * 168, 14 + static_cast<int>(i / cols) * 210, 152, 194);
            if (r.GetBottom() < vy || r.y > vy + sz.y) continue;
            const auto& g = games[filt[i]];
            dc.SetBrush(wxBrush(wxSystemSettings::GetColour(wxSYS_COLOUR_BTNFACE)));
            dc.SetPen(wxPen(wxSystemSettings::GetColour(wxSYS_COLOUR_BTNSHADOW)));
            dc.DrawRectangle(r.x, r.y, r.width, r.height - 28);
            if (const auto* cov = owner_.cover_for(g.rom_id); cov && cov->IsOk()) {
                const auto scaled = scale_cover_fit(*cov, r.width - 8, r.height - 36);
                if (scaled.IsOk()) {
                    dc.DrawBitmap(scaled, r.x + (r.width - scaled.GetWidth()) / 2,
                                  r.y + (r.height - 28 - scaled.GetHeight()) / 2, false);
                }
            }
            dc.SetTextForeground(wxSystemSettings::GetColour(wxSYS_COLOUR_WINDOWTEXT));
            wxString title = wx_utf8(g.title);
            if (title.length() > 18) title = title.Left(16) + "...";
            dc.DrawText(title, r.x + 4, r.GetBottom() - 22);
        }
    }

    GalleryPanel& owner_;
};

GalleryPanel::GalleryPanel(wxWindow* parent, nespole::gui::CoverLoader& cover_loader, Callbacks callbacks)
    : wxPanel(parent, wxID_ANY),
      cover_loader_(cover_loader),
      callbacks_(std::move(callbacks)) {
    auto* root = new wxBoxSizer(wxVERTICAL);

    auto* top_bar = new wxBoxSizer(wxHORIZONTAL);
    search_box_ = new wxSearchCtrl(this, wxID_ANY, wxEmptyString, wxDefaultPosition, {220, -1}, wxTE_PROCESS_ENTER);
    search_box_->SetDescriptiveText("Filter cartridges...");
    search_box_->ShowCancelButton(true);

    wxArrayString systems;
    systems.Add("All Systems");
    systems.Add("Favorites");
    systems.Add("NES");
    systems.Add("FDS");
    console_filter_ = new wxChoice(this, wxID_ANY, wxDefaultPosition, wxDefaultSize, systems);
    console_filter_->SetSelection(0);

    wxArrayString views;
    views.Add("Table View");
    views.Add("Cover Grid");
    view_choice_ = new wxChoice(this, wxID_ANY, wxDefaultPosition, wxDefaultSize, views);
    view_choice_->SetSelection(0);

    summary_label_ = new wxStaticText(this, wxID_ANY, "0 cartridges");

    top_bar->Add(search_box_, 1, wxALIGN_CENTER_VERTICAL | wxRIGHT, 10);
    top_bar->Add(new wxStaticText(this, wxID_ANY, "System:"), 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, 4);
    top_bar->Add(console_filter_, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, 12);
    top_bar->Add(new wxStaticText(this, wxID_ANY, "View:"), 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, 4);
    top_bar->Add(view_choice_, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, 12);
    top_bar->Add(summary_label_, 0, wxALIGN_CENTER_VERTICAL);

    browser_book_ = new wxSimplebook(this, wxID_ANY);
    list_view_ = new wxListView(browser_book_, wxID_ANY, wxDefaultPosition, wxDefaultSize,
                                wxLC_REPORT | wxLC_SINGLE_SEL | wxLC_HRULES);
    list_view_->AppendColumn("Fav", wxLIST_FORMAT_CENTER, 42);
    list_view_->AppendColumn("Title", wxLIST_FORMAT_LEFT, 260);
    list_view_->AppendColumn("System", wxLIST_FORMAT_LEFT, 80);
    list_view_->AppendColumn("Hardware / Mapper", wxLIST_FORMAT_LEFT, 190);
    list_view_->AppendColumn("Size", wxLIST_FORMAT_RIGHT, 80);
    list_view_->AppendColumn("Play Time", wxLIST_FORMAT_LEFT, 95);
    list_view_->AppendColumn("File", wxLIST_FORMAT_LEFT, 220);

    grid_canvas_ = new GalleryGridCanvas(browser_book_, *this);
    browser_book_->AddPage(list_view_, "Table");
    browser_book_->AddPage(grid_canvas_, "Covers");

    root->Add(top_bar, 0, wxEXPAND | wxALL, 8);
    root->Add(browser_book_, 1, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, 8);
    SetSizer(root);

    search_box_->Bind(wxEVT_TEXT, [this](wxCommandEvent&) { apply_filter(); });
    search_box_->Bind(wxEVT_SEARCHCTRL_CANCEL_BTN, [this](wxCommandEvent&) { search_box_->Clear(); apply_filter(); });
    console_filter_->Bind(wxEVT_CHOICE, [this](wxCommandEvent&) { apply_filter(); });
    view_choice_->Bind(wxEVT_CHOICE, [this](wxCommandEvent&) {
        const auto next = view_choice_->GetSelection() == 0 ? GalleryViewMode::ListView : GalleryViewMode::GridCards;
        set_view_mode(next);
        if (callbacks_.on_view_mode_changed) callbacks_.on_view_mode_changed(next);
    });
    list_view_->Bind(wxEVT_LIST_ITEM_ACTIVATED, [this](wxListEvent& ev) {
        if (ev.GetIndex() >= 0) activate_filtered_index(static_cast<std::size_t>(ev.GetIndex()));
    });
    list_view_->Bind(wxEVT_LIST_ITEM_RIGHT_CLICK, [this](wxListEvent& ev) {
        const long idx = ev.GetIndex();
        if (idx < 0 || static_cast<std::size_t>(idx) >= filtered_indices_.size()) return;
        const auto& g = games_[filtered_indices_[static_cast<std::size_t>(idx)]];
        wxMenu menu;
        menu.Append(1, "Play Cartridge");
        menu.Append(2, g.favorite ? "Remove Favorite" : "Mark as Favorite");
        const int cmd = GetPopupMenuSelectionFromUser(menu);
        if (cmd == 1 && callbacks_.on_launch_rom) callbacks_.on_launch_rom(g.path);
        else if (cmd == 2 && callbacks_.on_toggle_favorite) callbacks_.on_toggle_favorite(g);
    });
}

void GalleryPanel::set_games(std::vector<LibraryGame> games, GalleryViewMode mode) {
    games_ = std::move(games);
    set_view_mode(mode);
    apply_filter();
    request_missing_covers();
}

void GalleryPanel::set_view_mode(GalleryViewMode mode) {
    mode_ = mode;
    view_choice_->SetSelection(mode_ == GalleryViewMode::ListView ? 0 : 1);
    browser_book_->SetSelection(mode_ == GalleryViewMode::ListView ? 0 : 1);
    if (mode_ == GalleryViewMode::GridCards) grid_canvas_->update_virtual_height();
    Layout();
}

const wxBitmap* GalleryPanel::cover_for(const std::string& key) const {
    const auto it = covers_.find(key);
    return it == covers_.end() ? nullptr : &it->second;
}

void GalleryPanel::request_missing_covers() {
    for (const auto& g : games_) {
        if (covers_.contains(g.rom_id) || requested_covers_[g.rom_id]) continue;
        if (cover_loader_.request(g.rom_id, g.cover_system, g.title)) requested_covers_[g.rom_id] = true;
    }
}

void GalleryPanel::poll_covers() {
    bool any = false;
    for (auto& res : cover_loader_.take_results()) {
        if (!res.image.rgba.empty()) {
            covers_[res.key] = bitmap_from_rgba(res.image.width, res.image.height, res.image.rgba);
            any = true;
        }
    }
    request_missing_covers();
    if (any && mode_ == GalleryViewMode::GridCards) grid_canvas_->Refresh(false);
}

void GalleryPanel::activate_filtered_index(std::size_t pos) {
    if (pos < filtered_indices_.size() && callbacks_.on_launch_rom)
        callbacks_.on_launch_rom(games_[filtered_indices_[pos]].path);
}

void GalleryPanel::apply_filter() {
    filtered_indices_.clear();
    const auto query_u8 = search_box_->GetValue().utf8_str();
    const std::string needle = lower_str(std::string(query_u8.data(), query_u8.length()));
    const int sys_sel = console_filter_->GetSelection();

    for (std::size_t i = 0; i < games_.size(); ++i) {
        const auto& g = games_[i];
        if (sys_sel == 1 && !g.favorite) continue;
        if (sys_sel == 2 && g.system_label != "NES") continue;
        if (sys_sel == 3 && g.system_label != "FDS") continue;
        if (!needle.empty()) {
            const auto hay = lower_str(g.title + " " + g.filename + " " + g.mapper_label);
            if (hay.find(needle) == std::string::npos) continue;
        }
        filtered_indices_.push_back(i);
    }

    std::sort(filtered_indices_.begin(), filtered_indices_.end(), [&](std::size_t a, std::size_t b) {
        return lower_str(games_[a].title) < lower_str(games_[b].title);
    });

    summary_label_->SetLabel(wxString::Format("%zu / %zu ROMs", filtered_indices_.size(), games_.size()));
    rebuild_list_view();
    if (mode_ == GalleryViewMode::GridCards) grid_canvas_->update_virtual_height();
}

void GalleryPanel::rebuild_list_view() {
    list_view_->Freeze();
    list_view_->DeleteAllItems();
    for (std::size_t row = 0; row < filtered_indices_.size(); ++row) {
        const auto& g = games_[filtered_indices_[row]];
        const long item = list_view_->InsertItem(static_cast<long>(row), g.favorite ? "*" : "");
        list_view_->SetItem(item, 1, wx_utf8(g.title));
        list_view_->SetItem(item, 2, wx_utf8(g.system_label));
        list_view_->SetItem(item, 3, wx_utf8(g.mapper_label));
        list_view_->SetItem(item, 4, wxString::Format("%zu KiB", std::max<std::size_t>(1, g.size_bytes / 1024)));
        list_view_->SetItem(item, 5, wx_utf8(format_duration_short(g.play_seconds)));
        list_view_->SetItem(item, 6, wx_utf8(g.filename));
    }
    list_view_->Thaw();
}

}
