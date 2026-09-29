#include "nes/mmc3.hpp"
#include "nes/board.hpp"
#include "nes/mapper_registry.hpp"
#include "nes/state_archive.hpp"

namespace nespole::nes {
namespace {

class PikachuY2K final : public CloneableMapper<PikachuY2K, Mmc3> {
public:
    using CloneableMapper::CloneableMapper;

    void power() override {
        Mmc3::power();
        xor_mask_ = 0;
        reset();
    }

    void reset() override { bypass_xor_ = false; }

    CpuBusValue cpu_peek(std::uint16_t a, CpuBusValue mapped) const override {
        if ((a & 0xe000) == 0x6000 && !bypass_xor_) mapped.value ^= xor_mask_ & mapped.mask;
        return mapped;
    }

    void write_prg(std::uint16_t a, std::uint8_t value, std::uint64_t cycle) override {
        switch (a & 0xe001) {
        case 0x8000: bypass_xor_ = true; break;
        case 0xa001: xor_mask_ = value; break;
        }
        Mmc3::write_prg(a, value, cycle);
    }

protected:
    void sync_state(StateArchive& state) override {
        Mmc3::sync_state(state);
        state.fields(xor_mask_, bypass_xor_);
    }

private:
    std::uint8_t xor_mask_{};
    bool bypass_xor_{};
};

class Unl158B final : public CloneableMapper<Unl158B, Mmc3> {
public:
    using CloneableMapper::CloneableMapper;

    void power() override {
        Mmc3::power();
        reset();
    }

    void reset() override { outer_ = 0; }

    bool legacy_work_ram() const override { return false; }

    std::size_t prg_index(std::uint16_t a) const override {
        if (!(outer_ & 0x80)) return bank_index(prg_bank(a, 0x0f) & 0x0f, 0x2000, a);
        const auto bank = outer_ & 7;
        return (outer_ & 0x20) ? bank_index(bank >> 1, 0x8000, a) : bank_index(bank, 0x4000, a);
    }

    CpuBusValue cpu_peek(std::uint16_t a, CpuBusValue mapped) const override {
        if ((a & 0xf000) != 0x5000) return mapped;
        constexpr std::array<std::uint8_t, 8> protection{0, 0, 0, 1, 2, 4, 15, 0};
        const auto pullups = protection[a & 7];
        return {pullups, pullups};
    }

    void write_memory_register(std::uint16_t a, std::uint8_t value, std::uint64_t cycle,
                               CartridgeMemory& memory) override {
        if ((a & 0xf007) == 0x5000) outer_ = value;
        else Mmc3::write_memory_register(a, value, cycle, memory);
    }

protected:
    void sync_state(StateArchive& state) override {
        Mmc3::sync_state(state);
        state.field(outer_);
    }

private:
    std::uint8_t outer_{};
};

class BmcF15 final : public CloneableMapper<BmcF15, Mmc3> {
public:
    using CloneableMapper::CloneableMapper;

    void power() override {
        Mmc3::power();
        Mmc3::write_prg(0xa001, 0, 0);
        outer_ = 0;
    }

    bool legacy_work_ram() const override { return false; }

    std::size_t prg_index(std::uint16_t a) const override {
        return (outer_ & 8) ? bank_index(outer_ >> 1, 0x8000, a) : bank_index(outer_, 0x4000, a);
    }

    MemoryMapping cpu_mapping(std::uint16_t a, const CartridgeMemory& memory, MemoryOperation op) const override {
        return a < 0x8000 ? MemoryMapping{} : Mmc3::cpu_mapping(a, memory, op);
    }

    void write_memory_register(std::uint16_t a, std::uint8_t value, std::uint64_t cycle,
                               CartridgeMemory& memory) override {
        if ((a & 0xe000) == 0x6000) {
            if (ram_enabled()) outer_ = value & 0x0f;
        } else {
            Mmc3::write_memory_register(a, value, cycle, memory);
        }
    }

protected:
    void sync_state(StateArchive& state) override {
        Mmc3::sync_state(state);
        state.field(outer_);
        state.valid &= outer_ <= 0x0f;
    }

private:
    std::uint8_t outer_{};
};

class BmcHpxx final : public CloneableMapper<BmcHpxx, Mmc3> {
public:
    using CloneableMapper::CloneableMapper;

    void power() override { reset(); }

    void reset() override {
        Mmc3::power();
        mode_ = prg_base_ = chr_base_ = latch_ = 0;
    }

    unsigned dip_count() const override { return 2; }

    CpuBusValue cpu_peek(std::uint16_t a, CpuBusValue mapped) const override {
        return (a & 0xf000) == 0x5000 ? CpuBusValue{std::uint8_t(dip_value()), 3} : mapped;
    }

    std::size_t prg_index(std::uint16_t a) const override {
        if ((mode_ & 7) == 4) return bank_index(prg_base_, 0x4000, a);
        if (mode_ & 4) return bank_index(prg_base_ >> 1, 0x8000, a);
        const unsigned mask = (mode_ & 2) ? 0x0f : 0x1f;
        return bank_index(((prg_base_ << 1) & ~mask) | (prg_bank(a, mask) & mask), 0x2000, a);
    }

    std::size_t chr_index(std::uint16_t a) const override {
        if (mode_ & 4) {
            const unsigned mask = (mode_ & 2) ? ((mode_ & 1) ? 3 : 1) : 0;
            return bank_index((chr_base_ & ~mask) | (latch_ & mask), 0x2000, a);
        }
        const unsigned mask = (mode_ & 1) ? 0x7f : 0xff;
        return bank_index(((chr_base_ << 3) & ~mask) | (chr_bank(a) & mask), 0x400, a);
    }

    Mirror mirror() const override {
        return (mode_ & 4) ? hv_mirror(latch_ >> 2) : Mmc3::mirror();
    }

    void write_memory_register(std::uint16_t a, std::uint8_t value, std::uint64_t cycle,
                               CartridgeMemory& memory) override {
        if (!(mode_ & 0x80)) {
            switch (a & 0xf003) {
            case 0x5000: mode_ = value & 0x87; return;
            case 0x5001: prg_base_ = value & 0x3f; return;
            case 0x5002: chr_base_ = value & 0x7f; return;
            }
        }
        Mmc3::write_memory_register(a, value, cycle, memory);
    }

    void write_prg(std::uint16_t a, std::uint8_t value, std::uint64_t cycle) override {
        latch_ = value & 7;
        Mmc3::write_prg(a, value, cycle);
    }

protected:
    void sync_state(StateArchive& state) override {
        Mmc3::sync_state(state);
        state.fields(mode_, prg_base_, chr_base_, latch_);
        state.valid &= !(mode_ & ~0x87) && prg_base_ <= 0x3f && chr_base_ <= 0x7f && latch_ <= 7;
    }

private:
    std::uint8_t mode_{}, prg_base_{}, chr_base_{}, latch_{};
};

class Kof97 final : public CloneableMapper<Kof97, Mmc3> {
public:
    using CloneableMapper::CloneableMapper;

    void write_prg(std::uint16_t a, std::uint8_t value, std::uint64_t cycle) override {
        const auto decoded = (value & 0xd8) | ((value & 0x20) >> 4) |
                             ((value & 4) << 3) | ((value & 2) >> 1) | ((value & 1) << 2);
        Mmc3::write_prg((a & 0xe000) | ((a >> 12) & 1), decoded, cycle);
    }
};

}

std::span<const MapperRegistration> pirate_mmc3_registrations() {
    static constexpr MapperRegistration entries[]{
        {{254, 0}, "Pikachu Y2K MMC3", make_mapper<PikachuY2K>},
        {{258, 0}, "UNL-158B", make_mapper<Unl158B>},
        {{259, 0}, "BMC-F-15", make_mapper<BmcF15>},
        {{260, 0}, "BMC-HPxx", make_mapper<BmcHpxx>},
        {{263, 0}, "UNL-KOF97", make_mapper<Kof97>},
    };
    return entries;
}

}
