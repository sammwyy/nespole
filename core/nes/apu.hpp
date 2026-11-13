#pragma once

#include <array>
#include <cstdint>
#include <vector>
#include "common/system.hpp"

namespace nespole::nes {

class Apu {
public:
    void power();
    void reset(bool preserve_frame_counter_control = false);
    static constexpr std::uint8_t expansion_mute = 32;

    void tick(std::uint64_t cycle);
    // Advances the 48 kHz resampler once per cycle after tick; when a sample is due,
    // mix() adds cartridge audio (APU pulse units) to the native channels and filters it.
    bool sample_due() {
        const unsigned clock_hz = pal_ ? 1662607u : dendy_ ? 1773448u : 1789773u;
        sample_clock_ += 48000;
        if (sample_clock_ < clock_hz) return false;
        sample_clock_ -= clock_hz;
        return true;
    }
    void mix(float expansion, bool console_audio_enabled, bool apu_audio_enabled);
    std::uint8_t read_status(std::uint8_t bus);
    std::uint8_t status(std::uint8_t bus) const;
    void write(unsigned address, std::uint8_t value, std::uint64_t cycle);
    bool irq() const { return frame_irq_line_ || dmc_irq_; }
    bool dma() const { return dmc_request_ && ((dmc_active_ && dmc_left_) || dmc_implicit_); }
    bool implicit_dma() const { return dmc_implicit_; }
    void cancel_implicit_dma();
    std::uint16_t dma_address() const { return dmc_address_; }
    void dma_complete(std::uint8_t value);
    std::vector<float> samples;
    std::uint8_t mute{};
    void set_region(bool pal, bool dendy = false) { pal_ = pal; dendy_ = dendy; }
    void set_dmc_duplication(bool enabled) { dmc_duplication_ = enabled; }
    std::array<AudioChannel, 5> channels() const;

private:
    friend struct StateArchive;
    struct Envelope {
        unsigned period{}, divider{}, level{};
        bool start{}, loop{}, constant{};
        void configure(unsigned value);
        void tick();
        unsigned volume() const { return constant ? period : level; }
    };
    struct Pulse {
        Envelope envelope{};
        unsigned timer{}, period{}, phase{}, duty{}, length{};
        bool halt{};
        unsigned sweep_shift{}, sweep_period{}, sweep_divider{};
        bool sweep_enable{}, sweep_negate{}, sweep_reload{};
        int target(bool first) const;
        void half(bool first, bool decrement);
        unsigned output(bool first) const;
    };
    void quarter();
    void half();
    void restart_dmc();

    std::array<Pulse, 2> pulse_{};
    Envelope noise_env_{};
    unsigned enables_{}, frame_clock_{};
    std::array<unsigned, 4> length_reload_{};
    int frame_reset_{-1};
    std::uint8_t pending_4017_{}, block_frame_tick_{};
    bool five_step_{}, inhibit_{}, frame_irq_{}, frame_irq_line_{}, clear_frame_irq_{};
    unsigned tri_period_{}, tri_timer_{}, tri_phase_{}, tri_length_{}, tri_linear_{}, tri_reload_value_{};
    bool tri_control_{}, tri_reload_{}, tri_halt_{}, noise_halt_{};
    unsigned noise_length_{}, noise_timer_{}, noise_period_{}, noise_lfsr_{1};
    bool noise_short_{};
    unsigned dmc_lfsr_{}, dmc_rate_{15}, dmc_level_{}, dmc_size_{1}, dmc_left_{};
    std::uint16_t dmc_start_{0xc000}, dmc_address_{0xc000};
    unsigned dmc_bits_{8};
    std::uint8_t dmc_shift_{}, dmc_buffer_{};
    unsigned dmc_delay_{}, dmc_disable_{};
    bool dmc_loop_{}, dmc_irq_enable_{}, dmc_irq_{}, dmc_silence_{true};
    bool dmc_request_{}, dmc_implicit_{}, dmc_arm_implicit_{}, dmc_active_{}, pal_{}, dendy_{}, dmc_duplication_{};
    unsigned sample_clock_{};
    float last_mix_{}, high_pass_{};
};

}
