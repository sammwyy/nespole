#include "nes/address_latch.hpp"
#include "nes/board.hpp"
#include "nes/mapper_registry.hpp"

namespace nespole::nes {
namespace {

class Mapper228 final : public AddressLatch<Mapper228> {
public:
    using AddressLatch::AddressLatch;

    void power() override { AddressLatch::power(); chr_low_ = 0; }
    void reset() override { power(); }
    Mirror mirror() const override { return hv_mirror(latch_ >> 13); }

    void write_prg(std::uint16_t a, std::uint8_t v, std::uint64_t cycle) override {
        AddressLatch::write_prg(a, v, cycle);
        chr_low_ = v & 3;
    }

    std::size_t prg_index(std::uint16_t a) const override {
        const auto chip = chip_select();
        const auto rom = action52() && chip == 3 ? 2 : chip;
        const auto bank = (rom << 5) | ((latch_ >> 6) & 0x1f);
        if (latch_ & 0x20) return bank_index(bank, 0x4000, a);
        return bank_index(bank >> 1, 0x8000, a);
    }

    MemoryMapping cpu_mapping(std::uint16_t a, const CartridgeMemory& memory, MemoryOperation op) const override {
        if (a >= 0x8000 && action52() && chip_select() == 2) return {};
        return Mapper::cpu_mapping(a, memory, op);
    }

    std::size_t chr_index(std::uint16_t a) const override {
        return bank_index(((latch_ & 0x0f) << 2) | chr_low_, 0x2000, a);
    }

private:
    bool action52() const { return prg_size_ == 0x180000; }
    unsigned chip_select() const { return (latch_ >> 11) & 3; }

    void sync_state(StateArchive& state) override {
        AddressLatch::sync_state(state);
        state.fields(chr_low_);
    }

    std::uint8_t chr_low_{};
};

}

std::span<const MapperRegistration> active_enterprises_registrations() {
    static constexpr MapperRegistration entries[]{
        {{228, 0}, "Active Enterprises Action 52 / Cheetahmen II", make_mapper<Mapper228>},
    };
    return entries;
}

}
