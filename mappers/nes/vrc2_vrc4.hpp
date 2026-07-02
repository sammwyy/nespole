#pragma once

#include "nes/mapper.hpp"
#include "nes/vrc_irq.hpp"

#include <optional>

namespace nespole::nes {

struct VrcPins {
    std::uint16_t a0, a1;

    constexpr unsigned select(std::uint16_t address) const {
        return unsigned((address & a0) != 0) | (unsigned((address & a1) != 0) << 1);
    }
};

enum class VrcChip { Vrc2, Vrc2a, Vrc4 };
enum class VrcMicrowire { Disabled, Ground, Loopback };
enum class VrcIrqWiring { Standard, ClearOnly, Scanline };

struct VrcBoard {
    VrcPins pins;
    VrcChip chip;
    VrcMicrowire microwire{VrcMicrowire::Disabled};
    bool external_wram{};
    VrcIrqWiring irq_wiring{VrcIrqWiring::Standard};
    bool mirror_on_reg1{};
};

class Vrc2Vrc4 : public CloneableMapper<Vrc2Vrc4> {
public:
    Vrc2Vrc4(const RomHeader& header, VrcBoard board);
    void reset() override;
    bool accepts_memory_layout(const RomHeader& header) const override;
    std::size_t prg_index(std::uint16_t a) const override;
    std::size_t chr_index(std::uint16_t a) const override;
    MemoryMapping cpu_mapping(std::uint16_t a, const CartridgeMemory& memory, MemoryOperation op) const override;
    CpuBusValue cpu_peek(std::uint16_t a, CpuBusValue mapped) const override;
    void write_memory_register(std::uint16_t a, std::uint8_t value, std::uint64_t cycle,
                               CartridgeMemory& memory) override;
    void write_prg(std::uint16_t a, std::uint8_t value, std::uint64_t) override;
    void clock_m2(std::uint64_t) override;
    bool irq() const override { return irq_.pending(); }
    Mirror mirror() const override { return mirror_; }
    bool ram_enabled() const override { return !vrc4() || board_.external_wram || wram_enabled_; }
    bool legacy_work_ram() const override { return legacy_wram_ || wram_size_ != 0; }

protected:
    void sync_state(StateArchive&) override;
    void reset_irq();
    std::size_t prg_bank(std::uint16_t a, std::size_t last_bank) const;
    unsigned write_chr_bank(std::uint16_t a, std::uint8_t value, unsigned high_mask);
    std::array<std::uint8_t, 2> prg_banks_{};
    std::array<std::uint16_t, 8> chr_banks_{};

private:
    struct IrqWrite {
        unsigned reg;
        std::uint8_t value;
    };

    bool vrc4() const { return board_.chip == VrcChip::Vrc4; }
    bool has_microwire_fallback() const { return !wram_size_ && board_.microwire != VrcMicrowire::Disabled; }

    VrcBoard board_;
    std::size_t wram_size_;
    bool legacy_wram_{}, legacy_vrc2_mirroring_{};
    Mirror mirror_{};
    bool swap_prg_{}, wram_enabled_{}, microwire_latch_{};
    VrcIrq irq_;
    std::optional<IrqWrite> irq_write_;
};

}
