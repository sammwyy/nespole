#include "nes/board.hpp"
#include "nes/mapper_registry.hpp"
#include "nes/mmc3_wram_overlay.hpp"
#include "nes/state_archive.hpp"

#include <array>

namespace nespole::nes {
namespace {

// Mapper 339: K-3006 and relatives; the address low byte is latched, write-protected in MMC3 mode.
class K3006 final : public Mmc3WramOverlay<K3006> {
public:
    explicit K3006(const RomHeader& header) : Mmc3WramOverlay(header), submapper_(header.submapper) {}

    void power() override {
        Mmc3::power();
        outer_ = 0;
    }
    void reset() override { power(); }
    unsigned dip_count() const override { return 2; }

    bool cpu_write(std::uint16_t a, std::uint8_t, std::uint64_t) override {
        if (a < 0x6000 || a >= 0x8000) return false;
        if (overlay_writable() && !(outer_ & 0x20)) outer_ = a & 0xbf;
        return true;
    }

    MemoryMapping cpu_mapping(std::uint16_t a, const CartridgeMemory& memory, MemoryOperation op) const override {
        if (a >= 0x8000 && (outer_ & 0x80) && op == MemoryOperation::Read) a = (a & ~3) | dip_value();
        return Mmc3WramOverlay::cpu_mapping(a, memory, op);
    }

    std::size_t prg_index(std::uint16_t a) const override {
        if (outer_ & 0x20) return bank_index(((outer_ & 0x18) << 1) | (prg_bank(a, 0x3f) & 0x0f), 0x2000, a);
        if (nrom256()) return bank_index((outer_ >> 1) & 0x0f, 0x8000, a);
        return bank_index(outer_ & 0x1f, 0x4000, a);
    }
    std::size_t chr_index(std::uint16_t a) const override {
        return bank_index(((outer_ & 0x18) << 4) | (chr_bank(a) & 0x7f), 0x400, a);
    }

private:
    bool nrom256() const {
        static constexpr std::array<std::uint8_t, 5> mask{0x06, 0x04, 0x11, 0x18, 0x14};
        const auto bits = outer_ & mask[submapper_];
        return submapper_ ? bits != 0 : bits == mask[0];
    }

    void sync_state(StateArchive& state) override {
        Mmc3::sync_state(state);
        state.field(outer_);
        state.valid &= !(outer_ & 0x40);
    }

    const unsigned submapper_;
    std::uint8_t outer_{};
};

// Mapper 344: GN-26; NROM mode grounds MMC3 CPU A13/A14 so register 6 covers $8000-$FFFF.
class Gn26 final : public Mmc3WramOverlay<Gn26> {
public:
    using Mmc3WramOverlay::Mmc3WramOverlay;

    void power() override {
        Mmc3::power();
        outer_ = 0;
    }
    void reset() override { power(); }
    // Solder pad: when connected, the S bit disables PRG-ROM.
    unsigned dip_count() const override { return 1; }

    bool cpu_write(std::uint16_t a, std::uint8_t, std::uint64_t) override {
        if (a < 0x6000 || a >= 0x8000) return false;
        if (overlay_writable()) outer_ = a & 0x0f;
        return true;
    }

    MemoryMapping cpu_mapping(std::uint16_t a, const CartridgeMemory& memory, MemoryOperation op) const override {
        if (a >= 0x8000 && (outer_ & 8) && dip_value()) return {};
        return Mmc3WramOverlay::cpu_mapping(a, memory, op);
    }

    std::size_t prg_index(std::uint16_t a) const override {
        const unsigned outer = (outer_ & 3) << 4;
        if (outer_ & 4) return bank_index(outer | (prg_bank(0x8000, 0x3f) & 0x0e) | ((a >> 13) & 1), 0x2000, a);
        return bank_index(outer | (prg_bank(a, 0x3f) & 0x0f), 0x2000, a);
    }
    std::size_t chr_index(std::uint16_t a) const override {
        const auto bank = chr_bank(a);
        const unsigned a17 = outer_ & 2 ? (outer_ & 1) << 7 : bank & 0x80;
        return bank_index(((outer_ & 2) << 7) | a17 | (bank & 0x7f), 0x400, a);
    }

private:
    void sync_state(StateArchive& state) override {
        Mmc3::sync_state(state);
        state.field(outer_);
        state.valid &= outer_ < 0x10;
    }

    std::uint8_t outer_{};
};

// Mapper 345: L6IN1; selects AxROM or MMC3 PRG banking and one-screen mirroring over 8 KiB CHR-RAM.
class L6in1 final : public Mmc3WramOverlay<L6in1> {
public:
    using Mmc3WramOverlay::Mmc3WramOverlay;

    void power() override {
        Mmc3::power();
        outer_ = 0;
    }
    void reset() override { power(); }

    bool cpu_write(std::uint16_t a, std::uint8_t v, std::uint64_t) override {
        if (a < 0x6000 || a >= 0x8000) return false;
        if (overlay_writable()) outer_ = v;
        return true;
    }

    std::size_t prg_index(std::uint16_t a) const override {
        if (!(outer_ & 0x0c)) return bank_index(((outer_ & 0xc0) >> 4) | (outer_ & 3), 0x8000, a);
        return bank_index(((outer_ & 0xc0) >> 2) | (prg_bank(a, 0x3f) & 0x0f), 0x2000, a);
    }
    Mirror mirror() const override {
        if (outer_ & 0x20) return outer_ & 0x10 ? Mirror::Upper : Mirror::Lower;
        return Mmc3::mirror();
    }

private:
    void sync_state(StateArchive& state) override {
        Mmc3::sync_state(state);
        state.field(outer_);
    }

    std::uint8_t outer_{};
};

// Mapper 348: 830118C; outer bank 3 switches PRG to the GNROM-like layout.
class Bmc830118c final : public Mmc3WramOverlay<Bmc830118c> {
public:
    using Mmc3WramOverlay::Mmc3WramOverlay;

    void power() override {
        Mmc3::power();
        outer_ = 0;
    }
    void reset() override { power(); }

    bool cpu_write(std::uint16_t a, std::uint8_t v, std::uint64_t) override {
        if (a < 0x6000 || a >= 0x8000) return false;
        if (overlay_writable()) outer_ = v & 0x0c;
        return true;
    }

    std::size_t prg_index(std::uint16_t a) const override {
        const unsigned base = outer_ << 2;
        const auto bank = base == 0x30 ? gnrom_prg_bank(a) : prg_bank(a, 0x3f) & 0x0f;
        return bank_index(base | bank, 0x2000, a);
    }
    std::size_t chr_index(std::uint16_t a) const override {
        return bank_index((outer_ << 5) | (chr_bank(a) & 0x7f), 0x400, a);
    }

private:
    void sync_state(StateArchive& state) override {
        Mmc3::sync_state(state);
        state.field(outer_);
        state.valid &= !(outer_ & ~0x0c);
    }

    std::uint8_t outer_{};
};

// Mapper 353: 81-03-05-C; the outer bank, written at $x080, also reroutes mirroring, PRG A17 and CHR-RAM.
class Bmc810305c final : public CloneableMapper<Bmc810305c, Mmc3> {
public:
    using CloneableMapper::CloneableMapper;

    void power() override {
        Mmc3::power();
        outer_ = 0;
    }
    void reset() override { power(); }

    void configure_memory(CartridgeMemory& memory) const override {
        Mmc3::configure_memory(memory);
        if (memory.bytes(MemoryRegion::ChrRam).empty() && memory.bytes(MemoryRegion::ChrNvram).empty())
            memory.add_board_region(MemoryRegion::Board, chr_ram_size, false);
    }

    void write_prg(std::uint16_t a, std::uint8_t value, std::uint64_t cycle) override {
        if ((a & 0x0fff) == 0x0080) outer_ = (a >> 13) & 3;
        else Mmc3::write_prg(a, value, cycle);
    }

    std::size_t prg_index(std::uint16_t a) const override {
        const bool chr_a17 = banks_[0] & 0x80;
        unsigned bank = prg_bank(a, 0x3f) & 0x1f;
        if (outer_ == 2) bank = (bank & 0x0f) | (chr_a17 ? 0x10 : 0);
        else if (outer_ == 3 && !chr_a17)
            bank = a < 0xc000 ? bank & 0x0f : (banks_[6 + ((a >> 13) & 1)] & 0x0f) | 0x10;
        return bank_index((outer_ << 5) | bank, 0x2000, a);
    }
    std::size_t chr_index(std::uint16_t a) const override {
        return bank_index((outer_ << 7) | (chr_bank(a) & 0x7f), 0x400, a);
    }

    MemoryMapping chr_mapping(std::uint16_t a, const CartridgeMemory& memory, MemoryOperation op) const override {
        if (outer_ != 2 || !(banks_[0] & 0x80)) return Mmc3::chr_mapping(a, memory, op);
        for (auto region : {MemoryRegion::ChrRam, MemoryRegion::ChrNvram, MemoryRegion::Board}) {
            const auto size = memory.bytes(region).size();
            if (size) return {region, (a & 0x1fff) % size, MemoryAccess::ReadWrite};
        }
        return {};
    }

    MemoryMapping nametable_mapping(std::uint16_t a, MemoryOperation op) const override {
        if (outer_) return Mmc3::nametable_mapping(a, op);
        return {MemoryRegion::Ciram, bank_index(chr_bank(a & 0x1fff) >> 7, 0x400, a), MemoryAccess::ReadWrite};
    }

private:
    static constexpr std::size_t chr_ram_size = 0x2000;

    void sync_state(StateArchive& state) override {
        Mmc3::sync_state(state);
        state.field(outer_);
        state.valid &= outer_ < 4;
    }

    std::uint8_t outer_{};
};

}

std::span<const MapperRegistration> mmc3_k3006_registrations() {
    static constexpr MapperRegistration entries[]{
        {{339, 0}, "BMC-K-3006", make_mapper<K3006>},
        {{339, 1}, "K-3006 (unmarked PCB)", make_mapper<K3006>},
        {{339, 2}, "Realtec 8058", make_mapper<K3006>},
        {{339, 3}, "K-3091 / GN-16", make_mapper<K3006>},
        {{339, 4}, "GR-002-31", make_mapper<K3006>},
        {{344, 0}, "BMC-GN-26", make_mapper<Gn26>},
        {{345, 0}, "BMC-L6IN1", make_mapper<L6in1>},
        {{348, 0}, "BMC-830118C", make_mapper<Bmc830118c>},
        {{353, 0}, "81-03-05-C (92 Super Mario Family)", make_mapper<Bmc810305c>},
    };
    return entries;
}

}
