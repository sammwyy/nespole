#include "nes/board.hpp"
#include "nes/mapper_registry.hpp"
#include "nes/mmc3_wram_overlay.hpp"
#include "nes/state_archive.hpp"

namespace nespole::nes {
namespace {

class Bs110 final : public Mmc3WramOverlay<Bs110> {
public:
    using Mmc3WramOverlay::Mmc3WramOverlay;

    void power() override {
        Mmc3::power();
        outer_ = 0;
    }
    void reset() override { power(); }

    bool cpu_write(std::uint16_t a, std::uint8_t value, std::uint64_t) override {
        if ((a & 0xe000) != 0x6000) return false;
        if (overlay_writable() && !(outer_ & 0x80)) outer_ = (a & 0x100) | value;
        return true;
    }

    std::size_t prg_index(std::uint16_t a) const override {
        const unsigned mask = outer_ & 8 ? 0x0f : 0x1f;
        const unsigned base = (outer_ & 3) << 4;
        auto bank = prg_bank(outer_ & 0x20 ? a & ~0x4000 : a, 0x3f);
        if ((outer_ & 0x24) == 0x24) bank = (bank & ~2u) | ((a >> 13) & 2);
        return bank_index((bank & mask) | (base & ~mask), 0x2000, a);
    }

    std::size_t chr_index(std::uint16_t a) const override {
        const unsigned mask = outer_ & 0x40 ? 0x7f : 0xff;
        const unsigned base = ((outer_ & 0x10) << 3) | (outer_ & 0x100);
        return bank_index((chr_bank(a) & mask) | (base & ~mask), 0x400, a);
    }

private:
    void sync_state(StateArchive& state) override {
        Mmc3::sync_state(state);
        state.field(outer_);
        state.valid &= outer_ < 0x200;
    }

    std::uint16_t outer_{};
};

template<class Board>
class Mmc3LinearChrRam : public Mmc3WramOverlay<Board> {
public:
    using Mmc3WramOverlay<Board>::Mmc3WramOverlay;

    void configure_memory(CartridgeMemory& memory) const override {
        Mmc3::configure_memory(memory);
        std::size_t size{};
        for (auto region : ram_regions) size += memory.bytes(region).size();
        if (size < 0x2000) memory.add_board_region(MemoryRegion::Board, 0x2000 - size, false);
    }

protected:
    MemoryMapping linear_chr_ram(std::uint16_t a, const CartridgeMemory& memory) const {
        auto offset = std::size_t(a & 0x1fff);
        for (auto region : ram_regions) {
            const auto size = memory.bytes(region).size();
            if (offset < size) return {region, offset, MemoryAccess::ReadWrite};
            offset -= size;
        }
        return {};
    }

private:
    static constexpr std::array ram_regions{MemoryRegion::ChrRam, MemoryRegion::ChrNvram,
                                           MemoryRegion::ChrCompatRam, MemoryRegion::Board};
};

class Pcb00202650 final : public Mmc3LinearChrRam<Pcb00202650> {
public:
    using Mmc3LinearChrRam::Mmc3LinearChrRam;

    void power() override {
        Mmc3::power();
        outer_ = 0;
    }
    void reset() override { power(); }

    bool cpu_write(std::uint16_t a, std::uint8_t value, std::uint64_t) override {
        if ((a & 0xe000) != 0x6000) return false;
        if (!game_mode()) outer_ = value & 0x17;
        return true;
    }

    std::size_t prg_index(std::uint16_t a) const override {
        if (!game_mode()) return 0x100000 + (a & 0x7fff);
        return bank_index(((outer_ & 7) << 4) | (prg_bank(a, 0x3f) & 0x0f), 0x2000, a);
    }
    std::size_t chr_index(std::uint16_t a) const override {
        return bank_index(((outer_ & 7) << 7) | (chr_bank(a) & 0x7f), 0x400, a);
    }
    MemoryMapping chr_mapping(std::uint16_t a, const CartridgeMemory& memory, MemoryOperation op) const override {
        return game_mode() ? Mmc3::chr_mapping(a, memory, op) : linear_chr_ram(a, memory);
    }

private:
    bool game_mode() const { return outer_ & 0x10; }

    void sync_state(StateArchive& state) override {
        Mmc3::sync_state(state);
        state.field(outer_);
        state.valid &= !(outer_ & ~0x17);
    }

    std::uint8_t outer_{};
};

class Bmc820720c final : public Mmc3LinearChrRam<Bmc820720c> {
public:
    using Mmc3LinearChrRam::Mmc3LinearChrRam;

    void power() override {
        Mmc3::power();
        outer_ = latch_ = 0;
    }
    void reset() override { power(); }

    bool cpu_write(std::uint16_t a, std::uint8_t, std::uint64_t) override {
        if ((a & 0xe000) != 0x6000) return false;
        if (overlay_writable()) outer_ = a & 0x3f;
        return true;
    }
    void write_prg(std::uint16_t a, std::uint8_t value, std::uint64_t cycle) override {
        latch_ = value & 7;
        Mmc3::write_prg(a, value, cycle);
    }

    std::size_t prg_index(std::uint16_t a) const override {
        switch (outer_ & 0x30) {
        case 0x20: return bank_index(((outer_ & 7) << 2) | ((banks_[6] >> 2) & 3), 0x8000, a);
        case 0x30: return bank_index(((outer_ & 7) << 3) | (a & 0x4000 ? 7 : latch_), 0x4000, a);
        default: return bank_index(((outer_ & 7) << 4) | (prg_bank(a, 0x3f) & 0x0f), 0x2000, a);
        }
    }
    MemoryMapping chr_mapping(std::uint16_t a, const CartridgeMemory& memory, MemoryOperation op) const override {
        return outer_ & 8 ? linear_chr_ram(a, memory) : Mmc3::chr_mapping(a, memory, op);
    }

private:
    void sync_state(StateArchive& state) override {
        Mmc3::sync_state(state);
        state.fields(outer_, latch_);
        state.valid &= outer_ < 0x40 && latch_ < 8;
    }

    std::uint8_t outer_{}, latch_{};
};

class Kc885 final : public CloneableMapper<Kc885, Mmc3> {
public:
    using CloneableMapper::CloneableMapper;

    void power() override {
        Mmc3::power();
        outer_ = {0, 0, 0x0f, 0};
        next_ = 0;
    }
    void reset() override { power(); }

    unsigned dip_count() const override { return 3; }

    std::size_t prg_index(std::uint16_t a) const override {
        const auto pads = dip_value();
        const unsigned base = (outer_[1] & 0x1f) | (outer_[2] & 0x80) |
            ((pads & 2 ? outer_[2] : outer_[1] >> 1) & 0x20) |
            ((pads & 4 ? outer_[2] : outer_[1] << 1) & 0x40);
        return bank_index(base | (prg_bank(a, 0x3f) & (~outer_[3] & 0x1f)), 0x2000, a);
    }
    std::size_t chr_index(std::uint16_t a) const override {
        const unsigned base = outer_[0] | ((outer_[2] & 0xf0) << 4);
        const unsigned mask = 0xffu >> (15 - (outer_[2] & 0x0f));
        return bank_index(base | (chr_bank(a) & mask), 0x400, a);
    }

    MemoryMapping cpu_mapping(std::uint16_t a, const CartridgeMemory& memory, MemoryOperation op) const override {
        if (a >= 0x8000 && (dip_value() & 1) && (outer_[1] & 0x80)) return {};
        return Mmc3::cpu_mapping(a, memory, op);
    }
    void write_memory_register(std::uint16_t a, std::uint8_t value, std::uint64_t cycle,
                               CartridgeMemory& memory) override {
        if ((a & 0xe000) == 0x6000) {
            if (!(outer_[3] & 0x40)) {
                outer_[next_] = value;
                next_ = (next_ + 1) & 3;
            }
        } else {
            Mmc3::write_memory_register(a, value, cycle, memory);
        }
    }

private:
    void sync_state(StateArchive& state) override {
        Mmc3::sync_state(state);
        state.fields(outer_, next_);
        state.valid &= next_ < outer_.size();
    }

    std::array<std::uint8_t, 4> outer_{0, 0, 0x0f, 0};
    std::uint8_t next_{};
};

class HenggedianziMmc3Nrom final : public Mmc3WramOverlay<HenggedianziMmc3Nrom> {
public:
    using Mmc3WramOverlay::Mmc3WramOverlay;

    void power() override {
        Mmc3::power();
        chr_ = mode_ = prg_ = 0;
    }
    void reset() override { power(); }

    bool cpu_write(std::uint16_t a, std::uint8_t value, std::uint64_t) override {
        if ((a & 0xe000) != 0x6000) return false;
        if (overlay_writable()) {
            switch (a & 3) {
            case 0: chr_ = value >> 2; break;
            case 1: if (!(mode_ & 1)) mode_ = value; break;
            case 2: prg_ = value; break;
            }
        }
        return true;
    }

    std::size_t prg_index(std::uint16_t a) const override {
        if (prg_ & 2) {
            if (prg_ & 4) return bank_index(prg_ >> 4, 0x8000, a);
            return bank_index(prg_ >> 3, 0x4000, a);
        }
        const unsigned mask = 0x3f & ~(((mode_ & 0x10) ? 0x10 : 0) | ((mode_ & 2) ? 0x20 : 0));
        const unsigned base = ((mode_ & 0x40) >> 2) | ((mode_ & 4) << 3);
        return bank_index((prg_bank(a, 0x3f) & mask) | (base & ~mask), 0x2000, a);
    }
    std::size_t chr_index(std::uint16_t a) const override {
        if (prg_ & 2) return bank_index(chr_, 0x2000, a);
        const unsigned mask = mode_ & 0x20 ? 0x7f : 0xff;
        const unsigned base = (mode_ & 0x80) | ((mode_ & 8) << 5);
        return bank_index((chr_bank(a) & mask) | (base & ~mask), 0x400, a);
    }

private:
    void sync_state(StateArchive& state) override {
        Mmc3::sync_state(state);
        state.fields(chr_, mode_, prg_);
        state.valid &= chr_ < 0x40;
    }

    std::uint8_t chr_{}, mode_{}, prg_{};
};

}

std::span<const MapperRegistration> mmc3_bs110_registrations() {
    static constexpr MapperRegistration entries[]{
        {{391, 0}, "BS-110", make_mapper<Bs110>},
        {{392, 0}, "00202650", make_mapper<Pcb00202650>},
        {{393, 0}, "820720C", make_mapper<Bmc820720c>},
        {{401, 0}, "KC885", make_mapper<Kc885>},
        {{412, 0}, "Henggedianzi MMC3 + NROM", make_mapper<HenggedianziMmc3Nrom>},
    };
    return entries;
}

}
