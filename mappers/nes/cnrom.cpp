#include "nes/cnrom.hpp"
#include "nes/mapper_registry.hpp"
#include "nes/state_archive.hpp"

namespace nespole::nes {
namespace {

class ProtectedCnrom final : public CloneableMapper<ProtectedCnrom> {
public:
    using CloneableMapper::CloneableMapper;

    void power() override {
        chip_select_ = 0;
        reset();
    }
    void reset() override {
        reads_ = 0;
        protection_probe_ = false;
    }
    bool bus_conflicts() const override { return true; }
    void write_prg(std::uint16_t, std::uint8_t value, std::uint64_t) override { chip_select_ = value & 3; }

    void ppu_bus(const PpuBusEvent& event) override {
        if (!submapper_ && reads_ < 2 && event.address < 0x2000 &&
            event.phase == PpuBusPhase::Read && event.fetch == PpuFetch::CpuData) {
            ++reads_;
            protection_probe_ = true;
        }
    }

    void chr_read(std::uint16_t) override { protection_probe_ = false; }

    MemoryMapping chr_mapping(std::uint16_t address, const CartridgeMemory& memory,
                              MemoryOperation operation) const override {
        if (submapper_ == 0) {
            // Only the first two pattern fetches from $2007 see $FF, not rendering fetches.
            if (protection_probe_) return {MemoryRegion::Fill, 0xff, MemoryAccess::Read};
        } else if (chip_select_ != submapper_ - 4) {
            return {MemoryRegion::Fill, address & std::size_t{0xff}, MemoryAccess::Read};
        }
        return Mapper::chr_mapping(address, memory, operation);
    }

private:
    void sync_state(StateArchive& state) override {
        state.fields(chip_select_, reads_);
        state.valid &= chip_select_ < 4 && reads_ <= 2;
    }

    std::uint8_t chip_select_{}, reads_{};
    bool protection_probe_{};
};

}

std::span<const MapperRegistration> cnrom_registrations() {
    static constexpr MapperRegistration entries[]{
        {{3, 0}, "CNROM", make_mapper<Cnrom>},
        {{3, 1}, "CNROM (no bus conflicts)", make_mapper<Cnrom>},
        {{3, 2}, "CNROM (bus conflicts)", make_mapper<Cnrom>},
        {{185, 0}, "CNROM (unknown CHR chip select)", make_mapper<ProtectedCnrom>},
        {{185, 4}, "CNROM (CHR chip select 0)", make_mapper<ProtectedCnrom>},
        {{185, 5}, "CNROM (CHR chip select 1)", make_mapper<ProtectedCnrom>},
        {{185, 6}, "CNROM (CHR chip select 2)", make_mapper<ProtectedCnrom>},
        {{185, 7}, "CNROM (CHR chip select 3)", make_mapper<ProtectedCnrom>},
    };
    return entries;
}

void Cnrom::sync_state(StateArchive& state) { state.field(bank_); }

}
