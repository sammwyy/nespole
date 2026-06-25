#pragma once

#include <cstdint>
#include <filesystem>
#include <span>

bool write_png(const std::filesystem::path& path, int width, int height,
               std::span<const std::uint8_t> pixels);
