#include "nes/mmc2_mmc4.hpp"
#include "nes/board.hpp"
#include "nes/mapper_registry.hpp"
#include "nes/state_archive.hpp"

namespace nespole::nes {

namespace {
template<bool Mmc4>
std::unique_ptr<Mapper> make_latch_mapper(const RomHeader& header) {
    return std::make_unique<Mmc2Mmc4>(header, Mmc4);
}
}

std::span<const MapperRegistration> mmc2_mmc4_registrations() {
    static constexpr MapperRegistration entries[]{
        {{9, 0}, "MMC2", make_latch_mapper<false>},
        {{10, 0}, "MMC4", make_latch_mapper<true>},
    };
    return entries;
}

Mmc2Mmc4::Mmc2Mmc4(const RomHeader& header, bool mmc4)
    : CloneableMapper(header), mmc4_(mmc4),
      legacy_work_ram_(mmc4 || header.console == RomConsole::PlayChoice10) { power(); }

bool Mmc2Mmc4::accepts_memory_layout(const RomHeader& header) const {
    return mmc4_ ? header.prg_rom_size >= 0x4000 && header.prg_rom_size % 0x4000 == 0 :
                   header.prg_rom_size >= 0x8000 && header.prg_rom_size % 0x2000 == 0;
}

void Mmc2Mmc4::power() {
    mirror_ = initial_mirror_;
    bank_ = 0;
    chr_banks_.fill(0);
    latch0_ = false;
    latch1_ = true;
}

std::size_t Mmc2Mmc4::prg_index(std::uint16_t a) const {
    if (mmc4_) return bank_index(a < 0xc000 ? bank_ : prg_size_ / 0x4000 - 1, 0x4000, a);
    const unsigned slot = (a - 0x8000) >> 13;
    return bank_index(slot == 0 ? bank_ : prg_size_ / 0x2000 + slot - 4, 0x2000, a);
}

std::size_t Mmc2Mmc4::chr_index(std::uint16_t a) const {
    return bank_index(chr_banks_[a < 0x1000 ? unsigned(latch0_) : 2u + unsigned(latch1_)], 0x1000, a);
}

void Mmc2Mmc4::write_prg(std::uint16_t a, std::uint8_t value, std::uint64_t) {
    if (a >= 0xf000) mirror_ = hv_mirror(value);
    else if (a >= 0xb000) chr_banks_[(a >> 12) - 11] = value & 31;
    else if (a >= 0xa000) bank_ = value & 15;
}

void Mmc2Mmc4::chr_read(std::uint16_t a) {
    const auto low_trigger = mmc4_ ? a & 0x1ff8 : a;
    if (low_trigger == 0x0fd8) latch0_ = false;
    if (low_trigger == 0x0fe8) latch0_ = true;
    if ((a & 0x1ff8) == 0x1fd8) latch1_ = false;
    if ((a & 0x1ff8) == 0x1fe8) latch1_ = true;
}

void Mmc2Mmc4::sync_state(StateArchive& state) {
    state.fields(mirror_, bank_, chr_banks_, latch0_, latch1_);
    state.valid &= mirror_ == Mirror::Horizontal || mirror_ == Mirror::Vertical || mirror_ == Mirror::Four;
}

void Mmc2Mmc4::restore_legacy(const LegacyMapperState& s) {
    mirror_ = s.mirror;
    bank_ = s.bank;
    std::copy_n(s.banks.begin(), chr_banks_.size(), chr_banks_.begin());
    latch0_ = s.latch0;
    latch1_ = s.latch1;
}

}
