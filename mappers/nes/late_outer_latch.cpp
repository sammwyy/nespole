#include "nes/board.hpp"
#include "nes/mapper_registry.hpp"
#include "nes/state_archive.hpp"

namespace nespole::nes {
namespace {

unsigned address_bank(std::uint16_t address) {
    return ((address >> 3) & 0x20) | ((address >> 2) & 0x1f);
}

class Mapper449 final : public CloneableMapper<Mapper449> {
public:
    explicit Mapper449(const RomHeader& header) : CloneableMapper(header) {
        if (!header.chr_rom_size) chr_ram_size_ = std::max<std::size_t>(chr_ram_size_, 0x8000);
    }
    void power() override { address_ = chr_ = 0; }
    void reset() override { power(); }
    unsigned dip_count() const override { return 4; }
    Mirror mirror() const override { return hv_mirror(address_ >> 1); }
    std::size_t prg_index(std::uint16_t a) const override {
        unsigned bank = address_bank(address_);
        if (!(address_ & 0x80)) {
            if (a & 0x4000) bank |= 7;
        } else if (address_ & 1) {
            bank = (bank & ~1u) | ((a >> 14) & 1);
        }
        if (address_ & 0x200) a = (a & 0xfff0) | dip_value();
        return bank_index(bank, 0x4000, a);
    }
    std::size_t chr_index(std::uint16_t a) const override { return bank_index(chr_, 0x2000, a); }
    void write_prg(std::uint16_t a, std::uint8_t v, std::uint64_t) override {
        address_ = a & 0x3ff;
        chr_ = v & 3;
    }

private:
    void sync_state(StateArchive& state) override {
        state.fields(address_, chr_);
        state.valid &= address_ < 0x400 && chr_ < 4;
    }
    std::uint16_t address_{};
    std::uint8_t chr_{};
};

class Mapper454 final : public CloneableMapper<Mapper454> {
public:
    using CloneableMapper::CloneableMapper;
    void power() override { address_ = inner_ = 0; }
    void reset() override { power(); }
    Mirror mirror() const override { return hv_mirror(address_ >> 1); }
    std::size_t prg_index(std::uint16_t a) const override {
        const auto upper = (a >> 14) & 1u;
        const auto bank = address_bank(address_);
        const auto nrom256 = address_ & 1u;
        if (address_ & 0x100) {
            const auto inner = upper ? 7u : inner_ & ~nrom256;
            return bank_index((bank & 0x38) | inner, 0x4000, a);
        }
        if (upper && !(address_ & 0x80)) return bank_index(0, 0x4000, a);
        return bank_index((bank & ~nrom256) | (upper & nrom256), 0x4000, a);
    }
    MemoryMapping chr_mapping(std::uint16_t a, const CartridgeMemory& memory, MemoryOperation op) const override {
        auto mapping = Mapper::chr_mapping(a, memory, op);
        if ((address_ & 0x80) && mapping.access == MemoryAccess::ReadWrite) mapping.access = MemoryAccess::Read;
        return mapping;
    }
    void write_prg(std::uint16_t a, std::uint8_t v, std::uint64_t) override {
        if (!(address_ & 0x100)) address_ = a & 0x1ff;
        inner_ = v & 7;
    }

private:
    void sync_state(StateArchive& state) override {
        state.fields(address_, inner_);
        state.valid &= address_ < 0x200 && inner_ < 8;
    }
    std::uint16_t address_{};
    std::uint8_t inner_{};
};

class Mapper462 final : public CloneableMapper<Mapper462> {
public:
    using CloneableMapper::CloneableMapper;
    void power() override { outer_ = inner_ = 0; }
    void reset() override { power(); }
    bool ram_enabled() const override { return false; }
    Mirror mirror() const override {
        if (outer_ & 0x40) return (inner_ & 0x10) ? Mirror::Upper : Mirror::Lower;
        return (outer_ & 0x10) ? Mirror::Vertical : Mirror::Horizontal;
    }
    std::size_t prg_index(std::uint16_t a) const override {
        if (outer_ & 0x40) return bank_index(((outer_ >> 3) & 0x18) | (inner_ & 7), 0x8000, a);
        return bank_index(((outer_ >> 2) & 0x38) | ((a & 0x4000) ? 7 : (inner_ & 7)), 0x4000, a);
    }
    void write_prg(std::uint16_t a, std::uint8_t v, std::uint64_t) override {
        if ((a & 0xe000) == 0xa000) outer_ = v;
        else inner_ = v;
    }

private:
    void sync_state(StateArchive& state) override { state.fields(outer_, inner_); }
    std::uint8_t outer_{}, inner_{};
};

class Mapper463 final : public CloneableMapper<Mapper463> {
public:
    using CloneableMapper::CloneableMapper;
    void power() override { control_ = prg_ = chr_ = 0; }
    void reset() override { power(); }
    bool ram_enabled() const override { return false; }
    unsigned dip_count() const override { return 3; }
    Mirror mirror() const override { return hv_mirror(control_); }
    std::size_t prg_index(std::uint16_t a) const override {
        return control_ & 4 ? bank_index(prg_, 0x4000, a) : bank_index(prg_ >> 1, 0x8000, a);
    }
    std::size_t chr_index(std::uint16_t a) const override { return bank_index(chr_, 0x2000, a); }
    void write_memory_register(std::uint16_t a, std::uint8_t v, std::uint64_t, CartridgeMemory&) override {
        if ((a & 0xf000) != 0x5000 || !(a & (0x10u << dip_value()))) return;
        switch (a & 3) {
        case 0: control_ = v; break;
        case 1: prg_ = v; break;
        case 2: chr_ = v; break;
        }
    }

private:
    void sync_state(StateArchive& state) override { state.fields(control_, prg_, chr_); }
    std::uint8_t control_{}, prg_{}, chr_{};
};

}

std::span<const MapperRegistration> late_outer_latch_registrations() {
    static constexpr MapperRegistration entries[]{
        {{449, 0}, "Super Games King", make_mapper<Mapper449>},
        {{454, 0}, "110-in-1", make_mapper<Mapper454>},
        {{462, 0}, "BMC-971107-00G", make_mapper<Mapper462>},
        {{463, 0}, "YH810X1", make_mapper<Mapper463>},
    };
    return entries;
}

}
