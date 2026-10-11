#include "nes/address_latch.hpp"
#include "nes/board.hpp"
#include "nes/mapper_registry.hpp"
#include "nes/state_archive.hpp"

namespace nespole::nes {
namespace {

template<std::size_t PrgBankSize>
class ResetNrom final : public CloneableMapper<ResetNrom<PrgBankSize>> {
public:
    explicit ResetNrom(const RomHeader& header)
        : CloneableMapper<ResetNrom<PrgBankSize>>(header),
          games_(PrgBankSize == 0x4000 ? 4 : header.prg_rom_size / PrgBankSize) {}

    bool accepts_memory_layout(const RomHeader& header) const override {
        return header.prg_rom_size >= PrgBankSize && header.prg_rom_size % PrgBankSize == 0;
    }

    void power() override { game_ = 0; }
    void reset() override { game_ = (game_ + 1) % games_; }
    std::size_t prg_index(std::uint16_t a) const override { return bank_index(game_, PrgBankSize, a); }
    std::size_t chr_index(std::uint16_t a) const override { return bank_index(game_, 0x2000, a); }

private:
    void sync_state(StateArchive& state) override {
        state.field(game_);
        state.valid &= game_ < games_;
    }

    std::size_t games_;
    std::uint32_t game_{};
};

class ContraMulticart final : public CloneableMapper<ContraMulticart> {
public:
    using CloneableMapper::CloneableMapper;

    void power() override {
        contra_ = true;
        latch_ = 0;
    }
    void reset() override {
        contra_ = !contra_;
        latch_ = 0;
    }

    std::size_t prg_index(std::uint16_t a) const override {
        if (contra_) return bank_index(a < 0xc000 ? latch_ & 7 : 7, 0x4000, a);
        const unsigned bank = 8 + (latch_ & 0x1f);
        return latch_ & 0x20 ? bank_index(bank, 0x4000, a) : bank_index(bank >> 1, 0x8000, a);
    }

    Mirror mirror() const override { return contra_ || (latch_ & 0x40) ? Mirror::Vertical : Mirror::Horizontal; }
    void write_prg(std::uint16_t, std::uint8_t value, std::uint64_t) override { latch_ = value; }

private:
    void sync_state(StateArchive& state) override { state.fields(contra_, latch_); }

    bool contra_{true};
    std::uint8_t latch_{};
};

class Reset42In1 final : public CloneableMapper<Reset42In1> {
public:
    using CloneableMapper::CloneableMapper;

    void power() override {
        upper_ = false;
        latch_ = 0;
    }
    void reset() override {
        upper_ = !upper_;
        latch_ = 0;
    }

    std::size_t prg_index(std::uint16_t a) const override {
        const unsigned bank = (upper_ ? 0x20 : 0) | (latch_ & 0x1f);
        return latch_ & 0x20 ? bank_index(bank, 0x4000, a) : bank_index(bank >> 1, 0x8000, a);
    }

    Mirror mirror() const override {
        constexpr Mirror modes[] = {Mirror::Lower, Mirror::Vertical, Mirror::Horizontal, Mirror::Upper};
        return modes[latch_ >> 6];
    }
    void write_prg(std::uint16_t, std::uint8_t value, std::uint64_t) override { latch_ = value; }

private:
    void sync_state(StateArchive& state) override { state.fields(upper_, latch_); }

    bool upper_{};
    std::uint8_t latch_{};
};

class T3h53 final : public AddressLatch<T3h53> {
public:
    using AddressLatch::AddressLatch;

    void reset() override { power(); }
    unsigned dip_count() const override { return 2; }
    std::size_t prg_index(std::uint16_t a) const override {
        const unsigned bank = (latch_ >> 4) & 7;
        return latch_ & 0x80 ? bank_index(bank, 0x4000, a) : bank_index(bank >> 1, 0x8000, a);
    }
    std::size_t chr_index(std::uint16_t a) const override { return bank_index(latch_ & 7, 0x2000, a); }
    Mirror mirror() const override { return hv_mirror(latch_ >> 3); }

    CpuBusValue cpu_peek(std::uint16_t a, CpuBusValue mapped) const override {
        if (a >= 0x8000 && (latch_ & 0x100)) return {static_cast<std::uint8_t>(dip_value()), 3};
        return mapped;
    }

    void write_prg(std::uint16_t a, std::uint8_t v, std::uint64_t cycle) override {
        if (!(latch_ & 0x200)) AddressLatch::write_prg(a, v, cycle);
    }
};

class GoldenGame final : public AddressLatch<GoldenGame> {
public:
    using AddressLatch::AddressLatch;

    void power() override {
        clear_latches();
        unrom_ = false;
    }
    void reset() override {
        clear_latches();
        if (unrom_size()) unrom_ = !unrom_;
    }

    std::size_t prg_index(std::uint16_t a) const override {
        if (unrom_) {
            const unsigned bank = a < 0xc000 ? data_ & 7 : 7;
            return golden_size() + bank_index(bank, 0x4000, a);
        }
        const auto page = golden_page();
        unsigned bank = (page << 1) | (latch_ & 0x800 ? (latch_ >> 12) & 1 : (a >> 14) & 1);
        if (a >= 0xc000 && fixed_upper(page)) bank &= ~7u;
        return bank_index(bank, 0x4000, a);
    }

    MemoryMapping cpu_mapping(std::uint16_t a, const CartridgeMemory& memory, MemoryOperation op) const override {
        if (a >= 0x8000 && !unrom_ && golden_page() >= golden_size() / 0x8000) return {};
        return Mapper::cpu_mapping(a, memory, op);
    }

    Mirror mirror() const override {
        if (unrom_) return Mirror::Vertical;
        if (latch_ & 0x400) return Mirror::Lower;
        return hv_mirror(latch_ >> 13);
    }

    MemoryMapping chr_mapping(std::uint16_t a, const CartridgeMemory& memory, MemoryOperation op) const override {
        auto mapping = Mapper::chr_mapping(a, memory, op);
        if (mapping.access == MemoryAccess::ReadWrite && mirror() == Mirror::Horizontal && !fixed_upper(golden_page()))
            mapping.access = MemoryAccess::Read;
        return mapping;
    }

    void write_prg(std::uint16_t a, std::uint8_t v, std::uint64_t cycle) override {
        if (unrom_) data_ = v & 7;
        else AddressLatch::write_prg(a, v, cycle);
    }

private:
    bool fixed_upper(unsigned page) const { return submapper_ == 1 && (page & 0x18) == 0x18; }
    std::size_t unrom_size() const {
        return prg_size_ >= 0x120000 && prg_size_ % 0x100000 == 0x20000 ? 0x20000 : 0;
    }
    std::size_t golden_size() const { return prg_size_ - unrom_size(); }
    unsigned golden_page() const {
        unsigned socket = (latch_ >> 8) & 3;
        // The 2 MiB Golden Game populates sockets 0 and 2, in dump order.
        if (golden_size() == 0x200000) socket = ((socket & 1) << 1) | (socket >> 1);
        return (socket << 5) | (latch_ & 0x1f);
    }
    void clear_latches() {
        AddressLatch::power();
        data_ = 0;
    }
    void sync_state(StateArchive& state) override {
        AddressLatch::sync_state(state);
        state.fields(data_, unrom_);
        state.valid &= data_ < 8 && (!unrom_ || unrom_size());
    }

    std::uint8_t data_{};
    bool unrom_{};
};

class I030 final : public CloneableMapper<I030> {
public:
    using CloneableMapper::CloneableMapper;

    void power() override { inner_ = outer_ = 0; }
    void reset() override { power(); }
    bool ram_enabled() const override { return false; }
    bool bus_conflicts() const override { return true; }
    std::size_t prg_index(std::uint16_t a) const override {
        const unsigned game = outer_ & 7;
        if (submapper_ == 0 && !game) return bank_index(inner_ & 3, 0x8000, a);
        return bank_index((game << 3) | (a < 0xc000 ? inner_ & 7 : 7), 0x4000, a);
    }
    Mirror mirror() const override { return hv_mirror(outer_ >> 3); }
    void write_prg(std::uint16_t, std::uint8_t v, std::uint64_t) override { inner_ = v; }
    bool cpu_write(std::uint16_t a, std::uint8_t v, std::uint64_t) override {
        if ((a & 0xf000) != 0x5000) return false;
        outer_ = v;
        return true;
    }

private:
    void sync_state(StateArchive& state) override { state.fields(inner_, outer_); }
    std::uint8_t inner_{}, outer_{};
};

class Kn42 final : public CloneableMapper<Kn42> {
public:
    using CloneableMapper::CloneableMapper;

    void power() override {
        game_ = false;
        latch_ = 0;
    }
    void reset() override { game_ = !game_; }
    bool ram_enabled() const override { return false; }
    bool bus_conflicts() const override { return true; }
    std::size_t prg_index(std::uint16_t a) const override {
        const unsigned inner = a < 0xc000 ? ((latch_ & 7) << 1) | ((latch_ >> 4) & 1) : 15;
        return bank_index((static_cast<unsigned>(game_) << 4) | inner, 0x4000, a);
    }
    void write_prg(std::uint16_t, std::uint8_t v, std::uint64_t) override { latch_ = v; }

private:
    void sync_state(StateArchive& state) override { state.fields(latch_, game_); }
    std::uint8_t latch_{};
    bool game_{};
};

class Ys2309 final : public CloneableMapper<Ys2309> {
public:
    using CloneableMapper::CloneableMapper;

    void power() override { latch_ = outer_ = mask_ = 0; }
    void reset() override { power(); }
    bool ram_enabled() const override { return false; }
    std::size_t prg_index(std::uint16_t a) const override {
        const unsigned inner = a < 0xc000 ? latch_ & 0x3f : 0x3f;
        const unsigned select = (mask_ >> 1) & 0x38;
        return bank_index((inner & ~select) | ((outer_ >> 1) & select), 0x4000, a);
    }
    Mirror mirror() const override { return hv_mirror(latch_ >> 7); }
    void write_prg(std::uint16_t, std::uint8_t v, std::uint64_t) override {
        latch_ = mask_ & 0x80 ? (latch_ & 0x80) | (v & 0x7f) : v;
    }
    bool cpu_write(std::uint16_t a, std::uint8_t v, std::uint64_t) override {
        if ((a & 0xe000) != 0x6000) return false;
        (a & 1 ? mask_ : outer_) = v;
        return true;
    }

private:
    void sync_state(StateArchive& state) override { state.fields(latch_, outer_, mask_); }
    std::uint8_t latch_{}, outer_{}, mask_{};
};

class Inx007t final : public CloneableMapper<Inx007t> {
public:
    using CloneableMapper::CloneableMapper;

    void power() override { inner_ = outer_ = 0; }
    void reset() override { outer_ = 0; }
    bool ram_enabled() const override { return false; }
    std::size_t prg_index(std::uint16_t a) const override {
        return bank_index(((outer_ & 3) << 3) | (inner_ & 7), 0x8000, a);
    }
    Mirror mirror() const override { return inner_ & 0x10 ? Mirror::Upper : Mirror::Lower; }
    void write_prg(std::uint16_t, std::uint8_t v, std::uint64_t) override { inner_ = v; }
    bool cpu_write(std::uint16_t a, std::uint8_t v, std::uint64_t) override {
        if ((a & 0xf000) != 0x5000) return false;
        outer_ = v;
        return true;
    }

private:
    void sync_state(StateArchive& state) override { state.fields(inner_, outer_); }
    std::uint8_t inner_{}, outer_{};
};

}

std::span<const MapperRegistration> reset_multicart_registrations() {
    static constexpr MapperRegistration entries[]{
        {{59, 0}, "T3H53 / D1038", make_mapper<T3h53>},
        {{60, 0}, "Reset-based NROM-128", make_mapper<ResetNrom<0x4000>>},
        {{230, 0}, "CTC-43A Contra multicart", make_mapper<ContraMulticart>},
        {{233, 0}, "42-in-1 Reset Switch", make_mapper<Reset42In1>},
        {{235, 0}, "Golden Game", make_mapper<GoldenGame>},
        {{235, 1}, "Golden Game (fixed upper bank)", make_mapper<GoldenGame>},
        {{235, 2}, "Golden Game / Contra 4-in-1", make_mapper<GoldenGame>},
        {{343, 0}, "I030 (NROM/UNROM)", make_mapper<I030>},
        {{343, 1}, "I030 (UNROM)", make_mapper<I030>},
        {{352, 0}, "Reset-based NROM-256", make_mapper<ResetNrom<0x8000>>},
        {{381, 0}, "KN-42", make_mapper<Kn42>},
        {{439, 0}, "YS2309", make_mapper<Ys2309>},
        {{470, 0}, "INX_007T_V01", make_mapper<Inx007t>},
    };
    return entries;
}

}
