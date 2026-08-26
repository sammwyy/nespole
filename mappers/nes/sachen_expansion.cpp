#include "nes/board.hpp"
#include "nes/mapper_registry.hpp"
#include "nes/sachen.hpp"
#include "nes/state_archive.hpp"

namespace nespole::nes {
namespace {

unsigned sachen_3018_prg_bank(std::uint8_t latch) {
    return ((latch >> 4) & 2) | (latch & 1);
}

unsigned sachen_3018_chr_bank(std::uint8_t latch) {
    return (latch >> 1) & 0x0f;
}

class SachenLatch final : public CloneableMapper<SachenLatch> {
public:
    explicit SachenLatch(const RomHeader& header)
        : CloneableMapper(header), mapper_(header.mapper) {}

    void power() override { latch_ = 0; }
    bool ram_enabled() const override { return false; }
    bool bus_conflicts() const override { return mapper_ == 147; }

    std::size_t prg_index(std::uint16_t a) const override {
        const auto bank = mapper_ == 147 ? sachen_3018_prg_bank(latch_) : latch_ >> 2;
        return bank_index(bank, 0x8000, a);
    }

    std::size_t chr_index(std::uint16_t a) const override {
        const auto bank = mapper_ == 147 ? sachen_3018_chr_bank(latch_) : latch_ & 3;
        return bank_index(bank, 0x2000, a);
    }

    bool cpu_write(std::uint16_t a, std::uint8_t value, std::uint64_t) override {
        if (mapper_ == 147) {
            if (!sachen_expansion_selected(a, 0x4100) || (a & 3) != 2) return false;
            latch_ = value >> 2;
        } else {
            if (!sachen_expansion_selected(a)) return false;
            latch_ = mapper_ == 133 ? value & 7 : value >> 7;
        }
        return true;
    }

private:
    void sync_state(StateArchive& state) override {
        state.field(latch_);
        state.valid &= latch_ <= (mapper_ == 147 ? 0x3f : mapper_ == 133 ? 7 : 1);
    }

    const unsigned mapper_;
    std::uint8_t latch_{};
};

class SachenProtection final : public CloneableMapper<SachenProtection> {
public:
    using CloneableMapper::CloneableMapper;

    bool ram_enabled() const override { return false; }

    CpuBusValue cpu_peek(std::uint16_t a, CpuBusValue mapped) const override {
        if (!sachen_expansion_selected(a)) return mapped;
        return {static_cast<std::uint8_t>(~a & 0x3f), 0x3f};
    }
};

class SachenJv001 final : public CloneableMapper<SachenJv001> {
public:
    explicit SachenJv001(const RomHeader& header)
        : CloneableMapper(header), shift_(header.mapper == 147 ? 2 : 0) {}

    void power() override {
        input_ = reg_ = output_ = 0;
        increment_ = false;
        invert_ = true;
    }

    bool ram_enabled() const override { return false; }

    std::size_t prg_index(std::uint16_t a) const override {
        const auto bank = shift_ ? sachen_3018_prg_bank(output_) : (output_ >> 4) & 1;
        return bank_index(bank, 0x8000, a);
    }

    std::size_t chr_index(std::uint16_t a) const override {
        const auto bank = shift_ ? sachen_3018_chr_bank(output_) : output_ & 7;
        return bank_index(bank, 0x2000, a);
    }

    CpuBusValue cpu_peek(std::uint16_t a, CpuBusValue mapped) const override {
        if (!sachen_expansion_selected(a)) return mapped;
        const auto value = reg_ ^ (invert_ ? 0x30 : 0);
        return {static_cast<std::uint8_t>(value << shift_), static_cast<std::uint8_t>(0x3f << shift_)};
    }

    bool cpu_write(std::uint16_t a, std::uint8_t value, std::uint64_t) override {
        if (a >= 0x8000) {
            output_ = reg_;
        } else if (sachen_expansion_selected(a)) {
            value >>= shift_;
            switch (a & 3) {
            case 0:
                if (increment_) reg_ = (reg_ & 0x30) | ((reg_ + 1) & 0x0f);
                else reg_ = input_ ^ (invert_ ? 0x0f : 0);
                break;
            case 1: invert_ = (value & 1) != 0; break;
            case 2: input_ = value & 0x3f; break;
            case 3: increment_ = (value & 1) != 0; break;
            }
        } else {
            return false;
        }
        return true;
    }

private:
    void sync_state(StateArchive& state) override {
        state.fields(input_, reg_, output_, increment_, invert_);
        state.valid &= input_ <= 0x3f && reg_ <= 0x3f && output_ <= 0x3f;
    }

    const unsigned shift_;
    std::uint8_t input_{}, reg_{}, output_{};
    bool increment_{}, invert_{};
};

std::unique_ptr<Mapper> make_sachen_3018(const RomHeader& header) {
    // The 64 KiB Western release uses a discrete latch instead of the JV001.
    if (header.prg_rom_size == 0x10000) return make_mapper<SachenLatch>(header);
    return make_mapper<SachenJv001>(header);
}

}

std::span<const MapperRegistration> sachen_expansion_registrations() {
    static constexpr MapperRegistration entries[]{
        {{133, 0}, "Sachen 72008", make_mapper<SachenLatch>},
        {{136, 0}, "Sachen 3011", make_mapper<SachenJv001>},
        {{143, 0}, "Sachen TCA-01", make_mapper<SachenProtection>},
        {{145, 0}, "Sachen 72007", make_mapper<SachenLatch>},
        {{147, 0}, "Sachen 3018", make_sachen_3018},
    };
    return entries;
}

}
