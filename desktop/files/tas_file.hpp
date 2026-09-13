#pragma once

#include "common/tas.hpp"

#include <filesystem>

namespace nespole::tas {

std::optional<Movie> load_movie_file(const std::filesystem::path& file, std::string& error);

}
