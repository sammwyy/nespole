#include "nes/sunsoft.hpp"
#include "nes/board.hpp"
#include "nes/mapper_registry.hpp"
#include "nes/state_archive.hpp"

#include <bit>

namespace nespole::nes {
namespace {

constexpr std::size_t prg_bank_size = 0x4000;
constexpr std::uint32_t license_cycles = 107520;
constexpr std::array sunsoft_mirrors{Mirror::Vertical, Mirror::Horizontal, Mirror::Lower, Mirror::Upper};

class Sunsoft1 final : public CloneableMapper<Sunsoft1> {
public:
    using CloneableMapper::CloneableMapper;

    void power() override { latch_ = 0; }
    bool ram_enabled() const override { return false; }
    std::size_t chr_index(std::uint16_t a) const override {
        const auto bank = a < 0x1000 ? latch_ & 7 : 4 | ((latch_ >> 4) & 3);
        return bank_index(bank, 0x1000, a);
    }
    void write_memory_register(std::uint16_t a, std::uint8_t value, std::uint64_t, CartridgeMemory&) override {
        if (a >= 0x6000 && a < 0x8000) latch_ = value;
    }

private:
    void sync_state(StateArchive& state) override { state.field(latch_); }
    std::uint8_t latch_{};
};

class SunsoftPrgBoard : public Mapper {
public:
    using Mapper::Mapper;
    bool accepts_memory_layout(const RomHeader& header) const override {
        return header.prg_rom_size >= prg_bank_size && header.prg_rom_size % prg_bank_size == 0;
    }
protected:
    std::size_t banked_prg_index(unsigned selected, std::uint16_t a) const {
        const auto bank = a < 0xc000 ? selected : prg_size_ / prg_bank_size - 1;
        return bank_index(bank, prg_bank_size, a);
    }
};

class Sunsoft2 final : public CloneableMapper<Sunsoft2, SunsoftPrgBoard> {
public:
    explicit Sunsoft2(const RomHeader& header) : CloneableMapper(header), chr_ram_board_(header.mapper == 93) {}

    void power() override { latch_ = 0; }
    bool bus_conflicts() const override { return true; }
    std::size_t prg_index(std::uint16_t a) const override {
        return banked_prg_index((latch_ >> 4) & 7, a);
    }
    Mirror mirror() const override {
        if (chr_ram_board_) return initial_mirror_;
        return (latch_ & 8) ? Mirror::Upper : Mirror::Lower;
    }
    std::size_t chr_index(std::uint16_t a) const override {
        if (chr_ram_board_) return a;
        return bank_index((latch_ & 7) | ((latch_ & 0x80) >> 4), 0x2000, a);
    }
    MemoryMapping chr_mapping(std::uint16_t a, const CartridgeMemory& memory, MemoryOperation op) const override {
        if (chr_ram_board_ && !(latch_ & 1))
            return {MemoryRegion::Fill, a & std::size_t{0xff}, MemoryAccess::Read};
        return Mapper::chr_mapping(a, memory, op);
    }
    void write_prg(std::uint16_t, std::uint8_t value, std::uint64_t) override { latch_ = value; }

private:
    void sync_state(StateArchive& state) override { state.field(latch_); }
    const bool chr_ram_board_;
    std::uint8_t latch_{};
};

class SunsoftChrBoard : public SunsoftPrgBoard {
public:
    using SunsoftPrgBoard::SunsoftPrgBoard;

    void power() override {
        prg_bank_ = 0;
        chr_banks_.fill(0);
        mirror_mode_ = initial_mirror_ == Mirror::Horizontal ? 1 : 0;
    }
    Mirror mirror() const override { return sunsoft_mirrors[mirror_mode_]; }
    std::size_t prg_index(std::uint16_t a) const override { return banked_prg_index(prg_bank_, a); }
    std::size_t chr_index(std::uint16_t a) const override {
        return bank_index(chr_banks_[(a >> 11) & 3], 0x800, a);
    }

protected:
    void sync_state(StateArchive& state) override {
        state.fields(prg_bank_, chr_banks_, mirror_mode_);
        state.valid &= prg_bank_ <= 15 && mirror_mode_ < sunsoft_mirrors.size();
    }
    std::array<std::uint8_t, 4> chr_banks_{};
    std::uint8_t prg_bank_{}, mirror_mode_{};
};

class Sunsoft3 final : public CloneableMapper<Sunsoft3, SunsoftChrBoard> {
public:
    using CloneableMapper::CloneableMapper;

    void power() override {
        SunsoftChrBoard::power();
        counter_ = 0;
        low_byte_ = counting_ = irq_ = false;
    }
    bool irq() const override { return irq_; }
    void clock_m2(std::uint64_t) override {
        if (counting_ && counter_-- == 0) {
            counting_ = false;
            irq_ = true;
        }
    }
    void write_prg(std::uint16_t a, std::uint8_t value, std::uint64_t) override {
        if ((a & 0x8800) == 0x8000) {
            irq_ = false;
            return;
        }
        switch (a & 0xf800) {
        case 0x8800: case 0x9800: case 0xa800: case 0xb800:
            chr_banks_[(a - 0x8800) >> 12] = value & 0x3f;
            break;
        case 0xc800:
            counter_ = low_byte_ ? (counter_ & 0xff00) | value : (counter_ & 0x00ff) | (value << 8);
            low_byte_ = !low_byte_;
            break;
        case 0xd800:
            counting_ = value & 0x10;
            low_byte_ = false;
            break;
        case 0xe800: mirror_mode_ = value & 3; break;
        case 0xf800: prg_bank_ = value & 15; break;
        }
    }

private:
    void sync_state(StateArchive& state) override {
        SunsoftChrBoard::sync_state(state);
        state.fields(counter_, low_byte_, counting_, irq_);
        for (const auto bank : chr_banks_) state.valid &= bank <= 0x3f;
    }
    std::uint16_t counter_{};
    bool low_byte_{}, counting_{}, irq_{};
};

}

bool Sunsoft4SubCartridge::insert(std::span<const std::uint8_t> prg) {
    if (prg.size() < prg_bank_size || prg.size() > 8 * prg_bank_size || !std::has_single_bit(prg.size()))
        return false;
    prg_ = std::make_shared<const std::vector<std::uint8_t>>(prg.begin(), prg.end());
    identity_ = 14695981039346656037ull;
    for (const auto byte : prg) identity_ = (identity_ ^ byte) * 1099511628211ull;
    timer_ = 0;
    return true;
}

void Sunsoft4SubCartridge::eject() {
    prg_.reset();
    identity_ = timer_ = 0;
}

void Sunsoft4SubCartridge::sync_state(StateArchive& state) {
    bool inserted = bool(prg_);
    auto identity = identity_;
    state.fields(inserted, identity, timer_);
    state.valid &= inserted == bool(prg_) && identity == identity_ &&
                   timer_ <= (inserted ? license_cycles : 0);
}

class Sunsoft4 final : public CloneableMapper<Sunsoft4, SunsoftChrBoard> {
public:
    explicit Sunsoft4(const RomHeader& header) : CloneableMapper(header), chr_size_(header.chr_rom_size) {}

    bool accepts_memory_layout(const RomHeader& header) const override {
        return SunsoftChrBoard::accepts_memory_layout(header) &&
               header.prg_rom_size <= (dual_slot() ? 8 : 16) * prg_bank_size;
    }
    void power() override {
        SunsoftChrBoard::power();
        nt_banks_.fill(0);
        rom_nametables_ = external_prg_ = wram_enabled_ = false;
        child_.timer_ = 0;
    }
    bool ram_enabled() const override { return wram_enabled_; }
    bool legacy_work_ram() const override { return true; }
    const Peripheral* peripheral(PeripheralKind kind) const override {
        return dual_slot() && kind == PeripheralKind::SubCartridge ? &child_ : nullptr;
    }
    MemoryMapping cpu_mapping(std::uint16_t a, const CartridgeMemory& memory, MemoryOperation op) const override {
        if (external_prg_ && a >= 0x8000 && a < 0xc000) return {};
        return Mapper::cpu_mapping(a, memory, op);
    }
    CpuBusValue cpu_peek(std::uint16_t a, CpuBusValue mapped) const override {
        if (external_prg_ && a >= 0x8000 && a < 0xc000 && child_.prg_ && child_.timer_) {
            const auto offset = bank_index(prg_bank_, prg_bank_size, a) % child_.prg_->size();
            return {(*child_.prg_)[offset], 0xff};
        }
        return mapped;
    }
    MemoryMapping nametable_mapping(std::uint16_t a, MemoryOperation op) const override {
        if (!rom_nametables_) return Mapper::nametable_mapping(a, op);
        if (!chr_size_) return {};
        const auto page = nametable_index(mirror(), a) >> 10;
        const auto offset = bank_index(nt_banks_[page] | 0x80, 0x400, a);
        return {MemoryRegion::ChrRom, offset % chr_size_, MemoryAccess::Read};
    }
    void clock_m2(std::uint64_t) override {
        if (child_.timer_) --child_.timer_;
    }
    bool cpu_write(std::uint16_t a, std::uint8_t, std::uint64_t) override {
        if (child_.prg_ && !wram_enabled_ && a >= 0x6000 && a < 0x8000)
            child_.timer_ = license_cycles;
        return false;
    }
    void write_prg(std::uint16_t a, std::uint8_t value, std::uint64_t) override {
        switch (a >> 12) {
        case 0x8: case 0x9: case 0xa: case 0xb: chr_banks_[(a >> 12) - 8] = value; break;
        case 0xc: case 0xd: nt_banks_[(a >> 12) - 0xc] = value & 0x7f; break;
        case 0xe:
            mirror_mode_ = value & 3;
            rom_nametables_ = value & 0x10;
            break;
        case 0xf:
            prg_bank_ = value & (dual_slot() ? 7 : 15);
            external_prg_ = dual_slot() && !(value & 8);
            wram_enabled_ = value & 0x10;
            break;
        }
    }

private:
    bool dual_slot() const { return submapper_ == 1; }
    void sync_state(StateArchive& state) override {
        SunsoftChrBoard::sync_state(state);
        state.fields(nt_banks_, rom_nametables_, external_prg_, wram_enabled_);
        state.valid &= (dual_slot() ? prg_bank_ <= 7 : !external_prg_) &&
                       nt_banks_[0] <= 0x7f && nt_banks_[1] <= 0x7f;
    }

    const std::size_t chr_size_;
    Sunsoft4SubCartridge child_;
    std::array<std::uint8_t, 2> nt_banks_{};
    bool rom_nametables_{}, external_prg_{}, wram_enabled_{};
};

std::span<const MapperRegistration> sunsoft_registrations() {
    static constexpr MapperRegistration entries[]{
        {{67, 0}, "Sunsoft-3", make_mapper<Sunsoft3>},
        {{68, 0}, "Sunsoft-4", make_mapper<Sunsoft4>},
        {{68, 1}, "Sunsoft-4 (Dual Cartridge System)", make_mapper<Sunsoft4>},
        {{89, 0}, "Sunsoft-2 (Sunsoft-3 PCB)", make_mapper<Sunsoft2>},
        {{93, 0}, "Sunsoft-2 (Sunsoft-3R PCB)", make_mapper<Sunsoft2>},
        {{184, 0}, "Sunsoft-1", make_mapper<Sunsoft1>},
    };
    return entries;
}

}
