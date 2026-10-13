#include "nes/board.hpp"
#include "nes/mapper_registry.hpp"
#include "nes/state_archive.hpp"

namespace nespole::nes {
namespace {

// BMC-K-3046: UNROM multicart with 128 KiB outer bank; submapper 1 has D0-D2 AND conflicts and D3 ROM-wins.
class Mapper336 final : public CloneableMapper<Mapper336> {
public:
    using CloneableMapper::CloneableMapper;
    void power() override { latch_ = 0; }
    void reset() override { power(); }
    bool ram_enabled() const override { return false; }
    Mirror mirror() const override { return hv_mirror(latch_ >> (submapper_ == 2 ? 3 : 5)); }
    std::size_t prg_index(std::uint16_t a) const override {
        const unsigned outer = latch_ & 0x38;
        const unsigned inner = (a & 0x4000) ? 7u : (latch_ & 7u);
        return bank_index(outer | inner, 0x4000, a);
    }
    void write_memory_register(std::uint16_t a, std::uint8_t v, std::uint64_t, CartridgeMemory& memory) override {
        if (a < 0x8000) return;
        if (submapper_ == 1) {
            const auto rom = memory.read(cpu_mapping(a, memory, MemoryOperation::Read), 0xff);
            v = static_cast<std::uint8_t>((v | 0x08u) & rom);
        }
        latch_ = v & 0x3f;
    }

private:
    void sync_state(StateArchive& state) override { state.fields(latch_); }
    std::uint8_t latch_{};
};

// BMC-CTC-12IN1: fixed 8 KiB PRG bank #1 at $6000-$7FFF, outer mode/bank at $8000-$BFFF, inner/CHR-WP at $C000-$FFFF.
class Mapper337 final : public CloneableMapper<Mapper337> {
public:
    using CloneableMapper::CloneableMapper;
    void power() override {
        outer_ = 0;
        inner_ = 0;
        chr_protect_ = false;
    }
    void reset() override { power(); }
    bool ram_enabled() const override { return false; }
    Mirror mirror() const override { return hv_mirror(outer_ >> 5); }
    std::size_t prg_index(std::uint16_t a) const override {
        const unsigned outer = outer_ & 0x18;
        const unsigned mode = outer_ >> 6;
        if (mode == 1) return bank_index((outer | inner_) >> 1, 0x8000, a);
        const unsigned inner = (mode >= 2 && (a & 0x4000)) ? 7u : inner_;
        return bank_index(outer | inner, 0x4000, a);
    }
    MemoryMapping cpu_mapping(std::uint16_t a, const CartridgeMemory& memory, MemoryOperation op) const override {
        if (a >= 0x6000 && a < 0x8000) {
            const auto size = memory.bytes(MemoryRegion::PrgRom).size();
            return size ? MemoryMapping{MemoryRegion::PrgRom, bank_index(1, 0x2000, a) % size, MemoryAccess::Read}
                        : MemoryMapping{};
        }
        return Mapper::cpu_mapping(a, memory, op);
    }
    MemoryMapping chr_mapping(std::uint16_t a, const CartridgeMemory& memory, MemoryOperation op) const override {
        auto mapping = Mapper::chr_mapping(a, memory, op);
        if (chr_write_protected() && mapping.access == MemoryAccess::ReadWrite)
            mapping.access = MemoryAccess::Read;
        return mapping;
    }
    void write_prg(std::uint16_t a, std::uint8_t v, std::uint64_t) override {
        if (a < 0xc000) {
            outer_ = v;
        } else {
            inner_ = v & 7;
            chr_protect_ = (a & 0x2000) != 0;
        }
    }

private:
    bool chr_write_protected() const { return (outer_ >> 6) < 2 || chr_protect_; }
    void sync_state(StateArchive& state) override { state.fields(outer_, inner_, chr_protect_); }
    std::uint8_t outer_{}, inner_{};
    bool chr_protect_{};
};

// BMC-SA005-A: 4-bit address-latch NROM-128 multicart where A3 also selects mirroring (0=H, 1=V).
class Mapper338 final : public CloneableMapper<Mapper338> {
public:
    using CloneableMapper::CloneableMapper;
    void power() override { latch_ = 0; }
    void reset() override { power(); }
    bool ram_enabled() const override { return false; }
    Mirror mirror() const override { return hv_mirror(~(latch_ >> 3)); }
    std::size_t prg_index(std::uint16_t a) const override { return bank_index(latch_ & 0x0f, 0x4000, a); }
    std::size_t chr_index(std::uint16_t a) const override { return bank_index(latch_ & 0x0f, 0x2000, a); }
    void write_prg(std::uint16_t a, std::uint8_t, std::uint64_t) override { latch_ = a & 0x0f; }

private:
    void sync_state(StateArchive& state) override { state.fields(latch_); }
    std::uint8_t latch_{};
};

// BMC-K-3036: address/data latch supporting UNROM (data inner) and NROM-128 (address inner); A5-A0 == $25 sets H.
class Mapper340 final : public CloneableMapper<Mapper340> {
public:
    using CloneableMapper::CloneableMapper;
    void power() override {
        addr_ = 0;
        data_ = 0;
    }
    void reset() override { power(); }
    bool ram_enabled() const override { return false; }
    Mirror mirror() const override { return addr_ == 0x25 ? Mirror::Horizontal : Mirror::Vertical; }
    std::size_t prg_index(std::uint16_t a) const override {
        const unsigned outer = addr_ & 0x18;
        if (addr_ & 0x20) return bank_index(outer | (addr_ & 7), 0x4000, a);
        const unsigned inner = (a & 0x4000) ? 7u : (data_ & 7u);
        return bank_index(outer | inner, 0x4000, a);
    }
    void write_prg(std::uint16_t a, std::uint8_t v, std::uint64_t) override {
        addr_ = a & 0x3f;
        data_ = v & 7;
    }

private:
    void sync_state(StateArchive& state) override { state.fields(addr_, data_); }
    std::uint8_t addr_{}, data_{};
};

// BMC-TJ-03: 4-in-1 address-latch NROM-128 multicart (A10-A8 bank, A1 mirroring).
class Mapper341 final : public CloneableMapper<Mapper341> {
public:
    using CloneableMapper::CloneableMapper;
    void power() override { latch_ = 0; }
    void reset() override { power(); }
    bool ram_enabled() const override { return false; }
    Mirror mirror() const override { return hv_mirror(latch_ >> 1); }
    std::size_t prg_index(std::uint16_t a) const override { return bank_index((latch_ >> 8) & 7, 0x4000, a); }
    std::size_t chr_index(std::uint16_t a) const override { return bank_index((latch_ >> 8) & 7, 0x2000, a); }
    void write_prg(std::uint16_t a, std::uint8_t, std::uint64_t) override { latch_ = a & 0x0702; }

private:
    void sync_state(StateArchive& state) override { state.fields(latch_); }
    std::uint16_t latch_{};
};

// BMC-G-146: address-latch NROM-256 / NROM-128 / UNROM-like multicart with unbanked CHR-RAM.
class Mapper349 final : public CloneableMapper<Mapper349> {
public:
    using CloneableMapper::CloneableMapper;
    void power() override { latch_ = 0; }
    void reset() override { power(); }
    bool ram_enabled() const override { return false; }
    Mirror mirror() const override { return hv_mirror(latch_ >> 7); }
    std::size_t prg_index(std::uint16_t a) const override {
        const unsigned bank = latch_ & 0x3f;
        const bool unrom = (latch_ & 0x800) != 0;
        const bool s = (latch_ & 0x40) != 0;
        if (unrom) {
            const unsigned page = (a & 0x4000) ? ((bank & 0x38) | 7u) : (bank | (s ? 1u : 0u));
            return bank_index(page, 0x4000, a);
        }
        if (s) return bank_index(bank, 0x4000, a);
        return bank_index(bank >> 1, 0x8000, a);
    }
    void write_prg(std::uint16_t a, std::uint8_t, std::uint64_t) override { latch_ = a & 0x08ff; }

private:
    void sync_state(StateArchive& state) override { state.fields(latch_); }
    std::uint16_t latch_{};
};

}

std::span<const MapperRegistration> bmc_outer_latch_registrations() {
    static constexpr MapperRegistration entries[]{
        {{336, 0}, "BMC-K-3046", make_mapper<Mapper336>},
        {{336, 1}, "BMC-K-3046 (M1K30)", make_mapper<Mapper336>},
        {{336, 2}, "BMC-K-3046 (YH-218)", make_mapper<Mapper336>},
        {{337, 0}, "BMC-CTC-12IN1", make_mapper<Mapper337>},
        {{338, 0}, "BMC-SA005-A", make_mapper<Mapper338>},
        {{340, 0}, "BMC-K-3036", make_mapper<Mapper340>},
        {{341, 0}, "BMC-TJ-03", make_mapper<Mapper341>},
        {{349, 0}, "BMC-G-146", make_mapper<Mapper349>},
    };
    return entries;
}

}
