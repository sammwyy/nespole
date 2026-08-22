#include "nes/board.hpp"
#include "nes/mapper_registry.hpp"
#include "nes/mmc3.hpp"
#include "nes/parallel_flash.hpp"
#include "nes/state_archive.hpp"

namespace nespole::nes {
namespace {

class FlashMmc3 : public Mmc3 {
public:
    void power() override {
        Mmc3::power();
        flash_.power();
    }

    std::optional<std::size_t> fixed_prg_ram_size() const override { return 0; }
    void configure_memory(CartridgeMemory& memory) const override { flash_.configure_memory(memory); }
    MemoryMapping cpu_mapping(std::uint16_t a, const CartridgeMemory&, MemoryOperation op) const override {
        if (a < 0x8000 || op == MemoryOperation::Write) return {};
        return {MemoryRegion::PrgFlash, prg_index(a)};
    }
    CpuBusValue cpu_peek(std::uint16_t a, CpuBusValue mapped) const override {
        if (a < 0x8000) return mapped;
        if (const auto id = flash_.read_id(a)) return {*id, 0xff};
        return {flash_.read_array(mapped.value), mapped.mask};
    }
    void write_memory_register(std::uint16_t a, std::uint8_t v, std::uint64_t cycle,
                               CartridgeMemory& memory) override {
        if (a < 0x8000) return;
        flash_.write(prg_index(a), v, memory);
        write_prg(a, v, cycle);
    }
    void clock_m2(std::uint64_t cycle) override {
        Mmc3::clock_m2(cycle);
        flash_.clock();
    }

protected:
    FlashMmc3(const RomHeader& header, ParallelFlash::Model model) : Mmc3(header), flash_(model) {}

    void sync_state(StateArchive& state) override {
        Mmc3::sync_state(state);
        flash_.sync_state(state);
    }

private:
    ParallelFlash flash_;
};

class HaradiusZero final : public CloneableMapper<HaradiusZero, FlashMmc3> {
public:
    explicit HaradiusZero(const RomHeader& header)
        : CloneableMapper(header, {header.submapper == 1 ? std::uint8_t{0x01} : std::uint8_t{0xc2},
                                   0xa4, 0x10000, 0x7fff, 0x5555, 0x2aaa, 1, true}) {}

    bool accepts_memory_layout(const RomHeader& header) const override {
        return header.prg_rom_size == ParallelFlash::capacity;
    }

    void write_prg(std::uint16_t a, std::uint8_t v, std::uint64_t cycle) override {
        if (submapper_ == 0) a = (a & 0xe000) | ((a >> 1) & 1);
        else if (a < 0xa000 || a >= 0xe000) a ^= 0x6000;
        Mmc3::write_prg(a, v, cycle);
    }
};

class HaratylerHgMp final : public CloneableMapper<HaratylerHgMp, FlashMmc3> {
public:
    explicit HaratylerHgMp(const RomHeader& header)
        : CloneableMapper(header, {0x37, 0x86, 0x10000, 0xfff, 0x555, 0x2aa, 1, true}) {
        chr_ram_size_ = 0x4000;
    }

    bool accepts_memory_layout(const RomHeader& header) const override {
        return header.prg_rom_size == ParallelFlash::capacity && !header.chr_rom_size;
    }

    void power() override {
        FlashMmc3::power();
        bank_ = 0;
    }
    std::size_t prg_index(std::uint16_t a) const override {
        const auto slot = (a >> 13) & 3;
        return bank_index(slot * 0x10 + (slot == 1 || slot == 2 ? bank_ : 0), 0x2000, a);
    }
    std::size_t chr_index(std::uint16_t a) const override { return bank_index(bank_ & 1, 0x2000, a); }

    void write_prg(std::uint16_t a, std::uint8_t, std::uint64_t cycle) override {
        switch (a & 0xe000) {
        case 0xa000: Mmc3::write_prg(0xa000, a & 1, cycle); break;
        case 0xc000:
            Mmc3::write_prg(0xc000, (a & 0xff) - 1, cycle);
            Mmc3::write_prg(0xc001, 0, cycle);
            Mmc3::write_prg((a & 0xff) == 0xff ? 0xe000 : 0xe001, 0, cycle);
            break;
        case 0xe000: bank_ = ((a & 2) << 2) | (a & 1); break;
        }
    }

private:
    void sync_state(StateArchive& state) override {
        FlashMmc3::sync_state(state);
        state.field(bank_);
        state.valid &= !(bank_ & ~9);
    }

    std::uint8_t bank_{};
};

class ImpactSoftIm1 final : public CloneableMapper<ImpactSoftIm1> {
public:
    using CloneableMapper::CloneableMapper;

    void power() override { bank_ = a12_ = irq_ = false; }
    std::size_t prg_index(std::uint16_t a) const override { return bank_index(bank_, 0x8000, a); }
    std::size_t chr_index(std::uint16_t a) const override { return bank_index(bank_, 0x2000, a); }
    void write_prg(std::uint16_t a, std::uint8_t, std::uint64_t) override {
        bank_ = a & 1;
        irq_ = false;
    }
    void ppu_bus(const PpuBusEvent& event) override {
        const bool high = event.address & 0x1000;
        if (a12_ && !high) irq_ = true;
        a12_ = high;
    }
    bool irq() const override { return irq_; }

private:
    void sync_state(StateArchive& state) override { state.fields(bank_, a12_, irq_); }

    bool bank_{}, a12_{}, irq_{};
};

}

std::span<const MapperRegistration> impact_soft_registrations() {
    static constexpr MapperRegistration entries[]{
        {{406, 0}, "Haradius Zero (AXR)", make_mapper<HaradiusZero>},
        {{406, 1}, "Haradius Zero (INL)", make_mapper<HaradiusZero>},
        {{451, 0}, "Haratyler HG/MP", make_mapper<HaratylerHgMp>},
        {{471, 0}, "Impact Soft IM1", make_mapper<ImpactSoftIm1>},
    };
    return entries;
}

}
