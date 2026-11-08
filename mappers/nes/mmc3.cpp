#include "nes/mmc3.hpp"
#include "common/patch.hpp"
#include "nes/board.hpp"
#include "nes/mapper_registry.hpp"
#include "nes/mmc3_banking.hpp"
#include "nes/state_archive.hpp"

namespace nespole::nes {
namespace {

constexpr unsigned prg_patterns[][4]{
    {3, 4, 2, 1}, {4, 3, 1, 2}, {1, 2, 3, 4}, {2, 1, 4, 3},
};
constexpr unsigned chr_patterns[][6]{
    {5, 2, 6, 7, 4, 3}, {4, 5, 3, 2, 7, 6}, {2, 3, 4, 5, 6, 7}, {6, 4, 2, 3, 7, 5},
    {5, 3, 7, 6, 2, 4}, {4, 2, 5, 6, 7, 3}, {3, 6, 4, 5, 2, 7}, {2, 5, 6, 7, 3, 4},
};

template<std::size_t N>
std::size_t scramble_bank(std::size_t bank, const unsigned (&source)[N], const unsigned (&target)[N]) {
    auto mapped = bank;
    for (unsigned bit : target) mapped &= ~(std::size_t{1} << bit);
    for (std::size_t i = 0; i < N; ++i) mapped |= ((bank >> source[i]) & 1) << target[i];
    return mapped;
}

constexpr std::size_t mmc6_ram_size = 0x400;
constexpr unsigned mmc6_read_mask = 0xa0;

}

std::span<const MapperRegistration> mmc3_registrations() {
    static constexpr MapperRegistration entries[]{
        {{4, 0}, "MMC3", make_mapper<Mmc3>},
        {{4, 1}, "MMC6", make_mapper<Mmc3>},
        {{4, 2}, "MMC3C (hardwired mirroring)", make_mapper<Mmc3>},
        {{4, 3}, "MC-ACC", make_mapper<Mmc3>},
        {{4, 4}, "MMC3 (NEC IRQ)", make_mapper<Mmc3>},
        {{4, 5}, "MMC3 with T9552", make_mapper<Mmc3>},
    };
    return entries;
}

Mmc3::Mmc3(const RomHeader& header)
    : Mmc3(header, IrqRevision::Standard) {}

Mmc3::Mmc3(const RomHeader& header, IrqRevision revision, ZeroLatchIrq zero_latch_irq)
    : CloneableMapper(header), chip_variant_(header.mapper == 4 ? submapper_ :
                                             revision == IrqRevision::Nec ? unsigned(Nec) : 0),
      irq_revision_(revision), zero_latch_irq_(zero_latch_irq),
      battery_(header.battery), trainer_(header.trainer) { power(); }

void Mmc3::power() {
    mirror_ = initial_mirror_;
    banks_.fill(0);
    select_ = irq_counter_ = irq_latch_ = 0;
    a12_low_m2_ = acc_prescaler_ = mmc6_protect_ = scramble_ = 0;
    reload_inhibit_ = reload_glitch_ = false;
    ram_enabled_ = true;
    a12_ = ram_protected_ = irq_reload_ = irq_enabled_ = irq_ = false;
}

std::size_t Mmc3::prg_bank(std::uint16_t a, std::size_t last) const {
    const unsigned slot = (a - 0x8000) >> 13;
    const bool invert = select_ & 0x40;
    return slot == 0 ? (invert ? last - 1 : banks_[6]) :
           slot == 1 ? banks_[7] : slot == 2 ? (invert ? banks_[6] : last - 1) : last;
}

std::size_t Mmc3::prg_index(std::uint16_t a) const {
    const auto bank = prg_bank(a, chip_variant_ == T9552 ? 0x3f : prg_size_ / 0x2000 - 1);
    const auto mapped = chip_variant_ == T9552 ? scramble_bank(bank, prg_patterns[scramble_ & 3], prg_patterns[2]) : bank;
    return bank_index(mapped, 0x2000, a);
}

unsigned Mmc3::chr_bank(std::uint16_t a) const {
    const unsigned slot = mmc3_chr_slot(a, select_);
    return slot < 4 ? mmc3_chr_pair_bank(banks_[slot >> 1], slot) : banks_[slot - 2];
}

std::size_t Mmc3::chr_index(std::uint16_t a) const {
    const auto bank = chr_bank(a);
    const auto mapped = chip_variant_ == T9552 ? scramble_bank(bank, chr_patterns[scramble_], chr_patterns[2]) : bank;
    return bank_index(mapped, 0x400, a);
}

void Mmc3::identify_rom(const RomHeader& header, std::span<const std::uint8_t> payload) {
    if (header.mapper != 4 || header.format == RomFormat::Nes2) return;
    switch (crc32(payload)) {
    // HKROM (MMC6): StarTropics (U/E), Zoda's Revenge: StarTropics II
    case 0x889129cbu:
    case 0xd054ffb0u:
    case 0xd9ef17d9u:
        chip_variant_ = Mmc6;
        break;
    // MMC3A / NEC IRQ behavior: blargg 6-MMC6 (v1), 6-MMC3_alt (v2), and 5.MMC3_rev_A tests
    case 0xa512bdf6u:
    case 0x633afe6fu:
    case 0xf312d1deu:
        chip_variant_ = Nec;
        break;
    // Acclaim MC-ACC (falling-edge A12 prescaler)
    case 0x40bb760bu: // Incredible Crash Dummies (USA)
    case 0x90c773c1u: // Mickey's Safari in Letterland (USA)
    case 0x2f18a912u: // Simpsons: Bart vs. the World (USA)
        chip_variant_ = McAcc;
        break;
    default:
        break;
    }
}

void Mmc3::configure_memory(CartridgeMemory& memory) const {
    if (chip_variant_ != Mmc6) return;
    const auto size = memory.bytes(MemoryRegion::PrgNvram).size() + memory.bytes(MemoryRegion::PrgRam).size();
    if (size < mmc6_ram_size) memory.add_board_region(MemoryRegion::Board, mmc6_ram_size - size, battery_ && !size);
    if (trainer_) {
        for (std::size_t i = 0; i < RomHeader::trainer_size; ++i) {
            const auto source = Mapper::cpu_mapping(0x7000 + i, memory, MemoryOperation::Read);
            memory.write(mmc6_ram_mapping(i, memory, MemoryAccess::Write), memory.read(source, 0));
        }
    }
}

unsigned Mmc3::mmc6_read_bit(std::uint16_t address) const {
    return (address & 0x200) ? 0x80 : 0x20;
}

MemoryMapping Mmc3::cpu_mapping(std::uint16_t a, const CartridgeMemory& memory, MemoryOperation op) const {
    if (chip_variant_ != Mmc6 || a >= 0x8000) return Mapper::cpu_mapping(a, memory, op);
    if (a < 0x7000 || !(select_ & 0x20)) return {};

    const auto read_bit = mmc6_read_bit(a);
    if (!(mmc6_protect_ & read_bit)) {
        if (op == MemoryOperation::Read && (mmc6_protect_ & mmc6_read_mask))
            return {MemoryRegion::Fill, 0, MemoryAccess::Read};
        return {};
    }

    const auto access = mmc6_protect_ & (read_bit >> 1) ? MemoryAccess::ReadWrite : MemoryAccess::Read;
    return mmc6_ram_mapping(a & (mmc6_ram_size - 1), memory, access);
}

MemoryMapping Mmc3::mmc6_ram_mapping(std::size_t offset, const CartridgeMemory& memory, MemoryAccess access) {
    for (auto region : {MemoryRegion::PrgNvram, MemoryRegion::PrgRam, MemoryRegion::Board}) {
        const auto size = memory.bytes(region).size();
        if (offset < size) return {region, offset, access};
        offset -= size;
    }
    return {};
}

void Mmc3::write_memory_register(std::uint16_t a, std::uint8_t value, std::uint64_t cycle, CartridgeMemory& memory) {
    if (chip_variant_ == T9552 && (a & 0xf000) == 0x5000) scramble_ = value & 7;
    else Mapper::write_memory_register(a, value, cycle, memory);
}

void Mmc3::write_prg(std::uint16_t a, std::uint8_t value, std::uint64_t) {
    switch (a & 0xe001) {
    case 0x8000:
        select_ = value;
        if (chip_variant_ == Mmc6 && !(select_ & 0x20)) mmc6_protect_ = 0;
        break;
    case 0x8001: banks_[select_ & 7] = (select_ & 7) >= 6 ? value & prg_register_mask() : value; break;
    case 0xa000: if (chip_variant_ != FixedMirror && mirror_ != Mirror::Four) mirror_ = hv_mirror(value); break;
    case 0xa001:
        if (chip_variant_ == Mmc6) {
            if (select_ & 0x20) mmc6_protect_ = value & 0xf0;
        } else {
            ram_enabled_ = value & 0x80;
            ram_protected_ = value & 0x40;
        }
        break;
    case 0xc000: irq_latch_ = value; break;
    case 0xc001:
        if (chip_variant_ == McAcc) acc_prescaler_ = 0;
        if (reload_inhibit_) reload_glitch_ = true;
        else irq_reload_ = true;
        break;
    case 0xe000: irq_enabled_ = irq_ = false; break;
    case 0xe001: irq_enabled_ = true; break;
    }
}

void Mmc3::clock_m2(std::uint64_t) {
    if (!a12_ && a12_low_m2_ < 3) ++a12_low_m2_;
}

void Mmc3::ppu_bus(const PpuBusEvent& event) {
    const bool high = event.address & 0x1000;
    if (chip_variant_ == McAcc) {
        if (!high && a12_) {
            if (!acc_prescaler_) clock_irq();
            acc_prescaler_ = (acc_prescaler_ + 1) & 7;
        }
    } else if (high && !a12_) {
        if (a12_low_m2_ == 3) clock_irq();
        a12_low_m2_ = 0;
    }
    a12_ = high;
}

void Mmc3::clock_irq() {
    if (reload_glitch_) {
        if (chip_variant_ == Nec) irq_counter_ |= 0xf0;
        else irq_counter_ |= 0x80;
        reload_glitch_ = reload_inhibit_ = false;
        return;
    }
    const auto previous = irq_counter_;
    irq_counter_ = irq_reload_ || !previous ? irq_latch_ : previous - 1;
    const bool ax5202p = irq_revision_ == IrqRevision::Ax5202p;
    const bool old_irq = chip_variant_ == Nec || irq_revision_ == IrqRevision::Mmc3A || ax5202p;
    if (!irq_counter_ && irq_enabled_ && (irq_latch_ || zero_latch_irq_ == ZeroLatchIrq::Allow) &&
        (!old_irq || previous || irq_reload_)) irq_ = true;
    reload_inhibit_ = !ax5202p && irq_reload_ && (chip_variant_ == 0 || chip_variant_ == FixedMirror || old_irq);
    irq_reload_ = false;
}

void Mmc3::sync_state(StateArchive& state) {
    std::uint64_t legacy_a12_low_since{};
    state.fields(mirror_, banks_, legacy_a12_low_since, select_, irq_counter_, irq_latch_,
                 a12_, ram_enabled_, ram_protected_, irq_reload_, irq_enabled_, irq_);
    if (state.output || !state.input.empty()) {
        state.fields(a12_low_m2_, acc_prescaler_, mmc6_protect_, scramble_, reload_inhibit_, reload_glitch_);
        state.valid &= a12_low_m2_ <= 3 && acc_prescaler_ <= 7 && scramble_ <= 7 && !(mmc6_protect_ & 0x0f);
        if (!state.output && irq_revision_ == IrqRevision::Ax5202p) reload_inhibit_ = reload_glitch_ = false;
    } else {
        a12_low_m2_ = acc_prescaler_ = mmc6_protect_ = scramble_ = 0;
        reload_inhibit_ = reload_glitch_ = false;
        if (chip_variant_ == Mmc6) {
            restore_legacy_mmc6_protection();
            state.legacy_board_memory = true;
        }
    }
    state.valid &= mirror_ == Mirror::Horizontal || mirror_ == Mirror::Vertical || mirror_ == Mirror::Four;
}

void Mmc3::restore_legacy(const LegacyMapperState& s) {
    mirror_ = s.mirror;
    std::copy(s.banks.begin(), s.banks.end(), banks_.begin());
    a12_low_m2_ = acc_prescaler_ = mmc6_protect_ = scramble_ = 0;
    reload_inhibit_ = reload_glitch_ = false;
    select_ = s.select;
    irq_counter_ = s.irq_counter;
    irq_latch_ = s.irq_latch;
    a12_ = s.a12;
    ram_enabled_ = s.ram_enable;
    ram_protected_ = s.ram_protect;
    irq_reload_ = s.irq_reload;
    irq_enabled_ = s.irq_enable;
    irq_ = s.irq;
    if (chip_variant_ == Mmc6) restore_legacy_mmc6_protection();
}

void Mmc3::restore_legacy_mmc6_protection() {
    select_ &= ~0x20u;
    if (ram_enabled_) {
        select_ |= 0x20;
        mmc6_protect_ = ram_protected_ ? 0xa0 : 0xf0;
    }
}

}
