#pragma once

#include "common/cheat.hpp"

#include <array>
#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace nespole {

enum class ConsoleModel { NES_NTSC, Famicom, NES_PAL, SNES, Dendy };

enum Button : std::uint8_t {
    A = 1, B = 2, Select = 4, Start = 8, Up = 16, Down = 32, Left = 64, Right = 128
};

enum ArcadeInput : std::uint8_t { ArcadeService = 0x04, ArcadeCoin1 = 0x20, ArcadeCoin2 = 0x40 };

struct DebugState {
    std::uint32_t pc{};
    std::uint16_t a{}, x{}, y{}, sp{};
    std::uint8_t status{};
    std::uint64_t cycles{}, frames{};
    int scanline{}, dot{};
    std::uint16_t direct{};
    std::uint8_t data_bank{}, program_bank{};
    bool emulation{}, accumulator8{}, index8{};
};

enum class MemorySpace { Cpu, Ppu, Oam, Palette, Wram, Aram };
enum class Step { Instruction, Scanline, Frame };
struct CpuWidths { bool accumulator8{true}, index8{true}, emulation{true}; };
struct Disassembly { std::string text; unsigned size{1}; CpuWidths next_widths{}; };
struct VideoLayer { unsigned x{}, y{}, map{}, tiles{}, bpp{}, width{}, height{}; bool large_tiles{}; };
struct VideoDebug {
    unsigned scroll_x{}, scroll_y{}, background_pattern{}, mode{};
    std::array<VideoLayer, 4> layers{};
};
struct AudioChannel { float level{}; unsigned period{}, remaining{}; };
using InstructionHook = std::function<bool(const DebugState&)>;

class System {
public:
    virtual ~System() = default;
    virtual bool is_snes() const { return false; }
    virtual ConsoleModel console_model() const { return ConsoleModel::NES_NTSC; }
    virtual double frame_rate() const { return 60.0988; }
    virtual unsigned sample_rate() const { return 48000; }
    virtual unsigned sample_channels() const { return 1; }
    virtual bool load_rom(std::span<const std::uint8_t> image, std::string& error) = 0;
    virtual bool load_patched_rom(std::span<const std::uint8_t> image, std::span<const std::uint8_t>,
                                  std::string& error) {
        return load_rom(image, error);
    }
    virtual bool swap_cartridge(std::span<const std::uint8_t>, std::string& error) {
        error = "Cartridge swap is not supported on this console";
        return false;
    }
    virtual bool set_fds_bios(std::span<const std::uint8_t>, std::string& error) {
        error = "FDS BIOS is not supported on this console";
        return false;
    }
    virtual bool has_fds_bios() const { return false; }
    virtual bool is_fds() const { return false; }
    virtual unsigned disk_side_count() const { return 0; }
    virtual std::optional<unsigned> inserted_disk_side() const { return std::nullopt; }
    virtual bool insert_disk_side(unsigned) { return false; }
    virtual bool insert_disk() { return false; }
    virtual bool eject_disk() { return false; }
    virtual bool disk_dirty() const { return false; }
    virtual unsigned dip_count() const { return 0; }
    virtual std::uint32_t dip_value() const { return 0; }
    virtual bool set_dip(std::uint32_t) { return false; }
    virtual void power() = 0;
    virtual void reset() = 0;
    virtual void run_frame(const InstructionHook& before_instruction = {}) = 0;
    virtual int width() const = 0;
    virtual int height() const = 0;
    virtual std::span<const std::uint8_t> framebuffer() const = 0;
    virtual std::span<const float> audio_samples() const = 0;
    virtual void set_input(unsigned port, std::uint16_t buttons) = 0;
    virtual void set_arcade_input(std::uint8_t) {}
    virtual DebugState debug_state() const = 0;
    virtual std::uint8_t peek(std::uint32_t address) const = 0;
    virtual void step(Step unit) = 0;
    virtual std::uint8_t debug_read(MemorySpace, std::uint32_t) const = 0;
    virtual bool debug_write(MemorySpace, std::uint32_t, std::uint8_t) = 0;
    virtual Disassembly disassemble(std::uint32_t address, const CpuWidths* widths = nullptr) const = 0;
    virtual unsigned mapper() const = 0;
    virtual std::array<unsigned, 4> prg_banks() const = 0;
    virtual VideoDebug video_debug() const = 0;
    virtual std::uint32_t palette_color(std::uint8_t index) const = 0;
    virtual std::array<AudioChannel, 8> audio_channels() const = 0;
    virtual void set_audio_mute(std::uint8_t mask) = 0;
    virtual void set_video_layers(bool background, bool sprites) = 0;
    virtual void set_cheats(std::span<const CheatRule>) {}
    virtual std::vector<std::uint8_t> save_state() const = 0;
    virtual bool load_state(std::span<const std::uint8_t>, std::string& error) = 0;
    virtual std::span<const std::uint8_t> battery_ram() const { return {}; }
    virtual bool load_battery(std::span<const std::uint8_t>) { return false; }
    virtual std::size_t battery_file_size() const { return battery_ram().size(); }
    virtual std::size_t battery_file_read_limit() const { return battery_file_size(); }
    virtual std::optional<std::uint64_t> battery_file_rom_key() const { return std::nullopt; }
    virtual bool is_legacy_raw_battery_file(std::span<const std::uint8_t> bytes) const {
        const auto size = battery_ram().size();
        return size && size < battery_file_size() && bytes.size() == size;
    }
    virtual std::vector<std::uint8_t> save_battery_file() const {
        const auto ram = battery_ram();
        return {ram.begin(), ram.end()};
    }
    virtual bool load_battery_file(std::span<const std::uint8_t> bytes) { return load_battery(bytes); }
};

}
