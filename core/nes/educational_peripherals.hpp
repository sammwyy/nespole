#pragma once

#include "nes/peripheral.hpp"

namespace nespole::nes {

class CartridgeTape : public Peripheral {
public:
    virtual void set_input(bool level) = 0;
    virtual bool output() const = 0;
};

class Pec586Keyboard : public Peripheral {
public:
    virtual bool set_key(unsigned row, unsigned column, bool pressed) = 0;
};

class TransformerKeyboard : public Peripheral {
public:
    // Submit XT set-1 bytes, including the release bit when applicable.
    virtual bool submit_scancode(std::uint8_t code) = 0;
};

}
