#include "nes/board.hpp"
#include "nes/mapper_registry.hpp"
#include "nes/mmc3.hpp"
#include "nes/state_archive.hpp"

namespace nespole::nes {
namespace {

struct Mmc3Decode {
    std::array<std::uint16_t, 8> addresses;
    std::array<std::uint8_t, 8> indices;

    auto write(std::uint16_t address, std::uint8_t value) const {
        const auto reg = addresses[((address >> 12) & 6) | (address & 1)];
        if (reg == 0x8000) value = (value & 0xc0) | indices[value & 7];
        return std::pair{reg, value};
    }
};

constexpr Mmc3Decode identity{{0x8000, 0x8001, 0xa000, 0xa001, 0xc000, 0xc001, 0xe000, 0xe001},
                             {0, 1, 2, 3, 4, 5, 6, 7}};
constexpr Mmc3Decode patterns[]{
    identity,
    {{0xa001, 0xa000, 0x8000, 0xc000, 0x8001, 0xc001, 0xe000, 0xe001}, {0, 2, 6, 1, 7, 3, 4, 5}},
    {identity.addresses, {0, 5, 4, 1, 7, 2, 6, 3}},
    {{0xc001, 0x8000, 0x8001, 0xa000, 0xa001, 0xe001, 0xe000, 0xc000}, {0, 6, 3, 7, 5, 2, 4, 1}},
    {{0xa001, 0x8001, 0x8000, 0xc000, 0xa000, 0xc001, 0xe000, 0xe001}, {0, 2, 5, 3, 6, 1, 7, 4}},
};
constexpr Mmc3Decode yh001_decode{patterns[1].addresses, {0, 3, 1, 5, 6, 7, 2, 4}};

unsigned nrom_bank(std::uint8_t mode, unsigned mask, std::uint16_t address) {
    const unsigned bank = mode & mask;
    return mode & 0x20 ? (bank & ~1u) | ((address >> 14) & 1) : bank;
}

class SugarSoftec114 final : public CloneableMapper<SugarSoftec114, Mmc3> {
public:
    explicit SugarSoftec114(const RomHeader& header)
        : CloneableMapper(header, IrqRevision::Standard, ZeroLatchIrq::Suppress) {}

    void power() override {
        Mmc3::power();
        mode_ = outer_chr_ = 0;
    }

    bool legacy_work_ram() const override { return false; }

    std::size_t prg_index(std::uint16_t a) const override {
        return mode_ & 0x80 ? bank_index(nrom_bank(mode_, 15, a), 0x4000, a) : Mmc3::prg_index(a);
    }

    std::size_t chr_index(std::uint16_t a) const override {
        return bank_index((outer_chr_ << 8) | chr_bank(a), 0x400, a);
    }

    MemoryMapping cpu_mapping(std::uint16_t a, const CartridgeMemory& memory, MemoryOperation op) const override {
        return a >= 0x8000 ? Mmc3::cpu_mapping(a, memory, op) : MemoryMapping{};
    }

    void write_memory_register(std::uint16_t a, std::uint8_t value, std::uint64_t cycle,
                               CartridgeMemory& memory) override {
        switch (a & 0xe001) {
        case 0x6000: mode_ = value; break;
        case 0x6001: outer_chr_ = value & 1; break;
        default: Mmc3::write_memory_register(a, value, cycle, memory);
        }
    }

    void write_prg(std::uint16_t a, std::uint8_t value, std::uint64_t cycle) override {
        constexpr Mmc3Decode decode[]{
            yh001_decode,
            {{0xa001, 0x8001, 0x8000, 0xc001, 0xa000, 0xc000, 0xe000, 0xe001}, patterns[4].indices},
        };
        const auto [reg, data] = decode[submapper_].write(a, value);
        Mmc3::write_prg(reg, data, cycle);
    }

protected:
    void sync_state(StateArchive& state) override {
        Mmc3::sync_state(state);
        state.fields(mode_, outer_chr_);
        state.valid &= outer_chr_ <= 1;
    }

private:
    std::uint8_t mode_{}, outer_chr_{};
};

class Yh001 final : public CloneableMapper<Yh001, Mmc3> {
public:
    explicit Yh001(const RomHeader& header) : CloneableMapper(header, IrqRevision::Ax5202p) {}

    void power() override {
        Mmc3::power();
        reset();
    }

    void reset() override { mode_ = outer_ = 0; }
    bool legacy_work_ram() const override { return false; }
    unsigned dip_count() const override { return 3; }

    std::size_t prg_index(std::uint16_t a) const override {
        if (mode_ & 0x80) return bank_index(nrom_bank(mode_, 0x0f, a), 0x4000, a);
        const auto mask = outer_ & 0x20 ? 0x1fu : 0x0fu;
        const auto outer = ((outer_ & 2u) << 3) | ((outer_ & 0x10u) << 1);
        return bank_index((prg_bank(a, 0x3f) & mask) | (outer & ~mask), 0x2000, a);
    }

    std::size_t chr_index(std::uint16_t a) const override {
        const auto mask = outer_ & 0x40 ? 0xffu : 0x7fu;
        const auto outer = ((outer_ & 2u) << 6) | ((outer_ & 0x10u) << 4);
        return bank_index((chr_bank(a) & mask) | (outer & ~mask), 0x400, a);
    }

    MemoryMapping cpu_mapping(std::uint16_t a, const CartridgeMemory& memory, MemoryOperation op) const override {
        return a >= 0x8000 ? Mmc3::cpu_mapping(a, memory, op) : MemoryMapping{};
    }

    CpuBusValue cpu_peek(std::uint16_t a, CpuBusValue mapped) const override {
        return (a & 0xe003) == 0x6002 ? CpuBusValue{static_cast<std::uint8_t>(dip_value()), 7} : mapped;
    }

    void write_memory_register(std::uint16_t a, std::uint8_t value, std::uint64_t cycle,
                               CartridgeMemory& memory) override {
        if (a >= 0x6000 && a < 0x8000) {
            if (outer_ & 1) return;
            switch (a & 3) {
            case 0: mode_ = value; break;
            case 1: outer_ = value; break;
            }
        } else Mmc3::write_memory_register(a, value, cycle, memory);
    }

    void write_prg(std::uint16_t a, std::uint8_t value, std::uint64_t cycle) override {
        const auto [reg, data] = yh001_decode.write(a, value);
        Mmc3::write_prg(reg, data, cycle);
    }

private:
    void sync_state(StateArchive& state) override {
        Mmc3::sync_state(state);
        state.fields(mode_, outer_);
    }

    std::uint8_t mode_{}, outer_{};
};

class Unl8237 final : public CloneableMapper<Unl8237, Mmc3> {
public:
    using CloneableMapper::CloneableMapper;

    void power() override {
        Mmc3::power();
        mode_ = pattern_ = 0;
        reset();
    }

    void reset() override { outer_ = 0x0f; }
    bool legacy_work_ram() const override { return false; }

    std::size_t prg_index(std::uint16_t a) const override {
        const unsigned outer = ((outer_ & 3) | (submapper_ ? (outer_ & 8) >> 1 : 0)) << 5;
        const unsigned mask = mode_ & 0x40 ? 0x0f : 0x1f;
        const unsigned a17 = mode_ & 0x40 ? outer_ & 0x10 : 0;
        const unsigned bank = mode_ & 0x80 ? (nrom_bank(mode_, mask >> 1, a) << 1) | ((a >> 13) & 1) :
                              prg_bank(a, 0x1f) & mask;
        return bank_index(outer | a17 | bank, 0x2000, a);
    }

    std::size_t chr_index(std::uint16_t a) const override {
        const unsigned outer = (submapper_ ? (outer_ >> 1) & 7 : (outer_ >> 2) & 3) << 8;
        const unsigned bank = chr_bank(a);
        const unsigned inner = mode_ & 0x40 ? (bank & 0x7f) | ((outer_ & 0x20) << 2) : bank;
        return bank_index(outer | inner, 0x400, a);
    }

    void write_memory_register(std::uint16_t a, std::uint8_t value, std::uint64_t cycle,
                               CartridgeMemory& memory) override {
        switch (a & 0xf007) {
        case 0x5000: mode_ = value; break;
        case 0x5001: outer_ = value; break;
        case 0x5007: pattern_ = value & 7; break;
        default: Mmc3::write_memory_register(a, value, cycle, memory);
        }
    }

    void write_prg(std::uint16_t a, std::uint8_t value, std::uint64_t cycle) override {
        const auto [reg, data] = patterns[pattern_ < 5 ? pattern_ : 0].write(a, value);
        Mmc3::write_prg(reg, data, cycle);
    }

protected:
    void sync_state(StateArchive& state) override {
        Mmc3::sync_state(state);
        state.fields(mode_, outer_, pattern_);
        state.valid &= pattern_ < 8;
    }

private:
    std::uint8_t mode_{}, outer_{0x0f}, pattern_{};
};

}

std::span<const MapperRegistration> sugar_softec_registrations() {
    static constexpr MapperRegistration entries[]{
        {{114, 0}, "Sugar Softec/Hosenkan", make_mapper<SugarSoftec114>},
        {{114, 1}, "Sugar Softec (Boogerman)", make_mapper<SugarSoftec114>},
        {{182, 0}, "YH-001", make_mapper<Yh001>},
        {{215, 0}, "UNL-8237", make_mapper<Unl8237>},
        {{215, 1}, "UNL-8237A", make_mapper<Unl8237>},
    };
    return entries;
}

}
