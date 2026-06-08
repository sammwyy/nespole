#pragma once

#include <cstdint>
#include <span>
#include <string>

namespace nespole {

inline std::string rom_id(std::span<const std::uint8_t> rom) {
    std::uint64_t hash = 14695981039346656037ull;
    for (auto byte : rom) hash = (hash ^ byte) * 1099511628211ull;
    std::string id(16, '0');
    for (auto it = id.rbegin(); it != id.rend(); ++it) {
        *it = "0123456789abcdef"[hash & 15];
        hash >>= 4;
    }
    return id;
}

}
