#include "nes/address_latch.hpp"
#include "nes/board.hpp"
#include "nes/mapper_registry.hpp"

namespace nespole::nes {
namespace {

class Mapper300 final : public AddressLatch<Mapper300> {
public:
    using AddressLatch::AddressLatch;

    Mirror mirror() const override { return hv_mirror(latch_); }
    std::size_t prg_index(std::uint16_t a) const override { return bank_index(bank(), 0x4000, a); }
    std::size_t chr_index(std::uint16_t a) const override { return bank_index(bank(), 0x2000, a); }

private:
    unsigned bank() const { return (latch_ >> 2) & 7; }
};

class Mapper310 final : public CloneableMapper<Mapper310> {
public:
    explicit Mapper310(const RomHeader& header) : CloneableMapper(header) {
        chr_ram_size_ = 0x8000;
    }

    void power() override { prg_ = mode_ = chr_ = 0; }
    void reset() override { power(); }
    Mirror mirror() const override { return hv_mirror(prg_ >> 6); }

    void write_prg(std::uint16_t a, std::uint8_t v, std::uint64_t) override {
        if (a & 0x4000) {
            mode_ = a & 0x0f;
            chr_ = v & 3;
        } else {
            prg_ = v;
        }
    }

    std::size_t prg_index(std::uint16_t a) const override {
        const unsigned bank = ((mode_ & 0x0c) << 4) | (prg_ & 0x3f);
        switch (mode_ & 3) {
        case 0: return bank_index(bank >> 1, 0x8000, a);
        case 1: return bank_index(bank | ((a & 0x4000) ? 7 : 0), 0x4000, a);
        case 2: return bank_index((bank << 1) | (prg_ >> 7), 0x2000, a);
        default: return bank_index(bank, 0x4000, a);
        }
    }

    std::size_t chr_index(std::uint16_t a) const override { return bank_index(chr_, 0x2000, a); }
    MemoryMapping chr_mapping(std::uint16_t a, const CartridgeMemory& memory, MemoryOperation op) const override {
        auto mapping = Mapper::chr_mapping(a, memory, op);
        if ((mode_ & 3) == 0 || (mode_ & 3) == 3) mapping.access = MemoryAccess::Read;
        return mapping;
    }

private:
    void sync_state(StateArchive& state) override {
        state.fields(prg_, mode_, chr_);
        state.valid &= mode_ <= 0x0f && chr_ <= 3;
    }

    std::uint8_t prg_{}, mode_{}, chr_{};
};

class Mapper314 final : public CloneableMapper<Mapper314> {
public:
    using CloneableMapper::CloneableMapper;

    void power() override { misc_ = 0x80; prg_ = 0x43; chr_ = inner_ = 0; }
    bool bus_conflicts() const override { return true; }
    Mirror mirror() const override { return hv_mirror(misc_ >> 5); }

    void write_memory_register(std::uint16_t a, std::uint8_t v, std::uint64_t cycle, CartridgeMemory&) override {
        switch (a & 0xf003) {
        case 0x5000: misc_ = v; break;
        case 0x5001: prg_ = v; break;
        case 0x5002: chr_ = v & 0x0f; break;
        default: if (a >= 0x8000) write_prg(a, v, cycle); break;
        }
    }

    void write_prg(std::uint16_t, std::uint8_t v, std::uint64_t) override { inner_ = v & 7; }

    std::size_t prg_index(std::uint16_t a) const override {
        const unsigned bank = ((misc_ & 1) << 7) | ((prg_ & 0x3f) << 1);
        if (!(misc_ & 0x80)) return bank_index((bank & ~7u) | ((a & 0x4000) ? 7 : inner_), 0x4000, a);
        return bank_index(bank | ((prg_ & 0x80) ? ((a >> 14) & 1) : ((prg_ >> 6) & 1)), 0x4000, a);
    }

    std::size_t chr_index(std::uint16_t a) const override {
        return bank_index((chr_ << 2) | ((misc_ >> 1) & 3), 0x2000, a);
    }

private:
    void sync_state(StateArchive& state) override {
        state.fields(misc_, prg_, chr_, inner_);
        state.valid &= chr_ <= 0x0f && inner_ <= 7;
    }

    std::uint8_t misc_{}, prg_{}, chr_{}, inner_{};
};

class Mapper320 final : public CloneableMapper<Mapper320> {
public:
    using CloneableMapper::CloneableMapper;

    void power() override { outer_ = inner_ = 0; }
    void reset() override { power(); }

    void write_prg(std::uint16_t a, std::uint8_t v, std::uint64_t) override {
        if ((a & 0xffe0) == 0xf0e0) outer_ = a & 0x1f;
        inner_ = v & 0x0f;
    }

    std::size_t prg_index(std::uint16_t a) const override {
        const unsigned mask = outer_ & 0x10 ? 7 : 15;
        const unsigned bank = ((outer_ & 0x0f) << 3) | ((a & 0x4000) ? mask : (inner_ & mask));
        return bank_index(bank, 0x4000, a);
    }

private:
    void sync_state(StateArchive& state) override {
        state.fields(outer_, inner_);
        state.valid &= outer_ <= 0x1f && inner_ <= 0x0f;
    }

    std::uint8_t outer_{}, inner_{};
};

class Mapper331 final : public CloneableMapper<Mapper331> {
public:
    using CloneableMapper::CloneableMapper;

    void power() override { inner_ = {}; mode_ = 0; upper_chr_ = false; }
    Mirror mirror() const override { return hv_mirror(mode_ >> 2); }
    void chr_read(std::uint16_t a) override { upper_chr_ = (a & 0x1000) != 0; }

    void write_prg(std::uint16_t a, std::uint8_t v, std::uint64_t) override {
        switch (a & 0xe000) {
        case 0xa000: inner_[0] = v; break;
        case 0xc000: inner_[1] = v; break;
        case 0xe000: mode_ = v & 0x0f; break;
        }
    }

    std::size_t prg_index(std::uint16_t a) const override {
        const unsigned outer = (mode_ & 3) << 3;
        const unsigned inner = inner_[upper_chr_] & 7;
        if (mode_ & 8) return bank_index((outer | inner) >> 1, 0x8000, a);
        return bank_index(outer | ((a & 0x4000) ? 7 : inner), 0x4000, a);
    }

    std::size_t chr_index(std::uint16_t a) const override {
        return bank_index(((mode_ & 3) << 5) | (inner_[(a >> 12) & 1] >> 3), 0x1000, a);
    }

private:
    void sync_state(StateArchive& state) override {
        state.fields(inner_, mode_, upper_chr_);
        state.valid &= mode_ <= 0x0f;
    }

    std::array<std::uint8_t, 2> inner_{};
    std::uint8_t mode_{};
    bool upper_chr_{};
};

class Mapper335 final : public CloneableMapper<Mapper335> {
public:
    using CloneableMapper::CloneableMapper;

    void power() override { prg_ = chr_ = 0; }
    Mirror mirror() const override { return hv_mirror((prg_ >> 5) ^ 1); }

    void write_prg(std::uint16_t a, std::uint8_t v, std::uint64_t) override {
        if (prg_ & 0x40) return;
        if (a & 0x4000) prg_ = v & 0x7f;
        else chr_ = v & 0x0f;
    }

    std::size_t prg_index(std::uint16_t a) const override {
        if (!(prg_ & 0x10)) return bank_index(prg_ & 7, 0x8000, a);
        return bank_index(((prg_ & 7) << 1) | ((prg_ >> 3) & 1), 0x4000, a);
    }

    std::size_t chr_index(std::uint16_t a) const override { return bank_index(chr_, 0x2000, a); }

private:
    void sync_state(StateArchive& state) override {
        state.fields(prg_, chr_);
        state.valid &= prg_ <= 0x7f && chr_ <= 0x0f;
    }

    std::uint8_t prg_{}, chr_{};
};

}

std::span<const MapperRegistration> golden_multicart_registrations() {
    static constexpr MapperRegistration entries[]{
        {{300, 0}, "Golden 190-in-1", make_mapper<Mapper300>},
        {{310, 0}, "K-1053", make_mapper<Mapper310>},
        {{314, 0}, "PB011003-3x1", make_mapper<Mapper314>},
        {{320, 0}, "830425C-4391T", make_mapper<Mapper320>},
        {{331, 0}, "NS03", make_mapper<Mapper331>},
        {{335, 0}, "CTC-09", make_mapper<Mapper335>},
    };
    return entries;
}

}
