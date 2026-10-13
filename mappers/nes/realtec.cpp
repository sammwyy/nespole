#include "nes/board.hpp"
#include "nes/jy_asic.hpp"
#include "nes/mapper_registry.hpp"
#include "nes/mmc3_wram_overlay.hpp"
#include "nes/state_archive.hpp"

namespace nespole::nes {
namespace {

class Realtec final : public CloneableMapper<Realtec> {
public:
    explicit Realtec(const RomHeader& header) : CloneableMapper(header), chr_rom_(header.chr_rom_size != 0) {}

    void power() override { reset(); }
    void reset() override { lower_ = upper_ = 0; }
    unsigned dip_count() const override { return 4; }

    std::size_t prg_index(std::uint16_t a) const override {
        const unsigned bank = chr_rom_ ? upper_ & 0x0f : ((lower_ & 7) << 3) | (upper_ & 7);
        if (mode() == 2) return bank_index(bank >> 1, 0x8000, a);
        return bank_index(a >= 0xc000 && mode() < 2 ? bank | 7 : bank, 0x4000, a);
    }

    std::size_t chr_index(std::uint16_t a) const override {
        return bank_index(chr_rom_ ? lower_ & 0x0f : 0, 0x2000, a);
    }

    MemoryMapping cpu_mapping(std::uint16_t a, const CartridgeMemory& memory, MemoryOperation op) const override {
        if (a >= 0x8000 && op == MemoryOperation::Read && mode() == 1)
            a = (a & 0xfff0) | dip_value();
        return Mapper::cpu_mapping(a, memory, op);
    }

    Mirror mirror() const override { return hv_mirror(lower_ >> 5); }

    void write_prg(std::uint16_t a, std::uint8_t, std::uint64_t) override {
        if (a < 0xc000) lower_ = a & (chr_rom_ ? 0x2f : 0x27);
        else upper_ = a & (chr_rom_ ? 0x3f : 0x37);
    }

private:
    unsigned mode() const { return (upper_ >> 4) & 3; }
    void sync_state(StateArchive& state) override { state.fields(lower_, upper_); }

    bool chr_rom_;
    std::uint8_t lower_{}, upper_{};
};

class Hsk007 final : public CloneableMapper<Hsk007, Mmc3> {
public:
    explicit Hsk007(const RomHeader& header)
        : CloneableMapper(header, IrqRevision::Ax5202p), chr_rom_size_(header.chr_rom_size),
          jy_(make_jy_asic(header, {.outer_banks = jy_banks, .bank_rom_nametables = true,
                                  .reset_chr_latches_and_irq = true, .rom_nametables_read_only = true})) {}

    Hsk007(const Hsk007& other)
        : CloneableMapper(other), chr_rom_size_(other.chr_rom_size_), jy_(other.jy_->clone()),
          mode_(other.mode_), outer_(other.outer_) {}

    void power() override {
        Mmc3::power();
        jy_->power();
        reset();
    }

    void reset() override {
        mode_ = 0x0f;
        outer_ = 0x90;
        clear_irq();
        jy_->reset();
    }

    bool legacy_work_ram() const override { return false; }
    unsigned dip_count() const override { return 2; }

    std::size_t prg_index(std::uint16_t a) const override {
        const unsigned base = (mode_ & 3) << 5;
        if (jy_mode()) return bank_index(base, 0x2000, 0) + jy_->prg_index(a);
        if (!(mode_ & 8)) return bank_index((base >> 2) | ((outer_ >> 1) & 7), 0x8000, a);
        const unsigned mask = outer_ & 0x10 ? 0x1f : 0x0f;
        const unsigned a17 = outer_ & 0x10 ? 0 : (outer_ & 8) << 1;
        return bank_index(base | a17 | (prg_bank(a, 0x3f) & mask), 0x2000, a);
    }

    std::size_t chr_index(std::uint16_t a) const override {
        if (jy_mode()) return bank_index(chr_base(), 0x400, 0) + jy_->chr_index(a);
        const unsigned mask = outer_ & 0x80 ? 0xff : 0x7f;
        const unsigned a17 = outer_ & 0x80 ? 0 : (outer_ & 0x40) << 1;
        return bank_index(chr_base() | a17 | (chr_bank(a) & mask), 0x400, a);
    }

    MemoryMapping cpu_mapping(std::uint16_t a, const CartridgeMemory& memory, MemoryOperation op) const override {
        if (jy_mode() && a < 0x8000) {
            const auto mapping = jy_->cpu_mapping(a, memory, op);
            if (mapping.region == MemoryRegion::PrgRom)
                return {MemoryRegion::PrgRom, prg_index(a) % prg_size_, mapping.access};
            return mapping;
        }
        return Mmc3::cpu_mapping(a, memory, op);
    }

    MemoryMapping chr_mapping(std::uint16_t a, const CartridgeMemory& memory, MemoryOperation op) const override {
        if (jy_mode() && op == MemoryOperation::Write && jy_->chr_mapping(a, memory, op).access == MemoryAccess::None)
            return {};
        return Mapper::chr_mapping(a, memory, op);
    }

    MemoryMapping nametable_mapping(std::uint16_t a, MemoryOperation op) const override {
        if (!jy_mode()) return Mmc3::nametable_mapping(a, op);
        auto mapping = jy_->nametable_mapping(a, op);
        if (mapping.region == MemoryRegion::ChrRom)
            mapping.offset = (mapping.offset + bank_index(chr_base(), 0x400, 0)) % chr_rom_size_;
        return mapping;
    }

    CpuBusValue cpu_peek(std::uint16_t a, CpuBusValue mapped) const override {
        if (a == 0x5000 || a == 0x5400 || a == 0x5c00) return {std::uint8_t(dip_value() << 6), 0xc0};
        return jy_->cpu_peek(a, mapped);
    }

    bool cpu_write(std::uint16_t a, std::uint8_t v, std::uint64_t cycle) override {
        return jy_mode() && jy_->cpu_write(a, v, cycle);
    }

    void write_memory_register(std::uint16_t a, std::uint8_t v, std::uint64_t cycle,
                               CartridgeMemory& memory) override {
        switch (a & 0xf00b) {
        case 0x5009: mode_ = v; return;
        case 0x500b: outer_ = v; return;
        }
        if (jy_mode()) jy_->write_memory_register(a, v, cycle, memory);
        else Mmc3::write_memory_register(a, v, cycle, memory);
    }

    Mirror mirror() const override { return jy_mode() ? jy_->mirror() : Mmc3::mirror(); }
    bool irq() const override { return jy_mode() ? jy_->irq() : Mmc3::irq(); }

    void clock_m2(std::uint64_t cycle) override {
        if (jy_mode()) jy_->clock_m2(cycle);
        else Mmc3::clock_m2(cycle);
    }

    void ppu_bus(const PpuBusEvent& event) override {
        if (jy_mode()) jy_->ppu_bus(event);
        else Mmc3::ppu_bus(event);
    }

    void chr_read(std::uint16_t a) override { if (jy_mode()) jy_->chr_read(a); }

private:
    static JyOuterBanks jy_banks(std::uint8_t, unsigned) { return {{0, 0x1f}, {0, 0xff}}; }
    bool jy_mode() const { return mode_ & 0x10; }
    unsigned chr_base() const {
        return ((mode_ & 4) << 7) | (submapper_ == 1 ? (mode_ & 8) << 5 : (mode_ & 1) << 8);
    }

    void sync_state(StateArchive& state) override {
        Mmc3::sync_state(state);
        state.fields(mode_, outer_);
        state.device_record(*jy_);
    }

    const std::size_t chr_rom_size_;
    std::unique_ptr<Mapper> jy_;
    std::uint8_t mode_{0x0f}, outer_{0x90};
};

class Realtec8210 final : public Mmc3WramOverlay<Realtec8210> {
public:
    explicit Realtec8210(const RomHeader& header) : Mmc3WramOverlay(header, IrqRevision::Ax5202p) {}

    void power() override {
        Mmc3::power();
        reset();
    }

    void reset() override {
        outer_ = {};
        clear_irq();
    }

    std::size_t prg_index(std::uint16_t a) const override {
        const bool narrow = outer_[1] & 8;
        const unsigned base = ((outer_[0] & 0x30) << 1) | ((outer_[0] & 8) << 4) |
                              (narrow ? (outer_[1] & 1) << 4 : 0);
        return bank_index(base | (prg_bank(a, 0x3f) & (narrow ? 0x0f : 0x1f)), 0x2000, a);
    }

    std::size_t chr_index(std::uint16_t a) const override {
        const bool narrow = outer_[1] & 0x40;
        const unsigned base = ((outer_[0] & 0x30) << 4) | ((outer_[1] & 0x20) << 5) |
                              (narrow ? (outer_[1] & 0x10) << 3 : 0);
        return bank_index(base | (chr_bank(a) & (narrow ? 0x7f : 0xff)), 0x400, a);
    }

    void write_memory_register(std::uint16_t a, std::uint8_t v, std::uint64_t cycle,
                               CartridgeMemory& memory) override {
        if ((a & 0xe000) == 0x6000) {
            if (overlay_writable() && !(outer_[1] & 0x80)) outer_[(a >> 4) & 1] = v;
        } else {
            Mmc3::write_memory_register(a, v, cycle, memory);
        }
    }

private:
    void sync_state(StateArchive& state) override {
        Mmc3::sync_state(state);
        state.field(outer_);
    }

    std::array<std::uint8_t, 2> outer_{};
};

class Realtec432 final : public CloneableMapper<Realtec432, Mmc3> {
public:
    explicit Realtec432(const RomHeader& header) : CloneableMapper(header, IrqRevision::Ax5202p) {}

    void power() override {
        Mmc3::power();
        pad_enable_ = outer_ = 0;
    }

    void reset() override { power(); }
    bool legacy_work_ram() const override { return false; }
    unsigned dip_count() const override { return submapper_ == 4 ? 1 : 4; }

    std::size_t prg_index(std::uint16_t a) const override {
        const unsigned mask = outer_ & 2 ? 0x0f : 0x1f;
        const unsigned base = ((outer_ & 1) << 4) | ((outer_ & 0x10) << 1) |
                              (submapper_ == 0 ? (outer_ & 0x20) << 1 : 0);
        auto bank = prg_bank(a, 0x3f);
        if (outer_ & 0x40) {
            const unsigned slot = (a >> 13) & 3;
            const bool nrom256 = submapper_ == 2 ? (outer_ & 0x20) : submapper_ != 3 && (outer_ & 0x80);
            const unsigned pins = nrom256 ? 3 : 1;
            bank = (prg_bank(a & ~0x4000, 0x3f) & ~pins) | (slot & pins);
        }
        return bank_index((bank & mask) | (base & ~mask), 0x2000, a);
    }

    std::size_t chr_index(std::uint16_t a) const override {
        const bool wide = submapper_ == 3 && (outer_ & 0x20);
        const unsigned mask = wide ? 0x1ff : outer_ & 4 ? 0x7f : 0xff;
        const unsigned base = ((outer_ & 1) << 7) | ((outer_ & 8) << 5) |
                              (submapper_ == 0 ? (outer_ & 0x20) << 4 : 0);
        const auto bank = wide ? (chr_bank((a & 0x1800) | ((a >> 1) & 0x400)) << 1) | ((a >> 10) & 1) :
                                 chr_bank(a);
        return bank_index((bank & mask) | (base & ~mask), 0x400, a);
    }

    CpuBusValue cpu_peek(std::uint16_t a, CpuBusValue mapped) const override {
        if (a < 0x8000 || !(submapper_ == 1 ? outer_ & 0x20 : pad_enable_ & 1)) return mapped;
        if (submapper_ == 4) return dip_value() ? CpuBusValue{} : mapped;
        return {std::uint8_t(dip_value()), 0x0f};
    }

    MemoryMapping cpu_mapping(std::uint16_t a, const CartridgeMemory& memory, MemoryOperation op) const override {
        return a < 0x8000 ? MemoryMapping{} : Mmc3::cpu_mapping(a, memory, op);
    }

    void write_memory_register(std::uint16_t a, std::uint8_t value, std::uint64_t cycle,
                               CartridgeMemory& memory) override {
        if (a >= 0x6000 && a < 0x8000) {
            if (!ram_enabled() || ram_write_protected()) return;
            if (!(a & 1)) {
                if (submapper_ != 1) pad_enable_ = value & 1;
            } else if (!((submapper_ == 2 || submapper_ == 3) && (outer_ & 0x80))) {
                outer_ = value;
            }
        } else {
            Mmc3::write_memory_register(a, value, cycle, memory);
        }
    }

protected:
    void sync_state(StateArchive& state) override {
        Mmc3::sync_state(state);
        state.fields(pad_enable_, outer_);
        state.valid &= pad_enable_ <= 1;
    }

private:
    std::uint8_t pad_enable_{}, outer_{};
};

template<bool Nc7000>
class RealtecAddressLatch final : public CloneableMapper<RealtecAddressLatch<Nc7000>, Mmc3> {
    using Base = CloneableMapper<RealtecAddressLatch<Nc7000>, Mmc3>;

public:
    explicit RealtecAddressLatch(const RomHeader& header) : Base(header, Mmc3::IrqRevision::Ax5202p) {}

    void power() override {
        Mmc3::power();
        outer_ = 0;
    }

    void reset() override { power(); }
    bool legacy_work_ram() const override { return false; }
    unsigned dip_count() const override { return 2; }

    std::size_t prg_index(std::uint16_t a) const override {
        const unsigned mask = Nc7000 && (this->submapper_ & 4) && (outer_ & 2) ? 0x1f : 0x0f;
        const unsigned base = Nc7000 ? unsigned(outer_) << 4 : ((outer_ & 2) << 4) | (outer_ & 0x10);
        auto bank = this->prg_bank(a, 0x3f);
        if (outer_ & 4) {
            const unsigned pins = outer_ & 8 ? 1 : 3;
            bank = (this->prg_bank(0x8000, 0x3f) & ~pins) | ((a >> 13) & pins);
        }
        return bank_index((bank & mask) | (base & ~mask), 0x2000, a);
    }

    std::size_t chr_index(std::uint16_t a) const override {
        const auto bank = this->chr_bank(a);
        if constexpr (!Nc7000) return bank_index(((outer_ & 1) << 8) | bank, 0x400, a);
        const unsigned a17 = this->submapper_ & 1 ? bank & 0x80 : (outer_ & 1) << 7;
        const unsigned a18_bit = this->submapper_ & 2 ? 4 : 1;
        const unsigned a18 = ((outer_ >> a18_bit) & 1) << 8;
        return bank_index(a18 | a17 | (bank & 0x7f), 0x400, a);
    }

    CpuBusValue cpu_peek(std::uint16_t a, CpuBusValue mapped) const override {
        if (a >= 0x8000 && (outer_ & 0x0c) == 8) return {std::uint8_t(this->dip_value()), 3};
        return mapped;
    }

    MemoryMapping cpu_mapping(std::uint16_t a, const CartridgeMemory& memory, MemoryOperation op) const override {
        return a < 0x8000 ? MemoryMapping{} : Mmc3::cpu_mapping(a, memory, op);
    }

    void write_memory_register(std::uint16_t a, std::uint8_t value, std::uint64_t cycle,
                               CartridgeMemory& memory) override {
        if (a >= 0x6000 && a < 0x8000) {
            if (this->ram_enabled() && !this->ram_write_protected()) outer_ = a & 0xff;
        } else {
            Mmc3::write_memory_register(a, value, cycle, memory);
        }
    }

protected:
    void sync_state(StateArchive& state) override {
        Mmc3::sync_state(state);
        state.field(outer_);
    }

private:
    std::uint8_t outer_{};
};

class Realtec456 final : public CloneableMapper<Realtec456, Mmc3> {
public:
    explicit Realtec456(const RomHeader& header) : CloneableMapper(header, IrqRevision::Ax5202p) {}

    void power() override {
        Mmc3::power();
        outer_ = 0;
    }

    void reset() override { power(); }

    std::size_t prg_index(std::uint16_t a) const override {
        return bank_index((outer_ << 4) | (prg_bank(a, 0x3f) & 0x0f), 0x2000, a);
    }

    std::size_t chr_index(std::uint16_t a) const override {
        return bank_index((outer_ << 7) | (chr_bank(a) & 0x7f), 0x400, a);
    }

    void write_memory_register(std::uint16_t a, std::uint8_t value, std::uint64_t cycle,
                               CartridgeMemory& memory) override {
        if ((a & 0xe100) == 0x4100) outer_ = value & 3;
        else Mmc3::write_memory_register(a, value, cycle, memory);
    }

protected:
    void sync_state(StateArchive& state) override {
        Mmc3::sync_state(state);
        state.field(outer_);
        state.valid &= outer_ <= 3;
    }

private:
    std::uint8_t outer_{};
};

template<bool Realtec8042>
class RealtecDataLatch final : public CloneableMapper<RealtecDataLatch<Realtec8042>> {
public:
    using CloneableMapper<RealtecDataLatch<Realtec8042>>::CloneableMapper;

    void power() override { reset(); }
    void reset() override { latch_ = 0; }

    std::size_t prg_index(std::uint16_t a) const override {
        if constexpr (Realtec8042) {
            if (latch_ & 0x40) return bank_index(((latch_ >> 3) & 0x18) | (latch_ & 7), 0x8000, a);
            return bank_index(((latch_ >> 2) & 0x38) | (a < 0xc000 ? latch_ & 7 : 7), 0x4000, a);
        }
        return latch_ & 0x20 ? bank_index(latch_ & 0x1f, 0x4000, a) :
                               bank_index((latch_ >> 1) & 0x0f, 0x8000, a);
    }

    Mirror mirror() const override {
        if constexpr (Realtec8042) {
            if (latch_ & 0x40) return latch_ & 0x10 ? Mirror::Lower : Mirror::Upper;
            return hv_mirror(latch_ >> 4);
        }
        return hv_mirror(latch_ >> 6);
    }

    void write_prg(std::uint16_t, std::uint8_t value, std::uint64_t) override {
        if constexpr (Realtec8042) {
            if (latch_ & 0xe0) value = (latch_ & 0xe0) | (value & 0x1f);
        }
        latch_ = value;
    }

    MemoryMapping chr_mapping(std::uint16_t a, const CartridgeMemory& memory, MemoryOperation op) const override {
        auto mapping = Mapper::chr_mapping(a, memory, op);
        if constexpr (!Realtec8042) {
            if (!(latch_ & 0x80) && mapping.access == MemoryAccess::ReadWrite) mapping.access = MemoryAccess::Read;
        }
        return mapping;
    }

protected:
    void sync_state(StateArchive& state) override { state.field(latch_); }

private:
    std::uint8_t latch_{};
};

}

std::span<const MapperRegistration> realtec_registrations() {
    static constexpr MapperRegistration entries[]{
        {{236, 0}, "Realtec 8031/8155/8099/8106", make_mapper<Realtec>},
        {{390, 0}, "Realtec 8031 (alias)", make_mapper<Realtec>},
        {{394, 0}, "Realtec HSK007 (shared A18)", make_mapper<Hsk007>},
        {{394, 1}, "Realtec HSK007 (separate A18)", make_mapper<Hsk007>},
        {{395, 0}, "Realtec 8210", make_mapper<Realtec8210>},
        {{432, 0}, "Realtec 8043/8086/8090/GN-30C", make_mapper<Realtec432>},
        {{432, 1}, "Realtec 8023", make_mapper<Realtec432>},
        {{432, 2}, "Realtec 8085", make_mapper<Realtec432>},
        {{432, 3}, "Realtec 8145", make_mapper<Realtec432>},
        {{432, 4}, "Realtec 940702", make_mapper<Realtec432>},
        {{433, 0}, "Realtec NC-20MB", make_mapper<RealtecDataLatch<false>>},
        {{443, 0}, "NC3000M", make_mapper<RealtecAddressLatch<false>>},
        {{444, 0}, "NC7000M (pads 0)", make_mapper<RealtecAddressLatch<true>>},
        {{444, 1}, "NC7000M (pads 1)", make_mapper<RealtecAddressLatch<true>>},
        {{444, 2}, "NC7000M (pads 2)", make_mapper<RealtecAddressLatch<true>>},
        {{444, 3}, "NC7000M (pads 3)", make_mapper<RealtecAddressLatch<true>>},
        {{444, 4}, "NC8000M (pads 0)", make_mapper<RealtecAddressLatch<true>>},
        {{444, 5}, "NC8000M (pads 1)", make_mapper<RealtecAddressLatch<true>>},
        {{444, 6}, "NC8000M (pads 2)", make_mapper<RealtecAddressLatch<true>>},
        {{444, 7}, "NC8000M (pads 3)", make_mapper<RealtecAddressLatch<true>>},
        {{453, 0}, "Realtec 8042", make_mapper<RealtecDataLatch<true>>},
        {{456, 0}, "Realtec K6C3001A", make_mapper<Realtec456>},
    };
    return entries;
}

}
