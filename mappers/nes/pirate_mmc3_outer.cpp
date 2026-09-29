#include "nes/mmc3.hpp"
#include "nes/board.hpp"
#include "nes/mapper_registry.hpp"
#include "nes/mmc3_wram_overlay.hpp"
#include "nes/state_archive.hpp"

namespace nespole::nes {
namespace {

class Mapper106 final : public CloneableMapper<Mapper106> {
public:
    using CloneableMapper::CloneableMapper;

    void power() override {
        prg_.fill(0x1f);
        chr_ = {0, 1, 0, 1, 0, 0, 0, 0};
        mirror_ = initial_mirror_;
        counter_ = 0;
        irq_enabled_ = false;
    }

    bool legacy_work_ram() const override { return true; }
    Mirror mirror() const override { return mirror_; }
    bool irq() const override { return irq_enabled_ && counter_ == 0xffff; }

    std::size_t prg_index(std::uint16_t a) const override {
        return bank_index(prg_[(a - 0x8000) >> 13], 0x2000, a);
    }

    std::size_t chr_index(std::uint16_t a) const override {
        return bank_index(chr_[a >> 10], 0x400, a);
    }

    void write_prg(std::uint16_t a, std::uint8_t value, std::uint64_t) override {
        const unsigned reg = a & 0x0f;
        if (reg < 8) {
            chr_[reg] = reg < 4 ? (value & 0x7e) | (reg & 1) : value & 0x7f;
        } else if (reg < 12) {
            prg_[reg - 8] = reg == 8 || reg == 11 ? (value & 0x0f) | 0x10 : value & 0x1f;
        } else {
            switch (reg) {
            case 12: mirror_ = hv_mirror(value); break;
            case 13: counter_ = 0; irq_enabled_ = false; break;
            case 14: counter_ = (counter_ & 0xff00) | value; break;
            case 15: counter_ = (counter_ & 0xff) | (value << 8); irq_enabled_ = true; break;
            }
        }
    }

    void clock_m2(std::uint64_t) override {
        if (counter_ != 0xffff) ++counter_;
    }

protected:
    void sync_state(StateArchive& state) override {
        state.fields(prg_, chr_, mirror_, counter_, irq_enabled_);
        state.valid &= std::ranges::all_of(prg_, [](auto bank) { return bank <= 0x1f; }) &&
                       (prg_[0] & prg_[3] & 0x10) &&
                       std::ranges::all_of(chr_, [](auto bank) { return bank <= 0x7f; }) &&
                       ((chr_[0] | chr_[2]) & 1) == 0 && (chr_[1] & chr_[3] & 1) &&
                       (mirror_ == Mirror::Horizontal || mirror_ == Mirror::Vertical || mirror_ == Mirror::Four);
    }

private:
    std::array<std::uint8_t, 4> prg_{};
    std::array<std::uint8_t, 8> chr_{};
    Mirror mirror_{};
    std::uint16_t counter_{};
    bool irq_enabled_{};
};

class H2288 final : public CloneableMapper<H2288, Mmc3> {
public:
    using CloneableMapper::CloneableMapper;

    void power() override {
        Mmc3::power();
        outer_ = 0;
    }

    bool legacy_work_ram() const override { return false; }

    std::size_t prg_index(std::uint16_t a) const override {
        if (!(outer_ & 0x40)) return Mmc3::prg_index(a);
        const unsigned bank = (outer_ & 5) | ((outer_ & 0x28) >> 2);
        if (outer_ & 2) return bank_index(bank >> 1, 0x8000, a);
        return bank_index(bank, 0x4000, a);
    }

    void write_memory_register(std::uint16_t a, std::uint8_t value, std::uint64_t cycle,
                               CartridgeMemory& memory) override {
        if ((a & 0xf800) == 0x5800) outer_ = value & 0x6f;
        else Mmc3::write_memory_register(a, value, cycle, memory);
    }

    void write_prg(std::uint16_t a, std::uint8_t value, std::uint64_t cycle) override {
        constexpr std::array<unsigned, 8> indices{0, 3, 1, 5, 6, 7, 2, 4};
        if ((a & 0xe001) == 0x8000) value = (value & 0xc0) | indices[value & 7];
        Mmc3::write_prg(a, value, cycle);
    }

protected:
    void sync_state(StateArchive& state) override {
        Mmc3::sync_state(state);
        state.field(outer_);
        state.valid &= !(outer_ & ~0x6f);
    }

private:
    std::uint8_t outer_{};
};

class Tec9719 final : public CloneableMapper<Tec9719, Mmc3> {
public:
    explicit Tec9719(const RomHeader& header)
        : CloneableMapper(header), swap_chr_lines_(header.mapper == 422 || header.mapper == 534),
          invert_irq_latch_(header.mapper == 534) {}

    void power() override {
        Mmc3::power();
        mirror_select_ = 0;
        reset();
    }

    void reset() override { outer_.fill(0); }
    unsigned dip_count() const override { return 1; }
    bool ram_enabled() const override { return true; }

    std::size_t prg_index(std::uint16_t a) const override {
        const unsigned mode = outer_[3] & 0x0f;
        const unsigned slot = (a >> 13) & 3;
        unsigned inner = prg_bank(a, 0x1f);
        if (mode & 8) {
            if ((mode & 3) == 1) {
                inner = (prg_bank(a & ~0x2000u, 0x1f) << 1) | slot;
            } else if ((mode & 3) == 3) {
                inner = (banks_[6] << 2) | slot;
            } else if (slot != 3 && slot != ((select_ & 0x40) ? 0u : 2u)) {
                const unsigned shift = (mode & 2) ? 2 : 1;
                inner = ((inner << shift) & ~3u) | (inner & 3);
            }
        } else if (mode & 3) {
            const unsigned address_bits = (mode & 3) == 3 ? 3 : 1;
            inner = (banks_[6] & ~address_bits) | (slot & address_bits);
        }

        const unsigned reg = outer_[0];
        const unsigned mask = reg & 0x40 ? 0x0f : 0x1f;
        const unsigned chip = submapper_ == 1 ? ((reg ^ 0x20) & 0x20) << 2 :
                              submapper_ == 2 ? (outer_[1] & 4) << 5 : ((reg ^ 0x20) & 0x30) << 3;
        const unsigned bank = chip | ((reg & 7) << 4 & ~mask) | (inner & mask);
        if (outer_[1] & 1) a = (a & ~1u) | dip_value();
        return bank_index(bank, 0x2000, a);
    }

    std::size_t chr_index(std::uint16_t a) const override {
        const unsigned reg = outer_[0];
        const unsigned chr_a20 = (reg & 2) << 9;
        const unsigned inverted_prg_a21 = (reg ^ 0x20) & 0x20;
        const unsigned base = chr_a20 | (swap_chr_lines_ ? (inverted_prg_a21 << 4) | ((reg & 0x10) << 4)
                                                         : (inverted_prg_a21 << 3) | ((reg & 0x10) << 5));
        unsigned inner = outer_[3] & 0x10 ? ((outer_[2] & 0x0f) << 3) | (a >> 10) : chr_bank(a);
        if (reg & 0x80) inner = (inner & 0x7f) | ((reg & 8) << 4);
        return bank_index(base | inner, 0x400, a);
    }

    Mirror mirror() const override {
        if (Mmc3::mirror() == Mirror::Four) return Mirror::Four;
        if (outer_[3] & 0x20) return banks_[6] & 0x10 ? Mirror::Upper : Mirror::Lower;
        if ((outer_[1] & 2) && (mirror_select_ & 2))
            return mirror_select_ & 1 ? Mirror::Upper : Mirror::Lower;
        return Mmc3::mirror();
    }

    void write_memory_register(std::uint16_t a, std::uint8_t value, std::uint64_t cycle,
                               CartridgeMemory& memory) override {
        if (a < 0x6000 || a >= 0x8000) {
            Mmc3::write_memory_register(a, value, cycle, memory);
            return;
        }
        if (!Mmc3::ram_enabled() || ram_write_protected()) return;
        const unsigned reg = a & 3;
        if (reg == 2) {
            const unsigned previous = outer_[2];
            const unsigned locked = ((previous >> 3) & 0x0e) | (previous & 0x80 ? 0x70 : 0);
            outer_[2] = (previous & (locked | 0x80)) | (value & ~locked);
        } else if (!(outer_[3] & 0x80)) {
            outer_[reg] = value;
        }
    }

    void write_prg(std::uint16_t a, std::uint8_t value, std::uint64_t cycle) override {
        const unsigned mode = outer_[3] & 0x0f;
        if (mode & 8) a = (mode & 5) == 5 ? 0x8001 : a | 1;
        if ((a & 0xe001) == 0xa000) mirror_select_ = value & 3;
        if (invert_irq_latch_ && (a & 0xe001) == 0xc000) value ^= 0xff;
        Mmc3::write_prg(a, value, cycle);
    }

protected:
    void sync_state(StateArchive& state) override {
        Mmc3::sync_state(state);
        state.fields(outer_, mirror_select_);
        state.valid &= mirror_select_ <= 3;
    }

private:
    const bool swap_chr_lines_;
    const bool invert_irq_latch_;
    std::array<std::uint8_t, 4> outer_{};
    std::uint8_t mirror_select_{};
};

class T308 final : public Mmc3WramOverlay<T308> {
public:
    using Mmc3WramOverlay::Mmc3WramOverlay;

    void power() override {
        Mmc3::power();
        outer_ = 0;
    }
    void reset() override { power(); }

    bool cpu_write(std::uint16_t a, std::uint8_t, std::uint64_t) override {
        if ((a & 0xe000) != 0x6000) return false;
        if (overlay_writable()) outer_ = a & 0x0f;
        return true;
    }

    std::size_t prg_index(std::uint16_t a) const override {
        const auto inner = outer_ & 8
            ? (prg_bank(a & ~0x4000, 0x0f) & ~2u) | ((a >> 13) & 2)
            : prg_bank(a, 0x0f);
        return bank_index(((outer_ & 3) << 4) | (inner & 0x0f), 0x2000, a);
    }

    std::size_t chr_index(std::uint16_t a) const override {
        const unsigned mask = outer_ & 4 ? 0x7f : 0xff;
        return bank_index((((outer_ & 3) << 7) & ~mask) | (chr_bank(a) & mask), 0x400, a);
    }

private:
    void sync_state(StateArchive& state) override {
        Mmc3::sync_state(state);
        state.field(outer_);
        state.valid &= outer_ < 0x10;
    }

    std::uint8_t outer_{};
};

class Bmc850335c final : public CloneableMapper<Bmc850335c, Mmc3> {
public:
    using CloneableMapper::CloneableMapper;

    void power() override {
        Mmc3::power();
        outer_ = 0;
    }
    void reset() override { power(); }

    std::size_t prg_index(std::uint16_t a) const override {
        const unsigned mask = outer_ & 8 ? 0x0f : 0x1f;
        const auto inner = outer_ & 4
            ? (prg_bank(a & ~0x4000, 0x1f) & ~3u) | ((a >> 13) & 3)
            : prg_bank(a, 0x1f);
        return bank_index((((outer_ & 3) << 4) & ~mask) | (inner & mask), 0x2000, a);
    }

    std::size_t chr_index(std::uint16_t a) const override {
        const unsigned mask = outer_ & 0x40 ? 0x7f : 0xff;
        return bank_index((((outer_ & 0x30) << 3) & ~mask) | (chr_bank(a) & mask), 0x400, a);
    }

    void write_memory_register(std::uint16_t a, std::uint8_t v, std::uint64_t cycle,
                               CartridgeMemory& memory) override {
        if ((a & 0xe000) == 0x6000) {
            if (ram_enabled() && !(outer_ & 0x80)) outer_ = v;
        } else Mmc3::write_memory_register(a, v, cycle, memory);
    }

private:
    void sync_state(StateArchive& state) override {
        Mmc3::sync_state(state);
        state.field(outer_);
    }

    std::uint8_t outer_{};
};

class Dg574b final : public CloneableMapper<Dg574b, Mmc3> {
public:
    using CloneableMapper::CloneableMapper;

    void power() override {
        Mmc3::power();
        prg_outer_ = chr_outer_ = mode_ = 0;
        locked_ = false;
    }
    void reset() override { power(); }

    std::size_t prg_index(std::uint16_t a) const override {
        const unsigned mask = mode_ & 1 ? 0x0f : 0x1f;
        return bank_index((prg_outer_ & ~mask) | (prg_bank(a, 0x1f) & mask), 0x2000, a);
    }

    std::size_t chr_index(std::uint16_t a) const override {
        const unsigned mask = mode_ & 8 ? 0x7f : 0xff;
        return bank_index(((chr_outer_ << 3) & ~mask) | (chr_bank(a) & mask), 0x400, a);
    }

    void write_memory_register(std::uint16_t a, std::uint8_t v, std::uint64_t cycle,
                               CartridgeMemory& memory) override {
        if ((a & 0xf000) != 0x5000) {
            Mmc3::write_memory_register(a, v, cycle, memory);
            return;
        }
        if (locked_) return;
        switch (a & 3) {
        case 0: prg_outer_ = v & 0x70; break;
        case 1: chr_outer_ = v & 0x70; break;
        case 2: mode_ = v & 9; break;
        case 3: locked_ = v & 0x20; break;
        }
    }

private:
    void sync_state(StateArchive& state) override {
        Mmc3::sync_state(state);
        state.fields(prg_outer_, chr_outer_, mode_, locked_);
        state.valid &= !((prg_outer_ | chr_outer_) & ~0x70) && !(mode_ & ~9);
    }

    std::uint8_t prg_outer_{}, chr_outer_{}, mode_{};
    bool locked_{};
};

class T4a54a final : public CloneableMapper<T4a54a, Mmc3> {
public:
    using CloneableMapper::CloneableMapper;

    void power() override {
        Mmc3::power();
        reset();
    }

    void reset() override { mode_ = outer_ = cnrom_ = 0; }
    unsigned dip_count() const override { return 4; }

    std::size_t prg_index(std::uint16_t a) const override {
        const unsigned mask = outer_ & 4 ? 0x0f : 0x1f;
        const unsigned base = ((outer_ & 3) << 4) | ((mode_ & 0x10) << 2);
        unsigned inner = prg_bank(a, 0x1f);
        if (outer_ & 0x80) {
            const unsigned address_bits = outer_ & 8 ? 1 : 3;
            inner = (banks_[6] & ~address_bits) | ((a >> 13) & address_bits);
        }
        return bank_index((base & ~mask) | (inner & mask), 0x2000, a);
    }

    std::size_t chr_index(std::uint16_t a) const override {
        const unsigned mask = outer_ & 0x40 ? 0x7f : 0xff;
        const unsigned base = ((outer_ & 0x30) << 3) | ((mode_ & 0x20) << 4);
        const unsigned inner = mode_ & 8 ? (cnrom_ << 3) | (a >> 10) : chr_bank(a);
        return bank_index((base & ~mask) | (inner & mask), 0x400, a);
    }

    CpuBusValue cpu_peek(std::uint16_t a, CpuBusValue mapped) const override {
        if (a >= 0x8000 && (mode_ & 0x40)) return {static_cast<std::uint8_t>(dip_value()), 0xff};
        return mapped;
    }

    void write_memory_register(std::uint16_t a, std::uint8_t value, std::uint64_t cycle,
                               CartridgeMemory& memory) override {
        if (a < 0x6000 || a >= 0x8000) {
            Mmc3::write_memory_register(a, value, cycle, memory);
        } else if (mode_ & 0x80) {
            if ((a & 3) == 2) cnrom_ = (cnrom_ & 0xfc) | (value & 3);
        } else {
            switch (a & 3) {
            case 0: mode_ = value & 0xf8; break;
            case 1: outer_ = value; break;
            case 2: cnrom_ = value; break;
            }
        }
    }

protected:
    void sync_state(StateArchive& state) override {
        Mmc3::sync_state(state);
        state.fields(mode_, outer_, cnrom_);
        state.valid &= !(mode_ & 7);
    }

private:
    std::uint8_t mode_{}, outer_{}, cnrom_{};
};

class Mmc3ChrLatch final : public CloneableMapper<Mmc3ChrLatch, Mmc3> {
public:
    using CloneableMapper::CloneableMapper;

    void power() override {
        Mmc3::power();
        latch_.fill(false);
    }

    void configure_memory(CartridgeMemory& memory) const override {
        const auto size = memory.bytes(MemoryRegion::ChrRam).size() + memory.bytes(MemoryRegion::ChrNvram).size();
        if (size < 0x1000) memory.add_board_region(MemoryRegion::Board, 0x1000 - size, false);
    }

    void chr_read(std::uint16_t a) override {
        const auto half = (a >> 12) & 1;
        if ((a & 0x0ff0) == 0x0fd0) latch_[half] = false;
        if ((a & 0x0ff0) == 0x0fe0) latch_[half] = true;
    }

    std::size_t chr_index(std::uint16_t a) const override {
        return bank_index(chr_register(a) >> 2, 0x1000, a);
    }

    MemoryMapping chr_mapping(std::uint16_t a, const CartridgeMemory& memory, MemoryOperation) const override {
        if (chr_register(a)) {
            const auto size = memory.bytes(MemoryRegion::ChrRom).size();
            if (size) return {MemoryRegion::ChrRom, chr_index(a) % size, MemoryAccess::Read};
            return {};
        }
        std::size_t offset = a & 0x0fff;
        for (auto region : {MemoryRegion::ChrRam, MemoryRegion::ChrNvram, MemoryRegion::Board}) {
            const auto size = memory.bytes(region).size();
            if (offset < size) return {region, offset, MemoryAccess::ReadWrite};
            offset -= size;
        }
        return {};
    }

protected:
    void sync_state(StateArchive& state) override {
        Mmc3::sync_state(state);
        state.field(latch_);
    }

private:
    unsigned chr_register(std::uint16_t a) const {
        return banks_[a < 0x1000 ? unsigned(latch_[0]) : latch_[1] ? 4 : 2];
    }

    std::array<bool, 2> latch_{};
};

class Gn45 final : public CloneableMapper<Gn45, Mmc3> {
public:
    explicit Gn45(const RomHeader& header) : CloneableMapper(header, IrqRevision::Ax5202p) {}

    void power() override {
        Mmc3::power();
        outer_ = 0;
    }

    void reset() override { power(); }

    std::size_t prg_index(std::uint16_t a) const override {
        return bank_index((outer_ & 0x70) | (prg_bank(a, 0x3f) & 0x0f), 0x2000, a);
    }

    std::size_t chr_index(std::uint16_t a) const override {
        return bank_index(((outer_ & 0x70) << 3) | (chr_bank(a) & 0x7f), 0x400, a);
    }

    void write_memory_register(std::uint16_t a, std::uint8_t value, std::uint64_t cycle,
                               CartridgeMemory& memory) override {
        if ((a & 0xe000) == 0x6000) {
            if (!(outer_ & 0x80)) outer_ = a & 0xf0;
        } else {
            Mmc3::write_memory_register(a, value, cycle, memory);
        }
    }

protected:
    void sync_state(StateArchive& state) override {
        Mmc3::sync_state(state);
        state.field(outer_);
        state.valid &= !(outer_ & 0x0f);
    }

private:
    std::uint8_t outer_{};
};

}

std::span<const MapperRegistration> pirate_mmc3_outer_registrations() {
    static constexpr MapperRegistration entries[]{
        {{106, 0}, "890418", make_mapper<Mapper106>},
        {{123, 0}, "Kasheng H2288", make_mapper<H2288>},
        {{126, 0}, "TEC9719", make_mapper<Tec9719>},
        {{126, 1}, "TEC9719 (PRG A21 chip select)", make_mapper<Tec9719>},
        {{126, 2}, "TEC9719 ($6001 chip select)", make_mapper<Tec9719>},
        {{134, 0}, "T4A54A / WX-KB4K / BS-5652", make_mapper<T4a54a>},
        {{165, 0}, "MMC3 with latched CHR", make_mapper<Mmc3ChrLatch>},
        {{366, 0}, "GN-45", make_mapper<Gn45>},
        {{422, 0}, "ING003C", make_mapper<Tec9719>},
        {{422, 1}, "ING003C (PRG A21 chip select)", make_mapper<Tec9719>},
        {{422, 2}, "ING003C ($6001 chip select)", make_mapper<Tec9719>},
        {{430, 0}, "831031C / T-308", make_mapper<T308>},
        {{441, 0}, "841026C / 850335C", make_mapper<Bmc850335c>},
        {{445, 0}, "DG574B", make_mapper<Dg574b>},
        {{534, 0}, "ING-022", make_mapper<Tec9719>},
        {{534, 1}, "ING-022 (PRG A21 chip select)", make_mapper<Tec9719>},
        {{534, 2}, "ING-022 ($6001 chip select)", make_mapper<Tec9719>},
    };
    return entries;
}

}
