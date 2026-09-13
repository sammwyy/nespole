#include "tas_file.hpp"

#include <fstream>

namespace nespole::tas {

std::optional<Movie> load_movie_file(const std::filesystem::path& file, std::string& error) {
    auto extension = file.extension().u8string();
    for (auto& c : extension) if (c >= u8'A' && c <= u8'Z') c += u8'a' - u8'A';
    if (extension != u8".fm2" && extension != u8".bk2") {
        error = "Unsupported TAS movie format; choose .fm2 (NES) or .bk2 (SNES)";
        return {};
    }
    std::ifstream input(file, std::ios::binary | std::ios::ate);
    const auto size = input.tellg();
    if (size <= 0 || size > static_cast<std::streamoff>(Movie::max_size)) {
        error = "Could not open TAS movie, or file is empty or larger than 64 MiB";
        return {};
    }
    std::string data(static_cast<std::size_t>(size), '\0');
    if (!input.seekg(0) || !input.read(data.data(), static_cast<std::streamsize>(data.size()))) {
        error = "Could not read TAS movie";
        return {};
    }
    return Movie::parse(extension == u8".fm2" ? MovieFormat::FM2 : MovieFormat::BK2, data, error);
}

}
