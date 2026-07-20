#pragma once

#include "nes/mapper.hpp"

namespace nespole::nes {

class Mmc5 final : public CloneableMapper<Mmc5> {
public:
    explicit Mmc5(const RomHeader&);
    void power() override;
    void reset() override;
    bool legacy_work_ram() const override { return true; }
    void configure_memory(CartridgeMemory&) const override;
    MemoryMapping cpu_mapping(std::uint16_t, const CartridgeMemory&, MemoryOperation) const override;
    MemoryMapping chr_mapping(std::uint16_t, const CartridgeMemory&, MemoryOperation) const override;
    MemoryMapping nametable_mapping(std::uint16_t, MemoryOperation) const override;
    std::optional<MemoryMapping> ppu_read_mapping(const PpuBusEvent&, const CartridgeMemory&) override;
    void write_memory_register(std::uint16_t, std::uint8_t, std::uint64_t, CartridgeMemory&) override;
    CpuBusValue cpu_peek(std::uint16_t, CpuBusValue) const override;
    CpuBusValue cpu_read(std::uint16_t, CpuBusValue) override;
    bool cpu_write(std::uint16_t, std::uint8_t, std::uint64_t) override;
    void ppu_bus(const PpuBusEvent&) override;
    void ppu_status_read(std::uint8_t) override;
    void clock_m2(std::uint64_t) override;
    bool irq() const override;
    float audio() const override;

private:
    struct Pulse {
        std::uint16_t period{}, timer{};
        std::uint8_t control{}, phase{}, length{}, envelope{}, divider{};
        bool restart{};
        void write(unsigned reg, std::uint8_t, bool enabled);
        void clock_timer();
        void clock_envelope_length();
        unsigned output() const;
        void sync(StateArchive&);
    };

    void sync_state(StateArchive&) override;
    void end_frame(bool acknowledge);
    void detect_scanline();
    void write_dac(std::uint8_t);
    std::size_t chr_offset(std::uint16_t, bool set_b) const;
    MemoryMapping map_chr(std::size_t, const CartridgeMemory&) const;

    bool legacy_ram_superset_, legacy_battery_;
    std::array<std::uint8_t, 5> prg_banks_{};
    std::array<std::uint16_t, 12> chr_banks_{};
    std::uint8_t prg_mode_{}, chr_mode_{}, protect1_{}, protect2_{}, exram_mode_{};
    std::uint8_t nametables_{}, fill_tile_{}, fill_color_{}, chr_high_{};
    bool chr_last_b_{}, tall_sprites_{}, substitutions_{};

    std::uint8_t split_control_{}, split_scroll_{}, split_bank_{}, split_origin_{};
    std::uint16_t split_tile_{};
    std::uint8_t extended_attr_{};
    bool split_active_{};

    std::uint8_t scanline_{}, irq_target_{}, read_run_{}, idle_m2_{};
    std::uint16_t last_read_{};
    bool in_frame_{}, irq_pending_{}, irq_enabled_{}, ppu_read_seen_{};
    std::uint8_t factor1_{}, factor2_{};

    std::array<Pulse, 2> pulses_{};
    std::uint16_t audio_divider_{};
    std::uint8_t pulse_enable_{}, dac_{};
    bool pcm_read_{}, pcm_irq_enable_{}, pcm_trip_{};
};

}
