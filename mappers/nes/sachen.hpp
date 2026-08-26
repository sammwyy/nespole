#pragma once

#include <cstdint>

namespace nespole::nes {

constexpr bool sachen_expansion_selected(std::uint16_t a, std::uint16_t mask = 0xe100) {
    return (a & mask) == 0x4100;
}

}
