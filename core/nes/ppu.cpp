#include "nes/ppu.hpp"
#include "nes/cartridge.hpp"

#include <algorithm>
#include <bit>
#include <cstring>

namespace nespole::nes {
namespace {
constexpr std::array<std::uint32_t, 64> colors{
    0x626262,0x001fb2,0x2404c8,0x5200b2,0x730076,0x800024,0x730b00,0x522800,
    0x244400,0x005700,0x005c00,0x005324,0x003c76,0x000000,0x000000,0x000000,
    0xababab,0x0d57ff,0x4b30ff,0x8a13ff,0xbc08d6,0xd21269,0xc72e00,0x9d5400,
    0x607b00,0x209800,0x00a300,0x009942,0x007db4,0x000000,0x000000,0x000000,
    0xffffff,0x53aeff,0x9085ff,0xd365ff,0xff57ff,0xff5dcf,0xff7757,0xfa9e00,
    0xbdc700,0x7ae700,0x43f611,0x26ef7e,0x2cd5f6,0x4e4e4e,0x000000,0x000000,
    0xffffff,0xb6e1ff,0xced1ff,0xe9c3ff,0xffbcff,0xffbdf4,0xffc6c3,0xffd59a,
    0xe9e681,0xcef481,0xb6fb9a,0xa9fac3,0xa9f0f4,0xb8b8b8,0x000000,0x000000
};
constexpr std::array<std::uint32_t, 64> colors_pal{
    0x626262,0x002492,0x1912a7,0x44009d,0x67006e,0x730028,0x6a0d00,0x4f2700,
    0x274000,0x005200,0x005800,0x004f22,0x003c6c,0x000000,0x000000,0x000000,
    0xababab,0x1559d9,0x423bef,0x7c20e2,0xac14b6,0xbf1c5d,0xb63306,0x915400,
    0x5c7600,0x219000,0x009900,0x008f3d,0x00769e,0x000000,0x000000,0x000000,
    0xffffff,0x5cb3ff,0x8b92ff,0xc874ff,0xf966ff,0xff6bc4,0xff8161,0xeea214,
    0xb7c500,0x7ae200,0x47ee1c,0x2ce878,0x31d1df,0x4e4e4e,0x000000,0x000000,
    0xffffff,0xbbe3ff,0xd0d6ff,0xe9c9ff,0xfcc3ff,0xffc5e8,0xffcdbf,0xfada9e,
    0xe4e889,0xcbf38a,0xb6f89d,0xabf6c3,0xadeef0,0xb8b8b8,0x000000,0x000000
};
std::uint8_t reverse_bits(unsigned n) {
    n = ((n & 0x55) << 1) | ((n >> 1) & 0x55);
    n = ((n & 0x33) << 2) | ((n >> 2) & 0x33);
    return (n << 4) | (n >> 4);
}
}

void Ppu::power() {
    const auto profile = profile_;
    const bool pal = pal_, dendy = dendy_, decay = oam_decay_, g2000 = scroll_glitch_2000_;
    *this = {};
    profile_ = profile;
    pal_ = pal;
    dendy_ = dendy;
    oam_decay_ = decay;
    scroll_glitch_2000_ = g2000;
    scanline = pre_render();
    rebuild_color_lut();
    for (std::size_t i = 3; i < pixels.size(); i += 4) pixels[i] = 255;
}
void Ppu::rebuild_color_lut() {
    for (unsigned emp_raw = 0; emp_raw < 8; ++emp_raw) {
        unsigned emphasis = emp_raw;
        if (pal_ || dendy_) emphasis = (emphasis & 4) | ((emphasis & 1) << 1) | ((emphasis & 2) >> 1);
        for (unsigned idx = 0; idx < 64; ++idx) {
            const auto color = rgb(static_cast<std::uint8_t>(idx));
            std::uint8_t px[4]{0, 0, 0, 255};
            for (unsigned c = 0; c < 3; ++c) {
                const auto level = (color >> (16 - c * 8)) & 255;
                px[c] = static_cast<std::uint8_t>(
                    profile_.palette ? ((emphasis & (1u << c)) ? 255u : level)
                                     : ((emphasis & ~(1u << c)) ? (level * 3u / 4u) : level));
            }
            std::uint32_t packed{};
            std::memcpy(&packed, px, 4);
            rgba_lut_[(emp_raw << 6) | idx] = packed;
        }
    }
}
std::uint32_t Ppu::rgb(std::uint8_t index) const {
    const auto& table = profile_.palette ? *profile_.palette : ((pal_ || dendy_) ? colors_pal : colors);
    return table[index & 63];
}
void Ppu::reset() {
    ctrl_ = mask_ = pending_mask_ = buffer_ = 0;
    latch_ = false;
    t_ = 0;
    fine_x_ = 0;
    address_copy_ = mask_update_ = 0;
    read_pipeline_ = 0;
    data_write_pending_ = false;
    corrupt_row_ = -1;
}

unsigned Ppu::palette_index(unsigned a) const {
    a &= 31;
    if ((a & 0x13) == 0x10) a &= 15;
    return a;
}

void Ppu::video_bus_event(Cartridge& cart, unsigned a, PpuBusPhase phase, PpuFetch fetch) {
    cart.ppu_bus({std::uint16_t(a & 0x3fff), phase, fetch, dots, scanline, dot});
}

std::uint8_t Ppu::read_video_bus(Cartridge& cart, unsigned a, PpuFetch fetch) {
    return cart.read_ppu({std::uint16_t(a & 0x3fff), PpuBusPhase::Read, fetch, dots, scanline, dot}, ciram_, std::uint8_t(a));
}

std::uint8_t Ppu::fetch_vram(Cartridge& cart, unsigned a, bool address_phase, PpuFetch fetch) {
    vram_address_ = a & 0x3fff;
    if (address_phase) {
        address_latch_ = (read_pipeline_ & 1) ? vram_data_ : std::uint8_t(a);
        video_bus_event(cart, vram_bus_address(), PpuBusPhase::Address, fetch);
    } else {
        if (read_pipeline_ & 4) address_latch_ = vram_data_;
        vram_data_ = read_video_bus(cart, vram_bus_address(), fetch);
    }
    return vram_data_;
}

void Ppu::write_vram(Cartridge& cart, unsigned a, std::uint8_t v) {
    a &= 0x3fff;
    // Palette RAM is internal to the PPU; its address is exposed but /WR stays high.
    video_bus_event(cart, a, a < 0x3f00 ? PpuBusPhase::Write : PpuBusPhase::Address, PpuFetch::CpuData);
    if (a < 0x2000) cart.write_chr(a, v, ciram_);
    else if (a < 0x3f00) cart.write_nametable(a, v, ciram_);
    else palette_[palette_index(a)] = v & 63;
}

void Ppu::write_data(Cartridge& cart, std::uint8_t value) {
    write_vram(cart, v_, value);
    increment_io(cart);
}

void Ppu::increment_x() {
    if ((v_ & 31) == 31) v_ ^= 0x41f;
    else ++v_;
}
void Ppu::increment_y() {
    if ((v_ & 0x7000) != 0x7000) v_ += 0x1000;
    else {
        v_ &= ~0x7000;
        unsigned y = (v_ & 0x3e0) >> 5;
        if (y == 29) { y = 0; v_ ^= 0x800; }
        else if (y == 31) y = 0;
        else ++y;
        v_ = (v_ & ~0x3e0) | (y << 5);
    }
}
void Ppu::increment_io(Cartridge& cart) {
    if (rendering() && render_line()) {
        increment_x();
        increment_y();
    } else {
        v_ = (v_ + ((ctrl_ & 4) ? 32 : 1)) & 0x7fff;
        video_bus_event(cart, v_, PpuBusPhase::Address, PpuFetch::None);
    }
}
void Ppu::drive_bus(std::uint8_t v, unsigned bits) {
    bus_ = (bus_ & ~bits) | (v & bits);
    if (bits & 0x1f) decay_[0] = dots + 3200000;
    if (bits & 0x20) decay_[1] = dots + 3200000;
    if (bits & 0xc0) decay_[2] = dots + 3200000;
}
std::uint8_t Ppu::peek(unsigned reg) const {
    if (reg == 2) return (((status_ & 0xe0) | (bus_ & 31)) & ~profile_.status_mask) | profile_.status_id;
    if (reg == 4) return oam_busy() ? oam_bus_ : oam_[oamaddr_];
    if (reg == 7) {
        const auto address = rendering() && render_line() ? vram_address_ : v_;
        if ((address & 0x3f00) == 0x3f00)
            return (bus_ & 0xc0) | (palette_[palette_index(address)] & ((pending_mask_ & 1) ? 0x30 : 0x3f));
        return buffer_;
    }
    return bus_;
}

void Ppu::touch_oam(unsigned addr) {
    const unsigned row = (addr >> 3) & 31u;
    if (oam_decay_ && !pal_ && dots > oam_row_access_[row] + 9000) {
        for (unsigned i = 0; i < 8; ++i) {
            const unsigned idx = row * 8 + i;
            oam_[idx] = (idx & 3) == 2 ? 0xe3 : 0xff;
        }
    }
    oam_row_access_[row] = dots;
}

std::uint8_t Ppu::read(unsigned reg) {
    if (reg == 4 && !oam_busy()) touch_oam(oamaddr_);
    auto value = peek(reg);
    switch (reg) {
    case 2:
        if (scanline == vblank_line() && dot == 1) suppress_vblank_ = true;
        status_ &= ~128;
        latch_ = false;
        break;
    case 4: drive_bus(value, 255); break;
    case 7:
        drive_bus(value, ((rendering() && render_line() ? vram_address_ : v_) & 0x3f00) == 0x3f00 ? 0x3f : 255);
        read_pipeline_ |= 1 << 4;
        break;
    default: break;
    }
    return value;
}

std::uint8_t Ppu::finish_status_read(std::uint8_t value) {
    value = (value & 0x9f) | (status_ & 0x60);
    value = (value & ~profile_.status_mask) | profile_.status_id;
    drive_bus(value, 0xe0);
    return value;
}

void Ppu::write(Cartridge& cart, unsigned reg, std::uint8_t value) {
    const auto prev_bus = bus_;
    drive_bus(value, 255);
    if (profile_.swap_control_mask && reg < 2) reg ^= 1;
    if (!pal_ && !dendy_ && dots < 88974 && (reg == 0 || reg == 1 || reg == 5 || reg == 6)) return;
    switch (reg) {
    case 0:
        ctrl_ = value;
        t_ = (t_ & ~0x0c00) | ((value & 3) << 10);
        if (scroll_glitch_2000_ && rendering() && render_line() && dot == 257)
            v_ = (v_ & ~0x0400) | ((prev_bus & 1) << 10);
        break;
    case 1:
        if (scanline < 240 && ((value ^ pending_mask_) & 0xe1)) {
            for (int px : {dot - 3, dot - 2}) {
                if (px >= 0 && px < width) shade_pixel(unsigned(px), dac_pipe_[px & 1], value);
            }
        }
        pending_mask_ = value;
        mask_update_ = dots + 3;
        break;
    case 3: oamaddr_ = value; break;
    case 4:
        if (oam_busy()) oamaddr_ = (oamaddr_ + 4) & 0xfc;
        else {
            touch_oam(oamaddr_);
            oam_[oamaddr_] = (oamaddr_ & 3) == 2 ? value & 0xe3 : value;
            ++oamaddr_;
        }
        break;
    case 5:
        if (!latch_) {
            t_ = (t_ & ~31) | (value >> 3);
            fine_x_ = value & 7;
        } else t_ = (t_ & ~0x73e0) | ((value & 7) << 12) | ((value & 0xf8) << 2);
        latch_ = !latch_;
        break;
    case 6:
        if (!latch_) t_ = (t_ & 255) | ((value & 63) << 8);
        else {
            t_ = (t_ & 0x7f00) | value;
            address_copy_ = dots + 3;
        }
        latch_ = !latch_;
        break;
    case 7:
        if (read_pipeline_) {
            pending_data_write_ = value;
            data_write_pending_ = true;
        } else write_data(cart, value);
        break;
    default: break;
    }
}

unsigned Ppu::secondary_address() const {
    if (dot >= 1 && dot <= 64) return (dot - 1) / 2;
    if (dot >= 65 && dot <= 256) return (4 * eval_count_ + eval_byte_ + 3) & 28;
    return secondary_addr_;
}

void Ppu::advance_secondary() {
    if (!secondary_full_) {
        secondary_addr_ = (secondary_addr_ + 1) & 31;
        secondary_full_ = !secondary_addr_;
    }
}

void Ppu::eval_sprite() {
    if (dot <= 64) {
        if (dot == 1) { secondary_addr_ = 0; secondary_full_ = false; }
        oam_bus_ = 0xff;
        if (!(dot & 1)) secondary_[(dot >> 1) - 1] = 0xff;
        return;
    }
    if (dot == 65) {
        eval_n_ = oamaddr_ >> 2;
        eval_m_ = oamaddr_ & 3;
        eval_count_ = eval_byte_ = overflow_bytes_ = 0;
        eval_done_ = overflow_found_ = false;
        secondary_index_.fill(0xff);
    }
    if (dot & 1) {
        const unsigned addr = 4 * eval_n_ + eval_m_;
        touch_oam(addr);
        oam_bus_ = oam_[addr];
        return;
    }
    if (eval_done_) {
        eval_n_ = (eval_n_ + 1) & 63;
        eval_m_ = 0;
        oam_bus_ = secondary_[secondary_addr_];
        return;
    }
    const auto step_n = [&] { eval_n_ = (eval_n_ + 1) & 63; if (!eval_n_) eval_done_ = true; };
    const int line = scanline == pre_render() ? -1 : scanline;
    const int row = line - oam_bus_;
    const bool in_range = row >= 0 && row < ((ctrl_ & 32) ? 16 : 8);
    if (eval_count_ < 8) {
        secondary_[eval_count_ * 4 + eval_byte_] = oam_bus_;
        if (!eval_byte_ && !in_range) { step_n(); eval_m_ = 0; }
        else {
            if (!eval_byte_) secondary_index_[eval_count_] = dot == 66 ? 0 : 1;
            eval_m_ = (eval_m_ + 1) & 3;
            if (!eval_m_) step_n();
            advance_secondary();
            if (++eval_byte_ == 4) {
                eval_byte_ = 0;
                ++eval_count_;
                if (!in_range) eval_m_ = 0;
            }
        }
    } else if (overflow_bytes_) {
        oam_bus_ = secondary_[secondary_addr_];
        --overflow_bytes_;
        eval_m_ = (eval_m_ + 1) & 3;
        if (!eval_m_) step_n();
        if (!overflow_bytes_ && !in_range) eval_m_ = 0;
    } else if (overflow_found_) {
        step_n();
        eval_m_ = 0;
        oam_bus_ = secondary_[secondary_addr_];
    } else if (in_range) {
        oam_bus_ = secondary_[secondary_addr_];
        if (!(status_ & 0x20)) overflow_dot_ = dots + 1;
        overflow_bytes_ = 3;
        overflow_found_ = true;
        eval_m_ = (eval_m_ + 1) & 3;
        if (!eval_m_) step_n();
    } else {
        oam_bus_ = secondary_[secondary_addr_];
        step_n();
        eval_m_ = (eval_m_ + 1) & 3;
    }
}

void Ppu::fetch_sprite(Cartridge& cart) {
    const unsigned slot = (dot - 257) >> 3, phase = (dot - 257) & 7;
    auto& sprite = sprites_[slot];
    oamaddr_ = 0;
    oam_bus_ = secondary_[secondary_addr_];
    switch (phase) {
    case 0: sprite_y_ = oam_bus_; advance_secondary(); break;
    case 1: sprite_tile_ = oam_bus_; advance_secondary(); break;
    case 2: sprite_attr_ = oam_bus_; advance_secondary(); break;
    default: break;
    }
    if (phase < 4) {
        fetch_vram(cart, 0x2000 | (v_ & 0xfff), !(phase & 1), PpuFetch::SpriteDummy);
    } else {
        const bool tall = ctrl_ & 32;
        const unsigned tile = sprite_tile_, attr = sprite_attr_;
        const auto row_mask = tall ? 15u : 7u;
        const int line = scanline & 255;
        unsigned row = unsigned(line - sprite_y_) & row_mask;
        if (attr & 0x80) row ^= row_mask;
        const auto address = tall ? ((tile & 1) << 12) + ((tile & 0xfe) + (row >> 3)) * 16 :
                                    ((ctrl_ & 8) << 9) + tile * 16;
        const auto value = fetch_vram(cart, address + (row & 7) + (phase >= 6 ? 8 : 0),
                                      !(phase & 1), PpuFetch::SpritePattern);
        if (phase & 1) {
            const auto offset = line - sprite_y_;
            const auto pattern = offset >= 0 && offset <= int(row_mask) ?
                                 ((attr & 0x40) ? reverse_bits(value) : value) : 0;
            if (phase == 5) {
                sprite.x = oam_bus_;
                sprite.lo = pattern;
            } else {
                sprite.hi = pattern;
                sprite.attr = sprite_attr_;
                sprite.index = secondary_index_[slot];
                if (sprite.index != 0xff) sprite_valid_mask_ |= static_cast<std::uint8_t>(1u << slot);
                else sprite_valid_mask_ &= static_cast<std::uint8_t>(~(1u << slot));
            }
        }
    }
    if (phase == 7) advance_secondary();
}

void Ppu::shade_pixel(unsigned x, std::uint8_t entry, std::uint8_t mask) {
    const unsigned lut_idx = (unsigned(mask >> 5) << 6) | unsigned(entry & ((mask & 1) ? 0x30 : 0x3f));
    std::memcpy(pixels.data() + (scanline * width + x) * 4, &rgba_lut_[lut_idx], 4);
}

void Ppu::draw_pixel() {
    const unsigned x = dot - 1;
    unsigned index = 0, bg = 0;
    if (pending_mask_ & 0x18) {
        if ((pending_mask_ & 8) && (x >= 8 || (pending_mask_ & 2))) {
            const auto bit = 0x8000u >> fine_x_;
            bg = ((bg_lo_ & bit) != 0) | (((bg_hi_ & bit) != 0) << 1);
            if (bg && show_background) index = bg | (((at_lo_ & bit) != 0) << 2) | (((at_hi_ & bit) != 0) << 3);
        }
        if (sprite_valid_mask_ && (pending_mask_ & 16) && (x >= 8 || (pending_mask_ & 4))) {
            unsigned valid = sprite_valid_mask_;
            while (valid) {
                const unsigned slot = std::countr_zero(valid);
                valid &= valid - 1;
                const auto& sprite = sprites_[slot];
                if (sprite.x && !skipped_dot_) continue;
                const auto pixel = ((sprite.lo & 128) != 0) | (((sprite.hi & 128) != 0) << 1);
                if (!pixel) continue;
                if (bg && sprite.index == 0 && x < 255 && !(status_ & 0x40) && !hit_dot_)
                    hit_dot_ = dots + 1;
                if (show_sprites && (!bg || !show_background || !(sprite.attr & 0x20)))
                    index = 16 | ((sprite.attr & 3) << 2) | pixel;
                break;
            }
        }
    } else if (!rendering() && (v_ & 0x3f00) == 0x3f00) index = v_;
    const auto entry = palette_[palette_index(index)];
    dac_pipe_[x & 1] = entry;
    shade_pixel(x, entry, pending_mask_);
}

void Ppu::tick(Cartridge& cart) {
    ++dots;
    if (dots == overflow_dot_) { status_ |= 0x20; overflow_dot_ = 0; }
    if (dots == mask_update_) {
        if (!pal_ && rendering() && !(pending_mask_ & 0x18) && render_line())
            corrupt_row_ = secondary_address();
        mask_ = pending_mask_;
    } else if (corrupt_row_ >= 0 && rendering() && render_line()) {
        std::copy_n(oam_.begin(), 8, oam_.begin() + corrupt_row_ * 8);
        secondary_[corrupt_row_] = secondary_[0];
        corrupt_row_ = -1;
    }
    if (dots == hit_dot_) { status_ |= 0x40; hit_dot_ = 0; }
    if (dots == decay_[0]) bus_ &= 0xe0;
    if (dots == decay_[1]) bus_ &= 0xdf;
    if (dots == decay_[2]) bus_ &= 0x3f;
    const auto prev_v = v_;
    if (dots == address_copy_) {
        v_ = t_;
        if (!rendering() || !render_line()) video_bus_event(cart, v_, PpuBusPhase::Address, PpuFetch::None);
    }
    if (scanline == 240 && dot == 0) video_bus_event(cart, v_, PpuBusPhase::Address, PpuFetch::None);
    if (scanline == vblank_line() && dot == 1) {
        if (!suppress_vblank_) status_ |= 128;
        suppress_vblank_ = false;
        ++frames;
    }
    if (scanline == pre_render() && dot == 1) status_ &= ~0xe0;
    if (dot == 256 && scanline < 242) cart.ppu_hsync(rendering() && scanline < 240);

    if (scanline < 240 && dot >= 1 && dot <= 256) {
        draw_pixel();
        for (auto& sprite : sprites_) {
            if (sprite.x && !skipped_dot_) --sprite.x;
            else if (rendering()) { sprite.lo <<= 1; sprite.hi <<= 1; }
        }
        skipped_dot_ = false;
    }
    const bool fetch = rendering() && render_line();
    if (pal_oam_refresh()) {
        if (dot >= 1 && dot <= 64) {
            oam_bus_ = 0xff;
            if (!(dot & 1)) secondary_[(dot >> 1) - 1] = 0xff;
        } else if (dot >= 65 && dot <= 256) {
            if (dot & 1) {
                touch_oam(oamaddr_);
                oam_bus_ = oam_[oamaddr_];
            } else {
                oamaddr_ = (oamaddr_ + 4) & 0xff;
            }
        } else if (dot >= 257 && dot <= 320) {
            oamaddr_ = 0;
            oam_bus_ = secondary_[((dot - 257) >> 1) & 31];
        }
    }
    const bool shorten_frame = !pal_ && !dendy_ && !profile_.rgb_timing && odd_ && rendering();
    if (fetch) {
        if (scanline < 240 && dot >= 1 && dot <= 256) eval_sprite();
        if ((dot >= 1 && dot <= 256) || (dot >= 321 && dot <= 336)) {
            bg_lo_ <<= 1;
            bg_hi_ = (bg_hi_ << 1) | 1;
            at_lo_ <<= 1;
            at_hi_ <<= 1;
            const auto chr = ((ctrl_ & 16) << 8) | (tile_ << 4) | (v_ >> 12);
            const bool setup = dot & 1;
            switch (((dot - 1) & 7) >> 1) {
            case 0: {
                const auto value = fetch_vram(cart, 0x2000 | (v_ & 0xfff), setup, PpuFetch::BackgroundNametable);
                if (!setup) tile_ = value;
                break;
            }
            case 1: {
                const auto value = fetch_vram(cart, 0x23c0 | (v_ & 0xc00) | ((v_ >> 4) & 0x38) | ((v_ >> 2) & 7),
                                              setup, PpuFetch::BackgroundAttribute);
                if (!setup) attr_ = (value >> (((v_ >> 4) & 4) | (v_ & 2))) & 3;
                break;
            }
            case 2: {
                const auto value = fetch_vram(cart, chr, setup, PpuFetch::BackgroundPattern);
                if (!setup) lo_ = value;
                break;
            }
            case 3: {
                const auto value = fetch_vram(cart, chr | 8, setup, PpuFetch::BackgroundPattern);
                if (!setup) {
                    hi_ = value;
                    bg_lo_ = (bg_lo_ & 0xff00) | lo_;
                    bg_hi_ = (bg_hi_ & 0xff00) | hi_;
                    at_lo_ = (at_lo_ & 0xff00) | ((attr_ & 1) ? 255 : 0);
                    at_hi_ = (at_hi_ & 0xff00) | ((attr_ & 2) ? 255 : 0);
                    increment_x();
                }
                break;
            }
            }
        }
        if (dot == 256) increment_y();
        if (scanline == pre_render() && dot >= 280 && dot <= 304) v_ = (v_ & ~0x7be0) | (t_ & 0x7be0);
        if (dot >= 257 && dot <= 320) fetch_sprite(cart);
        if (dot >= 321) oam_bus_ = secondary_[secondary_addr_];
        if (dot >= 337) {
            const auto value = fetch_vram(cart, 0x2000 | (v_ & 0xfff), dot & 1, PpuFetch::DummyNametable);
            if (dot == 338) tile_ = value;
        } else if (dot == 0 && (scanline < 240 || (read_pipeline_ & 1))) {
            // The visible scanline's idle dot drives the background pattern address without a read strobe.
            fetch_vram(cart, ((ctrl_ & 16) << 8) | (tile_ << 4) | (v_ >> 12), true, PpuFetch::BackgroundPattern);
        }
        if (dot == 64 || dot == 256 || dot == 340) {
            secondary_addr_ = 0;
            secondary_full_ = false;
        }
    }
    if (!fetch && (read_pipeline_ & 4)) fetch_vram(cart, v_, true, PpuFetch::CpuData);
    if (read_pipeline_ & 1) {
        if (!fetch || (dot & 1) || dot == 0) {
            vram_data_ = read_video_bus(cart, vram_bus_address(), PpuFetch::CpuData);
            if (fetch) address_latch_ = vram_data_;
        }
        buffer_ = vram_data_;
        increment_io(cart);
        if (data_write_pending_ && read_pipeline_ == 1) {
            write_data(cart, pending_data_write_);
            data_write_pending_ = false;
        }
    }
    if (fetch && dot == 257) v_ = (v_ & ~0x041f) | (t_ & 0x041f);
    if (fetch && dots == address_copy_) {
        if (dot == 256) {
            v_ = prev_v;
            increment_x();
            increment_y();
            v_ &= t_;
        } else if (dot > 0 && !(dot & 7) && (dot <= 248 || dot == 328 || dot == 336)) {
            v_ = prev_v;
            increment_x();
            v_ = (t_ & ~0x041f) | (v_ & t_ & 0x041f);
        }
    }
    read_pipeline_ >>= 1;

    if (dot == 339 && render_line() && !rendering())
        for (auto& sprite : sprites_) sprite.x = 0;
    if (dot == 340) {
        if (scanline == pre_render()) {
            scanline = 0;
            dot = shorten_frame ? 1 : 0;
            skipped_dot_ = shorten_frame;
            odd_ = !odd_;
        } else {
            dot = 0;
            ++scanline;
        }
    } else ++dot;
}

}
