#include "nes/board.hpp"
#include "nes/mapper_registry.hpp"
#include "nes/mmc1.hpp"
#include "nes/sst39sf040.hpp"

namespace nespole::nes {
namespace {

class Gtrom final : public CloneableMapper<Gtrom> {
public:
    explicit Gtrom(const RomHeader& header) : CloneableMapper(header) {
        chr_ram_size_ = std::max<std::size_t>(chr_ram_size_, 0x4000);
    }

    bool accepts_memory_layout(const RomHeader&) const override {
        return prg_size_ >= 0x8000 && prg_size_ <= 0x80000 && prg_size_ % 0x8000 == 0;
    }
    std::size_t legacy_work_ram_size(const RomHeader&) const override { return 0; }
    void power() override {
        latch_ = 0;
        flash_.power();
    }
    void configure_memory(CartridgeMemory& memory) const override {
        flash_.configure_memory(memory);
        memory.add_board_region(MemoryRegion::Board, 0x4000, false);
    }

    std::size_t prg_index(std::uint16_t a) const override { return bank_index(latch_ & 15, 0x8000, a); }
    std::size_t chr_index(std::uint16_t a) const override { return bank_index((latch_ >> 4) & 1, 0x2000, a); }
    Mirror mirror() const override { return Mirror::Four; }
    std::uint8_t cartridge_leds() const override { return (latch_ ^ 0xc0) >> 6; }
    MemoryMapping nametable_mapping(std::uint16_t a, MemoryOperation) const override {
        return {MemoryRegion::Board, bank_index((latch_ >> 5) & 1, 0x2000, a), MemoryAccess::ReadWrite};
    }

    MemoryMapping cpu_mapping(std::uint16_t a, const CartridgeMemory&, MemoryOperation op) const override {
        if (a < 0x8000 || op == MemoryOperation::Write) return {};
        return {MemoryRegion::PrgFlash, prg_index(a)};
    }
    CpuBusValue cpu_peek(std::uint16_t a, CpuBusValue mapped) const override {
        if (a >= 0x8000)
            if (auto id = flash_.read_id(a)) return {*id, 0xff};
        return mapped;
    }
    CpuBusValue cpu_read_with_open_bus(std::uint16_t a, CpuBusValue mapped, std::uint8_t open_bus) override {
        if (bank_register(a)) latch_ = open_bus;
        return cpu_peek(a, mapped);
    }
    void write_memory_register(std::uint16_t a, std::uint8_t value, std::uint64_t, CartridgeMemory& memory) override {
        if (bank_register(a)) latch_ = value;
        else if (a >= 0x8000) flash_.write(prg_index(a), value, memory);
    }

private:
    static bool bank_register(std::uint16_t a) { return (a & 0xd000) == 0x5000; }
    void sync_state(StateArchive& state) override {
        state.field(latch_);
        flash_.sync_state(state);
    }

    Sst39sf040 flash_;
    std::uint8_t latch_{};
};

class ParallelMmc1 final : public CloneableMapper<ParallelMmc1, Mmc1> {
public:
    using CloneableMapper::CloneableMapper;

    void write_prg(std::uint16_t a, std::uint8_t value, std::uint64_t) override {
        const auto reg = (a >> 13) & 3;
        set_register(reg, value & (reg == 1 || reg == 2 ? 0x3f : 0x1f));
    }
};

std::unique_ptr<Mapper> make_mapper111(const RomHeader& header) {
    if (header.chr_rom_size) return make_mapper<ParallelMmc1>(header);
    return make_mapper<Gtrom>(header);
}

}

std::span<const MapperRegistration> gtrom_registrations() {
    static constexpr MapperRegistration entries[]{{{111, 0}, "GTROM / parallel MMC1", make_mapper111}};
    return entries;
}

}
