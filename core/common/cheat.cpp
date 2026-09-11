#include "common/cheat.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <charconv>
#include <cstdio>

namespace nespole {
namespace {

constexpr std::string_view nes_gg_alphabet = "APZLGITYEOXUKSVN";
constexpr std::string_view snes_gg_alphabet = "DF4709156BC8A23E";

std::string trim_upper(std::string_view in) {
    std::string out;
    for (unsigned char ch : in) {
        if (!std::isspace(ch)) out.push_back(static_cast<char>(std::toupper(ch)));
    }
    return out;
}

bool parse_hex(std::string_view text, std::uint32_t& out) {
    if (text.starts_with("0X")) text.remove_prefix(2);
    else if (text.starts_with('$')) text.remove_prefix(1);
    if (text.empty() || text.size() > 8) return false;
    const auto* end = text.data() + text.size();
    const auto res = std::from_chars(text.data(), end, out, 16);
    return res.ec == std::errc{} && res.ptr == end;
}

std::optional<DecodedCheat> decode_nes_gg(std::string_view cleaned, std::string& error) {
    if (cleaned.size() != 6 && cleaned.size() != 8) return std::nullopt;
    std::array<std::uint8_t, 8> n{};
    for (std::size_t i = 0; i < cleaned.size(); ++i) {
        const auto pos = nes_gg_alphabet.find(cleaned[i]);
        if (pos == std::string_view::npos) {
            error = "Invalid NES Game Genie character";
            return std::nullopt;
        }
        n[i] = static_cast<std::uint8_t>(pos);
    }

    const std::uint16_t address = static_cast<std::uint16_t>(
        0x8000u |
        ((n[3] & 7u) << 12) |
        ((n[5] & 7u) << 8) |
        ((n[4] & 8u) << 8) |
        ((n[2] & 7u) << 4) |
        ((n[1] & 8u) << 4) |
        (n[4] & 7u) |
        (n[3] & 8u));

    std::uint8_t value{};
    std::optional<std::uint8_t> compare;
    if (cleaned.size() == 6) {
        value = static_cast<std::uint8_t>(
            ((n[1] & 7u) << 4) | ((n[0] & 8u) << 4) | (n[0] & 7u) | (n[5] & 8u));
    } else {
        value = static_cast<std::uint8_t>(
            ((n[1] & 7u) << 4) | ((n[0] & 8u) << 4) | (n[0] & 7u) | (n[7] & 8u));
        compare = static_cast<std::uint8_t>(
            ((n[7] & 7u) << 4) | ((n[6] & 8u) << 4) | (n[6] & 7u) | (n[5] & 8u));
    }

    CheatRule rule{CheatKind::CpuBusOverride, address, value, compare, true};
    return DecodedCheat{std::string(cleaned), {rule}};
}

std::optional<DecodedCheat> decode_snes_gg(std::string_view cleaned, std::string& error) {
    std::string hex_code;
    if (cleaned.size() == 9 && cleaned[4] == '-') {
        hex_code = std::string(cleaned.substr(0, 4)) + std::string(cleaned.substr(5, 4));
    } else {
        return std::nullopt;
    }

    std::uint32_t raw = 0;
    for (char ch : hex_code) {
        const auto pos = snes_gg_alphabet.find(ch);
        if (pos == std::string_view::npos) {
            error = "Invalid SNES Game Genie character";
            return std::nullopt;
        }
        raw = (raw << 4) | static_cast<std::uint32_t>(pos);
    }

    const auto value = static_cast<std::uint8_t>((raw >> 24) & 0xffu);
    const std::uint32_t coded = raw & 0xffffffu;
    const auto bit = [&](unsigned idx) -> std::uint32_t { return (coded >> (23 - idx)) & 1u; };
    // SNES GG 24-bit address permutation: IJKLQROPABCDUVWXEFGHMNST
    constexpr std::array<unsigned, 24> perm{
        8, 9, 10, 11, 16, 17, 14, 15,
        0, 1, 2, 3, 20, 21, 22, 23,
        4, 5, 6, 7, 12, 13, 18, 19
    };
    std::uint32_t address = 0;
    for (unsigned i = 0; i < 24; ++i) {
        address |= bit(i) << (23 - perm[i]);
    }

    std::string norm = hex_code.substr(0, 4) + "-" + hex_code.substr(4, 4);
    CheatRule rule{CheatKind::CpuBusOverride, address, value, std::nullopt, true};
    return DecodedCheat{std::move(norm), {rule}};
}

std::optional<DecodedCheat> decode_single_token(std::string_view token, bool is_snes, std::string& error) {
    // Support ADDR?CMP:VAL, ADDR:VAL:CMP, ADDR:VAL, ADDR=VAL
    const auto sep = token.find_first_of(":=");
    if (sep != std::string_view::npos) {
        auto lhs = token.substr(0, sep);
        auto rhs = token.substr(sep + 1);
        std::optional<std::uint8_t> compare;

        if (const auto q = lhs.find('?'); q != std::string_view::npos) {
            std::uint32_t cmp_val{};
            if (!parse_hex(lhs.substr(q + 1), cmp_val) || cmp_val > 0xff) {
                error = "Invalid compare byte in cheat code";
                return std::nullopt;
            }
            compare = static_cast<std::uint8_t>(cmp_val);
            lhs = lhs.substr(0, q);
        } else if (const auto second_sep = rhs.find(':'); second_sep != std::string_view::npos) {
            std::uint32_t cmp_val{};
            if (!parse_hex(rhs.substr(second_sep + 1), cmp_val) || cmp_val > 0xff) {
                error = "Invalid compare byte in cheat code";
                return std::nullopt;
            }
            compare = static_cast<std::uint8_t>(cmp_val);
            rhs = rhs.substr(0, second_sep);
        }

        std::uint32_t address{}, value{};
        if (!parse_hex(lhs, address) || !parse_hex(rhs, value) || value > 0xff) {
            error = "Expected hex address and byte value (e.g. 007E:05 or 8000?A9:00)";
            return std::nullopt;
        }
        const std::uint32_t max_addr = is_snes ? 0xffffffu : 0xffffu;
        if (address > max_addr) {
            error = "Cheat address exceeds system bus range";
            return std::nullopt;
        }

        const bool ram = is_snes
            ? ((address >= 0x7e0000u && address < 0x800000u) ||
               (((address >> 16) & 0x7fu) < 0x40u && (address & 0xffffu) < 0x2000u))
            : (address < 0x2000u || (address >= 0x6000u && address < 0x8000u));
        const auto kind = (!compare && ram) ? CheatKind::RamOverride : CheatKind::CpuBusOverride;
        CheatRule rule{kind, address, static_cast<std::uint8_t>(value), compare, true};
        return DecodedCheat{format_raw_cheat(rule, is_snes), {rule}};
    }

    if (is_snes) {
        if (token.size() == 9 && token[4] == '-') return decode_snes_gg(token, error);
        if (token.size() == 8) {
            std::uint32_t packed{};
            if (parse_hex(token, packed)) {
                const std::uint32_t address = (packed >> 8) & 0xffffffu;
                const auto value = static_cast<std::uint8_t>(packed & 0xffu);
                const bool ram = (address >= 0x7e0000u && address < 0x800000u) ||
                                 (((address >> 16) & 0x7fu) < 0x40u && (address & 0xffffu) < 0x2000u);
                CheatRule rule{ram ? CheatKind::RamOverride : CheatKind::CpuBusOverride, address, value, std::nullopt, true};
                return DecodedCheat{std::string(token), {rule}};
            }
        }
        error = "Expected SNES Game Genie (XXXX-XXXX), PAR (7EXXXXYY), or raw (ADDR:VAL)";
        return std::nullopt;
    }

    if (token.size() == 8) {
        // Could be NES Pro Action Replay (00ADDRVV) if all hex and starts with 00, otherwise 8-char Game Genie
        std::uint32_t packed{};
        if (token.starts_with("00") && parse_hex(token, packed)) {
            const std::uint32_t address = (packed >> 8) & 0xffffu;
            const auto value = static_cast<std::uint8_t>(packed & 0xffu);
            const auto kind = address < 0x8000u ? CheatKind::RamOverride : CheatKind::CpuBusOverride;
            CheatRule rule{kind, address, value, std::nullopt, true};
            return DecodedCheat{std::string(token), {rule}};
        }
    }
    if (token.size() == 6 || token.size() == 8) {
        return decode_nes_gg(token, error);
    }

    error = "Expected NES Game Genie (6 or 8 letters), PAR (00ADDRVV), or raw (ADDR:VAL)";
    return std::nullopt;
}

}

std::optional<DecodedCheat> decode_cheat_code(std::string_view code, bool is_snes, std::string& error) {
    const auto cleaned = trim_upper(code);
    if (cleaned.empty()) {
        error = "Cheat code cannot be empty";
        return std::nullopt;
    }

    DecodedCheat combined;
    std::size_t start = 0;
    while (start < cleaned.size()) {
        const auto sep = cleaned.find_first_of("+;,", start);
        const auto part = std::string_view(cleaned).substr(start, sep == std::string::npos ? std::string::npos : sep - start);
        if (!part.empty()) {
            auto single = decode_single_token(part, is_snes, error);
            if (!single) return std::nullopt;
            if (!combined.normalized.empty()) combined.normalized += '+';
            combined.normalized += single->normalized;
            combined.rules.insert(combined.rules.end(), single->rules.begin(), single->rules.end());
        }
        if (sep == std::string::npos) break;
        start = sep + 1;
    }

    if (combined.rules.empty()) {
        error = "Cheat code cannot be empty";
        return std::nullopt;
    }
    error.clear();
    return combined;
}

std::string encode_nes_game_genie(std::uint16_t address, std::uint8_t value, std::optional<std::uint8_t> compare) {
    address &= 0x7fffu;
    std::array<std::uint8_t, 8> n{};
    n[0] = static_cast<std::uint8_t>((value & 7u) | ((value >> 4) & 8u));
    n[1] = static_cast<std::uint8_t>(((value >> 4) & 7u) | ((address >> 4) & 8u));
    n[2] = static_cast<std::uint8_t>(((address >> 4) & 7u) | 8u);
    n[3] = static_cast<std::uint8_t>(((address >> 12) & 7u) | (address & 8u));
    n[4] = static_cast<std::uint8_t>((address & 7u) | ((address >> 8) & 8u));

    std::string out;
    if (!compare) {
        n[5] = static_cast<std::uint8_t>(((address >> 8) & 7u) | (value & 8u));
        out.resize(6);
        for (std::size_t i = 0; i < 6; ++i) out[i] = nes_gg_alphabet[n[i] & 15u];
    } else {
        const auto cmp = *compare;
        n[5] = static_cast<std::uint8_t>(((address >> 8) & 7u) | (cmp & 8u));
        n[6] = static_cast<std::uint8_t>((cmp & 7u) | ((cmp >> 4) & 8u));
        n[7] = static_cast<std::uint8_t>(((cmp >> 4) & 7u) | (value & 8u));
        out.resize(8);
        for (std::size_t i = 0; i < 8; ++i) out[i] = nes_gg_alphabet[n[i] & 15u];
    }
    return out;
}

std::string format_raw_cheat(const CheatRule& rule, bool is_snes) {
    char buf[32]{};
    if (rule.compare) {
        std::snprintf(buf, sizeof buf, is_snes ? "%06X?%02X:%02X" : "%04X?%02X:%02X",
                      rule.address, *rule.compare, rule.value);
    } else {
        std::snprintf(buf, sizeof buf, is_snes ? "%06X:%02X" : "%04X:%02X",
                      rule.address, rule.value);
    }
    return buf;
}

}
