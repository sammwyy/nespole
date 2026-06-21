#pragma once

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace nespole {

enum class PatchFormat { IPS, BPS, UPS, Unknown };

PatchFormat detect_patch(std::span<const std::uint8_t> patch);
std::uint32_t crc32(std::span<const std::uint8_t> bytes);
std::optional<std::vector<std::uint8_t>> apply_patch(std::span<const std::uint8_t> rom,
    std::span<const std::uint8_t> patch, std::string& error);

}
