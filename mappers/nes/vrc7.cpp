#include "nes/board.hpp"
#include "nes/mapper_registry.hpp"
#include "nes/vrc_irq.hpp"
#include "nes/state_archive.hpp"

#include <cmath>

extern "C" {
#include "opll.h"
}

namespace nespole::nes {
namespace {

class Vrc7 : public CloneableMapper<Vrc7> {
public:
    explicit Vrc7(const RomHeader& header, unsigned prg_mask = 0x3f)
        : CloneableMapper(header), select_mask_(submapper_ == 1 ? 0x08 : submapper_ == 2 ? 0x10 : 0x18),
          prg_mask_(prg_mask) {
        power();
    }

    void power() override;
    std::size_t prg_index(std::uint16_t a) const override;
    std::size_t chr_index(std::uint16_t a) const override;
    Mirror mirror() const override;
    void write_prg(std::uint16_t a, std::uint8_t value, std::uint64_t) override;
    void clock_m2(std::uint64_t) override;
    bool irq() const override { return irq_.pending(); }
    bool ram_enabled() const override { return control_ & 0x80; }
    bool legacy_work_ram() const override { return true; }
    float audio() const override;
    float sample_audio() override;

private:
    static constexpr unsigned opll_slots = 18;
    static constexpr unsigned cpu_cycles_per_slot = 2;

    void sync_state(StateArchive& state) override;
    void reset_fm();
    bool has_fm() const { return submapper_ != 1; }
    bool fm_held_reset() const { return control_ & 0x40; }

    std::uint16_t select_mask_;
    const unsigned prg_mask_;
    std::array<std::uint8_t, 3> prg_{};
    std::array<std::uint8_t, 8> chr_{};
    std::uint8_t control_{};
    VrcIrq irq_;
    opll_t fm_{};
    bool fm_divider_{};
    std::int16_t fm_sum_{};
    std::array<std::int16_t, 4> fm_samples_{};
};

void Vrc7::power() {
    prg_.fill(0);
    chr_.fill(0);
    control_ = 0;
    irq_ = {};
    fm_divider_ = false;
    OPLL_Reset(&fm_, opll_type_ds1001);
    fm_sum_ = 0;
    fm_samples_.fill(0);
}

std::size_t Vrc7::prg_index(std::uint16_t a) const {
    const unsigned slot = (a >> 13) & 3;
    return bank_index(slot < 3 ? prg_[slot] : prg_size_ / 0x2000 - 1, 0x2000, a);
}

std::size_t Vrc7::chr_index(std::uint16_t a) const {
    return bank_index(chr_[(a >> 10) & 7], 0x400, a);
}

Mirror Vrc7::mirror() const {
    constexpr std::array modes{Mirror::Vertical, Mirror::Horizontal, Mirror::Lower, Mirror::Upper};
    return modes[control_ & 3];
}

void Vrc7::write_prg(std::uint16_t a, std::uint8_t value, std::uint64_t) {
    const unsigned select = (a & select_mask_) != 0;
    switch (a & 0xf000) {
    case 0x8000: prg_[select] = value & prg_mask_; break;
    case 0x9000:
        if (!select) prg_[2] = value & prg_mask_;
        else if (has_fm() && !fm_held_reset()) OPLL_Write(&fm_, (a >> 5) & 1, value);
        break;
    case 0xa000: case 0xb000: case 0xc000: case 0xd000:
        chr_[((a >> 12) - 0xa) * 2 + select] = value;
        break;
    case 0xe000:
        if (select) irq_.set_latch(value);
        else {
            const bool was_reset = fm_held_reset();
            control_ = value;
            if (has_fm() && fm_held_reset() && !was_reset) reset_fm();
        }
        break;
    case 0xf000:
        if (select) irq_.acknowledge();
        else irq_.control(value);
        break;
    }
}

void Vrc7::reset_fm() {
    // The board resets the registers and tremolo, but leaves the vibrato oscillator running.
    const auto lfo_counter = fm_.lfo_counter;
    const auto vibrato = fm_.lfo_vib_counter;
    const auto cycles = fm_.cycles;
    OPLL_Reset(&fm_, opll_type_ds1001);
    fm_.lfo_counter = lfo_counter;
    fm_.lfo_vib_counter = vibrato;
    fm_.cycles = cycles;
    fm_sum_ = 0;
    fm_samples_.fill(0);
}

void Vrc7::clock_m2(std::uint64_t) {
    irq_.clock();
    if (!has_fm()) return;
    // One Nuked-OPLL step is four crystal clocks, nominally two NTSC CPU cycles.
    fm_divider_ = !fm_divider_;
    if (fm_divider_) return;
    if (fm_held_reset()) {
        if (++fm_.cycles == opll_slots) {
            fm_.cycles = 0;
            if (!(++fm_.lfo_counter & 0x3ff)) fm_.lfo_vib_counter = (fm_.lfo_vib_counter + 1) & 7;
        }
        return;
    }
    std::int32_t dac[2];
    OPLL_Clock(&fm_, dac);
    fm_sum_ += dac[0] - (dac[0] > 0);
    if (!fm_.cycles) {
        // Collapse the 18 time slots into one sample so 48 kHz capture doesn't alias the multiplexed DAC.
        fm_samples_ = {fm_samples_[1], fm_samples_[2], fm_samples_[3], fm_sum_};
        fm_sum_ = 0;
    }
}

float Vrc7::audio() const {
    return expansion_audio::vrc7.apply(float(fm_samples_.back()) / 511.f);
}

float Vrc7::sample_audio() {
    // The APU point-samples at 48 kHz. A Catmull–Rom spline through the middle two
    // OPLL frames avoids the imaging of holding each frame until the next.
    const float t = (fm_.cycles * cpu_cycles_per_slot + fm_divider_) /
                    float(opll_slots * cpu_cycles_per_slot);
    const auto [a, b, c, d] = fm_samples_;
    const float sample = b + 0.5f * t * (c - a + t * (2 * a - 5 * b + 4 * c - d + t * (3 * (b - c) + d - a)));
    return expansion_audio::vrc7.apply(sample / 511.f);
}

void Vrc7::sync_state(StateArchive& state) {
    state.fields(prg_, chr_, control_);
    irq_.sync_state(state);
    state.valid &= std::ranges::all_of(prg_, [this](auto bank) { return bank <= prg_mask_; });
    if (!has_fm()) return;
    state.fields(fm_divider_, fm_sum_, fm_samples_);
    // chip_type and the immutable patch ROM pointer are set by OPLL_Reset, never serialized.
    auto& c = fm_;
    state.fields(c.cycles, c.write_data, c.write_a, c.write_d, c.write_a_en, c.write_d_en,
                 c.write_fm_address, c.write_fm_data, c.write_mode_address, c.address, c.data,
                 c.eg_counter_state, c.eg_counter_state_prev, c.eg_timer, c.eg_timer_low_lock,
                 c.eg_timer_carry, c.eg_timer_shift, c.eg_timer_shift_lock, c.eg_timer_shift_stop,
                 c.eg_state, c.eg_level, c.eg_kon, c.eg_dokon, c.eg_off, c.eg_rate, c.eg_maxrate,
                 c.eg_zerorate, c.eg_inc_lo, c.eg_inc_hi, c.eg_rate_hi, c.eg_sl, c.eg_ksltl,
                 c.eg_out, c.eg_silent, c.pg_fnum, c.pg_block, c.pg_out, c.pg_inc, c.pg_phase,
                 c.pg_phase_next, c.op_fb1, c.op_fb2, c.op_fbsum, c.op_mod, c.op_neg, c.op_logsin,
                 c.op_exp_m, c.op_exp_s, c.ch_out, c.ch_out_hh, c.ch_out_tm, c.ch_out_bd,
                 c.ch_out_sd, c.ch_out_tc, c.lfo_counter, c.lfo_vib_counter, c.lfo_am_counter,
                 c.lfo_am_step, c.lfo_am_dir, c.lfo_am_car, c.lfo_am_out, c.fnum, c.block, c.kon,
                 c.son, c.vol, c.inst, c.rhythm, c.testmode);
    auto& p = c.patch;
    state.fields(p.tl, p.dc, p.dm, p.fb, p.am, p.vib, p.et, p.ksr, p.multi, p.ksl, p.ar, p.dr,
                 p.sl, p.rr, c.c_instr, c.c_op, c.c_tl, c.c_dc, c.c_dm, c.c_fb, c.c_am, c.c_vib,
                 c.c_et, c.c_ksr, c.c_ksr_freq, c.c_ksl_freq, c.c_ksl_block, c.c_multi, c.c_ksl,
                 c.c_adrr, c.c_sl, c.c_fnum, c.c_block, c.rm_enable, c.rm_noise, c.rm_select,
                 c.rm_hh_bit2, c.rm_hh_bit3, c.rm_hh_bit7, c.rm_hh_bit8, c.rm_tc_bit3, c.rm_tc_bit5,
                 c.output_m, c.output_r);
    const auto within = [](const auto& values, unsigned max) {
        return std::ranges::all_of(values, [max](auto value) { return value <= max; });
    };
    state.valid &= c.cycles < opll_slots && c.eg_timer_low_lock < 4 && c.eg_rate_hi < 16 &&
                   c.eg_timer_shift < 18 && c.eg_timer_shift_lock < 18 && c.eg_inc_lo <= 1 &&
                   c.eg_inc_hi <= 1 && c.op_exp_s < 16 &&
                   c.pg_block < 8 && c.lfo_vib_counter < 8 && c.c_multi < 16 && c.c_fb < 8 &&
                   c.c_ksl_freq < 16 && c.c_ksl_block < 8 && c.c_ksl < 4 && c.c_block < 8 &&
                   p.fb < 8 && within(p.multi, 15) && within(p.ksl, 3) &&
                   within(c.fnum, 511) && within(c.block, 7) && within(c.inst, 15) &&
                   within(c.eg_state, 3) && within(c.eg_level, 127) && c.rm_select <= 6 &&
                   std::abs(fm_sum_) <= 1536 &&
                   std::ranges::all_of(fm_samples_, [&](auto sample) {
                       return fm_held_reset() ? sample == 0 : std::abs(sample) <= 1536;
                   }) && (!fm_held_reset() || !fm_sum_);
}

}

std::unique_ptr<Mapper> make_blaze_vrc7(const RomHeader& header) {
    return std::make_unique<Vrc7>(header, 0x7f);
}

std::span<const MapperRegistration> vrc7_registrations() {
    static constexpr MapperRegistration entries[]{
        {{85, 0}, "Konami VRC7", make_mapper<Vrc7>},
        {{85, 1}, "Konami VRC7b (no FM)", make_mapper<Vrc7>},
        {{85, 2}, "Konami VRC7a", make_mapper<Vrc7>},
    };
    return entries;
}

}
