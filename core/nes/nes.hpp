#pragma once

#include "common/system.hpp"
#include "nes/apu.hpp"
#include "nes/cartridge.hpp"
#include "nes/controllers.hpp"
#include "nes/cpu.hpp"
#include "nes/ppu.hpp"

#include <optional>
#include <utility>

namespace nespole::nes {

enum class RamInitPattern : std::uint8_t { Zeros = 0, Ones = 1, HardwareStripe = 2 };

struct NesQuirks {
    bool dmc_sample_duplication{};
    bool oam_decay{};
    bool ppu_2000_scroll_glitch{};
    RamInitPattern ram_init{RamInitPattern::Zeros};
    std::uint8_t ppu_phase{};
};

ConsoleModel recommended_nes_model(std::span<const std::uint8_t> image,
                                   ConsoleModel fallback = ConsoleModel::NES_NTSC);

class Nes final : public System {
public:
    struct CpuBusWrite {
        std::uint16_t address;
        std::uint8_t value;
    };
    using CycleHook = std::function<void(std::uint64_t cycle, bool mapper_irq, std::optional<CpuBusWrite>)>;

    explicit Nes(ConsoleModel model = ConsoleModel::NES_NTSC) : model_(model) {
        ppu_.pal_ = model == ConsoleModel::NES_PAL;
        ppu_.dendy_ = model == ConsoleModel::Dendy;
        apu_.set_region(model == ConsoleModel::NES_PAL, model == ConsoleModel::Dendy);
    }
    ConsoleModel console_model() const override { return model_; }
    double frame_rate() const override {
        return (model_ == ConsoleModel::NES_PAL || model_ == ConsoleModel::Dendy) ? 50.006978 : 60.098814;
    }
    void set_cycle_hook(CycleHook hook) { cycle_hook_ = std::move(hook); }
    bool mapper_irq() const { return cart_.irq(); }
    bool load_rom(std::span<const std::uint8_t> image, std::string& error) override;
    bool load_patched_rom(std::span<const std::uint8_t> image, std::span<const std::uint8_t> original,
                          std::string& error) override;
    bool swap_cartridge(std::span<const std::uint8_t> image, std::string& error) override;
    unsigned dip_count() const override { return dual_.sub ? 16 : (vs_.active() ? 8 : cart_.dip_count()); }
    std::uint32_t dip_value() const override {
        if (dual_.sub) return vs_.dip_value() | (std::uint32_t(dual_.sub->vs_.dip_value()) << 8);
        return vs_.active() ? vs_.dip_value() : cart_.dip_value();
    }
    bool set_dip(std::uint32_t value) override {
        if (dual_.sub) {
            if (value > 0xffff) return false;
            return vs_.set_dip(value & 0xff) && dual_.sub->vs_.set_dip((value >> 8) & 0xff);
        }
        return vs_.active() ? vs_.set_dip(value) : cart_.set_dip(value);
    }
    bool vs_chr_bank() const { return vs_.chr_bank(); }
    bool vs_coin_counter_line() const { return vs_.coin_counter_line(); }
    bool set_fds_bios(std::span<const std::uint8_t> bios, std::string& error) override;
    bool has_fds_bios() const override { return fds_bios_.has_value(); }
    bool is_fds() const override { return cart_.fds_disk() != nullptr; }
    unsigned disk_side_count() const override {
        return cart_.fds_disk() ? cart_.fds_disk()->side_count() : 0;
    }
    std::optional<unsigned> inserted_disk_side() const override {
        return cart_.fds_disk() ? cart_.fds_disk()->inserted_side() : std::nullopt;
    }
    bool insert_disk_side(unsigned side) override {
        return cart_.fds_disk() && cart_.fds_disk()->insert_side(side);
    }
    bool insert_disk() override {
        return cart_.fds_disk() && cart_.fds_disk()->insert();
    }
    bool eject_disk() override {
        return cart_.fds_disk() && cart_.fds_disk()->eject();
    }
    bool disk_dirty() const override {
        return cart_.fds_disk() && cart_.fds_disk()->dirty();
    }
    FdsDisk* fds_disk() { return cart_.fds_disk(); }
    const FdsDisk* fds_disk() const { return cart_.fds_disk(); }
    // Reacquire after swapping cartridges or successfully loading a state.
    Peripheral* peripheral(PeripheralKind kind) { return cart_.peripheral(kind); }
    const Peripheral* peripheral(PeripheralKind kind) const { return cart_.peripheral(kind); }
    std::span<const std::uint8_t> datach_base_eeprom() const;
    bool load_datach_base_eeprom(std::span<const std::uint8_t>);
    void power() override;
    void reset() override;
    void run_frame(const InstructionHook& before_instruction = {}) override;
    int width() const override { return dual_.sub ? Ppu::width * 2 : Ppu::width; }
    int height() const override { return Ppu::height; }
    std::span<const std::uint8_t> framebuffer() const override {
        return dual_.sub ? std::span<const std::uint8_t>(dual_.combined_pixels) : std::span<const std::uint8_t>(ppu_.pixels);
    }
    std::span<const float> audio_samples() const override { return apu_.samples; }
    void set_input(unsigned port, std::uint16_t buttons) override;
    void set_arcade_input(std::uint8_t mask) override {
        vs_.set_input(mask);
        cart_.set_arcade_input(mask);
        if (dual_.sub) dual_.sub->set_arcade_input(mask);
    }
    ControllerBus& controllers() { return controllers_; }
    const ControllerBus& controllers() const { return controllers_; }
    void set_quirks(const NesQuirks& quirks);
    const NesQuirks& quirks() const { return quirks_; }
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
    void set_cheats(std::span<const CheatRule> cheats) override;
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
    std::uint8_t read(std::uint16_t address, bool allow_dma = true);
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
    void sync_dual_lines();
    void stitch_dual_framebuffer();
    bool irq() const { return apu_.irq() || cart_.irq() || dual_.external_irq; }
    bool nmi() const { return nmi_pending_; }
    void clear_nmi() { nmi_pending_ = false; }
    std::uint64_t cycles() const { return cycles_; }

    struct DualState {
        std::unique_ptr<Nes> sub;
        std::array<std::uint8_t, 2048>* shared_wram{};
        std::array<std::uint8_t, 2048> owned_wram{};
        std::vector<std::uint8_t> combined_pixels;
        bool is_sub{};
        bool external_irq{};
        bool wram_access{true};
        unsigned dual_hw{};

        DualState() = default;
        DualState(const DualState& o);
        DualState& operator=(const DualState& o);
        DualState(DualState&& o) noexcept;
        DualState& operator=(DualState&& o) noexcept;
    };

    ConsoleModel model_;
    Cartridge cart_;
    Cpu cpu_;
    Ppu ppu_;
    Apu apu_;
    VsSystem vs_;
    DualState dual_;
    std::array<std::uint8_t, 2048> ram_{};
    std::array<std::uint8_t, 2> input_{}, latched_input_{};
    std::array<std::uint16_t, 2> wide_input_{};
    ControllerBus controllers_;
    NesQuirks quirks_;
    std::array<unsigned, 2> shift_delay_{};
    bool strobe_{}, strobed_{}, nmi_line_{}, nmi_pending_{}, dma_pending_{};
    std::uint8_t pal_subcycle_{};
    std::uint8_t dma_page_{}, data_bus_{}, internal_bus_{};
    std::uint64_t cycles_{};
    std::uint64_t rom_identity_{};
    std::optional<std::array<std::uint8_t, fds_bios_size>> fds_bios_;
    std::vector<CheatRule> cheats_;
    CycleHook cycle_hook_;
};

}
