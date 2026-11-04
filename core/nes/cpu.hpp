#pragma once

#include <cstdint>

namespace nespole::nes {

class Nes;

class Cpu {
public:
    void set_decimal_enabled(bool enabled) { decimal_enabled_ = enabled; }
    void power();
    void reset(Nes& bus);
    void step(Nes& bus);
    std::uint16_t pc{};
    std::uint8_t a{}, x{}, y{}, sp{}, p{};
    bool jammed{};

private:
    friend struct StateArchive;
    bool decimal_enabled_{};
    bool pending_{}, sampled_{}, nmi_sample_{};
    std::uint8_t read(Nes& bus, std::uint16_t address, bool allow_dma = false);
    void write(Nes& bus, std::uint16_t address, std::uint8_t value);
    std::uint8_t next(Nes& bus);
    void push(Nes& bus, std::uint8_t value);
    std::uint8_t pop(Nes& bus);
    void sample(Nes& bus);
    void interrupt(Nes& bus, bool brk);
    void nz(std::uint8_t v);
    void flag(unsigned bit, bool state);
    void adc(std::uint8_t v);
    void sbc(std::uint8_t v);
    void compare(std::uint8_t lhs, std::uint8_t rhs);
};

}
