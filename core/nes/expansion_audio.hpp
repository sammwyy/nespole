#pragma once

#include <cmath>

namespace nespole::nes {

// Cartridge sound hardware's level in the console mix. Boards report their analog
// output to the mixer in units of one APU pulse at volume 15 (its peak-to-peak
// swing), so a full-scale chip signal of 1.0 is `gain` pulses, of either polarity.
struct ExpansionAudioLevel {
    float gain{};
    bool inverted{};

    constexpr float apply(float signal) const { return inverted ? -gain * signal : gain * signal; }
};

// Levels measured on Famicom hardware (nesdev wiki, "<chip> audio" pages). Full scale is
// one pulse at volume 15 for MMC5 and VRC6, and the full wave at maximum volume for FDS.
namespace expansion_audio {
inline constexpr ExpansionAudioLevel mmc5{1.f, true};
inline constexpr ExpansionAudioLevel vrc6{1.f, true};
// Estimated: one full-scale FM voice has the same peak-to-peak swing as one VRC6 pulse.
inline constexpr ExpansionAudioLevel vrc7{1.f, false};
inline constexpr ExpansionAudioLevel fds{2.4f, false};

// Namco 163 boards differ by mixing resistor. Full scale is its loudest square in
// one-channel mode, `decibels` above the loudest APU square.
inline ExpansionAudioLevel namco163(float decibels) { return {std::pow(10.f, decibels / 20), false}; }
}

}
