#include "nes/board.hpp"
#include "nes/mapper_registry.hpp"
#include "nes/sst39sf040.hpp"

namespace nespole::nes {
namespace {

class XmasLcd final : public CartridgeDisplay {
public:
    std::string_view name() const override { return "8-BIT XMAS label LCD"; }
    unsigned width() const override { return columns; }
    unsigned height() const override { return rows; }
    std::span<const std::uint16_t> rgb565() const override { return pixels_; }

    void power() {
        pixels_.fill(0xffff);
        reset_bus();
    }
    void reset_bus() {
        control_ = 3;
        command_ = high_byte_ = 0;
        bytes_ = 0;
    }
    void select(std::uint8_t value) { control_ = value & 3; }
    void write(std::uint8_t value) {
        if (control_ == 0) {
            command_ = value;
            bytes_ = 0;
        } else if (control_ == 2 && command_ == 0x2c && bytes_ < pixels_.size() * 2) {
            // The label sends RGB565 high byte first, with each row running right to left.
            const auto pixel = bytes_ / 2;
            if (bytes_ & 1)
                pixels_[pixel / columns * columns + (columns - 1 - pixel % columns)] = (high_byte_ << 8) | value;
            else high_byte_ = value;
            ++bytes_;
        }
    }

private:
    void sync_state(StateArchive& state) override {
        state.fields(pixels_, bytes_, control_, command_, high_byte_);
        state.valid &= bytes_ <= pixels_.size() * 2 && control_ <= 3;
    }

    static constexpr unsigned columns = 240, rows = 320;
    std::array<std::uint16_t, columns * rows> pixels_{};
    std::uint32_t bytes_{};
    std::uint8_t control_{}, command_{}, high_byte_{};
};

class Xmas2017 final : public CloneableMapper<Xmas2017> {
public:
    explicit Xmas2017(const RomHeader& header) : CloneableMapper(header) {
        chr_ram_size_ = std::max<std::size_t>(chr_ram_size_, 0x8000);
    }
    bool accepts_memory_layout(const RomHeader& header) const override {
        return !header.chr_rom_size && prg_size_ && prg_size_ <= 0x400000 && prg_size_ % 0x4000 == 0;
    }
    void power() override {
        reset();
        leds_ = 0;
        lcd_.power();
    }
    void reset() override {
        inner_ = outer_low_ = 0;
        outer_high_ = 0x80;
        lcd_.reset_bus();
    }
    std::size_t prg_index(std::uint16_t a) const override {
        const auto bank = a < 0xc000 ? outer_low_ | (inner_ & 7) : outer_high_ | 7;
        return bank_index(bank, 0x4000, a);
    }
    std::size_t chr_index(std::uint16_t a) const override { return bank_index((inner_ >> 5) & 3, 0x2000, a); }
    Mirror mirror() const override { return hv_mirror(outer_high_ >> 5); }
    std::uint8_t cartridge_leds() const override { return ~leds_; }
    const Peripheral* peripheral(PeripheralKind kind) const override {
        return kind == PeripheralKind::Display ? &lcd_ : nullptr;
    }
    bool cpu_write(std::uint16_t a, std::uint8_t v, std::uint64_t) override {
        if (a == 0x00ff) lcd_.write(v);
        else if ((a & 0xf800) == 0x6800) lcd_.select(v);
        else if ((a & 0xf83f) == 0x7000) outer_low_ = v & 0xf8;
        else if ((a & 0xf800) == 0x7800) outer_high_ = v & 0xf8;
        else if (a >= 0xc000) inner_ = v;
        else if (a >= 0x8000) leds_ = v;
        return false;
    }

private:
    void sync_state(StateArchive& state) override {
        state.fields(inner_, outer_low_, outer_high_, leds_);
        state.valid &= ((outer_low_ | outer_high_) & 7) == 0;
    }

    XmasLcd lcd_;
    std::uint8_t inner_{}, outer_low_{}, outer_high_{}, leds_{};
};

class DpcmCart final : public CloneableMapper<DpcmCart> {
public:
    using CloneableMapper::CloneableMapper;

    bool accepts_memory_layout(const RomHeader& header) const override {
        return !header.chr_rom_size && prg_size_ && prg_size_ <= 0x4000000 && prg_size_ % 0x4000 == 0;
    }
    void power() override { bank_ = 0; }
    std::size_t prg_index(std::uint16_t a) const override {
        return bank_index(a < 0xc000 ? bank_ : prg_size_ / 0x4000 - 1, 0x4000, a);
    }
    void write_prg(std::uint16_t a, std::uint8_t, std::uint64_t) override {
        if ((a & 0xf000) == 0xc000) bank_ = a & 0x0fff;
    }

private:
    void sync_state(StateArchive& state) override {
        state.field(bank_);
        state.valid &= bank_ <= 0x0fff;
    }
    std::uint16_t bank_{};
};

class BatmapSrr final : public CloneableMapper<BatmapSrr> {
public:
    using CloneableMapper::CloneableMapper;

    bool accepts_memory_layout(const RomHeader& header) const override {
        return prg_size_ >= 0xa000 && prg_size_ % 0x2000 == 0 &&
               header.chr_rom_size >= 0x2000 && header.chr_rom_size % 0x1000 == 0;
    }
    void load_misc_rom(std::span<const std::uint8_t> bytes) override {
        if (!bytes.empty()) pcm_ = std::make_shared<const std::vector<std::uint8_t>>(bytes.begin(), bytes.end());
    }
    void power() override { reset(); }
    void reset() override {
        banks_.fill(0);
        pcm_address_ = 0;
        pcm_increment_ = false;
        irq_latch_ = irq_counter_ = a12_low_ = 0;
        a12_ = irq_enabled_ = irq_ = false;
    }
    std::size_t prg_index(std::uint16_t a) const override {
        if (a < 0x6000) return bank_index(1, 0x1000, a);
        if (a < 0xc000) return bank_index(banks_[(a - 0x6000) / 0x2000], 0x2000, a);
        if (a < 0xe000) return bank_index(7, 0x1000, a);
        return bank_index(4, 0x2000, a);
    }
    std::size_t chr_index(std::uint16_t a) const override {
        return bank_index(a < 0x1000 ? banks_[3] : 0xfd, 0x1000, a);
    }
    MemoryMapping cpu_mapping(std::uint16_t a, const CartridgeMemory&, MemoryOperation op) const override {
        if (op == MemoryOperation::Write || a < 0x5000 || pcm_port(a)) return {};
        return {MemoryRegion::PrgRom, prg_index(a) % prg_size_};
    }
    CpuBusValue cpu_peek(std::uint16_t a, CpuBusValue mapped) const override {
        if (!pcm_port(a) || !pcm_) return mapped;
        return {(*pcm_)[pcm_address_ % pcm_->size()], 0xff};
    }
    CpuBusValue cpu_read(std::uint16_t a, CpuBusValue mapped) override {
        const auto result = cpu_peek(a, mapped);
        if (pcm_port(a) && pcm_ && pcm_increment_) ++pcm_address_;
        return result;
    }
    void write_prg(std::uint16_t a, std::uint8_t v, std::uint64_t) override {
        switch (a >> 12) {
        case 8: irq_latch_ = v; break;
        case 9: irq_counter_ = 0; break;
        case 10: irq_enabled_ = irq_ = false; break;
        case 11: irq_enabled_ = true; break;
        case 12: pcm_address_ = (pcm_address_ << 1) | (v >> 7); break;
        case 13: pcm_increment_ = v & 2; break;
        case 14:
        case 15: banks_[v >> 6] = v & 0x3f; break;
        }
    }
    void clock_m2(std::uint64_t) override {
        if (!a12_ && a12_low_ < filter_cycles) ++a12_low_;
    }
    void ppu_bus(const PpuBusEvent& event) override {
        const bool high = event.address & 0x1000;
        if (high && !a12_) {
            if (a12_low_ == filter_cycles) {
                irq_counter_ = irq_counter_ ? irq_counter_ - 1 : irq_latch_;
                if (!irq_counter_ && irq_enabled_) irq_ = true;
            }
            a12_low_ = 0;
        }
        a12_ = high;
    }
    bool irq() const override { return irq_; }

private:
    static constexpr unsigned filter_cycles = 5;
    static bool pcm_port(std::uint16_t a) { return (a & 0xf800) == 0x4800 || (a & 0xf000) == 0xc000; }

    void sync_state(StateArchive& state) override {
        state.fields(banks_, pcm_address_, pcm_increment_, irq_latch_, irq_counter_, a12_low_, a12_, irq_enabled_, irq_);
        state.valid &= std::ranges::all_of(banks_, [](auto bank) { return bank < 0x40; }) && a12_low_ <= filter_cycles;
    }
    std::shared_ptr<const std::vector<std::uint8_t>> pcm_;
    std::array<std::uint8_t, 4> banks_{};
    std::uint32_t pcm_address_{};
    std::uint8_t irq_latch_{}, irq_counter_{}, a12_low_{};
    bool pcm_increment_{}, a12_{}, irq_enabled_{}, irq_{};
};

class Nes4mrom512 final : public CloneableMapper<Nes4mrom512> {
public:
    explicit Nes4mrom512(const RomHeader& header)
        : CloneableMapper(header),
          chr_ram_(header.chr_ram_size || header.chr_nvram_size ? header.chr_ram_size : 0x4000),
          chr_nvram_(header.chr_nvram_size), has_wram_(header.prg_ram_size || header.prg_nvram_size || header.trainer) {
        chr_ram_size_ = std::max<std::size_t>(chr_ram_size_, 0x4000);
    }
    bool accepts_memory_layout(const RomHeader& header) const override {
        return !header.chr_rom_size && prg_size_ == 0x80000;
    }
    void configure_memory(CartridgeMemory& memory) const override {
        if (!has_wram_) memory.add_board_region(MemoryRegion::Board, 0x2000, false);
        flash_.configure_memory(memory);
    }
    void power() override {
        reset();
        flash_.power();
    }
    void reset() override { bank_ = 0; }
    Mirror mirror() const override { return Mirror::Four; }
    std::size_t prg_index(std::uint16_t a) const override { return bank_index(a < 0xc000 ? bank_ : 31, 0x4000, a); }
    MemoryMapping cpu_mapping(std::uint16_t a, const CartridgeMemory& memory, MemoryOperation op) const override {
        if (a >= 0x8000)
            return op == MemoryOperation::Read ? MemoryMapping{MemoryRegion::PrgFlash, prg_index(a)} : MemoryMapping{};
        if (!has_wram_ && a >= 0x6000) return {MemoryRegion::Board, std::size_t(a - 0x6000), MemoryAccess::ReadWrite};
        return Mapper::cpu_mapping(a, memory, op);
    }
    MemoryMapping nametable_mapping(std::uint16_t a, MemoryOperation) const override {
        auto offset = 0x2000 + std::size_t(a & 0x1fff);
        if (offset < chr_ram_) return {MemoryRegion::ChrRam, offset, MemoryAccess::ReadWrite};
        offset -= chr_ram_;
        if (offset < chr_nvram_) return {MemoryRegion::ChrNvram, offset, MemoryAccess::ReadWrite};
        return {MemoryRegion::ChrCompatRam, offset - chr_nvram_, MemoryAccess::ReadWrite};
    }
    CpuBusValue cpu_peek(std::uint16_t a, CpuBusValue mapped) const override {
        if (a >= 0x8000)
            if (const auto value = flash_.read_id(a)) return {*value, 0xff};
        return mapped;
    }
    void write_memory_register(std::uint16_t a, std::uint8_t v, std::uint64_t, CartridgeMemory& memory) override {
        if (a >= 0xc000) bank_ = (bank_ >> 1) | ((v & 1) << 4);
        else if (a >= 0x8000) flash_.write(prg_index(a), v, memory);
    }

private:
    void sync_state(StateArchive& state) override {
        state.field(bank_);
        flash_.sync_state(state);
        state.valid &= bank_ <= 31;
    }
    const std::size_t chr_ram_, chr_nvram_;
    const bool has_wram_;
    Sst39sf040 flash_;
    std::uint8_t bank_{};
};

}

std::span<const MapperRegistration> homebrew_peripheral_registrations() {
    static constexpr MapperRegistration entries[]{
        {{400, 0}, "retroUSB 8-BIT XMAS 2017", make_mapper<Xmas2017>},
        {{409, 0}, "retroUSB DPCMcart", make_mapper<DpcmCart>},
        {{413, 0}, "BATMAP-SRR-X", make_mapper<BatmapSrr>},
        {{595, 0}, "NES-4MROM-512", make_mapper<Nes4mrom512>},
    };
    return entries;
}

}
