#include "nes/address_latch.hpp"
#include "nes/board.hpp"
#include "nes/mapper_registry.hpp"
#include "nes/mmc3.hpp"
#include "nes/mmc3_wram_overlay.hpp"
#include "nes/state_archive.hpp"

namespace nespole::nes {
namespace {

constexpr unsigned reverse_bits(unsigned value, unsigned count) {
    unsigned result{};
    for (unsigned i = 0; i < count; ++i) {
        result = (result << 1) | (value & 1);
        value >>= 1;
    }
    return result;
}

class Kasheng115 final : public CloneableMapper<Kasheng115, Mmc3> {
public:
    using CloneableMapper::CloneableMapper;

    void power() override {
        Mmc3::power();
        prg_outer_ = chr_outer_ = 0;
    }

    bool legacy_work_ram() const override { return false; }
    unsigned dip_count() const override { return 3; }

    std::size_t prg_index(std::uint16_t a) const override {
        const unsigned outer = (prg_outer_ & 0x40) >> 1;
        if (!(prg_outer_ & 0x80)) return bank_index(outer | (prg_bank(a, 0x1f) & 0x1f), 0x2000, a);
        const unsigned bank = (outer >> 1) | (prg_outer_ & 0x0f);
        if (prg_outer_ & 0x20) return bank_index(bank >> 1, 0x8000, a);
        return bank_index(bank, 0x4000, a);
    }

    std::size_t chr_index(std::uint16_t a) const override {
        return bank_index((chr_outer_ << 8) | chr_bank(a), 0x400, a);
    }

    CpuBusValue cpu_peek(std::uint16_t a, CpuBusValue mapped) const override {
        if ((a & 0xe003) == 0x6002) return {static_cast<std::uint8_t>(dip_value()), 7};
        return mapped;
    }

    MemoryMapping cpu_mapping(std::uint16_t a, const CartridgeMemory& memory, MemoryOperation op) const override {
        return a < 0x8000 ? MemoryMapping{} : Mmc3::cpu_mapping(a, memory, op);
    }

    void write_memory_register(std::uint16_t a, std::uint8_t value, std::uint64_t cycle,
                               CartridgeMemory& memory) override {
        switch (a & 0xe003) {
        case 0x6000: prg_outer_ = value; return;
        case 0x6001: chr_outer_ = value & 1; return;
        default: Mmc3::write_memory_register(a, value, cycle, memory);
        }
    }

protected:
    void sync_state(StateArchive& state) override {
        Mmc3::sync_state(state);
        state.fields(prg_outer_, chr_outer_);
        state.valid &= chr_outer_ <= 1;
    }

private:
    std::uint8_t prg_outer_{}, chr_outer_{};
};

class Kasheng121 final : public CloneableMapper<Kasheng121, Mmc3> {
public:
    explicit Kasheng121(const RomHeader& header) : CloneableMapper(header), a9713_(prg_size_ > 0x40000) {}

    void power() override {
        Mmc3::power();
        reset();
    }

    void reset() override {
        prg_.fill(0);
        override_mask_ = index_ = latch_ = protection_ = 0;
        outer_ = true;
    }

    std::size_t prg_index(std::uint16_t a) const override {
        const auto slot = (a - 0x8000) >> 13;
        const auto bank = (override_mask_ & (1 << slot)) ? prg_[slot - 1] : (prg_bank(a, 0x1f) & 0x1f);
        return bank_index(bank | (a9713_ && outer_ ? 0x20 : 0), 0x2000, a);
    }

    std::size_t chr_index(std::uint16_t a) const override {
        const bool high = a9713_ ? outer_ : (a & 0x1000) != 0;
        return bank_index(chr_bank(a) | (high ? 0x100 : 0), 0x400, a);
    }

    CpuBusValue cpu_peek(std::uint16_t a, CpuBusValue mapped) const override {
        return (a & 0xf000) == 0x5000 ? CpuBusValue{protection_, 0xff} : mapped;
    }

    void write_memory_register(std::uint16_t a, std::uint8_t value, std::uint64_t cycle,
                               CartridgeMemory& memory) override {
        if ((a & 0xf000) == 0x5000) {
            constexpr std::array<std::uint8_t, 4> lookup{0x83, 0x83, 0x42, 0x00};
            protection_ = lookup[value & 3];
            if (a9713_ && (a & 0xf180) == 0x5180) outer_ = value & 0x80;
        } else {
            Mmc3::write_memory_register(a, value, cycle, memory);
        }
    }

    void write_prg(std::uint16_t a, std::uint8_t value, std::uint64_t cycle) override {
        switch (a & 0xe003) {
        case 0x8001:
            latch_ = reverse_bits(value, 6);
            switch (index_) {
            case 0x26: set_override(3); break;
            case 0x28: set_override(2); break;
            case 0x2a: set_override(1); break;
            }
            break;
        case 0x8003:
            index_ = value & 0x3f;
            switch (index_) {
            case 0x2c: if (latch_) set_override(3); break;
            case 0x20: case 0x26: case 0x29: case 0x2b: case 0x3c: case 0x3f: set_override(3); break;
            case 0x28: set_override(2); break;
            case 0x2a: set_override(1); break;
            case 0x2f: break;
            default: override_mask_ = 0; break;
            }
            a = 0x8000;
            break;
        }
        Mmc3::write_prg(a, value, cycle);
    }

protected:
    void sync_state(StateArchive& state) override {
        Mmc3::sync_state(state);
        state.fields(prg_, override_mask_, index_, latch_, protection_, outer_);
        state.valid &= !(override_mask_ & ~0x0e) && index_ <= 0x3f && latch_ <= 0x3f;
        for (auto bank : prg_) state.valid &= bank <= 0x3f;
    }

private:
    void set_override(unsigned slot) {
        prg_[slot - 1] = latch_;
        override_mask_ |= 1 << slot;
    }

    const bool a9713_;
    std::array<std::uint8_t, 3> prg_{};
    std::uint8_t override_mask_{}, index_{}, latch_{}, protection_{};
    bool outer_{true};
};

class Kasheng197 final : public CloneableMapper<Kasheng197, Mmc3> {
public:
    using CloneableMapper::CloneableMapper;

    void power() override {
        Mmc3::power();
        reset();
    }

    void reset() override { outer_ = 0; }
    bool legacy_work_ram() const override { return submapper_ != 3; }

    std::size_t prg_index(std::uint16_t a) const override {
        if (submapper_ != 3) return Mmc3::prg_index(a);
        auto bank = prg_bank(a, 0x1f) & 0x1f;
        if (outer_ & 8) bank = (bank & 0x0f) | ((outer_ & 1) << 4);
        return bank_index(bank, 0x2000, a);
    }

    std::size_t chr_index(std::uint16_t a) const override {
        const bool a11 = a & 0x0800;
        const bool pa11 = submapper_ == 1 || (submapper_ == 2 && a11);
        const auto chip_address = (a & 0x1000) | (pa11 ? 0x0800 : 0) | (a11 ? 0x0400 : 0);
        return bank_index(chr_bank(chip_address), 0x800, a);
    }

    MemoryMapping cpu_mapping(std::uint16_t a, const CartridgeMemory& memory, MemoryOperation op) const override {
        if (submapper_ == 3 && a < 0x8000) return {};
        return Mmc3::cpu_mapping(a, memory, op);
    }

    void write_memory_register(std::uint16_t a, std::uint8_t value, std::uint64_t cycle,
                               CartridgeMemory& memory) override {
        if (submapper_ == 3 && (a & 0xe000) == 0x6000) {
            if (ram_enabled() && !ram_write_protected()) outer_ = value & 9;
        } else {
            Mmc3::write_memory_register(a, value, cycle, memory);
        }
    }

protected:
    void sync_state(StateArchive& state) override {
        Mmc3::sync_state(state);
        if (submapper_ == 3) {
            state.field(outer_);
            state.valid &= !(outer_ & ~9);
        }
    }

private:
    std::uint8_t outer_{};
};

class Kasheng219 final : public CloneableMapper<Kasheng219, Mmc3> {
public:
    using CloneableMapper::CloneableMapper;

    void power() override {
        Mmc3::power();
        reset();
    }

    void reset() override {
        outer_ = 3;
        index_ = chr_latch_ = 0;
        extended_ = false;
        prg_ = {12, 13, 14, 15};
        chr_ = {0, 1, 2, 3, 4, 5, 6, 7};
    }

    bool legacy_work_ram() const override { return false; }

    std::size_t prg_index(std::uint16_t a) const override {
        const auto bank = extended_ ? prg_[(a - 0x8000) >> 13] : (prg_bank(a, 0x0f) & 0x0f);
        return bank_index((outer_ << 4) | bank, 0x2000, a);
    }

    std::size_t chr_index(std::uint16_t a) const override {
        const auto bank = extended_ ? chr_[a >> 10] : (chr_bank(a) & 0x7f);
        return bank_index((outer_ << 7) | bank, 0x400, a);
    }

    void write_memory_register(std::uint16_t a, std::uint8_t value, std::uint64_t cycle,
                               CartridgeMemory& memory) override {
        switch (a & 0x5003) {
        case 0x5002: outer_ = (outer_ & 2) | (value & 1); break;
        case 0x5003: outer_ = (outer_ & 1) | ((value >> 4) & 2); break;
        }
        Mmc3::write_memory_register(a, value, cycle, memory);
    }

    void write_prg(std::uint16_t a, std::uint8_t value, std::uint64_t cycle) override {
        if ((a & 0xe000) != 0x8000) {
            Mmc3::write_prg(a, value, cycle);
        } else if (!(a & 1)) {
            if (a & 2) extended_ = value & 0x20;
            index_ = value & 0x3f;
            if (!extended_) Mmc3::write_prg(0x8000, value, cycle);
        } else if (!extended_) {
            Mmc3::write_prg(0x8001, value, cycle);
        } else if (index_ >= 0x23 && index_ <= 0x26) {
            prg_[0x26 - index_] = reverse_bits(value >> 2, 4);
        } else if (index_ >= 8 && index_ <= 0x1f) {
            if (!(index_ & 1)) chr_latch_ = (value & 7) << 4;
            else if (index_ < 0x10) chr_[(index_ >> 1) & 3] = chr_latch_ | (value >> 1) | ((index_ >> 1) & 1);
            else chr_[4 + ((index_ >> 2) & 3)] = chr_latch_ | (value >> 1);
        }
    }

protected:
    void sync_state(StateArchive& state) override {
        Mmc3::sync_state(state);
        state.fields(prg_, chr_, outer_, index_, chr_latch_, extended_);
        state.valid &= outer_ <= 3 && index_ <= 0x3f && !(chr_latch_ & ~0x70);
        for (auto bank : prg_) state.valid &= bank <= 0x0f;
        for (auto bank : chr_) state.valid &= bank <= 0x7f;
    }

private:
    std::array<std::uint8_t, 4> prg_{12, 13, 14, 15};
    std::array<std::uint8_t, 8> chr_{0, 1, 2, 3, 4, 5, 6, 7};
    std::uint8_t outer_{3}, index_{}, chr_latch_{};
    bool extended_{};
};

// Mapper 291: Kasheng 2-in-1; $6000-$7FFF selects 128 KiB outer PRG / 256 KiB outer CHR and 32 KiB PRG mode.
class Kasheng291 final : public Mmc3WramOverlay<Kasheng291> {
public:
    explicit Kasheng291(const RomHeader& header) : Mmc3WramOverlay(header, IrqRevision::Ax5202p) {}

    void power() override {
        Mmc3::power();
        outer_ = 0;
    }
    void reset() override { power(); }

    bool cpu_write(std::uint16_t a, std::uint8_t value, std::uint64_t) override {
        if ((a & 0xe000) != 0x6000) return false;
        outer_ = value;
        return true;
    }

    std::size_t prg_index(std::uint16_t a) const override {
        if (outer_ & 0x20) {
            const unsigned bank32 = ((outer_ >> 1) & 3) | ((outer_ >> 4) & 4);
            return bank_index(bank32, 0x8000, a);
        }
        return bank_index(((outer_ >> 2) & 0x10) | (prg_bank(a, 0x0f) & 0x0f), 0x2000, a);
    }

    std::size_t chr_index(std::uint16_t a) const override {
        return bank_index(((outer_ << 2) & 0x100) | (chr_bank(a) & 0xff), 0x400, a);
    }

protected:
    void sync_state(StateArchive& state) override {
        Mmc3::sync_state(state);
        state.field(outer_);
    }

private:
    std::uint8_t outer_{};
};

// Mapper 420: Kasheng A971210; four $6000-$7FFF outer registers over MMC3, writable regardless of A001.
class Kasheng420 final : public Mmc3WramOverlay<Kasheng420> {
public:
    explicit Kasheng420(const RomHeader& header) : Mmc3WramOverlay(header, IrqRevision::Ax5202p) {}

    void power() override {
        Mmc3::power();
        regs_.fill(0);
    }
    void reset() override { power(); }

    bool cpu_write(std::uint16_t a, std::uint8_t value, std::uint64_t) override {
        if ((a & 0xe000) != 0x6000) return false;
        regs_[a & 3] = value;
        return true;
    }

    std::size_t prg_index(std::uint16_t a) const override {
        if (regs_[0] & 0x80) {
            const unsigned bank32 = ((regs_[3] >> 2) & 8) | ((regs_[0] >> 1) & 7);
            return bank_index(bank32, 0x8000, a);
        }
        const unsigned mask = (regs_[0] & 0x20) ? 0x0f : ((regs_[3] & 0x20) ? 0x1f : 0x3f);
        const unsigned base = (regs_[3] << 3) & 0x20;
        return bank_index(base | (prg_bank(a, mask) & mask), 0x2000, a);
    }

    std::size_t chr_index(std::uint16_t a) const override {
        const unsigned mask = (regs_[1] & 0x80) ? 0x7f : 0xff;
        const unsigned base = ((regs_[1] << 1) & 0x100) | ((regs_[1] << 5) & 0x80);
        return bank_index(base | (chr_bank(a) & mask), 0x400, a);
    }

protected:
    void sync_state(StateArchive& state) override {
        Mmc3::sync_state(state);
        state.field(regs_);
    }

private:
    std::array<std::uint8_t, 4> regs_{};
};

// Mapper 459: Kasheng VQ-168 address latch with 32 KiB / UNROM-like 16 KiB PRG and 8 KiB CHR.
class Kasheng459 final : public AddressLatch<Kasheng459> {
public:
    using AddressLatch::AddressLatch;

    void reset() override { power(); }
    bool ram_enabled() const override { return true; }
    Mirror mirror() const override { return hv_mirror(static_cast<std::uint8_t>(latch_ >> 8)); }

    std::size_t prg_index(std::uint16_t a) const override {
        const unsigned bank = latch_ >> 5;
        if (latch_ & 0x04) return bank_index(bank, 0x8000, a);
        const unsigned low = bank << 1;
        return bank_index((a & 0x4000) ? (low | 7) : low, 0x4000, a);
    }

    std::size_t chr_index(std::uint16_t a) const override {
        const unsigned bank = (latch_ & 0x03) | ((latch_ >> 2) & 0x04) | ((latch_ >> 4) & 0x08);
        return bank_index(bank & ((latch_ & 0x08) ? 0x0f : 0x08), 0x2000, a);
    }
};

}

std::span<const MapperRegistration> kasheng_mmc3_registrations() {
    static constexpr MapperRegistration entries[]{
        {{115, 0}, "Kasheng SFC-02B/03/004", make_mapper<Kasheng115>},
        {{121, 0}, "Kasheng A9711/A9713", make_mapper<Kasheng121>},
        {{197, 0}, "Kasheng MMC3 (CHR PA11 low)", make_mapper<Kasheng197>},
        {{197, 1}, "Kasheng MMC3 (CHR PA11 high)", make_mapper<Kasheng197>},
        {{197, 2}, "Kasheng MMC3 (CHR PA11 tied to PPU A11)", make_mapper<Kasheng197>},
        {{197, 3}, "Kasheng 2B20", make_mapper<Kasheng197>},
        {{219, 0}, "Kasheng A9461", make_mapper<Kasheng219>},
        {{291, 0}, "Kasheng 2-in-1", make_mapper<Kasheng291>},
        {{420, 0}, "Kasheng A971210", make_mapper<Kasheng420>},
        {{459, 0}, "Kasheng VQ-168", make_mapper<Kasheng459>},
    };
    return entries;
}

}
