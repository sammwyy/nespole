#pragma once

#include "files/rom_registry.hpp"
#include "services/covers.hpp"
#include "services/desktop_settings.hpp"

#include <wx/choice.h>
#include <wx/listctrl.h>
#include <wx/panel.h>
#include <wx/scrolwin.h>
#include <wx/simplebook.h>
#include <wx/srchctrl.h>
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
    std::string system_label;
    std::string mapper_label;
    nespole::gui::CoverSystem cover_system{nespole::gui::CoverSystem::Nes};
    std::size_t size_bytes{};
    bool favorite{};
    std::uint64_t play_seconds{};
};

class GalleryGridCanvas;

class GalleryPanel final : public wxPanel {
public:
    struct Callbacks {
        std::function<void(const std::filesystem::path&)> on_launch_rom;
        std::function<void(const LibraryGame&)> on_toggle_favorite;
        std::function<void(GalleryViewMode)> on_view_mode_changed;
    };

    GalleryPanel(wxWindow* parent, nespole::gui::CoverLoader& cover_loader, Callbacks callbacks);

    void set_games(std::vector<LibraryGame> games, GalleryViewMode mode);
    void set_view_mode(GalleryViewMode mode);
    void poll_covers();
    std::size_t total_count() const { return games_.size(); }

    const std::vector<LibraryGame>& games() const { return games_; }
    const std::vector<std::size_t>& filtered_indices() const { return filtered_indices_; }
    const wxBitmap* cover_for(const std::string& key) const;
    void activate_filtered_index(std::size_t pos);

private:
    void apply_filter();
    void rebuild_list_view();
    void request_missing_covers();

    nespole::gui::CoverLoader& cover_loader_;
    Callbacks callbacks_;
    wxSearchCtrl* search_box_{};
    wxChoice* console_filter_{};
    wxChoice* view_choice_{};
    wxStaticText* summary_label_{};
    wxSimplebook* browser_book_{};
    wxListView* list_view_{};
    GalleryGridCanvas* grid_canvas_{};

    std::vector<LibraryGame> games_;
    std::vector<std::size_t> filtered_indices_;
    std::unordered_map<std::string, wxBitmap> covers_;
    std::unordered_map<std::string, bool> requested_covers_;
    GalleryViewMode mode_{GalleryViewMode::ListView};
    int sort_col_{1};
    bool sort_asc_{true};
};

}
