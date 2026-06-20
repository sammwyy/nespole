#pragma once

#include "nes/mapper.hpp"

namespace nespole::nes {

class Mmc1 : public CloneableMapper<Mmc1> {
public:
    explicit Mmc1(const RomHeader& header);
    void power() override;
    void configure_memory(CartridgeMemory&) const override;
    std::size_t prg_index(std::uint16_t a) const override;
    std::size_t chr_index(std::uint16_t a) const override;
    MemoryMapping cpu_mapping(std::uint16_t, const CartridgeMemory&, MemoryOperation) const override;
    void write_prg(std::uint16_t a, std::uint8_t value, std::uint64_t cycle) override;
    void ppu_bus(const PpuBusEvent& event) override { a12_ = event.address & 0x1000; }
    Mirror mirror() const override;
    bool ram_enabled() const override;
    bool legacy_work_ram() const override { return true; }

protected:
    virtual std::size_t map_prg_bank(std::size_t bank) const;
    virtual std::size_t map_chr_bank(std::size_t bank) const { return bank; }
    void sync_state(StateArchive&) override;
    void restore_legacy(const LegacyMapperState&) override;
    unsigned active_chr() const { return banks_[(control_ & 16) && a12_ ? 1 : 0]; }
    unsigned prg_bank(std::uint16_t a, unsigned selected, unsigned fixed_last) const;
    void set_register(unsigned reg, std::uint8_t value);
    std::array<std::uint32_t, 3> banks_{};
    std::uint32_t control_{};

private:
    bool outer_banked() const { return prg_size_ == 0x80000 && chr_size_ == 0x2000; }
    const std::size_t chr_size_, work_ram_size_;
    const bool mmc1a_, trainer_;
    std::uint64_t last_serial_write_{};
    std::uint32_t shift_{};
    bool a12_{}, ram_enabled_{};
};

}
