#pragma once

#include "nes/state_archive.hpp"

#include <array>
#include <cstdint>
#include <span>

namespace nespole::nes {

class Pic16c54 {
public:
    static constexpr std::size_t program_bytes = 1024;

    void load(std::span<const std::uint8_t> bytes) {
        loaded_ = bytes.size() == program_bytes;
        if (loaded_) {
            for (unsigned i = 0; i < rom_.size(); ++i)
                rom_[i] = bytes[i * 2] | ((bytes[i * 2 + 1] & 0x0f) << 8);
        }
    }

    void power() {
        file_.fill(0);
        stack_.fill(0);
        tris_ = {0x0f, 0xff};
        file_[status] = 0x18;
        pc_ = 0x1ff;
        w_ = prescaler_ = timer_delay_ = 0;
        option_ = 0x3f;
        sleeping_ = bubble_ = false;
    }

    bool port_a_low(std::uint8_t mask) const { return ((tris_[0] | file_[porta]) & mask) == 0; }

    void clock(std::uint8_t a, std::uint8_t b) {
        if (!loaded_ || sleeping_) return;
        clock_timer();
        if (bubble_) {
            bubble_ = false;
            return;
        }
        const auto op = rom_[pc_];
        pc_ = (pc_ + 1) & 0x1ff;
        if (op < 0x20) {
            switch (op) {
            case 0x002: option_ = w_ & 0x3f; break;
            case 0x003: file_[status] = (file_[status] | 0x10) & ~0x08; sleeping_ = true; break;
            case 0x004: file_[status] |= 0x18; break;
            case 0x005: tris_[0] = w_ & 0x0f; break;
            case 0x006: tris_[1] = w_; break;
            }
            if ((op == 0x003 || op == 0x004) && (option_ & 8)) prescaler_ = 0;
        } else if (op < 0x400) {
            byte_op(op, a, b);
        } else if (op < 0x800) {
            const auto reg = file_address(op);
            const auto bit = 1u << ((op >> 5) & 7);
            const auto value = read_file(reg, a, b);
            switch (op >> 8) {
            case 4: write_file(reg, value & ~bit); break;
            case 5: write_file(reg, value | bit); break;
            case 6: if (!(value & bit)) jump(pc_ + 1); break;
            case 7: if (value & bit) jump(pc_ + 1); break;
            }
        } else if ((op & 0xe00) == 0xa00) {
            jump(op & 0x1ff);
        } else {
            const std::uint8_t literal = op & 0xff;
            switch (op >> 8) {
            case 8: w_ = literal; jump(stack_[0]); stack_[0] = stack_[1]; break;
            case 9: stack_[1] = stack_[0]; stack_[0] = pc_; jump(literal); break;
            case 12: w_ = literal; break;
            case 13: w_ |= literal; zero(w_); break;
            case 14: w_ &= literal; zero(w_); break;
            case 15: w_ ^= literal; zero(w_); break;
            }
        }
    }

    void sync_state(StateArchive& state) {
        state.fields(file_, stack_, tris_, pc_, w_, option_, prescaler_, timer_delay_, sleeping_, bubble_);
        state.valid &= pc_ < rom_.size() && stack_[0] < rom_.size() && stack_[1] < rom_.size() &&
                       tris_[0] <= 0x0f && option_ <= 0x3f && timer_delay_ <= 2;
    }

private:
    static constexpr unsigned tmr0 = 1, pcl = 2, status = 3, fsr = 4, porta = 5, portb = 6;

    unsigned file_address(std::uint16_t op) const {
        const unsigned reg = op & 0x1f;
        return reg ? reg : file_[fsr] & 0x1f;
    }

    std::uint8_t read_file(unsigned reg, std::uint8_t a, std::uint8_t b) const {
        switch (reg) {
        case 0: return 0;
        case pcl: return pc_ & 0xff;
        case fsr: return file_[fsr] | 0xe0;
        case porta: return (file_[porta] & ~tris_[0]) | (a & tris_[0]);
        case portb: return (file_[portb] & ~tris_[1]) | (b & tris_[1]);
        default: return file_[reg];
        }
    }

    void write_file(unsigned reg, std::uint8_t value) {
        switch (reg) {
        case 0: return;
        case tmr0:
            timer_delay_ = 2;
            if (!(option_ & 8)) prescaler_ = 0;
            break;
        case pcl: jump(value); return;
        case status: value = (file_[status] & 0x18) | (value & 0xe7); break;
        case fsr: value &= 0x1f; break;
        case porta: value &= 0x0f; break;
        }
        file_[reg] = value;
    }

    void byte_op(std::uint16_t op, std::uint8_t a, std::uint8_t b) {
        const auto reg = file_address(op);
        if (op < 0x40) {
            write_file(reg, w_);
            return;
        }
        const auto value = read_file(reg, a, b);
        const auto old_w = w_;
        const auto carry = file_[status] & 1;
        const auto group = op >> 6;
        std::uint8_t result{};
        switch (group) {
        case 1: break;
        case 2: result = value - w_; break;
        case 3: result = value - 1; break;
        case 4: result = value | w_; break;
        case 5: result = value & w_; break;
        case 6: result = value ^ w_; break;
        case 7: result = value + w_; break;
        case 8: result = value; break;
        case 9: result = ~value; break;
        case 10: case 15: result = value + 1; break;
        case 11: result = value - 1; break;
        case 12: result = (value >> 1) | (carry << 7); break;
        case 13: result = (value << 1) | carry; break;
        case 14: result = (value << 4) | (value >> 4); break;
        }
        if (op & 0x20) write_file(reg, result);
        else w_ = result;

        if (group <= 10) zero(result);
        if (group == 2) {
            flag(1, value >= old_w);
            flag(2, (value & 15) >= (old_w & 15));
        } else if (group == 7) {
            flag(1, unsigned(value) + old_w > 0xff);
            flag(2, (value & 15) + (old_w & 15) > 15);
        } else if (group == 12 || group == 13) {
            flag(1, value & (group == 12 ? 1 : 0x80));
        } else if ((group == 11 || group == 15) && !result) {
            jump(pc_ + 1);
        }
    }

    void flag(std::uint8_t mask, bool set) {
        file_[status] = (file_[status] & ~mask) | (set ? mask : 0);
    }
    void zero(std::uint8_t value) { flag(4, !value); }

    void jump(unsigned address) {
        pc_ = address & 0x1ff;
        bubble_ = true;
    }

    void clock_timer() {
        if (timer_delay_) {
            --timer_delay_;
            return;
        }
        if (option_ & 0x20) return; // T0CKI is not connected.
        if (option_ & 8) {
            ++file_[tmr0];
        } else if (++prescaler_ >= (2u << (option_ & 7))) {
            prescaler_ = 0;
            ++file_[tmr0];
        }
    }

    std::array<std::uint16_t, program_bytes / 2> rom_{};
    std::array<std::uint16_t, 2> stack_{};
    std::array<std::uint8_t, 32> file_{};
    std::array<std::uint8_t, 2> tris_{};
    std::uint16_t pc_{};
    std::uint8_t w_{}, option_{}, timer_delay_{};
    unsigned prescaler_{};
    bool loaded_{}, sleeping_{}, bubble_{};
};

}
