#include "common/tas.hpp"

#include <miniz.h>

#include <algorithm>
#include <charconv>
#include <utility>

namespace nespole::tas {
namespace {

constexpr std::size_t frame_limit = 5'000'000;

bool fail(std::string& error, std::string message) {
    error = std::move(message);
    return false;
}

std::string_view take(std::string_view& text, char separator) {
    const auto end = text.find(separator);
    const auto result = text.substr(0, end);
    text.remove_prefix(end == text.npos ? text.size() : end + 1);
    return result;
}

std::string_view line(std::string_view& text) {
    auto result = take(text, '\n');
    if (result.ends_with('\r')) result.remove_suffix(1);
    return result;
}

void strip_bom(std::string_view& text) {
    if (text.starts_with("\xef\xbb\xbf")) text.remove_prefix(3);
}

bool number(std::string_view text, unsigned& result) {
    if (text.empty()) return false;
    const auto end = text.data() + text.size();
    const auto parsed = std::from_chars(text.data(), end, result);
    return parsed.ec == std::errc{} && parsed.ptr == end;
}

class Zip {
public:
    explicit Zip(std::string_view data) : open_(mz_zip_reader_init_mem(&zip_, data.data(), data.size(), 0) != 0) {}
    ~Zip() { if (open_) mz_zip_reader_end(&zip_); }
    Zip(const Zip&) = delete;
    Zip& operator=(const Zip&) = delete;
    bool open() const { return open_; }
    bool contains(const char* name) { return locate(name) >= 0; }
    bool read(const char* name, std::size_t limit, std::string& result) {
        const auto index = locate(name);
        mz_zip_archive_file_stat stat{};
        if (index < 0 || !mz_zip_reader_file_stat(&zip_, index, &stat) ||
            stat.m_is_directory || stat.m_uncomp_size == 0 || stat.m_uncomp_size > limit) return false;
        result.resize(static_cast<std::size_t>(stat.m_uncomp_size));
        return mz_zip_reader_extract_to_mem(&zip_, index, result.data(), result.size(), 0) != 0;
    }
private:
    int locate(const char* name) { return mz_zip_reader_locate_file(&zip_, name, nullptr, 0); }
    mz_zip_archive zip_{};
    bool open_;
};

}

std::optional<Movie> Movie::parse(MovieFormat format, std::string_view data, std::string& error) {
    if (data.empty() || data.size() > max_size) {
        error = "TAS movie is empty or larger than 64 MiB";
        return {};
    }

    Movie movie;
    error.clear();
    const bool valid = format == MovieFormat::FM2 ? parse_fm2(data, movie, error) : parse_bk2(data, movie, error);
    if (!valid) return {};
    if (movie.frames_.empty()) {
        error = "TAS movie contains no input frames";
        return {};
    }
    return movie;
}

bool Movie::parse_fm2(std::string_view text, Movie& movie, std::string& error) {
    strip_bom(text);
    if (line(text) != "version 3") return fail(error, "Expected an FM2 version 3 movie");
    std::array<unsigned, 3> ports{2, 2, 2};
    unsigned length = frame_limit;
    bool has_length = false, binary = false;
    while (!text.empty() && !text.starts_with('|')) {
        auto fields = line(text);
        const auto key = take(fields, ' ');
        unsigned value{};
        if (key == "romFilename") movie.game_name_ = fields;
        else if (key == "savestate" || key == "saveram")
            return fail(error, "FM2 movies that start from a savestate or save RAM are not supported");
        else if (key == "palFlag") {
            if (!number(fields, value) || value > 1) return fail(error, "Invalid FM2 palFlag");
            movie.pal_ = value != 0;
        } else if (key == "fourscore" || key == "FDS" || key == "microphone") {
            if (!number(fields, value) || value)
                return fail(error, "Unsupported FM2 setting: " + std::string(key));
        } else if (key == "RAMInitOption") {
            // 0 is FCEUX's default; 2 explicitly requests the core's zero fill.
            if (!number(fields, value) || (value != 0 && value != 2))
                return fail(error, "Unsupported FM2 setting: RAMInitOption");
        } else if (key == "port0" || key == "port1" || key == "port2") {
            if (!number(fields, value)) return fail(error, "Invalid FM2 port setting");
            ports[key.back() - '0'] = value;
        } else if (key == "binary") {
            if (!number(fields, value) || value > 1) return fail(error, "Invalid FM2 binary flag");
            binary = value != 0;
        } else if (key == "length" && fields != "-1") {
            if (!number(fields, length) || length > frame_limit)
                return fail(error, "Invalid or excessive FM2 frame count");
            has_length = true;
        }
    }
    if (ports[0] > 1 || ports[1] > 1 || ports[2] != 0)
        return fail(error, "FM2 requires standard joypads or empty controller ports");

    if (binary && !text.empty()) {
        text.remove_prefix(1); // One leading pipe marks the start of the binary stream.
        const auto stride = 1 + ports[0] + ports[1];
        if (has_length ? text.size() / stride < length :
            text.size() % stride != 0 || text.size() / stride > frame_limit)
            return fail(error, "Invalid or excessive FM2 binary input length");
        const auto count = has_length ? length : text.size() / stride;
        movie.frames_.reserve(count);
        for (std::size_t i = 0; i < count; ++i) {
            const auto command = static_cast<unsigned char>(text.front());
            if (command > 3) return fail(error, "Unsupported FM2 command at frame " + std::to_string(i + 1));
            Frame frame;
            frame.reset = (command & 1) != 0;
            frame.power = (command & 2) != 0;
            text.remove_prefix(1);
            for (unsigned p = 0; p < frame.buttons.size(); ++p) {
                if (ports[p]) {
                    frame.buttons[p] = static_cast<unsigned char>(text.front());
                    text.remove_prefix(1);
                }
            }
            movie.frames_.push_back(frame);
        }
    } else {
        while (!text.empty() && (!has_length || movie.frames_.size() < length)) {
            auto row = line(text);
            if (row.empty()) continue;
            const auto invalid = [&] {
                return fail(error, "Invalid FM2 input at frame " + std::to_string(movie.frames_.size() + 1));
            };
            if (!row.starts_with('|') || !row.ends_with("||")) return invalid();
            row.remove_prefix(1);
            unsigned command{};
            if (!number(take(row, '|'), command)) return invalid();
            if (command > 3)
                return fail(error, "Unsupported FM2 command at frame " + std::to_string(movie.frames_.size() + 1));
            Frame frame;
            frame.reset = (command & 1) != 0;
            frame.power = (command & 2) != 0;
            for (unsigned p = 0; p < frame.buttons.size(); ++p) {
                const auto pad = take(row, '|');
                if (pad.size() != ports[p] * 8) return invalid();
                for (std::size_t i = 0; i < pad.size(); ++i) {
                    if (pad[i] < ' ' || pad[i] > '~') return invalid();
                    if (pad[i] != '.' && pad[i] != ' ') frame.buttons[p] |= 0x80u >> i;
                }
            }
            if (row != "|") return invalid();
            if (movie.frames_.size() == frame_limit) return fail(error, "FM2 has too many input frames");
            movie.frames_.push_back(frame);
        }
        if (has_length && movie.frames_.size() != length) return fail(error, "Truncated FM2 input log");
    }
    return true;
}

bool Movie::parse_bk2(std::string_view data, Movie& movie, std::string& error) {
    Zip zip(data);
    if (!zip.open()) return fail(error, "Invalid BK2 ZIP archive");
    if (zip.contains("Core.bin") || zip.contains("CoreText.txt") || zip.contains("MovieSaveRam.bin"))
        return fail(error, "BK2 movies that start from a savestate or save RAM are not supported");
    std::string header, log;
    if (!zip.read("Header.txt", 64 * 1024, header)) return fail(error, "Missing or invalid BK2 header");
    std::string_view lines = header, platform;
    strip_bom(lines);
    while (!lines.empty()) {
        auto fields = line(lines);
        const auto key = take(fields, ' ');
        if (key == "Platform") platform = fields;
        else if (key == "GameName") movie.game_name_ = fields;
        else if ((key == "StartsFromSavestate" || key == "StartsFromSaveRam") &&
                 fields != "0" && fields != "False" && fields != "false")
            return fail(error, "BK2 movies that start from a savestate or save RAM are not supported");
    }
    if (platform != "SNES") return fail(error, "Only SNES BK2 movies are supported");
    if (!zip.read("Input Log.txt", max_size, log)) return fail(error, "Missing, invalid or oversized BK2 input log");
    movie.snes_ = true;

    // LakeSNES stores buttons in serial wire order, starting at bit 0.
    constexpr std::array<std::string_view, 12> buttons{
        "B", "Y", "Select", "Start", "Up", "Down", "Left", "Right", "A", "X", "L", "R"};
    std::array<bool, 26> seen{};
    std::vector<unsigned> columns;
    lines = log;
    strip_bom(lines);
    while (!lines.empty()) {
        auto row = line(lines);
        if (row.empty() || row == "[Input]") continue;
        if (row == "[/Input]") break;
        if (row.starts_with("LogKey:") && columns.empty()) {
            row.remove_prefix(7);
            while (!row.empty()) {
                auto key = take(row, '|');
                if (key.starts_with('#')) key.remove_prefix(1);
                auto column = seen.size();
                if (key == "Reset") column = 24;
                else if (key == "Power") column = 25;
                else if (key.starts_with("P1 ") || key.starts_with("P2 ")) {
                    const auto offset = (key[1] - '1') * buttons.size();
                    key.remove_prefix(3);
                    for (std::size_t i = 0; i < buttons.size(); ++i)
                        if (key == buttons[i]) column = offset + i;
                }
                if (column == seen.size() || seen[column])
                    return fail(error, "Unsupported SNES BK2 controller layout");
                seen[column] = true;
                columns.push_back(static_cast<unsigned>(column));
            }
            const auto p1 = std::count(seen.begin(), seen.begin() + 12, true);
            const auto p2 = std::count(seen.begin() + 12, seen.begin() + 24, true);
            if ((!p1 && !p2) || (p1 && p1 != 12) || (p2 && p2 != 12))
                return fail(error, "BK2 requires one or two standard SNES joypads");
            continue;
        }
        if (!row.starts_with('|') || columns.empty())
            return fail(error, "Expected a BK2 input row with a preceding LogKey");
        if (movie.frames_.size() == frame_limit) return fail(error, "BK2 has too many input frames");
        Frame frame;
        std::size_t index = 0;
        const auto invalid = [&] {
            return fail(error, "Invalid BK2 input at frame " + std::to_string(movie.frames_.size() + 1));
        };
        for (const auto c : row) {
            if (c == '|') continue;
            if (index == columns.size() || c < ' ' || c > '~' || c == ',') return invalid();
            const auto column = columns[index++];
            if (c == '.') continue;
            if (column == 24) frame.reset = true;
            else if (column == 25) frame.power = true;
            else frame.buttons[column / 12] |= 1u << (column % 12);
        }
        if (index != columns.size()) return invalid();
        movie.frames_.push_back(frame);
    }
    return true;
}

Playback::Playback(System& system, Movie movie) : system_(&system), movie_(std::move(movie)) {}

std::optional<Playback> Playback::start(System& system, Movie movie, std::span<const std::uint8_t> rom,
                                        std::string& error, std::span<const std::uint8_t> original) {
    if (movie.frame_count() == 0 || movie.is_snes() != system.is_snes()) {
        error = "TAS movie does not match this console or has no frames";
        return {};
    }
    if (!movie.is_snes() && movie.is_pal() != (system.console_model() == ConsoleModel::NES_PAL)) {
        error = "FM2 palFlag does not match the NES console region";
        return {};
    }
    if (!system.load_patched_rom(rom, original, error)) return {};
    error.clear();
    return Playback(system, std::move(movie));
}

bool Playback::run_frame(const InstructionHook& before_instruction) {
    if (finished()) return false;
    const auto& frame = movie_.frames_[position_];
    if (!command_applied_) {
        if (frame.power) system_->power();
        if (frame.reset) system_->reset();
        command_applied_ = true;
    }
    for (unsigned port = 0; port < frame.buttons.size(); ++port)
        system_->set_input(port, frame.buttons[port]);
    const auto previous = system_->debug_state().frames;
    system_->run_frame(before_instruction);
    if (system_->debug_state().frames == previous) return false;
    ++position_;
    command_applied_ = false;
    if (finished())
        for (unsigned port = 0; port < frame.buttons.size(); ++port) system_->set_input(port, 0);
    return true;
}

}
