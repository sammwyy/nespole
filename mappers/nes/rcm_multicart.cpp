#include "nes/board.hpp"
#include "nes/mapper_registry.hpp"
#include "nes/state_archive.hpp"

#include <bit>

namespace nespole::nes {
namespace {

class CartridgeStory final : public CloneableMapper<CartridgeStory> {
public:
    using CloneableMapper::CloneableMapper;

    void power() override {
        inner_ = outer_ = 0;
        main_chip_ = false;
    }
    void reset() override { power(); }

    std::size_t prg_index(std::uint16_t a) const override {
        constexpr std::size_t main_size = 0x200000;
        const unsigned inner = inner_ & 0x0f;
        if (a >= 0xc000) return bank_index(outer_ & 0x7f, 0x4000, a);
        if (!main_chip_) {
            const auto offset = bank_index(inner, 0x4000, a);
            return prg_size_ > main_size ? main_size + offset % (prg_size_ - main_size) : offset;
        }
        return bank_index((outer_ & 0x70) | inner, 0x4000, a);
    }
    Mirror mirror() const override { return hv_mirror(inner_ >> 4); }
    void write_prg(std::uint16_t a, std::uint8_t v, std::uint64_t) override {
        if (a < 0xa000) {
            inner_ = v;
        } else {
            outer_ = v;
            main_chip_ = a & 0x4000;
        }
    }

private:
    void sync_state(StateArchive& state) override { state.fields(inner_, outer_, main_chip_); }

    std::uint8_t inner_{}, outer_{};
    bool main_chip_{};
};

class BlockFamily final : public CloneableMapper<BlockFamily> {
public:
    explicit BlockFamily(const RomHeader& header) : CloneableMapper(header) {
        const auto banks = prg_size_ / 0x2000;
        if (banks > 2 && std::has_single_bit(banks - 1)) extra_banks_ = 1;
        else if (banks > 4 && std::has_single_bit(banks - 2)) extra_banks_ = 2;
    }

    void power() override { bank_ = 0; }
    MemoryMapping cpu_mapping(std::uint16_t a, const CartridgeMemory&, MemoryOperation) const override {
        if (a < 0x6000) return {};
        const auto main_size = prg_size_ - extra_banks_ * 0x2000;
        const auto offset = a >= 0x8000 ? bank_index(bank_, 0x8000, a) % main_size :
                            extra_banks_ ? main_size + (a & 0x1fff) :
                            bank_index(31, 0x2000, a) % main_size;
        return {MemoryRegion::PrgRom, offset, MemoryAccess::Read};
    }
    void write_prg(std::uint16_t, std::uint8_t v, std::uint64_t) override { bank_ = v; }

private:
    void sync_state(StateArchive& state) override { state.field(bank_); }

    unsigned extra_banks_{};
    std::uint8_t bank_{};
};

class A65As final : public CloneableMapper<A65As> {
public:
    using CloneableMapper::CloneableMapper;

    void power() override { latch_ = 0; }
    void reset() override { power(); }
    std::size_t prg_index(std::uint16_t a) const override {
        const unsigned outer = submapper_ == 1 ? (latch_ >> 1) & 0x18 : latch_ & 0x18;
        const unsigned inner = latch_ & 7;
        if (latch_ & 0x40) return bank_index((outer | inner) >> 1, 0x8000, a);
        return bank_index(outer | (a >= 0xc000 ? 7 : inner), 0x4000, a);
    }
    Mirror mirror() const override {
        if (latch_ & 0x80) return latch_ & 0x20 ? Mirror::Upper : Mirror::Lower;
        return hv_mirror(latch_ >> (submapper_ == 1 ? 3 : 5));
    }
    void write_prg(std::uint16_t, std::uint8_t v, std::uint64_t) override { latch_ = v; }

private:
    void sync_state(StateArchive& state) override { state.field(latch_); }

    std::uint8_t latch_{};
};

class Gkcx1 final : public CloneableMapper<Gkcx1> {
public:
    using CloneableMapper::CloneableMapper;

    void power() override { latch_ = 0; }
    std::size_t prg_index(std::uint16_t a) const override { return bank_index((latch_ >> 3) & 3, 0x8000, a); }
    std::size_t chr_index(std::uint16_t a) const override { return bank_index(latch_ & 7, 0x2000, a); }
    Mirror mirror() const override { return hv_mirror(latch_ >> 5); }
    void write_prg(std::uint16_t a, std::uint8_t, std::uint64_t) override { latch_ = a & 0x3f; }

private:
    void sync_state(StateArchive& state) override { state.field(latch_); }

    std::uint8_t latch_{};
};

class Bmc60311c final : public CloneableMapper<Bmc60311c> {
public:
    using CloneableMapper::CloneableMapper;

    void power() override { mode_ = outer_ = inner_ = 0; }
    void reset() override { power(); }
    unsigned dip_count() const override { return 2; }

    std::size_t prg_index(std::uint16_t a) const override {
        const unsigned half = a >= 0xc000;
        unsigned inner;
        switch (mode_ & 3) {
        case 0: inner = outer_ & 7; break;
        case 1: inner = (outer_ & 6) | half; break;
        case 2: inner = half ? 7 : inner_; break;
        default: inner = 7; break;
        }
        return bank_index((outer_ & 0x78) | inner, 0x4000, a);
    }
    Mirror mirror() const override { return hv_mirror(mode_ >> 3); }
    MemoryMapping cpu_mapping(std::uint16_t a, const CartridgeMemory& memory, MemoryOperation op) const override {
        return a >= 0x8000 ? Mapper::cpu_mapping(a, memory, op) : MemoryMapping{};
    }
    MemoryMapping chr_mapping(std::uint16_t a, const CartridgeMemory& memory, MemoryOperation op) const override {
        if ((mode_ & 4) && op == MemoryOperation::Write) return {};
        return Mapper::chr_mapping(a, memory, op);
    }
    CpuBusValue cpu_peek(std::uint16_t a, CpuBusValue mapped) const override {
        return (a & 0xe000) == 0x6000 ? CpuBusValue{static_cast<std::uint8_t>(dip_value()), 0x03} : mapped;
    }
    void write_memory_register(std::uint16_t a, std::uint8_t v, std::uint64_t, CartridgeMemory&) override {
        switch (a & 0xe001) {
        case 0x6000: mode_ = v; break;
        case 0x6001: outer_ = v; break;
        default: if (a >= 0x8000) inner_ = v & 7; break;
        }
    }

private:
    void sync_state(StateArchive& state) override { state.fields(mode_, outer_, inner_); }

    std::uint8_t mode_{}, outer_{}, inner_{};
};

class NewStar final : public CloneableMapper<NewStar> {
public:
    using CloneableMapper::CloneableMapper;

    void power() override { first_ = second_ = 0; }
    std::size_t prg_index(std::uint16_t a) const override {
        const unsigned mode = ((first_ >> 2) & 2) | ((second_ >> 6) & 1);
        const unsigned outer = ((second_ & 1) << 5) | ((second_ & 0x30) >> 1);
        const unsigned inner = first_ & 7;
        if (mode == 3) return bank_index((outer | inner) >> 1, 0x8000, a);
        const unsigned bank = mode == 2 ? inner : a >= 0xc000 ? 7 : inner & (mode == 1 ? 6 : 7);
        return bank_index(outer | bank, 0x4000, a);
    }
    Mirror mirror() const override { return hv_mirror(second_ >> 7); }
    void write_prg(std::uint16_t a, std::uint8_t v, std::uint64_t) override {
        if (!(a & 0x2000)) first_ = v;
        if (!(a & 0x4000)) second_ = v;
    }

private:
    void sync_state(StateArchive& state) override { state.fields(first_, second_); }

    std::uint8_t first_{}, second_{};
};

}

std::span<const MapperRegistration> rcm_multicart_registrations() {
    static constexpr MapperRegistration entries[]{
        {{274, 0}, "RCM Cartridge Story", make_mapper<CartridgeStory>},
        {{283, 0}, "Block Family GS-2004/GS-2013", make_mapper<BlockFamily>},
        {{285, 0}, "A65AS", make_mapper<A65As>},
        {{285, 1}, "JY-066", make_mapper<A65As>},
        {{288, 0}, "GKCX1", make_mapper<Gkcx1>},
        {{289, 0}, "BMC-60311C", make_mapper<Bmc60311c>},
        {{293, 0}, "NewStar 12-in-1/76-in-1", make_mapper<NewStar>},
    };
    return entries;
}

}
