#include "nes/board.hpp"
#include "nes/mapper_registry.hpp"
#include "nes/mmc3.hpp"
#include "nes/mmc3_banking.hpp"
#include "nes/state_archive.hpp"

namespace nespole::nes {
namespace {

class Aa6023 final : public CloneableMapper<Aa6023, Mmc3> {
public:
    explicit Aa6023(const RomHeader& header)
        : CloneableMapper(header, IrqRevision::Nec), wiring_(header.mapper == 224 ? 1 : submapper_),
          register_base_(wiring_ & 1 ? 0x5000 : wiring_ == 2 ? 0x7000 : 0x6000) {
        if (header.format != RomFormat::Nes2 && !header.chr_rom_size) chr_ram_size_ = 0x40000;
    }

    void power() override { reset(); }

    void reset() override {
        Mmc3::power();
        outer_ = {};
        high_latch_ = 0;
    }

    std::size_t prg_index(std::uint16_t a) const override {
        const auto r0 = outer_[0], r1 = outer_[1], r3 = outer_[3];
        const unsigned revision = wiring_ & ~1u;
        unsigned base = (r0 & 7) << 4;
        switch (revision) {
        case 2:
            base |= ((r1 & 8) << 4) | ((r1 & 4) << 6) | ((r1 & 2) << 8) | ((r0 & 0x30) << 6);
            break;
        case 4:
            base |= (r0 & 0x30) << 3;
            break;
        case 8:
            base |= (r1 & 0x10) << 3;
            base |= ((high_latch_ & 3) << 8) | ((high_latch_ & 0x30) << 6);
            break;
        default:
            base |= ((r1 & 0x10) << 3) | ((r1 & 0x0c) << 6);
            if (revision != 10) base |= (r0 & 0x30) << 6;
            break;
        }
        unsigned mask = ((r0 & 0x40) ? 0 : 0x10) | ((r1 & 0x80) ? 0 : 0x20) |
                        (r1 & 0x40) | ((r1 & 0x20) << 2);
        unsigned inner = unsigned(prg_bank(a, 0xff));
        if ((r3 & 0x40) && !(select_ & 0x40) && a >= 0xc000) inner = 0;
        if (gnrom()) {
            const bool prg32k = revision == 2 ? !(r1 & 0x10) : r1 & 2;
            base |= prg32k ? r3 & 0x0c : r3 & 0x0e;
            base |= (a >> 13) & (prg32k ? 3 : 1);
        } else {
            mask |= 0x0f;
        }
        auto bank = std::size_t((base & ~mask) | (inner & mask));
        if (outer_[5] & 0x10) {
            const auto chr = chr_index(0) >> 10;
            bank = (bank & ~std::size_t{0x60}) | ((chr & 0xc0) >> 1);
        }
        auto offset = bank_index(bank, 0x2000, a);
        if (revision == 6) {
            const bool second_chip = r0 & 0x80 ? (r0 & 8) != 0 : (chr_bank(0) & 0x80) != 0;
            const auto chip_size = prg_size_ / 2;
            if (chip_size) offset = offset % chip_size + (second_chip ? chip_size : 0);
        } else if (revision == 0 && prg_size_ > 0x2000000 && !(r1 & 1)) {
            if ((r3 & 1) || (a & 1)) offset |= 0x2000000;
        }
        return offset;
    }

    std::size_t chr_index(std::uint16_t a) const override {
        const auto r0 = outer_[0];
        const auto revision = wiring_ & ~1u;
        const auto inner = chr_bank_for_board(a);
        const bool use_mmc3_a17 = !(r0 & 0x80) || revision == 6;
        unsigned bank = use_mmc3_a17 ? inner & 0x80 : (r0 & 8) << 4;
        if (revision < 8) bank |= (r0 & 0x30) << 4;
        if (revision == 4) bank |= (r0 & 6) << 9;
        if (gnrom())
            bank |= ((outer_[2] & 0xf) << 3) | (a >> 10);
        else
            bank |= inner & 0x7f;
        return bank_index(bank, 0x400, a);
    }

    MemoryMapping cpu_mapping(std::uint16_t a, const CartridgeMemory& memory, MemoryOperation op) const override {
        if ((a & 0xf000) == 0x5000 && (outer_[3] & 0x20)) a |= 0x2000;
        return Mmc3::cpu_mapping(a, memory, op);
    }

    MemoryMapping chr_mapping(std::uint16_t a, const CartridgeMemory& memory, MemoryOperation op) const override {
        const auto reg = outer_[4];
        const bool protect = (wiring_ & ~1u) == 8 && (outer_[0] & 0x10);
        const auto ram = memory.bytes(MemoryRegion::ChrRam).size();
        const auto nvram = memory.bytes(MemoryRegion::ChrNvram).size();
        if ((reg & 1) && (chr_bank_for_board(a) & 0xfe) == (reg & 0xfe) && (ram + nvram)) {
            const auto offset = chr_index(a) % (ram + nvram);
            return {offset < ram ? MemoryRegion::ChrRam : MemoryRegion::ChrNvram,
                    offset < ram ? offset : offset - ram, protect ? MemoryAccess::Read : MemoryAccess::ReadWrite};
        }
        auto mapping = Mmc3::chr_mapping(a, memory, op);
        if (protect && mapping.access == MemoryAccess::ReadWrite) mapping.access = MemoryAccess::Read;
        return mapping;
    }

    Mirror mirror() const override {
        if ((wiring_ & ~1u) == 10 && !(outer_[0] & 0x20))
            return outer_[0] & 0x10 ? Mirror::Upper : Mirror::Lower;
        return Mmc3::mirror();
    }

    void write_memory_register(std::uint16_t a, std::uint8_t value, std::uint64_t cycle,
                               CartridgeMemory& memory) override {
        if ((a & 0xf000) != register_base_) {
            Mmc3::write_memory_register(a, value, cycle, memory);
            return;
        }
        const unsigned index = a & 7;
        if (index >= outer_.size() || (index != 2 && !gnrom() && (outer_[3] & 0x80))) return;
        if (index == 2 && (outer_[2] & 0x80)) value = (outer_[2] & 0xf0) | (value & 0x0f);
        if (index == 2) value &= ((~unsigned(outer_[2]) >> 3) & 0x0e) | 0xf1;
        if (index == 1 && (wiring_ & ~1u) == 8 && (value & 0x0c) == 0x0c) high_latch_ = value;
        outer_[index] = value;
    }

protected:
    void sync_state(StateArchive& state) override {
        Mmc3::sync_state(state);
        state.fields(outer_, high_latch_);
    }

private:
    unsigned prg_register_mask() const override { return 0xff; }

    bool gnrom() const { return outer_[3] & 0x10; }

    unsigned chr_bank_for_board(std::uint16_t a) const {
        const auto slot = mmc3_chr_slot(a, select_);
        if ((outer_[3] & 0x40) && slot < 4) return slot & 1 ? 0 : banks_[slot >> 1];
        return chr_bank(a);
    }

    const unsigned wiring_, register_base_;
    std::array<std::uint8_t, 6> outer_{};
    std::uint8_t high_latch_{};
};

}

std::span<const MapperRegistration> aa6023_registrations() {
    static constexpr MapperRegistration entries[]{
        {{224, 0}, "Jncota KT-008", make_mapper<Aa6023>},
        {{268, 0}, "Coolboy AA6023", make_mapper<Aa6023>},
        {{268, 1}, "Mindkids AA6023", make_mapper<Aa6023>},
        {{268, 2}, "Coolboy AA6023B", make_mapper<Aa6023>},
        {{268, 3}, "Mindkids AA6023B", make_mapper<Aa6023>},
        {{268, 4}, "KP-6022 / LD622D ($6000)", make_mapper<Aa6023>},
        {{268, 5}, "KP-6022 / LD622D ($5000)", make_mapper<Aa6023>},
        {{268, 6}, "J-852C ($6000)", make_mapper<Aa6023>},
        {{268, 7}, "J-852C ($5000)", make_mapper<Aa6023>},
        {{268, 8}, "SMD72A_V5S_V01 ($6000)", make_mapper<Aa6023>},
        {{268, 9}, "SMD72A_V5S_V01 ($5000)", make_mapper<Aa6023>},
        {{268, 10}, "SMD172C-L1 ($6000)", make_mapper<Aa6023>},
        {{268, 11}, "SMD172C-L1 ($5000)", make_mapper<Aa6023>},
    };
    return entries;
}

}
