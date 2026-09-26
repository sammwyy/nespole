#include "nes/board.hpp"
#include "nes/mapper_registry.hpp"
#include "nes/microwire_eeprom.hpp"
#include "nes/waixing_memory.hpp"
#include "nes/state_archive.hpp"

#include <array>

namespace nespole::nes {
namespace {

constexpr std::size_t prg_8k = 0x2000;
constexpr std::size_t prg_16k = 0x4000;
constexpr std::size_t prg_32k = 0x8000;
constexpr std::size_t chr_2k = 0x0800;
constexpr std::size_t chr_4k = 0x1000;

std::uint8_t swap_d01(std::uint8_t value) {
    return static_cast<std::uint8_t>((value & ~3u) | ((value >> 1) & 1u) | ((value << 1) & 2u));
}

// Mapper 242: Waixing address-latch / UNL-43272 / ET-113 (optional 512 KiB + 128 KiB two-chip layout).
class WaixingLatch242 final : public CloneableMapper<WaixingLatch242> {
public:
    explicit WaixingLatch242(const RomHeader& header)
        : CloneableMapper(header),
          two_chips_(header.prg_rom_size > 0x80000 && (header.prg_rom_size & 0x20000) != 0),
          has_prg_ram_(header.battery || header.prg_ram_size != 0 || header.prg_nvram_size != 0) {}

    bool accepts_memory_layout(const RomHeader& header) const override {
        return header.prg_rom_size >= prg_16k && header.prg_rom_size % prg_16k == 0;
    }

    unsigned dip_count() const override { return 5; }

    void power() override { latch_ = 0; }
    void reset() override { latch_ = 0; }

    std::size_t prg_index(std::uint16_t a) const override {
        const unsigned outer = (latch_ >> 5) & 3u;
        const unsigned inner = (latch_ >> 2) & 7u;
        const bool o_bit = (latch_ & 0x080u) != 0;
        const bool l_bit = (latch_ & 0x200u) != 0;
        const bool s_bit = (latch_ & 0x001u) != 0;

        unsigned inner_bank{};
        if ((a & 0x4000u) == 0) {
            inner_bank = s_bit ? (inner & ~1u) : inner;
        } else if (o_bit) {
            inner_bank = s_bit ? (inner | 1u) : inner;
        } else {
            inner_bank = l_bit ? 7u : 0u;
        }

        const std::uint16_t effective_a =
            (latch_ & 0x0100u) ? static_cast<std::uint16_t>((a & ~0x1fu) | (dip_value() & 0x1fu)) : a;

        if (two_chips_) {
            if ((latch_ & 0x0400u) == 0) {
                const std::size_t chip1_size = prg_size_ - 0x80000;
                return 0x80000 + (bank_index(inner_bank, prg_16k, effective_a) % chip1_size);
            }
            const unsigned bank = (outer << 3) | inner_bank;
            return bank_index(bank, prg_16k, effective_a) % 0x80000;
        }
        const unsigned bank = (outer << 3) | inner_bank;
        return bank_index(bank, prg_16k, effective_a);
    }

    MemoryMapping chr_mapping(std::uint16_t a, const CartridgeMemory& memory, MemoryOperation op) const override {
        if (!memory.bytes(MemoryRegion::ChrRom).empty()) return Mapper::chr_mapping(a, memory, op);
        const auto access = (!has_prg_ram_ && (latch_ & 0x080u)) ? MemoryAccess::Read : MemoryAccess::ReadWrite;
        return waixing::map(memory, waixing::chr_ram_regions, a & 0x1fffu, access);
    }

    void write_prg(std::uint16_t a, std::uint8_t, std::uint64_t) override { latch_ = a; }
    Mirror mirror() const override { return hv_mirror(static_cast<std::uint8_t>(latch_ >> 1)); }

private:
    void sync_state(StateArchive& state) override { state.field(latch_); }

    const bool two_chips_;
    const bool has_prg_ram_;
    std::uint16_t latch_{};
};

// Mapper 286: Benshieng BMC-BS-5 address-latch multicart.
class BenshiengBs5 final : public CloneableMapper<BenshiengBs5> {
public:
    using CloneableMapper::CloneableMapper;

    bool accepts_memory_layout(const RomHeader& header) const override {
        return header.prg_rom_size >= prg_8k && header.prg_rom_size % prg_8k == 0;
    }

    unsigned dip_count() const override { return 2; }

    void power() override {
        prg_banks_.fill(0x0f);
        chr_banks_.fill(0);
        mirror_ = Mirror::Vertical;
    }

    void reset() override {
        prg_banks_.fill(0x0f);
        mirror_ = Mirror::Vertical;
    }

    std::size_t prg_index(std::uint16_t a) const override {
        return bank_index(prg_banks_[(a >> 13) & 3u], prg_8k, a);
    }

    std::size_t chr_index(std::uint16_t a) const override {
        return bank_index(chr_banks_[(a >> 11) & 3u], chr_2k, a);
    }

    void write_prg(std::uint16_t a, std::uint8_t, std::uint64_t) override {
        const unsigned slot = (a >> 10) & 3u;
        switch (a & 0xe000u) {
        case 0x8000u:
            chr_banks_[slot] = static_cast<std::uint8_t>(a & 0x1fu);
            break;
        case 0xa000u:
            if (a & (0x10u << (dip_value() & 3u)))
                prg_banks_[slot] = static_cast<std::uint8_t>(a & 0x0fu);
            break;
        case 0xc000u:
            mirror_ = hv_mirror(static_cast<std::uint8_t>(a));
            break;
        }
    }

    Mirror mirror() const override { return mirror_; }

private:
    void sync_state(StateArchive& state) override {
        state.fields(prg_banks_, chr_banks_, mirror_);
        state.valid &= mirror_ == Mirror::Horizontal || mirror_ == Mirror::Vertical;
        for (auto b : prg_banks_) state.valid &= b <= 0x0f;
        for (auto b : chr_banks_) state.valid &= b <= 0x1f;
    }

    std::array<std::uint8_t, 4> prg_banks_{0x0f, 0x0f, 0x0f, 0x0f};
    std::array<std::uint8_t, 4> chr_banks_{};
    Mirror mirror_{Mirror::Vertical};
};

// Mapper 301: GG1 / BMC-8157 address-latch multicart.
class Bmc8157 final : public CloneableMapper<Bmc8157> {
public:
    using CloneableMapper::CloneableMapper;

    bool accepts_memory_layout(const RomHeader& header) const override {
        return header.prg_rom_size >= prg_16k && header.prg_rom_size % prg_16k == 0;
    }

    unsigned dip_count() const override { return 1; }

    void power() override { latch_ = 0; }
    void reset() override { latch_ = 0; }

    std::size_t prg_index(std::uint16_t a) const override {
        const unsigned inner0 = (latch_ >> 2) & 7u;
        const unsigned outer128 = (latch_ >> 5) & 3u;
        const unsigned outer512 = (latch_ >> 8) & 1u;
        const unsigned mode = ((latch_ >> 7) & 1u) | ((latch_ >> 8) & 2u);
        const unsigned inner1 = mode == 0 ? 0u : (mode == 1 ? inner0 : 7u);
        const unsigned bank = (outer512 << 5) | (outer128 << 3) | ((a & 0x4000u) ? inner1 : inner0);
        return bank_index(bank, prg_16k, a);
    }

    MemoryMapping cpu_mapping(std::uint16_t a, const CartridgeMemory& memory, MemoryOperation op) const override {
        if (a >= 0x8000u && (latch_ & 0x0100u) && prg_size_ <= 0x80000 && dip_value() != 0) return {};
        return Mapper::cpu_mapping(a, memory, op);
    }

    void write_prg(std::uint16_t a, std::uint8_t, std::uint64_t) override { latch_ = a; }
    Mirror mirror() const override { return hv_mirror(static_cast<std::uint8_t>(latch_ >> 1)); }

private:
    void sync_state(StateArchive& state) override { state.field(latch_); }

    std::uint16_t latch_{};
};

// Mapper 558: Yancheng YC-03-09 (93C66 8-bit EEPROM) / Waixing 558 (8 KiB WRAM).
class Yancheng558 final : public CloneableMapper<Yancheng558> {
public:
    explicit Yancheng558(const RomHeader& header)
        : CloneableMapper(header),
          eeprom_present_(header.format == RomFormat::Nes2 && header.prg_nvram_size == 512) {}

    bool accepts_memory_layout(const RomHeader& header) const override {
        return header.prg_rom_size >= prg_32k && header.prg_rom_size % prg_32k == 0;
    }

    bool legacy_work_ram() const override { return true; }

    void configure_memory(CartridgeMemory& memory) const override {
        if (eeprom_present_) eeprom_.initialize(memory);
    }

    void power() override { reset(); }

    void reset() override {
        regs_.fill(0);
        eeprom_pins_ = 0;
        eeprom_.reset();
        prev_a13_ = false;
        chr_latch_ = 0;
    }

    std::size_t prg_index(std::uint16_t a) const override {
        const unsigned bank = ((regs_[1] & 0x03u) << 4) | (regs_[0] & 0x0fu) | ((regs_[3] & 0x04u) ? 0u : 0x03u);
        return bank_index(bank, prg_32k, a);
    }

    std::optional<MemoryMapping> ppu_read_mapping(const PpuBusEvent& event,
                                                  const CartridgeMemory& memory) override {
        if (event.address >= 0x2000u || !(regs_[0] & 0x80u)) return std::nullopt;
        return chr_mapping(bank_index(chr_latch_, chr_4k, event.address), memory, MemoryOperation::Read);
    }

    void ppu_bus(const PpuBusEvent& event) override {
        const bool a13 = (event.address & 0x2000u) != 0;
        if (a13 && !prev_a13_) chr_latch_ = static_cast<std::uint8_t>((event.address >> 9) & 1u);
        prev_a13_ = a13;
    }

    MemoryMapping cpu_mapping(std::uint16_t a, const CartridgeMemory& memory, MemoryOperation op) const override {
        if (eeprom_present_ && a >= 0x6000u && a < 0x8000u) {
            const auto size = memory.bytes(MemoryRegion::PrgRam).size();
            if (!ram_enabled() || !size) return {};
            return {MemoryRegion::PrgRam, (a - 0x6000u) % size, MemoryAccess::ReadWrite};
        }
        return Mapper::cpu_mapping(a, memory, op);
    }

    CpuBusValue cpu_peek(std::uint16_t a, CpuBusValue mapped) const override {
        if ((a & 0xf800u) != 0x5000u) return mapped;
        if (eeprom_present_) {
            const bool bit = !(eeprom_pins_ & 4u) || !eeprom_.drives_output() || eeprom_.output();
            return {static_cast<std::uint8_t>(bit ? 0x04u : 0x00u), 0x04u};
        }
        return {static_cast<std::uint8_t>(regs_[2] & 0x04u), 0x04u};
    }

    void write_memory_register(std::uint16_t a, std::uint8_t value, std::uint64_t, CartridgeMemory& memory) override {
        if ((a & 0xf800u) != 0x5000u) return;
        const unsigned index = (a >> 8) & 3u;
        if (index == 3u) {
            regs_[3] = value;
            return;
        }
        if ((regs_[3] & 0x01u) == 0) value = swap_d01(value);
        regs_[index] = value;
        if (index == 2u && eeprom_present_) {
            eeprom_.write_pins((eeprom_pins_ & 4u) != 0, (eeprom_pins_ & 2u) != 0,
                               (value & 4u) != 0, (value & 2u) != 0, (value & 1u) != 0, memory);
            eeprom_pins_ = value & 6u;
        }
    }

private:
    void sync_state(StateArchive& state) override {
        state.fields(regs_, prev_a13_, chr_latch_);
        state.valid &= chr_latch_ <= 1;
        if (eeprom_present_) {
            state.field(eeprom_pins_);
            state.valid &= !(eeprom_pins_ & ~6u);
            eeprom_.sync_state(state);
        }
    }

    const bool eeprom_present_;
    std::array<std::uint8_t, 4> regs_{};
    std::uint8_t eeprom_pins_{};
    MicrowireEeprom<9, MemoryRegion::PrgNvram, 8> eeprom_;
    bool prev_a13_{};
    std::uint8_t chr_latch_{};
};

}

std::span<const MapperRegistration> waixing_latch_registrations() {
    static constexpr MapperRegistration entries[]{
        {{242, 0}, "Waixing Latch / UNL-43272 / ET-113", make_mapper<WaixingLatch242>},
        {{286, 0}, "Benshieng BMC-BS-5", make_mapper<BenshiengBs5>},
        {{301, 0}, "GG1 / BMC-8157", make_mapper<Bmc8157>},
        {{558, 0}, "Yancheng YC-03-09 / Waixing 558", make_mapper<Yancheng558>},
    };
    return entries;
}

}
