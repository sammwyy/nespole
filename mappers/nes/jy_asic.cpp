#include "nes/jy_asic.hpp"
#include "nes/board.hpp"
#include "nes/mapper_registry.hpp"
#include "nes/state_archive.hpp"

#include <optional>

namespace nespole::nes {
namespace {

class JyAsic final : public CloneableMapper<JyAsic> {
public:
    JyAsic(const RomHeader& header, JyBoardConfig config)
        : CloneableMapper(header), config_(config), chr_rom_size_(header.chr_rom_size) { power(); }

    void power() override {
        s_ = {};
        irq_enable_cycle_.reset();
    }

    void reset() override {
        if (config_.reset_chr_latches_and_irq) {
            s_.chr_latch = {};
            s_.irq = false;
        }
    }

    unsigned dip_count() const override { return 2; }
    std::size_t legacy_work_ram_size(const RomHeader& header) const override {
        const auto declared = header.prg_ram_size + header.prg_nvram_size;
        if (config_.legacy_work_ram) return 0x2000;
        return declared ? declared : Mapper::legacy_work_ram_size(header);
    }

    std::size_t prg_index(std::uint16_t a) const override {
        const auto mode = s_.control[0] & 3;
        const unsigned shift = mode < 2 ? 2 - mode : 0;
        const unsigned slot = (a >> 13) & 3;
        const unsigned offset = slot & ((1u << shift) - 1);
        const auto outer = banks().prg;
        unsigned bank;
        if (a < 0x8000) {
            bank = (prg_reg(3) << shift) | ((1u << shift) - 1);
        } else if (slot >= (4u - (1u << shift)) && !(s_.control[0] & 4)) {
            bank = (outer.mask & ~((1u << shift) - 1)) | offset;
        } else {
            bank = (prg_reg(slot | ((1u << shift) - 1)) << shift) | offset;
        }
        return bank_index(outer.select(bank), 0x2000, a);
    }

    MemoryMapping cpu_mapping(std::uint16_t a, const CartridgeMemory& memory, MemoryOperation op) const override {
        if (a >= 0x6000 && a < 0x8000 && (s_.control[0] & 0x80))
            return {MemoryRegion::PrgRom, prg_index(a) % prg_size_, MemoryAccess::Read};
        return Mapper::cpu_mapping(a, memory, op);
    }

    std::size_t chr_index(std::uint16_t a) const override {
        const auto mode = chr_mode();
        const auto shift = 3 - mode;
        const unsigned slot = (a >> 10) & 7;
        unsigned reg = slot & ~((1u << shift) - 1);
        if (mode == 1 && (s_.control[3] & 0x80) && s_.chr_latch[slot >> 2]) reg |= 2;
        const auto bank = (unsigned(s_.chr[reg]) << shift) | (slot & ((1u << shift) - 1));
        return bank_index(banks().chr.select(bank), 0x400, a);
    }

    MemoryMapping chr_mapping(std::uint16_t a, const CartridgeMemory& memory, MemoryOperation op) const override {
        if (op == MemoryOperation::Write && !(s_.control[2] & 0x40)) return {};
        return Mapper::chr_mapping(a, memory, op);
    }

    void chr_read(std::uint16_t a) override {
        if (!(s_.control[3] & 0x80)) return;
        switch (a & 0x0ff8) {
        case 0x0fd8: s_.chr_latch[(a >> 12) & 1] = false; break;
        case 0x0fe8: s_.chr_latch[(a >> 12) & 1] = true; break;
        }
    }

    Mirror mirror() const override {
        constexpr Mirror modes[]{Mirror::Vertical, Mirror::Horizontal, Mirror::Lower, Mirror::Upper};
        return modes[s_.control[1] & 3];
    }

    MemoryMapping nametable_mapping(std::uint16_t a, MemoryOperation op) const override {
        const bool forced = config_.nametables == JyNametables::AlwaysExtended;
        const bool rom = forced || (s_.control[0] & 0x20);
        if (config_.nametables == JyNametables::Disabled || !(rom || (s_.control[1] & 8)))
            return Mapper::nametable_mapping(a, op);
        const auto bank = s_.nt[(a >> 10) & 3];
        if (rom && ((s_.control[0] & 0x40) || ((bank ^ s_.control[2]) & 0x80)) &&
            (op == MemoryOperation::Read || (config_.rom_nametables_read_only && chr_rom_size_))) {
            if (!chr_rom_size_) return {};
            const auto chr_bank = config_.bank_rom_nametables ? banks().chr.select(bank) : bank;
            return {MemoryRegion::ChrRom, bank_index(chr_bank, 0x400, a) % chr_rom_size_, MemoryAccess::Read};
        }
        return {MemoryRegion::Ciram, bank_index(bank & 1, 0x400, a), MemoryAccess::ReadWrite};
    }

    CpuBusValue cpu_peek(std::uint16_t a, CpuBusValue mapped) const override {
        if (a == 0x5000 || a == 0x5400 || a == 0x5c00) return {std::uint8_t(dip_value() << 6), 0xc0};
        switch (a & 0xf803) {
        case 0x5800: return {std::uint8_t(s_.product), 0xff};
        case 0x5801: return {std::uint8_t(s_.product >> 8), 0xff};
        case 0x5802: return {s_.accumulator, 0xff};
        case 0x5803: return {s_.test, 0xff};
        default: return mapped;
        }
    }

    void write_memory_register(std::uint16_t a, std::uint8_t v, std::uint64_t cycle, CartridgeMemory&) override {
        const auto reg = a & 7;
        switch (a >> 12) {
        case 5:
            switch (a & 0xf803) {
            case 0x5800: s_.multiplicand = v; break;
            case 0x5801:
                s_.multiply_input = s_.multiplicand;
                s_.multiplier = v;
                s_.product = 0;
                s_.multiply_step = 0;
                break;
            case 0x5802: s_.accumulator += v; break;
            case 0x5803: s_.accumulator = 0; s_.test = v; break;
            }
            break;
        case 8: if (!(a & 0x800)) s_.prg[reg & 3] = v; break;
        case 9: if (!(a & 0x800)) s_.chr[reg] = (s_.chr[reg] & 0xff00) | v; break;
        case 0xa: if (!(a & 0x800)) s_.chr[reg] = (s_.chr[reg] & 0xff) | (unsigned(v) << 8); break;
        case 0xb:
            if (!(a & 0x800)) {
                auto& bank = s_.nt[reg & 3];
                bank = (reg & 4) ? (bank & 0xff) | (unsigned(v) << 8) : (bank & 0xff00) | v;
            }
            break;
        case 0xc: write_irq(reg, v, cycle); break;
        case 0xd: if (!(a & 0x800)) s_.control[reg & 3] = v; break;
        }
    }

    void clock_m2(std::uint64_t cycle) override {
        // The M2 rise precedes the enable write on the same CPU cycle.
        if (irq_enable_cycle_ != cycle) clock_irq(IrqSource::M2);
        irq_enable_cycle_.reset();
        if (s_.multiply_step == 8) return;
        const unsigned bit = 1u << s_.multiply_step++;
        if (s_.multiplier & bit) s_.product += unsigned(s_.multiply_input) * bit;
    }

    void ppu_bus(const PpuBusEvent& event) override {
        const bool a12 = event.address & 0x1000;
        if (a12 && !s_.a12) clock_irq(IrqSource::A12);
        s_.a12 = a12;
        if (event.phase == PpuBusPhase::Read) clock_irq(IrqSource::PpuRead);
    }

    bool cpu_write(std::uint16_t, std::uint8_t, std::uint64_t) override {
        clock_irq(IrqSource::CpuWrite);
        return false;
    }

    bool irq() const override { return s_.irq; }

private:
    enum class IrqSource { M2, A12, PpuRead, CpuWrite };

    unsigned chr_mode() const { return (s_.control[0] >> 3) & 3; }
    JyOuterBanks banks() const { return config_.outer_banks(s_.control[3], chr_mode()); }

    unsigned prg_reg(unsigned reg) const {
        const unsigned value = s_.prg[reg];
        if ((s_.control[0] & 3) != 3) return value;
        unsigned reversed{};
        for (unsigned i = 0; i < 7; ++i) reversed = (reversed << 1) | ((value >> i) & 1);
        return reversed;
    }

    void write_irq(unsigned reg, std::uint8_t v, std::uint64_t cycle) {
        if (reg == 3 || (reg == 0 && (v & 1))) {
            if (!s_.irq_enabled) irq_enable_cycle_ = cycle;
            s_.irq_enabled = true;
            return;
        }
        switch (reg) {
        case 0:
        case 2: s_.irq_enabled = s_.irq = false; s_.prescaler = 0; break;
        case 1: s_.irq_mode = v; break;
        case 4: s_.prescaler = v ^ s_.irq_xor; break;
        case 5: s_.counter = v ^ s_.irq_xor; break;
        case 6: s_.irq_xor = v; break;
        case 7: s_.irq_unknown = v; break;
        }
    }

    void clock_irq(IrqSource source) {
        if (!s_.irq_enabled || (s_.irq_mode & 3) != unsigned(source)) return;
        const auto direction = s_.irq_mode >> 6;
        if (direction != 1 && direction != 2) return;
        const bool up = direction == 1;
        const unsigned mask = (s_.irq_mode & 4) ? 7 : 255;
        const auto prescaler = (s_.prescaler + (up ? 1u : -1u)) & mask;
        s_.prescaler = (s_.prescaler & ~mask) | prescaler;
        if (prescaler != (up ? 0 : mask)) return;
        s_.counter += up ? 1 : -1;
        if (s_.counter == (up ? 0 : 255)) s_.irq = true;
    }

    void sync_state(StateArchive& state) override {
        state.fields(s_.prg, s_.chr, s_.nt, s_.control, s_.chr_latch, s_.multiplicand, s_.multiply_input,
                     s_.multiplier, s_.multiply_step, s_.product, s_.accumulator, s_.test,
                     s_.irq_mode, s_.prescaler, s_.counter, s_.irq_xor, s_.irq_unknown,
                     s_.a12, s_.irq_enabled, s_.irq);
        state.valid &= s_.multiply_step <= 8;
    }

    JyBoardConfig config_;
    std::size_t chr_rom_size_;
    std::optional<std::uint64_t> irq_enable_cycle_;
    struct Registers {
        std::array<std::uint8_t, 4> prg{}, control{};
        std::array<std::uint16_t, 8> chr{};
        std::array<std::uint16_t, 4> nt{};
        std::array<bool, 2> chr_latch{};
        std::uint8_t multiplicand{}, multiply_input{}, multiplier{}, multiply_step{8}, accumulator{}, test{};
        std::uint16_t product{};
        std::uint8_t irq_mode{}, prescaler{}, counter{}, irq_xor{}, irq_unknown{};
        bool a12{}, irq_enabled{}, irq{};
    } s_;
};

template<JyNametables Nametables = JyNametables::Configurable, bool LegacyRam = false>
std::unique_ptr<Mapper> make_base(const RomHeader& header) {
    return make_jy_asic(header, {.nametables = Nametables, .legacy_work_ram = LegacyRam});
}

constexpr JyBankWindow prg_256k(unsigned d003) { return {(d003 & 0x06) << 4, 0x1f}; }

constexpr JyBankWindow variable_chr_window(unsigned d003, unsigned base) {
    if (d003 & 0x20) return {base, 0x1ff};
    return {base | ((d003 & 1) << 8), 0xff};
}

constexpr JyOuterBanks banks_281(std::uint8_t d003, unsigned) {
    const auto bank = d003 & 3u;
    return {{bank << 5, 0x1f}, {bank << 8, 0xff}};
}

constexpr JyOuterBanks banks_282(std::uint8_t d003, unsigned) {
    const auto chr_base = (d003 & 0x10) ? (d003 & 0x08u) << 6 : 0u;
    return {prg_256k(d003), variable_chr_window(d003, chr_base)};
}

constexpr JyOuterBanks banks_295(std::uint8_t d003, unsigned) {
    const auto bank = d003 & 7u;
    return {{bank << 4, 0x0f}, {bank << 7, 0x7f}};
}

constexpr JyOuterBanks banks_358(std::uint8_t d003, unsigned) {
    // D003 bit 2 drives A19 on both ROMs.
    return {prg_256k(d003), variable_chr_window(d003, (d003 & 0x04u) << 7)};
}

constexpr JyOuterBanks banks_397(std::uint8_t d003, unsigned) {
    return {prg_256k(d003), {(d003 & 7u) << 7, 0x7f}};
}

constexpr JyOuterBanks banks_386(std::uint8_t d003, unsigned) {
    return {{((d003 & 0x08u) << 3) | ((d003 & 0x02u) << 4), 0x1f},
            variable_chr_window(d003, (d003 & 0x04u) << 7)};
}

constexpr JyOuterBanks banks_387(std::uint8_t d003, unsigned mode) {
    auto banks = banks_386(d003, mode);
    banks.prg = {banks.prg.base >> 1, 0x0f};
    return banks;
}

constexpr JyOuterBanks banks_388(std::uint8_t d003, unsigned) {
    return {{(d003 & 0x0cu) << 3, 0x1f}, variable_chr_window(d003, (d003 & 0x02u) << 8)};
}

constexpr JyOuterBanks banks_421(std::uint8_t d003, unsigned) {
    const unsigned prg_mask = (d003 & 4u) ? 0x3f : 0x1f;
    return {{(unsigned(d003) << 4) & ~prg_mask, prg_mask}, {(d003 & 3u) << 8, 0x1ff}};
}

template<JyOuterBanks (*Decode)(std::uint8_t, unsigned), JyNametables Nametables = JyNametables::Configurable>
std::unique_ptr<Mapper> make_multicart(const RomHeader& header) {
    return make_jy_asic(header, {.outer_banks = Decode, .nametables = Nametables, .bank_rom_nametables = true});
}

std::unique_ptr<Mapper> make_sc871115c(const RomHeader& header) {
    return make_jy_asic(header, {.outer_banks = banks_421, .bank_rom_nametables = true,
                                .reset_chr_latches_and_irq = true, .rom_nametables_read_only = true});
}

}

std::unique_ptr<Mapper> make_jy_asic(const RomHeader& header, JyBoardConfig config) {
    return std::make_unique<JyAsic>(header, config);
}

std::span<const MapperRegistration> jy_asic_registrations() {
    static constexpr MapperRegistration entries[]{
        {{35, 0}, "J.Y. Company ASIC (WRAM)", make_base<JyNametables::Configurable, true>},
        {{90, 0}, "J.Y. Company ASIC (standard mirroring)", make_base<JyNametables::Disabled>},
        {{209, 0}, "J.Y. Company ASIC", make_base<>},
        {{211, 0}, "J.Y. Company ASIC (extended nametables)", make_base<JyNametables::AlwaysExtended>},
        {{281, 0}, "J.Y. Company multicart (281)", make_multicart<banks_281>},
        {{282, 0}, "J.Y. Company multicart (282)", make_multicart<banks_282>},
        {{295, 0}, "J.Y. Company multicart (295)", make_multicart<banks_295>},
        {{358, 0}, "J.Y. Company multicart (358)", make_multicart<banks_358>},
        {{386, 0}, "YY860729C", make_multicart<banks_386>},
        {{387, 0}, "YY850735C / YY850817C", make_multicart<banks_387>},
        {{388, 0}, "YY841145C / YY850835C", make_multicart<banks_388, JyNametables::Disabled>},
        {{397, 0}, "J.Y. Company multicart (397)", make_multicart<banks_397>},
        {{421, 0}, "SC871115C", make_sc871115c},
    };
    return entries;
}

}
