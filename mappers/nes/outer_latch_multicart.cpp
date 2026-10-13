#include "nes/board.hpp"
#include "nes/mapper_registry.hpp"
#include "nes/state_archive.hpp"

namespace nespole::nes {
namespace {

class Mapper226 final : public CloneableMapper<Mapper226> {
public:
    using CloneableMapper::CloneableMapper;

    void power() override { even_ = odd_ = 0; }
    void reset() override { power(); }
    bool ram_enabled() const override { return false; }
    Mirror mirror() const override { return hv_mirror((even_ >> 6) ^ 1); }

    std::size_t prg_index(std::uint16_t a) const override {
        const unsigned chip = chip_select();
        const unsigned base = three_chips() && chip >= 2 ? chip - 1 : chip;
        const unsigned bank = (base << 5) | (even_ & 0x1f);
        if (even_ & 0x20) return bank_index(bank, 0x4000, a);
        return bank_index(bank >> 1, 0x8000, a);
    }

    MemoryMapping cpu_mapping(std::uint16_t a, const CartridgeMemory& memory, MemoryOperation op) const override {
        if (a >= 0x8000 && three_chips() && chip_select() == 1) return {};
        return Mapper::cpu_mapping(a, memory, op);
    }

    MemoryMapping chr_mapping(std::uint16_t a, const CartridgeMemory& memory, MemoryOperation op) const override {
        auto mapping = Mapper::chr_mapping(a, memory, op);
        if (odd_ & 2) mapping.access = MemoryAccess::Read;
        return mapping;
    }

    void write_prg(std::uint16_t a, std::uint8_t v, std::uint64_t) override {
        (a & 1 ? odd_ : even_) = v;
    }

private:
    unsigned chip_select() const { return (even_ >> 7) | ((odd_ & 1) << 1); }
    bool three_chips() const { return prg_size_ == 0x180000; }
    void sync_state(StateArchive& state) override { state.fields(even_, odd_); }

    std::uint8_t even_{}, odd_{};
};

class Mapper227 final : public CloneableMapper<Mapper227> {
public:
    explicit Mapper227(const RomHeader& header)
        : CloneableMapper(header),
          protect_chr_(submapper_ != 0 || !header.battery) {}

    void power() override { latch_ = 0; }
    void reset() override { power(); }
    unsigned dip_count() const override { return submapper_ == 1 ? 4 : 0; }
    Mirror mirror() const override { return hv_mirror(latch_ >> 1); }

    std::size_t prg_index(std::uint16_t a) const override {
        const unsigned outer = ((latch_ >> 2) & 0x18) | ((latch_ >> 3) & 0x20);
        const unsigned inner = (latch_ >> 2) & 7;
        const bool upper = a & 0x4000;
        unsigned bank = outer | inner;
        if (nrom() && (latch_ & 1)) bank = (bank & ~1u) | upper;
        else if (!nrom() && upper)
            bank = latch_ & 0x200 ? outer | 7 : outer & (submapper_ == 2 ? 0x20 : 0x38);
        else if (!nrom() && (latch_ & 1)) bank &= ~1u;
        if (dip_count() && (latch_ & 0x400)) a = (a & 0xfff0) | dip_value();
        return bank_index(bank, 0x4000, a);
    }

    MemoryMapping chr_mapping(std::uint16_t a, const CartridgeMemory& memory, MemoryOperation op) const override {
        auto mapping = Mapper::chr_mapping(a, memory, op);
        if (protect_chr_ && nrom()) mapping.access = MemoryAccess::Read;
        return mapping;
    }

    void write_prg(std::uint16_t a, std::uint8_t, std::uint64_t) override { latch_ = a & 0x7ff; }

private:
    bool nrom() const { return latch_ & 0x80; }
    void sync_state(StateArchive& state) override { state.field(latch_); }

    bool protect_chr_;
    std::uint16_t latch_{};
};

class Mapper237 final : public CloneableMapper<Mapper237> {
public:
    using CloneableMapper::CloneableMapper;

    void power() override { address_ = data_ = 0; }
    void reset() override { power(); }
    bool ram_enabled() const override { return false; }
    Mirror mirror() const override { return hv_mirror((data_ >> 5) ^ 1); }

    std::size_t prg_index(std::uint16_t a) const override {
        const unsigned outer = (data_ & 0x18) | ((address_ & 4) << 3);
        const bool upper = a & 0x4000;
        const bool nrom = data_ & 0x80;
        unsigned inner = data_ & 7;
        if (!nrom && upper) inner = 7;
        else if (data_ & 0x40) inner = (inner & ~1u) | (nrom && upper);
        if (address_ & 1) a |= 2;
        return bank_index(outer | inner, 0x4000, a);
    }

    void write_prg(std::uint16_t a, std::uint8_t v, std::uint64_t) override {
        if (address_ & 2) data_ = (data_ & 0xf8) | (v & 7);
        else {
            address_ = a & 7;
            data_ = v;
        }
    }

private:
    void sync_state(StateArchive& state) override { state.fields(address_, data_); }

    std::uint8_t address_{}, data_{};
};

class Mapper255 final : public CloneableMapper<Mapper255> {
public:
    using CloneableMapper::CloneableMapper;

    void power() override { latch_ = 0; }
    bool ram_enabled() const override { return false; }
    Mirror mirror() const override { return hv_mirror(latch_ >> 13); }

    std::size_t prg_index(std::uint16_t a) const override {
        const unsigned bank = ((latch_ >> 6) & 0x3f) | outer();
        if (latch_ & 0x1000) return bank_index(bank, 0x4000, a);
        return bank_index(bank >> 1, 0x8000, a);
    }

    std::size_t chr_index(std::uint16_t a) const override {
        return bank_index((latch_ & 0x3f) | outer(), 0x2000, a);
    }

    void write_prg(std::uint16_t a, std::uint8_t, std::uint64_t) override { latch_ = a & 0x7fff; }

private:
    unsigned outer() const { return (latch_ >> 8) & 0x40; }
    void sync_state(StateArchive& state) override { state.field(latch_); }

    std::uint16_t latch_{};
};

class Mapper261 final : public CloneableMapper<Mapper261> {
public:
    using CloneableMapper::CloneableMapper;

    void power() override { latch_ = 0; }
    void reset() override { power(); }
    bool ram_enabled() const override { return false; }
    Mirror mirror() const override { return hv_mirror(latch_ >> 4); }

    std::size_t prg_index(std::uint16_t a) const override {
        const unsigned pair = latch_ >> 7;
        if (latch_ & 0x40) return bank_index(pair, 0x8000, a);
        return bank_index((pair << 1) | ((latch_ >> 5) & 1), 0x4000, a);
    }

    std::size_t chr_index(std::uint16_t a) const override {
        return bank_index(latch_ & 15, 0x2000, a);
    }

    void write_prg(std::uint16_t a, std::uint8_t, std::uint64_t) override { latch_ = a & 0x3ff; }

private:
    void sync_state(StateArchive& state) override { state.field(latch_); }

    std::uint16_t latch_{};
};

class Mapper265 final : public CloneableMapper<Mapper265> {
public:
    using CloneableMapper::CloneableMapper;

    void power() override { address_ = inner_ = 0; }
    void reset() override { power(); }
    bool ram_enabled() const override { return false; }
    Mirror mirror() const override { return hv_mirror(address_ >> 1); }

    std::size_t prg_index(std::uint16_t a) const override {
        const unsigned outer = ((address_ >> 3) & 0x60) | ((address_ >> 2) & 0x18);
        const bool upper = a & 0x4000;
        unsigned inner = inner_;
        if (upper && !(address_ & 0x80)) inner = 7;
        else if (address_ & 1) inner = (inner & ~1u) | upper;
        return bank_index(outer | inner, 0x4000, a);
    }

    void write_prg(std::uint16_t a, std::uint8_t v, std::uint64_t) override {
        if (!(address_ & 0x2000)) address_ = a & 0x23e3;
        inner_ = v & 7;
    }

private:
    void sync_state(StateArchive& state) override {
        state.fields(address_, inner_);
        state.valid &= inner_ < 8;
    }

    std::uint16_t address_{};
    std::uint8_t inner_{};
};

class Mapper350 final : public CloneableMapper<Mapper350> {
public:
    using CloneableMapper::CloneableMapper;
    void power() override { outer_ = inner_ = 0; }
    void reset() override { power(); }
    bool ram_enabled() const override { return false; }
    void write_prg(std::uint16_t a, std::uint8_t value, std::uint64_t) override {
        if (a & 0x4000) inner_ = value & 7;
        else outer_ = value & 0xf8;
    }
    Mirror mirror() const override { return hv_mirror(outer_ >> 7); }
    std::size_t prg_index(std::uint16_t a) const override {
        const bool upper = a & 0x4000;
        auto inner = inner_;
        if (unrom() && upper) inner = 7;
        else if (!unrom() && (outer_ & 0x20)) inner = (inner & 6) | upper;
        constexpr std::size_t chip_size = 0x80000;
        const auto offset = bank_index((outer_ & 0x18) | inner, 0x4000, a);
        if (unrom() && (outer_ & 0x20) && prg_size_ > chip_size)
            return chip_size + offset % (prg_size_ - chip_size);
        return offset;
    }
    MemoryMapping cpu_mapping(std::uint16_t a, const CartridgeMemory& memory, MemoryOperation op) const override {
        if (a >= 0x6000 && a < 0x8000)
            return {MemoryRegion::PrgRom, bank_index(1, 0x2000, a) % prg_size_};
        return Mapper::cpu_mapping(a, memory, op);
    }
    MemoryMapping chr_mapping(std::uint16_t a, const CartridgeMemory& memory, MemoryOperation op) const override {
        auto mapping = Mapper::chr_mapping(a, memory, op);
        if (!unrom()) mapping.access = MemoryAccess::Read;
        return mapping;
    }

private:
    bool unrom() const { return outer_ & 0x40; }
    void sync_state(StateArchive& state) override {
        state.fields(outer_, inner_);
        state.valid &= !(outer_ & 7) && inner_ <= 7;
    }
    std::uint8_t outer_{}, inner_{};
};

class Mapper379 final : public CloneableMapper<Mapper379> {
public:
    using CloneableMapper::CloneableMapper;
    void power() override { latch_ = 0; }
    void reset() override { power(); }
    bool ram_enabled() const override { return false; }
    void write_prg(std::uint16_t, std::uint8_t value, std::uint64_t) override { latch_ = value & 0x0f; }
    std::size_t prg_index(std::uint16_t a) const override { return bank_index(latch_ & 3, 0x8000, a); }
    std::size_t chr_index(std::uint16_t a) const override { return bank_index(latch_ >> 2, 0x2000, a); }

private:
    void sync_state(StateArchive& state) override {
        state.fields(latch_);
        state.valid &= latch_ <= 0x0f;
    }
    std::uint8_t latch_{};
};

}

std::span<const MapperRegistration> outer_latch_multicart_registrations() {
    static constexpr MapperRegistration entries[]{
        {{226, 0}, "42/63/76-in-1 multicart", make_mapper<Mapper226>},
        {{227, 0}, "810449-C-A1 / FW-01", make_mapper<Mapper227>},
        {{227, 1}, "810449-C-A1 with solder pads", make_mapper<Mapper227>},
        {{227, 2}, "810449-C-A1 with fixed outer bank", make_mapper<Mapper227>},
        {{237, 0}, "Teletubbies 420-in-1", make_mapper<Mapper237>},
        {{255, 0}, "110-in-1 multicart", make_mapper<Mapper255>},
        {{261, 0}, "810544-C-A1 / NTDEC 2746", make_mapper<Mapper261>},
        {{265, 0}, "T-262", make_mapper<Mapper265>},
        {{350, 0}, "BMC-891227", make_mapper<Mapper350>},
        {{379, 0}, "35BH-1", make_mapper<Mapper379>},
    };
    return entries;
}

}
