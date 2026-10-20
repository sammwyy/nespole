#include "nes/board.hpp"
#include "nes/mapper_registry.hpp"
#include "nes/mmc1.hpp"
#include "nes/mmc3.hpp"
#include "nes/state_archive.hpp"
#include "common/system.hpp"

namespace nespole::nes {
namespace {

class MegaMmc1 final : public Mmc1 {
public:
    using Mmc1::Mmc1;
    using Mmc1::sync_state;

    unsigned inner_prg(std::uint16_t a) const {
        return (prg_bank(a, banks_[2] & 7, 7) << 1) | ((a >> 13) & 1);
    }
};

class MegaMmc3 final : public Mmc3 {
public:
    using Mmc3::Mmc3;
    using Mmc3::chr_bank;
    using Mmc3::sync_state;
    unsigned inner_prg(std::uint16_t a) const { return prg_bank(a, 31); }
};

class SuperGameMega final : public CloneableMapper<SuperGameMega> {
public:
    explicit SuperGameMega(const RomHeader& header) : CloneableMapper(header), mmc1_(header), mmc3_(header) {}

    bool accepts_memory_layout(const RomHeader& header) const override {
        return header.prg_rom_size == control_base + 0x10000 && header.chr_rom_size == 0x200000;
    }

    bool uses_header_ram() const override { return false; }
    bool overrides_cpu_ram_mirrors(std::uint16_t) const override { return true; }
    void configure_memory(CartridgeMemory& memory) const override {
        memory.add_board_region(work_ram, 0x2000, false);
        memory.add_board_region(pattern_ram, 0x2000, false);
        memory.add_board_region(supervisor_ram, 0x800, false);
    }

    void power(CartridgeMemory& memory) override {
        power();
        for (std::size_t i = 0; i < 0x800; ++i) memory.write({supervisor_ram, i, MemoryAccess::Write}, 0);
    }

    void power() override {
        latch_ = 0;
        coin_ = false;
        reset();
    }

    void reset() override {
        prg_mode_ = chr_mode_ = 0;
        audio_enabled_ = false;
        mmc1_.power();
        mmc3_.power();
    }

    unsigned dip_count() const override { return 7; }
    void set_arcade_input(std::uint8_t mask) override { coin_ = mask & (ArcadeCoin1 | ArcadeCoin2); }
    bool console_audio_enabled() const override { return audio_enabled_; }

    CpuBusValue cpu_peek(std::uint16_t a, CpuBusValue mapped) const override {
        if ((a & 0xff0f) == 0x4f0f)
            return {std::uint8_t((coin_ ? 0 : 0x80) | (dip_value() ^ 0x7f)), 0xff};
        return mapped;
    }

    Mirror mirror() const override {
        switch (mode()) {
        case Unrom: return Mirror::Vertical;
        case Amrom: return latch_ & 0x10 ? Mirror::Upper : Mirror::Lower;
        case Mmc1Mode: return mmc1_.mirror();
        case Mmc3Mode: return mmc3_.mirror();
        }
        return Mirror::Vertical;
    }

    std::size_t prg_index(std::uint16_t a) const override {
        if (!(prg_mode_ & 0x80)) return control_base + a;
        const auto chip_bank = mmc3_.inner_prg(a);
        unsigned inner = chip_bank & 15;
        unsigned a17 = prg_mode_ & 0x20 ? prg_mode_ & 1 : (chip_bank >> 4) & 1;
        switch (mode()) {
        case Unrom:
            inner = ((a & 0x4000 ? 7 : latch_ & 7) << 1) | ((a >> 13) & 1);
            break;
        case Amrom:
            inner = ((latch_ & 3) << 2) | ((a >> 13) & 3);
            if (prg_mode_ & 0x20) a17 = (latch_ >> 2) & 1;
            break;
        case Mmc1Mode: inner = mmc1_.inner_prg(a); break;
        case Mmc3Mode: break;
        }
        return bank_index(((prg_mode_ & 0x1e) << 4) | (a17 << 4) | inner, 0x2000, a);
    }

    std::size_t chr_index(std::uint16_t a) const override {
        const unsigned chip_bank = mmc3_.chr_bank(a);
        const unsigned a17 = chr_mode_ & 0x40 ? chr_mode_ & 1 : (chip_bank >> 7) & 1;
        const auto inner = chr_mode_ & 0x10 ? chip_bank : mmc1_.chr_index(a) >> 10;
        return bank_index(((chr_mode_ & 0x0e) << 7) | (a17 << 7) | (inner & 127), 0x400, a);
    }

    MemoryMapping cpu_mapping(std::uint16_t a, const CartridgeMemory& memory, MemoryOperation op) const override {
        if (a >= 0x0800 && a < 0x1000)
            return {supervisor_ram, std::size_t(a & 0x7ff), MemoryAccess::ReadWrite};
        if (a >= 0x8000) return Mapper::cpu_mapping(a, memory, op);
        if (a < 0x5000) return {};
        if (a < 0x6000 || (prg_mode_ & 0x20)) return {MemoryRegion::PrgRom, control_base + a};
        if (!mmc3_.ram_enabled()) return {};
        return {work_ram, std::size_t(a & 0x1fff),
                mmc3_.ram_write_protected() ? MemoryAccess::Read : MemoryAccess::ReadWrite};
    }

    MemoryMapping chr_mapping(std::uint16_t a, const CartridgeMemory& memory, MemoryOperation op) const override {
        if (prg_mode_ & 0x40) return Mapper::chr_mapping(a, memory, op);
        return {pattern_ram, std::size_t(a & 0x1fff), MemoryAccess::ReadWrite};
    }

    void write_memory_register(std::uint16_t a, std::uint8_t value, std::uint64_t cycle, CartridgeMemory&) override {
        if (a >= 0x8000) {
            latch_ = value & 0x17;
            mmc1_.write_prg(a, value, cycle);
            mmc3_.write_prg(a, value, cycle);
            return;
        }
        switch (a & 0xff0f) {
        case 0x5000: audio_enabled_ = value & 1; break;
        case 0x5001: prg_mode_ = value; break;
        case 0x5002: chr_mode_ = value & 0x7f; break;
        }
    }

    void ppu_bus(const PpuBusEvent& event) override {
        mmc1_.ppu_bus(event);
        mmc3_.ppu_bus(event);
    }
    void clock_m2(std::uint64_t cycle) override { mmc3_.clock_m2(cycle); }
    bool irq() const override { return mode() == Mmc3Mode && mmc3_.irq(); }

private:
    static constexpr std::size_t control_base = 0x380000;
    static constexpr auto work_ram = MemoryRegion::Board;
    static constexpr auto pattern_ram = static_cast<MemoryRegion>(0x101);
    static constexpr auto supervisor_ram = static_cast<MemoryRegion>(0x102);
    enum Mode { Unrom, Amrom, Mmc1Mode, Mmc3Mode };

    Mode mode() const { return static_cast<Mode>((chr_mode_ >> 4) & 3); }

    void sync_state(StateArchive& state) override {
        state.fields(latch_, prg_mode_, chr_mode_, coin_, audio_enabled_);
        mmc1_.sync_state(state);
        mmc3_.sync_state(state);
        state.valid &= !(latch_ & ~0x17) && !(chr_mode_ & 0x80);
    }

    MegaMmc1 mmc1_;
    MegaMmc3 mmc3_;
    std::uint8_t latch_{}, prg_mode_{}, chr_mode_{};
    bool coin_{}, audio_enabled_{};
};

}

std::span<const MapperRegistration> super_game_mega_registrations() {
    static constexpr MapperRegistration entries[]{
        {{124, 0}, "Super Game Mega Type III", make_mapper<SuperGameMega>},
    };
    return entries;
}

}
