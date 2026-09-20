#include "nes/address_latch.hpp"
#include "nes/board.hpp"
#include "nes/mapper_registry.hpp"
#include "nes/mmc3.hpp"
#include "nes/vrc2_vrc4.hpp"
#include "nes/state_archive.hpp"

namespace nespole::nes {
namespace {

class Caltron final : public CloneableMapper<Caltron> {
public:
    using CloneableMapper::CloneableMapper;

    void power() override { reset(); }
    void reset() override { outer_ = inner_ = 0; }

    Mirror mirror() const override { return hv_mirror(outer_ >> 5); }
    bool ram_enabled() const override { return false; }
    bool bus_conflicts() const override { return outer_ & 4; }

    std::size_t prg_index(std::uint16_t a) const override {
        return bank_index(outer_ & 7, 0x8000, a);
    }

    std::size_t chr_index(std::uint16_t a) const override {
        return bank_index(((outer_ >> 1) & 0x0c) | inner_, 0x2000, a);
    }

    void write_memory_register(std::uint16_t a, std::uint8_t value, std::uint64_t, CartridgeMemory&) override {
        if ((a & 0xf800) == 0x6000) outer_ = a & 0x3f;
        else if (a >= 0x8000 && (outer_ & 4)) inner_ = value & 3;
    }

protected:
    void sync_state(StateArchive& state) override {
        state.fields(outer_, inner_);
        state.valid &= outer_ < 0x40 && inner_ < 4;
    }

private:
    std::uint8_t outer_{}, inner_{};
};

template<class Board>
class NtdecChrRamBoard : public CloneableMapper<Board> {
public:
    using CloneableMapper<Board>::CloneableMapper;

    bool accepts_memory_layout(const RomHeader& header) const override {
        return Mapper::accepts_memory_layout(header) && !header.chr_rom_size;
    }

    MemoryMapping cpu_mapping(std::uint16_t a, const CartridgeMemory&, MemoryOperation) const override {
        // Out-of-range addresses are unpopulated sockets, not mirrored ROM.
        if (a < 0x8000) return {};
        return {MemoryRegion::PrgRom, this->prg_index(a)};
    }

    MemoryMapping chr_mapping(std::uint16_t a, const CartridgeMemory& memory, MemoryOperation op) const override {
        auto mapping = Mapper::chr_mapping(a, memory, op);
        if (chr_protected()) mapping.access = MemoryAccess::Read;
        return mapping;
    }

private:
    virtual bool chr_protected() const = 0;
};

class Powerful final : public NtdecChrRamBoard<Powerful> {
public:
    using NtdecChrRamBoard::NtdecChrRamBoard;

    void power() override { reset(); }
    void reset() override { latch_ = 0; }

    Mirror mirror() const override { return hv_mirror(latch_ & 1); }

    std::size_t prg_index(std::uint16_t a) const override {
        auto bank = (latch_ >> 2) & (submapper_ ? 0x7f : 0xff);
        if (latch_ & 2) bank = (bank & ~1) | ((a >> 14) & 1);
        return bank_index(bank, 0x4000, a);
    }

    void write_prg(std::uint16_t a, std::uint8_t, std::uint64_t) override { latch_ = a & 0x7ff; }

protected:
    void sync_state(StateArchive& state) override {
        state.field(latch_);
        state.valid &= latch_ < 0x800;
    }

private:
    bool chr_protected() const override { return latch_ & (submapper_ ? 0x200 : 0x400); }

    std::uint16_t latch_{};
};

class SuperGun final : public CloneableMapper<SuperGun> {
public:
    using CloneableMapper::CloneableMapper;

    void power() override { latch_ = 0; }
    bool ram_enabled() const override { return false; }
    bool accepts_memory_layout(const RomHeader& header) const override {
        return header.prg_rom_size && header.prg_rom_size % 0x4000 == 0;
    }

    std::size_t prg_index(std::uint16_t a) const override {
        return bank_index(a < 0xc000 ? latch_ >> 2 : prg_size_ / 0x4000 - 1, 0x4000, a);
    }

    std::size_t chr_index(std::uint16_t a) const override { return bank_index(latch_ & 3, 0x2000, a); }
    void write_prg(std::uint16_t a, std::uint8_t, std::uint64_t) override { latch_ = a & 0x0f; }

protected:
    void sync_state(StateArchive& state) override {
        state.field(latch_);
        state.valid &= latch_ < 0x10;
    }

private:
    std::uint8_t latch_{};
};

class Ntdec112 final : public CloneableMapper<Ntdec112> {
public:
    explicit Ntdec112(const RomHeader& header) : CloneableMapper(header) { power(); }

    void power() override {
        banks_ = {0, 1, 0, 2, 4, 5, 6, 7};
        select_ = chr_a18_ = 0;
        horizontal_ = false;
    }

    Mirror mirror() const override { return hv_mirror(horizontal_); }
    bool legacy_work_ram() const override { return true; }
    bool accepts_memory_layout(const RomHeader& header) const override {
        return Mapper::accepts_memory_layout(header) && header.prg_rom_size >= 0x4000;
    }

    std::size_t prg_index(std::uint16_t a) const override {
        const unsigned slot = (a - 0x8000) >> 13;
        return bank_index(slot < 2 ? banks_[slot] : prg_size_ / 0x2000 - (4 - slot), 0x2000, a);
    }

    std::size_t chr_index(std::uint16_t a) const override {
        const unsigned slot = a >> 10;
        if (slot < 4) return bank_index(banks_[2 + (slot >> 1)] >> 1, 0x800, a);
        return bank_index(banks_[slot] | ((chr_a18_ & (1u << slot)) ? 0x100 : 0), 0x400, a);
    }

    void write_prg(std::uint16_t a, std::uint8_t value, std::uint64_t) override {
        switch (a & 0xe001) {
        case 0x8000: select_ = value & 7; break;
        case 0xa000: banks_[select_] = value; break;
        case 0xc000: chr_a18_ = value & 0xf0; break;
        case 0xe000: horizontal_ = value & 1; break;
        }
    }

protected:
    void sync_state(StateArchive& state) override {
        state.fields(banks_, select_, chr_a18_, horizontal_);
        state.valid &= select_ < 8 && !(chr_a18_ & 0x0f);
    }

private:
    std::array<std::uint8_t, 8> banks_{};
    std::uint8_t select_{}, chr_a18_{};
    bool horizontal_{};
};

class NtdecFiveInOne final : public CloneableMapper<NtdecFiveInOne> {
public:
    using CloneableMapper::CloneableMapper;

    void power() override { latch_ = 0; }
    Mirror mirror() const override { return hv_mirror(latch_); }
    bool ram_enabled() const override { return false; }

    std::size_t prg_index(std::uint16_t a) const override {
        auto bank = (latch_ >> 4) & 7;
        if (latch_ & 0x80) bank = (bank & ~1) | ((a >> 14) & 1);
        return bank_index(bank, 0x4000, a);
    }
    std::size_t chr_index(std::uint16_t a) const override { return bank_index((latch_ >> 1) & 7, 0x2000, a); }
    void write_prg(std::uint16_t a, std::uint8_t, std::uint64_t) override { latch_ = a & 0xff; }

protected:
    void sync_state(StateArchive& state) override { state.field(latch_); }

private:
    std::uint8_t latch_{};
};

class Tc112 final : public CloneableMapper<Tc112> {
public:
    explicit Tc112(const RomHeader& header) : CloneableMapper(header) { power(); }

    void power() override {
        chr_.fill(0);
        prg_ = 0;
        mirror_ = initial_mirror_;
    }

    Mirror mirror() const override { return mirror_; }
    bool ram_enabled() const override { return false; }
    bool accepts_memory_layout(const RomHeader& header) const override {
        return Mapper::accepts_memory_layout(header) && header.prg_rom_size >= 0x6000;
    }

    std::size_t prg_index(std::uint16_t a) const override {
        const unsigned slot = (a - 0x8000) >> 13;
        return bank_index(slot == 0 ? prg_ : prg_size_ / 0x2000 - (4 - slot), 0x2000, a);
    }

    std::size_t chr_index(std::uint16_t a) const override {
        if (a < 0x1000) return bank_index(chr_[0], 0x1000, a);
        return bank_index(chr_[(a >> 11) - 1], 0x800, a);
    }

    void write_memory_register(std::uint16_t a, std::uint8_t value, std::uint64_t, CartridgeMemory&) override {
        switch (a & 0xe007) {
        case 0x6000: chr_[0] = value >> 2; break;
        case 0x6001: chr_[1] = value >> 1; break;
        case 0x6002: chr_[2] = value >> 1; break;
        case 0x6003: prg_ = value & 0x1f; break;
        case 0x6004: mirror_ = hv_mirror(value); break;
        }
    }

protected:
    void sync_state(StateArchive& state) override {
        state.fields(chr_, prg_, mirror_);
        state.valid &= chr_[0] < 64 && chr_[1] < 128 && chr_[2] < 128 &&
                       prg_ < 32 && (mirror_ == initial_mirror_ || mirror_ == Mirror::Horizontal ||
                                     mirror_ == Mirror::Vertical);
    }

private:
    std::array<std::uint8_t, 3> chr_{};
    std::uint8_t prg_{};
    Mirror mirror_{};
};

class N625092 final : public NtdecChrRamBoard<N625092> {
public:
    using NtdecChrRamBoard::NtdecChrRamBoard;

    void power() override { reset(); }
    void reset() override { mode_ = inner_ = 0; }
    Mirror mirror() const override { return hv_mirror(mode_ & 1); }

    std::size_t prg_index(std::uint16_t a) const override {
        const auto outer = ((mode_ >> 2) & 0x38) | ((mode_ >> (submapper_ ? 2 : 3)) & 0x40);
        unsigned bank = inner_ & 7;
        const bool wide = mode_ & 2;
        const bool unrom = submapper_ ? mode_ & 0x200 : wide && (mode_ & 0x100);
        if (unrom) {
            if (a >= 0xc000) bank = 7;
        } else if (wide) {
            bank = (bank & ~1u) | ((a >> 14) & 1);
        }
        return bank_index(outer | bank, 0x4000, a);
    }

    void write_prg(std::uint16_t a, std::uint8_t, std::uint64_t) override {
        if (a < 0xc000) mode_ = a & 0x7ff;
        else inner_ = a & 0xf;
    }

protected:
    void sync_state(StateArchive& state) override {
        state.fields(mode_, inner_);
        state.valid &= mode_ < 0x800 && inner_ < 16;
    }

private:
    bool chr_protected() const override { return submapper_ ? mode_ & 0x400 : inner_ & 8; }

    std::uint16_t mode_{};
    std::uint8_t inner_{};
};

class Ntd03 final : public AddressLatch<Ntd03> {
public:
    using AddressLatch::AddressLatch;

    void reset() override { power(); }
    Mirror mirror() const override { return hv_mirror(latch_ >> 10); }

    std::size_t prg_index(std::uint16_t a) const override {
        const auto outer = (latch_ >> 10) & 0x1e;
        const auto inner = ((latch_ & 0x80) ? latch_ >> 6 : a >> 14) & 1;
        return bank_index(outer | inner, 0x4000, a);
    }

    std::size_t chr_index(std::uint16_t a) const override {
        return bank_index(((latch_ >> 5) & 0x18) | (latch_ & 7), 0x2000, a);
    }
};

class Tf1201 final : public CloneableMapper<Tf1201, Vrc2Vrc4> {
public:
    explicit Tf1201(const RomHeader& header) : CloneableMapper(header, VrcBoard{
        .pins = {0x02, 0x01}, .chip = VrcChip::Vrc4, .irq_wiring = VrcIrqWiring::ClearOnly,
    }) {}

    void power() override { reset(); }
};

class Ntdec2779 final : public AddressLatch<Ntdec2779> {
public:
    using AddressLatch::AddressLatch;

    void reset() override { power(); }
    bool accepts_memory_layout(const RomHeader& header) const override {
        return header.prg_rom_size >= 0x4000 && header.prg_rom_size % 0x4000 == 0 && !header.chr_rom_size;
    }
    Mirror mirror() const override { return hv_mirror(latch_); }
    std::size_t prg_index(std::uint16_t a) const override { return bank_index((latch_ >> 1) & 7, 0x4000, a); }
};

class CaltronNine final : public CloneableMapper<CaltronNine> {
public:
    using CloneableMapper::CloneableMapper;

    void power() override { reset(); }
    void reset() override { prg_outer_ = chr_outer_ = inner_ = 0; }
    bool ram_enabled() const override { return false; }
    Mirror mirror() const override { return hv_mirror(prg_outer_); }

    std::size_t prg_index(std::uint16_t a) const override {
        if (!(chr_outer_ & 2)) return bank_index(prg_outer_ >> 3, 0x8000, a);
        return bank_index((prg_outer_ >> 2) | (a < 0xc000 ? inner_ >> 2 : 3), 0x4000, a);
    }

    std::size_t chr_index(std::uint16_t a) const override {
        return bank_index(((chr_outer_ >> 1) & 0x1c) | (inner_ & 3), 0x2000, a);
    }

    void write_prg(std::uint16_t a, std::uint8_t, std::uint64_t) override {
        if (a < 0x9000) prg_outer_ = a & 0x79;
        else if (a < 0xa000) chr_outer_ = a & 0x3a;
        else inner_ = a & 0x0f;
    }

private:
    void sync_state(StateArchive& state) override {
        state.fields(prg_outer_, chr_outer_, inner_);
        state.valid &= !(prg_outer_ & ~0x79) && !(chr_outer_ & ~0x3a) && inner_ < 16;
    }

    std::uint8_t prg_outer_{}, chr_outer_{}, inner_{};
};

class Th2348 final : public CloneableMapper<Th2348> {
public:
    using CloneableMapper::CloneableMapper;

    void power() override { reset(); }
    void reset() override { outer_ = inner_ = 0; }
    bool ram_enabled() const override { return false; }
    bool bus_conflicts() const override { return true; }
    bool accepts_memory_layout(const RomHeader& header) const override {
        return header.prg_rom_size >= 0x4000 && header.prg_rom_size % 0x4000 == 0 && !header.chr_rom_size;
    }
    Mirror mirror() const override { return hv_mirror(outer_ >> 3); }

    std::size_t prg_index(std::uint16_t a) const override {
        return bank_index(((outer_ & 7) << 3) | (a < 0xc000 ? inner_ : 7), 0x4000, a);
    }

    void write_memory_register(std::uint16_t a, std::uint8_t value, std::uint64_t cycle,
                               CartridgeMemory& memory) override {
        if ((a & 0xf000) == 0x5000) outer_ = a & 0xf;
        else Mapper::write_memory_register(a, value, cycle, memory);
    }

    void write_prg(std::uint16_t, std::uint8_t value, std::uint64_t) override { inner_ = value & 7; }

private:
    void sync_state(StateArchive& state) override {
        state.fields(outer_, inner_);
        state.valid &= outer_ < 16 && inner_ < 8;
    }

    std::uint8_t outer_{}, inner_{};
};

class N625836 final : public CloneableMapper<N625836, Mmc3> {
public:
    explicit N625836(const RomHeader& header) : CloneableMapper(header, IrqRevision::Ax5202p) {}

    void power() override { reset(); }
    void reset() override {
        Mmc3::power();
        banks_ = {0, 2, 4, 5, 6, 7, 0, 1};
        mode_ = outer_ = 0;
    }

    bool cpu_write(std::uint16_t a, std::uint8_t value, std::uint64_t) override {
        if ((a & 0xe100) != 0x4100) return false;
        outer_ = a & 0x27;
        mode_ = value & 0x1f;
        return true;
    }

    std::size_t prg_index(std::uint16_t a) const override {
        if (mode_ & 1) {
            auto bank = (outer_bank() << 3) | (mode_ >> 2);
            if (mode_ & 2) bank = (bank & ~1u) | ((a >> 14) & 1);
            return bank_index(bank, 0x4000, a);
        }
        const unsigned mask = (outer_ & 1) ? 0x1f : 0x0f;
        return bank_index(((outer_bank() << 4) & ~mask) | (prg_bank(a, mask) & mask), 0x2000, a);
    }

    std::size_t chr_index(std::uint16_t a) const override {
        const unsigned mask = (outer_ & 2) ? 0xff : 0x7f;
        return bank_index(((outer_bank() << 7) & ~mask) | (chr_bank(a) & mask), 0x400, a);
    }

private:
    unsigned outer_bank() const { return ((outer_ >> 4) & 2) | ((outer_ >> 2) & 1); }

    void sync_state(StateArchive& state) override {
        Mmc3::sync_state(state);
        state.fields(mode_, outer_);
        state.valid &= mode_ < 0x20 && !(outer_ & ~0x27);
    }

    std::uint8_t mode_{}, outer_{};
};

}

std::span<const MapperRegistration> ntdec_registrations() {
    static constexpr MapperRegistration entries[]{
        {{41, 0}, "Caltron 6-in-1", make_mapper<Caltron>},
        {{63, 0}, "NTDEC TH2291-3 / CH-011", make_mapper<Powerful>},
        {{63, 1}, "NTDEC 82AB", make_mapper<Powerful>},
        {{81, 0}, "NTDEC N715021", make_mapper<SuperGun>},
        {{112, 0}, "NTDEC 112", make_mapper<Ntdec112>},
        {{174, 0}, "NTDEC 5-in-1", make_mapper<NtdecFiveInOne>},
        {{193, 0}, "NTDEC TC-112", make_mapper<Tc112>},
        {{221, 0}, "NTDEC N625092", make_mapper<N625092>},
        {{221, 1}, "NTDEC N625092 (variant)", make_mapper<N625092>},
        {{290, 0}, "Asder NTD-03 / 20-in-1", make_mapper<Ntd03>},
        {{298, 0}, "NTDEC TF1201 (unlicensed Lethal Weapon)", make_mapper<Tf1201>},
        {{385, 0}, "NTDEC 2779", make_mapper<Ntdec2779>},
        {{389, 0}, "Caltron 9-in-1", make_mapper<CaltronNine>},
        {{437, 0}, "NTDEC TH2348", make_mapper<Th2348>},
        {{455, 0}, "NTDEC N625836", make_mapper<N625836>},
    };
    return entries;
}

}
