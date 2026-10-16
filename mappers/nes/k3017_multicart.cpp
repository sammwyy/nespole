#include "nes/address_latch.hpp"
#include "nes/board.hpp"
#include "nes/mapper_registry.hpp"

namespace nespole::nes {
namespace {

class Bmc280 final : public AddressLatch<Bmc280> {
public:
    using AddressLatch::AddressLatch;

    void power() override {
        clear_latches();
        unrom_ = false;
    }
    void reset() override {
        clear_latches();
        if (prg_size_ > 0x80000) unrom_ = !unrom_;
    }

    std::size_t prg_index(std::uint16_t a) const override {
        const bool upper = a & 0x4000;
        unsigned bank = (latch_ >> 2) & 0x1f;
        if (unrom_) {
            const unsigned inner = submapper_ == 1 ? bank : data_;
            bank = upper ? 0x27 : 0x20 | (inner & 7);
        } else if (upper && !(latch_ & 0x80)) {
            bank = 0;
        } else if (latch_ & 1) {
            bank = (bank & ~1u) | upper;
        }
        return bank_index(bank, 0x4000, a);
    }
    Mirror mirror() const override { return unrom_ ? Mirror::Vertical : hv_mirror(latch_ >> 1); }
    MemoryMapping chr_mapping(std::uint16_t a, const CartridgeMemory& memory, MemoryOperation op) const override {
        auto mapping = Mapper::chr_mapping(a, memory, op);
        if (!unrom_ && (latch_ & 0x80) && mapping.access == MemoryAccess::ReadWrite)
            mapping.access = MemoryAccess::Read;
        return mapping;
    }

    void write_prg(std::uint16_t a, std::uint8_t v, std::uint64_t cycle) override {
        AddressLatch::write_prg(a, v, cycle);
        data_ = v;
    }

private:
    void clear_latches() {
        AddressLatch::power();
        data_ = 0;
    }
    void sync_state(StateArchive& state) override {
        AddressLatch::sync_state(state);
        state.fields(data_, unrom_);
    }

    std::uint8_t data_{};
    bool unrom_{};
};

class Hp898f final : public CloneableMapper<Hp898f> {
public:
    using CloneableMapper::CloneableMapper;

    void power() override { chr_ = prg_ = 0; }
    void reset() override { power(); }
    bool ram_enabled() const override { return false; }
    unsigned dip_count() const override { return 1; }

    std::size_t prg_index(std::uint16_t a) const override {
        const unsigned low = prg_ & 0x40 ? (a >> 14) & 1 : (prg_ >> 5) & 1;
        return bank_index(((prg_ >> 2) & 6) | low, 0x4000, a);
    }
    std::size_t chr_index(std::uint16_t a) const override { return bank_index(chr_ >> 4, 0x2000, a); }
    Mirror mirror() const override { return prg_ & 0x80 ? Mirror::Vertical : Mirror::Horizontal; }

    CpuBusValue cpu_peek(std::uint16_t a, CpuBusValue mapped) const override {
        if ((a & 0xf000) == 0x5000) return {static_cast<std::uint8_t>(dip_value() << 6), 0x40};
        return mapped;
    }
    bool cpu_write(std::uint16_t a, std::uint8_t v, std::uint64_t) override {
        if (a < 0x6000 || a >= 0x8000) return false;
        (a & 4 ? prg_ : chr_) = v;
        return true;
    }

private:
    void sync_state(StateArchive& state) override { state.fields(chr_, prg_); }

    std::uint8_t chr_{}, prg_{};
};

}

std::span<const MapperRegistration> k3017_multicart_registrations() {
    static constexpr MapperRegistration entries[]{
        {{280, 0}, "K-3017", make_mapper<Bmc280>},
        {{280, 1}, "235-in-1", make_mapper<Bmc280>},
        {{319, 0}, "HP-898F / KD-7/9-E", make_mapper<Hp898f>},
    };
    return entries;
}

}
