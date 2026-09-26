#pragma once

#include "nes/peripheral.hpp"

namespace nespole::nes {

class WaixingInfraredSensor : public Peripheral {
public:
    std::string_view name() const override { return "Waixing Infrared Sensor"; }
    virtual void set_input(bool signal) = 0;
};

}
