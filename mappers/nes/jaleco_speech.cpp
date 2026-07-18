#include "nes/jaleco_speech.hpp"
#include "nes/state_archive.hpp"

#include <algorithm>
#include <cmath>
#include <utility>

namespace nespole::nes {
namespace {
constexpr unsigned cpu_rate = 1789773, speech_clock = 640000;
constexpr unsigned reset_cycles = 34, settle_cycles = 23;
constexpr unsigned cvsd_track_bytes = 2048, cvsd_rom_bytes = 16 * cvsd_track_bytes;
constexpr float cvsd_min_step = 0.0416f, cvsd_max_step = 1.0954f;

// uPD775x DAC step magnitudes, indexed by adaptation state and nibble magnitude.
constexpr int deltas[16][8] = {
    {0, 0, 1, 2, 3, 5, 7, 10},
    {0, 1, 2, 3, 4, 6, 8, 13},
    {0, 1, 2, 4, 5, 7, 10, 15},
    {0, 1, 3, 4, 6, 9, 13, 19},
    {0, 2, 3, 5, 8, 11, 15, 23},
    {0, 2, 4, 7, 10, 14, 19, 29},
    {0, 3, 5, 8, 12, 16, 22, 33},
    {1, 4, 7, 10, 15, 20, 29, 43},
    {1, 4, 8, 13, 18, 25, 35, 53},
    {1, 6, 10, 16, 22, 31, 43, 64},
    {2, 7, 12, 19, 27, 37, 51, 76},
    {2, 9, 16, 24, 34, 46, 64, 96},
    {3, 11, 19, 29, 41, 57, 79, 117},
    {4, 13, 24, 36, 50, 69, 96, 143},
    {4, 16, 29, 44, 62, 85, 118, 175},
    {6, 20, 36, 54, 76, 104, 144, 214},
};
constexpr int step_changes[]{-1, -1, 0, 0, 1, 2, 2, 3};
}

void JalecoAdpcm::load(std::span<const std::uint8_t> bytes) {
    constexpr std::uint8_t signature[]{0x5a, 0xa5, 0x69, 0x55};
    if (bytes.size() >= 7 && bytes.size() <= 0x20000 &&
        std::ranges::equal(bytes.subspan(1, 4), signature))
        rom_ = std::make_shared<const std::vector<std::uint8_t>>(bytes.begin(), bytes.end());
}

void JalecoAdpcm::power() {
    auto rom = std::move(rom_);
    *this = {};
    rom_ = std::move(rom);
}

void JalecoAdpcm::pins(bool reset, bool start, std::uint8_t track, bool edge_triggered) {
    if (reset != reset_) pin_cycles_ = 0;
    reset_ = reset;
    track_ = track;
    level_start_ = start && !edge_triggered;
    if (start && !start_ && !reset_ && pin_cycles_ >= settle_cycles && !active_) begin();
    start_ = start;
}

void JalecoAdpcm::begin() {
    if (!rom_ || track_ > rom_->front()) return;
    const auto& rom = *rom_;
    const unsigned entry = 5 + 2 * track_;
    if (entry + 1 >= rom.size()) return;
    const unsigned address = ((unsigned(rom[entry]) << 8) | rom[entry + 1]) * 2 + 1;
    if (address >= rom.size() || address < 7u + 2u * rom.front()) return;
    offset_ = address;
    repeat_offset_ = nibbles_ = repeats_ = 0;
    active_ = first_block_ = true;
    low_nibble_ = false;
    clocks_left_ = 290;
}

void JalecoAdpcm::stop() {
    active_ = false;
    sample_ = 0;
    step_ = 0;
}

void JalecoAdpcm::clock() {
    if (!rom_) return;
    if (pin_cycles_ < reset_cycles) ++pin_cycles_;
    if (reset_ && pin_cycles_ == reset_cycles) stop();
    if (!active_ && !reset_ && level_start_ && pin_cycles_ >= settle_cycles) begin();
    if (!active_) return;
    phase_ += speech_clock;
    if (phase_ < cpu_rate) return;
    phase_ -= cpu_rate;
    if (!--clocks_left_) advance();
}

void JalecoAdpcm::advance() {
    const auto& rom = *rom_;
    if (!nibbles_) {
        if (repeats_) {
            --repeats_;
            offset_ = repeat_offset_;
        }
        if (offset_ >= rom.size()) return stop();
        const auto block = rom[offset_++];
        const unsigned param = (block & 0x3f) + 1;
        if (!block && !first_block_) return stop();
        first_block_ &= !block;
        switch (block >> 6) {
        case 0:
            sample_ = step_ = 0;
            clocks_left_ = 1024 * param;
            return;
        case 1: nibbles_ = 256; break;
        case 2:
            if (offset_ >= rom.size()) return stop();
            nibbles_ = rom[offset_++] + 1;
            break;
        case 3:
            repeat_offset_ = offset_;
            repeats_ = (block & 7) + 1;
            clocks_left_ = 36;
            return;
        }
        divider_ = param;
        low_nibble_ = false;
        clocks_left_ = (block & 0x80) ? 72 : 36;
        return;
    }
    if (!low_nibble_) {
        if (offset_ >= rom.size()) return stop();
        data_ = rom[offset_++];
    }
    const auto magnitude = (low_nibble_ ? data_ : data_ >> 4) & 7;
    const int delta = deltas[step_][magnitude];
    const bool negative = (data_ & (low_nibble_ ? 0x08 : 0x80)) != 0;
    sample_ = std::clamp(sample_ + (negative ? -delta : delta), -256, 255);
    step_ = std::clamp(step_ + step_changes[magnitude], 0, 15);
    low_nibble_ = !low_nibble_;
    --nibbles_;
    clocks_left_ = 4 * divider_;
}

void JalecoAdpcm::sync(StateArchive& state) {
    state.fields(offset_, repeat_offset_, clocks_left_, phase_, nibbles_, sample_, step_, divider_,
                 repeats_, data_, track_, pin_cycles_, active_, low_nibble_, first_block_, reset_,
                 start_, level_start_);
    state.valid &= step_ <= 15 && divider_ <= 64 && repeats_ <= 8 && pin_cycles_ <= reset_cycles &&
                   nibbles_ <= 256 && phase_ < cpu_rate && sample_ >= -256 && sample_ <= 255 &&
                   (!active_ || (rom_ && offset_ <= rom_->size() && repeat_offset_ <= rom_->size() &&
                                 clocks_left_ && clocks_left_ <= 65536 && (!nibbles_ || divider_)));
}

void JalecoCvsd::load(std::span<const std::uint8_t> bytes) {
    if (bytes.size() == cvsd_rom_bytes)
        rom_ = std::make_shared<const std::vector<std::uint8_t>>(bytes.begin(), bytes.end());
}

void JalecoCvsd::power() {
    auto rom = std::move(rom_);
    *this = {};
    rom_ = std::move(rom);
    step_ = cvsd_min_step;
}

void JalecoCvsd::trigger(std::uint8_t value) {
    if (!rom_ || (value & 0x10)) return;
    track_ = value & 15;
    bit_ = cycles_ = history_ = 0;
    step_ = cvsd_min_step;
    integrator_ = 0;
    playing_ = true;
}

void JalecoCvsd::clock() {
    if (!playing_) return;
    if (cycles_) {
        --cycles_;
        return;
    }
    if (bit_ == cvsd_track_bytes * 8) {
        playing_ = false;
        return;
    }
    const auto byte = (*rom_)[track_ * cvsd_track_bytes + (bit_ >> 3)];
    const bool high = byte & (0x80 >> (bit_ & 7));
    const unsigned period = slow_ ? 176 : 88;
    const float leak = slow_ ? 0.90634f : 0.95202f;
    const float decay = slow_ ? 0.97572f : 0.98778f;
    integrator_ = (integrator_ + (high ? step_ : -step_)) * leak;
    history_ = ((history_ << 1) | high) & 7;
    if (history_ == 0 || history_ == 7) step_ = cvsd_max_step - (cvsd_max_step - step_) * decay;
    else step_ = std::max(cvsd_min_step, step_ * decay);
    ++bit_;
    cycles_ = period - 1;
}

float JalecoCvsd::audio() const {
    return playing_ ? integrator_ / (3.2768f + std::abs(integrator_)) : 0.f;
}

void JalecoCvsd::sync(StateArchive& state) {
    state.fields(bit_, cycles_, track_, history_, step_, integrator_, playing_, slow_);
    state.valid &= bit_ <= cvsd_track_bytes * 8 && cycles_ < 176 && track_ < 16 && history_ < 8 &&
                   step_ >= cvsd_min_step && step_ <= cvsd_max_step &&
                   std::isfinite(integrator_) && std::abs(integrator_) <= 24.f && (!playing_ || rom_);
}

}
