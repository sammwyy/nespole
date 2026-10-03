#include "nes/board.hpp"
#include "nes/mapper_registry.hpp"
#include "nes/mmc3_wram_overlay.hpp"
#include "nes/state_archive.hpp"

namespace nespole::nes {
namespace {

template<class Board, unsigned Bits, bool AddressLatched>
class OuterLatch : public Mmc3WramOverlay<Board> {
public:
    explicit OuterLatch(const RomHeader& header, Mmc3::IrqRevision revision = Mmc3::IrqRevision::Standard)
        : Mmc3WramOverlay<Board>(header, revision) { power(); }

    void power() override {
        Mmc3::power();
        Mmc3::write_prg(0xa001, 0, 0);
        outer_ = 0;
    }
    void reset() override { power(); }

    bool cpu_write(std::uint16_t a, std::uint8_t value, std::uint64_t) override {
        if ((a & 0xe000) != 0x6000) return false;
        if (this->overlay_writable()) outer_ = (AddressLatched ? a : value) & Bits;
        return true;
    }

protected:
    void sync_state(StateArchive& state) override {
        Mmc3::sync_state(state);
        state.field(outer_);
        state.valid &= !(outer_ & ~Bits);
    }

    std::uint8_t outer_{};
};

class Bmc810431c final : public OuterLatch<Bmc810431c, 0x0f, false> {
public:
    using OuterLatch::OuterLatch;

    std::size_t prg_index(std::uint16_t a) const override {
        const unsigned mask = outer_ & 8 ? 0x1f : 0x0f;
        const unsigned base = (outer_ & 7) << 4;
        return bank_index((base & ~mask) | (prg_bank(a, 0x3f) & mask), 0x2000, a);
    }
    std::size_t chr_index(std::uint16_t a) const override {
        const unsigned mask = outer_ & 8 ? 0xff : 0x7f;
        const unsigned base = (outer_ & 7) << 7;
        return bank_index((base & ~mask) | (chr_bank(a) & mask), 0x400, a);
    }
};

class K3102 final : public OuterLatch<K3102, 0xff, true> {
public:
    explicit K3102(const RomHeader& header) : OuterLatch(header, IrqRevision::Ax5202p) {}

    unsigned dip_count() const override { return 5; }

    std::size_t prg_index(std::uint16_t a) const override {
        if (outer_ & (submapper_ == 1 ? 0x80 : 0x20)) a = (a & ~0x1f) | dip_value();
        const unsigned bank = outer_ & 0x0f;
        return outer_ & (submapper_ == 1 ? 0x08 : 0x10)
            ? bank_index(bank >> 1, 0x8000, a)
            : bank_index(bank, 0x4000, a);
    }
    std::size_t chr_index(std::uint16_t a) const override {
        return bank_index(((outer_ & 0xf8) << 4) | (chr_bank(a) & 0x7f), 0x400, a);
    }
};

class K3101 final : public OuterLatch<K3101, 0xb7, true> {
public:
    using OuterLatch::OuterLatch;

    unsigned dip_count() const override { return 1; }

    MemoryMapping cpu_mapping(std::uint16_t a, const CartridgeMemory& memory, MemoryOperation op) const override {
        if (a >= 0x8000 && (outer_ & 0x80) && dip_value()) return {};
        return OuterLatch::cpu_mapping(a, memory, op);
    }

    std::size_t prg_index(std::uint16_t a) const override {
        unsigned bank = prg_bank(a, 0x3f);
        if (outer_ & 0x20) {
            bank = prg_bank(a & ~0x4000, 0x3f);
            if (outer_ & 0x10) bank = (bank & ~2u) | ((a >> 13) & 2);
        }
        return bank_index(((outer_ & 3) << 4) | (bank & 0x0f), 0x2000, a);
    }

    std::size_t chr_index(std::uint16_t a) const override {
        const auto chip_address = (a & 0x1000) | ((a & 0x0800) ? 0x0c00 : 0);
        return bank_index(chr_bank(chip_address), 0x800, a);
    }

    void configure_memory(CartridgeMemory& memory) const override {
        const auto size = memory.bytes(MemoryRegion::ChrRam).size() + memory.bytes(MemoryRegion::ChrNvram).size();
        if (size < 0x2000) memory.add_board_region(MemoryRegion::Board, 0x2000 - size, false);
    }

    MemoryMapping chr_mapping(std::uint16_t a, const CartridgeMemory& memory, MemoryOperation op) const override {
        if (outer_ & 4)
            return memory.bytes(MemoryRegion::ChrRom).empty() ? MemoryMapping{} : Mmc3::chr_mapping(a, memory, op);
        std::size_t offset = a & 0x1fff;
        for (auto region : {MemoryRegion::ChrRam, MemoryRegion::ChrNvram, MemoryRegion::Board}) {
            const auto size = memory.bytes(region).size();
            if (offset < size) return {region, offset, MemoryAccess::ReadWrite};
            offset -= size;
        }
        return {};
    }
};

class Bmc472 final : public CloneableMapper<Bmc472, Mmc3> {
public:
    using CloneableMapper::CloneableMapper;

    void power() override {
        Mmc3::power();
        outer_ = 0;
    }
    void reset() override { power(); }
    bool legacy_work_ram() const override { return false; }
    Mirror mirror() const override { return hv_mirror(outer_ >> 7); }

    std::size_t prg_index(std::uint16_t a) const override {
        if (!(outer_ & 0x20)) return bank_index(outer_ & 0x1f, 0x4000, a);
        const unsigned mask = outer_ & 0x40 ? 0x0f : 3;
        return bank_index(((outer_ << 1) & 0x7c & ~mask) | (prg_bank(a, 0x3f) & mask), 0x2000, a);
    }
    std::size_t chr_index(std::uint16_t a) const override {
        const auto chip_address = (a & 0x1000) | ((a >> 1) & 0x0400);
        const auto bank = chr_bank(chip_address);
        if (outer_ & 0x40) return bank_index(0x100 | bank, 0x800, a);
        return bank_index(bank >> 2, 0x2000, a);
    }

    void write_prg(std::uint16_t a, std::uint8_t value, std::uint64_t cycle) override {
        if ((a & 0xf000) == 0x9000) {
            outer_ = value;
        } else {
            if ((a & 0xe001) == 0x8000) value &= 0x3f;
            Mmc3::write_prg(a, value, cycle);
        }
    }

private:
    void sync_state(StateArchive& state) override {
        Mmc3::sync_state(state);
        state.field(outer_);
    }

    std::uint8_t outer_{};
};

class HenggeFk206Jg final : public Mmc3WramOverlay<HenggeFk206Jg> {
public:
    explicit HenggeFk206Jg(const RomHeader& header) : Mmc3WramOverlay(header, IrqRevision::Ax5202p) {}

    void power() override {
        Mmc3::power();
        banks_ = {0, 2, 4, 5, 6, 7, 0, 1};
        Mmc3::write_prg(0xa000, 0, 0);
        reset();
    }

    void reset() override {
        outer_ = 0;
        clear_irq();
    }

    unsigned dip_count() const override { return 8; }

    CpuBusValue cpu_peek(std::uint16_t a, CpuBusValue mapped) const override {
        if ((a & 0xe000) == 0x6000) return {std::uint8_t(dip_value()), 0xff};
        return mapped;
    }

    bool cpu_write(std::uint16_t a, std::uint8_t value, std::uint64_t) override {
        if ((a & 0xe000) != 0x6000) return false;
        if (!ram_write_protected()) outer_ = value & 0xf0;
        return true;
    }

    std::size_t prg_index(std::uint16_t a) const override {
        return bank_index(outer_ | (prg_bank(a, 0x0f) & 0x0f), 0x2000, a);
    }

    std::size_t chr_index(std::uint16_t a) const override {
        const unsigned mask = outer_ & 0x20 ? 0x7f : 0xff;
        const unsigned base = (outer_ << 3) & ~mask;
        return bank_index(base | (chr_bank(a) & mask), 0x400, a);
    }

private:
    void sync_state(StateArchive& state) override {
        Mmc3::sync_state(state);
        state.field(outer_);
        state.valid &= !(outer_ & 0x0f);
    }

    std::uint8_t outer_{};
};

class Kj01a18 final : public CloneableMapper<Kj01a18, Mmc3> {
public:
    explicit Kj01a18(const RomHeader& header) : CloneableMapper(header) { power(); }

    void power() override {
        Mmc3::power();
        Mmc3::write_prg(0xa001, 0, 0);
        outer_.fill(0);
    }
    void reset() override { power(); }

    std::size_t prg_index(std::uint16_t a) const override {
        if (!(outer_[0] & 0x20)) return bank_index(0x3f, 0x2000, a);
        const unsigned mask = (2u << (outer_[0] & 7)) - 1;
        const unsigned base = outer_[1] | (outer_[2] << 8);
        return bank_index((base & ~mask) | (prg_bank(a, 0xff) & mask), 0x2000, a);
    }
    std::size_t chr_index(std::uint16_t a) const override {
        return outer_[0] & 0x80 ? Mmc3::chr_index(a) : bank_index(outer_[3], 0x2000, a);
    }

    void write_memory_register(std::uint16_t a, std::uint8_t value, std::uint64_t cycle,
                               CartridgeMemory& memory) override {
        if ((a & 0xf800) == 0x4800) {
            constexpr std::array masks{0xe7, 0xff, 0x0f, 0x1f};
            outer_[a & 3] = value & masks[a & 3];
        } else {
            Mmc3::write_memory_register(a, value, cycle, memory);
        }
    }
    void write_prg(std::uint16_t a, std::uint8_t value, std::uint64_t cycle) override {
        if (!(outer_[0] & 0x40)) Mmc3::write_prg(a, value, cycle);
    }

private:
    unsigned prg_register_mask() const override { return 0xff; }

    void sync_state(StateArchive& state) override {
        Mmc3::sync_state(state);
        state.field(outer_);
        state.valid &= !(outer_[0] & ~0xe7) && outer_[2] <= 0x0f && outer_[3] <= 0x1f;
    }

    std::array<std::uint8_t, 4> outer_{};
};

}

std::span<const MapperRegistration> mmc3_k3102_registrations() {
    static constexpr MapperRegistration entries[]{
        {{457, 0}, "810431C", make_mapper<Bmc810431c>},
        {{458, 0}, "K-3102", make_mapper<K3102>},
        {{458, 1}, "GN-23", make_mapper<K3102>},
        {{460, 0}, "FC-29-40 / K-3101", make_mapper<K3101>},
        {{467, 0}, "47-2", make_mapper<Bmc472>},
        {{472, 0}, "Hengge FK-206 JG", make_mapper<HenggeFk206Jg>},
        {{473, 0}, "KJ01A-18", make_mapper<Kj01a18>},
    };
    return entries;
}

}
