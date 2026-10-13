#include "nes/address_latch.hpp"
#include "nes/board.hpp"
#include "nes/mapper_registry.hpp"

namespace nespole::nes {
namespace {

class Rcm452 final : public AddressLatch<Rcm452> {
public:
    using AddressLatch::AddressLatch;

    void power() override { reset(); }
    void reset() override {
        AddressLatch::power();
        data_ = 0;
        ds916_top_bank_ = 1;
        ds916_top_ram_ = false;
    }

    bool accepts_memory_layout(const RomHeader& header) const override {
        return !header.chr_rom_size && Mapper::accepts_memory_layout(header);
    }
    std::optional<std::size_t> fixed_prg_ram_size() const override { return 0x2000; }
    bool ram_enabled() const override { return true; }
    Mirror mirror() const override { return hv_mirror(submapper_ == 1 ? latch_ >> 11 : data_); }

    void write_prg(std::uint16_t a, std::uint8_t value, std::uint64_t cycle) override {
        if (submapper_ == 1) {
            if (a < 0xa000 || ram_slot((a >> 13) & 3)) return;
            AddressLatch::write_prg(a, value, cycle);
            if (ds916_mode() != 0x2000 || ds916_ram_slot(3)) {
                ds916_top_ram_ = ds916_ram_slot(3);
                ds916_top_bank_ = ds916_prg_bank(3);
            }
        } else if (a < 0xe000) {
            AddressLatch::write_prg(a, value, cycle);
            data_ = value & 0x7f;
        }
    }

    MemoryMapping cpu_mapping(std::uint16_t a, const CartridgeMemory& memory, MemoryOperation op) const override {
        if (a < 0x8000) return {};
        if (ram_slot((a >> 13) & 3)) a = 0x6000 | (a & 0x1fff);
        return Mapper::cpu_mapping(a, memory, op);
    }

    std::size_t prg_index(std::uint16_t a) const override {
        const unsigned slot = (a >> 13) & 3;
        if (submapper_ == 1)
            return bank_index(slot == 3 ? ds916_top_bank_ : ds916_prg_bank(slot), 0x2000, a);

        const unsigned bank = (latch_ >> 1) & 0xff;
        if (data_ & 8) {
            const unsigned extra = slot == 3 && (data_ & 4) ? 4 | ((data_ & 0x40) >> 3) : 0;
            return bank_index((bank & ~1u) | slot | extra, 0x2000, a);
        }
        if (data_ & 2) return bank_index(bank, 0x2000, a);
        return bank_index(slot < 2 ? bank >> 1 : 0, 0x4000, a);
    }

private:
    unsigned ds916_mode() const { return latch_ & 0x7000; }

    bool ds916_ram_slot(unsigned slot) const {
        const unsigned select = (latch_ >> 9) & 3;
        switch (ds916_mode()) {
        case 0x5000: return (slot & 1) == (select & 1);
        case 0x2000: case 0x4000: case 0x6000: return slot == select;
        default: return false;
        }
    }

    unsigned ds916_prg_bank(unsigned slot) const {
        const unsigned bank = latch_ & 0x1ff;
        switch (ds916_mode()) {
        case 0x4000: return (bank & ~1u) | slot;
        case 0x5000: return bank;
        case 0x6000:
            if (slot >= 2 && (latch_ & 0x100)) return (bank & ~1u) | 0x0e | (slot & 1);
            [[fallthrough]];
        default: return (slot < 2 ? bank & ~1u : 0) | (slot & 1);
        }
    }

    bool ram_slot(unsigned slot) const {
        if (submapper_ == 1) return slot == 3 ? ds916_top_ram_ : ds916_ram_slot(slot);
        const unsigned select = (data_ >> 4) & 3;
        return (data_ & 0x0a) == 2 ? (slot & 1) == (select & 1) : slot == select;
    }

    void sync_state(StateArchive& state) override {
        AddressLatch::sync_state(state);
        state.fields(data_, ds916_top_bank_, ds916_top_ram_);
        state.valid &= data_ <= 0x7f && ds916_top_bank_ <= 0x1ff;
    }

    std::uint8_t data_{};
    std::uint16_t ds916_top_bank_{};
    bool ds916_top_ram_{};
};

}

std::span<const MapperRegistration> rcm_registrations() {
    static constexpr MapperRegistration entries[] = {
        {{452, 0}, "RCM DS-9-27", make_mapper<Rcm452>},
        {{452, 1}, "RCM DS-9-16", make_mapper<Rcm452>},
    };
    return entries;
}

}
