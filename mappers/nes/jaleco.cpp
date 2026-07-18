#include "nes/board.hpp"
#include "nes/jaleco_speech.hpp"
#include "nes/mapper_registry.hpp"
#include "nes/state_archive.hpp"

namespace nespole::nes {
namespace {

constexpr ExpansionAudioLevel speech_level{1.f, false};

template<class T>
void write_nibble(T& reg, unsigned nibble, std::uint8_t value) {
    const auto shift = 4 * nibble;
    reg = (reg & ~(15u << shift)) | ((value & 15u) << shift);
}

class Ss88006 final : public CloneableMapper<Ss88006> {
public:
    explicit Ss88006(const RomHeader& header) : CloneableMapper(header) { power(); }

    void power() override {
        prg_ = {0, 1, 0x3e};
        chr_.fill(0);
        mirror_ = initial_mirror_;
        ram_control_ = irq_control_ = 0;
        latch_ = counter_ = 0;
        irq_ = false;
        speech_.power();
        speech_.pins(false, false, 0, true);
    }

    void load_misc_rom(std::span<const std::uint8_t> bytes) override { speech_.load(bytes); }
    std::size_t prg_index(std::uint16_t a) const override {
        const unsigned slot = (a - 0x8000) >> 13;
        return bank_index(slot == 3 ? prg_size_ / 0x2000 - 1 : prg_[slot], 0x2000, a);
    }
    std::size_t chr_index(std::uint16_t a) const override { return bank_index(chr_[a >> 10], 0x400, a); }
    Mirror mirror() const override { return mirror_; }
    bool legacy_work_ram() const override { return true; }
    bool ram_enabled() const override { return ram_control_ & 1; }
    bool ram_write_protected() const override { return !(ram_control_ & 2); }
    bool irq() const override { return irq_; }
    float audio() const override { return speech_level.apply(speech_.audio()); }

    void write_prg(std::uint16_t a, std::uint8_t value, std::uint64_t) override {
        a &= 0xf003;
        const unsigned pair = (a & 2) >> 1;
        const unsigned nibble = a & 1;
        if (a <= 0x9001) {
            auto& bank = prg_[((a - 0x8000) >> 11) + pair];
            write_nibble(bank, nibble, value);
            bank &= 0x3f;
        } else if (a == 0x9002) ram_control_ = value & 3;
        else if (a >= 0xa000 && a <= 0xd003) write_nibble(chr_[((a - 0xa000) >> 11) + pair], nibble, value);
        else if (a >= 0xe000 && a <= 0xe003) write_nibble(latch_, a & 3, value);
        else if (a == 0xf000) {
            counter_ = latch_;
            irq_ = false;
        } else if (a == 0xf001) {
            irq_control_ = value & 15;
            irq_ = false;
        } else if (a == 0xf002) {
            constexpr Mirror modes[]{Mirror::Horizontal, Mirror::Vertical, Mirror::Lower, Mirror::Upper};
            mirror_ = modes[value & 3];
        } else if (a == 0xf003) speech_.pins(value & 1, value & 2, value >> 2, true);
    }

    void clock_m2(std::uint64_t) override {
        if (irq_control_ & 1) {
            const unsigned mask = (irq_control_ & 8) ? 0xf : (irq_control_ & 4) ? 0xff :
                                  (irq_control_ & 2) ? 0xfff : 0xffff;
            if (!(counter_ & mask)) irq_ = true;
            counter_ = (counter_ & ~mask) | ((counter_ - 1u) & mask);
        }
        speech_.clock();
    }

private:
    void sync_state(StateArchive& state) override {
        state.fields(prg_, chr_, mirror_, ram_control_, irq_control_, latch_, counter_, irq_);
        speech_.sync(state);
        state.valid &= mirror_ <= Mirror::Four && ram_control_ <= 3 && irq_control_ <= 15 &&
                       std::ranges::all_of(prg_, [](auto bank) { return bank < 64; });
    }
    std::array<std::uint8_t, 3> prg_{};
    std::array<std::uint8_t, 8> chr_{};
    Mirror mirror_{};
    std::uint8_t ram_control_{}, irq_control_{};
    std::uint16_t latch_{}, counter_{};
    bool irq_{};
    JalecoAdpcm speech_;
};

class Jf17Jf19 final : public CloneableMapper<Jf17Jf19> {
public:
    explicit Jf17Jf19(const RomHeader& header) : CloneableMapper(header), jf19_(header.mapper == 92) { power(); }

    void power() override {
        prg_ = chr_ = latch_ = 0;
        speech_.power();
    }
    void load_misc_rom(std::span<const std::uint8_t> bytes) override { speech_.load(bytes); }
    std::size_t prg_index(std::uint16_t a) const override {
        const auto bank = jf19_ ? (a < 0xc000 ? 0 : prg_) : (a < 0xc000 ? prg_ : prg_size_ / 0x4000 - 1);
        return bank_index(bank, 0x4000, a);
    }
    std::size_t chr_index(std::uint16_t a) const override { return bank_index(chr_, 0x2000, a); }
    bool ram_enabled() const override { return false; }
    bool bus_conflicts() const override { return true; }
    float audio() const override { return speech_level.apply(speech_.audio()); }
    void clock_m2(std::uint64_t) override { speech_.clock(); }
    void write_prg(std::uint16_t a, std::uint8_t value, std::uint64_t) override {
        const auto rising = value & ~latch_;
        if (rising & 0x80) prg_ = value & (jf19_ ? 15 : 7);
        if (rising & 0x40) chr_ = value & 15;
        latch_ = value & 0xc0;
        speech_.pins(!(value & 0x20), !(value & 0x10), a & 31, false);
    }

private:
    void sync_state(StateArchive& state) override {
        state.fields(prg_, chr_, latch_);
        speech_.sync(state);
        state.valid &= prg_ <= (jf19_ ? 15 : 7) && chr_ <= 15 && !(latch_ & 0x3f);
    }
    const bool jf19_;
    std::uint8_t prg_{}, chr_{}, latch_{};
    JalecoAdpcm speech_;
};

class Jf13 final : public CloneableMapper<Jf13> {
public:
    explicit Jf13(const RomHeader& header) : CloneableMapper(header) { power(); }

    void power() override {
        prg_ = chr_ = 0;
        adpcm_.power();
        cvsd_.power();
    }
    void load_misc_rom(std::span<const std::uint8_t> bytes) override {
        if (submapper_ == 1) cvsd_.load(bytes);
        else adpcm_.load(bytes);
    }
    std::size_t prg_index(std::uint16_t a) const override { return bank_index(prg_, 0x8000, a); }
    std::size_t chr_index(std::uint16_t a) const override { return bank_index(chr_, 0x2000, a); }
    bool ram_enabled() const override { return false; }
    float audio() const override { return speech_level.apply(submapper_ == 1 ? cvsd_.audio() : adpcm_.audio()); }
    void clock_m2(std::uint64_t) override {
        if (submapper_ == 1) cvsd_.clock();
        else adpcm_.clock();
    }
    bool cpu_write(std::uint16_t a, std::uint8_t value, std::uint64_t) override {
        if ((a & 0xf000) == 0x5000 && submapper_ == 1) {
            cvsd_.set_rate(value);
            return true;
        }
        switch (a & 0x7000) {
        case 0x6000:
            prg_ = (value >> 4) & 3;
            chr_ = ((value >> 4) & 4) | (value & 3);
            return true;
        case 0x7000:
            if (submapper_ == 1) cvsd_.trigger(value);
            else adpcm_.pins(!(value & 0x20), !(value & 0x10), value & 15, false);
            return true;
        default: return false;
        }
    }

private:
    void sync_state(StateArchive& state) override {
        state.fields(prg_, chr_);
        if (submapper_ == 1) cvsd_.sync(state);
        else adpcm_.sync(state);
        state.valid &= prg_ <= 3 && chr_ <= 7;
    }
    std::uint8_t prg_{}, chr_{};
    JalecoAdpcm adpcm_;
    JalecoCvsd cvsd_;
};

class JfDiscrete final : public CloneableMapper<JfDiscrete> {
public:
    explicit JfDiscrete(const RomHeader& header) : CloneableMapper(header), chr_only_(header.mapper == 87) {}

    void power() override { prg_ = chr_ = 0; }
    std::size_t prg_index(std::uint16_t a) const override { return bank_index(prg_, 0x8000, a); }
    std::size_t chr_index(std::uint16_t a) const override { return bank_index(chr_, 0x2000, a); }
    bool ram_enabled() const override { return false; }
    bool cpu_write(std::uint16_t a, std::uint8_t value, std::uint64_t) override {
        if ((a & 0xe000) != 0x6000) return false;
        if (chr_only_) chr_ = ((value & 1) << 1) | ((value & 2) >> 1);
        else {
            prg_ = (value >> 4) & 3;
            chr_ = value & 15;
        }
        return true;
    }

private:
    void sync_state(StateArchive& state) override {
        state.fields(prg_, chr_);
        state.valid &= chr_only_ ? prg_ == 0 && chr_ < 4 : prg_ < 4 && chr_ < 16;
    }
    const bool chr_only_;
    std::uint8_t prg_{}, chr_{};
};

}

std::span<const MapperRegistration> jaleco_registrations() {
    static constexpr MapperRegistration entries[]{
        {{18, 0}, "Jaleco SS88006", make_mapper<Ss88006>},
        {{72, 0}, "Jaleco JF-17", make_mapper<Jf17Jf19>},
        {{86, 0}, "Jaleco JF-13", make_mapper<Jf13>},
        {{86, 1}, "Jaleco JF-13 (UM5100)", make_mapper<Jf13>},
        {{87, 0}, "Jaleco J87", make_mapper<JfDiscrete>},
        {{92, 0}, "Jaleco JF-19", make_mapper<Jf17Jf19>},
        {{140, 0}, "Jaleco JF-11/JF-14", make_mapper<JfDiscrete>},
    };
    return entries;
}

}
