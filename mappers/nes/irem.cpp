#include "nes/board.hpp"
#include "nes/mapper_registry.hpp"
#include "nes/state_archive.hpp"

namespace nespole::nes {
namespace {

std::size_t prg_8k(unsigned slot, const std::array<std::uint8_t, 2>& banks,
                   bool swap, std::size_t penultimate, std::uint16_t address) {
    if (swap && !(slot & 1)) slot ^= 2;
    const auto bank = slot < 2 ? banks[slot] : penultimate + (slot - 2);
    return bank_index(bank, 0x2000, address);
}

class G101 final : public CloneableMapper<G101> {
public:
    using CloneableMapper::CloneableMapper;

    bool accepts_memory_layout(const RomHeader& header) const override {
        return header.prg_rom_size >= 0x4000 && Mapper::accepts_memory_layout(header);
    }
    void power() override {
        prg_ = {};
        chr_ = {};
        control_ = initial_mirror_ == Mirror::Horizontal;
    }
    std::size_t prg_index(std::uint16_t address) const override {
        return prg_8k((address >> 13) & 3, prg_, !submapper_ && (control_ & 2),
                      prg_size_ / 0x2000 - 2, address);
    }
    std::size_t chr_index(std::uint16_t address) const override {
        return bank_index(chr_[address >> 10], 0x400, address);
    }
    Mirror mirror() const override { return submapper_ == 1 ? Mirror::Upper : hv_mirror(control_); }
    void write_prg(std::uint16_t address, std::uint8_t value, std::uint64_t) override {
        switch (address & 0xf000) {
        case 0x8000: prg_[0] = value & 0x1f; break;
        case 0x9000: if (!submapper_) control_ = value & 3; break;
        case 0xa000: prg_[1] = value & 0x1f; break;
        case 0xb000: chr_[address & 7] = value; break;
        }
    }

private:
    void sync_state(StateArchive& state) override {
        state.fields(prg_, chr_, control_);
        state.valid &= prg_[0] < 32 && prg_[1] < 32 && control_ < 4;
    }

    std::array<std::uint8_t, 2> prg_{};
    std::array<std::uint8_t, 8> chr_{};
    std::uint8_t control_{};
};

class H3001 final : public CloneableMapper<H3001> {
public:
    using CloneableMapper::CloneableMapper;

    void power() override {
        prg_ = {0, 1};
        chr_ = {};
        mirroring_ = initial_mirror_ == Mirror::Horizontal ? 2 : 0;
        swap_ = irq_enabled_ = irq_ = false;
        counter_ = reload_ = 0;
    }
    std::size_t prg_index(std::uint16_t address) const override {
        return prg_8k((address >> 13) & 3, prg_, swap_, 0x3e, address);
    }
    std::size_t chr_index(std::uint16_t address) const override {
        return bank_index(chr_[address >> 10], 0x400, address);
    }
    Mirror mirror() const override {
        return mirroring_ & 1 ? Mirror::Lower : hv_mirror(mirroring_ >> 1);
    }
    void write_prg(std::uint16_t address, std::uint8_t value, std::uint64_t) override {
        switch (address & 0xf000) {
        case 0x8000: prg_[0] = value & 0x3f; return;
        case 0xa000: prg_[1] = value & 0x3f; return;
        case 0xb000: chr_[address & 7] = value; return;
        }
        switch (address & 0xf007) {
        case 0x9000: swap_ = value & 0x80; break;
        case 0x9001: mirroring_ = value >> 6; break;
        case 0x9003: irq_enabled_ = value & 0x80; irq_ = false; break;
        case 0x9004: counter_ = reload_; irq_ = false; break;
        case 0x9005: reload_ = (reload_ & 0x00ff) | (value << 8); break;
        case 0x9006: reload_ = (reload_ & 0xff00) | value; break;
        }
    }
    void clock_m2(std::uint64_t) override {
        if (irq_enabled_ && counter_ && --counter_ == 0) irq_ = true;
    }
    bool irq() const override { return irq_; }

private:
    void sync_state(StateArchive& state) override {
        state.fields(prg_, chr_, mirroring_, swap_, irq_enabled_, irq_, counter_, reload_);
        state.valid &= prg_[0] < 64 && prg_[1] < 64 && mirroring_ < 4;
    }

    std::array<std::uint8_t, 2> prg_{};
    std::array<std::uint8_t, 8> chr_{};
    std::uint8_t mirroring_{};
    bool swap_{}, irq_enabled_{}, irq_{};
    std::uint16_t counter_{}, reload_{};
};

class Lrog017 final : public CloneableMapper<Lrog017> {
public:
    using CloneableMapper::CloneableMapper;

    bool accepts_memory_layout(const RomHeader& header) const override {
        return header.prg_rom_size && header.prg_rom_size % 0x8000 == 0 &&
               header.chr_rom_size && header.chr_rom_size % 0x800 == 0;
    }
    void power() override { latch_ = 0; }
    bool bus_conflicts() const override { return true; }
    Mirror mirror() const override { return Mirror::Four; }
    std::size_t prg_index(std::uint16_t address) const override { return bank_index(latch_ & 15, 0x8000, address); }
    std::size_t chr_index(std::uint16_t address) const override { return bank_index(latch_ >> 4, 0x800, address); }
    void configure_memory(CartridgeMemory& memory) const override {
        if (memory.bytes(MemoryRegion::ChrRam).size() < pattern_ram_size)
            memory.add_board_region(MemoryRegion::Board, pattern_ram_size, false);
    }
    MemoryMapping chr_mapping(std::uint16_t address, const CartridgeMemory& memory,
                              MemoryOperation operation) const override {
        if (address < 0x800) return Mapper::chr_mapping(address, memory, operation);
        const auto region = memory.bytes(MemoryRegion::ChrRam).size() >= pattern_ram_size ?
                            MemoryRegion::ChrRam : MemoryRegion::Board;
        return {region, std::size_t(address - 0x800), MemoryAccess::ReadWrite};
    }
    MemoryMapping nametable_mapping(std::uint16_t address, MemoryOperation) const override {
        if (address >= 0x3000) return {};
        const auto region = address < 0x2800 ? MemoryRegion::CartVram : MemoryRegion::Ciram;
        return {region, std::size_t(address & 0x7ff), MemoryAccess::ReadWrite};
    }
    void write_prg(std::uint16_t, std::uint8_t value, std::uint64_t) override { latch_ = value; }

private:
    static constexpr std::size_t pattern_ram_size = 0x1800;

    void sync_state(StateArchive& state) override { state.field(latch_); }

    std::uint8_t latch_{};
};

class Mapper78 final : public CloneableMapper<Mapper78> {
public:
    using CloneableMapper::CloneableMapper;

    bool accepts_memory_layout(const RomHeader& header) const override {
        return header.prg_rom_size && header.prg_rom_size % 0x4000 == 0;
    }
    void power() override { latch_ = 0; }
    bool bus_conflicts() const override { return true; }
    std::size_t prg_index(std::uint16_t address) const override {
        return bank_index(address < 0xc000 ? latch_ & 7 : prg_size_ / 0x4000 - 1, 0x4000, address);
    }
    std::size_t chr_index(std::uint16_t address) const override { return bank_index(latch_ >> 4, 0x2000, address); }
    Mirror mirror() const override {
        const bool high = latch_ & 8;
        if (submapper_ == 3 || (!submapper_ && initial_mirror_ == Mirror::Four))
            return high ? Mirror::Vertical : Mirror::Horizontal;
        return high ? Mirror::Upper : Mirror::Lower;
    }
    void write_prg(std::uint16_t, std::uint8_t value, std::uint64_t) override { latch_ = value; }

private:
    void sync_state(StateArchive& state) override { state.field(latch_); }

    std::uint8_t latch_{};
};

class TamS1 final : public CloneableMapper<TamS1> {
public:
    using CloneableMapper::CloneableMapper;

    bool accepts_memory_layout(const RomHeader& header) const override {
        return header.prg_rom_size && header.prg_rom_size % 0x4000 == 0;
    }
    void power() override { latch_ = initial_mirror_ == Mirror::Vertical ? 0x80 : 0; }
    std::size_t prg_index(std::uint16_t address) const override {
        return bank_index(address < 0xc000 ? prg_size_ / 0x4000 - 1 : latch_ & 0x1f, 0x4000, address);
    }
    Mirror mirror() const override { return latch_ & 0x80 ? Mirror::Vertical : Mirror::Horizontal; }
    void write_prg(std::uint16_t address, std::uint8_t value, std::uint64_t) override {
        if (address < 0xc000) latch_ = value;
    }

private:
    void sync_state(StateArchive& state) override { state.field(latch_); }

    std::uint8_t latch_{};
};

}

std::span<const MapperRegistration> irem_registrations() {
    static constexpr MapperRegistration entries[]{
        {{32, 0}, "Irem G-101", make_mapper<G101>},
        {{32, 1}, "Irem G-101 (Major League)", make_mapper<G101>},
        {{65, 0}, "Irem H3001", make_mapper<H3001>},
        {{77, 0}, "Irem LROG017", make_mapper<Lrog017>},
        {{78, 0}, "Mapper 78 (unspecified)", make_mapper<Mapper78>},
        {{78, 1}, "Cosmo Carrier", make_mapper<Mapper78>},
        {{78, 3}, "Holy Diver", make_mapper<Mapper78>},
        {{97, 0}, "Irem TAM-S1", make_mapper<TamS1>},
    };
    return entries;
}

}
