#include "nes/kkachi_microphone.hpp"
#include "nes/board.hpp"
#include "nes/mapper_registry.hpp"
#include "nes/state_archive.hpp"

namespace nespole::nes {
namespace {

class Microphone final : public KkachiMicrophone {
public:
    bool set_level(std::uint8_t sample) override {
        if (sample > 63) return false;
        sample_ = sample;
        return true;
    }
    std::uint8_t sample() const { return sample_; }

private:
    void sync_state(StateArchive& state) override {
        state.field(sample_);
        state.valid &= sample_ <= 63;
    }
    std::uint8_t sample_{};
};

class Kkachi final : public CloneableMapper<Kkachi> {
public:
    using CloneableMapper::CloneableMapper;
    void power() override { bank_ = 0; reset(); }
    void reset() override { adc_high_ = adc_low_ = phase_ = 0; }
    bool ram_enabled() const override { return false; }
    bool accepts_memory_layout(const RomHeader& header) const override {
        return header.prg_rom_size >= 0x4000 && header.prg_rom_size % 0x4000 == 0;
    }
    const Peripheral* peripheral(PeripheralKind kind) const override {
        return kind == PeripheralKind::Sensor ? &microphone_ : nullptr;
    }
    std::size_t prg_index(std::uint16_t a) const override {
        return bank_index(a < 0xc000 ? bank_ : prg_size_ / 0x4000 - 1, 0x4000, a);
    }
    void write_prg(std::uint16_t a, std::uint8_t v, std::uint64_t) override {
        bank_ = v;
        if ((a & 0xf000) == 0x8000) {
            const auto sample = microphone_.sample();
            adc_high_ = sample >> 2;
            adc_low_ = 64 - adc_high_ - ((sample & 3) << 2);
            phase_ = 0;
        }
    }
    CpuBusValue cpu_peek(std::uint16_t a, CpuBusValue mapped) const override {
        if (a == 0x6000) return {std::uint8_t(phase_ == 1 || (phase_ == 2 && adc_low_)), 0xff};
        if ((a & 0xf000) == 0x6000) return {std::uint8_t(adc_high_ == 0), 0xff};
        return mapped;
    }
    CpuBusValue cpu_read(std::uint16_t a, CpuBusValue mapped) override {
        const auto value = cpu_peek(a, mapped);
        if (a == 0x6000) {
            if (phase_ < 2) ++phase_;
            else if (adc_low_) --adc_low_;
            else phase_ = 0;
        } else if ((a & 0xf000) == 0x6000 && adc_high_) {
            --adc_high_;
        }
        return value;
    }

private:
    void sync_state(StateArchive& state) override {
        state.fields(bank_, adc_high_, adc_low_, phase_);
        state.valid &= adc_high_ < 16 && adc_low_ <= 64 && phase_ < 3;
    }
    Microphone microphone_;
    std::uint8_t bank_{}, adc_high_{}, adc_low_{}, phase_{};
};

}

std::span<const MapperRegistration> kkachi_registrations() {
    static constexpr MapperRegistration entries[]{
        {{517, 0}, "Kkachi-wa Nolae Chingu", make_mapper<Kkachi>},
    };
    return entries;
}

}
