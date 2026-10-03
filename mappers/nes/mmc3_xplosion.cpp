#include "nes/board.hpp"
#include "nes/mapper_registry.hpp"
#include "nes/mmc3.hpp"
#include "nes/mmc3_wram_overlay.hpp"
#include "nes/state_archive.hpp"

#include <utility>

namespace nespole::nes {
namespace {

class GamesXplosion final : public CloneableMapper<GamesXplosion, Mmc3> {
public:
    explicit GamesXplosion(const RomHeader& header) : CloneableMapper(header) { chr_ram_size_ = 0; }

    void power() override {
        Mmc3::power();
        outer_ = {0, 0, 0x0f, 0};
        next_ = 0;
    }
    void reset() override { power(); }

    void configure_memory(CartridgeMemory& memory) const override {
        const auto rom = memory.bytes(MemoryRegion::PrgRom);
        std::vector<std::uint8_t> chr(rom.size());
        std::ranges::transform(rom, chr.begin(), [](std::uint8_t v) {
            return ((v & 1) << 6) | ((v & 2) << 3) | (v & 0x84) |
                   ((v & 0x18) >> 3) | ((v & 0x20) >> 2) | ((v & 0x40) >> 1);
        });
        memory.set_chr_rom(std::move(chr));
    }

    std::size_t prg_index(std::uint16_t a) const override {
        const unsigned base = outer_[1] | ((outer_[3] & 0xc0) << 2);
        const unsigned mask = 0x3c0 | (outer_[3] & 0x3f);
        return bank_index((prg_bank(a, 0x3f) & ~mask) | (base & mask), 0x2000, a);
    }
    std::size_t chr_index(std::uint16_t a) const override {
        const unsigned base = outer_[0] | ((outer_[2] & 0xf0) << 4) | ((outer_[3] & 0xc0) << 6);
        const unsigned mask = 0x3fff & ~(0xffu >> std::min<unsigned>(outer_[2] & 0x0f, 8));
        return bank_index((chr_bank(a) & ~mask) | (base & mask), 0x400, a);
    }

    void write_memory_register(std::uint16_t a, std::uint8_t value, std::uint64_t cycle,
                               CartridgeMemory& memory) override {
        if ((a & 0xf008) == 0x5000) {
            outer_[next_] = value;
            next_ = (next_ + 1) & 3;
        } else {
            Mmc3::write_memory_register(a, value, cycle, memory);
        }
    }

private:
    void sync_state(StateArchive& state) override {
        Mmc3::sync_state(state);
        state.fields(outer_, next_);
        state.valid &= next_ < 4;
    }

    std::array<std::uint8_t, 4> outer_{0, 0, 0x0f, 0};
    std::uint8_t next_{};
};

class DragonFighter final : public Mmc3WramOverlay<DragonFighter> {
public:
    using Mmc3WramOverlay::Mmc3WramOverlay;

    void power() override {
        Mmc3::power();
        index_ = last_write_ = 0;
        data_.fill(0);
    }

    bool cpu_write(std::uint16_t a, std::uint8_t v, std::uint64_t) override {
        last_write_ = v;
        if (a < 0x6000 || a >= 0x8000) return false;
        if (ram_enabled()) index_ = (v >> 5) & 1;
        return true;
    }
    void cpu_read_strobe(std::uint16_t a) override {
        if (a >= 0x6000 && a < 0x8000 && ram_enabled()) data_[index_] = last_write_;
    }
    CpuBusValue cpu_peek(std::uint16_t a, CpuBusValue mapped) const override {
        return a >= 0x6000 && a < 0x8000 && ram_enabled() ? CpuBusValue{0, 0xff} : mapped;
    }

    std::size_t chr_index(std::uint16_t a) const override {
        if (a >= 0x1000) return bank_index(data_[1] & 0x3f, 0x1000, a);
        const unsigned extra = a & 0x0800 ? (data_[1] & 0x40) << 1 : data_[0];
        return bank_index((chr_bank(a) >> 1) ^ extra, 0x800, a);
    }

private:
    void sync_state(StateArchive& state) override {
        Mmc3::sync_state(state);
        state.fields(index_, last_write_, data_);
        state.valid &= index_ < 2;
    }

    std::uint8_t index_{}, last_write_{};
    std::array<std::uint8_t, 2> data_{};
};

enum class OuterBoard { Bmc830134c, Bmc820310c };

template<OuterBoard Board>
class Mmc3ModeLatch final : public Mmc3WramOverlay<Mmc3ModeLatch<Board>> {
public:
    using Mmc3WramOverlay<Mmc3ModeLatch<Board>>::Mmc3WramOverlay;

    void power() override {
        Mmc3::power();
        outer_ = 0;
    }
    void reset() override { power(); }

    bool cpu_write(std::uint16_t a, std::uint8_t v, std::uint64_t) override {
        if (a < 0x6000 || a >= 0x8000) return false;
        if (this->overlay_writable()) {
            if constexpr (Board == OuterBoard::Bmc830134c) outer_ = v & 0x0f;
            else outer_ = a & 0x3c;
        }
        return true;
    }

    std::size_t prg_index(std::uint16_t a) const override {
        if constexpr (Board == OuterBoard::Bmc830134c) {
            const unsigned base = (outer_ & 6) << 3;
            const auto bank = base == 0x30
                ? this->gnrom_prg_bank(a)
                : this->prg_bank(a, 0x3f) & 0x0f;
            return bank_index(base | bank, 0x2000, a);
        } else {
            const unsigned base = (outer_ & 4) << 2;
            if (outer_ & 8) return bank_index((base >> 2) | (outer_ >> 4), 0x8000, a);
            return bank_index(base | (this->prg_bank(a, 0x3f) & 0x0f), 0x2000, a);
        }
    }
    std::size_t chr_index(std::uint16_t a) const override {
        const auto bank = this->chr_bank(a);
        if constexpr (Board == OuterBoard::Bmc830134c) {
            const unsigned base = ((outer_ & 1) << 8) | ((outer_ & 2) << 6) | ((outer_ & 8) << 3);
            return bank_index(base | bank, 0x400, a);
        } else {
            return bank_index(((outer_ & 4) << 5) | (bank & 0x7f), 0x400, a);
        }
    }

private:
    void sync_state(StateArchive& state) override {
        Mmc3::sync_state(state);
        state.field(outer_);
        if constexpr (Board == OuterBoard::Bmc830134c) state.valid &= outer_ < 0x10;
        else state.valid &= !(outer_ & ~0x3c);
    }

    std::uint8_t outer_{};
};

}

std::span<const MapperRegistration> mmc3_xplosion_registrations() {
    static constexpr MapperRegistration entries[]{
        {{269, 0}, "Games Xplosion / 15000-in-1 / 18000-in-1", make_mapper<GamesXplosion>},
        {{292, 0}, "BMW8544 (Dragon Fighter)", make_mapper<DragonFighter>},
        {{315, 0}, "BMC-830134C", make_mapper<Mmc3ModeLatch<OuterBoard::Bmc830134c>>},
        {{321, 0}, "BMC-820310-C", make_mapper<Mmc3ModeLatch<OuterBoard::Bmc820310c>>},
    };
    return entries;
}

}
