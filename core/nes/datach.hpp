#pragma once

#include "nes/cartridge_memory.hpp"
#include "nes/peripheral.hpp"

namespace nespole::nes {

inline constexpr auto datach_base_eeprom_region = MemoryRegion::Board;

class BarcodeReader : public Peripheral {
public:
    virtual bool scan(std::string_view digits) = 0;
};

}
