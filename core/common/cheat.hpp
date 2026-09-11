#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace nespole {

enum class CheatKind : std::uint8_t {
    RamOverride,      // Continuously write value to WRAM / CPU RAM each frame or access
    CpuBusOverride,   // Intercept CPU bus reads at address (optional compare byte, e.g. Game Genie)
};

struct CheatRule {
    CheatKind kind{CheatKind::CpuBusOverride};
    std::uint32_t address{};
    std::uint8_t value{};
    std::optional<std::uint8_t> compare;
    bool enabled{true};
};

struct DecodedCheat {
    std::string normalized;
    std::vector<CheatRule> rules;
};

// Decodes NES Game Genie (6/8-letter), Pro Action Replay / Raw ("ADDR:VAL" or "ADDR?CMP:VAL" or "ADDR=VAL"),
// and SNES Game Genie ("XXXX-XXXX") or SNES PAR ("XXXXXX:XX" / "7EXXXXYY").
std::optional<DecodedCheat> decode_cheat_code(std::string_view code, bool is_snes, std::string& error);
std::string encode_nes_game_genie(std::uint16_t address, std::uint8_t value, std::optional<std::uint8_t> compare = std::nullopt);
std::string format_raw_cheat(const CheatRule& rule, bool is_snes);

}
