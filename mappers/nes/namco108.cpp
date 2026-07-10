#include "nes/board.hpp"
#include "nes/mapper_registry.hpp"
#include "nes/state_archive.hpp"

namespace nespole::nes {
namespace {

class Namco108 final : public CloneableMapper<Namco108> {
public:
    explicit Namco108(const RomHeader& header)
        : CloneableMapper(header), mapper_(header.mapper) { power(); }

    bool accepts_memory_layout(const RomHeader& header) const override {
        const auto chr_size = header.chr_rom_size ? header.chr_rom_size : header.chr_ram_size + header.chr_nvram_size;
        const auto chr_limit = mapper_ == 76 || split_chr() ? 0x20000u : 0x10000u;
        if (chr_size > chr_limit) return false;
        if (unbanked_prg()) return header.prg_rom_size == 0x8000;
        return header.prg_rom_size >= 0x4000 && header.prg_rom_size <= 0x20000 &&
               header.prg_rom_size % 0x2000 == 0;
    }

    void power() override {
        banks_.fill(0);
        if (mapper_ == 418) {
            banks_[5] = 7;
            banks_[7] = 1;
        }
        select_ = 0;
        upper_nametable_ = false;
    }

    std::size_t prg_index(std::uint16_t a) const override {
        if (unbanked_prg()) return a & 0x7fff;
        const unsigned slot = (a - 0x8000) >> 13;
        const auto bank = slot < 2 ? banks_[6 + slot] : prg_size_ / 0x2000 - (4 - slot);
        return bank_index(bank, 0x2000, a);
    }

    std::size_t chr_index(std::uint16_t a) const override {
        if (mapper_ == 418) return a;
        if (mapper_ == 76) return bank_index(banks_[2 + (a >> 11)], 0x800, a);
        if (a < 0x1000) return bank_index(banks_[a >> 11] >> 1, 0x800, a);
        const auto bank = banks_[2 + ((a - 0x1000) >> 10)] | (split_chr() ? 0x40 : 0);
        return bank_index(bank, 0x400, a);
    }

    Mirror mirror() const override {
        if (mapper_ == 154) return upper_nametable_ ? Mirror::Upper : Mirror::Lower;
        if (mapper_ == 418) return hv_mirror(banks_[5]);
        return initial_mirror_;
    }

    MemoryMapping nametable_mapping(std::uint16_t a, MemoryOperation op) const override {
        if (mapper_ != 95) return Mapper::nametable_mapping(a, op);
        const auto page = (banks_[(a >> 11) & 1] >> 5) & 1;
        return {MemoryRegion::Ciram, bank_index(page, 0x400, a), MemoryAccess::ReadWrite};
    }

    void write_prg(std::uint16_t a, std::uint8_t value, std::uint64_t) override {
        if (mapper_ == 154) upper_nametable_ = value & 0x40;
        switch (a & 0xe001) {
        case 0x8000: select_ = value & 7; break;
        case 0x8001: banks_[select_] = value & bank_mask(select_); break;
        }
    }

private:
    bool split_chr() const { return mapper_ == 88 || mapper_ == 154; }
    bool unbanked_prg() const { return mapper_ == 206 && submapper_ == 1; }
    static unsigned bank_mask(unsigned reg) { return reg < 2 ? 0x3e : reg < 6 ? 0x3f : 0x0f; }

    void sync_state(StateArchive& state) override {
        state.fields(banks_, select_, upper_nametable_);
        state.valid &= select_ < banks_.size();
        for (unsigned i = 0; i < banks_.size(); ++i) state.valid &= (banks_[i] & ~bank_mask(i)) == 0;
    }

    unsigned mapper_;
    std::array<std::uint8_t, 8> banks_{};
    std::uint8_t select_{};
    bool upper_nametable_{};
};

}

std::span<const MapperRegistration> namco108_registrations() {
    static constexpr MapperRegistration entries[]{
        {{76, 0}, "Namcot 3446", make_mapper<Namco108>},
        {{88, 0}, "Namco 118 (CHR A16)", make_mapper<Namco108>},
        {{95, 0}, "Namcot 3425", make_mapper<Namco108>},
        {{154, 0}, "Namcot 3453", make_mapper<Namco108>},
        {{206, 0}, "Namco 108 / DxROM", make_mapper<Namco108>},
        {{206, 1}, "Namco 118 (unbanked PRG)", make_mapper<Namco108>},
        {{418, 0}, "Highway Star LH42", make_mapper<Namco108>},
    };
    return entries;
}

}
