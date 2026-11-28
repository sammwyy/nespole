#pragma once

#include <array>
#include <cstdint>
#include <span>

namespace nespole::nes {

enum class ControllerType : std::uint8_t {
    Standard = 0,
    FourScore = 1,
    Zapper = 2,
    Vaus = 3,
    PowerPad = 4,
    SnesPad = 5,
    SnesMouse = 6,
    Unplugged = 7,
    VirtualBoy = 8,
};

enum class ExpansionDevice : std::uint8_t {
    None = 0,
    HoriFourPlayers = 1,
    FamilyBasicKeyboard = 2,
    FamicomVaus = 3,
    FamilyTrainer = 4,
    FamicomZapper = 5,
    ExcitingBoxing = 6,
    SuborMouse = 7,
};

struct PointerState {
    int x{-1};
    int y{-1};
    int dx{};
    int dy{};
    bool primary{};
    bool secondary{};
};

class ControllerBus {
public:
    void reset_state();
    void set_port_type(unsigned port, ControllerType type);
    ControllerType port_type(unsigned port) const { return port < 2 ? types_[port] : ControllerType::Standard; }

    void set_expansion(ExpansionDevice dev);
    ExpansionDevice expansion() const { return expansion_; }

    void set_famicom_mic(bool active) { famicom_mic_ = active; }
    bool famicom_mic() const { return famicom_mic_; }

    void set_extra_pad(unsigned index, std::uint16_t buttons) {
        if (index < extra_pads_.size()) extra_pads_[index] = buttons;
    }
    void set_family_trainer_buttons(std::uint16_t mask12) { trainer_buttons_ = mask12 & 0x0fffu; }
    void set_family_basic_key(unsigned row, unsigned col, bool pressed);
    void clear_family_basic_keys() { fb_matrix_.fill(0); }
    void set_pointer(const PointerState& ptr);
    void set_vaus_pot(std::uint16_t pot) { vaus_pot_ = pot & 0x1ffu; }

    bool non_default() const {
        return types_[0] != ControllerType::Standard || types_[1] != ControllerType::Standard ||
               expansion_ != ExpansionDevice::None || famicom_mic_;
    }

    void write_out(std::uint8_t out_bits);
    void latch(const std::array<std::uint16_t, 2>& pads);
    void shift(unsigned port, bool strobe);
    std::uint8_t read_bits(unsigned port, bool famicom_model, int scanline, int dot,
                           std::span<const std::uint8_t> pixels) const;
    std::uint8_t driven_mask(unsigned port, bool famicom_model) const;

private:
    bool zapper_light(int scanline, int dot, std::span<const std::uint8_t> pixels) const;

    std::array<ControllerType, 2> types_{ControllerType::Standard, ControllerType::Standard};
    ExpansionDevice expansion_{ExpansionDevice::None};
    std::array<std::uint16_t, 2> extra_pads_{}; // Player 3 & Player 4 (Four Score / Hori 4P)
    std::array<std::uint32_t, 2> serial_{0xffffffffu, 0xffffffffu};
    std::array<std::uint16_t, 2> serial_aux_{0xffffu, 0xffffu};
    std::array<std::uint32_t, 2> exp_serial_{0xffffffffu, 0xffffffffu};
    std::array<std::uint8_t, 9> fb_matrix_{};   // Family BASIC 9 rows x 8 cols (1 = pressed)
    std::uint16_t trainer_buttons_{};           // 12-bit mask for Family Trainer / Exciting Boxing
    PointerState pointer_{};
    std::uint16_t vaus_pot_{0x104};
    std::uint8_t mouse_sensitivity_{};
    std::uint8_t out_latch_{};
    std::uint8_t fb_row_{};
    std::uint8_t fb_column_{};
    bool fb_enabled_{};
    bool famicom_mic_{};
};

}
