#include "ui/gallery_panel.hpp"
#include "ui/wx_helpers.hpp"

#include <wx/clipbrd.h>
#include <wx/dcbuffer.h>
#include <wx/dcmemory.h>
#include <wx/menu.h>
#include <wx/msgdlg.h>
#include <wx/settings.h>
#include <wx/sizer.h>
#include <wx/statbox.h>
#include <wx/utils.h>

#include <algorithm>
#include <cmath>

namespace nespole::desktop {
namespace {

wxBitmap make_placeholder_cover(int w, int h, const wxString& badge) {
    wxBitmap bmp(w, h, 24);
    wxMemoryDC dc(bmp);
    const wxColour bg = wxSystemSettings::GetColour(wxSYS_COLOUR_BTNFACE);
    const wxColour border = wxSystemSettings::GetColour(wxSYS_COLOUR_BTNSHADOW);
    const wxColour fg = wxSystemSettings::GetColour(wxSYS_COLOUR_BTNTEXT);
    dc.SetBrush(wxBrush(bg));
    dc.SetPen(wxPen(border));
    dc.DrawRectangle(0, 0, w, h);
    auto font = dc.GetFont();
    font.SetWeight(wxFONTWEIGHT_BOLD);
    dc.SetFont(font);
    dc.SetTextForeground(fg);
    const auto ext = dc.GetTextExtent(badge);
    dc.DrawText(badge, (w - ext.x) / 2, (h - ext.y) / 2);
    dc.SelectObject(wxNullBitmap);
    return bmp;
}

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
    explicit GalleryGridCanvas(wxWindow* parent, GalleryPanel& owner)
        : wxScrolledWindow(parent, wxID_ANY, wxDefaultPosition, wxDefaultSize,
                           wxFULL_REPAINT_ON_RESIZE | wxWANTS_CHARS | wxBORDER_THEME),
          owner_(owner) {
        SetBackgroundStyle(wxBG_STYLE_PAINT);
        ShowScrollbars(wxSHOW_SB_NEVER, wxSHOW_SB_NEVER);
        SetScrollRate(0, 24);

        Bind(wxEVT_PAINT, &GalleryGridCanvas::OnPaint, this);
        Bind(wxEVT_SIZE, [this](wxSizeEvent& ev) { update_virtual_height(); ev.Skip(); });
        Bind(wxEVT_LEFT_DOWN, &GalleryGridCanvas::OnLeftDown, this);
        Bind(wxEVT_LEFT_DCLICK, &GalleryGridCanvas::OnLeftDClick, this);
        Bind(wxEVT_RIGHT_UP, &GalleryGridCanvas::OnRightUp, this);
        Bind(wxEVT_KEY_DOWN, &GalleryGridCanvas::OnKeyDown, this);
    }

    void update_virtual_height() {
        const auto m = metrics();
        const int count = static_cast<int>(owner_.filtered_indices().size());
        const auto sz = GetClientSize();
        if (count == 0) {
            ShowScrollbars(wxSHOW_SB_NEVER, wxSHOW_SB_NEVER);
            SetVirtualSize(0, 0);
            Refresh(false);
            return;
        }
        const int rows = (count + m.cols - 1) / m.cols;
        const int total_h = m.pad * 2 + rows * (m.card_h + m.gap);
        const bool need_v = total_h > sz.y;
        ShowScrollbars(wxSHOW_SB_NEVER, need_v ? wxSHOW_SB_DEFAULT : wxSHOW_SB_NEVER);
        SetVirtualSize(sz.x, need_v ? total_h : 0);
        Refresh(false);
    }

private:
    struct GridMetrics {
        int card_w{152}, card_h{196}, gap{16}, pad{14}, cols{1};
    };

    GridMetrics metrics() const {
        GridMetrics m;
        if (owner_.card_zoom() == 0) { m.card_w = 122; m.card_h = 162; }
        else if (owner_.card_zoom() == 2) { m.card_w = 188; m.card_h = 238; }
        const int avail = std::max(1, GetClientSize().x - m.pad * 2 + m.gap);
        m.cols = std::max(1, avail / (m.card_w + m.gap));
        return m;
    }

    wxRect card_rect(int index, const GridMetrics& m) const {
        return {
            m.pad + (index % m.cols) * (m.card_w + m.gap),
            m.pad + (index / m.cols) * (m.card_h + m.gap),
            m.card_w,
            m.card_h
        };
    }

    int hit_test(const wxPoint& pt) const {
        int ux{}, uy{};
        CalcUnscrolledPosition(pt.x, pt.y, &ux, &uy);
        const auto m = metrics();
        const int count = static_cast<int>(owner_.filtered_indices().size());
        for (int i = 0; i < count; ++i) {
            if (card_rect(i, m).Contains(ux, uy)) return i;
        }
        return -1;
    }

    void OnLeftDown(wxMouseEvent& ev) {
        SetFocus();
        const int idx = hit_test(ev.GetPosition());
        if (idx >= 0) owner_.select_filtered_index(static_cast<std::size_t>(idx));
    }

    void OnLeftDClick(wxMouseEvent& ev) {
        const int idx = hit_test(ev.GetPosition());
        if (idx >= 0) owner_.activate_filtered_index(static_cast<std::size_t>(idx));
    }

    void OnRightUp(wxMouseEvent& ev) {
        const int idx = hit_test(ev.GetPosition());
        const wxPoint panel_pt = owner_.ScreenToClient(ClientToScreen(ev.GetPosition()));
        if (idx >= 0) {
            owner_.select_filtered_index(static_cast<std::size_t>(idx));
            owner_.show_context_menu_for(static_cast<std::size_t>(idx), panel_pt);
        } else {
            owner_.show_empty_context_menu(panel_pt);
        }
    }

    void OnKeyDown(wxKeyEvent& ev) {
        const auto& filt = owner_.filtered_indices();
        if (filt.empty()) { ev.Skip(); return; }
        int cur = owner_.selected_filtered_index() ? static_cast<int>(*owner_.selected_filtered_index()) : 0;
        const auto m = metrics();
        switch (ev.GetKeyCode()) {
        case WXK_RETURN:
        case WXK_NUMPAD_ENTER:
            owner_.activate_filtered_index(static_cast<std::size_t>(cur));
            return;
        case WXK_LEFT: cur = std::max(0, cur - 1); break;
        case WXK_RIGHT: cur = std::min(static_cast<int>(filt.size()) - 1, cur + 1); break;
        case WXK_UP: cur = std::max(0, cur - m.cols); break;
        case WXK_DOWN: cur = std::min(static_cast<int>(filt.size()) - 1, cur + m.cols); break;
        default: ev.Skip(); return;
        }
        owner_.select_filtered_index(static_cast<std::size_t>(cur));
    }

    void OnPaint(wxPaintEvent&) {
        wxAutoBufferedPaintDC dc(this);
        DoPrepareDC(dc);
        const auto sz = GetClientSize();
        int vx{}, vy{};
        CalcUnscrolledPosition(0, 0, &vx, &vy);

        const wxColour win_bg = wxSystemSettings::GetColour(wxSYS_COLOUR_WINDOW);
        const wxColour face_bg = wxSystemSettings::GetColour(wxSYS_COLOUR_BTNFACE);
        const wxColour border_col = wxSystemSettings::GetColour(wxSYS_COLOUR_BTNSHADOW);
        const wxColour sel_bg = wxSystemSettings::GetColour(wxSYS_COLOUR_HIGHLIGHT);
        const wxColour sel_fg = wxSystemSettings::GetColour(wxSYS_COLOUR_HIGHLIGHTTEXT);
        const wxColour txt_fg = wxSystemSettings::GetColour(wxSYS_COLOUR_WINDOWTEXT);

        dc.SetBrush(wxBrush(win_bg));
        dc.SetPen(*wxTRANSPARENT_PEN);
        dc.DrawRectangle(vx, vy, sz.x, sz.y);

        const auto& filt = owner_.filtered_indices();
        if (filt.empty()) {
            dc.SetTextForeground(txt_fg);
            const wxString msg = "No cartridges in view. Use 'Open ROM...' or 'Add Folder...' above.";
            const auto ext = dc.GetTextExtent(msg);
            dc.DrawText(msg, (sz.x - ext.x) / 2, vy + (sz.y - ext.y) / 2);
            return;
        }

        const auto m = metrics();
        const auto& games = owner_.games();
        const auto sel = owner_.selected_filtered_index();
        const auto bopts = owner_.badge_options();

        if (!badge_font_.IsOk()) {
            badge_font_ = dc.GetFont();
            badge_font_.SetPointSize(std::max(7, badge_font_.GetPointSize() - 2));
            badge_font_.SetWeight(wxFONTWEIGHT_BOLD);
        }
        const wxFont base_font = GetFont();

        for (std::size_t i = 0; i < filt.size(); ++i) {
            const wxRect r = card_rect(static_cast<int>(i), m);
            if (r.GetBottom() < vy || r.y > vy + sz.y) continue;

            const bool is_sel = sel && *sel == i;
            const auto& g = games[filt[i]];

            const wxRect art_box(r.x, r.y, r.width, r.height - 30);
            wxRect thumb_drawn = art_box;

            if (const auto* scaled = owner_.scaled_cover_for(g.rom_id, art_box.width - 4, art_box.height - 4);
                scaled && scaled->IsOk()) {
                thumb_drawn = {
                    art_box.x + (art_box.width - scaled->GetWidth()) / 2,
                    art_box.y + (art_box.height - scaled->GetHeight()) / 2,
                    scaled->GetWidth(),
                    scaled->GetHeight()
                };
                dc.DrawBitmap(*scaled, thumb_drawn.x, thumb_drawn.y, false);
            } else {
                thumb_drawn = {art_box.x + 8, art_box.y + 4, art_box.width - 16, art_box.height - 8};
                dc.SetBrush(wxBrush(face_bg));
                dc.SetPen(wxPen(border_col));
                dc.DrawRectangle(thumb_drawn);
                dc.SetFont(base_font);
                dc.SetTextForeground(txt_fg);
                const wxString ph = wx_utf8(g.console_tag.empty() ? "ROM" : g.console_tag);
                const auto pext = dc.GetTextExtent(ph);
                dc.DrawText(ph, thumb_drawn.x + (thumb_drawn.width - pext.x) / 2,
                            thumb_drawn.y + (thumb_drawn.height - pext.y) / 2);
            }

            if (is_sel) {
                dc.SetBrush(*wxTRANSPARENT_BRUSH);
                dc.SetPen(wxPen(sel_bg, 2));
                dc.DrawRectangle(thumb_drawn.x - 2, thumb_drawn.y - 2,
                                 thumb_drawn.width + 4, thumb_drawn.height + 4);
            }

            const std::string* tag_ptrs[3]{};
            int tag_count = 0;
            if (bopts.show_console && !g.console_tag.empty()) tag_ptrs[tag_count++] = &g.console_tag;
            if (bopts.show_region && !g.region_tag.empty()) tag_ptrs[tag_count++] = &g.region_tag;
            if (bopts.show_mapper && !g.mapper_tag.empty()) tag_ptrs[tag_count++] = &g.mapper_tag;

            if (tag_count > 0) {
                dc.SetFont(badge_font_);
                int bx = thumb_drawn.x + 4;
                const int by = thumb_drawn.y + 4;
                for (int ti = 0; ti < tag_count; ++ti) {
                    const wxString ts = wx_utf8(*tag_ptrs[ti]);
                    const auto ext = dc.GetTextExtent(ts);
                    const int bw = ext.x + 6;
                    const int bh = ext.y + 2;
                    if (bx + bw > thumb_drawn.GetRight() - 2) break;
                    dc.SetBrush(wxBrush(wxColour(22, 24, 28)));
                    dc.SetPen(wxPen(wxColour(95, 100, 110)));
                    dc.DrawRectangle(bx, by, bw, bh);
                    dc.SetTextForeground(*wxWHITE);
                    dc.DrawText(ts, bx + 3, by + 1);
                    bx += bw + 3;
                }
                dc.SetFont(base_font);
            }

            const wxRect text_rect(r.x, art_box.GetBottom() + 4, r.width, 24);
            dc.SetClippingRegion(text_rect);
            dc.SetTextForeground(is_sel ? sel_bg : txt_fg);
            wxString title = (g.favorite ? "* " : "") + wx_utf8(g.title);
            auto text_ext = dc.GetTextExtent(title);
            if (text_ext.x > text_rect.width && title.length() > 4) {
                std::size_t lo = 4;
                std::size_t hi = title.length();
                while (lo < hi) {
                    const std::size_t mid = (lo + hi + 1) / 2;
                    if (dc.GetTextExtent(title.Left(mid) + "...").x <= text_rect.width) lo = mid;
                    else hi = mid - 1;
                }
                title = title.Left(lo) + "...";
                text_ext = dc.GetTextExtent(title);
            }
            dc.DrawText(title, text_rect.x + std::max(0, (text_rect.width - text_ext.x) / 2), text_rect.y + 2);
            dc.DestroyClippingRegion();
        }
    }

    wxFont badge_font_;
    GalleryPanel& owner_;
};

GalleryPanel::GalleryPanel(wxWindow* parent, nespole::gui::CoverLoader& cover_loader, Callbacks callbacks)
    : wxPanel(parent, wxID_ANY),
      cover_loader_(cover_loader),
      callbacks_(std::move(callbacks)) {
    auto* root = new wxBoxSizer(wxVERTICAL);

    auto* top_bar = new wxBoxSizer(wxHORIZONTAL);
    search_box_ = new wxSearchCtrl(this, wxID_ANY, wxEmptyString, wxDefaultPosition, {220, -1}, wxTE_PROCESS_ENTER);
    search_box_->SetDescriptiveText("Filter by title, file, or mapper...");
    search_box_->ShowCancelButton(true);

    wxArrayString systems;
    systems.Add("All Systems");
    systems.Add("Favorites");
    systems.Add("NES");
    systems.Add("Famicom");
    systems.Add("FDS");
    systems.Add("SNES");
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

    splitter_ = new wxSplitterWindow(this, wxID_ANY, wxDefaultPosition, wxDefaultSize,
                                     wxSP_LIVE_UPDATE | wxSP_3DSASH);
    splitter_->SetMinimumPaneSize(220);
    splitter_->SetSashGravity(1.0);

    browser_book_ = new wxSimplebook(splitter_, wxID_ANY);

    list_view_ = new wxListView(browser_book_, wxID_ANY, wxDefaultPosition, wxDefaultSize,
                                wxLC_REPORT | wxLC_SINGLE_SEL | wxLC_HRULES);
    list_view_->AppendColumn("Fav", wxLIST_FORMAT_CENTER, 42);
    list_view_->AppendColumn("Title", wxLIST_FORMAT_LEFT, 250);
    list_view_->AppendColumn("System", wxLIST_FORMAT_LEFT, 85);
    list_view_->AppendColumn("Hardware / Mapper", wxLIST_FORMAT_LEFT, 190);
    list_view_->AppendColumn("Size", wxLIST_FORMAT_RIGHT, 80);
    list_view_->AppendColumn("Play Time", wxLIST_FORMAT_LEFT, 95);
    list_view_->AppendColumn("File", wxLIST_FORMAT_LEFT, 220);

    grid_canvas_ = new GalleryGridCanvas(browser_book_, *this);

    empty_panel_ = new wxPanel(browser_book_, wxID_ANY, wxDefaultPosition, wxDefaultSize, wxBORDER_THEME);
    auto* empty_sizer = new wxBoxSizer(wxVERTICAL);
    empty_sizer->AddStretchSpacer(1);
    auto* empty_lbl = new wxStaticText(empty_panel_, wxID_ANY,
        "No cartridges in view.\nUse File > Open Cartridge (Ctrl+O) or Add Folder to populate your library.",
        wxDefaultPosition, wxDefaultSize, wxALIGN_CENTRE_HORIZONTAL);
    empty_sizer->Add(empty_lbl, 0, wxALIGN_CENTER_HORIZONTAL | wxALL, 20);
    empty_sizer->AddStretchSpacer(1);
    empty_panel_->SetSizer(empty_sizer);
    empty_panel_->Bind(wxEVT_RIGHT_UP, [this](wxMouseEvent& ev) {
        show_empty_context_menu(ScreenToClient(empty_panel_->ClientToScreen(ev.GetPosition())));
    });

    browser_book_->AddPage(list_view_, "Table");
    browser_book_->AddPage(grid_canvas_, "Covers");
    browser_book_->AddPage(empty_panel_, "Empty");

    inspector_panel_ = new wxPanel(splitter_, wxID_ANY);
    auto* insp_sizer = new wxBoxSizer(wxVERTICAL);
    auto* insp_box = new wxStaticBoxSizer(wxVERTICAL, inspector_panel_, "Cartridge Inspector");

    insp_cover_ = new wxStaticBitmap(inspector_panel_, wxID_ANY, make_placeholder_cover(190, 150, "No Selection"));
    insp_title_ = new wxStaticText(inspector_panel_, wxID_ANY, "Select a cartridge", wxDefaultPosition, {230, -1});
    auto tfont = insp_title_->GetFont();
    tfont.SetWeight(wxFONTWEIGHT_BOLD);
    insp_title_->SetFont(tfont);

    insp_meta_ = new wxStaticText(inspector_panel_, wxID_ANY, "Double-click any row to start playing,\nor select a row to inspect details.");
    insp_path_ = new wxStaticText(inspector_panel_, wxID_ANY, "", wxDefaultPosition, {230, -1}, wxST_ELLIPSIZE_MIDDLE);

    btn_play_ = new wxButton(inspector_panel_, wxID_ANY, "Play Cartridge");
    btn_fav_ = new wxButton(inspector_panel_, wxID_ANY, "Toggle Favorite");
    btn_cheats_ = new wxButton(inspector_panel_, wxID_ANY, "Cheats && Notes...");
    btn_mods_ = new wxButton(inspector_panel_, wxID_ANY, "Patches / Mods...");
    btn_extract_ = new wxButton(inspector_panel_, wxID_ANY, "Disassemble && Extract...");

    insp_box->Add(insp_cover_, 0, wxALIGN_CENTER_HORIZONTAL | wxALL, 8);
    insp_box->Add(insp_title_, 0, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, 6);
    insp_box->Add(insp_meta_, 0, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, 6);
    insp_box->Add(insp_path_, 0, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, 10);
    insp_box->Add(btn_play_, 0, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, 6);
    insp_box->Add(btn_fav_, 0, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, 4);
    insp_box->Add(btn_cheats_, 0, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, 4);
    insp_box->Add(btn_mods_, 0, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, 4);
    insp_box->Add(btn_extract_, 0, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, 6);
    insp_box->AddStretchSpacer(1);

    insp_sizer->Add(insp_box, 1, wxEXPAND | wxLEFT, 6);
    inspector_panel_->SetSizer(insp_sizer);

    splitter_->SplitVertically(browser_book_, inspector_panel_, -275);

    root->Add(top_bar, 0, wxEXPAND | wxALL, 8);
    root->Add(splitter_, 1, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, 8);
    SetSizer(root);

    search_box_->Bind(wxEVT_TEXT, [this](wxCommandEvent&) { apply_filter(); });
    search_box_->Bind(wxEVT_SEARCHCTRL_CANCEL_BTN, [this](wxCommandEvent&) {
        search_box_->Clear();
        apply_filter();
    });
    console_filter_->Bind(wxEVT_CHOICE, [this](wxCommandEvent&) { apply_filter(); });
    view_choice_->Bind(wxEVT_CHOICE, [this](wxCommandEvent&) {
        const auto next = view_choice_->GetSelection() == 0 ? GalleryViewMode::ListView : GalleryViewMode::GridCards;
        set_view_mode(next);
        if (callbacks_.on_view_mode_changed) callbacks_.on_view_mode_changed(next);
    });

    list_view_->Bind(wxEVT_LIST_ITEM_SELECTED, [this](wxListEvent& ev) {
        const long idx = ev.GetIndex();
        if (idx >= 0) select_filtered_index(static_cast<std::size_t>(idx));
    });
    list_view_->Bind(wxEVT_LIST_ITEM_ACTIVATED, [this](wxListEvent& ev) {
        const long idx = ev.GetIndex();
        if (idx >= 0) activate_filtered_index(static_cast<std::size_t>(idx));
    });
    list_view_->Bind(wxEVT_LIST_ITEM_RIGHT_CLICK, [this](wxListEvent& ev) {
        const long idx = ev.GetIndex();
        if (idx >= 0) {
            select_filtered_index(static_cast<std::size_t>(idx));
            show_context_menu_for(static_cast<std::size_t>(idx),
                                  ScreenToClient(list_view_->ClientToScreen(ev.GetPoint())));
        }
    });
    list_view_->Bind(wxEVT_RIGHT_UP, [this](wxMouseEvent& ev) {
        int flags = 0;
        const long hit = list_view_->HitTest(ev.GetPosition(), flags);
        if (hit < 0) {
            show_empty_context_menu(ScreenToClient(list_view_->ClientToScreen(ev.GetPosition())));
        } else {
            ev.Skip();
        }
    });
    list_view_->Bind(wxEVT_LIST_COL_CLICK, [this](wxListEvent& ev) {
        const int col = ev.GetColumn();
        if (col < 0) return;
        if (sort_col_ == col) sort_asc_ = !sort_asc_;
        else { sort_col_ = col; sort_asc_ = true; }
        apply_filter();
    });

    btn_play_->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) {
        if (selected_filtered_) activate_filtered_index(*selected_filtered_);
    });
    btn_fav_->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) {
        if (selected_filtered_ && *selected_filtered_ < filtered_indices_.size() && callbacks_.on_toggle_favorite)
            callbacks_.on_toggle_favorite(games_[filtered_indices_[*selected_filtered_]]);
    });
    btn_cheats_->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) {
        if (selected_filtered_ && *selected_filtered_ < filtered_indices_.size() && callbacks_.on_manage_cheats)
            callbacks_.on_manage_cheats(games_[filtered_indices_[*selected_filtered_]]);
    });
    btn_mods_->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) {
        if (selected_filtered_ && *selected_filtered_ < filtered_indices_.size() && callbacks_.on_manage_mods)
            callbacks_.on_manage_mods(games_[filtered_indices_[*selected_filtered_]]);
    });
    btn_extract_->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) {
        if (selected_filtered_ && *selected_filtered_ < filtered_indices_.size() && callbacks_.on_extract_rom)
            callbacks_.on_extract_rom(games_[filtered_indices_[*selected_filtered_]]);
    });

    refresh_inspector();
}

void GalleryPanel::set_games(std::vector<LibraryGame> games, GalleryViewMode mode, int card_zoom) {
    for (auto& g : games) {
        if (g.search_key.empty()) {
            g.search_key = lower_str(g.title + " " + g.filename + " " + g.mapper_label);
        }
    }
    games_ = std::move(games);
    next_cover_req_idx_ = 0;
    cached_insp_rom_id_.clear();
    card_zoom_ = std::clamp(card_zoom, 0, 2);
    mode_ = mode;
    view_choice_->SetSelection(mode_ == GalleryViewMode::ListView ? 0 : 1);
    apply_filter();
    request_missing_covers();
}

void GalleryPanel::sync_registry(const RomRegistry& registry) {
    bool changed = false;
    for (auto& g : games_) {
        bool fav = false;
        std::uint64_t secs = 0;
        std::uint64_t last = 0;
        if (const auto* meta = registry.find(g.rom_id)) {
            fav = meta->favorite;
            secs = meta->play_seconds;
            last = meta->last_played_epoch;
        }
        if (g.favorite != fav || g.play_seconds != secs || g.last_played != last) {
            g.favorite = fav;
            g.play_seconds = secs;
            g.last_played = last;
            changed = true;
        }
    }
    if (changed) {
        apply_filter();
    } else {
        refresh_inspector();
    }
}

void GalleryPanel::update_browser_page() {
    const int want = filtered_indices_.empty() ? 2 : (mode_ == GalleryViewMode::ListView ? 0 : 1);
    if (browser_book_->GetSelection() != want) {
        browser_book_->SetSelection(want);
        Layout();
    }
    if (mode_ == GalleryViewMode::GridCards) grid_canvas_->update_virtual_height();
}

void GalleryPanel::set_view_mode(GalleryViewMode mode) {
    if (mode_ == mode && view_choice_->GetSelection() == (mode == GalleryViewMode::ListView ? 0 : 1)) {
        return;
    }
    mode_ = mode;
    view_choice_->SetSelection(mode_ == GalleryViewMode::ListView ? 0 : 1);
    update_browser_page();
}

void GalleryPanel::set_inspector_visible(bool visible) {
    if (show_inspector_ == visible && splitter_->IsSplit() == visible) return;
    show_inspector_ = visible;
    if (visible) {
        if (!splitter_->IsSplit()) {
            inspector_panel_->Show(true);
            splitter_->SplitVertically(browser_book_, inspector_panel_, -275);
        }
    } else {
        if (splitter_->IsSplit()) {
            splitter_->Unsplit(inspector_panel_);
        }
    }
    Layout();
}

void GalleryPanel::set_badge_options(GridBadgeOptions opts) {
    if (badge_opts_.show_console == opts.show_console &&
        badge_opts_.show_region == opts.show_region &&
        badge_opts_.show_mapper == opts.show_mapper) {
        return;
    }
    badge_opts_ = opts;
    grid_canvas_->Refresh(false);
}

void GalleryPanel::set_card_zoom(int zoom) {
    const int clamped = std::clamp(zoom, 0, 2);
    if (card_zoom_ == clamped) return;
    card_zoom_ = clamped;
    scaled_covers_.clear();
    scaled_cover_box_ = {};
    grid_canvas_->update_virtual_height();
}

const wxBitmap* GalleryPanel::cover_for(const std::string& key) const {
    const auto it = covers_.find(key);
    return it == covers_.end() ? nullptr : &it->second;
}

const wxBitmap* GalleryPanel::scaled_cover_for(const std::string& key, int max_w, int max_h) const {
    if (max_w <= 0 || max_h <= 0) return nullptr;
    if (scaled_cover_box_.x != max_w || scaled_cover_box_.y != max_h) {
        scaled_covers_.clear();
        scaled_cover_box_ = {max_w, max_h};
    }
    if (const auto it = scaled_covers_.find(key); it != scaled_covers_.end()) {
        return it->second.IsOk() ? &it->second : nullptr;
    }
    const auto* raw = cover_for(key);
    if (!raw || !raw->IsOk()) return nullptr;
    auto& slot = scaled_covers_[key];
    slot = scale_cover_fit(*raw, max_w, max_h);
    return slot.IsOk() ? &slot : nullptr;
}

void GalleryPanel::request_missing_covers() {
    while (next_cover_req_idx_ < games_.size()) {
        const auto& game = games_[next_cover_req_idx_];
        if (covers_.contains(game.rom_id) || requested_covers_.contains(game.rom_id)) {
            ++next_cover_req_idx_;
            continue;
        }
        if (!cover_loader_.request(game.rom_id, game.cover_system, game.title)) {
            break;
        }
        requested_covers_[game.rom_id] = true;
        ++next_cover_req_idx_;
    }
}

void GalleryPanel::poll_covers() {
    bool any_new = false;
    auto ready = cover_loader_.take_results();
    for (auto& res : ready) {
        if (!res.image.rgba.empty()) {
            covers_[res.key] = bitmap_from_rgba(res.image.width, res.image.height, res.image.rgba);
            scaled_covers_.erase(res.key);
            if (res.key == cached_insp_rom_id_) cached_insp_rom_id_.clear();
            any_new = true;
        }
    }
    if (next_cover_req_idx_ < games_.size()) {
        request_missing_covers();
    }
    if (any_new) {
        if (mode_ == GalleryViewMode::GridCards) grid_canvas_->Refresh(false);
        refresh_inspector();
    }
}

void GalleryPanel::select_filtered_index(std::optional<std::size_t> filtered_pos) {
    if (filtered_pos && *filtered_pos >= filtered_indices_.size()) filtered_pos.reset();
    selected_filtered_ = filtered_pos;
    if (selected_filtered_) {
        const long row = static_cast<long>(*selected_filtered_);
        if (list_view_->GetFirstSelected() != row) {
            list_view_->Select(row);
            list_view_->EnsureVisible(row);
        }
    }
    grid_canvas_->Refresh(false);
    refresh_inspector();
}

void GalleryPanel::refresh_inspector() {
    const bool has_sel = selected_filtered_ && *selected_filtered_ < filtered_indices_.size();
    btn_play_->Enable(has_sel);
    btn_fav_->Enable(has_sel);
    btn_cheats_->Enable(has_sel);
    btn_mods_->Enable(has_sel);
    btn_extract_->Enable(has_sel);

    if (!has_sel) {
        if (cached_insp_rom_id_ != "<none>") {
            cached_insp_rom_id_ = "<none>";
            cached_insp_has_cov_ = false;
            insp_cover_->SetBitmap(make_placeholder_cover(190, 150, "No ROM Selected"));
            insp_title_->SetLabel("No Cartridge Selected");
            insp_meta_->SetLabel("Select a cartridge in the table\nto view hardware metadata, or\ndouble-click to launch.");
            insp_path_->SetLabel("");
            inspector_panel_->Layout();
        }
        return;
    }

    const auto& g = games_[filtered_indices_[*selected_filtered_]];
    const auto badge = nespole::gui::console_badge(g.cover_system);
    const auto* cov = cover_for(g.rom_id);
    const bool has_cov = (cov && cov->IsOk());
    if (cached_insp_rom_id_ != g.rom_id || cached_insp_has_cov_ != has_cov) {
        cached_insp_rom_id_ = g.rom_id;
        cached_insp_has_cov_ = has_cov;
        if (has_cov) {
            insp_cover_->SetBitmap(scale_cover_fit(*cov, 190, 150));
        } else {
            insp_cover_->SetBitmap(make_placeholder_cover(190, 150, wx_utf8(badge.label)));
        }
    }

    insp_title_->SetLabel((g.favorite ? "* " : "") + wx_utf8(g.title));
    btn_fav_->SetLabel(g.favorite ? "Remove Favorite" : "Mark as Favorite");

    const wxString meta = wxString::Format(
        "System: %s\n%s\nSize: %zu KiB\nPlay Time: %s\nID: %s",
        wx_utf8(badge.label),
        wx_utf8(g.mapper_label),
        std::max<std::size_t>(1, g.size_bytes / 1024),
        wx_utf8(format_duration_short(g.play_seconds)),
        wx_utf8(g.rom_id.substr(0, 12)));
    insp_meta_->SetLabel(meta);
    insp_path_->SetLabel(wx_from_path(g.path));
    inspector_panel_->Layout();
}

void GalleryPanel::apply_filter() {
    std::string prev_rom_id;
    if (selected_filtered_ && *selected_filtered_ < filtered_indices_.size()) {
        prev_rom_id = games_[filtered_indices_[*selected_filtered_]].rom_id;
    }

    filtered_indices_.clear();
    const auto query_u8 = search_box_->GetValue().utf8_str();
    const std::string needle = lower_str(std::string(query_u8.data(), query_u8.length()));
    const int sys_sel = console_filter_->GetSelection();

    for (std::size_t i = 0; i < games_.size(); ++i) {
        const auto& g = games_[i];
        if (sys_sel == 1 && !g.favorite) continue;
        if (sys_sel == 2 && g.cover_system != nespole::gui::CoverSystem::Nes) continue;
        if (sys_sel == 3 && g.cover_system != nespole::gui::CoverSystem::Famicom) continue;
        if (sys_sel == 4 && g.cover_system != nespole::gui::CoverSystem::Fds) continue;
        if (sys_sel == 5 && g.cover_system != nespole::gui::CoverSystem::Snes) continue;

        if (!needle.empty()) {
            const std::string fallback;
            const std::string& hay = !g.search_key.empty() ? g.search_key : fallback;
            if (hay.find(needle) == std::string::npos) continue;
        }
        filtered_indices_.push_back(i);
    }

    std::sort(filtered_indices_.begin(), filtered_indices_.end(), [&](std::size_t a, std::size_t b) {
        const auto& ga = games_[a];
        const auto& gb = games_[b];
        int cmp = 0;
        switch (sort_col_) {
        case 0: cmp = (ga.favorite == gb.favorite) ? 0 : (ga.favorite ? -1 : 1); break;
        case 2: cmp = gui::console_badge(ga.cover_system).label.compare(
                      gui::console_badge(gb.cover_system).label); break;
        case 3: cmp = ascii_icmp(ga.mapper_label, gb.mapper_label); break;
        case 4: cmp = (ga.size_bytes == gb.size_bytes) ? 0 : (ga.size_bytes < gb.size_bytes ? -1 : 1); break;
        case 5: cmp = (ga.play_seconds == gb.play_seconds) ? 0 : (ga.play_seconds < gb.play_seconds ? -1 : 1); break;
        case 6: cmp = ascii_icmp(ga.filename, gb.filename); break;
        default: break;
        }
        if (cmp == 0) {
            if (ga.favorite != gb.favorite) return ga.favorite > gb.favorite;
            cmp = ascii_icmp(ga.title, gb.title);
        }
        return sort_asc_ ? (cmp < 0) : (cmp > 0);
    });

    summary_label_->SetLabel(wxString::Format("%zu / %zu ROMs", filtered_indices_.size(), games_.size()));
    rebuild_list_view();
    update_browser_page();

    std::optional<std::size_t> next_sel;
    if (!prev_rom_id.empty()) {
        for (std::size_t i = 0; i < filtered_indices_.size(); ++i) {
            if (games_[filtered_indices_[i]].rom_id == prev_rom_id) {
                next_sel = i;
                break;
            }
        }
    }
    if (!next_sel && !filtered_indices_.empty()) next_sel = 0;
    select_filtered_index(next_sel);
}

void GalleryPanel::rebuild_list_view() {
    list_view_->Freeze();
    list_view_->DeleteAllItems();
    for (std::size_t row = 0; row < filtered_indices_.size(); ++row) {
        const auto& g = games_[filtered_indices_[row]];
        const auto badge = nespole::gui::console_badge(g.cover_system);
        const long item = list_view_->InsertItem(static_cast<long>(row), g.favorite ? "*" : "");
        list_view_->SetItem(item, 1, wx_utf8(g.title));
        list_view_->SetItem(item, 2, wx_utf8(badge.label));
        list_view_->SetItem(item, 3, wx_utf8(g.mapper_label));
        list_view_->SetItem(item, 4, wxString::Format("%zu KiB", std::max<std::size_t>(1, g.size_bytes / 1024)));
        list_view_->SetItem(item, 5, wx_utf8(format_duration_short(g.play_seconds)));
        list_view_->SetItem(item, 6, wx_utf8(g.filename));
    }
    list_view_->Thaw();
}

void GalleryPanel::activate_filtered_index(std::size_t filtered_pos) {
    if (filtered_pos >= filtered_indices_.size()) return;
    const auto& g = games_[filtered_indices_[filtered_pos]];
    if (callbacks_.on_launch_rom) callbacks_.on_launch_rom(g.path);
}

void GalleryPanel::show_empty_context_menu(const wxPoint& pos_in_panel) {
    enum {
        CtxOpen = 1,
        CtxAddFolder,
        CtxToggleInspector,
    };
    wxMenu menu;
    menu.Append(CtxOpen, "Open Cartridge...\tCtrl+O");
    menu.Append(CtxAddFolder, "Add ROM Folder...");
    menu.AppendSeparator();
    menu.AppendCheckItem(CtxToggleInspector, "Show Cartridge Inspector Sidebar");
    menu.Check(CtxToggleInspector, show_inspector_);

    const int cmd = GetPopupMenuSelectionFromUser(menu, pos_in_panel);
    if (cmd == CtxOpen && callbacks_.on_open_file_dialog) callbacks_.on_open_file_dialog();
    else if (cmd == CtxAddFolder && callbacks_.on_add_folder_dialog) callbacks_.on_add_folder_dialog();
    else if (cmd == CtxToggleInspector) {
        set_inspector_visible(!show_inspector_);
        if (callbacks_.on_inspector_toggled) callbacks_.on_inspector_toggled(show_inspector_);
    }
}

void GalleryPanel::show_context_menu_for(std::size_t filtered_pos, const wxPoint& pos_in_panel) {
    if (filtered_pos >= filtered_indices_.size()) return;
    const auto game = games_[filtered_indices_[filtered_pos]];

    enum {
        CtxPlay = 1,
        CtxPlayDebug,
        CtxFavorite,
        CtxCheats,
        CtxMods,
        CtxExtract,
        CtxOpenDir,
        CtxCopyPath,
        CtxProps,
        CtxToggleInspector,
    };
    wxMenu menu;
    menu.Append(CtxPlay, "Play Cartridge");
    menu.Append(CtxPlayDebug, "Launch Paused in CPU Debugger");
    menu.AppendSeparator();
    menu.Append(CtxFavorite, game.favorite ? "Remove from Favorites" : "Mark as Favorite");
    menu.Append(CtxCheats, "Cheats && Notes...");
    menu.Append(CtxMods, "ROM Patches / Mods (IPS/BPS/UPS)...");
    menu.Append(CtxExtract, "Disassemble && Extract Assets...");
    menu.AppendSeparator();
    menu.Append(CtxOpenDir, "Open Containing Folder");
    menu.Append(CtxCopyPath, "Copy Full File Path");
    menu.Append(CtxProps, "Cartridge Properties...");
    menu.AppendSeparator();
    menu.AppendCheckItem(CtxToggleInspector, "Show Cartridge Inspector Sidebar");
    menu.Check(CtxToggleInspector, show_inspector_);

    const int cmd = GetPopupMenuSelectionFromUser(menu, pos_in_panel);
    switch (cmd) {
    case CtxPlay:
        if (callbacks_.on_launch_rom) callbacks_.on_launch_rom(game.path);
        break;
    case CtxPlayDebug:
        if (callbacks_.on_launch_rom_debug) callbacks_.on_launch_rom_debug(game.path);
        break;
    case CtxFavorite:
        if (callbacks_.on_toggle_favorite) callbacks_.on_toggle_favorite(game);
        break;
    case CtxCheats:
        if (callbacks_.on_manage_cheats) callbacks_.on_manage_cheats(game);
        break;
    case CtxMods:
        if (callbacks_.on_manage_mods) callbacks_.on_manage_mods(game);
        break;
    case CtxExtract:
        if (callbacks_.on_extract_rom) callbacks_.on_extract_rom(game);
        break;
    case CtxOpenDir:
        wxLaunchDefaultApplication(wx_from_path(game.path.parent_path()));
        break;
    case CtxCopyPath:
        if (wxTheClipboard->Open()) {
            wxTheClipboard->SetData(new wxTextDataObject(wx_from_path(game.path)));
            wxTheClipboard->Close();
        }
        break;
    case CtxProps: {
        const auto badge = gui::console_badge(game.cover_system);
        const wxString info = wxString::Format(
            "Title: %s\nFile: %s\nSystem: %s\nHardware: %s\nSize: %zu bytes (%zu KiB)\nROM ID: %s\nPlay Time: %s\n\nLocation:\n%s",
            wx_utf8(game.title),
            wx_utf8(game.filename),
            wx_utf8(badge.label),
            wx_utf8(game.mapper_label),
            game.size_bytes,
            std::max<std::size_t>(1, game.size_bytes / 1024),
            wx_utf8(game.rom_id),
            wx_utf8(format_duration_short(game.play_seconds)),
            wx_from_path(game.path));
        wxMessageBox(info, "Cartridge Properties", wxOK | wxICON_INFORMATION, this);
        break;
    }
    case CtxToggleInspector:
        set_inspector_visible(!show_inspector_);
        if (callbacks_.on_inspector_toggled) callbacks_.on_inspector_toggled(show_inspector_);
        break;
    default:
        break;
    }
}

}
