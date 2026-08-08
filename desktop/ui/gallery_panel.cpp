#include "ui/gallery_panel.hpp"
#include "ui/wx_helpers.hpp"

#include <wx/menu.h>
#include <wx/sizer.h>

#include <algorithm>

namespace nespole::desktop {

GalleryPanel::GalleryPanel(wxWindow* parent, Callbacks callbacks)
    : wxPanel(parent, wxID_ANY),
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

    summary_label_ = new wxStaticText(this, wxID_ANY, "0 cartridges");

    top_bar->Add(search_box_, 1, wxALIGN_CENTER_VERTICAL | wxRIGHT, 10);
    top_bar->Add(new wxStaticText(this, wxID_ANY, "Filter:"), 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, 4);
    top_bar->Add(console_filter_, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, 12);
    top_bar->Add(summary_label_, 0, wxALIGN_CENTER_VERTICAL);

    list_view_ = new wxListView(this, wxID_ANY, wxDefaultPosition, wxDefaultSize,
                                wxLC_REPORT | wxLC_SINGLE_SEL | wxLC_HRULES);
    list_view_->AppendColumn("Fav", wxLIST_FORMAT_CENTER, 42);
    list_view_->AppendColumn("Title", wxLIST_FORMAT_LEFT, 260);
    list_view_->AppendColumn("System", wxLIST_FORMAT_LEFT, 80);
    list_view_->AppendColumn("Hardware / Mapper", wxLIST_FORMAT_LEFT, 190);
    list_view_->AppendColumn("Size", wxLIST_FORMAT_RIGHT, 80);
    list_view_->AppendColumn("Play Time", wxLIST_FORMAT_LEFT, 95);
    list_view_->AppendColumn("File", wxLIST_FORMAT_LEFT, 220);

    root->Add(top_bar, 0, wxEXPAND | wxALL, 8);
    root->Add(list_view_, 1, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, 8);
    SetSizer(root);

    search_box_->Bind(wxEVT_TEXT, [this](wxCommandEvent&) { apply_filter(); });
    search_box_->Bind(wxEVT_SEARCHCTRL_CANCEL_BTN, [this](wxCommandEvent&) {
        search_box_->Clear();
        apply_filter();
    });
    console_filter_->Bind(wxEVT_CHOICE, [this](wxCommandEvent&) { apply_filter(); });
    list_view_->Bind(wxEVT_LIST_ITEM_ACTIVATED, [this](wxListEvent& ev) {
        const long idx = ev.GetIndex();
        if (idx >= 0 && static_cast<std::size_t>(idx) < filtered_indices_.size() && callbacks_.on_launch_rom) {
            callbacks_.on_launch_rom(games_[filtered_indices_[static_cast<std::size_t>(idx)]].path);
        }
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
    list_view_->Bind(wxEVT_LIST_COL_CLICK, [this](wxListEvent& ev) {
        const int col = ev.GetColumn();
        if (col < 0) return;
        if (sort_col_ == col) sort_asc_ = !sort_asc_;
        else { sort_col_ = col; sort_asc_ = true; }
        apply_filter();
    });
}

void GalleryPanel::set_games(std::vector<LibraryGame> games) {
    games_ = std::move(games);
    apply_filter();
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
        const auto& ga = games_[a];
        const auto& gb = games_[b];
        int cmp = lower_str(ga.title).compare(lower_str(gb.title));
        return sort_asc_ ? (cmp < 0) : (cmp > 0);
    });

    summary_label_->SetLabel(wxString::Format("%zu / %zu ROMs", filtered_indices_.size(), games_.size()));
    rebuild_list_view();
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
