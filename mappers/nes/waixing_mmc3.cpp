#include "common/patch.hpp"
#include "nes/mmc3.hpp"
#include "nes/board.hpp"
#include "nes/mapper_registry.hpp"
#include "nes/mmc3_banking.hpp"
#include "nes/waixing_gal.hpp"
#include "nes/waixing_memory.hpp"
#include "nes/state_archive.hpp"

namespace nespole::nes {
namespace {

constexpr std::size_t prg_page = 0x2000, chr_page = 0x400;

class WaixingMixedChr final : public CloneableMapper<WaixingMixedChr, Mmc3> {
public:
    explicit WaixingMixedChr(const RomHeader& header)
        : CloneableMapper(header), mapper_(header.mapper),
          legacy_(header.format != RomFormat::Nes2),
          outer_decode_(mapper_ == 191 && (submapper_ == 1 || (legacy_ && header.chr_rom_size == 0x40000))) {}

    void power() override {
        Mmc3::power();
        outer_ = 0;
    }

    void configure_memory(CartridgeMemory& memory) const override {
        if (legacy_ && !memory.bytes(MemoryRegion::ChrRom).empty())
            memory.add_board_region(waixing::extra_chr_ram, (mapper_ == 192 ? 4 : 2) * chr_page, false);
    }

    std::size_t prg_index(std::uint16_t a) const override {
        if (!outer_decode_) return Mmc3::prg_index(a);
        auto bank = prg_bank(a, 0x1f);
        if (a & 0x4000) bank = (bank & ~6u) | (outer_ << 1);
        return bank_index(bank, prg_page, a);
    }

    void write_prg(std::uint16_t a, std::uint8_t value, std::uint64_t cycle) override {
        if (outer_decode_ && (a & 0xf0ff) == 0x90aa) outer_ = value & 3;
        else Mmc3::write_prg(a, value, cycle);
    }

    std::size_t chr_index(std::uint16_t a) const override {
        auto bank = chr_bank(a);
        if (outer_decode_) bank = (bank & 0x7f) | (outer_ != 3 ? 0x80 : 0);
        return bank_index(bank, chr_page, a);
    }

    MemoryMapping chr_mapping(std::uint16_t a, const CartridgeMemory& memory, MemoryOperation op) const override {
        if (!memory.bytes(MemoryRegion::ChrRom).empty()) {
            const auto bank = chr_bank(a);
            if (mapper_ == 191) {
                if ((!outer_decode_ || outer_ == 3) && (bank & 0x80))
                    return waixing::map(memory, waixing::chr_ram_regions, bank_index(bank & 1, chr_page, a));
            } else {
                const auto first_ram_bank = mapper_ == 194 ? 0u : 8u;
                if (bank >= first_ram_bank) {
                    const auto offset = bank_index(bank - first_ram_bank, chr_page, a);
                    if (offset < waixing::capacity(memory, waixing::chr_ram_regions))
                        return waixing::map(memory, waixing::chr_ram_regions, offset);
                }
            }
        }
        return Mmc3::chr_mapping(a, memory, op);
    }

protected:
    void sync_state(StateArchive& state) override {
        Mmc3::sync_state(state);
        state.field(outer_);
        state.valid &= outer_ <= 3;
    }

private:
    const unsigned mapper_;
    const bool legacy_, outer_decode_;
    std::uint8_t outer_{};
};

class WaixingFs303 final : public CloneableMapper<WaixingFs303, Mmc3> {
public:
    explicit WaixingFs303(const RomHeader& header)
        : CloneableMapper(header), legacy_(header.format != RomFormat::Nes2) {}

    void power(CartridgeMemory& memory) override {
        Mmc3::power();
        gal_ = {};
        constexpr std::size_t patch_offset = 0x41cc - RomHeader::header_size;
        constexpr std::uint8_t patch[]{0x60, 0xea, 0xea, 0xea};
        const auto prg = memory.bytes(MemoryRegion::PrgRom);
        // NESdev documents this patch replacing Captain Tsubasa II's GAL setup.
        if (prg.size() >= patch_offset + std::size(patch) &&
            std::ranges::equal(prg.subspan(patch_offset, std::size(patch)), patch))
            gal_.observe_write(0x82);
    }

    void configure_memory(CartridgeMemory& memory) const override {
        gal_.configure_memory(memory);
        if (legacy_) {
            const auto crc = crc32(memory.bytes(MemoryRegion::PrgRom));
            // The two God Slayer releases use 4 KiB of separate volatile WRAM.
            if (crc == 0xcd8ff973 || crc == 0x095da3a2)
                memory.add_board_region(MemoryRegion::Board, 0x1000, false);
        }
    }

    MemoryMapping cpu_mapping(std::uint16_t a, const CartridgeMemory& memory, MemoryOperation op) const override {
        if (a >= 0x5000 && a < 0x6000 && !memory.bytes(MemoryRegion::Board).empty())
            return {MemoryRegion::Board, std::size_t(a - 0x5000), MemoryAccess::ReadWrite};
        if (memory.bytes(MemoryRegion::PrgRam).size() >= 0x1000 &&
            memory.bytes(MemoryRegion::PrgNvram).size() >= 0x2000) {
            if (a >= 0x5000 && a < 0x6000)
                return waixing::map(memory, std::array{MemoryRegion::PrgRam}, a - 0x5000);
            if (a >= 0x6000 && a < 0x8000) {
                if (!ram_enabled()) return {};
                return waixing::map(memory, std::array{MemoryRegion::PrgNvram}, a - 0x6000,
                                    ram_write_protected() ? MemoryAccess::Read : MemoryAccess::ReadWrite);
            }
        }
        return Mmc3::cpu_mapping(a, memory, op);
    }

    MemoryMapping chr_mapping(std::uint16_t a, const CartridgeMemory& memory, MemoryOperation op) const override {
        if (gal_.selects_ram(chr_bank(a))) return gal_.ram_mapping(memory, chr_index(a));
        return Mmc3::chr_mapping(a, memory, op);
    }

    void ppu_bus(const PpuBusEvent& event) override {
        Mmc3::ppu_bus(event);
        if (event.address < 0x2000 && event.phase == PpuBusPhase::Write)
            gal_.observe_write(chr_bank(event.address));
    }

private:
    void sync_state(StateArchive& state) override {
        Mmc3::sync_state(state);
        gal_.sync_state(state);
    }

    const bool legacy_;
    waixing::ChrGal<0x0a, 0x2000> gal_;
};

class WaixingF003 final : public CloneableMapper<WaixingF003, Mmc3> {
public:
    using CloneableMapper::CloneableMapper;

    void power() override {
        Mmc3::power();
        chr_slot_ = 0;
    }

    std::optional<std::size_t> fixed_prg_ram_size() const override { return prg_page; }

    std::size_t prg_index(std::uint16_t a) const override {
        const auto inner = prg_bank(a, std::min<std::size_t>(0x3f, prg_size_ / prg_page - 1));
        const auto outer = prg_size_ > 0x80000 ? (chr_bank(chr_slot_ * chr_page) & 2) << 5 : 0;
        return bank_index(inner | outer, prg_page, a);
    }

    std::size_t chr_index(std::uint16_t a) const override { return a; }

    void chr_read(std::uint16_t a) override { chr_slot_ = (a >> 10) & 3; }

    // PPU A12 is grounded at the MMC3; it sees no IRQ clock edges.
    void ppu_bus(const PpuBusEvent&) override {}

private:
    void sync_state(StateArchive& state) override {
        Mmc3::sync_state(state);
        state.field(chr_slot_);
        state.valid &= chr_slot_ < 4;
    }

    std::uint8_t chr_slot_{};
};

class WaixingTnrom final : public CloneableMapper<WaixingTnrom, Mmc3> {
public:
    explicit WaixingTnrom(const RomHeader& header)
        : CloneableMapper(header), fs309_(header.mapper == 199) {}

    std::optional<std::size_t> fixed_prg_ram_size() const override {
        return fs309_ ? std::optional<std::size_t>{4 * prg_page} : std::nullopt;
    }

    void configure_memory(CartridgeMemory& memory) const override {
        if (!fs309_ && !separate_work_ram(memory))
            memory.add_board_region(MemoryRegion::Board, 0x1000, false);
    }

    std::size_t prg_index(std::uint16_t a) const override {
        if (fs309_) return Mmc3::prg_index(a);
        auto bank = prg_bank(a, 0xff);
        if (bank & 0xc0) bank = 0x40 | (bank & 0x0f);
        return bank_index(bank, prg_page, a);
    }

    std::size_t chr_index(std::uint16_t a) const override {
        return fs309_ ? a : Mmc3::chr_index(a);
    }

    MemoryMapping chr_mapping(std::uint16_t a, const CartridgeMemory& memory, MemoryOperation) const override {
        return waixing::map(memory, waixing::chr_ram_regions, chr_index(a));
    }

    MemoryMapping cpu_mapping(std::uint16_t a, const CartridgeMemory& memory, MemoryOperation op) const override {
        if (a >= 0x5000 && a < 0x6000) {
            const auto region = separate_work_ram(memory) ? MemoryRegion::PrgRam : MemoryRegion::Board;
            return fs309_ ? waixing::map(memory, waixing::prg_ram_regions, a - 0x3000) :
                            waixing::map(memory, std::array{region}, a - 0x5000);
        }
        if (!fs309_ && a >= 0x6000 && a < 0x8000 && separate_work_ram(memory)) {
            if (!ram_enabled()) return {};
            return waixing::map(memory, std::array{MemoryRegion::PrgNvram}, a - 0x6000,
                                ram_write_protected() ? MemoryAccess::Read : MemoryAccess::ReadWrite);
        }
        return Mmc3::cpu_mapping(a, memory, op);
    }

protected:
    unsigned prg_register_mask() const override { return 0xff; }

private:
    static bool separate_work_ram(const CartridgeMemory& memory) {
        return !memory.bytes(MemoryRegion::PrgNvram).empty() && memory.bytes(MemoryRegion::PrgRam).size() >= 0x1000;
    }

    const bool fs309_;
};

class Waixing8025 final : public CloneableMapper<Waixing8025, Mmc3> {
public:
    explicit Waixing8025(const RomHeader& header)
        : CloneableMapper(header), legacy_(header.format != RomFormat::Nes2),
          jncota_(header.mapper == 523) {
        if (legacy_ && !jncota_ && !header.battery &&
            ((prg_size_ == 0x100000 && header.chr_rom_size == 0x100000) ||
             (prg_size_ == 0x40000 && header.chr_rom_size == 0x20000)))
            submapper_ = 1;
        if (legacy_ && header.chr_rom_size == 0 && (prg_size_ == 0x200000 || prg_size_ == 0x400000))
            chr_ram_size_ = 0x20000;
    }

    void power() override {
        Mmc3::power();
        outer_.fill(0);
        banks_ = {0, 2, 4, 5, 6, 7, 0, 1};
        extra_ = {0xfe, 0xff, 0xff, 0xff};
        ram_ = jncota_ ? 0 : fs005() ? 0xc0 : 0x80;
        mirror_reg_ = latch_ = prg_high_ = 0;
        speech_busy_ = submapper_ == 4 ? speech_reset_cycles : 0;
    }

    void reset() override { power(); }
    unsigned dip_count() const override { return 3; }

    std::size_t legacy_work_ram_size(const RomHeader& header) const override {
        return fs005() ? 4 * prg_page : Mmc3::legacy_work_ram_size(header);
    }

    void configure_memory(CartridgeMemory& memory) const override {
        if (legacy_ && prg_size_ == 0x200000 && memory.bytes(MemoryRegion::ChrRom).size() == 0x80000)
            memory.add_board_region(waixing::extra_chr_ram, 0x2000, false);
    }

    Mirror mirror() const override {
        if (jncota_) return initial_mirror_;
        if (fs005() && (ram_ & 0x20) && (mirror_reg_ & 2))
            return mirror_reg_ & 1 ? Mirror::Upper : Mirror::Lower;
        return hv_mirror(mirror_reg_);
    }

    std::size_t prg_index(std::uint16_t a) const override {
        const unsigned slot = (a - 0x8000) >> 13;
        const auto base = prg_base() << 1;
        const unsigned mode = extended() ? 0 : outer_[0] & 7;
        unsigned bank{};
        switch (mode) {
        case 0: case 1: case 2: {
            const unsigned mask = extended() || (mode == 0 && (submapper_ == 1 || submapper_ == 3)) ?
                                  0xff : 0x3f >> mode;
            auto inner = prg_bank(a, 0xff);
            const unsigned fixed_slot = (select_ & 0x40) ? 0 : 2;
            if (extended() && (slot == fixed_slot || slot == 3)) inner = extra_[slot == 3];
            bank = (base & ~mask) | (inner & mask);
            break;
        }
        case 3: bank = base | (slot & 1); break;
        case 4: bank = (base & ~3u) | slot; break;
        case 5: bank = (base & ~15u) | ((slot & 2) ? 14u : (latch_ & 7) << 1) | (slot & 1); break;
        }
        return bank_index(bank, prg_page, a);
    }

    std::size_t chr_index(std::uint16_t a) const override {
        // Jncota grounds A10 at the chip and sends PPU A10 directly to CHR ROM.
        const auto chip_a = jncota_ ? std::uint16_t(a & ~0x400) : a;
        return bank_index(chr_bank_number(chip_a), jncota_ ? 2 * chr_page : chr_page, a);
    }

private:
    unsigned chr_bank_number(std::uint16_t a) const {
        unsigned base = (unsigned(outer_[2]) << 3) | (submapper_ == 3 ? unsigned(outer_[6] & 0x0f) << 11 : 0);
        const bool small = outer_[0] & 0x10;
        if (outer_[0] & 0x40) {
            if (submapper_ == 5 || (submapper_ == 1 && !(outer_[0] & 0x20))) {
                const unsigned mask = small ? 1 : 3;
                if (submapper_ != 5) base &= ~(mask << 3);
                base |= (latch_ & mask) << 3;
            }
            return base + ((a & 0x1c00) >> 10);
        }
        const auto slot = mmc3_chr_slot(a, select_);
        const auto bank = extended() && (slot == 1 || slot == 3) ? extra_[2 + (slot >> 1)] :
                          extended() && slot < 4 ? banks_[slot >> 1] : chr_bank(a);
        const unsigned mask = small ? 0x7f : 0xff;
        return (base & ~mask) | (bank & mask);
    }

public:
    MemoryMapping chr_mapping(std::uint16_t a, const CartridgeMemory& memory, MemoryOperation op) const override {
        const auto index = bank_index(chr_bank_number(a), chr_page, a);
        const bool global_ram = !jncota_ && submapper_ <= 1 && (outer_[0] & 0x20) &&
                                !(submapper_ == 1 && (outer_[0] & 0x40)) &&
                                waixing::capacity(memory, waixing::chr_ram_regions);
        if (global_ram || (fs005() && (ram_ & 0x24) == 0x24 && index < 0x2000 &&
                          (!jncota_ || waixing::capacity(memory, waixing::chr_ram_regions))))
            return waixing::map(memory, waixing::chr_ram_regions, index);
        if (memory.bytes(MemoryRegion::ChrRom).empty() &&
            waixing::capacity(memory, waixing::chr_ram_regions) == 0x2000)
            return waixing::map(memory, waixing::chr_ram_regions, a);
        return Mmc3::chr_mapping(a, memory, op);
    }

    MemoryMapping cpu_mapping(std::uint16_t a, const CartridgeMemory& memory, MemoryOperation op) const override {
        if (a >= 0x8000) return Mmc3::cpu_mapping(a, memory, op);
        if (a < 0x5000 || !(ram_ & 0x80)) return {};
        if (jncota_) {
            if (a < 0x6000) {
                if ((ram_ & 0x60) != 0x20) return {};
                return waixing::map(memory, waixing::prg_ram_regions, bank_index(2, prg_page, a));
            }
            const bool extended_ram = ram_ & 0x20;
            return waixing::map(memory, waixing::prg_ram_regions, bank_index(extended_ram ? ram_ & 3 : 0, prg_page, a),
                                !extended_ram && (ram_ & 0x40) ? MemoryAccess::Read : MemoryAccess::ReadWrite);
        }
        if (fs005()) {
            const auto ram_mode = ram_ & 0x60;
            if (!(ram_mode & 0x40)) {
                const unsigned block = ram_mode == 0x20 ? ram_ & 1 : 0;
                return waixing::map(memory, waixing::prg_ram_regions, bank_index(block, 0x4000, a));
            }
            if (a < 0x6000) return {};
            const unsigned bank = ram_mode == 0x60 ? ram_ & 3 : 0;
            return waixing::map(memory, waixing::prg_ram_regions, bank_index(bank, prg_page, a));
        }
        if (a < 0x6000) return {};
        return waixing::map(memory, waixing::prg_ram_regions, a - 0x6000,
                            ram_ & 0x40 ? MemoryAccess::Read : MemoryAccess::ReadWrite);
    }

    CpuBusValue cpu_peek(std::uint16_t a, CpuBusValue mapped) const override {
        if (speech_port(a)) return {std::uint8_t(speech_busy_ ? 0 : 0x40), 0xff};
        return mapped;
    }

    void clock_m2(std::uint64_t cycle) override {
        Mmc3::clock_m2(cycle);
        if (speech_busy_) --speech_busy_;
    }

    void write_memory_register(std::uint16_t a, std::uint8_t value, std::uint64_t cycle,
                               CartridgeMemory& memory) override {
        if (speech_port(a)) {
            if ((value & 0xf0) != 0x50) speech_busy_ = speech_reset_cycles;
        } else if (submapper_ == 5 && (a & 0xf800) == 0x4800) {
            prg_high_ = value & 0x3f;
        } else if (a >= 0x5000 && a < 0x6000) {
            const bool registers_enabled = !fs005() || (jncota_ && !(ram_ & 0x20)) || (ram_ & 0x40);
            if (registers_enabled && (a & (0x10 << dip_value())))
                outer_[a & (submapper_ == 3 ? 7 : 3)] = value;
        } else {
            Mmc3::write_memory_register(a, value, cycle, memory);
        }
    }

    void write_prg(std::uint16_t a, std::uint8_t value, std::uint64_t cycle) override {
        latch_ = value;
        switch (a & 0xe003) {
        case 0x8000:
            if (fs005() && !(jncota_ && extended()) && (value & 0x46) == 0x46) value ^= 1;
            Mmc3::write_prg(a, value, cycle);
            break;
        case 0x8001: {
            const auto reg = select_ & (extended() ? 15 : 7);
            if (reg < banks_.size()) banks_[reg] = value;
            else if (reg < 12) extra_[reg - 8] = value;
            break;
        }
        case 0xa000: if (!jncota_) mirror_reg_ = value; break;
        case 0xa001: ram_ = value; break;
        case 0xc000: case 0xc001: case 0xe000: case 0xe001:
            Mmc3::write_prg(a, value, cycle);
            break;
        }
    }

protected:
    void sync_state(StateArchive& state) override {
        Mmc3::sync_state(state);
        state.fields(outer_, extra_, ram_, mirror_reg_, latch_, prg_high_);
        state.valid &= prg_high_ <= 0x3f;
        if (submapper_ == 4 && (state.output || !state.input.empty())) {
            state.field(speech_busy_);
            state.valid &= speech_busy_ <= speech_reset_cycles;
        }
    }

private:
    // LPC10 reset holds READY low for 16,000 clocks at 768 kHz. Speech data and audio are not emulated.
    static constexpr std::uint16_t speech_reset_cycles = (16000ull * 1789773 + 767999) / 768000;

    bool speech_port(std::uint16_t a) const { return submapper_ == 4 && (a & 0xe800) == 0x4800 && a < 0x6000; }

    bool fs005() const { return submapper_ == 2 || jncota_; }
    bool extended() const { return (submapper_ == 1 || fs005()) && (outer_[3] & 2); }

    unsigned prg_base() const {
        const unsigned base = outer_[1] & 0x7f;
        if (fs005()) return base | ((outer_[0] & 0x08) << 4) | ((outer_[0] & 0x80) << 1) |
                          ((outer_[2] & 0xc0) << 3) | ((outer_[2] & 0x20) << 6);
        switch (submapper_) {
        case 3: return base | ((outer_[5] & 0x0f) << 7);
        case 4: return base | (outer_[2] & 0x80);
        case 5: return (base & 0x1f) | (unsigned(prg_high_) << 5);
        default: return base;
        }
    }

    const bool legacy_, jncota_;
    std::array<std::uint8_t, 8> outer_{};
    std::array<std::uint8_t, 4> extra_{};
    std::uint8_t ram_{}, mirror_reg_{}, latch_{}, prg_high_{};
    std::uint16_t speech_busy_{};
};

}

std::span<const MapperRegistration> waixing_mmc3_registrations() {
    static constexpr MapperRegistration entries[]{
        {{74, 0}, "Waixing 43-393 / 860908C", make_mapper<WaixingMixedChr>},
        {{176, 0}, "8025 (LP-8002KB / SFC-12B)", make_mapper<Waixing8025>},
        {{176, 1}, "8025 (FK23C / FK23CA)", make_mapper<Waixing8025>},
        {{176, 2}, "8025 (Waixing FS005 / FS006)", make_mapper<Waixing8025>},
        {{176, 3}, "8025 (JX9003B)", make_mapper<Waixing8025>},
        {{176, 4}, "8025 (GameStar Smart Genius Deluxe)", make_mapper<Waixing8025>},
        {{176, 5}, "8025 (HST-162)", make_mapper<Waixing8025>},
        {{191, 0}, "Xianfeng Cartoon mixed CHR", make_mapper<WaixingMixedChr>},
        {{191, 1}, "Xianfeng Cartoon mixed CHR multicart", make_mapper<WaixingMixedChr>},
        {{192, 0}, "Waixing FS308", make_mapper<WaixingMixedChr>},
        {{194, 0}, "Waixing FS30x", make_mapper<WaixingMixedChr>},
        {{195, 0}, "Waixing FS303", make_mapper<WaixingFs303>},
        {{198, 0}, "Xiangfeng Cartoon TNROM-640", make_mapper<WaixingTnrom>},
        {{199, 0}, "Waixing FS309", make_mapper<WaixingTnrom>},
        {{245, 0}, "Waixing F003", make_mapper<WaixingF003>},
        {{523, 0}, "Jncota KT-xxx", make_mapper<Waixing8025>},
        {{536, 0}, "Waixing FS303 (former Columbus assignment)", make_mapper<WaixingFs303>},
        {{537, 0}, "Waixing FS303 (former Captain Tsubasa II assignment)", make_mapper<WaixingFs303>},
    };
    return entries;
}

}
