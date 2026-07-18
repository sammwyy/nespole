#include "nes/board.hpp"
#include "nes/mapper_registry.hpp"
#include "nes/state_archive.hpp"

namespace nespole::nes {
namespace {

class Bf909x final : public CloneableMapper<Bf909x> {
public:
    explicit Bf909x(const RomHeader& header)
        : CloneableMapper(header), legacy_ines_(header.format == RomFormat::INes) {}

    void power() override { bank_ = 0; ciram_ = Ciram::Initial; }

    std::size_t prg_index(std::uint16_t address) const override {
        return bank_index(address < 0xc000 ? bank_ : (prg_size_ - 1) / 0x4000, 0x4000, address);
    }

    Mirror mirror() const override {
        if (ciram_ == Ciram::Upper) return Mirror::Upper;
        if (ciram_ == Ciram::Lower || submapper_ == 1) return Mirror::Lower;
        return initial_mirror_;
    }

    void write_prg(std::uint16_t address, std::uint8_t value, std::uint64_t) override {
        if (address >= 0xc000) bank_ = value & bank_mask();
        else if (address < 0xa000 && (submapper_ == 1 || (legacy_ines_ && address >= 0x9000)))
            ciram_ = (value & 0x10) ? Ciram::Upper : submapper_ == 1 ? Ciram::Initial : Ciram::Lower;
    }

private:
    enum class Ciram : std::uint8_t { Initial, Upper, Lower };

    unsigned bank_mask() const { return submapper_ == 1 ? 7 : 15; }

    void sync_state(StateArchive& state) override {
        state.fields(bank_, ciram_);
        const auto last_ciram = legacy_ines_ ? Ciram::Lower : submapper_ == 1 ? Ciram::Upper : Ciram::Initial;
        state.valid &= bank_ <= bank_mask() && ciram_ <= last_ciram;
    }

    const bool legacy_ines_;
    std::uint8_t bank_{};
    Ciram ciram_{};
};

class GoldenFive final : public CloneableMapper<GoldenFive> {
public:
    using CloneableMapper::CloneableMapper;

    void power() override { outer_ = inner_ = 0; startup_cycles_ = 0; }

    std::size_t prg_index(std::uint16_t address) const override {
        return bank_index((outer_ & 7) * 16 + (address < 0xc000 ? inner_ : 15), 0x4000, address);
    }

    void clock_m2(std::uint64_t) override {
        if (startup_cycles_ < outer_hold_cycles) ++startup_cycles_;
    }

    void write_prg(std::uint16_t address, std::uint8_t value, std::uint64_t) override {
        if (address >= 0xc000) inner_ = value & 0x0f;
        else if (startup_cycles_ == outer_hold_cycles && !(outer_ & 8)) outer_ = value & 0x0f;
    }

private:
    // Approximate the power-on RC hold so the menu's write at cycle 101077 is ignored.
    static constexpr std::uint32_t outer_hold_cycles = 110000;

    void sync_state(StateArchive& state) override {
        state.fields(outer_, inner_, startup_cycles_);
        state.valid &= outer_ < 16 && inner_ < 16 && startup_cycles_ <= outer_hold_cycles;
    }

    std::uint8_t outer_{}, inner_{};
    std::uint32_t startup_cycles_{};
};

class Bf9096 final : public CloneableMapper<Bf9096> {
public:
    using CloneableMapper::CloneableMapper;

    void power() override { outer_ = inner_ = 0; }

    std::size_t prg_index(std::uint16_t address) const override {
        return bank_index(outer_ * 4 + (address < 0xc000 ? inner_ : 3), 0x4000, address);
    }

    void write_prg(std::uint16_t address, std::uint8_t value, std::uint64_t) override {
        if (address >= 0xc000) inner_ = value & 3;
        else if (submapper_ == 1) outer_ = ((value & 0x08) >> 2) | ((value & 0x10) >> 4);
        else outer_ = (value >> 3) & 3;
    }

private:
    void sync_state(StateArchive& state) override {
        state.fields(outer_, inner_);
        state.valid &= outer_ < 4 && inner_ < 4;
    }

    std::uint8_t outer_{}, inner_{};
};

}

std::span<const MapperRegistration> camerica_registrations() {
    static constexpr MapperRegistration entries[]{
        {{71, 0}, "Camerica BF9093", make_mapper<Bf909x>},
        {{71, 1}, "Camerica BF9097 (Fire Hawk)", make_mapper<Bf909x>},
        {{104, 0}, "Golden Five (Pegasus 5-in-1)", make_mapper<GoldenFive>},
        {{232, 0}, "Camerica BF9096 (Quattro)", make_mapper<Bf9096>},
        {{232, 1}, "Aladdin Deck Enhancer (Quattro)", make_mapper<Bf9096>},
    };
    return entries;
}

}
