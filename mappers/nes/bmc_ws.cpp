#include "nes/board.hpp"
#include "nes/mapper_registry.hpp"
#include "nes/state_archive.hpp"

namespace nespole::nes {
namespace {

class BmcWs final : public CloneableMapper<BmcWs> {
public:
    using CloneableMapper::CloneableMapper;

    void power() override { prg_ = chr_ = cnrom_ = 0; }
    void reset() override { power(); }
    bool ram_enabled() const override { return false; }
    unsigned dip_count() const override { return 2; }
    Mirror mirror() const override { return hv_mirror(prg_ >> 4); }

    bool cpu_write(std::uint16_t a, std::uint8_t value, std::uint64_t) override {
        if ((a & 0xe000) != 0x6000) return false;
        if (!(prg_ & 0x20)) (a & 1 ? chr_ : prg_) = value;
        return true;
    }
    void write_prg(std::uint16_t, std::uint8_t value, std::uint64_t) override { cnrom_ = value & 3; }

    std::size_t prg_index(std::uint16_t a) const override {
        const unsigned bank = ((prg_ >> 3) & 8) | (prg_ & 6);
        const unsigned a14 = prg_ & 8 ? prg_ & 1 : (a >> 14) & 1;
        return bank_index(bank | a14, 0x4000, a);
    }
    std::size_t chr_index(std::uint16_t a) const override {
        const unsigned mask = chr_ & 0x10 ? 0 : chr_ & 0x20 ? 1 : 3;
        const unsigned bank = ((prg_ >> 3) & 8) | (chr_ & 7 & ~mask) | (cnrom_ & mask);
        return bank_index(bank, 0x2000, a);
    }
    MemoryMapping cpu_mapping(std::uint16_t a, const CartridgeMemory& memory, MemoryOperation op) const override {
        if ((chr_ >> 6) & dip_value()) return {};
        return Mapper::cpu_mapping(a, memory, op);
    }

private:
    void sync_state(StateArchive& state) override {
        state.fields(prg_, chr_, cnrom_);
        state.valid &= cnrom_ < 4;
    }

    std::uint8_t prg_{}, chr_{}, cnrom_{};
};

}

std::span<const MapperRegistration> bmc_ws_registrations() {
    static constexpr MapperRegistration entries[]{
        {{332, 0}, "BMC-WS", make_mapper<BmcWs>},
    };
    return entries;
}

}
