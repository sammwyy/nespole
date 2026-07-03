#include "nes/board.hpp"
#include "nes/mapper_registry.hpp"
#include "nes/state_archive.hpp"

namespace nespole::nes {
namespace {

class Vrc6 : public CloneableMapper<Vrc6> {
public:
    explicit Vrc6(const RomHeader& header)
        : CloneableMapper(header), swapped_(header.mapper == 26), chr_size_(header.chr_rom_size) {
        power();
    }

    void power() override;
    std::size_t prg_index(std::uint16_t a) const override;
    std::size_t chr_index(std::uint16_t a) const override;
    MemoryMapping nametable_mapping(std::uint16_t a, MemoryOperation) const override;
    void write_prg(std::uint16_t a, std::uint8_t value, std::uint64_t) override;
    void clock_m2(std::uint64_t) override;
    bool irq() const override { return irq_pending_; }
    bool ram_enabled() const override { return banking_ & 0x80; }
    bool legacy_work_ram() const override { return true; }
    float audio() const override;

private:
    static constexpr std::uint8_t pulse_start_phase = 15;

    struct Oscillator {
        std::uint16_t period{}, timer{};
        std::uint8_t control{}, phase{};
        bool enabled{};

        void write(unsigned reg, std::uint8_t value, std::uint8_t start_phase);
        bool tick(unsigned shift);
        unsigned pulse() const;
    };

    void sync_state(StateArchive& state) override;
    unsigned nametable_bank(unsigned page) const;

    bool swapped_{};
    std::size_t chr_size_{};
    std::uint8_t prg16_{}, prg8_{}, banking_{};
    std::array<std::uint8_t, 8> chr_{};

    std::uint8_t irq_latch_{}, irq_counter_{}, irq_control_{};
    std::int16_t irq_prescaler_{341};
    bool irq_pending_{};

    std::array<Oscillator, 3> oscillators_{};
    std::uint8_t frequency_control_{}, saw_accumulator_{};
};

void Vrc6::power() {
    prg16_ = prg8_ = banking_ = 0;
    chr_.fill(0);
    irq_latch_ = irq_counter_ = irq_control_ = 0;
    irq_prescaler_ = 341;
    irq_pending_ = false;
    oscillators_ = {};
    oscillators_[0].phase = oscillators_[1].phase = pulse_start_phase;
    frequency_control_ = saw_accumulator_ = 0;
}

std::size_t Vrc6::prg_index(std::uint16_t a) const {
    if (a < 0xc000) return bank_index(prg16_, 0x4000, a);
    return bank_index(a < 0xe000 ? prg8_ : prg_size_ / 0x2000 - 1, 0x2000, a);
}

std::size_t Vrc6::chr_index(std::uint16_t a) const {
    const unsigned slot = (a >> 10) & 7;
    const unsigned mode = banking_ & 3;
    const bool paired = mode == 1 || (mode >= 2 && slot >= 4);
    unsigned bank = chr_[!paired ? slot : mode == 1 ? slot / 2 : 4 + (slot - 4) / 2];
    if (paired && (banking_ & 0x20)) bank = (bank & ~1u) | (slot & 1);
    return bank_index(bank, 0x400, a);
}

unsigned Vrc6::nametable_bank(unsigned page) const {
    unsigned bank;
    switch (banking_ & 7) {
    case 0: case 6: case 7: bank = chr_[6 + (page >> 1)]; break;
    case 1: case 5: bank = chr_[4 + page]; break;
    default: bank = chr_[6 + (page & 1)]; break;
    }
    // These layouts replace the latched CHR A10, which also drives CIRAM A10.
    switch (banking_ & 0x2f) {
    case 0x20: case 0x27: return (bank & ~1u) | (page & 1);
    case 0x23: case 0x24: return (bank & ~1u) | (page >> 1);
    case 0x28: case 0x2f: return bank & ~1u;
    case 0x2b: case 0x2c: return bank | 1;
    default: return bank;
    }
}

MemoryMapping Vrc6::nametable_mapping(std::uint16_t a, MemoryOperation) const {
    const auto bank = nametable_bank((a >> 10) & 3);
    if (banking_ & 0x10)
        return chr_size_ ? MemoryMapping{MemoryRegion::ChrRom, bank_index(bank, 0x400, a) % chr_size_,
                                        MemoryAccess::Read} : MemoryMapping{};
    return {MemoryRegion::Ciram, bank_index(bank & 1, 0x400, a), MemoryAccess::ReadWrite};
}

void Vrc6::Oscillator::write(unsigned reg, std::uint8_t value, std::uint8_t start_phase) {
    switch (reg) {
    case 0: control = value; break;
    case 1: period = (period & 0xf00) | value; break;
    case 2:
        period = (period & 0xff) | ((value & 0x0f) << 8);
        enabled = value & 0x80;
        if (!enabled) phase = start_phase;
        break;
    }
}

bool Vrc6::Oscillator::tick(unsigned shift) {
    if (!enabled) return false;
    if (timer) {
        --timer;
        return false;
    }
    timer = period >> shift;
    return true;
}

unsigned Vrc6::Oscillator::pulse() const {
    const auto duty = (control >> 4) & 7;
    return enabled && ((control & 0x80) || phase <= duty) ? control & 0x0f : 0;
}

void Vrc6::write_prg(std::uint16_t a, std::uint8_t value, std::uint64_t) {
    a &= 0xf003;
    if (swapped_) a = (a & 0xfffc) | ((a & 1) << 1) | ((a & 2) >> 1);
    const unsigned reg = a & 3;
    switch (a & 0xf000) {
    case 0x8000: prg16_ = value & 0x0f; break;
    case 0x9000:
        if (reg == 3) frequency_control_ = value & 7;
        else oscillators_[0].write(reg, value, pulse_start_phase);
        break;
    case 0xa000:
        oscillators_[1].write(reg, value, pulse_start_phase);
        break;
    case 0xb000:
        if (reg == 3) banking_ = value;
        else {
            oscillators_[2].write(reg, value, 0);
            if (!oscillators_[2].enabled) saw_accumulator_ = 0;
        }
        break;
    case 0xc000: prg8_ = value & 0x1f; break;
    case 0xd000: chr_[reg] = value; break;
    case 0xe000: chr_[4 + reg] = value; break;
    case 0xf000:
        switch (reg) {
        case 0: irq_latch_ = value; break;
        case 1:
            irq_control_ = value & 7;
            irq_prescaler_ = 341;
            if (irq_control_ & 2) irq_counter_ = irq_latch_;
            irq_pending_ = false;
            break;
        case 2:
            irq_control_ = (irq_control_ & 5) | ((irq_control_ & 1) << 1);
            irq_pending_ = false;
            break;
        }
        break;
    }
}

void Vrc6::clock_m2(std::uint64_t) {
    if (irq_control_ & 2) {
        bool clock_counter = irq_control_ & 4;
        if (!clock_counter) {
            irq_prescaler_ -= 3;
            if (irq_prescaler_ <= 0) {
                irq_prescaler_ += 341;
                clock_counter = true;
            }
        }
        if (clock_counter) {
            if (irq_counter_ == 0xff) {
                irq_counter_ = irq_latch_;
                irq_pending_ = true;
            } else ++irq_counter_;
        }
    }

    if (frequency_control_ & 1) return;
    const unsigned shift = (frequency_control_ & 4) ? 8 : (frequency_control_ & 2) ? 4 : 0;
    for (unsigned i = 0; i < 2; ++i) {
        auto& pulse = oscillators_[i];
        if (pulse.tick(shift)) pulse.phase = (pulse.phase + 15) & 15;
    }
    auto& saw = oscillators_[2];
    if (saw.tick(shift)) {
        if (++saw.phase == 14) saw.phase = saw_accumulator_ = 0;
        else if (!(saw.phase & 1)) saw_accumulator_ += saw.control & 0x3f;
    }
}

float Vrc6::audio() const {
    const auto dac = oscillators_[0].pulse() + oscillators_[1].pulse() + (saw_accumulator_ >> 3);
    return expansion_audio::vrc6.apply(float(dac) / 15.f);
}

void Vrc6::sync_state(StateArchive& state) {
    state.fields(prg16_, prg8_, banking_, chr_, irq_latch_, irq_counter_, irq_control_,
                 irq_prescaler_, irq_pending_, frequency_control_, saw_accumulator_);
    for (unsigned i = 0; i < oscillators_.size(); ++i) {
        auto& osc = oscillators_[i];
        state.fields(osc.period, osc.timer, osc.control, osc.phase, osc.enabled);
        state.valid &= osc.period <= 0xfff && osc.timer <= 0xfff && osc.phase < 16 &&
                       (osc.enabled || osc.phase == (i < 2 ? pulse_start_phase : 0));
    }
    state.valid &= prg16_ < 16 && prg8_ < 32 && frequency_control_ < 8 && irq_control_ < 8 &&
                   irq_prescaler_ > 0 && irq_prescaler_ <= 341 && oscillators_[2].phase < 14 &&
                   (oscillators_[2].enabled || !saw_accumulator_);
}

}

std::span<const MapperRegistration> vrc6_registrations() {
    static constexpr MapperRegistration entries[]{
        {{24, 0}, "Konami VRC6a", make_mapper<Vrc6>},
        {{26, 0}, "Konami VRC6b", make_mapper<Vrc6>},
    };
    return entries;
}

}
