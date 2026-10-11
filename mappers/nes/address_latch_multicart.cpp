#include "nes/address_latch.hpp"
#include "nes/board.hpp"
#include "nes/mapper_registry.hpp"

namespace nespole::nes {
namespace {

class Mapper201 final : public AddressLatch<Mapper201> {
public:
    using AddressLatch::AddressLatch;
    void reset() override { power(); }
    std::size_t prg_index(std::uint16_t a) const override { return bank_index(latch_ & 0xff, 0x8000, a); }
    std::size_t chr_index(std::uint16_t a) const override { return bank_index(latch_ & 0xff, 0x2000, a); }
};

// Two 16 KiB banks per pair; the last pair ($x6/$x7) is one fixed NROM-256 slot.
class Mapper204 final : public AddressLatch<Mapper204> {
public:
    using AddressLatch::AddressLatch;
    Mirror mirror() const override { return hv_mirror(latch_ >> 4); }
    std::size_t prg_index(std::uint16_t a) const override {
        return bank_index(a & 0x4000 && nrom256() ? 7 : low_bank(), 0x4000, a);
    }
    std::size_t chr_index(std::uint16_t a) const override { return bank_index(low_bank(), 0x2000, a); }

private:
    bool nrom256() const { return (latch_ & 6) == 6; }
    unsigned low_bank() const { return nrom256() ? 6 : latch_ & 7; }
};

class Mapper212 final : public AddressLatch<Mapper212> {
public:
    using AddressLatch::AddressLatch;
    unsigned dip_count() const override { return 4; }
    Mirror mirror() const override { return hv_mirror(latch_ >> 3); }
    std::size_t prg_index(std::uint16_t a) const override {
        if (latch_ & 0x4000) return bank_index((latch_ & 7) >> 1, 0x8000, a);
        return bank_index(latch_ & 7, 0x4000, a);
    }
    std::size_t chr_index(std::uint16_t a) const override { return bank_index(latch_ & 7, 0x2000, a); }
    // D7 is the inverse of A4; D0-D3 are the menu's solder pads; the rest floats.
    CpuBusValue cpu_peek(std::uint16_t a, CpuBusValue mapped) const override {
        if (a < 0x6000 || a >= 0x8000) return mapped;
        return {std::uint8_t((a & 0x10 ? 0 : 0x80) | (dip_value() & 15)), 0x8f};
    }
};

class Mapper214 final : public AddressLatch<Mapper214> {
public:
    using AddressLatch::AddressLatch;
    std::size_t prg_index(std::uint16_t a) const override { return bank_index((latch_ >> 2) & 3, 0x4000, a); }
    std::size_t chr_index(std::uint16_t a) const override { return bank_index(latch_ & 3, 0x2000, a); }
};

class Mapper217 final : public AddressLatch<Mapper217> {
public:
    using AddressLatch::AddressLatch;
    void reset() override { power(); }
    std::size_t prg_index(std::uint16_t a) const override { return bank_index(latch_ >> 2, 0x8000, a); }
    std::size_t chr_index(std::uint16_t a) const override { return bank_index(latch_, 0x2000, a); }
};

// ET-4310/K-1010; the optional 74'670 adds four 4-bit registers at $5800-$5FFF.
class Mapper225 final : public AddressLatch<Mapper225> {
public:
    using AddressLatch::AddressLatch;
    void power() override {
        AddressLatch::power();
        ram_ = {};
    }
    void reset() override { AddressLatch::power(); }
    Mirror mirror() const override { return hv_mirror(latch_ >> 13); }
    std::size_t prg_index(std::uint16_t a) const override {
        const auto bank = ((latch_ >> 6) & 0x3f) | high_bit();
        if (latch_ & 0x1000) return bank_index(bank, 0x4000, a);
        return bank_index(bank >> 1, 0x8000, a);
    }
    std::size_t chr_index(std::uint16_t a) const override {
        return bank_index((latch_ & 0x3f) | high_bit(), 0x2000, a);
    }
    CpuBusValue cpu_peek(std::uint16_t a, CpuBusValue mapped) const override {
        if (is_ram(a)) return {ram_[a & 3], 0x0f};
        return mapped;
    }
    void write_memory_register(std::uint16_t a, std::uint8_t v, std::uint64_t cycle, CartridgeMemory&) override {
        if (is_ram(a)) ram_[a & 3] = v & 0x0f;
        else if (a >= 0x8000) write_prg(a, v, cycle);
    }

private:
    static bool is_ram(std::uint16_t a) { return (a & 0xf800) == 0x5800; }
    unsigned high_bit() const { return (latch_ >> 8) & 0x40; }
    void sync_state(StateArchive& state) override { state.fields(latch_, ram_); }
    std::array<std::uint8_t, 4> ram_{};
};

class Mapper375 final : public AddressLatch<Mapper375> {
public:
    using AddressLatch::AddressLatch;
    void power() override { AddressLatch::power(); inner_ = 0; }
    void reset() override { power(); }
    void write_prg(std::uint16_t a, std::uint8_t value, std::uint64_t cycle) override {
        if (!(latch_ & 0x0800)) AddressLatch::write_prg(a, value, cycle);
        inner_ = value & 7;
    }
    Mirror mirror() const override { return hv_mirror(latch_ >> 1); }
    std::size_t prg_index(std::uint16_t a) const override {
        const auto outer = ((latch_ >> 2) & 0x18) | ((latch_ >> 3) & 0x20) | ((latch_ >> 4) & 0x40);
        const auto address_inner = (latch_ >> 2) & 7;
        const bool upper = a & 0x4000;
        const bool substitute_a14 = latch_ & 1;
        if (!nrom() && upper)
            return bank_index(outer | (latch_ & 0x0200 ? 7 : 0), 0x4000, a);
        auto inner = !upper && (latch_ & 0x0800) ? inner_ : address_inner;
        if (substitute_a14) inner = (inner & 6) | upper;
        return bank_index(outer | inner, 0x4000, a);
    }
    MemoryMapping chr_mapping(std::uint16_t a, const CartridgeMemory& memory, MemoryOperation op) const override {
        auto mapping = Mapper::chr_mapping(a, memory, op);
        if (nrom()) mapping.access = MemoryAccess::Read;
        return mapping;
    }

private:
    bool nrom() const { return latch_ & 0x0080; }
    void sync_state(StateArchive& state) override {
        AddressLatch::sync_state(state);
        state.fields(inner_);
        state.valid &= latch_ < 0x8000 && inner_ <= 7;
    }
    std::uint8_t inner_{};
};

class Mapper378 final : public AddressLatch<Mapper378> {
public:
    using AddressLatch::AddressLatch;
    void reset() override { power(); }
    Mirror mirror() const override {
        if (unrom()) return hv_mirror(latch_ >> 2);
        return latch_ & 0x10 ? Mirror::Upper : Mirror::Lower;
    }
    std::size_t prg_index(std::uint16_t a) const override {
        if (!unrom()) return bank_index(latch_ & 7, 0x8000, a);
        const auto bank = 0x10 | ((latch_ & 7) << 1) | ((latch_ >> 3) & 1);
        return bank_index(a & 0x4000 ? bank | 7 : bank, 0x4000, a);
    }

private:
    bool unrom() const { return latch_ & 0x20; }
};

}

std::span<const MapperRegistration> address_latch_multicart_registrations() {
    static constexpr MapperRegistration entries[]{
        {{201, 0}, "NROM-256 address-latch multicart", make_mapper<Mapper201>},
        {{204, 0}, "64-in-1 address-latch multicart", make_mapper<Mapper204>},
        {{212, 0}, "Super HiK 300-in-1", make_mapper<Mapper212>},
        {{214, 0}, "Super Gun 20-in-1", make_mapper<Mapper214>},
        {{217, 0}, "500-in-1/2000-in-1 address-latch multicart", make_mapper<Mapper217>},
        {{225, 0}, "ET-4310/K-1010", make_mapper<Mapper225>},
        {{375, 0}, "2 MiB address/data-latch multicart", make_mapper<Mapper375>},
        {{378, 0}, "8-in-1 AxROM/UNROM multicart", make_mapper<Mapper378>},
    };
    return entries;
}

}
