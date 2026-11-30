#include "nes/apu.hpp"

#include <utility>

namespace nespole::nes {
namespace {
constexpr std::array lengths{10,254,20,2,40,4,80,6,160,8,60,10,14,12,26,14,12,16,24,18,48,20,96,22,192,24,72,26,16,28,32,30};
constexpr std::array noise_periods_ntsc{4,8,16,32,64,96,128,160,202,254,380,508,762,1016,2034,4068};
constexpr std::array noise_periods_pal{4,8,14,30,60,88,118,148,188,236,354,472,708,944,1890,3778};
constexpr std::array dmc_periods_ntsc{0x173,0x08a,0x143,0x0db,0x1ee,0x03f,0x07d,0x1d1,
                                      0x009,0x0dc,0x0f1,0x0f9,0x08d,0x189,0x18e,0x156};
constexpr std::array dmc_periods_pal{0x1d7,0x1cc,0x136,0x185,0x10f,0x1bc,0x074,0x099,
                                     0x0a4,0x18b,0x1e7,0x167,0x0a8,0x071,0x1b1,0x1d5};
constexpr std::array duty_masks{0x02,0x06,0x1e,0xf9};
constexpr float pulse_unit = 95.88f / (8128.0f / 15 + 100);
constexpr auto pulse_table = [] {
    std::array<float, 31> t{};
    for (unsigned i = 1; i < t.size(); ++i) t[i] = 95.88f / (8128.0f / float(i) + 100.0f);
    return t;
}();
}

void Apu::Envelope::configure(unsigned v) { period = v & 15; constant = v & 16; loop = v & 32; }
void Apu::Envelope::tick() {
    if (start) { start = false; level = 15; divider = period; }
    else if (divider) --divider;
    else { divider = period; if (level) --level; else if (loop) level = 15; }
}

int Apu::Pulse::target(bool first) const {
    const auto delta = int(period >> sweep_shift);
    return int(period) + (sweep_negate ? -delta - first : delta);
}
void Apu::Pulse::half(bool first, bool decrement) {
    if (decrement && !halt && length) --length;
    if (!sweep_divider && sweep_enable && sweep_shift && period >= 8 && target(first) <= 2047)
        period = target(first);
    if (!sweep_divider || sweep_reload) { sweep_divider = sweep_period; sweep_reload = false; }
    else --sweep_divider;
}
unsigned Apu::Pulse::output(bool first) const {
    return length && period >= 8 && target(first) <= 2047 && (duty_masks[duty] & (1 << phase)) ?
           envelope.volume() : 0;
}

void Apu::power() {
    const auto channel_mute = mute;
    const bool pal = pal_, dendy = dendy_, dup = dmc_duplication_;
    *this = {};
    mute = channel_mute;
    pal_ = pal;
    dendy_ = dendy;
    dmc_duplication_ = dup;
}
void Apu::reset(bool preserve_frame_counter_control) {
    enables_ = 0;
    pulse_[0].length = pulse_[1].length = noise_length_ = 0;
    length_reload_.fill(0);
    frame_irq_ = frame_irq_line_ = clear_frame_irq_ = false;
    if (!preserve_frame_counter_control) inhibit_ = false;
    pending_4017_ = (five_step_ ? 0x80 : 0) | (inhibit_ ? 0x40 : 0);
    frame_reset_ = 2;
    frame_clock_ = 0;
    block_frame_tick_ = 0;
    dmc_left_ = 0;
    dmc_delay_ = dmc_disable_ = 0;
    dmc_irq_ = dmc_request_ = dmc_implicit_ = dmc_arm_implicit_ = dmc_active_ = false;
    dmc_silence_ = true;
    cached_tnd_key_ = 0xffffffffu;
    samples.clear();
}
void Apu::quarter() {
    for (auto& pulse : pulse_) pulse.envelope.tick();
    noise_env_.tick();
    if (tri_reload_) tri_linear_ = tri_reload_value_;
    else if (tri_linear_) --tri_linear_;
    if (!tri_control_) tri_reload_ = false;
}
void Apu::half() {
    pulse_[0].half(true, !(length_reload_[0] && !pulse_[0].length));
    pulse_[1].half(false, !(length_reload_[1] && !pulse_[1].length));
    if (!tri_halt_ && tri_length_) --tri_length_;
    if (!noise_halt_ && noise_length_) --noise_length_;
}
void Apu::restart_dmc() { dmc_address_ = dmc_start_; dmc_left_ = dmc_size_; }
void Apu::cancel_implicit_dma() {
    if (!dmc_implicit_) return;
    dmc_implicit_ = false;
    if (!dmc_active_ || !dmc_left_) dmc_request_ = false;
}
void Apu::dma_complete(std::uint8_t value) {
    dmc_request_ = false;
    dmc_implicit_ = false;
    if (!dmc_left_) return;
    dmc_buffer_ = value;
    dmc_address_ = dmc_address_ == 0xffff ? 0x8000 : dmc_address_ + 1;
    const auto& dmc_periods = pal_ ? dmc_periods_pal : dmc_periods_ntsc;
    if (!--dmc_left_) {
        if (dmc_loop_) restart_dmc();
        else if (dmc_duplication_ && dmc_size_ == 1 && dmc_bits_ == 8 &&
                 dmc_lfsr_ == unsigned(dmc_periods[dmc_rate_])) {
            dmc_shift_ = dmc_buffer_;
            dmc_silence_ = false;
            restart_dmc();
            dmc_active_ = true;
            dmc_request_ = true;
        } else {
            dmc_active_ = false;
            if (dmc_irq_enable_) dmc_irq_ = true;
        }
    }
}
std::uint8_t Apu::status(std::uint8_t bus) const {
    return (bus & 0x20) | (dmc_irq_ ? 0x80 : 0) | (frame_irq_ ? 0x40 : 0) |
           ((dmc_left_ && (enables_ & 16)) ? 0x10 : 0) | (noise_length_ ? 8 : 0) | (tri_length_ ? 4 : 0) |
           (pulse_[1].length ? 2 : 0) | (pulse_[0].length ? 1 : 0);
}
std::uint8_t Apu::read_status(std::uint8_t bus) {
    const auto result = status(bus);
    clear_frame_irq_ = true;
    return result;
}

void Apu::write(unsigned address, std::uint8_t v, std::uint64_t cycle) {
    if (address < 0x4008) {
        auto& pulse = pulse_[(address >> 2) & 1];
        switch (address & 3) {
        case 0: pulse.duty = v >> 6; pulse.envelope.configure(v); break;
        case 1:
            pulse.sweep_enable = v & 128;
            pulse.sweep_period = (v >> 4) & 7;
            pulse.sweep_negate = v & 8;
            pulse.sweep_shift = v & 7;
            pulse.sweep_reload = true;
            break;
        case 2: pulse.period = (pulse.period & 0x700) | v; break;
        case 3:
            pulse.period = (pulse.period & 255) | ((v & 7) << 8);
            if (enables_ & (1u << ((address >> 2) & 1)))
                length_reload_[(address >> 2) & 1] = lengths[v >> 3];
            pulse.envelope.start = true;
            pulse.phase = 0;
            break;
        }
        return;
    }
    switch (address) {
    case 0x4008: tri_control_ = v & 128; tri_reload_value_ = v & 127; break;
    case 0x400a: tri_period_ = (tri_period_ & 0x700) | v; break;
    case 0x400b:
        tri_period_ = (tri_period_ & 255) | ((v & 7) << 8);
        if (enables_ & 4) length_reload_[2] = lengths[v >> 3];
        tri_reload_ = true;
        break;
    case 0x400c: noise_env_.configure(v); break;
    case 0x400e: noise_period_ = v & 15; noise_short_ = v & 128; break;
    case 0x400f:
        if (enables_ & 8) length_reload_[3] = lengths[v >> 3];
        noise_env_.start = true;
        break;
    case 0x4010:
        dmc_irq_enable_ = v & 128;
        if (!dmc_irq_enable_) dmc_irq_ = false;
        dmc_loop_ = v & 64;
        dmc_rate_ = v & 15;
        break;
    case 0x4011: dmc_level_ = v & 127; break;
    case 0x4012: dmc_start_ = 0xc000 + v * 64; break;
    case 0x4013: dmc_size_ = v * 16 + 1; break;
    case 0x4015: {
        enables_ = v & 31;
        if (!(v & 1)) pulse_[0].length = 0;
        if (!(v & 2)) pulse_[1].length = 0;
        if (!(v & 4)) tri_length_ = 0;
        if (!(v & 8)) noise_length_ = 0;
        dmc_irq_ = false;
        frame_irq_line_ = false;
        const auto& dmc_periods = pal_ ? dmc_periods_pal : dmc_periods_ntsc;
        dmc_disable_ = (cycle & 1) ? 3 : 4;
        if (!(v & 16) && ((!(cycle & 1) && dmc_lfsr_ == 1) ||
                         ((cycle & 1) && dmc_lfsr_ == unsigned(dmc_periods[dmc_rate_]))))
            dmc_disable_ += 2;
        if (v & 16) {
            if (!dmc_left_) {
                restart_dmc();
                if (dmc_silence_ || dmc_duplication_) dmc_delay_ = 2;
            }
            if (dmc_lfsr_ == ((cycle & 1) ? 8u : 17u)) dmc_arm_implicit_ = true;
        }
        break;
    }
    case 0x4017:
        pending_4017_ = v;
        frame_reset_ = (cycle & 1) ? 2 : 3;
        inhibit_ = v & 64;
        if (inhibit_) frame_irq_ = frame_irq_line_ = false;
        break;
    }
}

void Apu::tick(std::uint64_t cycle) {
    const auto& noise_periods = pal_ ? noise_periods_pal : noise_periods_ntsc;
    const auto& dmc_periods = pal_ ? dmc_periods_pal : dmc_periods_ntsc;
    const unsigned q1 = pal_ ? 8313u : 7457u;
    const unsigned h1 = pal_ ? 16627u : 14913u;
    const unsigned q3 = pal_ ? 24939u : 22371u;
    const unsigned h2_4 = pal_ ? 33253u : 29829u;
    const unsigned h2_5 = pal_ ? 41565u : 37281u;
    if (clear_frame_irq_ && (cycle & 1)) { clear_frame_irq_ = false; frame_irq_ = frame_irq_line_ = false; }
    ++frame_clock_;
    const bool natural_half = frame_clock_ == h1 || frame_clock_ == (five_step_ ? h2_5 : h2_4);
    const bool natural_quarter = natural_half || frame_clock_ == q1 || frame_clock_ == q3;
    if (!five_step_ && (frame_clock_ == h2_4 - 1 || frame_clock_ == h2_4)) frame_irq_ = true;
    if (!five_step_ && frame_clock_ >= h2_4 && !inhibit_) frame_irq_line_ = true;
    if (!five_step_ && frame_clock_ == h2_4 + 1) frame_irq_ = !inhibit_;
    if (frame_clock_ == (five_step_ ? h2_5 + 1 : h2_4 + 1)) frame_clock_ = 0;

    bool do_quarter = false, do_half = false;
    if (natural_quarter && !block_frame_tick_) {
        do_quarter = true;
        do_half = natural_half;
        block_frame_tick_ = 2;
    }
    if (frame_reset_ >= 0 && !frame_reset_--) {
        five_step_ = (pending_4017_ & 128) != 0;
        frame_clock_ = 0;
        if (five_step_ && !block_frame_tick_) {
            do_quarter = do_half = true;
            block_frame_tick_ = 2;
        }
    }
    if (block_frame_tick_) --block_frame_tick_;
    if (do_quarter) quarter();
    const std::array counters{&pulse_[0].length, &pulse_[1].length, &tri_length_, &noise_length_};
    if (do_half) {
        for (unsigned i = 0; i < counters.size(); ++i)
            if (*counters[i]) length_reload_[i] = 0;
        half();
    }
    for (unsigned i = 0; i < counters.size(); ++i)
        if (length_reload_[i]) *counters[i] = length_reload_[i];
    length_reload_.fill(0);
    pulse_[0].halt = pulse_[0].envelope.loop;
    pulse_[1].halt = pulse_[1].envelope.loop;
    tri_halt_ = tri_control_;
    noise_halt_ = noise_env_.loop;

    if (!(cycle & 1)) {
        for (auto& pulse : pulse_) {
            if (pulse.timer) --pulse.timer;
            else { pulse.timer = pulse.period; pulse.phase = (pulse.phase + 1) & 7; }
        }
    }
    if (tri_timer_) --tri_timer_;
    else {
        tri_timer_ = tri_period_;
        if (tri_length_ && tri_linear_) tri_phase_ = (tri_phase_ + 1) & 31;
    }
    if (noise_timer_) --noise_timer_;
    else {
        noise_timer_ = noise_periods[noise_period_] - 1;
        const auto bit = (noise_lfsr_ ^ (noise_lfsr_ >> (noise_short_ ? 6 : 1))) & 1;
        noise_lfsr_ = (noise_lfsr_ >> 1) | (bit << 14);
    }
    if (!(cycle & 1) && dmc_lfsr_ == 1) {
        dmc_lfsr_ = dmc_periods[dmc_rate_];
        if (!dmc_silence_) {
            if (dmc_shift_ & 1) { if (dmc_level_ <= 125) dmc_level_ += 2; }
            else if (dmc_level_ >= 2) dmc_level_ -= 2;
        }
        dmc_shift_ >>= 1;
        if (!--dmc_bits_) {
            dmc_bits_ = 8;
            dmc_silence_ = !dmc_left_ && !dmc_arm_implicit_;
            if (!dmc_silence_) {
                dmc_shift_ = dmc_buffer_;
                dmc_request_ = true;
                dmc_implicit_ = dmc_arm_implicit_ && !dmc_left_;
                dmc_arm_implicit_ = false;
            }
        }
    } else if (!(cycle & 1)) {
        const auto feedback = ((dmc_lfsr_ ^ (dmc_lfsr_ >> 4)) & 1) || !dmc_lfsr_;
        dmc_lfsr_ = (dmc_lfsr_ >> 1) | (feedback ? 0x100 : 0);
    } else if (dmc_delay_ && !--dmc_delay_ && !dmc_request_) {
        dmc_request_ = true;
        if (!dmc_duplication_) {
            dmc_shift_ = dmc_buffer_;
            dmc_silence_ = false;
        }
    }
    if (dmc_disable_ && !--dmc_disable_) {
        dmc_active_ = enables_ & 16;
        if (!dmc_active_) {
            dmc_left_ = 0;
            dmc_request_ = false;
        }
    }
}

float Apu::native_output(std::uint8_t native_mute) {
    const unsigned pulse = (native_mute & 1 ? 0u : pulse_[0].output(true)) +
                           (native_mute & 2 ? 0u : pulse_[1].output(false));
    const unsigned tri = native_mute & 4 ? 0u : (tri_phase_ < 16 ? 15u - tri_phase_ : tri_phase_ - 16u);
    const unsigned noise = (!(native_mute & 8) && noise_length_ && !(noise_lfsr_ & 1)) ? noise_env_.volume() : 0u;
    const unsigned dmc = native_mute & 16 ? 0u : dmc_level_;
    const std::uint32_t key = tri | (noise << 4) | (dmc << 8);
    if (key != cached_tnd_key_) {
        cached_tnd_key_ = key;
        const float tnd = float(tri) / 8227.f + float(noise) / 12241.f + float(dmc) / 22638.f;
        cached_tnd_out_ = tnd ? 159.79f / (1.0f / tnd + 100.0f) : 0.f;
    }
    return pulse_table[pulse] + cached_tnd_out_;
}

bool Apu::sample_due() {
    const unsigned clock_hz = pal_ ? 1662607u : dendy_ ? 1773448u : 1789773u;
    const float native = native_output(mute);
    if (sample_clock_ + 48000u < clock_hz) {
        sample_clock_ += 48000u;
        dac_accum_ += native * 48000.f;
        return false;
    }
    const unsigned rem = clock_hz - sample_clock_;
    completed_native_ = (dac_accum_ + native * float(rem)) / float(clock_hz);
    sample_clock_ = 48000u - rem;
    dac_accum_ = native * float(sample_clock_);
    return true;
}

void Apu::mix(float expansion, bool console_audio_enabled, bool apu_audio_enabled) {
    const auto mix = (apu_audio_enabled ? completed_native_ : 0.f) +
                     (mute & expansion_mute ? 0.f : expansion * pulse_unit);
    high_pass_ = 0.996f * (high_pass_ + mix - last_mix_);
    last_mix_ = mix;
    samples.push_back(console_audio_enabled ? high_pass_ : 0.f);
}

std::array<AudioChannel, 5> Apu::channels() const {
    return {{{pulse_[0].output(true) / 15.f, pulse_[0].period, pulse_[0].length},
             {pulse_[1].output(false) / 15.f, pulse_[1].period, pulse_[1].length},
             {tri_length_ && tri_linear_ ? (tri_phase_ < 16 ? 15 - tri_phase_ : tri_phase_ - 16) / 15.f : 0.f,
              tri_period_, tri_length_},
             {noise_length_ && !(noise_lfsr_ & 1) ? noise_env_.volume() / 15.f : 0.f, noise_period_, noise_length_},
             {dmc_level_ / 127.f, dmc_rate_, dmc_left_}}};
}

}
