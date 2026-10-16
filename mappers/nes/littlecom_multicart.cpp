#include "nes/board.hpp"
#include "nes/mapper_registry.hpp"
#include "nes/mmc1.hpp"
#include "nes/state_archive.hpp"

namespace nespole::nes {
namespace {

class Eh8813a final : public CloneableMapper<Eh8813a> {
public:
    using CloneableMapper::CloneableMapper;

    void power() override { address_ = chr_ = 0; }
    void reset() override { power(); }
    unsigned dip_count() const override { return 4; }

    std::size_t prg_index(std::uint16_t a) const override {
        if (address_ & 0x40) a = (a & 0xfff0) | dip_value();
        const unsigned bank = address_ & 0x3f;
        if (address_ & 0x80) return bank_index(bank, 0x4000, a);
        return bank_index(bank >> 1, 0x8000, a);
    }
    std::size_t chr_index(std::uint16_t a) const override { return bank_index(chr_ & 0x7f, 0x2000, a); }
    Mirror mirror() const override { return hv_mirror(chr_ >> 7); }

    void write_prg(std::uint16_t a, std::uint8_t v, std::uint64_t) override {
        if (address_ & 0x100) {
            chr_ = (chr_ & 0xfc) | (v & 3);
        } else {
            address_ = a & 0x1ff;
            chr_ = v;
        }
    }

private:
    void sync_state(StateArchive& state) override { state.fields(address_, chr_); }

    std::uint16_t address_{};
    std::uint8_t chr_{};
};

class LittleCom final : public CloneableMapper<LittleCom> {
public:
    using CloneableMapper::CloneableMapper;

    void power() override { address_ = 0; }
    void reset() override { power(); }

    std::size_t prg_index(std::uint16_t a) const override {
        if (address_ & 2) return bank_index(address_ >> 2, 0x4000, a);
        return bank_index(address_ >> 3, 0x8000, a);
    }
    Mirror mirror() const override { return hv_mirror(address_ ^ 1); }
    void write_prg(std::uint16_t a, std::uint8_t, std::uint64_t) override {
        if (a >= 0xc000) address_ = a & 0xff;
    }

private:
    void sync_state(StateArchive& state) override { state.field(address_); }

    std::uint8_t address_{};
};

class TenchiMulticart final : public CloneableMapper<TenchiMulticart, Mmc1> {
public:
    using CloneableMapper::CloneableMapper;

    void power() override {
        Mmc1::power();
        outer_ = 0;
    }
    void reset() override { power(); }

    std::size_t prg_index(std::uint16_t a) const override {
        const unsigned bank = outer_ & 0x0f;
        if (outer_ & 0x10) return bank_index(0x10 | prg_bank(a, banks_[2] & 0x0f, 0x0f), 0x4000, a);
        if (outer_ & 0x20) return bank_index(bank >> 1, 0x8000, a);
        return bank_index(bank, 0x4000, a);
    }
    std::size_t chr_index(std::uint16_t a) const override { return a; }
    MemoryMapping chr_mapping(std::uint16_t a, const CartridgeMemory& memory, MemoryOperation op) const override {
        auto mapping = Mapper::chr_mapping(a, memory, op);
        if ((outer_ & 0x80) && mapping.access == MemoryAccess::ReadWrite) mapping.access = MemoryAccess::Read;
        return mapping;
    }
    MemoryMapping cpu_mapping(std::uint16_t a, const CartridgeMemory& memory, MemoryOperation op) const override {
        return Mapper::cpu_mapping(a, memory, op);
    }
    bool ram_enabled() const override { return !(banks_[2] & 0x10); }

    void write_prg(std::uint16_t a, std::uint8_t v, std::uint64_t cycle) override {
        if ((a & 0xef00) == 0x8000) outer_ = a & 0xff;
        Mmc1::write_prg(a, v, cycle);
    }

private:
    void sync_state(StateArchive& state) override {
        Mmc1::sync_state(state);
        state.field(outer_);
    }

    std::uint8_t outer_{};
};

}

std::span<const MapperRegistration> littlecom_multicart_registrations() {
    static constexpr MapperRegistration entries[]{
        {{519, 0}, "UNL-EH8813A", make_mapper<Eh8813a>},
        {{541, 0}, "LittleCom 160-in-1", make_mapper<LittleCom>},
        {{546, 0}, "10-in-1 Tenchi wo Kurau", make_mapper<TenchiMulticart>},
    };
    return entries;
}

}
