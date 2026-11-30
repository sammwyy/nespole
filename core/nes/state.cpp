#include "nes/nes.hpp"
#include "nes/state_archive.hpp"

#include <algorithm>
#include <memory>

namespace nespole::nes {
namespace {
constexpr std::uint32_t legacy_signature = 0x3250534e; // NSP2
constexpr std::uint32_t mapper_signature = 0x3350534e; // NSP3
constexpr std::uint32_t memory_signature = 0x3450534e; // NSP4
constexpr std::uint32_t controls_signature = 0x3550534e; // NSP5
constexpr std::uint32_t signature = 0x3650534e; // NSP6
std::uint64_t checksum(std::span<const std::uint8_t> bytes) {
    std::uint64_t hash = 14695981039346656037ull;
    for (auto byte : bytes) hash = (hash ^ byte) * 1099511628211ull;
    return hash;
}
}

void StateArchive::cartridge(Cartridge& cart, Layout layout) {
    auto& memory = cart.memory_;
    auto prg_nvram = memory.writable_bytes(MemoryRegion::PrgNvram);
    auto prg_ram = memory.writable_bytes(MemoryRegion::PrgRam);
    auto trainer_ram = memory.writable_bytes(MemoryRegion::TrainerRam);
    fields(prg_nvram, prg_ram, trainer_ram);
    auto& board = *cart.board_;
    if (layout == Layout::FixedMapper) {
        LegacyMapperState s;
        fields(s.mirror, s.bank, s.select, s.shift, s.control, s.banks,
               s.last_serial_write, s.a12_low_since, s.a12, s.latch0, s.latch1,
               s.ram_enable, s.ram_protect, s.irq_counter, s.irq_latch, s.irq_reload, s.irq_enable, s.irq);
        if (valid && s.mirror >= Mirror::Horizontal && s.mirror <= Mirror::Four) board.restore_legacy(s);
        else valid = false;
    } else device_record(board);
    if (!valid) return;
    auto chr_ram = memory.writable_bytes(MemoryRegion::ChrRam);
    auto chr_nvram = memory.writable_bytes(MemoryRegion::ChrNvram);
    auto chr_compat_ram = memory.writable_bytes(MemoryRegion::ChrCompatRam);
    if (layout >= Layout::MemoryRegions || memory.bytes(MemoryRegion::ChrRom).empty())
        fields(chr_ram, chr_nvram, chr_compat_ram);
    else {
        std::ranges::fill(chr_ram, 0);
        std::ranges::fill(chr_nvram, 0);
    }
    const bool board_memory_present = layout >= Layout::MemoryRegions && !legacy_board_memory;
    for (auto& [id, region] : memory.board_) {
        if (board_memory_present) field(region.bytes);
        else std::ranges::fill(region.bytes, 0);
    }
    if (layout < Layout::Controls || !valid) return;
    if (cart.dip_count()) {
        auto value = cart.dip_value();
        field(value);
        if (!output && valid) valid = cart.set_dip(value);
    }
    for (const auto kind : {PeripheralKind::BarcodeReader, PeripheralKind::Keyboard,
                            PeripheralKind::Sensor, PeripheralKind::SubCartridge, PeripheralKind::Display,
                            PeripheralKind::Tape}) {
        if (!valid) return;
        if (auto* peripheral = cart.peripheral(kind)) {
            auto stored_kind = kind;
            field(stored_kind);
            if (valid && stored_kind == kind) device_record(*peripheral);
            else valid = false;
        }
    }
}

void StateArchive::payload(Nes& n, Layout layout) {
    auto& c = n.cpu_;
    fields(c.pc, c.a, c.x, c.y, c.sp, c.p, c.jammed, c.pending_, c.sampled_, c.nmi_sample_);
    fields(n.ram_, n.input_, n.latched_input_, n.shift_delay_, n.strobe_, n.strobed_, n.nmi_line_,
           n.nmi_pending_, n.dma_pending_, n.dma_page_, n.data_bus_, n.internal_bus_, n.cycles_);

    cartridge(n.cart_, layout);
    if (!valid) return;

    auto& p = n.ppu_;
    auto cart_vram = n.cart_.memory_.writable_bytes(MemoryRegion::CartVram);
    fields(p.pixels, p.frames, p.dots, p.scanline, p.dot, p.ciram_, cart_vram,
           p.palette_, p.oam_, p.secondary_, p.secondary_index_, p.decay_);
    for (auto& s : p.sprites_) fields(s.x, s.attr, s.lo, s.hi, s.index);
    if (!output) {
        p.sprite_valid_mask_ = 0;
        for (unsigned i = 0; i < p.sprites_.size(); ++i)
            if (p.sprites_[i].index != 0xff) p.sprite_valid_mask_ |= static_cast<std::uint8_t>(1u << i);
        p.rebuild_color_lut();
    }
    fields(p.ctrl_, p.mask_, p.pending_mask_, p.status_, p.oamaddr_, p.bus_, p.buffer_, p.oam_bus_,
           p.tile_, p.attr_, p.lo_, p.hi_, p.sprite_y_, p.sprite_tile_, p.sprite_attr_, p.v_, p.t_,
           p.bg_lo_, p.bg_hi_, p.at_lo_, p.at_hi_, p.fine_x_, p.eval_n_, p.eval_m_, p.eval_count_,
           p.eval_byte_, p.overflow_bytes_, p.secondary_addr_, p.address_copy_, p.hit_dot_,
           p.overflow_dot_, p.mask_update_, p.corrupt_row_, p.latch_, p.odd_, p.skipped_dot_,
           p.suppress_vblank_, p.eval_done_, p.secondary_full_, p.overflow_found_, p.address_latch_,
           p.vram_data_, p.read_pipeline_, p.vram_address_, p.pending_data_write_, p.data_write_pending_);

    auto& a = n.apu_;
    const auto accum_bits = std::bit_cast<std::uint32_t>(a.dac_accum_);
    if (output) {
        a.pulse_[0].duty = (a.pulse_[0].duty & 0xffffu) | (accum_bits << 16);
        a.pulse_[1].duty = (a.pulse_[1].duty & 0xffffu) | (accum_bits & 0xffff0000u);
    }
    const auto envelope = [this](Apu::Envelope& e) {
        fields(e.period, e.divider, e.level, e.start, e.loop, e.constant);
    };
    for (auto& pulse : a.pulse_) {
        envelope(pulse.envelope);
        fields(pulse.timer, pulse.period, pulse.phase, pulse.duty, pulse.length, pulse.halt,
               pulse.sweep_shift, pulse.sweep_period, pulse.sweep_divider, pulse.sweep_enable,
               pulse.sweep_negate, pulse.sweep_reload);
    }
    const std::uint32_t restored_accum = (a.pulse_[0].duty >> 16) | (a.pulse_[1].duty & 0xffff0000u);
    a.pulse_[0].duty &= 0xffffu;
    a.pulse_[1].duty &= 0xffffu;
    if (!output) a.dac_accum_ = std::bit_cast<float>(restored_accum);
    envelope(a.noise_env_);
    fields(a.enables_, a.frame_clock_, a.length_reload_, a.frame_reset_, a.pending_4017_, a.block_frame_tick_,
           a.five_step_, a.inhibit_, a.frame_irq_, a.frame_irq_line_, a.clear_frame_irq_,
           a.tri_period_, a.tri_timer_, a.tri_phase_, a.tri_length_, a.tri_linear_, a.tri_reload_value_,
           a.tri_control_, a.tri_reload_, a.tri_halt_, a.noise_halt_, a.noise_length_, a.noise_timer_,
           a.noise_period_, a.noise_lfsr_, a.noise_short_, a.dmc_lfsr_, a.dmc_rate_, a.dmc_level_,
           a.dmc_size_, a.dmc_left_, a.dmc_start_, a.dmc_address_, a.dmc_bits_, a.dmc_shift_,
           a.dmc_buffer_, a.dmc_delay_, a.dmc_disable_, a.dmc_loop_, a.dmc_irq_enable_,
           a.dmc_irq_, a.dmc_silence_, a.dmc_request_, a.dmc_implicit_, a.dmc_arm_implicit_,
           a.dmc_active_, a.sample_clock_, a.last_mix_, a.high_pass_);
    if (!output) a.cached_tnd_key_ = 0xffffffffu;

    auto& vs = n.vs_;
    if (vs.active()) {
        if (layout < Layout::VsSystem) vs.power();
        else {
            fields(vs.dip_, vs.arcade_input_, vs.protection_index_, vs.chr_bank_, vs.coin_counter_line_);
            valid &= !(vs.arcade_input_ & ~(ArcadeCoin1 | ArcadeCoin2 | ArcadeService)) &&
                vs.protection_index_ <= (vs.hardware_ == 3 ? 1 : 31);
        }
    }
    if (n.model_ == ConsoleModel::NES_PAL) {
        field(n.pal_subcycle_);
        valid &= n.pal_subcycle_ < 5;
    }
    if (n.dual_.sub && layout >= Layout::VsSystem) {
        fields(n.vs_.out1_, n.dual_.owned_wram, n.dual_.external_irq, n.dual_.wram_access,
               n.dual_.sub->vs_.out1_, n.dual_.sub->dual_.external_irq, n.dual_.sub->dual_.wram_access);
        payload(*n.dual_.sub, layout);
        if (!output && valid) n.stitch_dual_framebuffer();
    }
}

bool StateArchive::bounds(const Nes& n) {
    const auto& p = n.ppu_;
    const auto& a = n.apu_;
    const int max_scanline = (n.model_ == ConsoleModel::NES_PAL || n.model_ == ConsoleModel::Dendy) ? 311 : 261;
    return p.scanline >= 0 && p.scanline <= max_scanline && p.dot >= 0 && p.dot <= 340 &&
        p.fine_x_ < 8 && p.secondary_addr_ < 32 && p.eval_n_ < 64 && p.eval_m_ < 4 &&
        p.eval_count_ <= 8 && p.eval_byte_ < 4 && p.corrupt_row_ >= -1 && p.corrupt_row_ < 32 &&
        a.pulse_[0].duty < 4 && a.pulse_[1].duty < 4 &&
        a.pulse_[0].phase < 8 && a.pulse_[1].phase < 8 &&
        a.pulse_[0].sweep_shift < 8 && a.pulse_[1].sweep_shift < 8 &&
        a.tri_phase_ < 32 && a.noise_period_ < 16 && a.dmc_rate_ < 16;
}

std::vector<std::uint8_t> Nes::save_state() const {
    if (!cart_.loaded()) return {};
    auto snapshot = std::make_unique<Nes>(*this);
    std::vector<std::uint8_t> bytes;
    bytes.reserve(256 * 1024);
    auto version = signature;
    StateArchive archive{&bytes};
    archive.fields(version, snapshot->rom_identity_, snapshot->model_);
    archive.payload(*snapshot, StateArchive::Layout::VsSystem);
    auto hash = checksum(bytes);
    archive.field(hash);
    return bytes;
}

bool Nes::load_state(std::span<const std::uint8_t> bytes, std::string& error) {
    if (!cart_.loaded() || bytes.size() < 24) {
        error = "No cartridge or incomplete save state";
        return false;
    }
    std::uint64_t hash{};
    StateArchive trailer{nullptr, bytes.last(8)};
    trailer.field(hash);
    bytes = bytes.first(bytes.size() - 8);
    StateArchive archive{nullptr, bytes};
    std::uint32_t version{};
    std::uint64_t rom{};
    ConsoleModel model{};
    archive.fields(version, rom, model);
    if ((version != signature && version != controls_signature && version != memory_signature &&
         version != mapper_signature && version != legacy_signature) ||
        rom != rom_identity_ || model != model_) {
        error = "Save state belongs to another cartridge, console model or version";
        return false;
    }
    auto snapshot = std::make_unique<Nes>(*this);
    const auto layout = version == legacy_signature ? StateArchive::Layout::FixedMapper :
                        version == mapper_signature ? StateArchive::Layout::MapperRecord :
                        version == memory_signature ? StateArchive::Layout::MemoryRegions :
                        version == controls_signature ? StateArchive::Layout::Controls : StateArchive::Layout::VsSystem;
    archive.payload(*snapshot, layout);
    if (!archive.valid || !archive.input.empty() || hash != checksum(bytes) || !StateArchive::bounds(*snapshot)) {
        error = "Damaged save state";
        return false;
    }
    snapshot->apu_.samples.clear();
    *this = std::move(*snapshot);
    error.clear();
    return true;
}
}
