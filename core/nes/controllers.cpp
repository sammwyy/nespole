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

}

void ControllerBus::reset_state() {
    serial_ = {0xffffffffu, 0xffffffffu};
    serial_aux_ = {0xffffu, 0xffffu};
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

void ControllerBus::set_pointer(const PointerState& ptr) {
    pointer_ = ptr;
    if (ptr.x >= 0 && ptr.x < 256) {
        // Map X [0..255] into standard Arkanoid range [0x54..0x154]
        vaus_pot_ = static_cast<std::uint16_t>(0x54 + ptr.x);
    }
}

void ControllerBus::latch(const std::array<std::uint16_t, 2>& pads) {
    for (unsigned p = 0; p < 2; ++p) {
        switch (types_[p]) {
        case ControllerType::Standard:
            serial_[p] = 0xffffff00u | (pads[p] & 0xffu);
            break;
        case ControllerType::FourScore: {
            const std::uint32_t sig = (p == 0) ? 0x08u : 0x04u; // ROLs into $10 on $4016 and $20 on $4017
            serial_[p] = 0xff000000u | (sig << 16) |
                         (static_cast<std::uint32_t>(extra_pads_[p] & 0xffu) << 8) |
                         (pads[p] & 0xffu);
            break;
        }
        case ControllerType::Vaus: {
            const std::uint16_t inv = (~vaus_pot_) & 0x1ffu;
            std::uint16_t rev9 = 0;
            for (unsigned i = 0; i < 9; ++i) {
                if (inv & (1u << (8 - i))) rev9 |= static_cast<std::uint16_t>(1u << i);
            }
            serial_[p] = rev9; // Shifts 0s after 9th bit on Vaus ADC
            break;
        }
        case ControllerType::PowerPad: {
            // 12-bit mask in pads[p] (bit 0 = button 1 .. bit 11 = button 12)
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
            // 12 buttons in SNES wire order + 4 zero signature bits + trailing 1s
            serial_[p] = 0xffff0000u | (pads[p] & 0x0fffu);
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
}

void ControllerBus::shift(unsigned port, bool strobe) {
    if (port >= 2) return;
    if (strobe) {
        if (types_[port] == ControllerType::SnesMouse) {
            mouse_sensitivity_ = static_cast<std::uint8_t>((mouse_sensitivity_ + 1) % 3);
        }
        return;
    }
    const std::uint32_t fill = (types_[port] == ControllerType::Vaus || types_[port] == ControllerType::SnesMouse)
        ? 0u : 0x80000000u;
    serial_[port] = (serial_[port] >> 1) | fill;
    serial_aux_[port] = static_cast<std::uint16_t>((serial_aux_[port] >> 1) | 0x8000u);
}

std::uint8_t ControllerBus::driven_mask(unsigned port, bool famicom_model) const {
    std::uint8_t mask = 0x1fu;
    if (port == 0 && famicom_model) mask |= 0x04u;
    return mask;
}

std::uint8_t ControllerBus::read_bits(unsigned port, bool famicom_model, int scanline, int dot,
                                      std::span<const std::uint8_t> pixels) const {
    if (port >= 2) return 0;
    std::uint8_t out = 0;
    if (port == 0 && famicom_model && famicom_mic_) out |= 0x04u;

    switch (types_[port]) {
    case ControllerType::Standard:
    case ControllerType::FourScore:
    case ControllerType::SnesPad:
    case ControllerType::SnesMouse:
        out |= static_cast<std::uint8_t>(serial_[port] & 1u);
        break;
    case ControllerType::Vaus:
        if (pointer_.primary) out |= 0x08u;
        out |= static_cast<std::uint8_t>((serial_[port] & 1u) << 4);
        break;
    case ControllerType::PowerPad:
        out |= static_cast<std::uint8_t>(((serial_[port] & 1u) << 3) | ((serial_aux_[port] & 1u) << 4));
        break;
    case ControllerType::Zapper: {
        bool light = false;
        if (pointer_.x >= 0 && pointer_.x < 256 && pointer_.y >= 0 && pointer_.y < 240 &&
            scanline >= pointer_.y && scanline <= pointer_.y + 25 &&
            (scanline > pointer_.y || dot >= pointer_.x)) {
            const std::size_t idx = (static_cast<std::size_t>(pointer_.y) * 256u + static_cast<std::size_t>(pointer_.x)) * 4u;
            if (idx + 2 < pixels.size()) {
                const unsigned luma = unsigned(pixels[idx]) + unsigned(pixels[idx + 1]) + unsigned(pixels[idx + 2]);
                light = luma >= 240;
            }
        }
        if (!light) out |= 0x08u;          // Bit 3: 0 = light detected, 1 = no light
        if (pointer_.primary) out |= 0x10u; // Bit 4: 1 = trigger pulled
        break;
    }
    }
    return out;
}

}
