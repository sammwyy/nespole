#include "nes/uxrom.hpp"
#include "nes/mapper_registry.hpp"
#include "nes/state_archive.hpp"

namespace nespole::nes {
namespace {

class Yy850437c final : public CloneableMapper<Yy850437c, DiscreteMapper> {
public:
    using CloneableMapper::CloneableMapper;

    void power() override { outer_ = inner_ = 0; }
    void reset() override { if (submapper_ != 3) power(); }
    bool bus_conflicts() const override { return false; }
    bool ram_enabled() const override { return false; }
    Mirror mirror() const override {
        constexpr unsigned masks[]{0x60, 0x40, 0x20, 0x20};
        return (outer_ & masks[submapper_]) ? Mirror::Vertical : Mirror::Horizontal;
    }
    std::size_t prg_index(std::uint16_t a) const override {
        return bank_index(((outer_ & 7) << 3) | (a < 0xc000 ? inner_ : 7), 0x4000, a);
    }
    void write_prg(std::uint16_t a, std::uint8_t value, std::uint64_t) override {
        const bool outer = submapper_ == 3 ? a < 0xc000 : (a & 0xe000) == 0xa000;
        if (outer) outer_ = value;
        else inner_ = value & 7;
    }

private:
    void sync_state(StateArchive& state) override {
        state.fields(outer_, inner_);
        state.valid &= inner_ < 8;
    }

    std::uint8_t outer_{}, inner_{};
};

class Bmc631601 final : public CloneableMapper<Bmc631601> {
public:
    using CloneableMapper::CloneableMapper;

    void power() override { inner_ = outer_ = 0; }
    void reset() override { power(); }
    bool ram_enabled() const override { return false; }
    bool accepts_memory_layout(const RomHeader& header) const override {
        return header.prg_rom_size >= 0x4000 && header.prg_rom_size % 0x4000 == 0;
    }
    Mirror mirror() const override { return hv_mirror(outer_ >> 4); }

    std::size_t prg_index(std::uint16_t a) const override {
        const auto bank = ((outer_ & 0x0f) << 3) | (a < 0xc000 ? inner_ : 7);
        return bank_index(bank, 0x4000, a);
    }

    void write_memory_register(std::uint16_t a, std::uint8_t value, std::uint64_t cycle,
                               CartridgeMemory& memory) override {
        if ((a & 0xc100) == 0x4100) outer_ = value & 0x1f;
        else Mapper::write_memory_register(a, value, cycle, memory);
    }
    void write_prg(std::uint16_t, std::uint8_t value, std::uint64_t) override { inner_ = value & 7; }

private:
    void sync_state(StateArchive& state) override {
        state.fields(inner_, outer_);
        state.valid &= inner_ < 8 && outer_ < 0x20;
    }

    std::uint8_t inner_{}, outer_{};
};

}

std::span<const MapperRegistration> uxrom_registrations() {
    static constexpr MapperRegistration entries[]{
        {{2, 0}, "UxROM", make_mapper<Uxrom>},
        {{2, 1}, "UxROM (no bus conflicts)", make_mapper<Uxrom>},
        {{2, 2}, "UxROM (bus conflicts)", make_mapper<Uxrom>},
        {{94, 0}, "UN1ROM", make_mapper<Uxrom>},
        {{180, 0}, "Nichibutsu UNROM", make_mapper<Uxrom>},
        {{294, 0}, "63-1601", make_mapper<Bmc631601>},
        {{396, 0}, "YY850437C / GN-51", make_mapper<Yy850437c>},
        {{396, 1}, "YY850437C", make_mapper<Yy850437c>},
        {{396, 2}, "Realtec GN-51", make_mapper<Yy850437c>},
        {{396, 3}, "Realtec 8030", make_mapper<Yy850437c>},
    };
    return entries;
}

std::size_t Uxrom::prg_index(std::uint16_t a) const {
    if (fixed_first_bank_) return bank_index(a < 0xc000 ? 0 : bank_, 0x4000, a);
    return bank_index(a < 0xc000 ? bank_ : prg_size_ / 0x4000 - 1, 0x4000, a);
}

void Uxrom::sync_state(StateArchive& state) { state.field(bank_); }

}
