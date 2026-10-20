#include "nes/board.hpp"
#include "nes/fds_prg.hpp"
#include "nes/mapper_registry.hpp"
#include "nes/state_archive.hpp"

#include <array>

namespace nespole::nes {
namespace {

class Mapper357 final : public CloneableMapper<Mapper357> {
public:
    using CloneableMapper::CloneableMapper;

    void power() override {
        smb2j_ = 0;
        unrom_ = 0;
        swap_ = false;
        timer_ = {};
    }

    unsigned dip_count() const override { return 2; }
    std::optional<std::size_t> fixed_prg_ram_size() const override { return 0; }
    Mirror mirror() const override { return dip_value() == 3 ? Mirror::Horizontal : Mirror::Vertical; }

    MemoryMapping cpu_mapping(std::uint16_t address, const CartridgeMemory& memory,
                              MemoryOperation operation) const override {
        if (dip_value() == 0) {
            if (address >= 0x5000 && address < 0x6000)
                return {MemoryRegion::PrgRom, bank_index(16, 0x1000, address) % prg_size_, MemoryAccess::Read};
            if (address >= 0x6000 && address < 0x8000)
                return {MemoryRegion::PrgRom, bank_index(swap_ ? 0 : 2, 0x2000, address) % prg_size_,
                        MemoryAccess::Read};
        }
        return Mapper::cpu_mapping(address, memory, operation);
    }

    std::size_t prg_index(std::uint16_t address) const override {
        if (dip_value() == 0) {
            static constexpr std::array<unsigned, 8> c000_banks{4, 3, 5, 3, 6, 3, 7, 3};
            const std::array<unsigned, 4> banks{1, 0, c000_banks[smb2j_], swap_ ? 8u : 10u};
            return bank_index(banks[(address - 0x8000) >> 13], 0x2000, address);
        }
        const unsigned outer = dip_value() << 3;
        return bank_index(outer | (address < 0xc000 ? unrom_ : 7u), 0x4000, address);
    }

    std::size_t chr_index(std::uint16_t address) const override { return address & 0x1fff; }

    bool cpu_write(std::uint16_t address, std::uint8_t value, std::uint64_t) override {
        if (address < 0x4020) return false;
        bool handled = false;
        if ((address & 0x71ff) == 0x4022) {
            smb2j_ = value & 7;
            handled = true;
        }
        if ((address & 0x71ff) == 0x4120) {
            swap_ = value & 1;
            handled = true;
        }
        if ((address & 0xf1ff) == 0x4122) {
            timer_.enable(value & 1);
            handled = true;
        }
        if (address >= 0x8000) {
            unrom_ = value & 7;
            handled = true;
        }
        return handled;
    }

    void clock_m2(std::uint64_t) override { timer_.clock(); }
    bool irq() const override { return timer_.pending(); }

private:
    void sync_state(StateArchive& state) override {
        state.fields(smb2j_, unrom_, swap_);
        timer_.sync(state);
        state.valid &= smb2j_ < 8 && unrom_ < 8;
    }

    std::uint8_t smb2j_{};
    std::uint8_t unrom_{};
    bool swap_{};
    M2Irq<0x1000> timer_;
};

class Mapper360 final : public CloneableMapper<Mapper360> {
public:
    using CloneableMapper::CloneableMapper;

    unsigned dip_count() const override { return 5; }
    std::optional<std::size_t> fixed_prg_ram_size() const override { return 0; }
    Mirror mirror() const override { return hv_mirror(dip_value() >> 4); }

    std::size_t prg_index(std::uint16_t address) const override {
        const unsigned dip = dip_value();
        return dip < 2 ? bank_index(0, 0x8000, address) : bank_index(dip, 0x4000, address);
    }

    std::size_t chr_index(std::uint16_t address) const override { return bank_index(dip_value(), 0x2000, address); }
};

}

std::span<const MapperRegistration> bitcorp_registrations() {
    static constexpr MapperRegistration entries[]{
        {{357, 0}, "Bit Corp 4-in-1 (4602)", make_mapper<Mapper357>},
        {{360, 0}, "Bit Corp 31-in-1 (3150)", make_mapper<Mapper360>},
    };
    return entries;
}

}
