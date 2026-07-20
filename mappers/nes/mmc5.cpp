#include "nes/mmc5.hpp"
#include "nes/mapper_registry.hpp"
#include "nes/state_archive.hpp"

#include <algorithm>

namespace nespole::nes {
namespace {
constexpr auto exram = MemoryRegion::Board;
constexpr auto legacy_ram = static_cast<MemoryRegion>(static_cast<unsigned>(MemoryRegion::Board) + 1);
constexpr unsigned bank_8k = 0x2000;
constexpr std::array lengths{10,254,20,2,40,4,80,6,160,8,60,10,14,12,26,14,
                             12,16,24,18,48,20,96,22,192,24,72,26,16,28,32,30};
constexpr std::array duty_masks{0x02,0x06,0x1e,0xf9};
constexpr unsigned audio_frame_cycles = 7424;
constexpr float dmc_full_scale = 159.79f / (22638.0f / 127 + 100);
constexpr float apu_pulse_unit = 95.88f / (8128.0f / 15 + 100);
constexpr float pcm_step = dmc_full_scale / (127 * apu_pulse_unit);
constexpr MemoryMapping fill(unsigned value) { return {MemoryRegion::Fill, value}; }
}

std::span<const MapperRegistration> mmc5_registrations() {
    static constexpr MapperRegistration entries[]{{{5, 0}, "MMC5", make_mapper<Mmc5>}};
    return entries;
}

Mmc5::Mmc5(const RomHeader& header)
    : CloneableMapper(header),
      legacy_ram_superset_(header.format != RomFormat::Nes2 && !header.prg_ram_size && !header.prg_nvram_size),
      legacy_battery_(header.battery) {
    power();
}

void Mmc5::power() {
    prg_banks_.fill(0);
    chr_banks_.fill(0);
    chr_mode_ = nametables_ = fill_tile_ = fill_color_ = 0;
    chr_last_b_ = tall_sprites_ = substitutions_ = false;
    split_bank_ = split_origin_ = extended_attr_ = 0;
    split_tile_ = 0;
    split_active_ = false;
    irq_target_ = idle_m2_ = factor1_ = factor2_ = 0;
    ppu_read_seen_ = false;
    end_frame(true);
    pulses_ = {};
    audio_divider_ = pulse_enable_ = dac_ = 0;
    reset();
}

void Mmc5::reset() {
    prg_mode_ = exram_mode_ = 3;
    protect1_ = 1;
    protect2_ = 2;
    prg_banks_[4] = 0xff;
    chr_high_ = split_control_ = split_scroll_ = 0;
    irq_enabled_ = pcm_read_ = pcm_irq_enable_ = pcm_trip_ = false;
}

void Mmc5::configure_memory(CartridgeMemory& memory) const {
    memory.add_board_region(exram, 1024, false);
    if (legacy_ram_superset_) {
        memory.add_board_region(legacy_ram, 7 * bank_8k, legacy_battery_);
        if (legacy_battery_) memory.set_raw_prg_extension(legacy_ram);
    }
}

MemoryMapping Mmc5::cpu_mapping(std::uint16_t address, const CartridgeMemory& memory, MemoryOperation) const {
    if (address >= 0x5c00 && address < 0x6000) {
        const auto access = exram_mode_ == 2 ? MemoryAccess::ReadWrite : exram_mode_ == 3 ? MemoryAccess::Read :
                            in_frame_ ? MemoryAccess::Write : MemoryAccess::None;
        return {exram, std::size_t(address & 0x3ff), access};
    }
    if (address < 0x6000) return {};

    unsigned bank = prg_banks_[0];
    if (address >= 0x8000) {
        const unsigned slot = (address - 0x8000) / bank_8k;
        const unsigned low_mask = prg_mode_ == 0 ? 3u :
                                  prg_mode_ == 1 || (prg_mode_ == 2 && slot < 2) ? 1u : 0u;
        const unsigned reg = (slot | low_mask) + 1;
        bank = (prg_banks_[reg] & ~low_mask) | (slot & low_mask);
        if (reg == 4 || (bank & 0x80)) {
            const auto offset = (bank & 0x7f) * bank_8k + (address & 0x1fff);
            return {MemoryRegion::PrgRom, offset % memory.bytes(MemoryRegion::PrgRom).size()};
        }
    }

    bank &= 15;
    const auto ram_access = protect1_ == 2 && protect2_ == 1 ? MemoryAccess::ReadWrite : MemoryAccess::Read;
    constexpr std::array regions{MemoryRegion::PrgNvram, MemoryRegion::PrgRam,
                                 MemoryRegion::TrainerRam, legacy_ram};
    std::size_t size{};
    for (const auto region : regions) size += memory.bytes(region).size();
    if (!size) return {};
    if (size <= 4 * bank_8k) {
        if (bank & 4) {
            // ETROM uses two mirrored 8 KiB chips; EKROM and EWROM have no second chip.
            if (size != 2 * bank_8k) return {};
            bank = 1;
        } else if (size == 2 * bank_8k) {
            bank = 0;
        }
    }
    if (size <= 8 * bank_8k) bank &= 7;
    auto offset = bank * bank_8k + std::size_t(address & 0x1fff);
    if (size <= bank_8k) offset %= size;
    for (const auto region : regions) {
        const auto region_size = memory.bytes(region).size();
        if (offset < region_size) return {region, offset, ram_access};
        offset -= region_size;
    }
    return {};
}

std::size_t Mmc5::chr_offset(std::uint16_t address, bool set_b) const {
    const unsigned shift = 3 - chr_mode_;
    const unsigned mask = (1u << shift) - 1;
    const unsigned index = (address >> 10) | mask;
    const auto bank = chr_banks_[set_b ? 8 + (index & 3) : index] & ~mask;
    return (bank << 10) | (address & ((0x400 << shift) - 1));
}

MemoryMapping Mmc5::map_chr(std::size_t offset, const CartridgeMemory& memory) const {
    if (const auto rom = memory.bytes(MemoryRegion::ChrRom); !rom.empty())
        return {MemoryRegion::ChrRom, offset % rom.size()};
    constexpr std::array regions{MemoryRegion::ChrRam, MemoryRegion::ChrNvram, MemoryRegion::ChrCompatRam};
    std::size_t size{};
    for (const auto region : regions) size += memory.bytes(region).size();
    if (!size) return {};
    offset %= size;
    for (const auto region : regions) {
        const auto region_size = memory.bytes(region).size();
        if (offset < region_size) return {region, offset, MemoryAccess::ReadWrite};
        offset -= region_size;
    }
    return {};
}

MemoryMapping Mmc5::chr_mapping(std::uint16_t address, const CartridgeMemory& memory, MemoryOperation) const {
    return map_chr(chr_offset(address, tall_sprites_ && chr_last_b_), memory);
}

MemoryMapping Mmc5::nametable_mapping(std::uint16_t address, MemoryOperation) const {
    const unsigned page = (nametables_ >> (2 * ((address >> 10) & 3))) & 3;
    const unsigned offset = address & 0x3ff;
    if (page < 2) return {MemoryRegion::Ciram, page * 0x400 + offset, MemoryAccess::ReadWrite};
    if (page == 2) return exram_mode_ < 2 ? MemoryMapping{exram, offset, MemoryAccess::ReadWrite} : fill(0);
    return fill(offset < 0x3c0 ? fill_tile_ : fill_color_ * 0x55);
}

std::optional<MemoryMapping> Mmc5::ppu_read_mapping(const PpuBusEvent& event, const CartridgeMemory& memory) {
    const auto address = event.address;
    const auto fetch = event.fetch;
    const auto dot = event.dot;
    if (!substitutions_) return std::nullopt;
    if (address < 0x2000 && fetch == PpuFetch::SpritePattern)
        return map_chr(chr_offset(address, false), memory);

    if (fetch == PpuFetch::BackgroundNametable) {
        // The first two columns are prefetched at the end of the preceding line.
        const bool prefetch = dot >= 321;
        const unsigned column = prefetch ? (dot - 321) / 8 : (dot - 1) / 8 + 2;
        const bool right = split_control_ & 0x40;
        split_active_ = exram_mode_ < 2 && (split_control_ & 0x80) && column < 32 &&
                        ((column >= (split_control_ & 31)) == right);
        if (split_active_) {
            const unsigned origin = in_frame_ ? split_origin_ : split_scroll_;
            const unsigned row = in_frame_ ? scanline_ + (prefetch || read_run_ == 3) : 0;
            const unsigned y = origin + row;
            const unsigned split_y = y < 256 && origin >= 240 ? y : (origin >= 240 ? y - 256 : y) % 240;
            split_tile_ = (split_y >> 3) * 32 + column;
            return MemoryMapping{exram, split_tile_};
        }
        if (exram_mode_ == 1) extended_attr_ = memory.read({exram, std::size_t(address & 0x3ff)}, 0);
    } else if (fetch == PpuFetch::BackgroundAttribute) {
        if (split_active_) {
            const unsigned offset = 0x3c0 | ((split_tile_ >> 4) & 0x38) | ((split_tile_ >> 2) & 7);
            const unsigned shift = ((split_tile_ >> 4) & 4) | (split_tile_ & 2);
            const auto attr = memory.read({exram, offset}, 0);
            return fill(((attr >> shift) & 3) * 0x55);
        }
        if (exram_mode_ == 1) return fill((extended_attr_ >> 6) * 0x55);
    } else if (address < 0x2000 && fetch == PpuFetch::BackgroundPattern) {
        // ExROM's CL wiring connects PPU A0-A2 directly to CHR ROM.
        if (split_active_)
            return map_chr(split_bank_ * 0x1000 + (address & 0xfff), memory);
        if (exram_mode_ == 1)
            return map_chr(((chr_high_ << 6) | (extended_attr_ & 63)) * 0x1000 + (address & 0xfff), memory);
        return map_chr(chr_offset(address, tall_sprites_), memory);
    }
    return std::nullopt;
}

void Mmc5::write_memory_register(std::uint16_t address, std::uint8_t, std::uint64_t, CartridgeMemory& memory) {
    if (address >= 0x5c00 && address < 0x6000 && exram_mode_ < 2 && !in_frame_)
        memory.write({exram, std::size_t(address & 0x3ff), MemoryAccess::Write}, 0);
}

CpuBusValue Mmc5::cpu_peek(std::uint16_t address, CpuBusValue mapped) const {
    const unsigned product = factor1_ * factor2_;
    switch (address) {
    case 0x5010: return {std::uint8_t(pcm_trip_ && pcm_irq_enable_ ? 0x80 : 0), 0x81};
    case 0x5015: return {std::uint8_t((pulses_[0].length ? 1 : 0) | (pulses_[1].length ? 2 : 0)), 0x03};
    case 0x5204: return {std::uint8_t((irq_pending_ ? 0x80 : 0) | (in_frame_ ? 0x40 : 0)), 0xc0};
    case 0x5205: return {std::uint8_t(product), 0xff};
    case 0x5206: return {std::uint8_t(product >> 8), 0xff};
    default: return mapped;
    }
}

CpuBusValue Mmc5::cpu_read(std::uint16_t address, CpuBusValue mapped) {
    const auto result = cpu_peek(address, mapped);
    if (address == 0x5204) irq_pending_ = false;
    if (address == 0x5010) pcm_trip_ = false;
    if (address == 0xfffa || address == 0xfffb) end_frame(true);
    if (pcm_read_ && address >= 0x8000 && address < 0xc000 && mapped.mask) write_dac(mapped.value);
    return result;
}

bool Mmc5::cpu_write(std::uint16_t address, std::uint8_t value, std::uint64_t) {
    if (address >= 0x5113 && address <= 0x5117) {
        prg_banks_[address - 0x5113] = value;
        return true;
    }
    if (address >= 0x5120 && address <= 0x512b) {
        const unsigned shift = 3 - chr_mode_;
        chr_banks_[address - 0x5120] = ((((chr_high_ << 8) | value) << shift) & 0x3ff) | (value & 1);
        chr_last_b_ = address >= 0x5128;
        return true;
    }
    if (address >= 0x5000 && address <= 0x5007) {
        const unsigned channel = (address >> 2) & 1;
        pulses_[channel].write(address & 3, value, pulse_enable_ & (1 << channel));
        return true;
    }
    switch (address) {
    case 0x2000: tall_sprites_ = value & 0x20; break;
    case 0x2001: {
        const bool enabled = value & 0x18;
        if (!enabled || !substitutions_) end_frame(enabled);
        substitutions_ = enabled;
        break;
    }
    case 0x4014: end_frame(true); break;
    case 0x5010: pcm_read_ = value & 1; pcm_irq_enable_ = value & 0x80; break;
    case 0x5011: if (!pcm_read_) write_dac(value); break;
    case 0x5015:
        pulse_enable_ = value & 3;
        for (unsigned i = 0; i < pulses_.size(); ++i)
            if (!(pulse_enable_ & (1 << i))) pulses_[i].length = 0;
        break;
    case 0x5100: prg_mode_ = value & 3; break;
    case 0x5101: chr_mode_ = value & 3; break;
    case 0x5102: protect1_ = value & 3; break;
    case 0x5103: protect2_ = value & 3; break;
    case 0x5104: exram_mode_ = value & 3; break;
    case 0x5105: nametables_ = value; break;
    case 0x5106: fill_tile_ = value; break;
    case 0x5107: fill_color_ = value & 3; break;
    case 0x5130: chr_high_ = value & 3; break;
    case 0x5200: split_control_ = value; break;
    case 0x5201: split_scroll_ = value; break;
    case 0x5202: split_bank_ = value; break;
    case 0x5203: irq_target_ = value; break;
    case 0x5204: irq_enabled_ = value & 0x80; break;
    case 0x5205: factor1_ = value; break;
    case 0x5206: factor2_ = value; break;
    default: return false;
    }
    return true;
}

void Mmc5::end_frame(bool acknowledge) {
    in_frame_ = false;
    last_read_ = read_run_ = 0;
    if (acknowledge) {
        irq_pending_ = false;
        scanline_ = 0;
    }
}

void Mmc5::detect_scanline() {
    if (!in_frame_) {
        in_frame_ = true;
        irq_pending_ = false;
        scanline_ = 0;
        split_origin_ = split_scroll_;
    } else if (++scanline_ == 240) {
        end_frame(true);
    } else if (irq_target_ && scanline_ == irq_target_) {
        irq_pending_ = true;
    }
}

void Mmc5::ppu_bus(const PpuBusEvent& event) {
    if (event.phase != PpuBusPhase::Read) return;
    ppu_read_seen_ = true;
    if (read_run_ == 3) detect_scanline();
    if (event.address >= 0x2000 && event.address < 0x3000)
        read_run_ = event.address == last_read_ ? std::min(4, read_run_ + 1) : 1;
    else read_run_ = 0;
    last_read_ = event.address;
}

void Mmc5::ppu_status_read(std::uint8_t value) {
    if (value & 0x80) end_frame(true);
}

void Mmc5::Pulse::write(unsigned reg, std::uint8_t value, bool enabled) {
    switch (reg) {
    case 0: control = value; break;
    case 2: period = (period & 0x700) | value; break;
    case 3:
        period = (period & 0xff) | ((value & 7) << 8);
        if (enabled) length = lengths[value >> 3];
        phase = 0;
        restart = true;
        break;
    }
}

void Mmc5::Pulse::clock_timer() {
    if (timer) --timer;
    else {
        timer = period;
        phase = (phase + 1) & 7;
    }
}

void Mmc5::Pulse::clock_envelope_length() {
    const unsigned rate = control & 15;
    if (!(control & 0x20) && length) --length;
    if (restart) {
        restart = false;
        envelope = 15;
        divider = rate;
    } else if (divider) {
        --divider;
    } else {
        divider = rate;
        if (envelope) --envelope;
        else if (control & 0x20) envelope = 15;
    }
}

unsigned Mmc5::Pulse::output() const {
    if (!length || !(duty_masks[control >> 6] & (1 << phase))) return 0;
    return control & 0x10 ? control & 15 : envelope;
}

void Mmc5::write_dac(std::uint8_t value) {
    pcm_trip_ = value == 0;
    if (value) dac_ = value;
}

void Mmc5::clock_m2(std::uint64_t cycle) {
    if (ppu_read_seen_) idle_m2_ = 0;
    else if (idle_m2_ < 3 && ++idle_m2_ == 3) end_frame(false);
    ppu_read_seen_ = false;

    if (!(cycle & 1))
        for (auto& pulse : pulses_) pulse.clock_timer();
    if (++audio_divider_ == audio_frame_cycles) {
        audio_divider_ = 0;
        for (auto& pulse : pulses_) pulse.clock_envelope_length();
    }
}

bool Mmc5::irq() const {
    return (irq_pending_ && irq_enabled_) || (pcm_trip_ && pcm_irq_enable_);
}

float Mmc5::audio() const {
    const auto pulse = (pulses_[0].output() + pulses_[1].output()) / 15.f;
    return expansion_audio::mmc5.apply(pulse + dac_ * pcm_step);
}

void Mmc5::Pulse::sync(StateArchive& state) {
    state.fields(period, timer, control, phase, length, envelope, divider, restart);
    state.valid &= period < 0x800 && timer < 0x800 && phase < 8 && envelope < 16 && divider < 16;
}

void Mmc5::sync_state(StateArchive& state) {
    state.fields(prg_banks_, chr_banks_, prg_mode_, chr_mode_, protect1_, protect2_, exram_mode_,
                 nametables_, fill_tile_, fill_color_, chr_high_, chr_last_b_, tall_sprites_, substitutions_,
                 split_control_, split_scroll_, split_bank_, split_origin_, split_tile_,
                 extended_attr_, split_active_, scanline_, irq_target_, read_run_, idle_m2_, last_read_,
                 in_frame_, irq_pending_, irq_enabled_, ppu_read_seen_, factor1_, factor2_,
                 audio_divider_, pulse_enable_, dac_, pcm_read_, pcm_irq_enable_, pcm_trip_);
    for (auto& pulse : pulses_) pulse.sync(state);
    state.valid &= prg_mode_ < 4 && chr_mode_ < 4 && protect1_ < 4 && protect2_ < 4 && exram_mode_ < 4 &&
                   fill_color_ < 4 && chr_high_ < 4 && split_tile_ < 1024 && read_run_ <= 4 &&
                   idle_m2_ <= 3 && last_read_ < 0x4000 && audio_divider_ < audio_frame_cycles && pulse_enable_ < 4 &&
                   std::ranges::all_of(chr_banks_, [](auto bank) { return bank < 1024; });
}

}
