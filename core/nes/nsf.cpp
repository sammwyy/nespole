#include "nes/nsf.hpp"
#include "nes/fds_board.hpp"
#include "nes/mapper_registry.hpp"
#include "nes/state_archive.hpp"

#include <algorithm>
#include <cstring>

namespace nespole::nes {
namespace {

std::uint16_t read_u16(std::span<const std::uint8_t> d, std::size_t off) {
    return static_cast<std::uint16_t>(d[off] | (static_cast<std::uint16_t>(d[off + 1]) << 8));
}

std::uint32_t read_u32(std::span<const std::uint8_t> d, std::size_t off) {
    return static_cast<std::uint32_t>(d[off]) |
           (static_cast<std::uint32_t>(d[off + 1]) << 8) |
           (static_cast<std::uint32_t>(d[off + 2]) << 16) |
           (static_cast<std::uint32_t>(d[off + 3]) << 24);
}

std::string clean_str(std::span<const std::uint8_t> bytes) {
    std::size_t len = 0;
    while (len < bytes.size() && bytes[len] != 0) ++len;
    return std::string(reinterpret_cast<const char*>(bytes.data()), len);
}

void pack_padded_banks(NsfHeader& out, std::span<const std::uint8_t> raw) {
    out.bankswitched = std::any_of(out.banks.begin(), out.banks.end(), [](std::uint8_t b) { return b != 0; });
    const std::uint16_t base = (out.sound_chips & 0x04) ? 0x6000u : 0x8000u;
    const std::size_t pad = out.bankswitched
        ? static_cast<std::size_t>(out.load_addr & 0x0fffu)
        : (out.load_addr >= base ? static_cast<std::size_t>(out.load_addr - base) : 0u);
    const std::size_t min_bytes = (out.sound_chips & 0x04) ? 0xa000u : 0x8000u;
    std::size_t total = pad + raw.size();
    if (!out.bankswitched && total < min_bytes) total = min_bytes;
    if (total == 0) total = 0x1000;
    total = (total + 0x0fffu) & ~std::size_t{0x0fffu};
    out.rom_data.assign(total, 0);
    std::copy(raw.begin(), raw.end(), out.rom_data.begin() + static_cast<std::ptrdiff_t>(pad));
}

}

bool is_nsf_image(std::span<const std::uint8_t> image) {
    return (image.size() >= 128 && std::memcmp(image.data(), "NESM\x1a", 5) == 0) ||
           (image.size() >= 12 && std::memcmp(image.data(), "NSFE", 4) == 0);
}

std::optional<NsfHeader> parse_nsf_image(std::span<const std::uint8_t> image, std::string& error) {
    if (image.size() >= 128 && std::memcmp(image.data(), "NESM\x1a", 5) == 0) {
        NsfHeader h;
        h.version = image[5];
        h.total_songs = std::max<unsigned>(1, image[6]);
        h.starting_song = std::clamp<unsigned>(image[7], 1, h.total_songs) - 1;
        h.load_addr = read_u16(image, 8);
        h.init_addr = read_u16(image, 10);
        h.play_addr = read_u16(image, 12);
        if (h.load_addr < 0x6000) {
            error = "NSF load address below $6000 is invalid";
            return std::nullopt;
        }
        h.title = clean_str(image.subspan(14, 32));
        h.artist = clean_str(image.subspan(46, 32));
        h.copyright = clean_str(image.subspan(78, 32));
        const auto ntsc = read_u16(image, 110);
        if (ntsc) h.ntsc_speed = ntsc;
        std::copy_n(image.begin() + 112, 8, h.banks.begin());
        const auto pal = read_u16(image, 120);
        if (pal) h.pal_speed = pal;
        h.region_flags = image[122];
        h.sound_chips = image[123] & 0x3fu;
        h.nsf2_flags = h.version >= 2 ? image[124] : 0;
        const std::size_t avail = image.size() - 128;
        const std::size_t decl = static_cast<std::size_t>(image[125]) |
                                 (static_cast<std::size_t>(image[126]) << 8) |
                                 (static_cast<std::size_t>(image[127]) << 16);
        const std::size_t data_len = (decl > 0 && decl <= avail) ? decl : avail;
        pack_padded_banks(h, image.subspan(128, data_len));
        error.clear();
        return h;
    }

    if (image.size() >= 12 && std::memcmp(image.data(), "NSFE", 4) == 0) {
        NsfHeader h;
        bool has_info = false, has_data = false;
        std::span<const std::uint8_t> raw_data;
        std::size_t pos = 4;
        while (pos + 8 <= image.size()) {
            const auto len = read_u32(image, pos);
            const auto tag = image.subspan(pos + 4, 4);
            pos += 8;
            if (std::memcmp(tag.data(), "NEND", 4) == 0) break;
            if (len > image.size() - pos) {
                error = "Truncated NSFE chunk";
                return std::nullopt;
            }
            const auto chunk = image.subspan(pos, len);
            pos += len;
            if (std::memcmp(tag.data(), "INFO", 4) == 0 && chunk.size() >= 8) {
                h.load_addr = read_u16(chunk, 0);
                h.init_addr = read_u16(chunk, 2);
                h.play_addr = read_u16(chunk, 4);
                h.region_flags = chunk[6];
                h.sound_chips = chunk[7] & 0x3fu;
                if (chunk.size() >= 9) h.total_songs = std::max<unsigned>(1, chunk[8]);
                if (chunk.size() >= 10) h.starting_song = std::min<unsigned>(chunk[9], h.total_songs - 1);
                has_info = h.load_addr >= 0x6000;
            } else if (std::memcmp(tag.data(), "DATA", 4) == 0) {
                raw_data = chunk;
                has_data = true;
            } else if (std::memcmp(tag.data(), "BANK", 4) == 0 && chunk.size() >= 8) {
                std::copy_n(chunk.begin(), 8, h.banks.begin());
            } else if (std::memcmp(tag.data(), "RATE", 4) == 0 && chunk.size() >= 2) {
                if (const auto ntsc = read_u16(chunk, 0)) h.ntsc_speed = ntsc;
                if (chunk.size() >= 4) {
                    if (const auto pal = read_u16(chunk, 2)) h.pal_speed = pal;
                }
            } else if (std::memcmp(tag.data(), "regn", 4) == 0 && !chunk.empty()) {
                h.region_flags = chunk[0];
            } else if (std::memcmp(tag.data(), "nsf2", 4) == 0 && !chunk.empty()) {
                h.version = 2;
                h.nsf2_flags = chunk[0];
            } else if (std::memcmp(tag.data(), "auth", 4) == 0) {
                std::size_t off = 0;
                auto next_str = [&]() {
                    if (off >= chunk.size()) return std::string{};
                    std::size_t end = off;
                    while (end < chunk.size() && chunk[end] != 0) ++end;
                    std::string s(reinterpret_cast<const char*>(chunk.data() + off), end - off);
                    off = end + 1;
                    return s;
                };
                h.title = next_str();
                h.artist = next_str();
                h.copyright = next_str();
            }
        }
        if (!has_info || !has_data) {
            error = "NSFE file is missing required INFO or DATA chunk";
            return std::nullopt;
        }
        pack_padded_banks(h, raw_data);
        error.clear();
        return h;
    }

    error = "Invalid NSF / NSFE signature";
    return std::nullopt;
}

NsfBoard::NsfBoard(const RomHeader& header, NsfHeader nsf, bool pal_mode)
    : CloneableMapper(header), nsf_(std::move(nsf)),
      pal_mode_(pal_mode || ((nsf_.region_flags & 0x03) == 0x01)),
      prg_pages_(nsf_.rom_data) {
    const std::uint64_t clock_hz = pal_mode_ ? 1662607ull : 1789773ull;
    const std::uint16_t speed_us = pal_mode_ ? nsf_.pal_speed : nsf_.ntsc_speed;
    play_period_ = static_cast<std::uint32_t>(std::max<std::uint64_t>(100, (clock_hz * speed_us) / 1'000'000ull));
    build_driver_rom();
    build_chips();
    power();
}

NsfBoard::NsfBoard(const NsfBoard& other)
    : CloneableMapper(other),
      nsf_(other.nsf_),
      pal_mode_(other.pal_mode_),
      driver_(other.driver_),
      prg_pages_(other.prg_pages_),
      fds_ram_(other.fds_ram_),
      wram_(other.wram_),
      active_banks_(other.active_banks_),
      irq_vector_(other.irq_vector_),
      current_song_(other.current_song_),
      reset_vector_active_(other.reset_vector_active_),
      play_enabled_(other.play_enabled_),
      play_nmi_pending_(other.play_nmi_pending_),
      play_counter_(other.play_counter_),
      play_period_(other.play_period_),
      irq_reload_(other.irq_reload_),
      irq_counter_(other.irq_counter_),
      irq_enabled_(other.irq_enabled_),
      nsf_irq_(other.nsf_irq_),
      prev_buttons_(other.prev_buttons_),
      track_switch_requested_(other.track_switch_requested_) {
    chips_.reserve(other.chips_.size());
    for (const auto& c : other.chips_) {
        chips_.push_back({c.mapper ? c.mapper->clone() : nullptr, c.memory, c.bit});
    }
}

NsfBoard& NsfBoard::operator=(const NsfBoard& other) {
    if (this != &other) *this = NsfBoard(other);
    return *this;
}

void NsfBoard::build_chips() {
    chips_.clear();
    auto add_mapper = [&](std::uint8_t bit, unsigned mapper_id) {
        if (!(nsf_.sound_chips & bit)) return;
        RomHeader hdr{};
        hdr.format = RomFormat::Nes2;
        hdr.mapper = mapper_id;
        hdr.prg_rom_size = 0x8000;
        hdr.prg_ram_size = 0x2000;
        std::string err;
        auto m = create_mapper(hdr, err);
        if (!m) return;
        CartridgeMemory mem;
        m->configure_memory(mem);
        m->power();
        chips_.push_back({std::move(m), std::move(mem), bit});
    };
    add_mapper(0x01, 24); // VRC6
    add_mapper(0x02, 85); // VRC7
    if (nsf_.sound_chips & 0x04) {
        RomHeader hdr{};
        hdr.format = RomFormat::Nes2;
        hdr.mapper = 20;
        hdr.prg_rom_size = fds_bios_size;
        hdr.prg_ram_size = 32768;
        hdr.chr_ram_size = 8192;
        std::vector<std::uint8_t> empty_side(fds_side_size, 0);
        std::string err;
        if (auto disk = FdsDisk::load(empty_side, err)) {
            auto fds = std::make_unique<FdsBoard>(hdr, std::move(*disk));
            fds->power();
            fds->cpu_write(0x4023, 0x02, 0); // enable FDS wavetable audio
            chips_.push_back({std::move(fds), {}, 0x04});
        }
    }
    add_mapper(0x08, 5);  // MMC5
    add_mapper(0x10, 19); // Namco 163
    add_mapper(0x20, 69); // Sunsoft 5B
}

void NsfBoard::build_driver_rom() {
    driver_.fill(0xea); // NOP
    std::size_t p = 0;
    auto emit = [&](std::initializer_list<std::uint8_t> bytes) {
        for (auto b : bytes) driver_[p++] = b;
    };

    // $4100: Reset / Track Init
    emit({0x78, 0xd8, 0xa2, 0xff, 0x9a}); // SEI; CLD; LDX #$FF; TXS
    emit({0x8d, 0xfe, 0x41});             // STA $41FE (C++ prepare_song)
    emit({0xa9, 0x00, 0xaa});             // LDA #$00; TAX
    const std::size_t clr_loop = p;
    emit({0x95, 0x00,                     // STA $00,X
          0x9d, 0x00, 0x01,               // STA $0100,X
          0x9d, 0x00, 0x02,
          0x9d, 0x00, 0x03,
          0x9d, 0x00, 0x04,
          0x9d, 0x00, 0x05,
          0x9d, 0x00, 0x06,
          0x9d, 0x00, 0x07,
          0xe8});                         // INX
    emit({0xd0, static_cast<std::uint8_t>(static_cast<int>(clr_loop) - static_cast<int>(p + 2))});

    // Silence & enable APU ($4000-$4013 = 0, $4015 = 0, $4015 = $0F, $4017 = $40)
    emit({0xa2, 0x13, 0xa9, 0x00});       // LDX #$13; LDA #$00
    const std::size_t apu_loop = p;
    emit({0x9d, 0x00, 0x40, 0xca});       // STA $4000,X; DEX
    emit({0x10, static_cast<std::uint8_t>(static_cast<int>(apu_loop) - static_cast<int>(p + 2))});
    emit({0x8d, 0x15, 0x40});             // STA $4015
    emit({0xa9, 0x0f, 0x8d, 0x15, 0x40}); // LDA #$0F; STA $4015
    emit({0xa9, 0x40, 0x8d, 0x17, 0x40}); // LDA #$40; STA $4017

    // First INIT call: A = song ($41FD), X = pal ($41FC), Y = 0
    emit({0xad, 0xfd, 0x41,               // LDA $41FD
          0xae, 0xfc, 0x41,               // LDX $41FC
          0xa0, 0x00,                     // LDY #$00
          0x20, 0xe0, 0x41});             // JSR $41E0 -> JMP ($41F0)

    // Enable play timer ($41FF)
    emit({0x8d, 0xff, 0x41});             // STA $41FF

    if ((nsf_.nsf2_flags & 0x10) && !(nsf_.nsf2_flags & 0x20)) {
        emit({0x58});                     // CLI when IRQ timer enabled without non-returning INIT
    }
    if (nsf_.nsf2_flags & 0x20) {
        // Second NSF2 non-returning INIT call with Y = $80
        emit({0xad, 0xfd, 0x41,
              0xae, 0xfc, 0x41,
              0xa0, 0x80,
              0x20, 0xe0, 0x41});
    }

    // Idle loop: if multi-song and returning INIT, poll controller 1 for Left/Right track switch
    const std::size_t idle_loop = p;
    if (nsf_.total_songs > 1 && !(nsf_.nsf2_flags & 0x20)) {
        emit({0xa9, 0x01, 0x8d, 0x16, 0x40,
              0xa9, 0x00, 0x8d, 0x16, 0x40,
              0xa9, 0x00, 0x8d, 0xf7, 0x41,
              0xa2, 0x08});
        const std::size_t pad_loop = p;
        emit({0xad, 0x16, 0x40, 0x4a, 0x2e, 0xf7, 0x41, 0xca});
        emit({0xd0, static_cast<std::uint8_t>(static_cast<int>(pad_loop) - static_cast<int>(p + 2))});
        emit({0x8d, 0xf6, 0x41,
              0xad, 0xf8, 0x41,
              0xf0, 0x03,
              0x4c, 0x00, 0x41});         // JMP $4100 on track switch
    }
    emit({0x4c, static_cast<std::uint8_t>(idle_loop & 0xff), 0x41}); // JMP idle_loop

    // $4180: NMI Play routine
    p = 0x80;
    emit({0x48, 0x8a, 0x48, 0x98, 0x48}); // PHA; TXA; PHA; TYA; PHA
    if (!(nsf_.nsf2_flags & 0x20)) {
        emit({0x58});                     // CLI so PLAY does not block NSF2 IRQs
    }
    if (!(nsf_.nsf2_flags & 0x40)) {
        emit({0x20, 0xe3, 0x41});         // JSR $41E3 -> JMP ($41F2)
    }
    emit({0x68, 0xa8, 0x68, 0xaa, 0x68, 0x40}); // PLA; TAY; PLA; TAX; PLA; RTI

    // $41AF: Default safe RTI for IRQ vector
    driver_[0xaf] = 0x40;

    // $41E0 / $41E3: Indirect trampolines to INIT and PLAY
    driver_[0xe0] = 0x6c; driver_[0xe1] = 0xf0; driver_[0xe2] = 0x41;
    driver_[0xe3] = 0x6c; driver_[0xe4] = 0xf2; driver_[0xe5] = 0x41;

    driver_[0xf0] = static_cast<std::uint8_t>(nsf_.init_addr & 0xff);
    driver_[0xf1] = static_cast<std::uint8_t>(nsf_.init_addr >> 8);
    driver_[0xf2] = static_cast<std::uint8_t>(nsf_.play_addr & 0xff);
    driver_[0xf3] = static_cast<std::uint8_t>(nsf_.play_addr >> 8);
}

void NsfBoard::prepare_song() {
    wram_.fill(0);
    irq_vector_ = {0xaf, 0x41};
    play_enabled_ = false;
    play_nmi_pending_ = false;
    play_counter_ = play_period_;
    irq_reload_ = irq_counter_ = 0;
    irq_enabled_ = nsf_irq_ = false;
    track_switch_requested_ = false;

    const std::size_t page_count = std::max<std::size_t>(1, prg_pages_.size() / 0x1000);
    if (nsf_.sound_chips & 0x04) {
        fds_ram_.assign(0xa000, 0);
        if (nsf_.bankswitched) {
            active_banks_[0] = nsf_.banks[6];
            active_banks_[1] = nsf_.banks[7];
            for (std::size_t i = 0; i < 8; ++i) active_banks_[2 + i] = nsf_.banks[i];
        } else {
            for (std::size_t i = 0; i < 10; ++i) active_banks_[i] = static_cast<std::uint8_t>(i);
        }
        for (std::size_t slot = 0; slot < 10; ++slot) {
            const std::size_t bank = active_banks_[slot] % page_count;
            if (bank * 0x1000 < prg_pages_.size()) {
                std::copy_n(prg_pages_.begin() + static_cast<std::ptrdiff_t>(bank * 0x1000),
                            0x1000, fds_ram_.begin() + static_cast<std::ptrdiff_t>(slot * 0x1000));
            }
        }
    } else {
        if (nsf_.bankswitched) {
            for (std::size_t i = 0; i < 8; ++i) active_banks_[2 + i] = nsf_.banks[i];
        } else {
            for (std::size_t i = 0; i < 8; ++i) active_banks_[2 + i] = static_cast<std::uint8_t>(i);
        }
    }

    for (auto& c : chips_) {
        c.mapper->power();
        if (c.bit == 0x04) c.mapper->cpu_write(0x4023, 0x02, 0);
        if (c.bit == 0x08) c.mapper->cpu_write(0x5015, 0x03, 0);
    }
}

void NsfBoard::power() {
    current_song_ = static_cast<std::uint8_t>(nsf_.starting_song);
    prev_buttons_ = 0;
    reset_vector_active_ = true;
    prepare_song();
}

void NsfBoard::reset() {
    reset_vector_active_ = true;
    prepare_song();
}

bool NsfBoard::irq() const {
    return nsf_irq_;
}

bool NsfBoard::poll_nmi() {
    if (!play_nmi_pending_) return false;
    play_nmi_pending_ = false;
    return true;
}

float NsfBoard::audio() const {
    float sum = 0.f;
    for (const auto& c : chips_) sum += c.mapper->audio();
    return sum;
}

MemoryMapping NsfBoard::cpu_mapping(std::uint16_t, const CartridgeMemory&, MemoryOperation) const {
    return {};
}

MemoryMapping NsfBoard::chr_mapping(std::uint16_t address, const CartridgeMemory& memory,
                                    MemoryOperation op) const {
    return Mapper::chr_mapping(address, memory, op);
}

CpuBusValue NsfBoard::cpu_peek(std::uint16_t address, CpuBusValue mapped) const {
    if (address == 0x401d && (nsf_.nsf2_flags & 0x10)) {
        return {static_cast<std::uint8_t>(nsf_irq_ ? 0x80 : 0x00), 0x80};
    }
    if (address >= 0x4100 && address <= 0x41ff) {
        if (address == 0x41fd) return {current_song_, 0xff};
        if (address == 0x41fc) return {static_cast<std::uint8_t>(pal_mode_ ? 1 : 0), 0xff};
        if (address == 0x41f8) return {static_cast<std::uint8_t>(track_switch_requested_ ? 1 : 0), 0xff};
        return {driver_[address & 0xff], 0xff};
    }
    for (const auto& c : chips_) {
        if (c.bit == 0x04 && ((address >= 0x4040 && address <= 0x407f) || address == 0x4090 || address == 0x4092))
            return c.mapper->cpu_peek(address, mapped);
        if (c.bit == 0x08 && (address == 0x5015 || address == 0x5205 || address == 0x5206))
            return c.mapper->cpu_peek(address, mapped);
        if (c.bit == 0x10 && address == 0x4800)
            return c.mapper->cpu_peek(address, mapped);
    }
    const bool vector_overlay = (nsf_.nsf2_flags & 0x30) != 0 || play_enabled_;
    if (address >= 0xfffa) {
        if ((address == 0xfffc || address == 0xfffd) && (reset_vector_active_ || vector_overlay)) {
            return {static_cast<std::uint8_t>(address == 0xfffc ? 0x00 : 0x41), 0xff};
        }
        if ((address == 0xfffa || address == 0xfffb) && vector_overlay) {
            return {static_cast<std::uint8_t>(address == 0xfffa ? 0x80 : 0x41), 0xff};
        }
        if ((address == 0xfffe || address == 0xffff) && (nsf_.nsf2_flags & 0x10)) {
            return {irq_vector_[address & 1], 0xff};
        }
    }
    if (nsf_.sound_chips & 0x04) {
        if (address >= 0x6000) return {fds_ram_[address - 0x6000], 0xff};
    } else {
        if (address >= 0x6000 && address < 0x8000) return {wram_[address - 0x6000], 0xff};
        if (address >= 0x8000) {
            const std::size_t slot = 2 + ((address - 0x8000) >> 12);
            const std::size_t pages = std::max<std::size_t>(1, prg_pages_.size() / 0x1000);
            const std::size_t idx = (active_banks_[slot] % pages) * 0x1000 + (address & 0x0fff);
            return {prg_pages_[idx], 0xff};
        }
    }
    return mapped;
}

CpuBusValue NsfBoard::cpu_read(std::uint16_t address, CpuBusValue mapped) {
    const auto val = cpu_peek(address, mapped);
    if (address == 0x401d && (nsf_.nsf2_flags & 0x10)) {
        nsf_irq_ = false;
    } else if (address == 0xfffd && reset_vector_active_) {
        reset_vector_active_ = false;
    } else if (address == 0x41f8) {
        track_switch_requested_ = false;
    }
    for (auto& c : chips_) {
        if (c.bit == 0x10 && address == 0x4800) return c.mapper->cpu_read(address, mapped);
    }
    return val;
}

bool NsfBoard::cpu_write(std::uint16_t address, std::uint8_t value, std::uint64_t cycle) {
    if (nsf_.nsf2_flags & 0x10) {
        if (address == 0x401b) { irq_reload_ = (irq_reload_ & 0xff00u) | value; return true; }
        if (address == 0x401c) { irq_reload_ = (irq_reload_ & 0x00ffu) | (static_cast<std::uint16_t>(value) << 8); return true; }
        if (address == 0x401d) {
            irq_enabled_ = (value & 0x01) != 0;
            if (irq_enabled_) irq_counter_ = irq_reload_;
            else nsf_irq_ = false;
            return true;
        }
        if (address == 0xfffe || address == 0xffff) {
            irq_vector_[address & 1] = value;
            return true;
        }
    }

    if (address == 0x41fe) {
        prepare_song();
        return true;
    }
    if (address == 0x41ff) {
        play_enabled_ = true;
        play_counter_ = play_period_;
        return true;
    }
    if (address == 0x41f7) {
        driver_[0xf7] = value;
        return true;
    }
    if (address == 0x41f6) {
        const std::uint8_t pad = driver_[0xf7];
        const std::uint8_t pressed = static_cast<std::uint8_t>(pad & ~prev_buttons_);
        prev_buttons_ = pad;
        if (nsf_.total_songs > 1) {
            // Shift left into driver_[0xf7] puts A in bit 7, B in bit 6, Right in bit 0, Left in bit 1
            if (pressed & 0x81) {
                current_song_ = static_cast<std::uint8_t>((current_song_ + 1) % nsf_.total_songs);
                track_switch_requested_ = true;
            } else if (pressed & 0x42) {
                current_song_ = static_cast<std::uint8_t>((current_song_ + nsf_.total_songs - 1) % nsf_.total_songs);
                track_switch_requested_ = true;
            }
        }
        return true;
    }

    if (address >= 0x5ff6 && address <= 0x5fff) {
        const std::size_t pages = std::max<std::size_t>(1, prg_pages_.size() / 0x1000);
        if (nsf_.sound_chips & 0x04) {
            const std::size_t slot = address - 0x5ff6;
            active_banks_[slot] = value;
            const std::size_t bank = value % pages;
            std::copy_n(prg_pages_.begin() + static_cast<std::ptrdiff_t>(bank * 0x1000),
                        0x1000, fds_ram_.begin() + static_cast<std::ptrdiff_t>(slot * 0x1000));
        } else if (address >= 0x5ff8) {
            active_banks_[2 + (address - 0x5ff8)] = value;
        }
        return true;
    }

    for (auto& c : chips_) {
        c.mapper->cpu_write(address, value, cycle);
        if (address >= 0x4800 && address < 0x6000) c.mapper->write_memory_register(address, value, cycle, c.memory);
        else if (address >= 0x8000) c.mapper->write_prg(address, value, cycle);
    }

    if (nsf_.sound_chips & 0x04) {
        if (address >= 0x6000 && address < 0xe000) {
            fds_ram_[address - 0x6000] = value;
            return true;
        }
    } else if (address >= 0x6000 && address < 0x8000) {
        wram_[address - 0x6000] = value;
        return true;
    }
    return address >= 0x4020;
}

void NsfBoard::clock_m2(std::uint64_t cycle, CartridgeMemory&, std::uint16_t address) {
    if (play_enabled_ && !(nsf_.nsf2_flags & 0x40)) {
        if (play_counter_ <= 1) {
            play_counter_ = play_period_;
            play_nmi_pending_ = true;
        } else {
            --play_counter_;
        }
    }
    if (irq_enabled_) {
        if (irq_counter_ == 0) {
            irq_counter_ = irq_reload_;
            nsf_irq_ = true;
        } else {
            --irq_counter_;
        }
    }
    for (auto& c : chips_) c.mapper->clock_m2(cycle, c.memory, address);
}

void NsfBoard::sync_state(StateArchive& archive) {
    archive.fields(wram_, active_banks_, irq_vector_, current_song_, reset_vector_active_,
                   play_enabled_, play_nmi_pending_, play_counter_, irq_reload_, irq_counter_,
                   irq_enabled_, nsf_irq_, prev_buttons_, track_switch_requested_);
    if (!fds_ram_.empty()) archive.field(fds_ram_);
    for (auto& c : chips_) archive.device_record(*c.mapper);
    archive.valid &= current_song_ < nsf_.total_songs;
}

}
