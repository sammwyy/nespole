#include "nes/address_latch.hpp"
#include "nes/board.hpp"
#include "nes/mapper_registry.hpp"

namespace nespole::nes {
namespace {

class Mapper127 final : public CloneableMapper<Mapper127> {
public:
    using CloneableMapper::CloneableMapper;

    void power() override {
        prg_.fill(15);
        chr_ = {};
        nametables_ = {};
        counter_ = 0;
        irq_enabled_ = irq_ = false;
    }

    bool ram_enabled() const override { return false; }
    std::size_t prg_index(std::uint16_t a) const override { return bank_index(prg_[(a >> 13) & 3], 0x2000, a); }
    std::size_t chr_index(std::uint16_t a) const override { return bank_index(chr_[a >> 10], 0x400, a); }
    MemoryMapping nametable_mapping(std::uint16_t a, MemoryOperation) const override {
        return {MemoryRegion::Ciram, bank_index(nametables_[(a >> 10) & 3], 0x400, a), MemoryAccess::ReadWrite};
    }

    void write_prg(std::uint16_t a, std::uint8_t value, std::uint64_t) override {
        const unsigned slot = a & 3;
        switch (a & 0x70) {
        case 0x00: prg_[slot] = slot == 3 ? 12 | (value & 3) : value & 15; break;
        case 0x10: chr_[slot] = value & 127; break;
        case 0x20: chr_[slot + 4] = value & 127; break;
        case 0x30: irq_enabled_ = true; break;
        case 0x40: irq_enabled_ = irq_ = false; counter_ = 0; break;
        case 0x50: nametables_[slot] = value & 1; break;
        }
    }

    void clock_m2(std::uint64_t) override { if (irq_enabled_ && --counter_ == 0) irq_ = true; }
    bool irq() const override { return irq_; }

private:
    void sync_state(StateArchive& state) override {
        state.fields(prg_, chr_, nametables_, counter_, irq_enabled_, irq_);
        for (const auto bank : prg_) state.valid &= bank <= 15;
        for (const auto bank : chr_) state.valid &= bank <= 127;
        for (const auto page : nametables_) state.valid &= page <= 1;
    }

    std::array<std::uint8_t, 4> prg_{}, nametables_{};
    std::array<std::uint8_t, 8> chr_{};
    std::uint8_t counter_{};
    bool irq_enabled_{}, irq_{};
};

class Mapper170 final : public CloneableMapper<Mapper170> {
public:
    using CloneableMapper::CloneableMapper;

    void power() override { bit_ = false; }
    bool ram_enabled() const override { return false; }

    void write_memory_register(std::uint16_t a, std::uint8_t value, std::uint64_t, CartridgeMemory&) override {
        if (a == 0x6502 || a == 0x7000) bit_ = value & 0x40;
    }

    CpuBusValue cpu_peek(std::uint16_t a, CpuBusValue mapped) const override {
        if (a == 0x7001 || a == 0x7777) return {std::uint8_t(bit_ ? 0x80 : 0), 0x80};
        return mapped;
    }

private:
    void sync_state(StateArchive& state) override { state.fields(bit_); }
    bool bit_{};
};

// The legacy mapper number identifies the headered StudyBox BIOS, without a tape.
class Mapper186 final : public CloneableMapper<Mapper186> {
public:
    using CloneableMapper::CloneableMapper;

    void power() override { ram_page_ = rom_page_ = 0; }
    bool uses_header_ram() const override { return false; }
    Mirror mirror() const override { return Mirror::Four; }

    void configure_memory(CartridgeMemory& memory) const override {
        memory.add_board_region(ram_a, 0x4000, false);
        memory.add_board_region(ram_b, 0x8000, false);
        memory.add_board_region(pattern_ram, 0x2000, false);
    }

    std::size_t prg_index(std::uint16_t a) const override { return bank_index(a & 0x4000 ? 0 : rom_page_, 0x4000, a); }
    MemoryMapping cpu_mapping(std::uint16_t a, const CartridgeMemory& memory, MemoryOperation op) const override {
        if (a >= 0x8000) return Mapper::cpu_mapping(a, memory, op);
        if (a >= 0x6000) return {ram_b, bank_index(ram_page_ >> 6, 0x2000, a), MemoryAccess::ReadWrite};
        if (a >= 0x5000) return {ram_a, bank_index(ram_page_ & 3, 0x1000, a), MemoryAccess::ReadWrite};
        if (a >= 0x4400) return {ram_a, std::size_t(a & 0xfff), MemoryAccess::ReadWrite};
        return {};
    }

    MemoryMapping chr_mapping(std::uint16_t a, const CartridgeMemory&, MemoryOperation) const override {
        return {pattern_ram, std::size_t(a & 0x1fff), MemoryAccess::ReadWrite};
    }

    void write_memory_register(std::uint16_t a, std::uint8_t value, std::uint64_t, CartridgeMemory&) override {
        if (a == 0x4200) ram_page_ = value;
        if (a == 0x4201) rom_page_ = value & 15;
    }

    CpuBusValue cpu_peek(std::uint16_t a, CpuBusValue mapped) const override {
        if (a >= 0x4200 && a <= 0x4203) return {std::uint8_t(a == 0x4202 ? 0x40 : 0), 0xff};
        return mapped;
    }

private:
    static constexpr auto ram_a = MemoryRegion::Board;
    static constexpr auto ram_b = static_cast<MemoryRegion>(0x101);
    static constexpr auto pattern_ram = static_cast<MemoryRegion>(0x102);

    void sync_state(StateArchive& state) override {
        state.fields(ram_page_, rom_page_);
        state.valid &= rom_page_ <= 15;
    }
    std::uint8_t ram_page_{}, rom_page_{};
};

class Mapper202 final : public AddressLatch<Mapper202> {
public:
    using AddressLatch::AddressLatch;

    Mirror mirror() const override { return hv_mirror(latch_); }
    std::size_t prg_index(std::uint16_t a) const override {
        if ((latch_ & 9) == 9) return bank_index(bank() >> 1, 0x8000, a);
        return bank_index(bank(), 0x4000, a);
    }
    std::size_t chr_index(std::uint16_t a) const override { return bank_index(bank(), 0x2000, a); }

private:
    unsigned bank() const { return (latch_ >> 1) & 7; }
};

class Mapper203 final : public CloneableMapper<Mapper203> {
public:
    using CloneableMapper::CloneableMapper;

    void power() override { latch_ = 0; }
    bool ram_enabled() const override { return false; }
    void write_prg(std::uint16_t, std::uint8_t value, std::uint64_t) override { latch_ = value; }
    std::size_t prg_index(std::uint16_t a) const override { return bank_index(latch_ >> 2, 0x4000, a); }
    std::size_t chr_index(std::uint16_t a) const override { return bank_index(latch_ & 3, 0x2000, a); }

private:
    void sync_state(StateArchive& state) override { state.fields(latch_); }
    std::uint8_t latch_{};
};

}

std::span<const MapperRegistration> own_latch_registrations() {
    static constexpr MapperRegistration entries[]{
        {{127, 0}, "Double Dragon II pirate", make_mapper<Mapper127>},
        {{170, 0}, "Shiko Game Syu", make_mapper<Mapper170>},
        {{186, 0}, "Fukutake StudyBox BIOS", make_mapper<Mapper186>},
        {{202, 0}, "150-in-1 address latch", make_mapper<Mapper202>},
        {{203, 0}, "35-in-1 data latch", make_mapper<Mapper203>},
    };
    return entries;
}

}
