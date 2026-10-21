#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

namespace nespole::nes {

struct PpuBusEvent;
struct StateArchive;

class OneBus {
public:
    enum class Profile { Vt02Vt03, Vt32, Vt369 };

    explicit OneBus(unsigned wiring, Profile profile = Profile::Vt02Vt03);
    void reset();
    static bool extended_ppu_register(std::uint16_t address);
    bool write(std::uint16_t address, std::uint8_t value);
    std::size_t prg_address(std::uint16_t address) const;
    std::size_t prg_address(std::uint16_t address, unsigned inner) const;
    std::size_t chr_address(std::uint16_t address) const;
    std::size_t chr_address(std::uint16_t address, unsigned inner) const;
    std::uint16_t chr_inner_address(std::uint16_t address) const;
    std::uint8_t opcode(std::uint8_t value) const;
    std::uint8_t pattern(std::uint8_t value) const;
    void cpu_jumped() { opcode_encrypted_ = next_opcode_encrypted_; }
    std::uint8_t mapper_configuration() const { return mapper_configuration_; }
    void ppu_bus(const PpuBusEvent&);
    void hsync(bool rendering);
    void clock_m2();
    bool irq() const { return irq_; }
    bool horizontal() const { return horizontal_; }
    bool mmc3_forwarding() const { return !(prg_control_ & 8); }
    std::uint8_t outer() const { return outer_; }
    std::uint8_t port23() const { return port23_; }
    std::uint8_t port_modes() const { return port_modes_; }
    std::uint8_t dma_control() const { return dma_control_; }
    void sync_state(StateArchive&);

private:
    static std::uint16_t canonical_ppu_address(std::uint16_t address);
    void clock_irq(bool signal = true);

    unsigned wiring_;
    Profile profile_;
    std::array<std::uint8_t, 3> prg_{};
    std::array<std::uint8_t, 6> chr_{};
    std::uint8_t outer_{}, prg_middle_{}, prg_control_{}, chr_intermediate_{}, chr_middle_{}, select_{};
    std::uint8_t encryption_{}, port_modes_{}, port23_{}, dma_control_{};
    std::uint8_t mapper_configuration_{}, outer_high_{};
    bool outer_a27_{}, opcode_encrypted_{}, next_opcode_encrypted_{}, pattern_encrypted_{};
    std::uint8_t irq_latch_{}, irq_count_{}, a12_low_m2_{};
    bool horizontal_{}, a12_{}, irq_reload_{}, irq_enabled_{}, irq_{};
};

}
