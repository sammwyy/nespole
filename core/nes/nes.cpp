#include "nes/nes.hpp"
#include "nes/datach.hpp"

#include <algorithm>

namespace nespole::nes {

Nes::DualState::DualState(const DualState& o)
    : sub(o.sub ? std::make_unique<Nes>(*o.sub) : nullptr),
      owned_wram(o.owned_wram),
      combined_pixels(o.combined_pixels),
      is_sub(o.is_sub),
      external_irq(o.external_irq),
      wram_access(o.wram_access),
      dual_hw(o.dual_hw) {
    if (sub) {
        shared_wram = &owned_wram;
        sub->dual_.shared_wram = &owned_wram;
    }
}

Nes::DualState& Nes::DualState::operator=(const DualState& o) {
    if (this != &o) {
        sub = o.sub ? std::make_unique<Nes>(*o.sub) : nullptr;
        owned_wram = o.owned_wram;
        combined_pixels = o.combined_pixels;
        is_sub = o.is_sub;
        external_irq = o.external_irq;
        wram_access = o.wram_access;
        dual_hw = o.dual_hw;
        shared_wram = sub ? &owned_wram : nullptr;
        if (sub) sub->dual_.shared_wram = &owned_wram;
    }
    return *this;
}

Nes::DualState::DualState(DualState&& o) noexcept
    : sub(std::move(o.sub)),
      owned_wram(o.owned_wram),
      combined_pixels(std::move(o.combined_pixels)),
      is_sub(o.is_sub),
      external_irq(o.external_irq),
      wram_access(o.wram_access),
      dual_hw(o.dual_hw) {
    if (sub) {
        shared_wram = &owned_wram;
        sub->dual_.shared_wram = &owned_wram;
    }
}

Nes::DualState& Nes::DualState::operator=(DualState&& o) noexcept {
    if (this != &o) {
        sub = std::move(o.sub);
        owned_wram = o.owned_wram;
        combined_pixels = std::move(o.combined_pixels);
        is_sub = o.is_sub;
        external_irq = o.external_irq;
        wram_access = o.wram_access;
        dual_hw = o.dual_hw;
        shared_wram = sub ? &owned_wram : nullptr;
        if (sub) sub->dual_.shared_wram = &owned_wram;
    }
    return *this;
}

ConsoleModel recommended_nes_model(std::span<const std::uint8_t> image, ConsoleModel fallback) {
    if (is_fds_image(image)) return ConsoleModel::Famicom;
    if (is_nsf_image(image)) {
        std::string err;
        if (auto nsf = parse_nsf_image(image, err)) {
            if ((nsf->region_flags & 0x03) == 0x01) return ConsoleModel::NES_PAL;
            if (nsf->sound_chips) return ConsoleModel::Famicom;
        }
        return fallback;
    }
    const auto parsed = parse_rom_header(image);
    if (const auto* header = std::get_if<RomHeader>(&parsed)) {
        if (header->timing == RomTiming::Pal) return ConsoleModel::NES_PAL;
        if (header->timing == RomTiming::Dendy) return ConsoleModel::Dendy;
    }
    return fallback;
}

bool Nes::set_fds_bios(std::span<const std::uint8_t> bios, std::string& error) {
    if (!validate_fds_bios(bios, error)) return false;
    std::array<std::uint8_t, fds_bios_size> copy{};
    std::copy(bios.begin(), bios.end(), copy.begin());
    fds_bios_ = copy;
    return true;
}

bool Nes::load_rom(std::span<const std::uint8_t> image, std::string& error) {
    return load_patched_rom(image, {}, error);
}

bool Nes::load_patched_rom(std::span<const std::uint8_t> image, std::span<const std::uint8_t> original,
                           std::string& error) {
    if (!swap_cartridge(image, original, error)) return false;
    power_console();
    return true;
}

bool Nes::swap_cartridge(std::span<const std::uint8_t> image, std::string& error) {
    return swap_cartridge(image, {}, error);
}

bool Nes::swap_cartridge(std::span<const std::uint8_t> image, std::span<const std::uint8_t> original,
                         std::string& error) {
    if (is_fds_image(image)) {
        if (!fds_bios_) {
            error = "FDS BIOS (disksys.rom, 8 KiB) is required to load Famicom Disk System images";
            return false;
        }
        auto disk = FdsDisk::load(image, error);
        if (!disk) return false;
        if (!cart_.load_fds(std::move(*disk), *fds_bios_, error)) return false;
        cpu_.set_decimal_enabled(false);
        vs_ = {};
        dual_ = {};
        ppu_.profile_ = {};
        rom_identity_ = 14695981039346656037ull;
        for (auto byte : image) rom_identity_ = (rom_identity_ ^ byte) * 1099511628211ull;
        for (auto byte : *fds_bios_) rom_identity_ = (rom_identity_ ^ byte) * 1099511628211ull;
        return true;
    }
    if (is_nsf_image(image)) {
        auto nsf = parse_nsf_image(image, error);
        if (!nsf) return false;
        if (nsf->sound_chips && model_ == ConsoleModel::NES_NTSC) model_ = ConsoleModel::Famicom;
        if (!cart_.load_nsf(std::move(*nsf), model_ == ConsoleModel::NES_PAL, error)) return false;
        cpu_.set_decimal_enabled(false);
        vs_ = {};
        dual_ = {};
        ppu_.profile_ = {};
        rom_identity_ = 14695981039346656037ull;
        for (auto byte : image) rom_identity_ = (rom_identity_ ^ byte) * 1099511628211ull;
        return true;
    }
    const auto parsed = parse_rom_header(image);
    const auto* header = std::get_if<RomHeader>(&parsed);
    if (header && VsSystem::is_dual(*header)) {
        if (header->mapper != 99 || header->prg_rom_size < 0x8000 || (header->prg_rom_size % 0x4000) != 0 ||
            header->chr_rom_size < 0x4000 || (header->chr_rom_size % 0x2000) != 0) {
            error = "Truncated or unsupported VS DualSystem ROM layout";
            return false;
        }
        const std::size_t main_prg = header->prg_rom_size == 0xc000 ? 0x8000u : header->prg_rom_size / 2u;
        const std::size_t sub_prg = header->prg_rom_size - main_prg;
        const std::size_t main_chr = header->chr_rom_size / 2u;
        const std::size_t sub_chr = header->chr_rom_size - main_chr;
        const std::size_t off = header->prg_rom_offset();
        if (off + header->prg_rom_size + header->chr_rom_size > image.size()) {
            error = "Truncated or unsupported VS DualSystem ROM layout";
            return false;
        }
        auto make_unit_rom = [&](std::size_t p_off, std::size_t p_sz, std::size_t c_off, std::size_t c_sz) {
            std::vector<std::uint8_t> unit(16 + p_sz + c_sz, 0);
            unit[0] = 'N'; unit[1] = 'E'; unit[2] = 'S'; unit[3] = 0x1a;
            unit[4] = static_cast<std::uint8_t>(p_sz / 0x4000u);
            unit[5] = static_cast<std::uint8_t>(c_sz / 0x2000u);
            unit[6] = static_cast<std::uint8_t>((99u & 0x0fu) << 4) | (header->battery ? 0x02u : 0x00u) |
                      (header->nametable_layout == NametableLayout::FourScreen ? 0x08u : 0x00u);
            unit[7] = static_cast<std::uint8_t>((99u & 0xf0u) | 0x08u | 0x01u); // NES 2.0 + VsSystem
            unit[13] = static_cast<std::uint8_t>(header->vs_ppu_type & 0x0fu); // VsUnisystem normal
            unit[15] = static_cast<std::uint8_t>(header->default_expansion_device & 0x3fu);
            std::copy_n(image.begin() + static_cast<std::ptrdiff_t>(p_off), p_sz, unit.begin() + 16);
            std::copy_n(image.begin() + static_cast<std::ptrdiff_t>(c_off), c_sz,
                        unit.begin() + static_cast<std::ptrdiff_t>(16 + p_sz));
            return unit;
        };
        const auto main_img = make_unit_rom(off, main_prg, off + header->prg_rom_size, main_chr);
        const auto sub_img = make_unit_rom(off + main_prg, sub_prg,
                                           off + header->prg_rom_size + main_chr, sub_chr);

        auto sub_nes = std::make_unique<Nes>(model_);
        if (!sub_nes->load_rom(sub_img, error)) return false;
        if (!cart_.load(main_img, error)) return false;
        const auto main_hdr = std::get<RomHeader>(parse_rom_header(main_img));
        cpu_.set_decimal_enabled(false);
        vs_.configure(main_hdr);
        ppu_.profile_ = vs_.ppu_profile();

        dual_ = {};
        dual_.sub = std::move(sub_nes);
        dual_.dual_hw = header->vs_hardware_type;
        dual_.owned_wram.fill(0);
        dual_.shared_wram = &dual_.owned_wram;
        dual_.sub->dual_.is_sub = true;
        dual_.sub->dual_.shared_wram = &dual_.owned_wram;
        dual_.combined_pixels.assign(Ppu::width * 2 * Ppu::height * 4, 255);
        sync_dual_lines();

        rom_identity_ = 14695981039346656037ull;
        for (auto byte : image) rom_identity_ = (rom_identity_ ^ byte) * 1099511628211ull;
        return true;
    }
    dual_ = {};
    std::array<std::uint8_t, 256> datach_save{};
    const auto base_eeprom = datach_base_eeprom();
    const bool has_datach_save = !base_eeprom.empty();
    if (has_datach_save) std::ranges::copy(base_eeprom, datach_save.begin());
    if (!cart_.load(image, error, original)) return false;
    if (has_datach_save) load_datach_base_eeprom(datach_save);
    constexpr unsigned decimal_famiclone = 3;
    cpu_.set_decimal_enabled(header->format == RomFormat::Nes2 && header->console == RomConsole::Extended &&
                             header->extended_console_type == decimal_famiclone);
    vs_.configure(*header);
    ppu_.profile_ = vs_.ppu_profile();
    rom_identity_ = 14695981039346656037ull;
    for (auto byte : image) rom_identity_ = (rom_identity_ ^ byte) * 1099511628211ull;
    return true;
}

std::span<const std::uint8_t> Nes::datach_base_eeprom() const {
    if (!peripheral(PeripheralKind::BarcodeReader)) return {};
    return cart_.memory_.bytes(datach_base_eeprom_region);
}

bool Nes::load_datach_base_eeprom(std::span<const std::uint8_t> bytes) {
    if (!peripheral(PeripheralKind::BarcodeReader)) return false;
    auto storage = cart_.memory_.writable_bytes(datach_base_eeprom_region);
    if (storage.empty() || storage.size() != bytes.size()) return false;
    std::ranges::copy(bytes, storage.begin());
    return true;
}

std::size_t Nes::battery_file_size() const {
    if (const auto* disk = cart_.fds_disk()) return disk->max_delta_size();
    return cart_.memory_.battery_file_size();
}

std::size_t Nes::battery_file_read_limit() const {
    if (cart_.fds_disk()) return battery_file_size();
    return cart_.memory_.battery_file_read_limit();
}

std::optional<std::uint64_t> Nes::battery_file_rom_key() const {
    if (cart_.memory_.bytes(MemoryRegion::PrgFlash).empty()) return std::nullopt;
    return rom_identity_;
}

bool Nes::is_legacy_raw_battery_file(std::span<const std::uint8_t> bytes) const {
    return !cart_.fds_disk() && cart_.memory_.is_legacy_raw_battery_file(bytes);
}

std::vector<std::uint8_t> Nes::save_battery_file() const {
    if (const auto* disk = cart_.fds_disk()) return disk->save_delta();
    return cart_.memory_.save_battery();
}

bool Nes::load_battery_file(std::span<const std::uint8_t> bytes) {
    if (auto* disk = cart_.fds_disk()) return disk->load_delta(bytes);
    if (!cart_.memory_.load_battery(bytes)) return false;
    cart_.board_->battery_loaded(cart_.memory_);
    return true;
}

std::span<const std::uint8_t> Nes::battery_ram() const {
    return cart_.memory_.bytes(MemoryRegion::PrgNvram);
}

bool Nes::load_battery(std::span<const std::uint8_t> bytes) {
    auto ram = cart_.memory_.writable_bytes(MemoryRegion::PrgNvram);
    if (ram.empty() || bytes.size() != ram.size()) return false;
    std::copy(bytes.begin(), bytes.end(), ram.begin());
    cart_.board_->battery_loaded(cart_.memory_);
    return true;
}

void Nes::power() {
    if (!cart_.loaded()) return;
    cart_.power();
    power_console();
}

void Nes::set_quirks(const NesQuirks& quirks) {
    quirks_ = quirks;
    apu_.set_dmc_duplication(quirks_.dmc_sample_duplication);
    ppu_.oam_decay_ = quirks_.oam_decay;
    ppu_.scroll_glitch_2000_ = quirks_.ppu_2000_scroll_glitch;
}

void Nes::power_console() {
    switch (quirks_.ram_init) {
    case RamInitPattern::Zeros: ram_.fill(0x00); break;
    case RamInitPattern::Ones: ram_.fill(0xff); break;
    case RamInitPattern::HardwareStripe:
        for (std::size_t i = 0; i < ram_.size(); ++i) ram_[i] = (i & 4) ? 0xff : 0x00;
        break;
    }
    input_.fill(0);
    latched_input_.fill(0);
    wide_input_.fill(0);
    controllers_.reset_state();
    shift_delay_.fill(0);
    ppu_.pal_ = model_ == ConsoleModel::NES_PAL;
    ppu_.dendy_ = model_ == ConsoleModel::Dendy;
    ppu_.oam_decay_ = quirks_.oam_decay;
    ppu_.scroll_glitch_2000_ = quirks_.ppu_2000_scroll_glitch;
    apu_.set_region(model_ == ConsoleModel::NES_PAL, model_ == ConsoleModel::Dendy);
    apu_.set_dmc_duplication(quirks_.dmc_sample_duplication);
    vs_.power();
    ppu_.power();
    for (unsigned i = 0; i < (quirks_.ppu_phase & 3u); ++i) ppu_.tick(cart_);
    apu_.power();
    cpu_.power();
    cycles_ = 0;
    pal_subcycle_ = 0;
    dma_page_ = data_bus_ = internal_bus_ = 0;
    strobe_ = strobed_ = nmi_line_ = nmi_pending_ = dma_pending_ = false;
    if (cart_.board_ && cart_.board_->inhibit_frame_irq_on_power())
        apu_.write(0x4017, 0x40, cycles_);
    cpu_.reset(*this);
    if (const auto entry = cart_.board_->power_on_entry()) cpu_.pc = *entry;
    if (const auto entry = cart_.board_->power_on_cpu(ram_)) cpu_.pc = *entry;
    if (dual_.sub) {
        dual_.owned_wram.fill(0);
        dual_.sub->power();
        sync_dual_lines();
        stitch_dual_framebuffer();
    }
}

void Nes::reset() {
    if (!cart_.loaded()) return;
    cart_.reset();
    vs_.reset();
    ppu_.reset();
    apu_.reset(cart_.board_->inhibit_frame_irq_on_power());
    dma_pending_ = nmi_line_ = nmi_pending_ = false;
    cpu_.reset(*this);
    if (dual_.sub) {
        dual_.sub->reset();
        sync_dual_lines();
    }
}

void Nes::sync_dual_lines() {
    if (!dual_.sub) return;
    const bool main_out1 = vs_.out1();
    dual_.wram_access = main_out1;
    dual_.sub->dual_.wram_access = !main_out1;
    dual_.sub->dual_.external_irq = !main_out1;
    dual_.external_irq = (dual_.dual_hw == 5) && !dual_.sub->vs_.out1();
}

void Nes::stitch_dual_framebuffer() {
    if (!dual_.sub) return;
    dual_.combined_pixels.resize(Ppu::width * 2 * Ppu::height * 4);
    constexpr std::size_t row_bytes = Ppu::width * 4;
    for (int y = 0; y < Ppu::height; ++y) {
        auto* dst = dual_.combined_pixels.data() + static_cast<std::size_t>(y) * row_bytes * 2;
        const auto* left = ppu_.pixels.data() + static_cast<std::size_t>(y) * row_bytes;
        const auto* right = dual_.sub->ppu_.pixels.data() + static_cast<std::size_t>(y) * row_bytes;
        std::copy_n(left, row_bytes, dst);
        std::copy_n(right, row_bytes, dst + row_bytes);
    }
}

void Nes::step_cpu() {
    if (cart_.board_->take_reset_request()) reset();
    else cpu_.step(*this);
    if (dual_.sub) {
        sync_dual_lines();
        while (dual_.sub->cycles_ < cycles_) {
            dual_.sub->step_cpu();
            sync_dual_lines();
        }
    }
}

void Nes::set_cheats(std::span<const CheatRule> cheats) {
    cheats_.clear();
    for (const auto& rule : cheats) {
        if (rule.enabled) cheats_.push_back(rule);
    }
}

void Nes::run_frame(const InstructionHook& before_instruction) {
    apu_.samples.clear();
    if (dual_.sub) dual_.sub->apu_.samples.clear();
    if (!cart_.loaded()) return;
    const auto apply_ram_cheats = [&] {
        for (const auto& rule : cheats_) {
            if (rule.kind == CheatKind::RamOverride) {
                if (rule.address < 0x2000 && !cart_.overrides_cpu_ram(static_cast<std::uint16_t>(rule.address)))
                    ram_[rule.address & 0x7ff] = rule.value;
                else if (rule.address >= 0x6000 && rule.address < 0x8000)
                    cart_.write_ram(static_cast<std::uint16_t>(rule.address), rule.value);
            }
        }
    };
    apply_ram_cheats();
    const auto frame = ppu_.frames;
    while (ppu_.frames == frame) {
        if (before_instruction && !before_instruction(debug_state())) break;
        step_cpu();
    }
    if (dual_.sub) {
        stitch_dual_framebuffer();
        const auto& sub_s = dual_.sub->apu_.samples;
        const std::size_t n = std::min(apu_.samples.size(), sub_s.size());
        for (std::size_t i = 0; i < n; ++i) apu_.samples[i] = 0.5f * (apu_.samples[i] + sub_s[i]);
    }
    apply_ram_cheats();
}

void Nes::step(Step unit) {
    if (unit == Step::Frame) { run_frame(); return; }
    apu_.samples.clear();
    if (!cart_.loaded()) return;
    const auto line = ppu_.scanline;
    do { step_cpu(); } while (unit == Step::Scanline && ppu_.scanline == line);
}

std::uint8_t Nes::debug_read(MemorySpace space, std::uint32_t address) const {
    switch (space) {
    case MemorySpace::Cpu: return peek(address);
    case MemorySpace::Oam: return ppu_.oam_[address & 255];
    case MemorySpace::Palette: return ppu_.palette_[ppu_.palette_index(address)];
    case MemorySpace::Wram: return ram_[address & 0x7ff];
    case MemorySpace::Aram: return 0;
    case MemorySpace::Ppu:
        address &= 0x3fff;
        if (address < 0x2000) return cart_.peek_chr(address, ppu_.ciram_);
        if (address < 0x3f00) return cart_.read_nametable(address, ppu_.ciram_);
        return ppu_.palette_[ppu_.palette_index(address)];
    }
    return 0;
}

bool Nes::debug_write(MemorySpace space, std::uint32_t address, std::uint8_t value) {
    if (!cart_.loaded()) return false;
    switch (space) {
    case MemorySpace::Cpu:
        if (address < 0x2000 && !cart_.overrides_cpu_ram(address)) ram_[address & 0x7ff] = value;
        else if (address > 0xffff || (address >= 0x2000 && address < 0x4020) ||
                 !cart_.write_ram(address, value)) return false;
        break;
    case MemorySpace::Oam: ppu_.oam_[address & 255] = value; break;
    case MemorySpace::Wram: ram_[address & 0x7ff] = value; break;
    case MemorySpace::Aram: return false;
    case MemorySpace::Palette: ppu_.palette_[ppu_.palette_index(address)] = value & 63; break;
    case MemorySpace::Ppu:
        address &= 0x3fff;
        if (address < 0x2000) return cart_.write_pattern(address, value, ppu_.ciram_);
        if (address < 0x3f00) return cart_.write_nametable(address, value, ppu_.ciram_);
        else ppu_.palette_[ppu_.palette_index(address)] = value & 63;
        break;
    }
    return true;
}

unsigned Nes::mapper() const { return cart_.mapper_; }
std::array<unsigned, 4> Nes::prg_banks() const {
    std::array<unsigned, 4> result{};
    if (cart_.loaded()) {
        for (unsigned i = 0; i < result.size(); ++i) {
            const auto mapping = cart_.board_->cpu_mapping(0x8000 + i * 0x2000, cart_.memory_, MemoryOperation::Read);
            if (mapping.region == MemoryRegion::PrgRom || mapping.region == MemoryRegion::PrgFlash ||
                mapping.region == MemoryRegion::PrgDram)
                result[i] = mapping.offset / 0x2000;
        }
    }
    return result;
}
VideoDebug Nes::video_debug() const {
    const auto t = ppu_.t_;
    return {unsigned((t & 31) * 8 + ppu_.fine_x_ + ((t & 0x400) ? 256 : 0)),
            unsigned(((t >> 5) & 31) * 8 + ((t >> 12) & 7) + ((t & 0x800) ? 240 : 0)),
            ppu_.ctrl_ & 16 ? 0x1000u : 0u};
}
std::uint32_t Nes::palette_color(std::uint8_t index) const { return ppu_.rgb(index); }

std::array<AudioChannel, 8> Nes::audio_channels() const {
    const auto a = apu_.channels();
    return {a[0],a[1],a[2],a[3],a[4]};
}

void Nes::set_input(unsigned port, std::uint16_t buttons) {
    if (port < input_.size()) {
        input_[port] = static_cast<std::uint8_t>(buttons);
        wide_input_[port] = buttons;
    } else if (port < 4) {
        if (dual_.sub) dual_.sub->set_input(port - 2, buttons);
        controllers_.set_extra_pad(port - 2, buttons);
    }
}

DebugState Nes::debug_state() const {
    return {cpu_.pc, cpu_.a, cpu_.x, cpu_.y, cpu_.sp, cpu_.p, cycles_, ppu_.frames, ppu_.scanline, ppu_.dot};
}

std::uint8_t Nes::controller(unsigned port) const {
    if (vs_.active()) return vs_.controller(port, latched_input_[port] & 1);
    const auto open_bus = cart_.cpu_open_bus(data_bus_) & 0xe0 & ~cart_.expansion_port_driven_bits(port);
    if (controllers_.non_default()) {
        return open_bus |
               controllers_.read_bits(port, model_ == ConsoleModel::Famicom, ppu_.scanline, ppu_.dot, ppu_.pixels) |
               cart_.expansion_port_read(port);
    }
    return open_bus | (latched_input_[port] & 1) | cart_.expansion_port_read(port);
}

std::uint8_t Nes::peek(std::uint32_t a) const {
    a &= 0xffff;
    if (a < 0x2000)
        return cart_.overrides_cpu_ram(a) ? cart_.peek_cpu(a).resolve(cart_.cpu_open_bus(data_bus_)) : ram_[a & 0x7ff];
    if (a < 0x4000)
        return ppu_.peek(cart_.board_ && cart_.board_->extended_ppu_register(a) ? 0 : a & 7);
    if (a == 0x4015) return apu_.status(internal_bus_);
    if (a == 0x4016 || a == 0x4017) return controller(a - 0x4016);
    if (vs_.active()) {
        if (const auto value = vs_.peek_protection(a)) return *value;
    }
    if (dual_.shared_wram && a >= 0x6000 && a < 0x8000) {
        return dual_.wram_access ? (*dual_.shared_wram)[a & 0x7ff] : cart_.cpu_open_bus(data_bus_);
    }
    auto value = cart_.peek_cpu(a).resolve(cart_.cpu_open_bus(data_bus_));
    if (!cheats_.empty()) {
        for (const auto& rule : cheats_) {
            if (rule.address == a && (!rule.compare || *rule.compare == value)) {
                return rule.value;
            }
        }
    }
    return value;
}

void Nes::tick_ppu(bool sample_nmi) {
    ppu_.tick(cart_);
    if (!sample_nmi) return;
    const auto line = ppu_.nmi();
    if (line && !nmi_line_) nmi_pending_ = true;
    nmi_line_ = line;
}

void Nes::finish_cycle(std::uint16_t address, std::optional<CpuBusWrite> write) {
    if (model_ == ConsoleModel::NES_PAL) {
        pal_subcycle_ += 5;
        while (pal_subcycle_ >= 5) {
            pal_subcycle_ -= 5;
            tick_ppu(pal_subcycle_ < 5);
        }
    } else {
        tick_ppu(true);
    }
    for (unsigned port = 0; port < input_.size(); ++port) {
        if (strobe_) shift_delay_[port] = 0;
        else if (shift_delay_[port] && !--shift_delay_[port]) {
            latched_input_[port] = (latched_input_[port] >> 1) | 128;
            if (controllers_.non_default()) controllers_.shift(port, false);
        }
    }
    if (!(cycles_ & 1) && strobe_ && !strobed_) {
        latched_input_ = vs_.route(input_);
        if (controllers_.non_default()) controllers_.latch(wide_input_);
        strobed_ = true;
    }
    apu_.tick(cycles_);
    cart_.clock_m2(cycles_, address);
    if (cart_.poll_nmi()) nmi_pending_ = true;
    if (apu_.sample_due()) apu_.mix(cart_.sample_audio(), cart_.console_audio_enabled(), cart_.apu_audio_enabled());
    if (cycle_hook_) cycle_hook_(cycles_, mapper_irq(), write);
    ++cycles_;
}

std::uint8_t Nes::bus_read(std::uint16_t a, BusSource source, std::uint16_t halted) {
    if (model_ == ConsoleModel::NES_PAL) {
        pal_subcycle_ += 11;
        while (pal_subcycle_ >= 5) {
            pal_subcycle_ -= 5;
            tick_ppu();
        }
    } else {
        tick_ppu();
        tick_ppu();
    }
    const auto cpu_address = source == BusSource::Cpu ? a : halted;
    const auto reg = a & 31;
    const bool active = cpu_address >= 0x4000 && cpu_address < 0x4020;
    const bool extended_ppu = a >= 0x2000 && a < 0x4000 && cart_.board_ &&
                              cart_.board_->extended_ppu_register(a);
    const auto old_internal = internal_bus_;
    CpuBusValue cart_data;
    if (a < 0x2000)
        data_bus_ = cart_.overrides_cpu_ram(a)
            ? cart_.read_cpu(a, data_bus_).resolve(cart_.cpu_open_bus(data_bus_)) : ram_[a & 0x7ff];
    else if (a < 0x4000) {
        data_bus_ = ppu_.read(extended_ppu ? 0 : a & 7);
        if (a == 0x2002) cart_.ppu_status_read(data_bus_);
        const int suppress_limit = model_ == ConsoleModel::NES_PAL ? 4 : 3;
        if (!extended_ppu && ppu_.scanline == ppu_.vblank_line() && ppu_.dot <= suppress_limit && (a & 7) == 2)
            nmi_pending_ = false;
    } else if (dual_.shared_wram && a >= 0x6000 && a < 0x8000) {
        cart_data = dual_.wram_access ? CpuBusValue{(*dual_.shared_wram)[a & 0x7ff], 0xff} : CpuBusValue{};
        data_bus_ = cart_data.resolve(cart_.cpu_open_bus(data_bus_));
    } else if (a >= 0x4020 || cart_.overrides_apu_test(a)) {
        const auto protection = vs_.active() ? vs_.read_protection(a) : std::nullopt;
        cart_data = protection ? CpuBusValue{*protection, 0xff} : cart_.read_cpu(a, data_bus_);
        data_bus_ = cart_data.resolve(cart_.cpu_open_bus(data_bus_));
    } else data_bus_ = cart_.cpu_open_bus(data_bus_);
    auto value = data_bus_;
    if (active && reg == 0x15) {
        const auto status = apu_.read_status(old_internal);
        if (source != BusSource::Dmc) value = internal_bus_ = status;
    } else if (active && (reg == 0x16 || reg == 0x17)) {
        const auto port = reg - 0x16;
        if (strobe_ && controllers_.non_default() && source != BusSource::Dmc)
            controllers_.shift(port, true);
        shift_delay_[port] = 2;
        strobed_ = false;
        if (source == BusSource::Oam && a >= 0x8000) data_bus_ = cart_data.resolve(controller(port));
        else if (source != BusSource::Oam || a >= 0x4000) data_bus_ = controller(port);
        if ((source != BusSource::Oam || a >= 0x4000) && cart_.board_)
            cart_.board_->expansion_port_read_strobe(port);
        if (source != BusSource::Dmc) value = data_bus_;
        internal_bus_ = data_bus_;
    } else internal_bus_ = data_bus_;
    finish_cycle(a);
    if (!extended_ppu && a >= 0x2000 && a < 0x4000 && (a & 7) == 2)
        internal_bus_ = data_bus_ = value = ppu_.finish_status_read(value);
    if (!cheats_.empty() && source == BusSource::Cpu) {
        for (const auto& rule : cheats_) {
            if (rule.address == a && (!rule.compare || *rule.compare == value)) {
                value = rule.value;
                break;
            }
        }
    }
    return value;
}

void Nes::bus_write(std::uint16_t a, std::uint8_t value) {
    if (model_ == ConsoleModel::NES_PAL) {
        pal_subcycle_ += 11;
        while (pal_subcycle_ >= 5) {
            pal_subcycle_ -= 5;
            tick_ppu();
        }
    } else {
        tick_ppu();
        tick_ppu();
    }
    internal_bus_ = data_bus_ = value;
    if (a < 0x2000) {
        if (!cart_.overrides_cpu_ram(a)) ram_[a & 0x7ff] = value;
    } else if (a < 0x4000) {
        if (cart_.board_ && cart_.board_->extended_ppu_register(a))
            cart_.board_->write_extended_ppu(a, value);
        else ppu_.write(cart_, a & 7, value);
    } else if (a == 0x4014) {
        dma_page_ = value;
        dma_pending_ = true;
    } else if (a == 0x4016) {
        strobe_ = value & 1;
        if (!strobe_) strobed_ = false;
        if (controllers_.non_default()) controllers_.write_out(value & 7);
    } else if (a <= 0x4017) apu_.write(a, value, cycles_);
    if (vs_.active()) {
        vs_.write(a, value);
        if (dual_.sub) sync_dual_lines();
    }
    if (dual_.shared_wram && a >= 0x6000 && a < 0x8000) {
        if (dual_.wram_access) (*dual_.shared_wram)[a & 0x7ff] = value;
    } else {
        cart_.write_cpu(a, value, cycles_);
    }
    apu_.cancel_implicit_dma();
    finish_cycle(a, CpuBusWrite{a, value});
}

void Nes::dma(std::uint16_t halted) {
    const bool oam = dma_pending_;
    dma_pending_ = false;
    const auto control = oam && cart_.board_ ? cart_.board_->video_dma_control() : 0;
    const auto length_code = (control >> 1) & 7;
    const unsigned boundary = length_code >= 4 ? 1u << length_code : 256u;
    unsigned index = control & 0xf0;
    const unsigned end = (index & ~(boundary - 1)) + boundary;
    const std::uint16_t target = control & 1 ? 0x2007 : 0x2004;
    bool oam_put = false;
    std::uint8_t byte = 0;
    bool oam_halt = !(cycles_ & 1);
    bool dmc_halt = true, dmc_active = false;
    while ((oam && index < end) || apu_.dma()) {
        if (apu_.dma() && !dmc_active) dmc_halt = true;
        dmc_active = apu_.dma();
        const bool implicit = apu_.implicit_dma();
        const bool get = !(cycles_ & 1);
        if (get && dmc_active && !dmc_halt) {
            apu_.dma_complete(bus_read(apu_.dma_address(), BusSource::Dmc, halted));
            dmc_active = false;
            oam_put = false;
        } else {
            if (get && oam && !oam_halt && index < end) {
                byte = bus_read((dma_page_ << 8) | index, BusSource::Oam, halted);
                oam_put = true;
            } else if (!get && oam_put) {
                bus_write(target, byte);
                oam_put = false;
                ++index;
            } else {
                bus_read(halted);
            }
        }
        if (get) { dmc_halt = false; oam_halt = false; }
        if (implicit) apu_.cancel_implicit_dma();
    }
}

std::uint8_t Nes::read(std::uint16_t a, bool allow_dma) {
    if (allow_dma && (dma_pending_ || apu_.dma())) dma(a);
    return bus_read(a);
}
void Nes::write(std::uint16_t a, std::uint8_t value) { bus_write(a, value); }

}
