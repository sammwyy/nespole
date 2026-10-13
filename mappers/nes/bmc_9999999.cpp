#include "nes/address_latch.hpp"
#include "nes/board.hpp"
#include "nes/mapper_registry.hpp"

namespace nespole::nes {
namespace {

class Bmc9999999 final : public AddressLatch<Bmc9999999> {
public:
    using AddressLatch::AddressLatch;

    void power() override {
        AddressLatch::power();
        chr_ = 0;
    }
    unsigned dip_count() const override { return 4; }
    bool bus_conflicts() const override { return true; }
    Mirror mirror() const override { return hv_mirror(latch_); }

    void write_prg(std::uint16_t a, std::uint8_t value, std::uint64_t cycle) override {
        AddressLatch::write_prg(a, value, cycle);
        chr_ = value & 3;
    }
    std::size_t prg_index(std::uint16_t a) const override {
        const unsigned bank = (latch_ >> 1) & 3;
        const unsigned mapped = latch_ & 0x2000 ? (bank & 2) | ((a >> 14) & 1) : bank;
        return bank_index(mapped, 0x4000, a);
    }
    std::size_t chr_index(std::uint16_t a) const override { return bank_index(chr_, 0x2000, a); }
    MemoryMapping cpu_mapping(std::uint16_t a, const CartridgeMemory& memory, MemoryOperation op) const override {
        if (a >= 0xc000 && !(latch_ & 0x100) && ((latch_ >> 4) & dip_value())) return {};
        return Mapper::cpu_mapping(a, memory, op);
    }

private:
    void sync_state(StateArchive& state) override {
        AddressLatch::sync_state(state);
        state.field(chr_);
        state.valid &= chr_ < 4;
    }

    std::uint8_t chr_{};
};

}

std::span<const MapperRegistration> bmc_9999999_registrations() {
    static constexpr MapperRegistration entries[]{
        {{414, 0}, "9999999-in-1", make_mapper<Bmc9999999>},
    };
    return entries;
}

}
