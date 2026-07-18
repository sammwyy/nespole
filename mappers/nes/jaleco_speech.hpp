#pragma once

#include <cstdint>
#include <memory>
#include <span>
#include <vector>

namespace nespole::nes {

struct StateArchive;

class JalecoAdpcm {
public:
    void load(std::span<const std::uint8_t> bytes);
    void power();
    void pins(bool reset, bool start, std::uint8_t track, bool edge_triggered);
    void clock();
    float audio() const { return sample_ / 256.f; }
    void sync(StateArchive& state);

private:
    void begin();
    void stop();
    void advance();

    std::shared_ptr<const std::vector<std::uint8_t>> rom_;
    std::uint32_t offset_{}, repeat_offset_{}, clocks_left_{}, phase_{};
    std::uint16_t nibbles_{};
    std::int16_t sample_{};
    std::uint8_t step_{}, divider_{}, repeats_{}, data_{}, track_{}, pin_cycles_{};
    bool active_{}, low_nibble_{}, first_block_{}, reset_{true}, start_{}, level_start_{};
};

class JalecoCvsd {
public:
    void load(std::span<const std::uint8_t> bytes);
    void power();
    void set_rate(std::uint8_t value) { slow_ = (value & 0x80) != 0; }
    void trigger(std::uint8_t value);
    void clock();
    float audio() const;
    void sync(StateArchive& state);

private:
    std::shared_ptr<const std::vector<std::uint8_t>> rom_;
    std::uint16_t bit_{}, cycles_{};
    std::uint8_t track_{}, history_{};
    float step_{}, integrator_{};
    bool playing_{}, slow_{};
};

}
