#pragma once

#include "nes/cartridge_memory.hpp"
#include "nes/state_archive.hpp"

#include <type_traits>

namespace nespole::nes {

template<unsigned AddressBits, MemoryRegion Region, unsigned WordBits = 16>
class MicrowireEeprom {
public:
    void initialize(CartridgeMemory& memory) const {
        for (unsigned word = 0; word < words; ++word) write_word(memory, word, erased);
    }

    void reset() {
        deselect();
        write_enabled_ = ready_ = false;
    }

    bool drives_output() const { return phase_ == Phase::Read || (ready_ && phase_ == Phase::Command && !bits_); }
    bool output() const { return phase_ == Phase::Read ? output_ : ready_; }

    void write_pins(bool previous_select, bool previous_clock, bool select, bool clock_pin, bool input,
                    CartridgeMemory& memory) {
        if (!select) {
            if (previous_select && (phase_ == Phase::ProgramWord || phase_ == Phase::ProgramAll)) {
                if (phase_ == Phase::ProgramWord) write_word(memory, address_, shift_);
                else for (unsigned word = 0; word < words; ++word) write_word(memory, word, shift_);
                ready_ = true;
            }
            deselect();
        } else if (!previous_clock && clock_pin) {
            clock(input, memory);
        }
    }

    void sync_state(StateArchive& state) {
        state.fields(shift_, bits_, address_, phase_, output_, write_enabled_, ready_);
        state.valid &= address_ < words && bits_ <= 16 && phase_ <= Phase::Done;
    }

private:
    enum class Phase : std::uint8_t { Command, Read, Write, WriteAll, ProgramWord, ProgramAll, Done };
    static_assert(WordBits == 8 || WordBits == 16);
    static constexpr unsigned words = 1u << AddressBits;
    static constexpr unsigned erased = (1u << WordBits) - 1;

    void deselect() {
        phase_ = Phase::Command;
        bits_ = 0;
        shift_ = 0;
        address_ = 0;
        output_ = false;
    }

    static std::uint16_t read_word(const CartridgeMemory& memory, unsigned address) {
        const auto bytes = memory.bytes(Region);
        if constexpr (WordBits == 8) return bytes[address];
        else return (bytes[2 * address] << 8) | bytes[2 * address + 1];
    }
    static void write_word(CartridgeMemory& memory, unsigned address, std::uint16_t value) {
        if constexpr (WordBits == 8) {
            memory.write({Region, address, MemoryAccess::Write}, value);
        } else {
            memory.write({Region, 2 * address, MemoryAccess::Write}, value >> 8);
            memory.write({Region, 2 * address + 1, MemoryAccess::Write}, value & 0xff);
        }
    }

    void command(const CartridgeMemory& memory) {
        const auto opcode = (shift_ >> AddressBits) & 3;
        address_ = shift_ & (words - 1);
        bits_ = 0;
        shift_ = 0;
        if (opcode == 2) {
            phase_ = Phase::Read;
            shift_ = read_word(memory, address_);
            bits_ = WordBits;
            output_ = false;
        } else if (opcode == 1) phase_ = Phase::Write;
        else if (opcode == 3) {
            phase_ = write_enabled_ ? Phase::ProgramWord : Phase::Done;
            shift_ = erased;
        } else {
            switch (address_ >> (AddressBits - 2)) {
            case 0: write_enabled_ = false; phase_ = Phase::Done; break;
            case 1: phase_ = Phase::WriteAll; break;
            case 2: phase_ = write_enabled_ ? Phase::ProgramAll : Phase::Done; shift_ = erased; break;
            case 3: write_enabled_ = true; phase_ = Phase::Done; break;
            }
        }
    }

    void clock(bool input, const CartridgeMemory& memory) {
        switch (phase_) {
        case Phase::Command:
            if (!bits_ && !input) break;
            ready_ = false;
            shift_ = (shift_ << 1) | input;
            if (++bits_ == AddressBits + 3) command(memory);
            break;
        case Phase::Read:
            if (!bits_) {
                address_ = (address_ + 1) & (words - 1);
                shift_ = read_word(memory, address_);
                bits_ = WordBits;
            }
            output_ = (shift_ >> --bits_) & 1;
            break;
        case Phase::Write:
        case Phase::WriteAll:
            shift_ = (shift_ << 1) | input;
            if (++bits_ == WordBits) {
                phase_ = !write_enabled_ ? Phase::Done :
                         phase_ == Phase::WriteAll ? Phase::ProgramAll : Phase::ProgramWord;
            }
            break;
        case Phase::ProgramWord:
        case Phase::ProgramAll:
        case Phase::Done:
            break;
        }
    }

    std::uint16_t shift_{};
    std::uint8_t bits_{};
    std::conditional_t<(AddressBits <= 8), std::uint8_t, std::uint16_t> address_{};
    Phase phase_{Phase::Command};
    bool output_{}, write_enabled_{}, ready_{};
};

}
