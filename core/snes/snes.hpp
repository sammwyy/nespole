#pragma once

#include "common/system.hpp"

#include <memory>

namespace nespole::snes {

enum class SnesPortDevice : std::uint8_t {
    Unplugged = 0,
    Joypad = 1,
    Mouse = 2,
    SuperScope = 3,
};

class Snes final : public System {
public:
    Snes();
    ~Snes() override;
    bool is_snes() const override { return true; }
    ConsoleModel console_model() const override { return ConsoleModel::SNES; }
    double frame_rate() const override;
    unsigned sample_rate() const override { return 32000; }
    unsigned sample_channels() const override { return 2; }
    bool load_rom(std::span<const std::uint8_t>, std::string&) override;
    void power() override;
    void reset() override;
    void run_frame(const InstructionHook& = {}) override;
    int width() const override { return width_; }
    int height() const override { return height_; }
    std::span<const std::uint8_t> framebuffer() const override { return pixels_; }
    std::span<const float> audio_samples() const override { return samples_; }
    void set_input(unsigned, std::uint16_t) override;
    void set_port_device(unsigned port, SnesPortDevice dev);
    SnesPortDevice port_device(unsigned port) const;
    void set_pointer(int x, int y, int dx, int dy, std::uint8_t buttons);
    DebugState debug_state() const override;
    std::uint8_t peek(std::uint32_t) const override;
    void step(Step) override;
    std::uint8_t debug_read(MemorySpace, std::uint32_t) const override;
    bool debug_write(MemorySpace, std::uint32_t, std::uint8_t) override;
    Disassembly disassemble(std::uint32_t, const CpuWidths* = nullptr) const override;
    unsigned mapper() const override;
    std::array<unsigned, 4> prg_banks() const override { return {}; }
    VideoDebug video_debug() const override;
    std::uint32_t palette_color(std::uint8_t) const override;
    std::array<AudioChannel, 8> audio_channels() const override;
    void set_audio_mute(std::uint8_t) override;
    void set_video_layers(bool background, bool sprites) override;
    void set_cheats(std::span<const CheatRule>) override;
    std::vector<std::uint8_t> save_state() const override;
    bool load_state(std::span<const std::uint8_t>, std::string&) override;
    std::span<const std::uint8_t> battery_ram() const override;
    bool load_battery(std::span<const std::uint8_t>) override;
private:
    struct Hardware;
    std::unique_ptr<Hardware> hw_;
    void restart(bool hard);
    void video();
    void audio(std::uint16_t cursor);
    std::vector<std::uint8_t> pixels_;
    std::vector<float> samples_;
    std::vector<CheatRule> cheats_;
    std::uint64_t identity_{}, frames_{};
    int width_{256}, height_{224};
    std::uint8_t mute_{};
};
}
