#pragma once

#include "nes/peripheral.hpp"

#include <span>

namespace nespole::nes {

class OekaKidsTablet : public Peripheral {
public:
    std::string_view name() const override { return "Oeka Kids Tablet"; }
    // Tablet coordinate units: X in [0,239], Y in [0,255].
    virtual void set_input(std::uint8_t x, std::uint8_t y, bool touching, bool click) = 0;
};

class KaraokeStudioMicrophone : public Peripheral {
public:
    std::string_view name() const override { return "Karaoke Studio Microphone"; }
    virtual void set_input(bool signal, bool button_a, bool button_b) = 0;
};

class KaraokeStudioSubCartridge : public Peripheral {
public:
    std::string_view name() const override { return "Karaoke Studio Expansion Cartridge"; }
    virtual bool insert(std::span<const std::uint8_t> prg) = 0;
    virtual void eject() = 0;
    virtual bool inserted() const = 0;
};

}
