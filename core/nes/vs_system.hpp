#pragma once

#include <array>
#include <cstdint>
#include <optional>

namespace nespole::nes {

struct RomHeader;

struct VsPpuProfile {
    const std::array<std::uint32_t, 64>* palette{};
    bool rgb_timing{};
    std::uint8_t status_mask{}, status_id{};
    bool swap_control_mask{};
};

class VsSystem {
public:
    static bool is_dual(const RomHeader&);
    void configure(const RomHeader&);
    const VsPpuProfile& ppu_profile() const;
    bool active() const { return active_; }
    std::uint8_t dip_value() const { return dip_; }
    bool set_dip(std::uint32_t value);
    void set_input(std::uint8_t mask);
    void power();
    void reset();
    std::array<std::uint8_t, 2> route(const std::array<std::uint8_t, 2>& input) const;
    std::uint8_t controller(unsigned port, std::uint8_t serial) const;
    std::optional<std::uint8_t> peek_protection(std::uint16_t address) const;
    std::optional<std::uint8_t> read_protection(std::uint16_t address);
    void write(std::uint16_t address, std::uint8_t value);
    bool chr_bank() const { return chr_bank_; }
    bool coin_counter_line() const { return coin_counter_line_; }
    bool out1() const { return out1_; }
    unsigned hardware_type() const { return hardware_; }

private:
    friend struct StateArchive;
    bool active_{}, swap_ports_{};
    unsigned ppu_type_{}, hardware_{};
    std::uint8_t dip_{}, arcade_input_{}, protection_index_{};
    bool chr_bank_{}, coin_counter_line_{}, out1_{true};
};

}
