#include "nes/board.hpp"
#include "nes/mapper_registry.hpp"
#include "nes/mmc1.hpp"
#include "nes/mmc3.hpp"
#include "nes/state_archive.hpp"

namespace nespole::nes {
namespace {

// Farid SLROM 8-in-1: MMC1 whose WRAM decode drives a 128 KiB outer PRG/CHR latch.
class FaridSlrom final : public CloneableMapper<FaridSlrom, Mmc1> {
public:
    using CloneableMapper::CloneableMapper;

    void power() override {
        Mmc1::power();
        outer_ = 0;
    }
    void reset() override { outer_ = 0; }
    bool legacy_work_ram() const override { return false; }

    MemoryMapping cpu_mapping(std::uint16_t a, const CartridgeMemory& memory, MemoryOperation op) const override {
        return a < 0x8000 ? MemoryMapping{} : Mmc1::cpu_mapping(a, memory, op);
    }

    void write_memory_register(std::uint16_t a, std::uint8_t value, std::uint64_t cycle,
                               CartridgeMemory& memory) override {
        if ((a & 0xe000) != 0x6000) return Mmc1::write_memory_register(a, value, cycle, memory);
        if (!(outer_ & 0x08) && ram_enabled()) outer_ = value & 0x78;
    }

protected:
    std::size_t map_prg_bank(std::size_t bank) const override { return (bank & 7) | (outer_ & 0x70) >> 1; }
    std::size_t map_chr_bank(std::size_t bank) const override { return (bank & 31) | (outer_ & 0x70) << 1; }

    void sync_state(StateArchive& state) override {
        Mmc1::sync_state(state);
        state.field(outer_);
        state.valid &= !(outer_ & ~0x78);
    }

private:
    std::uint8_t outer_{};
};

// BATMAP-000: MMC3 mirroring/IRQ with two 8 KiB PRG and two 4 KiB CHR selectors.
class Batmap000 final : public CloneableMapper<Batmap000, Mmc3> {
public:
    explicit Batmap000(const RomHeader& header) : CloneableMapper(header) {
        if (!header.chr_rom_size && header.format != RomFormat::Nes2)
            chr_ram_size_ = std::max<std::size_t>(chr_ram_size_, 0x8000);
    }

    void power() override {
        Mmc3::power();
        prg_.fill(0);
        chr_.fill(0);
    }
    bool legacy_work_ram() const override { return false; }

    std::size_t prg_index(std::uint16_t a) const override {
        const unsigned slot = (a >> 13) & 3;
        const std::size_t bank = slot == 0 ? 0 : slot == 3 ? 127 : prg_[slot - 1];
        return bank_index(bank, 0x2000, a);
    }
    std::size_t chr_index(std::uint16_t a) const override { return bank_index(chr_[(a >> 12) & 1], 0x1000, a); }

    MemoryMapping cpu_mapping(std::uint16_t a, const CartridgeMemory& memory, MemoryOperation op) const override {
        return a < 0x8000 ? MemoryMapping{} : Mmc3::cpu_mapping(a, memory, op);
    }

    void write_prg(std::uint16_t a, std::uint8_t value, std::uint64_t cycle) override {
        switch (a & 0xe001) {
        case 0x8000: chr_[value >> 7] = value & 0x07; return;
        case 0x8001: prg_[value >> 7] = value & 0x7f; return;
        default: Mmc3::write_prg(a, value, cycle);
        }
    }

protected:
    void sync_state(StateArchive& state) override {
        Mmc3::sync_state(state);
        state.fields(prg_, chr_);
        state.valid &= prg_[0] < 0x80 && prg_[1] < 0x80 && chr_[0] < 8 && chr_[1] < 8;
    }

private:
    std::array<std::uint8_t, 2> prg_{}, chr_{};
};

}

std::span<const MapperRegistration> homebrew_multicart_registrations() {
    static constexpr MapperRegistration entries[]{
        {{323, 0}, "Farid SLROM 8-in-1", make_mapper<FaridSlrom>},
        {{399, 0}, "BATMAP-000", make_mapper<Batmap000>},
    };
    return entries;
}

}
