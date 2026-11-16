#include "nes/vs_system.hpp"

#include "common/system.hpp"
#include "nes/rom_header.hpp"

namespace nespole::nes {
namespace {

template<std::size_t N>
consteval auto rgb_palette(const char (&dac)[N]) {
    static_assert(N == 64 * 3 + 1);
    std::array<std::uint32_t, 64> palette{};
    for (unsigned i = 0; i < palette.size(); ++i) {
        for (unsigned channel = 0; channel < 3; ++channel)
            palette[i] = (palette[i] << 8) | (255 * (dac[i * 3 + channel] - '0') / 7);
    }
    return palette;
}

// 3-bit DAC values from NESdev's PPU palettes.
constexpr auto rgb_2c03 = rgb_palette(
    "333014006326403503510420320120031040022000000000"
    "555036027407507704700630430140040053044000000000"
    "777357447637707737740750660360070276077000000000"
    "777567657757747755764772773572473276467000000000");
constexpr auto rgb_2c04_0001 = rgb_palette(
    "755637700447044120222704777333750503403660320777"
    "357653310360467657764027760276000200666444707014"
    "003567757070077022053507000420747510407006740000"
    "000140555031572326770630020036040111773737430473");
constexpr auto rgb_2c04_0002 = rgb_palette(
    "000750430572473737044567700407773747777637467040"
    "020357510666053360200447222707003276657320000326"
    "403764740757036310555006507760333120027000660777"
    "653111070630022014704140000077420770755503031444");
constexpr auto rgb_2c04_0003 = rgb_palette(
    "507737473555040777567120014000764320704666653467"
    "447044503027140430630053333326000006700510747755"
    "637020003770111750740777360403357707036444000310"
    "077200572757420070660222031000657773407276760022");
constexpr auto rgb_2c04_0004 = rgb_palette(
    "430326044660000755014630555310070003764770040572"
    "737200027747000222510740653053447140403000473357"
    "503031420006407507333704022666036020111773444707"
    "757777320700760276777467000750637567360657077120");

constexpr VsPpuProfile home{}, rgb{&rgb_2c03, true};
constexpr std::array profiles{
    rgb, rgb, VsPpuProfile{&rgb_2c04_0001, true}, VsPpuProfile{&rgb_2c04_0002, true},
    VsPpuProfile{&rgb_2c04_0003, true}, VsPpuProfile{&rgb_2c04_0004, true}, rgb, rgb,
    VsPpuProfile{&rgb_2c03, true, 0x1f, 0x1b, true}, VsPpuProfile{&rgb_2c03, true, 0x3f, 0x3d, true},
    VsPpuProfile{&rgb_2c03, true, 0x1f, 0x1c, true}, VsPpuProfile{&rgb_2c03, true, 0x1f, 0x1b, true},
    VsPpuProfile{&rgb_2c03, true, 0x1f, 0x00, true}
};

constexpr auto arcade_mask = ArcadeCoin1 | ArcadeCoin2 | ArcadeService;
constexpr auto start_select = Button::Start | Button::Select;
constexpr unsigned rbi = 1, tko = 2, xevious = 3, ice_climber = 4;
constexpr std::array<std::uint8_t, 32> rbi_data{
    0xff,0xfd,0xf5,0xf4,0xb4,0xb4,0xa6,0x2e, 0x2f,0x6f,0x6f,0x7d,0xd5,0xd4,0x94,0x94,
    0x86,0x2e,0x2f,0x6f,0x6b,0x79,0xd1,0xd0, 0x92,0x92,0x8d,0x65,0x64,0x34,0xb0,0xa2
};
constexpr std::array<std::uint8_t, 32> tko_data{
    0xff,0xbf,0xb7,0x97,0x97,0x17,0x57,0x4f, 0x6f,0x6b,0xeb,0xa9,0xb1,0x90,0x94,0x14,
    0x56,0x4e,0x6f,0x6b,0xeb,0xa9,0xb1,0x90, 0xd4,0x5c,0x3e,0x26,0x87,0x83,0x13,0x00
};

std::uint16_t table_address(unsigned hardware, std::uint16_t address) {
    return hardware == rbi && (address == 0x5600 || address == 0x5601) ? address | 0x0800 : address;
}
}

bool VsSystem::is_dual(const RomHeader& header) {
    return header.console == RomConsole::VsSystem && (header.vs_hardware_type == 5 || header.vs_hardware_type == 6);
}

void VsSystem::configure(const RomHeader& header) {
    *this = {};
    active_ = header.console == RomConsole::VsSystem;
    if (!active_) return;
    ppu_type_ = header.vs_ppu_type;
    hardware_ = header.vs_hardware_type;
    swap_ports_ = header.default_expansion_device == 0x05;
}

const VsPpuProfile& VsSystem::ppu_profile() const {
    if (!active_) return home;
    return ppu_type_ < profiles.size() ? profiles[ppu_type_] : rgb;
}

bool VsSystem::set_dip(std::uint32_t value) {
    if (value > 0xff) return false;
    dip_ = value;
    return true;
}

void VsSystem::set_input(std::uint8_t mask) {
    if (active_) arcade_input_ = mask & arcade_mask;
}

void VsSystem::power() {
    arcade_input_ = 0;
    reset();
}

void VsSystem::reset() {
    protection_index_ = 0;
    chr_bank_ = coin_counter_line_ = false;
    out1_ = true;
}

std::array<std::uint8_t, 2> VsSystem::route(const std::array<std::uint8_t, 2>& input) const {
    if (!active_) return input;
    auto routed = input;
    for (unsigned port = 0; port < routed.size(); ++port) {
        const auto stick = input[port ^ swap_ports_];
        const auto buttons = input[port];
        routed[port] = (stick & ~start_select) |
                       ((buttons & Button::Start) >> 1) | ((buttons & Button::Select) << 1);
        if (hardware_ == ice_climber) routed[port] |= 0x08;
    }
    return routed;
}

std::uint8_t VsSystem::controller(unsigned port, std::uint8_t serial) const {
    if (port) return (dip_ & 0xfc) | serial;
    return ((dip_ & 3) << 3) | arcade_input_ | serial;
}

std::optional<std::uint8_t> VsSystem::peek_protection(std::uint16_t address) const {
    if (hardware_ == rbi || hardware_ == tko) {
        switch (table_address(hardware_, address)) {
        case 0x5e00: return 0;
        case 0x5e01: return (hardware_ == rbi ? rbi_data : tko_data)[protection_index_ & 31];
        }
    } else if (hardware_ == xevious) {
        switch (address) {
        case 0x54ff: return 0x05;
        case 0x5678: return protection_index_ ? 0x01 : 0x00;
        case 0x578f: return protection_index_ ? 0x89 : 0xd1;
        case 0x5567: return protection_index_ ? 0x37 : 0x3e;
        }
    }
    return std::nullopt;
}

std::optional<std::uint8_t> VsSystem::read_protection(std::uint16_t address) {
    const auto result = peek_protection(address);
    if (!result) return result;
    if (hardware_ == xevious) {
        if (address == 0x54ff) protection_index_ ^= 1;
    } else if (table_address(hardware_, address) == 0x5e00) protection_index_ = 0;
    else protection_index_ = (protection_index_ + 1) & 31;
    return result;
}

void VsSystem::write(std::uint16_t address, std::uint8_t value) {
    if (!active_) return;
    if (address == 0x4016) {
        out1_ = (value & 2) != 0;
        chr_bank_ = value & 4;
    } else if ((address & 0xe020) == 0x4020) coin_counter_line_ = value & 1;
}

}
