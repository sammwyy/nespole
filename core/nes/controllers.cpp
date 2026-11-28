#include "nes/controllers.hpp"

#include <algorithm>
#include <cstdlib>

namespace nespole::nes {
namespace {

std::uint8_t reverse8(std::uint8_t b) {
    b = static_cast<std::uint8_t>(((b & 0xf0u) >> 4) | ((b & 0x0fu) << 4));
    b = static_cast<std::uint8_t>(((b & 0xccu) >> 2) | ((b & 0x33u) << 2));
    b = static_cast<std::uint8_t>(((b & 0xaau) >> 1) | ((b & 0x55u) << 1));
    return b;
}

std::uint8_t encode_mouse_delta(int delta) {
    const bool neg = delta < 0;
    const int mag = std::min(127, std::abs(delta));
    return reverse8(static_cast<std::uint8_t>((neg ? 0x80 : 0x00) | mag));
}

std::uint16_t reverse_vaus_pot(std::uint16_t pot) {
    const std::uint16_t inv = (~pot) & 0x1ffu;
    std::uint16_t rev9 = 0;
    for (unsigned i = 0; i < 9; ++i) {
        if (inv & (1u << (8 - i))) rev9 |= static_cast<std::uint16_t>(1u << i);
    }
    return rev9;
}

}

void ControllerBus::reset_state() {
    serial_ = {0xffffffffu, 0xffffffffu};
    serial_aux_ = {0xffffu, 0xffffu};
    exp_serial_ = {0xffffffffu, 0xffffffffu};
    out_latch_ = fb_row_ = fb_column_ = 0;
    fb_enabled_ = false;
}

void ControllerBus::set_port_type(unsigned port, ControllerType type) {
    if (port >= 2) return;
    if (type == ControllerType::FourScore) {
        types_[0] = types_[1] = ControllerType::FourScore;
    } else {
        if (types_[port] == ControllerType::FourScore) {
            types_[0] = types_[1] = ControllerType::Standard;
        }
        types_[port] = type;
    }
    reset_state();
}

void ControllerBus::set_expansion(ExpansionDevice dev) {
    expansion_ = dev;
    reset_state();
}

void ControllerBus::set_family_basic_key(unsigned row, unsigned col, bool pressed) {
    if (row >= fb_matrix_.size() || col >= 8) return;
    const auto bit = static_cast<std::uint8_t>(1u << col);
    if (pressed) fb_matrix_[row] |= bit;
    else fb_matrix_[row] &= static_cast<std::uint8_t>(~bit);
}

void ControllerBus::set_pointer(const PointerState& ptr) {
    pointer_ = ptr;
    if (ptr.x >= 0 && ptr.x < 256) {
        vaus_pot_ = static_cast<std::uint16_t>(0x54 + ptr.x);
    }
}

void ControllerBus::write_out(std::uint8_t out_bits) {
    out_bits &= 7u;
    if (expansion_ == ExpansionDevice::FamilyBasicKeyboard) {
        if (out_bits & 1u) {
            fb_row_ = 0;
            fb_column_ = 0;
        } else {
            const std::uint8_t prev_col = (out_latch_ >> 1) & 1u;
            const std::uint8_t next_col = (out_bits >> 1) & 1u;
            if (prev_col && !next_col) {
                fb_row_ = static_cast<std::uint8_t>((fb_row_ + 1) % 10);
            }
            fb_column_ = next_col;
        }
        fb_enabled_ = (out_bits & 4u) != 0;
    }
    out_latch_ = out_bits;
}

void ControllerBus::latch(const std::array<std::uint16_t, 2>& pads) {
    for (unsigned p = 0; p < 2; ++p) {
        switch (types_[p]) {
        case ControllerType::Unplugged:
            serial_[p] = 0u;
            break;
        case ControllerType::Standard:
            serial_[p] = 0xffffff00u | (pads[p] & 0xffu);
            break;
        case ControllerType::FourScore: {
            const std::uint32_t sig = (p == 0) ? 0x08u : 0x04u;
            serial_[p] = 0xff000000u | (sig << 16) |
                         (static_cast<std::uint32_t>(extra_pads_[p] & 0xffu) << 8) |
                         (pads[p] & 0xffu);
            break;
        }
        case ControllerType::Vaus:
            serial_[p] = reverse_vaus_pot(vaus_pot_);
            break;
        case ControllerType::PowerPad: {
            const std::uint16_t b = pads[p];
            const auto btn = [&](unsigned n) -> std::uint32_t { return (b >> (n - 1)) & 1u; };
            serial_[p] = 0xffffff00u |
                         (btn(2) << 0) | (btn(1) << 1) | (btn(5) << 2) | (btn(9) << 3) |
                         (btn(6) << 4) | (btn(10) << 5) | (btn(11) << 6) | (btn(7) << 7);
            serial_aux_[p] = 0xfff0u |
                             static_cast<std::uint16_t>((btn(4) << 0) | (btn(3) << 1) | (btn(12) << 2) | (btn(8) << 3));
            break;
        }
        case ControllerType::SnesPad:
            serial_[p] = 0xffff0000u | (pads[p] & 0x0fffu);
            break;
        case ControllerType::VirtualBoy:
            // 14 buttons + signature bit 14 = 1 (wire nibble 0010 -> bit 14 = 1, bit 12/13/15 = 0)
            serial_[p] = 0xffff0000u | 0x4000u | (pads[p] & 0x3fffu);
            break;
        case ControllerType::SnesMouse: {
            const std::uint8_t b1 = reverse8(static_cast<std::uint8_t>(
                (pointer_.secondary ? 0x80 : 0x00) |
                (pointer_.primary ? 0x40 : 0x00) |
                ((mouse_sensitivity_ & 3u) << 4) | 0x01u));
            const std::uint8_t dy = encode_mouse_delta(pointer_.dy);
            const std::uint8_t dx = encode_mouse_delta(pointer_.dx);
            serial_[p] = (static_cast<std::uint32_t>(dx) << 24) |
                         (static_cast<std::uint32_t>(dy) << 16) |
                         (static_cast<std::uint32_t>(b1) << 8);
            pointer_.dx = 0;
            pointer_.dy = 0;
            break;
        }
        case ControllerType::Zapper:
            serial_[p] = 0xffffffffu;
            break;
        }
    }

    switch (expansion_) {
    case ExpansionDevice::HoriFourPlayers:
        exp_serial_[0] = 0xffffff00u | (extra_pads_[0] & 0xffu);
        exp_serial_[1] = 0xffffff00u | (extra_pads_[1] & 0xffu);
        break;
    case ExpansionDevice::FamicomVaus:
        exp_serial_[1] = reverse_vaus_pot(vaus_pot_);
        break;
    case ExpansionDevice::SuborMouse: {
        const int dx = std::clamp(pointer_.dx, -31, 31);
        const int dy = std::clamp(pointer_.dy, -31, 31);
        const std::uint8_t pkt = reverse8(static_cast<std::uint8_t>(
            (pointer_.primary ? 0x80 : 0x00) |
            (pointer_.secondary ? 0x40 : 0x00) |
            ((dx < 0 ? 0x20 : 0x00) | (dx != 0 ? 0x10 : 0x00)) |
            ((dy < 0 ? 0x08 : 0x00) | (dy != 0 ? 0x04 : 0x00))));
        exp_serial_[1] = pkt;
        pointer_.dx = pointer_.dy = 0;
        break;
    }
    default:
        break;
    }
}

void ControllerBus::shift(unsigned port, bool strobe) {
    if (port >= 2) return;
    if (strobe) {
        if (types_[port] == ControllerType::SnesMouse) {
            mouse_sensitivity_ = static_cast<std::uint8_t>((mouse_sensitivity_ + 1) % 3);
        }
        return;
    }
    const std::uint32_t fill = (types_[port] == ControllerType::Unplugged ||
                                types_[port] == ControllerType::Vaus ||
                                types_[port] == ControllerType::SnesMouse)
        ? 0u : 0x80000000u;
    serial_[port] = (serial_[port] >> 1) | fill;
    serial_aux_[port] = static_cast<std::uint16_t>((serial_aux_[port] >> 1) | 0x8000u);

    const std::uint32_t exp_fill = (expansion_ == ExpansionDevice::FamicomVaus ||
                                    expansion_ == ExpansionDevice::SuborMouse)
        ? 0u : 0x80000000u;
    exp_serial_[port] = (exp_serial_[port] >> 1) | exp_fill;
}

std::uint8_t ControllerBus::driven_mask(unsigned port, bool famicom_model) const {
    std::uint8_t mask = 0x1fu;
    if (port == 0 && famicom_model) mask |= 0x04u;
    return mask;
}

bool ControllerBus::zapper_light(int scanline, int dot, std::span<const std::uint8_t> pixels) const {
    if (pointer_.x >= 0 && pointer_.x < 256 && pointer_.y >= 0 && pointer_.y < 240 &&
        scanline >= pointer_.y && scanline <= pointer_.y + 25 &&
        (scanline > pointer_.y || dot >= pointer_.x)) {
        const std::size_t idx = (static_cast<std::size_t>(pointer_.y) * 256u + static_cast<std::size_t>(pointer_.x)) * 4u;
        if (idx + 2 < pixels.size()) {
            const unsigned luma = unsigned(pixels[idx]) + unsigned(pixels[idx + 1]) + unsigned(pixels[idx + 2]);
            return luma >= 240;
        }
    }
    return false;
}

std::uint8_t ControllerBus::read_bits(unsigned port, bool famicom_model, int scanline, int dot,
                                      std::span<const std::uint8_t> pixels) const {
    if (port >= 2) return 0;
    std::uint8_t out = 0;
    if (port == 0 && famicom_model && famicom_mic_) out |= 0x04u;

    switch (types_[port]) {
    case ControllerType::Unplugged:
        break;
    case ControllerType::Standard:
    case ControllerType::FourScore:
    case ControllerType::SnesPad:
    case ControllerType::SnesMouse:
    case ControllerType::VirtualBoy:
        out |= static_cast<std::uint8_t>(serial_[port] & 1u);
        break;
    case ControllerType::Vaus:
        if (pointer_.primary) out |= 0x08u;
        out |= static_cast<std::uint8_t>((serial_[port] & 1u) << 4);
        break;
    case ControllerType::PowerPad:
        out |= static_cast<std::uint8_t>(((serial_[port] & 1u) << 3) | ((serial_aux_[port] & 1u) << 4));
        break;
    case ControllerType::Zapper:
        if (!zapper_light(scanline, dot, pixels)) out |= 0x08u;
        if (pointer_.primary) out |= 0x10u;
        break;
    }

    // Famicom 15-pin expansion bus lines ($4016 D1 / $4017 D1..D4)
    switch (expansion_) {
    case ExpansionDevice::None:
        break;
    case ExpansionDevice::HoriFourPlayers:
        out |= static_cast<std::uint8_t>((exp_serial_[port] & 1u) << 1);
        break;
    case ExpansionDevice::FamicomVaus:
        if (port == 0 && pointer_.primary) out |= 0x02u;
        if (port == 1) out |= static_cast<std::uint8_t>((exp_serial_[1] & 1u) << 1);
        break;
    case ExpansionDevice::FamicomZapper:
        if (port == 1) {
            if (!zapper_light(scanline, dot, pixels)) out |= 0x08u;
            if (pointer_.primary) out |= 0x10u;
        }
        break;
    case ExpansionDevice::FamilyBasicKeyboard:
        if (port == 1 && fb_enabled_) {
            std::uint8_t nibble = 0x0fu; // Active-low on $4017 bits 1..4
            if (fb_row_ < fb_matrix_.size()) {
                const std::uint8_t row_bits = fb_matrix_[fb_row_];
                const std::uint8_t pressed = fb_column_ ? ((row_bits >> 4) & 0x0fu) : (row_bits & 0x0fu);
                nibble = static_cast<std::uint8_t>((~pressed) & 0x0fu);
            }
            out |= static_cast<std::uint8_t>(nibble << 1);
        }
        break;
    case ExpansionDevice::FamilyTrainer:
        if (port == 1) {
            // Active-low row select in out_latch_ bits 2..0: bit2=0 -> row 0 (1..4), bit1=0 -> row 1 (5..8), bit0=0 -> row 2 (9..12)
            std::uint8_t pressed4 = 0;
            if ((out_latch_ & 4u) == 0) pressed4 |= static_cast<std::uint8_t>(trainer_buttons_ & 0x0fu);
            if ((out_latch_ & 2u) == 0) pressed4 |= static_cast<std::uint8_t>((trainer_buttons_ >> 4) & 0x0fu);
            if ((out_latch_ & 1u) == 0) pressed4 |= static_cast<std::uint8_t>((trainer_buttons_ >> 8) & 0x0fu);
            // D4..D1 map to columns 1..4 reversed (D4=col1, D3=col2, D2=col3, D1=col4), active-low
            std::uint8_t rev4 = static_cast<std::uint8_t>(
                ((pressed4 & 1u) << 3) | ((pressed4 & 2u) << 1) |
                ((pressed4 & 4u) >> 1) | ((pressed4 & 8u) >> 3));
            out |= static_cast<std::uint8_t>((~rev4 & 0x0fu) << 1);
        }
        break;
    case ExpansionDevice::ExcitingBoxing:
        if (port == 1) {
            const std::uint8_t grp = (out_latch_ & 2u) ? ((trainer_buttons_ >> 4) & 0x0fu) : (trainer_buttons_ & 0x0fu);
            out |= static_cast<std::uint8_t>((~grp & 0x0fu) << 1);
        }
        break;
    case ExpansionDevice::SuborMouse:
        if (port == 1) out |= static_cast<std::uint8_t>((exp_serial_[1] & 1u) << 1);
        break;
    }
    return out;
}

}
