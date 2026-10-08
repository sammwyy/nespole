#include "nes/board.hpp"
#include "nes/mapper_registry.hpp"
#include "nes/microwire_eeprom.hpp"
#include "nes/vrc2_vrc4.hpp"
#include "nes/waixing_gal.hpp"
#include "nes/state_archive.hpp"

namespace nespole::nes {
namespace {

constexpr VrcPins vrc4e{4, 8};
constexpr VrcPins vrc4f{1, 2};

class WaixingVrc4 final : public CloneableMapper<WaixingVrc4, Vrc2Vrc4> {
public:
    explicit WaixingVrc4(const RomHeader& header)
        : CloneableMapper(header, {vrc4e, VrcChip::Vrc4, VrcMicrowire::Disabled, true,
                                   header.mapper == 253 ? VrcIrqWiring::Scanline : VrcIrqWiring::Standard}),
          dragon_ball_(header.mapper == 253) {}

    void power() override { reset(); }
    void reset() override {
        Vrc2Vrc4::reset();
        force_chr_rom_ = false;
    }

    void configure_memory(CartridgeMemory& memory) const override {
        const auto size = memory.bytes(MemoryRegion::ChrRam).size() + memory.bytes(MemoryRegion::ChrNvram).size();
        if (size < 0x800) memory.add_board_region(MemoryRegion::Board, 0x800 - size, false);
    }

    MemoryMapping chr_mapping(std::uint16_t a, const CartridgeMemory& memory, MemoryOperation op) const override {
        const auto bank = chr_banks_[(a >> 10) & 7];
        const auto ram_pages = dragon_ball_ ? 4 : 6;
        if (force_chr_rom_ || (bank & 0xfe) != ram_pages) return Vrc2Vrc4::chr_mapping(a, memory, op);
        auto offset = bank_index(bank & 1, 0x400, a);
        for (const auto region : {MemoryRegion::ChrRam, MemoryRegion::ChrNvram, MemoryRegion::Board}) {
            const auto size = memory.bytes(region).size();
            if (offset < size) return {region, offset, MemoryAccess::ReadWrite};
            offset -= size;
        }
        return {};
    }

    void write_prg(std::uint16_t a, std::uint8_t value, std::uint64_t cycle) override {
        if (a >= 0xb000 && a < 0xf000) {
            const auto slot = write_chr_bank(a, value, dragon_ball_ ? 0xff : 0x0f);
            if (dragon_ball_ && slot == 0) {
                const auto bank = chr_banks_[0] & 0xff;
                if (bank == 0x88) force_chr_rom_ = true;
                else if (bank == 0xc8) force_chr_rom_ = false;
            }
            return;
        }
        if (dragon_ball_) {
            switch (a) {
            case 0x8010: case 0xa010: case 0xf000: case 0xf004: case 0xf008: break;
            case 0x9400: a = 0x9000; break;
            default: return;
            }
        }
        Vrc2Vrc4::write_prg(a, value, cycle);
    }

private:
    void sync_state(StateArchive& state) override {
        Vrc2Vrc4::sync_state(state);
        state.field(force_chr_rom_);
    }

    bool dragon_ball_, force_chr_rom_{};
};

class WaixingFs306 final : public CloneableMapper<WaixingFs306, Vrc2Vrc4> {
public:
    explicit WaixingFs306(const RomHeader& header)
        : CloneableMapper(header, {{0x400, 0x800}, VrcChip::Vrc4}) {}

    void power() override {
        reset();
        gal_ = {};
        third_prg_bank_ = 0x1e;
        ciram_ = 0x0c;
        prg_banks_[1] = 1;
        for (unsigned i = 0; i < chr_banks_.size(); ++i) chr_banks_[i] = i;
    }

    void reset() override {
        Vrc2Vrc4::reset();
        Vrc2Vrc4::write_prg(0x9800, 1, 0);
        delayed_irq_ = false;
    }

    std::optional<std::size_t> fixed_prg_ram_size() const override { return 0x2000; }

    void configure_memory(CartridgeMemory& memory) const override {
        gal_.configure_memory(memory);
    }

    std::size_t prg_index(std::uint16_t a) const override {
        if (a >= 0xc000 && a < 0xe000) return bank_index(third_prg_bank_, 0x2000, a);
        return Vrc2Vrc4::prg_index(a);
    }

    MemoryMapping chr_mapping(std::uint16_t a, const CartridgeMemory& memory, MemoryOperation op) const override {
        if (gal_.selects_ram(chr_banks_[(a >> 10) & 7])) return gal_.ram_mapping(memory, chr_index(a));
        return Vrc2Vrc4::chr_mapping(a, memory, op);
    }

    MemoryMapping nametable_mapping(std::uint16_t a, MemoryOperation) const override {
        const auto bank = (ciram_ >> ((a >> 10) & 3)) & 1;
        return {MemoryRegion::Ciram, bank_index(bank, 0x400, a), MemoryAccess::ReadWrite};
    }

    void write_prg(std::uint16_t a, std::uint8_t value, std::uint64_t cycle) override {
        if ((a & 0xfc00) == 0x9c00) {
            if (a & 4) {
                const auto page = a & 3;
                ciram_ = (ciram_ & ~(1u << page)) | ((value & 1u) << page);
            } else third_prg_bank_ = value & 0x1f;
        } else Vrc2Vrc4::write_prg(a, value, cycle);
    }

    void ppu_bus(const PpuBusEvent& event) override {
        if (event.address < 0x2000 && event.phase == PpuBusPhase::Write)
            gal_.observe_write(chr_banks_[event.address >> 10]);
    }

    void clock_m2(std::uint64_t cycle) override {
        delayed_irq_ = Vrc2Vrc4::irq();
        Vrc2Vrc4::clock_m2(cycle);
    }

    bool irq() const override { return delayed_irq_ && Vrc2Vrc4::irq(); }

private:
    void sync_state(StateArchive& state) override {
        Vrc2Vrc4::sync_state(state);
        gal_.sync_state(state);
        state.fields(third_prg_bank_, ciram_, delayed_irq_);
        state.valid &= third_prg_bank_ <= 0x1f && ciram_ <= 0x0f;
    }

    waixing::ChrGal<0x04, 0x800> gal_;
    std::uint8_t third_prg_bank_{}, ciram_{};
    bool delayed_irq_{};
};

class SuperHik final : public CloneableMapper<SuperHik, Vrc2Vrc4> {
public:
    explicit SuperHik(const RomHeader& header)
        : CloneableMapper(header, {vrc4f, VrcChip::Vrc4, VrcMicrowire::Disabled, false,
                                   VrcIrqWiring::ClearOnly}) {}

    void power() override {
        Vrc2Vrc4::reset();
        slot_ = 0;
        upper_game_ = false;
    }

    void reset() override {
        reset_irq();
        if (prg_size_ > 0x80000) upper_game_ = !upper_game_;
    }

    std::size_t prg_index(std::uint16_t a) const override {
        const auto outer = upper_game_ ? 0x40 : (chr_banks_[slot_] & 0x180) >> 3;
        return bank_index(outer | (prg_bank(a, 0x0f) & 0x0f), 0x2000, a);
    }

    std::size_t chr_index(std::uint16_t a) const override {
        const auto bank = chr_banks_[(a >> 10) & 7];
        return bank_index(upper_game_ ? 0x200 | bank : bank, 0x400, a);
    }

    void chr_read(std::uint16_t a) override { slot_ = (a >> 10) & 7; }

private:
    void sync_state(StateArchive& state) override {
        Vrc2Vrc4::sync_state(state);
        state.fields(slot_, upper_game_);
        state.valid &= slot_ < 8 && (!upper_game_ || prg_size_ > 0x80000);
    }

    std::uint8_t slot_{};
    bool upper_game_{};
};

class T230 final : public CloneableMapper<T230, Vrc2Vrc4> {
public:
    explicit T230(const RomHeader& header)
        : CloneableMapper(header, {.pins = vrc4e, .chip = VrcChip::Vrc4, .mirror_on_reg1 = true}),
          eeprom_present_(header.prg_nvram_size == 256) {}

    void configure_memory(CartridgeMemory& memory) const override {
        if (eeprom_present_) eeprom_.initialize(memory);
    }

    void power() override {
        Vrc2Vrc4::reset();
        pins_ = 0;
        eeprom_.reset();
    }

    bool accepts_memory_layout(const RomHeader& header) const override {
        return Vrc2Vrc4::accepts_memory_layout(header) && header.prg_rom_size % 0x4000 == 0;
    }

    std::size_t prg_index(std::uint16_t a) const override {
        const auto bank = a < 0xc000 ? prg_banks_[1] : prg_size_ / 0x4000 - 1;
        return bank_index(bank, 0x4000, a);
    }

    MemoryMapping cpu_mapping(std::uint16_t a, const CartridgeMemory& memory, MemoryOperation op) const override {
        if (!eeprom_present_ || a < 0x6000 || a >= 0x8000) return Vrc2Vrc4::cpu_mapping(a, memory, op);
        const auto size = memory.bytes(MemoryRegion::PrgRam).size();
        if (!ram_enabled() || !size) return {};
        return {MemoryRegion::PrgRam, (a - 0x6000) % size, MemoryAccess::ReadWrite};
    }

    CpuBusValue cpu_peek(std::uint16_t a, CpuBusValue mapped) const override {
        if (!eeprom_present_ || (a & 0xf000) != 0x5000) return mapped;
        const bool bit = !(pins_ & 4) || !eeprom_.drives_output() || eeprom_.output();
        return {std::uint8_t(bit), 1};
    }

    void write_memory_register(std::uint16_t a, std::uint8_t value, std::uint64_t cycle,
                               CartridgeMemory& memory) override {
        if (eeprom_present_ && (a & 0x8800) == 0x8800) {
            eeprom_.write_pins(pins_ & 4, pins_ & 2, value & 4, value & 2, value & 1, memory);
            pins_ = value & 6;
            return;
        }
        Vrc2Vrc4::write_memory_register(a, value, cycle, memory);
    }

private:
    void sync_state(StateArchive& state) override {
        Vrc2Vrc4::sync_state(state);
        if (eeprom_present_) {
            state.field(pins_);
            state.valid &= !(pins_ & ~6);
            eeprom_.sync_state(state);
        }
    }

    bool eeprom_present_;
    std::uint8_t pins_{};
    MicrowireEeprom<7, MemoryRegion::PrgNvram> eeprom_;
};

class Kl06 final : public CloneableMapper<Kl06, Vrc2Vrc4> {
public:
    explicit Kl06(const RomHeader& header) : CloneableMapper(header, {vrc4e, VrcChip::Vrc4}) {}

    void power() override { reset(); }
    void reset() override {
        Vrc2Vrc4::reset();
        outer_ = 0;
    }

    std::size_t prg_index(std::uint16_t a) const override {
        const bool nrom = outer_ & 4;
        auto inner = prg_bank(nrom ? a & ~0x4000 : a, 0x0f);
        if (nrom && !(outer_ & 2)) inner = (inner & ~2u) | ((a >> 13) & 2);
        return bank_index(((outer_ & 3) << 4) | (inner & 0x0f), 0x2000, a);
    }

    std::size_t chr_index(std::uint16_t a) const override {
        return bank_index(((outer_ & 3) << 7) | (chr_banks_[a >> 10] & 0x7f), 0x400, a);
    }

    void write_memory_register(std::uint16_t a, std::uint8_t v, std::uint64_t cycle,
                               CartridgeMemory& memory) override {
        if ((a & 0xf000) == 0x6000) {
            if (ram_enabled() && !(outer_ & 1)) outer_ = a & 7;
        } else Vrc2Vrc4::write_memory_register(a, v, cycle, memory);
    }

private:
    void sync_state(StateArchive& state) override {
        Vrc2Vrc4::sync_state(state);
        state.field(outer_);
        state.valid &= outer_ < 8;
    }

    std::uint8_t outer_{};
};

class Ax5705 final : public CloneableMapper<Ax5705, Vrc2Vrc4> {
public:
    explicit Ax5705(const RomHeader& header) : CloneableMapper(header, {vrc4f, VrcChip::Vrc4}) {}

    void power() override { reset(); }

    std::size_t prg_index(std::uint16_t a) const override {
        const auto bank = prg_bank(a, 0x1f);
        return bank_index((bank & ~0x0au) | ((bank & 0x02) << 2) | ((bank & 0x08) >> 2), 0x2000, a);
    }

    std::size_t chr_index(std::uint16_t a) const override {
        const auto bank = chr_banks_[(a >> 10) & 7];
        return bank_index((bank & ~0x60u) | ((bank & 0x20) << 1) | ((bank & 0x40) >> 1), 0x400, a);
    }

    void write_prg(std::uint16_t a, std::uint8_t value, std::uint64_t cycle) override {
        Vrc2Vrc4::write_prg((a & 0xefff) | ((a & 8) << 9), value, cycle);
    }
};

class MaoVrc4 final : public CloneableMapper<MaoVrc4, Vrc2Vrc4> {
public:
    explicit MaoVrc4(const RomHeader& header) : CloneableMapper(header, {vrc4f, VrcChip::Vrc4}) {}

    void power() override {
        Vrc2Vrc4::reset();
        chr_ciram_ = false;
    }

    bool legacy_work_ram() const override { return false; }
    bool ram_enabled() const override { return false; }

    MemoryMapping cpu_mapping(std::uint16_t a, const CartridgeMemory& memory, MemoryOperation op) const override {
        if (a >= 0x6000 && a < 0x8000) {
            const auto size = memory.bytes(MemoryRegion::PrgRom).size();
            return {MemoryRegion::PrgRom, bank_index(0x0f, 0x2000, a) % size, MemoryAccess::Read};
        }
        return Vrc2Vrc4::cpu_mapping(a, memory, op);
    }

    MemoryMapping chr_mapping(std::uint16_t a, const CartridgeMemory& memory, MemoryOperation op) const override {
        if (chr_ciram_ && a >= 0x0c00 && a < 0x1000)
            return {MemoryRegion::Ciram, bank_index(1, 0x400, a), MemoryAccess::ReadWrite};
        return Vrc2Vrc4::chr_mapping(a, memory, op);
    }

    void write_prg(std::uint16_t a, std::uint8_t value, std::uint64_t cycle) override {
        switch (a & 0xf800) {
        case 0xd800: chr_ciram_ = true; break;
        case 0xe800: chr_ciram_ = false; break;
        default: Vrc2Vrc4::write_prg(a, value, cycle); break;
        }
    }

private:
    void sync_state(StateArchive& state) override {
        Vrc2Vrc4::sync_state(state);
        state.field(chr_ciram_);
    }

    bool chr_ciram_{};
};

class ShuiGuanPipe final : public CloneableMapper<ShuiGuanPipe, Vrc2Vrc4> {
public:
    explicit ShuiGuanPipe(const RomHeader& header) : CloneableMapper(header, {vrc4e, VrcChip::Vrc4}) {}

    void power() override { reset(); }
    void reset() override {
        Vrc2Vrc4::reset();
        low_bank_ = 0;
    }
    bool legacy_work_ram() const override { return false; }

    MemoryMapping cpu_mapping(std::uint16_t a, const CartridgeMemory& memory, MemoryOperation op) const override {
        if (a >= 0x6000 && a < 0x8000)
            return {MemoryRegion::PrgRom, bank_index(low_bank_, 0x2000, a) % prg_size_, MemoryAccess::Read};
        return Vrc2Vrc4::cpu_mapping(a, memory, op);
    }

    void write_memory_register(std::uint16_t a, std::uint8_t v, std::uint64_t cycle,
                               CartridgeMemory& memory) override {
        if (a >= 0x6000 && a < 0x8000) low_bank_ = a & 0x0f;
        else Vrc2Vrc4::write_memory_register(a, v, cycle, memory);
    }

private:
    void sync_state(StateArchive& state) override {
        Vrc2Vrc4::sync_state(state);
        state.field(low_bank_);
        state.valid &= low_bank_ < 16;
    }

    std::uint8_t low_bank_{};
};

class Ctc31 final : public CloneableMapper<Ctc31, Vrc2Vrc4> {
public:
    explicit Ctc31(const RomHeader& header) : CloneableMapper(header, {vrc4f, VrcChip::Vrc2}) {}

    void power() override {
        Vrc2Vrc4::reset();
        lower_ = upper_ = prescaler_ = 0;
        counting_ = pending_ = false;
    }
    void reset() override {}

    void write_prg(std::uint16_t a, std::uint8_t v, std::uint64_t cycle) override {
        if (a >= 0xf000) {
            switch (a & 3) {
            case 0: counting_ = false; break;
            case 1:
                pending_ = false;
                if (!counting_) {
                    lower_ = v & 0x0f;
                    upper_ = v >> 4;
                }
                break;
            case 2: counting_ = true; break;
            }
        } else if (a >= 0xb000) {
            if (!(a & 1)) {
                write_chr_bank(a, v, 0x0f);
                write_chr_bank(a | 1, v >> 4, 0x0f);
            }
        } else if (!(a & 3)) Vrc2Vrc4::write_prg(a, v, cycle);
    }

    void clock_m2(std::uint64_t) override {
        if (pending_) {
            prescaler_ = 0;
        } else if ((++prescaler_ & 0x7f) == 0x40 && counting_) {
            lower_ = (lower_ + 1) & 0x0f;
            if (lower_ == 0x0f) {
                upper_ = (upper_ + 1) & 0x0f;
                pending_ = upper_ == 0x0f;
            }
        }
    }
    bool irq() const override { return pending_; }

private:
    void sync_state(StateArchive& state) override {
        Vrc2Vrc4::sync_state(state);
        state.fields(lower_, upper_, prescaler_, counting_, pending_);
        state.valid &= lower_ < 16 && upper_ < 16;
    }

    std::uint8_t lower_{}, upper_{}, prescaler_{};
    bool counting_{}, pending_{};
};

class L1A16 final : public CloneableMapper<L1A16, Vrc2Vrc4> {
public:
    explicit L1A16(const RomHeader& header)
        : CloneableMapper(header, {vrc4e, VrcChip::Vrc4, VrcMicrowire::Disabled, false, VrcIrqWiring::ClearOnly}) {}

    void power() override { reset(); }
    void reset() override {
        Vrc2Vrc4::reset();
        Vrc2Vrc4::write_prg(0x9008, 1, 0);
        outer_ = 0;
    }
    std::optional<std::size_t> fixed_prg_ram_size() const override { return 0x800; }

    std::size_t prg_index(std::uint16_t a) const override {
        return bank_index(((outer_ & 3) << 4) | (prg_bank(a, 0x0f) & 0x0f), 0x2000, a);
    }
    std::size_t chr_index(std::uint16_t a) const override {
        return bank_index(((outer_ & 3) << 7) | (chr_banks_[a >> 10] & 0x7f), 0x400, a);
    }
    MemoryMapping cpu_mapping(std::uint16_t a, const CartridgeMemory& memory, MemoryOperation op) const override {
        if (a >= 0x7000 && a < 0x8000) return {};
        return Vrc2Vrc4::cpu_mapping(a, memory, op);
    }
    void write_memory_register(std::uint16_t a, std::uint8_t v, std::uint64_t cycle,
                               CartridgeMemory& memory) override {
        if ((a & 0xf800) == 0x6800 && ram_enabled() && !(outer_ & 8)) outer_ = v & 0x0b;
        Vrc2Vrc4::write_memory_register(a, v, cycle, memory);
    }

private:
    void sync_state(StateArchive& state) override {
        Vrc2Vrc4::sync_state(state);
        state.field(outer_);
        state.valid &= !(outer_ & ~0x0b);
    }

    std::uint8_t outer_{};
};

class Yy840820c final : public CloneableMapper<Yy840820c, Vrc2Vrc4> {
public:
    explicit Yy840820c(const RomHeader& header) : CloneableMapper(header, {vrc4f, VrcChip::Vrc4}) {}

    void power() override { reset(); }
    void reset() override {
        Vrc2Vrc4::reset();
        for (unsigned slot = 0; slot < chr_banks_.size(); ++slot) chr_banks_[slot] = slot;
        Vrc2Vrc4::write_prg(0x9000, 0, 0);
        Vrc2Vrc4::write_prg(0x9002, 1, 0);
        outer_ = 0xc0;
        chr_slot_ = 0;
    }
    std::size_t prg_index(std::uint16_t a) const override {
        if (!(outer_ & 0x80)) return bank_index(prg_bank(a, 0x0f) & 0x0f, 0x2000, a);
        return bank_index(((outer_ >> 5) & 6) | ((chr_banks_[chr_slot_] >> 2) & 1), 0x8000, a);
    }
    std::size_t chr_index(std::uint16_t a) const override {
        if (!(outer_ & 0x80)) return Vrc2Vrc4::chr_index(a);
        const auto bank = 0x40 | ((outer_ >> 3) & 8) | (chr_banks_[(a >> 10) & 7] & 7);
        return bank_index(bank, 0x2000, a);
    }
    void ppu_bus(const PpuBusEvent& event) override { chr_slot_ = (event.address >> 10) & 7; }
    void write_prg(std::uint16_t a, std::uint8_t value, std::uint64_t cycle) override {
        outer_ = a & 0xc0;
        Vrc2Vrc4::write_prg(a, value, cycle);
    }

private:
    void sync_state(StateArchive& state) override {
        Vrc2Vrc4::sync_state(state);
        state.fields(outer_, chr_slot_);
        state.valid &= chr_slot_ < 8;
    }

    std::uint8_t outer_{0xc0}, chr_slot_{};
};

class DatachMulticart final : public CloneableMapper<DatachMulticart, Vrc2Vrc4> {
public:
    explicit DatachMulticart(const RomHeader& header) : CloneableMapper(header, {vrc4e, VrcChip::Vrc4}) {}

    void power() override { reset(); }
    void reset() override {
        Vrc2Vrc4::reset();
        chr_slot_ = 0;
    }
    bool accepts_memory_layout(const RomHeader& header) const override {
        return !header.chr_rom_size && Vrc2Vrc4::accepts_memory_layout(header);
    }
    std::size_t prg_index(std::uint16_t a) const override {
        return bank_index(((chr_banks_[chr_slot_] & 8) << 2) | prg_bank(a, 0x1f), 0x2000, a);
    }
    std::size_t chr_index(std::uint16_t a) const override {
        return bank_index(chr_banks_[a >> 10] & 7, 0x400, a);
    }
    void write_prg(std::uint16_t a, std::uint8_t v, std::uint64_t cycle) override {
        if (a >= 0xb000 && a < 0xf000) {
            if (!(a & 4)) write_chr_bank(a, v, 0);
        } else Vrc2Vrc4::write_prg(a, v, cycle);
    }
    void ppu_bus(const PpuBusEvent& event) override { chr_slot_ = (event.address >> 10) & 7; }

private:
    void sync_state(StateArchive& state) override {
        Vrc2Vrc4::sync_state(state);
        state.field(chr_slot_);
        state.valid &= chr_slot_ < 8;
    }

    std::uint8_t chr_slot_{};
};

class Ax40g final : public CloneableMapper<Ax40g, Vrc2Vrc4> {
public:
    explicit Ax40g(const RomHeader& header) : CloneableMapper(header, {vrc4f, VrcChip::Vrc2}) {}

    MemoryMapping nametable_mapping(std::uint16_t a, MemoryOperation) const override {
        const auto page = (chr_banks_[(a >> 11) & 1] >> 7) & 1;
        return {MemoryRegion::Ciram, bank_index(page, 0x400, a), MemoryAccess::ReadWrite};
    }
};

}

std::span<const MapperRegistration> vrc_regional_registrations() {
    static constexpr MapperRegistration entries[]{
        {{183, 0}, "Shui Guan Pipe", make_mapper<ShuiGuanPipe>},
        {{222, 0}, "CTC-31 / Super Bros. 8", make_mapper<Ctc31>},
        {{252, 0}, "Waixing VRC4 (Sangokushi)", make_mapper<WaixingVrc4>},
        {{253, 0}, "Waixing VRC4 (Dragon Ball Z)", make_mapper<WaixingVrc4>},
        {{362, 0}, "J.Y. 830506C", make_mapper<SuperHik>},
        {{384, 0}, "L1A16", make_mapper<L1A16>},
        {{398, 0}, "YY840820C", make_mapper<Yy840820c>},
        {{447, 0}, "KL-06", make_mapper<Kl06>},
        {{520, 0}, "Datach 2-in-1", make_mapper<DatachMulticart>},
        {{527, 0}, "UNL-AX-40G", make_mapper<Ax40g>},
        {{529, 0}, "YY0807/J-2148/T-230", make_mapper<T230>},
        {{530, 0}, "UNL-AX5705", make_mapper<Ax5705>},
        {{542, 0}, "Mao Zedong's Birthday VRC4", make_mapper<MaoVrc4>},
        {{544, 0}, "Waixing FS306", make_mapper<WaixingFs306>},
    };
    return entries;
}

}
