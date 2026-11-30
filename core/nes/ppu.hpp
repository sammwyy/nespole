#pragma once

#include "nes/vs_system.hpp"

#include <array>
#include <cstdint>

namespace nespole::nes {

class Cartridge;
enum class PpuBusPhase;
enum class PpuFetch;

class Ppu {
public:
    Ppu() { rebuild_color_lut(); }
    void power();
    void reset();
    void tick(Cartridge& cart);
    std::uint8_t read(unsigned reg);
    std::uint8_t finish_status_read(std::uint8_t value);
    void write(Cartridge& cart, unsigned reg, std::uint8_t value);
    std::uint8_t peek(unsigned reg) const;
    bool nmi() const { return (ctrl_ & status_ & 128) != 0; }

    static constexpr int width = 256, height = 240;
    std::array<std::uint8_t, width * height * 4> pixels{};
    std::uint64_t frames{}, dots{};
    int scanline{261}, dot{};

private:
    friend class Nes;
    friend struct StateArchive;
    std::uint32_t rgb(std::uint8_t index) const;
    bool rendering() const { return (mask_ & 0x18) != 0; }
    bool show_background{true}, show_sprites{true};
    int vblank_line() const { return dendy_ ? 291 : 241; }
    int pre_render() const { return (pal_ || dendy_) ? 311 : 261; }
    bool render_line() const { return scanline < 240 || scanline == pre_render(); }
    bool pal_oam_refresh() const { return pal_ && scanline >= vblank_line() + 24 && scanline < pre_render(); }
    bool oam_busy() const { return (rendering() && render_line()) || pal_oam_refresh(); }
    unsigned palette_index(unsigned address) const;
    unsigned vram_bus_address() const { return (vram_address_ & 0x3f00) | address_latch_; }
    void video_bus_event(Cartridge& cart, unsigned addr, PpuBusPhase phase, PpuFetch fetch);
    std::uint8_t read_video_bus(Cartridge& cart, unsigned addr, PpuFetch fetch);
    std::uint8_t fetch_vram(Cartridge& cart, unsigned addr, bool address_phase, PpuFetch fetch);
    void write_vram(Cartridge& cart, unsigned addr, std::uint8_t value);
    void write_data(Cartridge& cart, std::uint8_t value);
    void increment_x();
    void increment_y();
    void increment_io(Cartridge& cart);
    unsigned secondary_address() const;
    void advance_secondary();
    void drive_bus(std::uint8_t value, unsigned bits);
    void touch_oam(unsigned addr);
    void eval_sprite();
    void fetch_sprite(Cartridge& cart);
    void rebuild_color_lut();
    void shade_pixel(unsigned x, std::uint8_t entry, std::uint8_t mask);
    void draw_pixel();

    struct Sprite { std::uint8_t x{}, attr{}, lo{}, hi{}, index{0xff}; };

    std::array<std::uint32_t, 512> rgba_lut_{};
    std::array<std::uint8_t, 2048> ciram_{};
    std::array<std::uint8_t, 32> palette_{};
    std::array<std::uint8_t, 2> dac_pipe_{};
    std::array<std::uint8_t, 256> oam_{};
    std::array<std::uint64_t, 32> oam_row_access_{};
    std::array<std::uint8_t, 32> secondary_{};
    std::array<std::uint8_t, 8> secondary_index_{};
    std::array<Sprite, 8> sprites_{};
    std::array<std::uint64_t, 8> decay_{};
    std::uint8_t sprite_valid_mask_{};
    std::uint8_t ctrl_{}, mask_{}, pending_mask_{}, status_{}, oamaddr_{}, bus_{}, buffer_{}, oam_bus_{};
    std::uint8_t tile_{}, attr_{}, lo_{}, hi_{}, sprite_y_{}, sprite_tile_{}, sprite_attr_{};
    std::uint8_t address_latch_{}, vram_data_{}, read_pipeline_{}, pending_data_write_{};
    std::uint16_t vram_address_{};
    std::uint16_t v_{}, t_{}, bg_lo_{}, bg_hi_{}, at_lo_{}, at_hi_{};
    unsigned fine_x_{}, eval_n_{}, eval_m_{}, eval_count_{}, eval_byte_{}, overflow_bytes_{}, secondary_addr_{};
    std::uint64_t address_copy_{}, hit_dot_{}, overflow_dot_{}, mask_update_{};
    int corrupt_row_{-1};
    bool latch_{}, odd_{}, skipped_dot_{}, suppress_vblank_{}, eval_done_{}, secondary_full_{}, overflow_found_{};
    bool data_write_pending_{}, pal_{}, dendy_{}, oam_decay_{}, scroll_glitch_2000_{};
    VsPpuProfile profile_;
};

}
