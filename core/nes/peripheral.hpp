#pragma once

#include <cstdint>
#include <span>
#include <string_view>

namespace nespole::nes {

struct StateArchive;

enum class PeripheralKind : std::uint8_t { BarcodeReader, Keyboard, Sensor, SubCartridge, Display, Tape };

class Peripheral {
public:
    virtual ~Peripheral() = default;
    virtual std::string_view name() const = 0;

protected:
    friend struct StateArchive;
    virtual std::uint16_t state_version() const { return 1; }
    virtual void sync_state(StateArchive&) {}
};

class CartridgeDisplay : public Peripheral {
public:
    virtual unsigned width() const = 0;
    virtual unsigned height() const = 0;
    virtual std::span<const std::uint16_t> rgb565() const = 0;  // Top-left origin, rows packed.
};

}
