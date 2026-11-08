#pragma once

#include "nes/mapper.hpp"

namespace nespole::nes {

class Mmc3 : public CloneableMapper<Mmc3> {
public:
    explicit Mmc3(const RomHeader& header);
    void power() override;
    std::size_t prg_index(std::uint16_t a) const override;
    std::size_t chr_index(std::uint16_t a) const override;
    void identify_rom(const RomHeader& header, std::span<const std::uint8_t> payload) override;
    void configure_memory(CartridgeMemory&) const override;
    MemoryMapping cpu_mapping(std::uint16_t, const CartridgeMemory&, MemoryOperation) const override;
    void write_memory_register(std::uint16_t, std::uint8_t, std::uint64_t, CartridgeMemory&) override;
    void write_prg(std::uint16_t a, std::uint8_t value, std::uint64_t) override;
    void clock_m2(std::uint64_t) override;
    void ppu_bus(const PpuBusEvent& event) override;
    Mirror mirror() const override { return mirror_; }
    bool irq() const override { return irq_; }
    bool ram_enabled() const override { return ram_enabled_; }
    bool ram_write_protected() const override { return ram_protected_; }
    bool legacy_work_ram() const override { return true; }

protected:
    enum class IrqRevision { Standard, Mmc3A, Nec, Ax5202p };
    enum class ZeroLatchIrq { Allow, Suppress };
    Mmc3(const RomHeader& header, IrqRevision revision, ZeroLatchIrq zero_latch_irq = ZeroLatchIrq::Allow);
    std::size_t prg_bank(std::uint16_t address, std::size_t last) const;
    unsigned chr_bank(std::uint16_t address) const;
    void clear_irq() { irq_ = false; }
    virtual unsigned prg_register_mask() const { return 0x3f; }
    void sync_state(StateArchive&) override;
    void restore_legacy(const LegacyMapperState&) override;

    std::array<std::uint32_t, 8> banks_{};
    std::uint32_t select_{};

private:
    enum Variant { Mmc6 = 1, FixedMirror, McAcc, Nec, T9552 };

    void clock_irq();
    void restore_legacy_mmc6_protection();
    unsigned mmc6_read_bit(std::uint16_t address) const;
    static MemoryMapping mmc6_ram_mapping(std::size_t offset, const CartridgeMemory&, MemoryAccess);

    unsigned chip_variant_;
    const IrqRevision irq_revision_;
    const ZeroLatchIrq zero_latch_irq_;
    Mirror mirror_{};
    std::uint32_t irq_counter_{}, irq_latch_{};
    std::uint8_t a12_low_m2_{}, acc_prescaler_{}, mmc6_protect_{}, scramble_{};
    bool reload_inhibit_{}, reload_glitch_{}, battery_{}, trainer_{};
    bool a12_{}, ram_enabled_{}, ram_protected_{}, irq_reload_{}, irq_enabled_{}, irq_{};
};

}
