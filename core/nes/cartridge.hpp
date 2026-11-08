#pragma once

#include "nes/fds_disk.hpp"
#include "nes/mapper.hpp"
#include "nes/nsf.hpp"

#include <string>

namespace nespole::nes {

class Cartridge {
public:
    Cartridge() = default;
    Cartridge(const Cartridge&);
    Cartridge& operator=(const Cartridge&);
    Cartridge(Cartridge&&) noexcept = default;
    Cartridge& operator=(Cartridge&&) noexcept = default;

    bool load(std::span<const std::uint8_t> image, std::string& error, std::span<const std::uint8_t> original = {});
    bool load_fds(FdsDisk disk, std::span<const std::uint8_t> bios, std::string& error);
    bool load_nsf(NsfHeader nsf, bool pal_mode, std::string& error);
    void power();
    void reset();
    bool loaded() const { return bool(board_); }
    std::uint8_t cartridge_leds() const { return board_ ? board_->cartridge_leds() : 0; }
    FdsDisk* fds_disk() { return board_ ? board_->fds_disk() : nullptr; }
    const FdsDisk* fds_disk() const { return board_ ? board_->fds_disk() : nullptr; }
    unsigned dip_count() const { return board_ ? board_->dip_count() : 0; }
    std::uint32_t dip_value() const { return board_ ? board_->dip_value() : 0; }
    bool set_dip(std::uint32_t value) { return board_ && board_->set_dip(value); }
    void set_arcade_input(std::uint8_t mask) { if (board_) board_->set_arcade_input(mask); }
    bool console_audio_enabled() const { return !board_ || board_->console_audio_enabled(); }
    bool apu_audio_enabled() const { return !board_ || board_->apu_audio_enabled(); }
    bool overrides_cpu_ram(std::uint16_t a) const {
        return a >= 0x0800 && a < 0x2000 && board_ && board_->overrides_cpu_ram_mirrors(a);
    }
    bool overrides_apu_test(std::uint16_t a) const {
        return a >= 0x4018 && a < 0x4020 && board_ && board_->overrides_apu_test_window();
    }
    const Peripheral* peripheral(PeripheralKind kind) const { return board_ ? board_->peripheral(kind) : nullptr; }
    Peripheral* peripheral(PeripheralKind kind) {
        return const_cast<Peripheral*>(static_cast<const Cartridge&>(*this).peripheral(kind));
    }
    std::uint8_t expansion_port_read(unsigned port) const {
        return board_ ? board_->expansion_port_read(port) : 0;
    }
    std::uint8_t expansion_port_driven_bits(unsigned port) const {
        return board_ ? board_->expansion_port_driven_bits(port) : 0;
    }
    CpuBusValue read_cpu(std::uint16_t address, std::uint8_t open_bus = 0);
    CpuBusValue peek_cpu(std::uint16_t address) const;
    std::uint8_t cpu_open_bus(std::uint8_t bus) const { return board_ ? board_->cpu_open_bus(bus) : bus; }
    void write_cpu(std::uint16_t address, std::uint8_t value, std::uint64_t cycle);
    void clock_m2(std::uint64_t cycle, std::uint16_t address = 0);
    std::uint8_t read_chr(std::uint16_t address, std::span<const std::uint8_t> ciram = {},
                          std::uint8_t open_bus = 0);
    void write_chr(std::uint16_t address, std::uint8_t value, std::span<std::uint8_t> ciram = {});
    unsigned nametable(std::uint16_t address) const;
    std::uint8_t read_nametable(std::uint16_t address, std::span<const std::uint8_t> ciram,
                                std::uint8_t open_bus = 0) const;
    bool write_nametable(std::uint16_t address, std::uint8_t value, std::span<std::uint8_t> ciram);
    void ppu_bus(const PpuBusEvent& event);
    void ppu_hsync(bool rendering) { if (board_) board_->ppu_hsync(rendering); }
    std::uint8_t read_ppu(const PpuBusEvent& event, std::span<const std::uint8_t> ciram,
                          std::uint8_t open_bus = 0);
    void ppu_status_read(std::uint8_t value) { if (board_) board_->ppu_status_read(value); }
    bool irq() const { return board_ && board_->irq(); }
    bool poll_nmi() { return board_ && board_->poll_nmi(); }
    float audio() const { return board_ ? board_->audio() : 0.f; }
    float sample_audio() { return board_ ? board_->sample_audio() : 0.f; }

private:
    friend class Nes;
    friend struct StateArchive;
    friend struct MapperBusTestAccess;
    CpuBusValue mapped_cpu(std::uint16_t address) const;
    std::uint8_t peek_chr(std::uint16_t address, std::span<const std::uint8_t> ciram) const;
    bool write_pattern(std::uint16_t address, std::uint8_t value, std::span<std::uint8_t> ciram);
    bool write_ram(std::uint16_t address, std::uint8_t value);

    CartridgeMemory memory_;
    std::unique_ptr<Mapper> board_;
    unsigned mapper_{};
};

}
