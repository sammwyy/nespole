#include "nes/board.hpp"
#include "nes/mapper_registry.hpp"
#include "nes/state_archive.hpp"

namespace nespole::nes {
namespace {

class SuperFighter final : public CloneableMapper<SuperFighter> {
public:
    explicit SuperFighter(const RomHeader& header) : CloneableMapper(header) { power(); }

    void power() override {
        prg_.fill(0);
        chr_.fill(0);
        mirror_ = initial_mirror_;
        outer_ = edge_count_ = phase_ = 0;
        counter_ = 0;
        a12_ = counting_ = irq_ = false;
    }

    Mirror mirror() const override { return mirror_; }

    std::size_t prg_index(std::uint16_t a) const override {
        const unsigned slot = (a - 0x8000) >> 13;
        const auto bank = submapper_ ? (slot < 2 ? prg_[slot] : prg_size_ / 0x2000 - (4 - slot)) :
                          ((outer_ & 6) << 3) | (slot < 2 ? prg_[slot] & 0x0f : 12 + slot);
        return bank_index(bank, 0x2000, a);
    }

    std::size_t chr_index(std::uint16_t a) const override {
        return bank_index(((outer_ & 1) << 8) | chr_[a >> 11], 0x800, a);
    }

    MemoryMapping cpu_mapping(std::uint16_t a, const CartridgeMemory& memory, MemoryOperation op) const override {
        return a >= 0x8000 ? Mapper::cpu_mapping(a, memory, op) : MemoryMapping{};
    }

    void write_memory_register(std::uint16_t a, std::uint8_t value, std::uint64_t, CartridgeMemory&) override {
        if (!submapper_ && a >= 0x8000 && a < 0xa000) outer_ = a & 7;
        switch (a & (submapper_ ? 0xf007 : 0xf003)) {
        case 0x6000: case 0x6001: case 0x6002: case 0x6003: chr_[a & 3] = value; break;
        case 0x6004: mirror_ = Mirror::Horizontal; break;
        case 0x6005: mirror_ = Mirror::Vertical; break;
        case 0x6006: counter_ = (counter_ & 0xff00) | value; break;
        case 0x6007: counter_ = (counter_ & 0xff) | (value << 8); break;
        case 0x7000: case 0x7001: prg_[a & 1] = value; break;
        case 0x7002: case 0x7006: counting_ = irq_ = false; break;
        case 0x7003: case 0x7007:
            counting_ = true;
            irq_ = false;
            edge_count_ = phase_ = 0;
            break;
        }
    }

    void clock_m2(std::uint64_t) override {
        if (!submapper_ || !counting_ || ++phase_ != 4) return;
        phase_ = 0;
        if (counter_ > 5) counter_ -= 5;
        else {
            counter_ = 0;
            counting_ = false;
            irq_ = true;
        }
    }

    void ppu_bus(const PpuBusEvent& event) override {
        const bool high = event.address & 0x1000;
        if (!submapper_ && high && !a12_ && counting_ && ++edge_count_ == 64) {
            counting_ = false;
            irq_ = true;
        }
        a12_ = high;
    }

    bool irq() const override { return irq_; }

protected:
    void sync_state(StateArchive& state) override {
        state.fields(prg_, chr_, mirror_, outer_, edge_count_, phase_, counter_, a12_, counting_, irq_);
        state.valid &= mirror_ <= Mirror::Four && outer_ < 8 && edge_count_ <= 64 && phase_ < 4;
    }

private:
    std::array<std::uint8_t, 2> prg_{};
    std::array<std::uint8_t, 4> chr_{};
    Mirror mirror_{};
    std::uint8_t outer_{}, edge_count_{}, phase_{};
    std::uint16_t counter_{};
    bool a12_{}, counting_{}, irq_{};
};

}

std::span<const MapperRegistration> super_fighter_registrations() {
    static constexpr MapperRegistration entries[]{
        {{91, 0}, "J.Y. JY830623C/YY840238C", make_mapper<SuperFighter>},
        {{91, 1}, "Super Fighter III EJ-006-1", make_mapper<SuperFighter>},
    };
    return entries;
}

}
