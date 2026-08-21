#include "nes/board.hpp"
#include "nes/mapper_registry.hpp"
#include "nes/state_archive.hpp"

namespace nespole::nes {
namespace {

class DripChannel {
public:
    void write(unsigned reg, std::uint8_t value) {
        switch (reg) {
        case 0: head_ = count_ = timer_ = 0; break;
        case 1:
            if (count_ == fifo_.size()) break;
            fifo_[(head_ + count_) & 0xff] = value;
            if (count_++ == 0) timer_ = period_ + 1;
            break;
        case 2: period_ = (period_ & 0xf00) | value; break;
        case 3:
            period_ = (period_ & 0xff) | ((value & 15) << 8);
            volume_ = value >> 4;
            break;
        }
    }

    void clock() {
        if (count_ && --timer_ == 0) {
            ++head_;
            if (--count_) timer_ = period_ + 1;
        }
    }

    std::uint8_t status() const { return count_ == fifo_.size() ? 0x80 : count_ == 0 ? 0x40 : 0; }

    float audio() const {
        // Average the 16-phase PWM carrier rather than aliasing it into the 48 kHz mixer.
        return count_ ? (int(fifo_[head_]) - 128) * (volume_ + 1) / 2048.f : 0.f;
    }

    void sync_state(StateArchive& state) {
        state.fields(fifo_, head_, count_, period_, timer_, volume_);
        state.valid &= count_ <= fifo_.size() && period_ <= 0xfff && timer_ <= 0x1000 &&
                       bool(timer_) == bool(count_) && volume_ <= 15;
    }

private:
    std::array<std::uint8_t, 256> fifo_{};
    std::uint16_t count_{}, period_{}, timer_{};
    std::uint8_t head_{}, volume_{};
};

class DripGame final : public CloneableMapper<DripGame> {
public:
    using CloneableMapper::CloneableMapper;

    void power() override {
        channels_ = {};
        attributes_ = {};
        chr_ = {};
        prg_ = control_ = irq_low_ = 0;
        tile_ = irq_counter_ = 0;
        irq_enabled_ = irq_pending_ = false;
        irq_high_write_.reset();
    }

    bool accepts_memory_layout(const RomHeader& header) const override {
        return header.prg_rom_size && header.prg_rom_size % 0x4000 == 0;
    }
    unsigned dip_count() const override { return 1; }
    std::optional<std::size_t> fixed_prg_ram_size() const override { return 0x2000; }
    bool ram_write_protected() const override { return !(control_ & 8); }

    std::size_t prg_index(std::uint16_t a) const override {
        return bank_index(a < 0xc000 ? prg_ : prg_size_ / 0x4000 - 1, 0x4000, a);
    }
    std::size_t chr_index(std::uint16_t a) const override {
        return bank_index(chr_[(a >> 11) & 3], 0x800, a);
    }
    Mirror mirror() const override {
        constexpr Mirror modes[]{Mirror::Vertical, Mirror::Horizontal, Mirror::Lower, Mirror::Upper};
        return modes[control_ & 3];
    }

    CpuBusValue cpu_peek(std::uint16_t a, CpuBusValue mapped) const override {
        switch (a & 0xf800) {
        case 0x4800: return {std::uint8_t(0x64 | (dip_value() << 7)), 0xff};
        case 0x5000: return {channels_[0].status(), 0xc0};
        case 0x5800: return {channels_[1].status(), 0xc0};
        default: return mapped;
        }
    }

    void write_prg(std::uint16_t a, std::uint8_t value, std::uint64_t) override {
        if (a >= 0xc000) {
            attributes_[a & 0x7ff] = value & 3;
            return;
        }
        switch (const auto reg = a & 15) {
        case 8: irq_low_ = value; break;
        case 9: irq_high_write_ = value; break;
        case 10: control_ = value & 15; break;
        case 11: prg_ = value & 15; break;
        default:
            if (reg < 8) channels_[reg >> 2].write(reg & 3, value);
            else chr_[reg - 12] = value & 15;
            break;
        }
    }

    std::optional<MemoryMapping> ppu_read_mapping(const PpuBusEvent& event, const CartridgeMemory&) override {
        if (event.fetch == PpuFetch::BackgroundNametable)
            tile_ = nametable_index(mirror(), event.address);
        if (event.fetch == PpuFetch::BackgroundAttribute && (control_ & 4))
            return MemoryMapping{MemoryRegion::Fill, std::size_t(attributes_[tile_]) * 0x55};
        return std::nullopt;
    }

    void clock_m2(std::uint64_t) override {
        if (irq_enabled_ && irq_counter_ && --irq_counter_ == 0) {
            irq_pending_ = true;
            irq_enabled_ = false;
        }
        if (irq_high_write_) {
            // Reload after the timer tick on the write cycle.
            irq_counter_ = ((*irq_high_write_ & 0x7f) << 8) | irq_low_;
            irq_enabled_ = *irq_high_write_ & 0x80;
            irq_pending_ = false;
            irq_high_write_.reset();
        }
        for (auto& channel : channels_) channel.clock();
    }
    bool irq() const override { return irq_pending_; }
    float audio() const override { return channels_[0].audio() + channels_[1].audio(); }

private:
    void sync_state(StateArchive& state) override {
        for (auto& channel : channels_) channel.sync_state(state);
        state.fields(attributes_, chr_, prg_, control_, tile_, irq_low_, irq_counter_, irq_enabled_, irq_pending_);
        state.valid &= tile_ < attributes_.size() && irq_counter_ <= 0x7fff && prg_ <= 15 && control_ <= 15;
    }

    std::array<DripChannel, 2> channels_{};
    std::array<std::uint8_t, 2048> attributes_{};
    std::array<std::uint8_t, 4> chr_{};
    std::uint16_t tile_{}, irq_counter_{};
    std::uint8_t prg_{}, control_{}, irq_low_{};
    bool irq_enabled_{}, irq_pending_{};
    std::optional<std::uint8_t> irq_high_write_;
};

}

std::span<const MapperRegistration> drip_game_registrations() {
    static constexpr MapperRegistration entries[]{
        {{284, 0}, "UNL-DRIPGAME", make_mapper<DripGame>},
    };
    return entries;
}

}
