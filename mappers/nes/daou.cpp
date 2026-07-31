#include "nes/board.hpp"
#include "nes/mapper_registry.hpp"
#include "nes/state_archive.hpp"

extern "C" {
#include "opll.h"
}

namespace nespole::nes {
namespace {

constexpr std::size_t prg_bank_size = 0x4000;

class Dis23c01 : public CloneableMapper<Dis23c01> {
public:
    explicit Dis23c01(const RomHeader& header) : CloneableMapper(header) { power(); }

    void power() override {
        prg_ = 0;
        chr_.fill(0);
        mirror_ = Mirror::Lower;
    }

    bool accepts_memory_layout(const RomHeader& header) const override {
        return header.prg_rom_size >= prg_bank_size && header.prg_rom_size % prg_bank_size == 0;
    }
    std::size_t legacy_work_ram_size(const RomHeader& header) const override {
        return header.battery || header.prg_ram_size ? 0x2000 : 0;
    }
    std::size_t prg_index(std::uint16_t a) const override {
        return bank_index(a < 0xc000 ? prg_ : prg_size_ / prg_bank_size - 1, prg_bank_size, a);
    }
    std::size_t chr_index(std::uint16_t a) const override {
        return bank_index(chr_[(a >> 10) & 7], 0x400, a);
    }
    Mirror mirror() const override { return mirror_; }

    void write_prg(std::uint16_t a, std::uint8_t value, std::uint64_t) override {
        a &= 0xc01f;
        if (a >= 0xc000 && a <= 0xc00f) {
            auto& bank = chr_[((a >> 1) & 4) | (a & 3)];
            if (a & 4) bank = (bank & 0xff) | ((value & 3) << 8);
            else bank = (bank & 0x300) | value;
        } else if (a == 0xc010) {
            prg_ = value & 0x7f;
        } else if (a == 0xc014) {
            mirror_ = hv_mirror(value);
        }
    }

private:
    void sync_state(StateArchive& state) override {
        state.fields(prg_, chr_, mirror_);
        state.valid &= prg_ < 128 && std::ranges::all_of(chr_, [](auto bank) { return bank < 1024; }) &&
                       (mirror_ == Mirror::Lower || mirror_ == Mirror::Horizontal || mirror_ == Mirror::Vertical);
    }

    std::uint8_t prg_{};
    std::array<std::uint16_t, 8> chr_{};
    Mirror mirror_{};
};

class FamilyNoraebang : public CloneableMapper<FamilyNoraebang> {
public:
    explicit FamilyNoraebang(const RomHeader& header) : CloneableMapper(header) { power(); }

    void power() override {
        prg_ = 0;
        OPLL_Reset(&fm_, opll_type_ym2413);
        fm_divider_ = false;
        fm_sum_ = fm_sample_ = 0;
    }
    bool accepts_memory_layout(const RomHeader& header) const override {
        return header.prg_rom_size >= internal_size && header.prg_rom_size % prg_bank_size == 0;
    }
    MemoryMapping cpu_mapping(std::uint16_t a, const CartridgeMemory&, MemoryOperation) const override {
        if (a < 0x8000) return {};
        if (a >= 0xc000) {
            return {MemoryRegion::PrgRom, prg_size_ - prg_bank_size + (a & 0x3fff), MemoryAccess::Read};
        }
        const auto expansion_size = prg_size_ - internal_size;
        const bool internal = prg_ & 0x80;
        const auto size = internal ? internal_size : expansion_size;
        if (!size) return {};
        const auto offset = bank_index(prg_ & 0x7f, prg_bank_size, a) % size;
        return {MemoryRegion::PrgRom, (internal ? expansion_size : 0) + offset, MemoryAccess::Read};
    }
    CpuBusValue cpu_peek(std::uint16_t a, CpuBusValue mapped) const override {
        switch (a & 0xe003) {
        case 0x6000: return {fm_.testmode, 0xff};
        case 0x6003: return {0, 0x80}; // No microphone input source: the ADC returns silence.
        default: return mapped;
        }
    }
    void write_memory_register(std::uint16_t a, std::uint8_t value, std::uint64_t, CartridgeMemory&) override {
        if ((a & 0xe00f) == 0x8000) prg_ = value;
        else if (const auto port = a & 0xe003; port == 0x6000 || port == 0x6001)
            OPLL_Write(&fm_, port & 1, value);
    }
    bool apu_audio_enabled() const override { return false; }
    float audio() const override { return float(fm_sample_) / 511.f; }
    void clock_m2(std::uint64_t) override {
        fm_divider_ = !fm_divider_;
        if (fm_divider_) return;
        std::int32_t dac[2];
        OPLL_Clock(&fm_, dac);
        for (const auto sample : dac) fm_sum_ += sample - (sample > 0);
        if (!fm_.cycles) {
            fm_sample_ = fm_sum_;
            fm_sum_ = 0;
        }
    }

private:
    static constexpr std::size_t internal_size = 0x100000;

    void sync_state(StateArchive& state) override;

    std::uint8_t prg_{};
    opll_t fm_{};
    bool fm_divider_{};
    std::int16_t fm_sum_{}, fm_sample_{};
};

void FamilyNoraebang::sync_state(StateArchive& state) {
    auto& c = fm_;
    state.fields(prg_, fm_divider_, fm_sum_, fm_sample_,
                 c.cycles, c.write_data, c.write_a, c.write_d, c.write_a_en, c.write_d_en,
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
                 p.sl, p.rr, c.c_instr, c.c_op, c.c_dc, c.c_dm, c.c_tl, c.c_fb, c.c_am, c.c_vib,
                 c.c_et, c.c_ksr, c.c_ksr_freq, c.c_ksl_freq, c.c_ksl_block, c.c_multi, c.c_ksl,
                 c.c_adrr, c.c_sl, c.c_fnum, c.c_block, c.rm_enable, c.rm_noise, c.rm_select,
                 c.rm_hh_bit2, c.rm_hh_bit3, c.rm_hh_bit7, c.rm_hh_bit8, c.rm_tc_bit3, c.rm_tc_bit5,
                 c.output_m, c.output_r);
    const auto within = [](const auto& values, unsigned max) {
        return std::ranges::all_of(values, [max](auto value) { return value <= max; });
    };
    state.valid &= c.cycles < 18 && c.eg_timer_low_lock < 4 && c.eg_rate_hi < 16 &&
                   c.eg_timer_shift < 18 && c.eg_timer_shift_lock < 18 && c.eg_inc_lo <= 1 &&
                   c.eg_inc_hi <= 1 && c.op_exp_s < 16 &&
                   c.pg_block < 8 && c.lfo_vib_counter < 8 && c.c_multi < 16 && c.c_fb < 8 &&
                   c.c_ksl_freq < 16 && c.c_ksl_block < 8 && c.c_ksl < 4 && c.c_block < 8 &&
                   p.fb < 8 && within(p.multi, 15) && within(p.ksl, 3) &&
                   within(c.fnum, 511) && within(c.block, 7) && within(c.inst, 15) &&
                   within(c.eg_state, 3) && within(c.eg_level, 127) && c.rm_select <= 6 &&
                   c.testmode < 16 && std::abs(fm_sum_) <= 18 * 1024 && std::abs(fm_sample_) <= 18 * 1024;
}

}

std::span<const MapperRegistration> daou_registrations() {
    static constexpr MapperRegistration entries[]{
        {{156, 0}, "Daou DIS23C01", make_mapper<Dis23c01>},
        {{515, 0}, "Family Noraebang", make_mapper<FamilyNoraebang>},
    };
    return entries;
}

}
