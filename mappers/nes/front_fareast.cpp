#include "nes/board.hpp"
#include "nes/mapper_registry.hpp"
#include "nes/mmc3.hpp"
#include "nes/state_archive.hpp"

namespace nespole::nes {
namespace {

class Sl5020b final : public CloneableMapper<Sl5020b, Mmc3> {
public:
    explicit Sl5020b(const RomHeader& header) : CloneableMapper(header, IrqRevision::Mmc3A) {}

    void power() override {
        Mmc3::power();
        chr_outer_ = 0;
    }

    std::size_t chr_index(std::uint16_t a) const override {
        const auto outer = a & 0x1000 ? chr_outer_ & 0x10 : chr_outer_ & 1;
        return bank_index(chr_bank(a), 0x400, a) + (outer ? 0x40000 : 0);
    }

    CpuBusValue cpu_peek(std::uint16_t a, CpuBusValue mapped) const override {
        return (a & 0xe100) == 0x4100 ? CpuBusValue{0, 1} : mapped;
    }

    void write_memory_register(std::uint16_t a, std::uint8_t value, std::uint64_t cycle,
                               CartridgeMemory& memory) override {
        if ((a & 0xe100) == 0x4100) chr_outer_ = value & 0x11;
        else Mmc3::write_memory_register(a, value, cycle, memory);
    }

private:
    void sync_state(StateArchive& state) override {
        Mmc3::sync_state(state);
        state.field(chr_outer_);
        state.valid &= !(chr_outer_ & ~0x11);
    }

    std::uint8_t chr_outer_{};
};

class MagicCard final : public CloneableMapper<MagicCard> {
public:
    explicit MagicCard(const RomHeader& header)
        : CloneableMapper(header), small_card_(header.mapper == 6 || header.mapper == 8),
          four_meg_card_(header.mapper == 12), super_(header.mapper == 17),
          initial_mode_(header.mapper == 8 ? 4 : header.mapper == 6 && header.format == RomFormat::Nes2 ?
                        header.submapper : 1),
          vertical_(header.nametable_vertical_bit) {
        power();
    }

    bool uses_header_ram() const override { return false; }

    bool accepts_memory_layout(const RomHeader& header) const override {
        return Mapper::accepts_memory_layout(header) && header.prg_rom_size <= prg_capacity() &&
               header.chr_rom_size <= (four_meg_card_ ? prg_capacity() - chr_in_prg : chr_capacity()) &&
               (!four_meg_card_ || !header.chr_rom_size || header.prg_rom_size <= chr_in_prg);
    }

    void configure_memory(CartridgeMemory& memory) const override {
        memory.add_board_region(MemoryRegion::PrgDram, prg_capacity(), false);
        memory.add_board_region(pattern, chr_capacity(), false);
        memory.add_board_region(work, 0x8000, false);
        memory.add_board_region(scratch, 0x1000, false);
    }

    bool load_trainer(std::span<const std::uint8_t, RomHeader::trainer_size> bytes) override {
        std::ranges::copy(bytes, trainer_.begin());
        trainer_loaded_ = true;
        return true;
    }

    std::optional<std::uint16_t> power_on_entry() const override {
        if (!trainer_loaded_) return std::nullopt;
        return super_ ? trainer_address() : 0x5000;
    }

    void power() override {
        latch_mode_ = std::uint8_t((initial_mode_ << 5) | (vertical_ ? 0x03 : 0x13));
        banking_mode_ = small_card_ ? 3 : 0;
        smc_mode_ = super_ ? 0x47 : 0x42;
        latch_ = 0;
        chr_locked_ = false;
        mmc4_latch_.fill(false);
        const auto banks = prg_size_ / 0x2000;
        for (unsigned i = 0; i < prg_.size(); ++i) prg_[i] = (banks + 64 - prg_.size() + i) & 0x3f;
        for (unsigned i = 0; i < chr_.size(); ++i) chr_[i] = i < 8 ? i : 0;
        reset();
    }

    void power(CartridgeMemory& memory) override {
        power();
        const auto prg = memory.bytes(MemoryRegion::PrgRom);
        const auto chr = memory.bytes(MemoryRegion::ChrRom);
        const auto preload = [&](MemoryRegion region, std::size_t offset, std::span<const std::uint8_t> bytes) {
            for (std::size_t i = 0; i < bytes.size(); ++i)
                memory.write({region, offset + i, MemoryAccess::Write}, bytes[i]);
        };

        for (std::size_t i = 0; i < prg_capacity(); ++i) {
            const auto value = small_card_ ? prg[i % prg.size()] : i < prg.size() ? prg[i] : 0;
            memory.write({MemoryRegion::PrgDram, i, MemoryAccess::Write}, value);
        }
        for (std::size_t i = 0; i < chr_capacity(); ++i) {
            const auto value = !four_meg_card_ && i < chr.size() ? chr[i] : 0;
            memory.write({pattern, i, MemoryAccess::Write}, value);
        }
        if (four_meg_card_) preload(MemoryRegion::PrgDram, chr_in_prg, chr);
        for (const auto region : {work, scratch})
            for (std::size_t i = 0; i < memory.bytes(region).size(); ++i)
                memory.write({region, i, MemoryAccess::Write}, 0);
        if (!trainer_loaded_) return;

        for (unsigned i = 0; i < trainer_.size(); ++i)
            memory.write(cpu_mapping(trainer_address() + i, memory, MemoryOperation::Write), trainer_[i]);
        if (!super_) {
            // The copier BIOS calls the trainer and then reads the possibly changed game vector.
            constexpr std::uint8_t boot[]{0x20, 0x03, 0x70, 0x6c, 0xfc, 0xff};
            preload(scratch, 0, boot);
        }
    }

    void reset() override {
        irq_counter_ = fds_phase_ = 0;
        irq_enabled_ = irq_ = fds_enabled_ = a12_ = false;
    }

    std::size_t prg_index(std::uint16_t a) const override {
        if (!(banking_mode_ & 1) || !(smc_mode_ & 0x40))
            return bank_index(prg_[(a >> 13) & 3], 0x2000, a);

        const bool upper = a >= 0xc000;
        switch (latch_mode_ >> 5) {
        case 0: return bank_index(upper ? 7 : latch_ & 7, 0x4000, a);
        case 1: return bank_index(upper ? 7 : (latch_ >> 2) & 15, 0x4000, a);
        case 2: return bank_index(upper ? 15 : latch_ & 15, 0x4000, a);
        case 3: return bank_index(upper ? latch_ & 15 : 15, 0x4000, a);
        case 4: return bank_index((latch_ >> 4) & 3, 0x8000, a);
        default: return bank_index(3, 0x8000, a);
        }
    }

    MemoryMapping cpu_mapping(std::uint16_t a, const CartridgeMemory&, MemoryOperation) const override {
        if (smc_mode_ & 0x80) return {};
        if (a >= 0x5000 && a < 0x6000) return {scratch, a & std::size_t(0xfff), MemoryAccess::ReadWrite};
        if (a < 0x6000) return {};
        const auto access = latch_mode_ & 2 ? MemoryAccess::Read : MemoryAccess::ReadWrite;
        if (a < 0x8000) {
            if (!(smc_mode_ & 0x40) && access == MemoryAccess::ReadWrite)
                return {MemoryRegion::PrgDram, bank_index(prg_[3], 0x2000, a) % prg_capacity(), access};
            return {work, bank_index((smc_mode_ >> 4) & 3, 0x2000, a), MemoryAccess::ReadWrite};
        }
        if (!(smc_mode_ & 0x40) && a >= 0xc000) return {};
        return {MemoryRegion::PrgDram, prg_index(a) % prg_capacity(), access};
    }

    std::size_t chr_index(std::uint16_t a) const override {
        if (smc_mode_ & 1) {
            unsigned slot = (a >> 10) & 7;
            if (mmc4_mode()) {
                slot = (slot & 5) | (mmc4_latch_[(a >> 12) & 1] ? 2 : 0);
                return bank_index(chr_[slot] >> 2, 0x1000, a);
            }
            return bank_index(chr_[slot], 0x400, a);
        }
        unsigned bank{};
        if (!(smc_mode_ & 0x40) || !(banking_mode_ & 1)) bank = latch_ & 3;
        else switch (latch_mode_ >> 5) {
        case 1: case 4: case 5: bank = latch_ & 3; break;
        case 3: bank = (latch_ >> 4) & 3; break;
        case 6: bank = latch_ & 1; break;
        }
        return bank_index(bank, 0x2000, a);
    }

    MemoryMapping chr_mapping(std::uint16_t a, const CartridgeMemory&, MemoryOperation) const override {
        if (smc_mode_ & 0x80) return {};
        const auto access = chr_locked_ || ((latch_mode_ & 0xe1) >= 0x81) ?
                            MemoryAccess::Read : MemoryAccess::ReadWrite;
        return {pattern, chr_index(a) % chr_capacity(), access};
    }

    Mirror mirror() const override {
        if (latch_mode_ & 1) return latch_mode_ & 0x10 ? Mirror::Horizontal : Mirror::Vertical;
        return latch_mode_ & 0x10 ? Mirror::Upper : Mirror::Lower;
    }

    MemoryMapping nametable_mapping(std::uint16_t a, MemoryOperation op) const override {
        if ((smc_mode_ & 0x82) == 0)
            return {pattern, bank_index(chr_[8 + ((a >> 10) & 3)], 0x400, a) % chr_capacity(),
                    MemoryAccess::ReadWrite};
        return Mapper::nametable_mapping(a, op);
    }

    CpuBusValue cpu_peek(std::uint16_t a, CpuBusValue mapped) const override {
        if (a == 0x4500)
            return {std::uint8_t(0x40 | ((latch_mode_ & 0xc0) >> 2) | ((latch_mode_ & 0x20) >> 3) |
                                ((latch_mode_ & 0x10) >> 1) | (latch_mode_ & 3)), 0xff};
        if (a == 0x4501)
            return {std::uint8_t((latch_ & 0xf0) | ((latch_ & 3) << 2) | banking_mode_), 0xff};
        return mapped;
    }

    void write_memory_register(std::uint16_t a, std::uint8_t value, std::uint64_t, CartridgeMemory&) override {
        if (a >= 0x8000) {
            if ((latch_mode_ & 2) && (smc_mode_ & 0xc0) == 0x40) {
                latch_ = value;
                if (banking_mode_) prg_[(a >> 13) & 3] = value >> 2;
            }
        } else if (a >= 0x42fc && a <= 0x42ff) {
            latch_mode_ = (value & 0xf0) | (a & 3);
            if (latch_mode_ & 0x80) chr_locked_ = false;
        } else if (a >= 0x43fc && a <= 0x43ff) {
            banking_mode_ = a & 3;
            latch_ = (latch_ & 0xfc) | (value & 3);
        } else if (a >= 0x4504 && a <= 0x4507) {
            prg_[a & 3] = banking_mode_ ? value >> 2 : value & 0x3f;
        } else if (a >= 0x4510 && a <= 0x451b) {
            chr_[a - 0x4510] = value;
        } else switch (a) {
        case 0x4024: if (small_card_) irq_ = false; break;
        case 0x4025:
            if (small_card_) {
                irq_ = false;
                fds_enabled_ = value & 0x80;
                if (value & 0x42) fds_phase_ = 0;
            }
            break;
        case 0x4500: smc_mode_ = value; break;
        case 0x4501: irq_enabled_ = irq_ = false; break;
        case 0x4502: irq_counter_ = (irq_counter_ & 0xff00) | value; irq_ = false; break;
        case 0x4503: irq_counter_ = (irq_counter_ & 0xff) | (value << 8); irq_enabled_ = true; irq_ = false; break;
        }
    }

    void clock_m2(std::uint64_t) override {
        if (fds_enabled_) {
            fds_phase_ += 12;
            if (fds_phase_ >= fds_irq_period) {
                fds_phase_ -= fds_irq_period;
                if (!irq_enabled_) irq_ = true;
            }
        }
        if (!(smc_mode_ & 8)) clock_irq();
    }

    void ppu_bus(const PpuBusEvent& event) override {
        const bool high = event.address & 0x1000;
        if ((smc_mode_ & 8) && high && !a12_) clock_irq();
        a12_ = high;
        if (event.phase == PpuBusPhase::Write && event.address < 0x2000 && (latch_mode_ & 0xe1) >= 0xa0 &&
            !(latch_mode_ & 1))
            chr_locked_ = latch_mode_ & 0x10;
    }

    void chr_read(std::uint16_t a) override {
        const auto trigger = a & 0x0ff8;
        if (mmc4_mode() && (trigger == 0x0fd8 || trigger == 0x0fe8))
            mmc4_latch_[a >> 12 & 1] = trigger == 0x0fe8;
    }

    bool irq() const override { return irq_; }

private:
    static constexpr auto pattern = MemoryRegion::Board;
    static constexpr auto work = static_cast<MemoryRegion>(0x101);
    static constexpr auto scratch = static_cast<MemoryRegion>(0x102);
    static constexpr std::size_t chr_in_prg = 0x40000;
    static constexpr unsigned fds_irq_period = 1792;

    std::size_t prg_capacity() const { return small_card_ ? 0x40000 : 0x80000; }
    std::size_t chr_capacity() const { return super_ ? 0x40000 : 0x8000; }
    std::uint16_t trainer_address() const {
        return super_ && submapper_ ? 0x5c00 + (submapper_ << 8) : 0x7000;
    }
    bool mmc4_mode() const { return (smc_mode_ & 0x85) == 1; }
    void clock_irq() {
        if (irq_enabled_ && ++irq_counter_ == 0) {
            irq_ = true;
            irq_enabled_ = false;
        }
    }

    void sync_state(StateArchive& state) override {
        state.fields(latch_mode_, banking_mode_, smc_mode_, latch_, prg_, chr_, mmc4_latch_, chr_locked_,
                     irq_counter_, fds_phase_, irq_enabled_, irq_, fds_enabled_, a12_);
        state.valid &= !(latch_mode_ & 0x0c) && banking_mode_ < 4 && fds_phase_ < fds_irq_period;
        for (auto bank : prg_) state.valid &= bank < 64;
    }

    const bool small_card_, four_meg_card_, super_;
    const unsigned initial_mode_;
    const bool vertical_;
    std::array<std::uint8_t, RomHeader::trainer_size> trainer_{};
    std::array<std::uint8_t, 4> prg_{};
    std::array<std::uint8_t, 12> chr_{};
    std::array<bool, 2> mmc4_latch_{};
    std::uint8_t latch_mode_{}, banking_mode_{}, smc_mode_{}, latch_{};
    std::uint16_t irq_counter_{}, fds_phase_{};
    bool trainer_loaded_{}, chr_locked_{}, irq_enabled_{}, irq_{}, fds_enabled_{}, a12_{};
};

}

std::span<const MapperRegistration> front_fareast_registrations() {
    static constexpr MapperRegistration entries[]{
        {{6, 0}, "FFE Magic Card (UNROM)", make_mapper<MagicCard>},
        {{6, 1}, "FFE Magic Card (UN1ROM+CHRSW)", make_mapper<MagicCard>},
        {{6, 2}, "FFE Magic Card (UOROM)", make_mapper<MagicCard>},
        {{6, 3}, "FFE Magic Card (reverse UOROM+CHRSW)", make_mapper<MagicCard>},
        {{6, 4}, "FFE Magic Card (GNROM)", make_mapper<MagicCard>},
        {{6, 5}, "FFE Magic Card (CNROM-256)", make_mapper<MagicCard>},
        {{6, 6}, "FFE Magic Card (CNROM-128)", make_mapper<MagicCard>},
        {{6, 7}, "FFE Magic Card (NROM-256)", make_mapper<MagicCard>},
        {{8, 0}, "FFE Magic Card (GNROM alias)", make_mapper<MagicCard>},
        {{12, 0}, "SL-5020B", make_mapper<Sl5020b>},
        {{12, 1}, "FFE Magic Card 4M", make_mapper<MagicCard>},
        {{17, 0}, "FFE Super Magic Card", make_mapper<MagicCard>},
        {{17, 1}, "FFE Super Magic Card ($5D00 trainer)", make_mapper<MagicCard>},
        {{17, 2}, "FFE Super Magic Card ($5E00 trainer)", make_mapper<MagicCard>},
        {{17, 3}, "FFE Super Magic Card ($5F00 trainer)", make_mapper<MagicCard>},
    };
    return entries;
}

}
