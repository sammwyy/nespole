#pragma once

#include "files/rom_registry.hpp"
#include "services/desktop_settings.hpp"

#include <wx/choice.h>
#include <wx/listctrl.h>
#include <wx/panel.h>
#include <wx/srchctrl.h>
#include <wx/stattext.h>

#include <filesystem>
#include <functional>
#include <vector>

namespace nespole::desktop {

struct LibraryGame {
    std::filesystem::path path;
    std::string rom_id;
    std::string title;
    std::string filename;
    std::string system_label;
    std::string mapper_label;
    std::size_t size_bytes{};
    bool favorite{};
    std::uint64_t play_seconds{};
};

class GalleryPanel final : public wxPanel {
public:
    struct Callbacks {
        std::function<void(const std::filesystem::path&)> on_launch_rom;
        std::function<void(const LibraryGame&)> on_toggle_favorite;
    };

    GalleryPanel(wxWindow* parent, Callbacks callbacks);

    void set_games(std::vector<LibraryGame> games);
    std::size_t total_count() const { return games_.size(); }

private:
    void apply_filter();
    void rebuild_list_view();

    Callbacks callbacks_;
    wxSearchCtrl* search_box_{};
    wxChoice* console_filter_{};
    wxStaticText* summary_label_{};
    wxListView* list_view_{};

    std::vector<LibraryGame> games_;
    std::vector<std::size_t> filtered_indices_;
    int sort_col_{1};
    bool sort_asc_{true};
};

}
