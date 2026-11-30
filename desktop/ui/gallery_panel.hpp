#pragma once

#include "files/rom_registry.hpp"
#include "services/covers.hpp"
#include "services/desktop_settings.hpp"

#include <wx/button.h>
#include <wx/choice.h>
#include <wx/listctrl.h>
#include <wx/panel.h>
#include <wx/scrolwin.h>
#include <wx/simplebook.h>
#include <wx/splitter.h>
#include <wx/srchctrl.h>
#include <wx/statbmp.h>
#include <wx/stattext.h>

#include <filesystem>
#include <functional>
#include <optional>
#include <unordered_map>
#include <vector>

namespace nespole::desktop {

struct LibraryGame {
    std::filesystem::path path;
    std::string rom_id;
    std::string title;
    std::string filename;
    std::string mapper_label;
    std::string console_tag;
    std::string region_tag;
    std::string mapper_tag;
    std::string search_key;
    nespole::gui::CoverSystem cover_system{nespole::gui::CoverSystem::Nes};
    std::size_t size_bytes{};
    bool favorite{};
    std::uint64_t play_seconds{};
    std::uint64_t last_played{};
};

struct GridBadgeOptions {
    bool show_console{true};
    bool show_region{true};
    bool show_mapper{false};
};

class GalleryGridCanvas;

class GalleryPanel final : public wxPanel {
public:
    struct Callbacks {
        std::function<void(const std::filesystem::path&)> on_launch_rom;
        std::function<void(const std::filesystem::path&)> on_launch_rom_debug;
        std::function<void()> on_open_file_dialog;
        std::function<void()> on_add_folder_dialog;
        std::function<void(const LibraryGame&)> on_toggle_favorite;
        std::function<void(const LibraryGame&)> on_manage_cheats;
        std::function<void(const LibraryGame&)> on_manage_mods;
        std::function<void(const LibraryGame&)> on_extract_rom;
        std::function<void(GalleryViewMode)> on_view_mode_changed;
        std::function<void(bool)> on_inspector_toggled;
    };

    GalleryPanel(wxWindow* parent, nespole::gui::CoverLoader& cover_loader, Callbacks callbacks);

    void set_games(std::vector<LibraryGame> games, GalleryViewMode mode, int card_zoom);
    void sync_registry(const RomRegistry& registry);
    void set_view_mode(GalleryViewMode mode);
    void set_inspector_visible(bool visible);
    bool inspector_visible() const { return show_inspector_; }
    void set_badge_options(GridBadgeOptions opts);
    GridBadgeOptions badge_options() const { return badge_opts_; }
    void set_card_zoom(int zoom);
    void poll_covers();
    std::size_t visible_count() const { return filtered_indices_.size(); }
    std::size_t total_count() const { return games_.size(); }

    const std::vector<LibraryGame>& games() const { return games_; }
    const std::vector<std::size_t>& filtered_indices() const { return filtered_indices_; }
    const wxBitmap* cover_for(const std::string& key) const;
    const wxBitmap* scaled_cover_for(const std::string& key, int max_w, int max_h) const;
    bool has_pending_cover_requests() const { return next_cover_req_idx_ < games_.size(); }
    int card_zoom() const { return card_zoom_; }
    std::optional<std::size_t> selected_filtered_index() const { return selected_filtered_; }

    void select_filtered_index(std::optional<std::size_t> filtered_pos);
    void activate_filtered_index(std::size_t filtered_pos);
    void show_context_menu_for(std::size_t filtered_pos, const wxPoint& pos_in_panel);
    void show_empty_context_menu(const wxPoint& pos_in_panel);

private:
    void apply_filter();
    void update_browser_page();
    void rebuild_list_view();
    void refresh_inspector();
    void request_missing_covers();

    nespole::gui::CoverLoader& cover_loader_;
    Callbacks callbacks_;

    wxSearchCtrl* search_box_{};
    wxChoice* console_filter_{};
    wxChoice* view_choice_{};
    wxStaticText* summary_label_{};

    wxSplitterWindow* splitter_{};
    wxSimplebook* browser_book_{};
    wxListView* list_view_{};
    GalleryGridCanvas* grid_canvas_{};
    wxPanel* empty_panel_{};

    wxPanel* inspector_panel_{};
    wxStaticBitmap* insp_cover_{};
    wxStaticText* insp_title_{};
    wxStaticText* insp_meta_{};
    wxStaticText* insp_path_{};
    wxButton* btn_play_{};
    wxButton* btn_fav_{};
    wxButton* btn_cheats_{};
    wxButton* btn_mods_{};
    wxButton* btn_extract_{};

    std::vector<LibraryGame> games_;
    std::vector<std::size_t> filtered_indices_;
    std::optional<std::size_t> selected_filtered_;
    int sort_col_{1};
    bool sort_asc_{true};

    std::unordered_map<std::string, wxBitmap> covers_;
    mutable std::unordered_map<std::string, wxBitmap> scaled_covers_;
    mutable wxSize scaled_cover_box_{};
    std::unordered_map<std::string, bool> requested_covers_;
    std::size_t next_cover_req_idx_{0};
    std::string cached_insp_rom_id_;
    bool cached_insp_has_cov_{false};
    GalleryViewMode mode_{GalleryViewMode::ListView};
    GridBadgeOptions badge_opts_{};
    bool show_inspector_{true};
    int card_zoom_{1};
};

}
