#pragma once

#include "common/patch.hpp"

#include <filesystem>

namespace nespole {

std::optional<std::vector<std::uint8_t>> apply_patch_file(std::span<const std::uint8_t> rom,
    const std::filesystem::path& file, std::string& error);

}
