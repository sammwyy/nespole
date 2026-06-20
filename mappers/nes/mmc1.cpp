#include "nes/mmc1.hpp"
#include "nes/board.hpp"
#include "nes/mapper_registry.hpp"
#include "nes/microwire_eeprom.hpp"
#include "nes/state_archive.hpp"

#include <limits>

namespace nespole::nes {
namespace {

class Jy012005 final : public CloneableMapper<Jy012005, Mmc1> {
public:
    using CloneableMapper::CloneableMapper;

    void power() override {
        Mmc1::power();
        outer_ = 0;
    }
    void reset() override { power(); }
    bool ram_enabled() const override { return true; }
    std::size_t prg_index(std::uint16_t a) const override {
        const unsigned mask = (outer_ & 0x40) ? 7 : 15;
        const auto base = ((outer_ & 7u) << 3) & ~mask;
        const auto selected = banks_[2] & 15;
        auto bank = prg_bank(a, selected, 15);
        if (banks_[2] & 16) bank = (bank & 7) | (selected & 8);
        return bank_index(base | (bank & mask), 0x4000, a);
    }
    void write_memory_register(std::uint16_t a, std::uint8_t v, std::uint64_t cycle,
                               CartridgeMemory& memory) override {
        if ((a & 0xe000) == 0x6000) {
            if (!(outer_ & 0x80)) outer_ = v;
        } else Mmc1::write_memory_register(a, v, cycle, memory);
    }
    MemoryMapping cpu_mapping(std::uint16_t a, const CartridgeMemory& memory, MemoryOperation op) const override {
        if ((a & 0xe000) == 0x6000 && op == MemoryOperation::Write) return {};
        return Mapper::cpu_mapping(a, memory, op);
    }

protected:
    std::size_t map_chr_bank(std::size_t bank) const override { return ((outer_ & 7) << 5) | bank; }
    void sync_state(StateArchive& state) override {
        Mmc1::sync_state(state);
        state.field(outer_);
    }

private:
    std::uint8_t outer_{};
};

class ResetSlrom final : public CloneableMapper<ResetSlrom, Mmc1> {
public:
    using CloneableMapper::CloneableMapper;

    void power() override {
        Mmc1::power();
        game_ = 0;
    }

    void reset() override {
        Mmc1::power();
        ++game_;
    }

    MemoryMapping cpu_mapping(std::uint16_t a, const CartridgeMemory& memory, MemoryOperation op) const override {
        return Mapper::cpu_mapping(a, memory, op);
    }

protected:
    std::size_t map_prg_bank(std::size_t bank) const override { return (game_ << 3) | (bank & 7); }
    std::size_t map_chr_bank(std::size_t bank) const override { return (game_ << 5) | (bank & 31); }

    void sync_state(StateArchive& state) override {
        Mmc1::sync_state(state);
        state.field(game_);
    }

private:
    std::uint8_t game_{};
};

class NesEvent final : public CloneableMapper<NesEvent, Mmc1> {
public:
    explicit NesEvent(const RomHeader& header) : CloneableMapper(header) {
        set_dip(4);
        power();
    }

    void power() override { reset(); }
    void reset() override {
        Mmc1::power();
        banks_[0] = banks_[1] = 0x10;
        timer_ = 0;
        armed_ = unlocked_ = irq_ = false;
    }

    unsigned dip_count() const override { return 4; }
    bool irq() const override { return irq_; }
    bool ram_enabled() const override { return !(banks_[2] & 16); }

    std::size_t prg_index(std::uint16_t a) const override {
        const auto chr = unlocked_ ? active_chr() : 0;
        const auto bank = prg_bank(a, banks_[2] & 7, 7);
        return bank_index(chr & 8 ? 8 + bank : (chr & 6) | (bank & 1), 0x4000, a);
    }
    std::size_t chr_index(std::uint16_t a) const override { return a; }

    void write_prg(std::uint16_t a, std::uint8_t v, std::uint64_t cycle) override {
        Mmc1::write_prg(a, v, cycle);
        update_timer();
    }
    void ppu_bus(const PpuBusEvent& event) override {
        Mmc1::ppu_bus(event);
        update_timer();
    }
    void clock_m2(std::uint64_t) override {
        if (!irq_ && !(active_chr() & 16) && ++timer_ >= (0x20000000u | (dip_value() << 25)))
            irq_ = true;
    }

protected:
    void sync_state(StateArchive& state) override {
        Mmc1::sync_state(state);
        state.fields(timer_, armed_, unlocked_, irq_);
    }

private:
    void update_timer() {
        if (active_chr() & 16) {
            if (armed_) unlocked_ = true;
            timer_ = 0;
            irq_ = false;
        } else armed_ = true;
    }

    std::uint32_t timer_{};
    bool armed_{}, unlocked_{}, irq_{};
};

class Network2Me final : public CloneableMapper<Network2Me, Mmc1> {
public:
    using CloneableMapper::CloneableMapper;

    void power() override {
        Mmc1::power();
        eeprom_.reset();
    }

    void configure_memory(CartridgeMemory& memory) const override {
        Mmc1::configure_memory(memory);
        memory.add_board_region(MemoryRegion::Board, 128, true);
        eeprom_.initialize(memory);
    }

    void ppu_bus(const PpuBusEvent&) override {}
    MemoryMapping chr_mapping(std::uint16_t, const CartridgeMemory&, MemoryOperation) const override { return {}; }
    Mirror mirror() const override { return initial_mirror_; }
    bool ram_enabled() const override { return !(banks_[0] & 16) && !(banks_[2] & 16); }

    CpuBusValue cpu_peek(std::uint16_t a, CpuBusValue mapped) const override {
        if (a < 0x6000 || a >= 0x8000 || (banks_[2] & 16) || !(banks_[0] & 16) || !selected())
            return mapped;
        if (eeprom_.drives_output()) return {static_cast<std::uint8_t>(eeprom_.output()), 1};
        return {};
    }

    void write_memory_register(std::uint16_t a, std::uint8_t v, std::uint64_t cycle,
                               CartridgeMemory& memory) override {
        if (a < 0x8000) return;
        const auto previous_select = selected();
        const auto previous_clock = banks_[0] & 2;
        Mmc1::write_prg(a, v, cycle);
        eeprom_.write_pins(previous_select, previous_clock, selected(), banks_[0] & 2,
                           (control_ & 16) && (banks_[0] & 1), memory);
    }

protected:
    void sync_state(StateArchive& state) override {
        Mmc1::sync_state(state);
        eeprom_.sync_state(state);
    }

private:
    bool selected() const { return (control_ & 3) == 1; }
    MicrowireEeprom<6, MemoryRegion::Board> eeprom_;
};

}

std::span<const MapperRegistration> mmc1_registrations() {
    static constexpr MapperRegistration entries[]{
        {{1, 0}, "MMC1", make_mapper<Mmc1>},
        {{1, 1}, "MMC1 (SUROM)", make_mapper<Mmc1>},
        {{1, 2}, "MMC1 (SOROM)", make_mapper<Mmc1>},
        {{1, 3}, "MMC1A", make_mapper<Mmc1>},
        {{1, 4}, "MMC1 (SXROM)", make_mapper<Mmc1>},
        {{1, 5}, "MMC1 (SEROM/SHROM/SH1ROM)", make_mapper<Mmc1>},
        {{1, 6}, "MMC1 (2ME)", make_mapper<Network2Me>},
        {{1, 7}, "MMC1 (KS-7058)", make_mapper<Mmc1>},
        {{105, 0}, "MMC1 (NES-EVENT)", make_mapper<NesEvent>},
        {{155, 0}, "MMC1A", make_mapper<Mmc1>},
        {{155, 5}, "MMC1A (SEROM/SHROM/SH1ROM)", make_mapper<Mmc1>},
        {{155, 6}, "MMC1A (2ME)", make_mapper<Network2Me>},
        {{155, 7}, "MMC1A (KS-7058)", make_mapper<Mmc1>},
        {{374, 0}, "Reset-based SLROM multicart", make_mapper<ResetSlrom>},
        {{404, 0}, "JY012005", make_mapper<Jy012005>},
    };
    return entries;
}

Mmc1::Mmc1(const RomHeader& header)
    : CloneableMapper(header),
      chr_size_(header.chr_rom_size ? header.chr_rom_size : chr_ram_size_),
      work_ram_size_(std::max<std::size_t>(header.format == RomFormat::Nes2 ? 0 : 8192,
                                          header.prg_ram_size + header.prg_nvram_size)),
      mmc1a_(submapper_ != 6 && (header.mapper == 155 || header.mapper == 374 || submapper_ == 3)),
      trainer_(header.trainer) {
    power();
}

void Mmc1::power() {
    banks_.fill(0);
    shift_ = 0x10;
    control_ = 0x0c;
    last_serial_write_ = std::numeric_limits<std::uint64_t>::max() - 1;
    a12_ = false;
    ram_enabled_ = true;
}

void Mmc1::configure_memory(CartridgeMemory& memory) const {
    if (!trainer_ || work_ram_size_ <= 0x2000 || memory.bytes(MemoryRegion::PrgRam).empty() ||
        memory.bytes(MemoryRegion::PrgNvram).empty()) return;

    std::array<std::uint8_t, RomHeader::trainer_size> trainer{};
    for (std::size_t i = 0; i < trainer.size(); ++i) {
        const auto source = Mapper::cpu_mapping(0x7000 + i, memory, MemoryOperation::Write);
        trainer[i] = memory.read(source, 0);
        memory.write(source, 0);
    }
    for (std::size_t i = 0; i < trainer.size(); ++i)
        memory.write(cpu_mapping(0x7000 + i, memory, MemoryOperation::Write), trainer[i]);
}

std::size_t Mmc1::map_prg_bank(std::size_t bank) const {
    return bank + (outer_banked() ? active_chr() & 16 : 0);
}

unsigned Mmc1::prg_bank(std::uint16_t a, unsigned selected, unsigned fixed_last) const {
    const unsigned mode = (control_ >> 2) & 3;
    const unsigned slot = a >= 0xc000;
    return mode < 2 ? (selected & ~1u) + slot :
           mode == 2 ? (slot ? selected : 0) : (slot ? fixed_last : selected);
}

std::size_t Mmc1::prg_index(std::uint16_t a) const {
    if (submapper_ == 5) return a & 0x7fff;
    const unsigned selected = banks_[2] & 15;
    const auto fixed_last = outer_banked() ? 15 : std::max<std::size_t>(1, prg_size_ / 0x4000) - 1;
    auto bank = prg_bank(a, selected, fixed_last);
    if (mmc1a_ && (banks_[2] & 16)) bank = (bank & ~8u) | (selected & 8);
    return bank_index(map_prg_bank(bank), 0x4000, a);
}

std::size_t Mmc1::chr_index(std::uint16_t a) const {
    const auto bank = control_ & 16 ? banks_[a >> 12] : (banks_[0] & ~1u) + (a >> 12);
    return bank_index(map_chr_bank(bank), 0x1000, a);
}

MemoryMapping Mmc1::cpu_mapping(std::uint16_t a, const CartridgeMemory& memory, MemoryOperation op) const {
    if (a < 0x6000 || a >= 0x8000 || work_ram_size_ <= 0x2000)
        return Mapper::cpu_mapping(a, memory, op);
    if (!ram_enabled()) return {};

    const auto chr = active_chr();
    const auto bank = submapper_ == 6 || work_ram_size_ >= 0x8000 ? (chr >> 2) & 3 :
                      (chr >> (chr_size_ > 0x2000 ? 4 : 3)) & 1;
    auto offset = bank_index(bank, 0x2000, a) % work_ram_size_;
    for (const auto region : {MemoryRegion::PrgRam, MemoryRegion::PrgNvram}) {
        const auto size = memory.bytes(region).size();
        if (offset < size) return {region, offset, MemoryAccess::ReadWrite};
        offset -= size;
    }
    return {};
}

bool Mmc1::ram_enabled() const {
    const bool snrom = !outer_banked() && chr_size_ == 0x2000 && work_ram_size_ == 0x2000 &&
                       submapper_ != 5 && submapper_ != 7;
    return (mmc1a_ || ram_enabled_) && !(snrom && (active_chr() & 16));
}

void Mmc1::write_prg(std::uint16_t a, std::uint8_t value, std::uint64_t cycle) {
    const bool consecutive = cycle == last_serial_write_ + 1;
    last_serial_write_ = cycle;
    if (value & 0x80) {
        shift_ = 0x10;
        control_ |= 0x0c;
        return;
    }
    if (consecutive) return;
    const bool full = shift_ & 1;
    shift_ = (shift_ >> 1) | ((value & 1) << 4);
    if (full) {
        set_register((a >> 13) & 3, static_cast<std::uint8_t>(shift_));
        shift_ = 0x10;
    }
}

void Mmc1::set_register(unsigned reg, std::uint8_t value) {
    if (reg == 0) control_ = value;
    else banks_[reg - 1] = value;
    ram_enabled_ = !(banks_[2] & 0x10);
}

Mirror Mmc1::mirror() const {
    return submapper_ == 7 || initial_mirror_ == Mirror::Four ? initial_mirror_ :
        std::array{Mirror::Lower, Mirror::Upper, Mirror::Vertical, Mirror::Horizontal}[control_ & 3];
}

void Mmc1::sync_state(StateArchive& state) {
    state.fields(banks_, last_serial_write_, shift_, control_, a12_, ram_enabled_);
}

void Mmc1::restore_legacy(const LegacyMapperState& s) {
    std::copy_n(s.banks.begin(), banks_.size(), banks_.begin());
    last_serial_write_ = s.last_serial_write;
    shift_ = s.shift;
    control_ = s.control;
    a12_ = s.a12;
    ram_enabled_ = s.ram_enable;
}

}
