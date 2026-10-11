#include "nes/board.hpp"
#include "nes/mapper_registry.hpp"
#include "nes/state_archive.hpp"

namespace nespole::nes {
namespace {

class ContraMulticart final : public CloneableMapper<ContraMulticart> {
public:
    explicit ContraMulticart(const RomHeader& header)
        : CloneableMapper(header), hack_compat_(header.format != RomFormat::Nes2 ||
                                               header.prg_ram_size || header.prg_nvram_size) {}

    void power() override { mode_ = data_ = 0; }
    void reset() override { power(); }
    bool legacy_work_ram() const override { return true; }

    std::size_t prg_index(std::uint16_t a) const override {
        const unsigned bank = data_ & 0x3f;
        const bool upper = a & 0x4000;
        switch (mode_) {
        case 0: return bank_index((bank & ~1u) | upper, 0x4000, a);
        case 1: return bank_index(upper ? bank | 7 : bank, 0x4000, a);
        case 2: return bank_index(bank * 2 + (data_ >> 7), 0x2000, a);
        default: return bank_index(bank, 0x4000, a);
        }
    }

    Mirror mirror() const override { return hv_mirror(data_ >> 6); }
    MemoryMapping chr_mapping(std::uint16_t a, const CartridgeMemory& memory, MemoryOperation op) const override {
        auto mapping = Mapper::chr_mapping(a, memory, op);
        if (!hack_compat_ && (mode_ == 0 || mode_ == 3)) mapping.access = MemoryAccess::Read;
        return mapping;
    }
    void write_prg(std::uint16_t a, std::uint8_t v, std::uint64_t) override {
        mode_ = a & 3;
        data_ = v;
    }

private:
    void sync_state(StateArchive& state) override {
        state.fields(mode_, data_);
        state.valid &= mode_ < 4;
    }

    bool hack_compat_;
    std::uint8_t mode_{}, data_{};
};

class NovelDiamond final : public CloneableMapper<NovelDiamond> {
public:
    using CloneableMapper::CloneableMapper;

    void power() override { bank_ = 0; }
    std::size_t prg_index(std::uint16_t a) const override { return bank_index(bank_ & 3, 0x8000, a); }
    std::size_t chr_index(std::uint16_t a) const override { return bank_index(bank_, 0x2000, a); }
    void write_prg(std::uint16_t a, std::uint8_t, std::uint64_t) override { bank_ = a & 7; }

private:
    void sync_state(StateArchive& state) override {
        state.field(bank_);
        state.valid &= bank_ < 8;
    }

    std::uint8_t bank_{};
};

class Mapper58 final : public CloneableMapper<Mapper58> {
public:
    using CloneableMapper::CloneableMapper;

    void power() override { latch_ = 0; }
    void reset() override { power(); }

    std::size_t prg_index(std::uint16_t a) const override {
        unsigned bank = latch_ & 7;
        if (!(latch_ & 0x40)) bank = (bank & ~1u) | ((a >> 14) & 1);
        return bank_index(bank, 0x4000, a);
    }
    std::size_t chr_index(std::uint16_t a) const override { return bank_index((latch_ >> 3) & 7, 0x2000, a); }
    Mirror mirror() const override { return hv_mirror(latch_ >> 7); }
    void write_prg(std::uint16_t a, std::uint8_t, std::uint64_t) override { latch_ = a & 0xff; }

private:
    void sync_state(StateArchive& state) override { state.field(latch_); }

    std::uint8_t latch_{};
};

class SuperHik final : public CloneableMapper<SuperHik> {
public:
    using CloneableMapper::CloneableMapper;

    void power() override { outer_ = inner_ = 0; }
    void reset() override { power(); }

    std::size_t prg_index(std::uint16_t a) const override {
        return bank_index((outer_ >> 2) | (a < 0xc000 ? inner_ : 7), 0x4000, a);
    }
    Mirror mirror() const override { return hv_mirror(outer_ >> 1); }
    void write_prg(std::uint16_t a, std::uint8_t v, std::uint64_t) override {
        if (outer_ < 0xf000) outer_ = a;
        inner_ = v & 7;
    }

private:
    void sync_state(StateArchive& state) override {
        state.fields(outer_, inner_);
        state.valid &= (outer_ == 0 || outer_ >= 0x8000) && inner_ < 8;
    }

    std::uint16_t outer_{};
    std::uint8_t inner_{};
};

class Mapper200 final : public CloneableMapper<Mapper200> {
public:
    using CloneableMapper::CloneableMapper;

    void power() override { latch_ = 0; }
    unsigned dip_count() const override { return 16; }

    std::size_t prg_index(std::uint16_t a) const override { return bank_index(bank(), 0x4000, a); }
    std::size_t chr_index(std::uint16_t a) const override { return bank_index(bank(), 0x2000, a); }
    Mirror mirror() const override { return hv_mirror(bank() >> (submapper_ == 1 ? 2 : 3)); }
    void write_prg(std::uint16_t a, std::uint8_t, std::uint64_t) override { latch_ = a; }

    CpuBusValue cpu_peek(std::uint16_t a, CpuBusValue mapped) const override {
        if (a < 0x8000 || bank_index(latch_ & 0x0f, 0x4000, 0) < prg_size_) return mapped;
        switch (latch_ & 0xff0f) {
        case 0xf004: return {static_cast<std::uint8_t>(dip_value()), 0xff};
        case 0xf008: return {static_cast<std::uint8_t>(dip_value() >> 8), 0xff};
        default: return mapped;
        }
    }

private:
    unsigned bank() const { return latch_ & (submapper_ == 1 ? 7 : 15); }
    void sync_state(StateArchive& state) override {
        state.field(latch_);
        state.valid &= latch_ == 0 || latch_ >= 0x8000;
    }

    std::uint16_t latch_{};
};

class Bmc830928c final : public CloneableMapper<Bmc830928c> {
public:
    using CloneableMapper::CloneableMapper;

    void power() override { outer_ = inner_ = 0; }
    void reset() override { outer_ = 0; }
    bool bus_conflicts() const override { return true; }
    Mirror mirror() const override { return hv_mirror(outer_ >> 4); }

    std::size_t prg_index(std::uint16_t a) const override {
        const auto outer_bank = outer_ & 7;
        if (outer_ & 8) return bank_index((outer_bank << 2) | (inner_ & 3), 0x8000, a);
        return bank_index((outer_bank << 3) | (a < 0xc000 ? inner_ : 7), 0x4000, a);
    }
    void write_prg(std::uint16_t a, std::uint8_t v, std::uint64_t) override {
        if (!(outer_ & 0x20)) outer_ = a & 0x3f;
        inner_ = v & 7;
    }

private:
    void sync_state(StateArchive& state) override {
        state.fields(outer_, inner_);
        state.valid &= outer_ < 0x40 && inner_ < 8;
    }

    std::uint8_t outer_{}, inner_{};
};

}

std::span<const MapperRegistration> discrete_multicart_registrations() {
    static constexpr MapperRegistration entries[]{
        {{15, 0}, "K-1029 / K-1030P", make_mapper<ContraMulticart>},
        {{54, 0}, "Novel Diamond", make_mapper<NovelDiamond>},
        {{58, 0}, "NROM / CNROM multicart", make_mapper<Mapper58>},
        {{128, 0}, "Super HiK 4-in-1", make_mapper<SuperHik>},
        {{200, 0}, "NROM-128 multicart (A3 mirroring)", make_mapper<Mapper200>},
        {{200, 1}, "NROM-128 multicart (A2 mirroring)", make_mapper<Mapper200>},
        {{382, 0}, "830928C", make_mapper<Bmc830928c>},
    };
    return entries;
}

}
