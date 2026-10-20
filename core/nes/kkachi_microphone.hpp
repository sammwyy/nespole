#pragma once

#include "nes/peripheral.hpp"

namespace nespole::nes {

class KkachiMicrophone : public Peripheral {
public:
    std::string_view name() const override { return "Kkachi Microphone"; }
    virtual bool set_level(std::uint8_t sample) = 0;
};

}
