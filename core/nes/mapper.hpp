#pragma once

#include "nes/cartridge_memory.hpp"
#include "nes/expansion_audio.hpp"
#include "nes/peripheral.hpp"
#include "nes/rom_header.hpp"

#include <array>
#include <limits>
#include <memory>
#include <string_view>

namespace nespole::nes {

class FdsDisk;
struct StateArchive;

enum class Mirror { Horizontal, Vertical, Lower, Upper, Four };

struct CpuBusValue {
    std::uint8_t value{}, mask{};  // One mask bit per driven data pin.

    std::uint8_t resolve(std::uint8_t open_bus) const {
        return (value & mask) | (open_bus & ~mask);
    }
};

enum class PpuBusPhase { Address, Read, Write };
enum class PpuFetch {
    None, CpuData, BackgroundNametable, BackgroundAttribute, BackgroundPattern,
    SpriteDummy, SpritePattern, DummyNametable,
};

struct PpuBusEvent {
    std::uint16_t address;
    PpuBusPhase phase;
    PpuFetch fetch;
    std::uint64_t dots;
    int scanline, dot;
};

struct LegacyMapperState {
    Mirror mirror{};
    unsigned bank{}, select{}, shift{}, control{};
    std::array<unsigned, 8> banks{};
    std::uint64_t last_serial_write{}, a12_low_since{};
    bool a12{}, latch0{}, latch1{}, ram_enable{}, ram_protect{};
    unsigned irq_counter{}, irq_latch{};
    bool irq_reload{}, irq_enable{}, irq{};
};

class Mapper {
public:
    explicit Mapper(const RomHeader& header);
    virtual ~Mapper() = default;
    virtual std::unique_ptr<Mapper> clone() const = 0;

    virtual void power() {}
    virtual void power(CartridgeMemory&) { power(); }
    virtual void reset() {}
    virtual std::optional<std::uint16_t> power_on_entry() const { return std::nullopt; }
    virtual bool uses_header_ram() const { return true; }
    std::size_t chr_ram_capacity() const { return chr_ram_size_; }
    virtual std::uint8_t cartridge_leds() const { return 0; }
    virtual unsigned dip_count() const { return 0; }
    std::uint32_t dip_value() const { return dip_value_; }
    virtual void set_arcade_input(std::uint8_t) {}
    virtual bool console_audio_enabled() const { return true; }
    virtual bool apu_audio_enabled() const { return true; }
    bool set_dip(std::uint32_t value) {
        const auto bits = dip_count();
        if (!bits || (bits < std::numeric_limits<std::uint32_t>::digits && value >> bits)) return false;
        dip_value_ = value;
        return true;
    }
    // Devices are mutable board-owned state and must be copied with the board by clone().
    virtual const Peripheral* peripheral(PeripheralKind) const { return nullptr; }
    virtual std::uint8_t expansion_port_read(unsigned) const { return 0; }
    // Open-bus bits ($E0) that the expansion device drives instead.
    virtual std::uint8_t expansion_port_driven_bits(unsigned) const { return 0; }
    virtual void expansion_port_read_strobe(unsigned) {}
    virtual bool take_reset_request() { return false; }
    virtual FdsDisk* fds_disk() { return nullptr; }
    virtual const FdsDisk* fds_disk() const { return nullptr; }
    virtual std::size_t prg_index(std::uint16_t a) const { return a & 0x7fff; }
    virtual std::size_t chr_index(std::uint16_t a) const { return a; }
    virtual bool accepts_memory_layout(const RomHeader& header) const {
        return header.prg_rom_size >= 8192 && header.prg_rom_size % 8192 == 0;
    }
    virtual std::string_view rom_payload_error(std::span<const std::uint8_t>) const { return {}; }
    virtual void identify_rom(const RomHeader&, std::span<const std::uint8_t>) {}
    virtual void configure_memory(CartridgeMemory&) const {}
    virtual bool load_trainer(std::span<const std::uint8_t, RomHeader::trainer_size>) { return false; }
    virtual std::string_view misc_rom_layout_error(unsigned, std::size_t) const { return {}; }
    virtual void load_misc_rom(std::span<const std::uint8_t>) {}
    virtual void battery_loaded(CartridgeMemory&) {}
    virtual std::optional<std::uint16_t> power_on_cpu(std::span<std::uint8_t>) const { return std::nullopt; }
    virtual bool inhibit_frame_irq_on_power() const { return false; }
    virtual std::optional<std::size_t> fixed_prg_ram_size() const { return std::nullopt; }
    virtual bool overrides_cpu_ram_mirrors(std::uint16_t) const { return false; }
    virtual bool overrides_apu_test_window() const { return false; }
    virtual MemoryMapping cpu_mapping(std::uint16_t, const CartridgeMemory&, MemoryOperation) const;
    virtual MemoryMapping chr_mapping(std::uint16_t, const CartridgeMemory&, MemoryOperation) const;
    virtual MemoryMapping nametable_mapping(std::uint16_t, MemoryOperation) const;
    virtual void write_memory_register(std::uint16_t a, std::uint8_t v, std::uint64_t cycle, CartridgeMemory&) {
        if (a >= 0x8000) write_prg(a, v, cycle);
    }
    virtual void write_prg(std::uint16_t, std::uint8_t, std::uint64_t) {}
    // A real cartridge-space read can change the bank before the bus value is resolved.
    virtual void cpu_read_strobe(std::uint16_t) {}
    // Cartridge-space reads ($4020+). The default value is mapped PRG/WRAM or floating bus.
    virtual CpuBusValue cpu_peek(std::uint16_t, CpuBusValue mapped) const { return mapped; }
    virtual std::uint8_t cpu_open_bus(std::uint8_t bus) const { return bus; }
    virtual std::uint8_t decode_opcode(std::uint8_t value) const { return value; }
    virtual void cpu_jumped() {}
    virtual std::uint8_t decode_pattern(std::uint8_t value) const { return value; }
    virtual std::uint8_t video_dma_control() const { return 0; }
    virtual bool extended_ppu_register(std::uint16_t) const { return false; }
    virtual void write_extended_ppu(std::uint16_t, std::uint8_t) {}
    virtual void ppu_hsync(bool) {}
    virtual CpuBusValue cpu_read(std::uint16_t address, CpuBusValue mapped) {
        return cpu_peek(address, mapped);
    }
    virtual CpuBusValue cpu_read_with_open_bus(std::uint16_t address, CpuBusValue mapped, std::uint8_t) {
        return cpu_read(address, mapped);
    }
    // Observe all writes. Return true to suppress the default cartridge write, not writes to NES devices.
    virtual bool cpu_write(std::uint16_t, std::uint8_t, std::uint64_t) { return false; }
    // Once at the end of each CPU cycle, including DMA halt, alignment and transfers.
    virtual void clock_m2(std::uint64_t) {}
    virtual void clock_m2(std::uint64_t cycle, CartridgeMemory&) { clock_m2(cycle); }
    virtual void clock_m2(std::uint64_t cycle, CartridgeMemory& memory, std::uint16_t) { clock_m2(cycle, memory); }
    virtual void chr_read(std::uint16_t) {}
    // Pin address before any memory access; only Read and Write denote external strobes.
    virtual void ppu_bus(const PpuBusEvent&) {}
    virtual void ppu_bus(const PpuBusEvent& event, CartridgeMemory&) { ppu_bus(event); }
    // Rendering substitutions apply to strobed reads, never debugger peeks or PPUDATA writes.
    virtual std::optional<MemoryMapping> ppu_read_mapping(const PpuBusEvent&, const CartridgeMemory&) {
        return std::nullopt;
    }
    virtual void ppu_status_read(std::uint8_t) {}
    // Expansion audio output, in APU pulse units (see ExpansionAudioLevel). Sampled at
    // 48 kHz after that cycle's clock_m2, so chip state must advance in clock_m2.
    virtual float audio() const { return 0.f; }
    virtual float sample_audio() { return audio(); }
    // Active IRQ level, sampled by the CPU at its normal instruction polling points.
    virtual bool irq() const { return false; }
    virtual bool poll_nmi() { return false; }
    virtual Mirror mirror() const { return initial_mirror_; }
    virtual bool ram_enabled() const { return true; }
    virtual bool ram_write_protected() const { return false; }
    virtual bool legacy_work_ram() const { return false; }
    virtual std::size_t legacy_work_ram_size(const RomHeader&) const;
    virtual bool bus_conflicts() const { return false; }

protected:
    friend struct StateArchive;
    virtual std::uint16_t state_version() const { return 1; }
    virtual void sync_state(StateArchive&) {}
    virtual void restore_legacy(const LegacyMapperState&) {}

    unsigned submapper_{};
    Mirror initial_mirror_{};
    std::size_t prg_size_{}, chr_ram_size_{};

private:
    std::uint32_t dip_value_{};
};

template<class Board, class Base = Mapper>
class CloneableMapper : public Base {
public:
    using Base::Base;
    std::unique_ptr<Mapper> clone() const override {
        return std::make_unique<Board>(static_cast<const Board&>(*this));
    }
};

}
