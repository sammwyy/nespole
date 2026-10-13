#include "common/patch.hpp"
#include "nes/address_latch.hpp"
#include "nes/board.hpp"
#include "nes/mapper_registry.hpp"

#include <vector>

namespace nespole::nes {
namespace {

class BallGames final : public CloneableMapper<BallGames> {
public:
    using CloneableMapper::CloneableMapper;

    void power() override {
        bank_ = 0;
        mode_ = 2;
    }
    void reset() override { power(); }
    bool ram_enabled() const override { return false; }
    Mirror mirror() const override {
        return hv_mirror((mode_ >> 4) & (submapper_ == 1 || nrom()));
    }
    std::size_t prg_index(std::uint16_t a) const override {
        if (submapper_ == 1) {
            if (a < 0x8000) return bank_index((bank_ << 1) | 0x23, 0x2000, a);
            if (nrom()) return bank_index(bank_ >> 1, 0x8000, a);
            const unsigned outer = ((bank_ >> 1) & 8) | ((bank_ >> 2) & 0x10);
            return bank_index(outer | ((a & 0x4000) ? 7 : (bank_ & 7)), 0x4000, a);
        }
        if (a < 0x8000) {
            const unsigned bank = nrom() ? 0x23 | ((bank_ & 7) << 2) : 0x2f | ((bank_ & 4) << 2);
            return bank_index(bank, 0x2000, a);
        }
        if (nrom()) return bank_index(bank_, 0x8000, a);
        const unsigned bank = (a & 0x4000) ? ((bank_ & 0x0c) << 1) | 7 : (bank_ << 1) | (mode_ >> 4);
        return bank_index(bank, 0x4000, a);
    }
    MemoryMapping cpu_mapping(std::uint16_t a, const CartridgeMemory& memory, MemoryOperation op) const override {
        if (a >= 0x6000 && a < 0x8000)
            return {MemoryRegion::PrgRom, prg_index(a) % prg_size_, MemoryAccess::Read};
        return Mapper::cpu_mapping(a, memory, op);
    }
    void write_memory_register(std::uint16_t a, std::uint8_t v, std::uint64_t, CartridgeMemory&) override {
        if (a >= 0x8000) {
            bank_ = submapper_ == 1 ? v : v & 0x0f;
            if (submapper_ == 0 && (a & 0x4000))
                mode_ = (mode_ & 2) | (v & 0x10);
        } else if (a >= 0x6000) {
            mode_ = v & 0x12;
        }
    }

private:
    bool nrom() const { return mode_ & 2; }
    void sync_state(StateArchive& state) override { state.fields(bank_, mode_); }
    std::uint8_t bank_{}, mode_{2};
};

class Supervision final : public CloneableMapper<Supervision> {
public:
    using CloneableMapper::CloneableMapper;

    void power() override { outer_ = inner_ = 0; }
    void reset() override { power(); }
    bool ram_enabled() const override { return false; }
    Mirror mirror() const override { return hv_mirror(outer_ >> 5); }

    void configure_memory(CartridgeMemory& memory) const override {
        if (prg_size_ != game_size + menu_size) return;
        const auto prg = memory.bytes(MemoryRegion::PrgRom);
        eprom_first_ = crc32(prg.first(menu_size)) == 0x63794e25;
    }
    void load_misc_rom(std::span<const std::uint8_t> bytes) override {
        if (bytes.size() == menu_size)
            menu_rom_ = std::make_shared<const std::vector<std::uint8_t>>(bytes.begin(), bytes.end());
    }

    MemoryMapping cpu_mapping(std::uint16_t a, const CartridgeMemory&, MemoryOperation) const override {
        if (a < 0x6000) return {};
        if (a >= 0x8000 && !game_mode()) {
            if (menu_rom_ || prg_size_ != game_size + menu_size) return {};
            return {MemoryRegion::PrgRom, (eprom_first_ ? 0u : game_size) + (a & 0x7fff), MemoryAccess::Read};
        }
        const unsigned outer = outer_ & 0x0f;
        const auto offset = a < 0x8000 ? bank_index((outer << 4) | 0x0f, 0x2000, a) :
            bank_index((outer << 3) | ((a & 0x4000) ? 7 : inner_), 0x4000, a);
        return {MemoryRegion::PrgRom, (eprom_first_ ? menu_size : 0u) + offset % std::min(prg_size_, game_size),
                MemoryAccess::Read};
    }
    CpuBusValue cpu_peek(std::uint16_t a, CpuBusValue mapped) const override {
        if (menu_rom_ && !game_mode() && a >= 0x8000) return {(*menu_rom_)[a & 0x7fff], 0xff};
        return mapped;
    }
    void write_memory_register(std::uint16_t a, std::uint8_t v, std::uint64_t, CartridgeMemory&) override {
        if (a >= 0x8000) inner_ = v & 7;
        else if (a >= 0x6000 && !game_mode()) outer_ = v & 0x3f;
    }

private:
    static constexpr std::size_t game_size = 0x200000, menu_size = 0x8000;
    bool game_mode() const { return outer_ & 0x10; }
    void sync_state(StateArchive& state) override {
        state.fields(outer_, inner_);
        state.valid &= outer_ <= 0x3f && inner_ <= 7;
    }
    std::shared_ptr<const std::vector<std::uint8_t>> menu_rom_;
    mutable bool eprom_first_{};
    std::uint8_t outer_{}, inner_{};
};

class SuperGk final : public CloneableMapper<SuperGk> {
public:
    using CloneableMapper::CloneableMapper;

    void power() override { chr_ = game_ = 0; }
    void reset() override { power(); }
    bool ram_enabled() const override { return false; }
    Mirror mirror() const override { return hv_mirror(game_ >> 3); }
    std::size_t prg_index(std::uint16_t a) const override {
        if (game_ & 0x10) return bank_index(game_ >> 6, 0x8000, a);
        return bank_index(game_ >> 5, 0x4000, a);
    }
    std::size_t chr_index(std::uint16_t a) const override {
        const unsigned bank = ((chr_ >> 3) & 8) | (game_ & 4) | ((chr_ & 0x80 ? game_ : chr_) & 3);
        return bank_index(bank, 0x2000, a);
    }
    void write_prg(std::uint16_t a, std::uint8_t v, std::uint64_t) override {
        auto& latch = (a & 0x0800) ? game_ : chr_;
        const unsigned mask = (a & 0x2000) ? 0x40 : 0xff;
        latch = (latch & ~mask) | (v & mask);
    }

private:
    void sync_state(StateArchive& state) override { state.fields(chr_, game_); }
    std::uint8_t chr_{}, game_{};
};

class Super700 final : public AddressLatch<Super700> {
public:
    using AddressLatch::AddressLatch;

    void power() override {
        AddressLatch::power();
        chr_low_ = 0;
    }
    void reset() override { power(); }
    Mirror mirror() const override { return hv_mirror(latch_ >> 7); }
    std::size_t prg_index(std::uint16_t a) const override {
        const unsigned bank = ((latch_ >> 8) & 0x3f) | (latch_ & 0x40);
        if (latch_ & 0x20) return bank_index(bank, 0x4000, a);
        return bank_index(bank >> 1, 0x8000, a);
    }
    std::size_t chr_index(std::uint16_t a) const override {
        return bank_index(((latch_ & 0x1f) << 2) | chr_low_, 0x2000, a);
    }
    void write_prg(std::uint16_t a, std::uint8_t v, std::uint64_t cycle) override {
        AddressLatch::write_prg(a, v, cycle);
        chr_low_ = v & 3;
    }

private:
    void sync_state(StateArchive& state) override {
        AddressLatch::sync_state(state);
        state.fields(chr_low_);
        state.valid &= chr_low_ <= 3;
    }
    std::uint8_t chr_low_{};
};

class MagicDragon final : public CloneableMapper<MagicDragon> {
public:
    using CloneableMapper::CloneableMapper;

    void power() override { bank_ = 0; }
    bool ram_enabled() const override { return false; }
    std::size_t prg_index(std::uint16_t a) const override { return bank_index(bank_ >> 1, 0x8000, a); }
    std::size_t chr_index(std::uint16_t a) const override { return bank_index(bank_, 0x2000, a); }
    void write_prg(std::uint16_t, std::uint8_t v, std::uint64_t) override { bank_ = v; }

private:
    void sync_state(StateArchive& state) override { state.fields(bank_); }
    std::uint8_t bank_{};
};

class FutureMedia final : public CloneableMapper<FutureMedia> {
public:
    using CloneableMapper::CloneableMapper;

    void power() override {
        const unsigned count = prg_size_ / 0x2000;
        for (unsigned i = 0; i < prg_.size(); ++i) prg_[i] = (count + i - (4 % count)) % count;
        chr_ = {0, 1, 2, 3, 4, 5, 6, 7};
        mirror_ = initial_mirror_;
        low_since_ = 0;
        latch_ = counter_ = 0;
        a12_ = saw_low_ = enabled_ = armed_ = irq_ = false;
    }
    bool ram_enabled() const override { return false; }
    Mirror mirror() const override { return mirror_; }
    std::size_t prg_index(std::uint16_t a) const override {
        const unsigned slot = (a >> 13) & 3;
        const auto bank = slot < prg_.size() ? prg_[slot] : prg_size_ / 0x2000 - 1;
        return bank_index(bank, 0x2000, a);
    }
    std::size_t chr_index(std::uint16_t a) const override { return bank_index(chr_[a >> 10], 0x400, a); }
    void write_prg(std::uint16_t a, std::uint8_t v, std::uint64_t) override {
        if (a >= 0x8000 && a <= 0x8002) prg_[a & 3] = v;
        else if (a >= 0xa000 && a <= 0xa007) chr_[a & 7] = v;
        else switch (a) {
        case 0xc001: latch_ = v; break;
        case 0xc002: irq_ = false; break;
        case 0xc003: counter_ = latch_; armed_ = true; break;
        case 0xd000: mirror_ = hv_mirror(v); break;
        case 0xe000: enabled_ = v & 1; irq_ = false; break;
        }
    }
    void ppu_bus(const PpuBusEvent& event) override {
        const bool high = event.address & 0x1000;
        if (!high && (a12_ || !saw_low_)) {
            saw_low_ = true;
            low_since_ = event.dots;
        } else if (high && !a12_ && saw_low_ && event.dots - low_since_ >= 10 &&
                   enabled_ && armed_ && counter_ && !--counter_) {
            armed_ = false;
            irq_ = true;
        }
        a12_ = high;
    }
    bool irq() const override { return irq_; }

private:
    void sync_state(StateArchive& state) override {
        state.fields(prg_, chr_, mirror_, low_since_, latch_, counter_, a12_, saw_low_, enabled_, armed_, irq_);
    }
    std::array<std::uint8_t, 3> prg_{};
    std::array<std::uint8_t, 8> chr_{};
    Mirror mirror_{};
    std::uint64_t low_since_{};
    std::uint8_t latch_{}, counter_{};
    bool a12_{}, saw_low_{}, enabled_{}, armed_{}, irq_{};
};

}

std::span<const MapperRegistration> supervision_multicart_registrations() {
    static constexpr MapperRegistration entries[]{
        {{51, 0}, "11-in-1 Ball Games", make_mapper<BallGames>},
        {{51, 1}, "11-in-1 Ball Games (JY-010)", make_mapper<BallGames>},
        {{53, 0}, "Supervision 16-in-1", make_mapper<Supervision>},
        {{57, 0}, "Super GK", make_mapper<SuperGk>},
        {{62, 0}, "Super 700-in-1", make_mapper<Super700>},
        {{107, 0}, "Magic Dragon", make_mapper<MagicDragon>},
        {{117, 0}, "Future Media", make_mapper<FutureMedia>},
    };
    return entries;
}

}
