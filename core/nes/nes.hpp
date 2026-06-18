#pragma once

#include "common/system.hpp"
#include "nes/apu.hpp"
#include "nes/cartridge.hpp"
#include "nes/cpu.hpp"
#include "nes/ppu.hpp"

#include <optional>
#include <utility>

namespace nespole::nes {

class Nes final : public System {
public:
    struct CpuBusWrite {
        std::uint16_t address;
        std::uint8_t value;
    };
    using CycleHook = std::function<void(std::uint64_t cycle, bool mapper_irq, std::optional<CpuBusWrite>)>;

    explicit Nes(ConsoleModel model = ConsoleModel::NES_NTSC) : model_(model) {}
    void set_cycle_hook(CycleHook hook) { cycle_hook_ = std::move(hook); }
    bool mapper_irq() const { return cart_.irq(); }
    bool load_rom(std::span<const std::uint8_t> image, std::string& error) override;
    bool load_patched_rom(std::span<const std::uint8_t> image, std::span<const std::uint8_t> original,
                          std::string& error) override;
    bool swap_cartridge(std::span<const std::uint8_t> image, std::string& error) override;
    unsigned dip_count() const override { return vs_.active() ? 8 : cart_.dip_count(); }
    std::uint32_t dip_value() const override { return vs_.active() ? vs_.dip_value() : cart_.dip_value(); }
    bool set_dip(std::uint32_t value) override { return vs_.active() ? vs_.set_dip(value) : cart_.set_dip(value); }
    bool vs_chr_bank() const { return vs_.chr_bank(); }
    bool vs_coin_counter_line() const { return vs_.coin_counter_line(); }
    // Reacquire after swapping cartridges or successfully loading a state.
    Peripheral* peripheral(PeripheralKind kind) { return cart_.peripheral(kind); }
    const Peripheral* peripheral(PeripheralKind kind) const { return cart_.peripheral(kind); }
    void power() override;
    void reset() override;
    void run_frame(const InstructionHook& before_instruction = {}) override;
    int width() const override { return Ppu::width; }
    int height() const override { return Ppu::height; }
    std::span<const std::uint8_t> framebuffer() const override { return ppu_.pixels; }
    std::span<const float> audio_samples() const override { return apu_.samples; }
    void set_input(unsigned port, std::uint16_t buttons) override;
    void set_arcade_input(std::uint8_t mask) override { vs_.set_input(mask); cart_.set_arcade_input(mask); }
    DebugState debug_state() const override;
    std::uint8_t peek(std::uint32_t address) const override;
    ConsoleModel model() const { return model_; }
    void step(Step unit) override;
    std::uint8_t debug_read(MemorySpace, std::uint32_t) const override;
    bool debug_write(MemorySpace, std::uint32_t, std::uint8_t) override;
    Disassembly disassemble(std::uint32_t address, const CpuWidths* widths = nullptr) const override;
    unsigned mapper() const override;
    std::array<unsigned, 4> prg_banks() const override;
    std::uint8_t cartridge_leds() const { return cart_.cartridge_leds(); }
    VideoDebug video_debug() const override;
    std::uint32_t palette_color(std::uint8_t index) const override;
    std::array<AudioChannel, 8> audio_channels() const override;
    void set_audio_mute(std::uint8_t mask) override { apu_.mute = mask; }
    void set_video_layers(bool background, bool sprites) override {
        ppu_.show_background = background;
        ppu_.show_sprites = sprites;
    }
    std::vector<std::uint8_t> save_state() const override;
    bool load_state(std::span<const std::uint8_t>, std::string& error) override;
    std::span<const std::uint8_t> battery_ram() const override;
    bool load_battery(std::span<const std::uint8_t>) override;
    std::size_t battery_file_size() const override;
    std::size_t battery_file_read_limit() const override;
    std::optional<std::uint64_t> battery_file_rom_key() const override;
    bool is_legacy_raw_battery_file(std::span<const std::uint8_t>) const override;
    std::vector<std::uint8_t> save_battery_file() const override;
    bool load_battery_file(std::span<const std::uint8_t> bytes) override;

private:
    friend struct StateArchive;
    friend struct MapperBusTestAccess;
    friend class Cpu;
    bool swap_cartridge(std::span<const std::uint8_t> image, std::span<const std::uint8_t> original,
                        std::string& error);
    void power_console();
    std::uint8_t read(std::uint16_t address);
    std::uint8_t decode_opcode(std::uint8_t value) const {
        return cart_.board_ ? cart_.board_->decode_opcode(value) : value;
    }
    void cpu_jumped() { if (cart_.board_) cart_.board_->cpu_jumped(); }
    void write(std::uint16_t address, std::uint8_t value);
    enum class BusSource { Cpu, Oam, Dmc };
    std::uint8_t bus_read(std::uint16_t address, BusSource source = BusSource::Cpu,
                          std::uint16_t halted = 0);
    void bus_write(std::uint16_t address, std::uint8_t value);
    void tick_ppu(bool sample_nmi = false);
    void finish_cycle(std::uint16_t address, std::optional<CpuBusWrite> write = std::nullopt);
    void dma(std::uint16_t halted);
    std::uint8_t controller(unsigned port) const;
    void step_cpu();
    bool irq() const { return apu_.irq() || cart_.irq(); }
    bool nmi() const { return nmi_pending_; }
    void clear_nmi() { nmi_pending_ = false; }
    std::uint64_t cycles() const { return cycles_; }

    ConsoleModel model_;
    Cartridge cart_;
    Cpu cpu_;
    Ppu ppu_;
    Apu apu_;
    VsSystem vs_;
    std::array<std::uint8_t, 2048> ram_{};
    std::array<std::uint8_t, 2> input_{}, latched_input_{};
    std::array<unsigned, 2> shift_delay_{};
    bool strobe_{}, strobed_{}, nmi_line_{}, nmi_pending_{};
    bool dma_pending_{};
    std::uint8_t dma_page_{}, data_bus_{}, internal_bus_{};
    std::uint64_t cycles_{};
    std::uint64_t rom_identity_{};
    CycleHook cycle_hook_;
};

}
