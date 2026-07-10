#include "nes/board.hpp"
#include "nes/mapper_registry.hpp"
#include "nes/state_archive.hpp"

namespace nespole::nes {
namespace {

class Namco175_340 final : public CloneableMapper<Namco175_340> {
public:
    explicit Namco175_340(const RomHeader& header)
        : CloneableMapper(header),
          namco175_(submapper_ == 1 ||
                    (submapper_ == 0 && (header.battery || (header.format == RomFormat::Nes2 &&
                        (header.prg_ram_size || header.prg_nvram_size))))) { power(); }

    bool accepts_memory_layout(const RomHeader& header) const override {
        const auto ram_size = header.prg_ram_size + header.prg_nvram_size;
        return Mapper::accepts_memory_layout(header) && header.prg_rom_size <= 0x80000 &&
               header.chr_rom_size <= 0x40000 &&
               (header.format != RomFormat::Nes2 || (namco175_ ? ram_size <= 0x2000 : ram_size == 0));
    }

    std::size_t legacy_work_ram_size(const RomHeader& header) const override {
        return namco175_ && header.battery ? 0x800 : 0;
    }

    void power() override {
        prg_banks_ = {};
        chr_banks_ = {};
        mirror_ = initial_mirror_;
        ram_enabled_ = false;
    }

    std::size_t prg_index(std::uint16_t address) const override {
        const auto slot = (address - 0x8000) >> 13;
        const auto bank = slot == 3 ? prg_size_ / 0x2000 - 1 : prg_banks_[slot];
        return bank_index(bank, 0x2000, address);
    }

    std::size_t chr_index(std::uint16_t address) const override {
        return bank_index(chr_banks_[address >> 10], 0x400, address);
    }

    Mirror mirror() const override { return mirror_; }
    bool ram_enabled() const override { return namco175_ && ram_enabled_; }

    void write_prg(std::uint16_t address, std::uint8_t value, std::uint64_t) override {
        switch (address & 0xf800) {
        case 0xc000:
            if (namco175_) ram_enabled_ = (value & 1) != 0;
            break;
        case 0xe000:
            if (!namco175_) {
                constexpr std::array mirrors{Mirror::Lower, Mirror::Vertical, Mirror::Upper, Mirror::Horizontal};
                mirror_ = mirrors[value >> 6];
            }
            prg_banks_[0] = value & 0x3f;
            break;
        case 0xe800: prg_banks_[1] = value & 0x3f; break;
        case 0xf000: prg_banks_[2] = value & 0x3f; break;
        default:
            if (address >= 0x8000 && address < 0xc000) chr_banks_[(address - 0x8000) >> 11] = value;
            break;
        }
    }

private:
    void sync_state(StateArchive& state) override {
        state.fields(prg_banks_, chr_banks_, mirror_, ram_enabled_);
        for (const auto bank : prg_banks_) state.valid &= bank < 64;
        state.valid &= namco175_ ? mirror_ == initial_mirror_ :
            !ram_enabled_ && (mirror_ == initial_mirror_ || mirror_ == Mirror::Lower ||
                mirror_ == Mirror::Vertical || mirror_ == Mirror::Upper || mirror_ == Mirror::Horizontal);
    }

    const bool namco175_;
    std::array<std::uint8_t, 3> prg_banks_{};
    std::array<std::uint8_t, 8> chr_banks_{};
    Mirror mirror_{};
    bool ram_enabled_{};
};

}

std::span<const MapperRegistration> namco175_340_registrations() {
    static constexpr MapperRegistration entries[]{
        {{210, 0}, "Namco 175/340", make_mapper<Namco175_340>},
        {{210, 1}, "Namco 175", make_mapper<Namco175_340>},
        {{210, 2}, "Namco 340", make_mapper<Namco175_340>},
    };
    return entries;
}

}
