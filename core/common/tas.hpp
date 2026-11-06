#pragma once

#include "common/system.hpp"

#include <optional>
#include <string_view>

namespace nespole::tas {

class Playback;

enum class MovieFormat { FM2, BK2 };

class Movie {
public:
    static constexpr std::size_t max_size = 64 * 1024 * 1024;
    static std::optional<Movie> parse(MovieFormat, std::string_view data, std::string& error);

    bool is_snes() const { return snes_; }
    bool is_pal() const { return pal_; }
    const std::string& game_name() const { return game_name_; }
    std::size_t frame_count() const { return frames_.size(); }
    std::array<std::uint16_t, 2> frame_buttons(std::size_t index) const {
        return index < frames_.size() ? frames_[index].buttons : std::array<std::uint16_t, 2>{};
    }

private:
    struct Frame {
        std::array<std::uint16_t, 2> buttons{};
        bool reset{}, power{};
    };

    static bool parse_fm2(std::string_view, Movie&, std::string&);
    static bool parse_bk2(std::string_view, Movie&, std::string&);

    friend class Playback;
    bool snes_{}, pal_{};
    std::string game_name_;
    std::vector<Frame> frames_;
};

class Playback {
public:
    // Loads a clean ROM session. Keep the system alive, drive it only through
    // run_frame() during playback, and do not load or persist normal battery saves.
    static std::optional<Playback> start(System&, Movie, std::span<const std::uint8_t> rom,
                                         std::string& error, std::span<const std::uint8_t> original = {});

    Playback(Playback&&) = default;
    Playback& operator=(Playback&&) = default;
    const Movie& movie() const { return movie_; }
    std::size_t position() const { return position_; }
    bool finished() const { return position_ >= movie_.frame_count(); }

    // False means EOF or that the hook interrupted the frame. Retry to resume it.
    bool run_frame(const InstructionHook& before_instruction = {});

private:
    Playback(System&, Movie);

    System* system_;
    Movie movie_;
    std::size_t position_{};
    bool command_applied_{};
};

}
