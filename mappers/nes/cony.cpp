#include "nes/board.hpp"
#include "nes/mapper_registry.hpp"
#include "nes/state_archive.hpp"

namespace nespole::nes {
namespace {

constexpr std::size_t nc88_ram_size = 0x8000;

unsigned cony_variant(const RomHeader& header) {
    if (header.format != RomFormat::INes || header.mapper != 83) return header.submapper;
    // NintendulatorNRS recognizes padded N-C88 dumps at 1 MiB and NC-24 at 512 KiB.
    if (header.chr_rom_size >= 0x100000) return 2;
    if (header.chr_rom_size >= 0x80000) return 1;
    // NESdev documents the 256 KiB PRG + 256 KiB CHR battery board as N-C88.
    if (header.battery && header.prg_rom_size == 0x40000 && header.chr_rom_size == 0x40000) return 2;
    return 0;
}

class Cony final : public CloneableMapper<Cony> {
public:
    explicit Cony(const RomHeader& header) : CloneableMapper(header), variant_(cony_variant(header)),
        yoko_(header.mapper == 264), unflagged_nc88_(header.format == RomFormat::INes && variant_ == 2 &&
                                                    !header.battery) { power(); }

    void power() override {
        prg_.fill(0);
        chr_.fill(0);
        scratch_.fill(0);
        base_ = mode_ = 0;
        counter_ = 0;
        ppu_clock_ = a12_ = counting_ = irq_ = false;
    }

    unsigned dip_count() const override { return 2; }

    std::size_t legacy_work_ram_size(const RomHeader& header) const override {
        if (variant_ == 2) return header.battery ? nc88_ram_size : 0;
        return Mapper::legacy_work_ram_size(header);
    }

    void configure_memory(CartridgeMemory& memory) const override {
        if (unflagged_nc88_) memory.add_board_region(MemoryRegion::Board, nc88_ram_size, true);
    }

    Mirror mirror() const override {
        constexpr Mirror modes[]{Mirror::Vertical, Mirror::Horizontal, Mirror::Lower, Mirror::Upper};
        return modes[mode_ & 3];
    }

    std::size_t prg_index(std::uint16_t a) const override {
        const unsigned base = (base_ & (variant_ >= 2 ? 0x3f : 0xff)) << 1;
        const unsigned mask = yoko_ || variant_ == 3 ? 0x0f : 0x1f;
        const unsigned slot = (a >> 13) & 3;
        if (a < 0x8000) return bank_index((base & ~mask) | (prg_[3] & mask), 0x2000, a);
        if (mode_ & 0x10)
            return bank_index((base & ~mask) | (slot == 3 ? mask : prg_[slot] & mask), 0x2000, a);
        const unsigned bank = !(mode_ & 8) && a >= 0xc000 ? (base | mask) & ~1u : base;
        return bank_index(bank | (slot & 1), 0x2000, a);
    }

    std::size_t chr_index(std::uint16_t a) const override {
        if (yoko_ || variant_ == 1) {
            constexpr unsigned pins[]{0, 1, 6, 7};
            return bank_index(chr_[pins[a >> 11]], 0x800, a);
        }
        const unsigned outer = variant_ == 2 ? (base_ & 0x30) << 4 :
                               variant_ == 3 ? (base_ & 0xc0) << 2 : 0;
        return bank_index(outer | chr_[a >> 10], 0x400, a);
    }

    MemoryMapping cpu_mapping(std::uint16_t a, const CartridgeMemory& memory, MemoryOperation op) const override {
        if (a < 0x6000 || a >= 0x8000) return Mapper::cpu_mapping(a, memory, op);
        if (variant_ == 2) {
            const auto region = unflagged_nc88_ ? MemoryRegion::Board : MemoryRegion::PrgNvram;
            const auto size = memory.bytes(region).size();
            if (!size) return {};
            return {region, bank_index(base_ >> 6, 0x2000, a) % size, MemoryAccess::ReadWrite};
        }
        if (!(mode_ & 0x40)) return {};
        return {MemoryRegion::PrgRom, prg_index(a) % prg_size_, MemoryAccess::Read};
    }

    CpuBusValue cpu_peek(std::uint16_t a, CpuBusValue mapped) const override {
        if ((a & 0xf000) != 0x5000) return mapped;
        if (a & scratch_select()) return {scratch_[a & 3], 0xff};
        return {std::uint8_t(dip_value()), 3};
    }

    void write_memory_register(std::uint16_t a, std::uint8_t value, std::uint64_t cycle,
                               CartridgeMemory& memory) override {
        if ((a & 0xf000) == 0x5000 && (a & scratch_select())) scratch_[a & 3] = value;
        else Mapper::write_memory_register(a, value, cycle, memory);
    }

    void write_prg(std::uint16_t a, std::uint8_t value, std::uint64_t) override {
        if (yoko_) a = (a & ~0x0300) | ((a >> 2) & 0x0300);
        switch (a & 0x8300) {
        case 0x8000: base_ = value; break;
        case 0x8100: mode_ = value; break;
        case 0x8200:
            if (a & 1) {
                counter_ = (counter_ & 0xff) | (value << 8);
                counting_ = mode_ & 0x80;
            } else {
                counter_ = (counter_ & 0xff00) | value;
                irq_ = false;
            }
            break;
        case 0x8300:
            if (!(a & 0x10)) prg_[a & 3] = value;
            else if (!(a & 8)) chr_[a & 7] = value;
            else ppu_clock_ = value != 0;
            break;
        }
    }

    void clock_m2(std::uint64_t) override {
        if (!ppu_clock_) clock_irq();
    }

    void ppu_bus(const PpuBusEvent& event) override {
        const bool high = event.address & 0x1000;
        if (ppu_clock_ && high && !a12_) clock_irq();
        a12_ = high;
    }

    bool irq() const override { return irq_; }

protected:
    void sync_state(StateArchive& state) override {
        state.fields(prg_, chr_, scratch_, base_, mode_, counter_, ppu_clock_, a12_, counting_, irq_);
    }

private:
    unsigned scratch_select() const { return yoko_ ? 0x400 : 0x100; }

    void clock_irq() {
        if (!counting_ || !counter_) return;
        if (mode_ & 0x20) --counter_;
        else ++counter_;
        if (!counter_) {
            counting_ = false;
            irq_ = true;
        }
    }

    const unsigned variant_;
    const bool yoko_, unflagged_nc88_;
    std::array<std::uint8_t, 4> prg_{}, scratch_{};
    std::array<std::uint8_t, 8> chr_{};
    std::uint8_t base_{}, mode_{};
    std::uint16_t counter_{};
    bool ppu_clock_{}, a12_{}, counting_{}, irq_{};
};

}

std::span<const MapperRegistration> cony_registrations() {
    static constexpr MapperRegistration entries[]{
        {{83, 0}, "Cony", make_mapper<Cony>},
        {{83, 1}, "Cony NC-24", make_mapper<Cony>},
        {{83, 2}, "Cony N-C88", make_mapper<Cony>},
        {{83, 3}, "Cony N-C44", make_mapper<Cony>},
        {{264, 0}, "Yoko NC-14", make_mapper<Cony>},
    };
    return entries;
}

}
