// COOLGIRL (mapper 342): Cluster's CPLD multicart that re-implements dozens of commercial boards.
// The register logic is ported from FCEUX's boards/coolgirl.cpp (Copyright (C) 2022 Cluster,
// GPL-2.0-or-later), itself a transcription of the CPLD source
// https://github.com/ClusterM/coolgirl-famicom-multicart/blob/master/CoolGirl_mappers.vh
#include "nes/board.hpp"
#include "nes/mapper_registry.hpp"
#include "nes/state_archive.hpp"

#include <algorithm>
#include <array>
#include <initializer_list>
#include <optional>
#include <string_view>
#include <utility>

namespace nespole::nes {
namespace {

// Bit lists use the CPLD source's notation, most significant first: "7:2", "4,2", "0,1".
template<class F>
constexpr unsigned for_each_bit(std::string_view spec, F&& visit) {
    unsigned count{};
    std::size_t i{};
    const auto digit = [&] { return i < spec.size() && spec[i] >= '0' && spec[i] <= '9'; };
    const auto number = [&] {
        unsigned value{};
        while (digit()) value = value * 10 + static_cast<unsigned>(spec[i++] - '0');
        return value;
    };
    while (i < spec.size()) {
        if (!digit()) {
            ++i;
            continue;
        }
        const unsigned first = number();
        unsigned last = first;
        if (i < spec.size() && spec[i] == ':') {
            ++i;
            last = number();
        }
        for (unsigned bit = first;; bit = first > last ? bit - 1 : bit + 1) {
            visit(bit);
            ++count;
            if (bit == last) break;
        }
    }
    return count;
}

constexpr std::uint32_t get_bits(std::uint32_t value, std::string_view spec) {
    std::uint32_t result{};
    for_each_bit(spec, [&](unsigned bit) { result = (result << 1) | ((value >> bit) & 1); });
    return result;
}

constexpr std::uint32_t with_bits(std::uint32_t value, std::string_view spec, std::uint32_t bits) {
    unsigned remaining = for_each_bit(spec, [](unsigned) {});
    for_each_bit(spec, [&](unsigned bit) {
        --remaining;
        if ((bits >> remaining) & 1) value |= 1u << bit;
        else value &= ~(1u << bit);
    });
    return value;
}

template<class T>
constexpr void set_bits(T& target, std::string_view target_bits, std::uint32_t source, std::string_view source_bits) {
    target = static_cast<T>(with_bits(target, target_bits, get_bits(source, source_bits)));
}

static_assert(get_bits(0b1010'0110, "7:5") == 0b101);
static_assert(get_bits(0b0000'0001, "0,1") == 0b10);
static_assert(with_bits(0, "29:22", 0xff) == 0x3fc0'0000);

constexpr std::size_t save_flash_size = 8 * 1024 * 1024;
constexpr std::size_t flash_sector_size = 128 * 1024;
constexpr std::uint32_t save_flash_first_bank = 0x20000 - save_flash_size / 0x2000;

// Micron 4-gbit flash CFI table; each byte is mirrored on both halves of the 16-bit bus.
constexpr std::array<std::uint8_t, 128> cfi_data{
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x51, 0x52, 0x59, 0x02, 0x00, 0x40, 0x00, 0x00, 0x00, 0x00, 0x00, 0x27, 0x36, 0x00, 0x00, 0x06,
    0x06, 0x09, 0x13, 0x03, 0x05, 0x03, 0x02, 0x1e, 0x02, 0x00, 0x06, 0x00, 0x01, 0xff, 0x03, 0x00,
    0x02, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xff, 0xff, 0xff,
    0x50, 0x52, 0x49, 0x31, 0x33, 0x14, 0x02, 0x01, 0x00, 0x08, 0x00, 0x00, 0x02, 0xb5, 0xc5, 0x05,
    0x01, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff,
    0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff,
    0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff,
};

MemoryRegion pattern_ram(const CartridgeMemory& memory) {
    return memory.bytes(MemoryRegion::ChrNvram).empty() ? MemoryRegion::ChrRam : MemoryRegion::ChrNvram;
}

MemoryRegion work_ram(const CartridgeMemory& memory) {
    return memory.bytes(MemoryRegion::PrgNvram).empty() ? MemoryRegion::PrgRam : MemoryRegion::PrgNvram;
}

class Coolgirl final : public CloneableMapper<Coolgirl> {
public:
    explicit Coolgirl(const RomHeader& header) : CloneableMapper(header), save_flash_(header.battery) {
        if (!header.chr_rom_size && header.format != RomFormat::Nes2) chr_ram_size_ = 256 * 1024;
    }

    void power() override { reset(); }

    void reset() override {
        sram_enabled_ = sram_page_ = can_write_chr_ = map_rom_on_6000_ = flags_ = mapper_ = 0;
        can_write_flash_ = mirroring_ = four_screen_ = lockout_ = 0;
        prg_base_ = 0;
        prg_mask_ = 0b1111'1000u << 14;
        prg_mode_ = prg_bank_6000_ = prg_bank_a_ = 0;
        prg_bank_b_ = 1;
        prg_bank_c_ = 0xfe;
        prg_bank_d_ = 0xff;
        chr_mask_ = 0;
        chr_mode_ = 0;
        chr_bank_a_ = 0, chr_bank_b_ = 1, chr_bank_c_ = 2, chr_bank_d_ = 3;
        chr_bank_e_ = 4, chr_bank_f_ = 5, chr_bank_g_ = 6, chr_bank_h_ = 7;
        ppu_latch0_ = ppu_latch1_ = 0;
        lreset_ = 0;
        mmc1_load_register_ = mmc3_internal_ = mapper69_internal_ = mapper112_internal_ = 0;
        mapper_163_latch_ = mapper163_r0_ = mapper163_r1_ = mapper163_r2_ = 0;
        mapper163_r3_ = mapper163_r4_ = mapper163_r5_ = 0;
        mul1_ = mul2_ = 0;
        mmc3_irq_enabled_ = mmc3_irq_latch_ = mmc3_irq_counter_ = mmc3_irq_reload_ = 0;
        mmc5_irq_enabled_ = mmc5_irq_line_ = mmc5_irq_out_ = 0;
        mapper18_irq_value_ = mapper18_irq_control_ = mapper18_irq_latch_ = 0;
        mapper65_irq_enabled_ = mapper65_irq_value_ = mapper65_irq_latch_ = 0;
        mapper69_irq_enabled_ = mapper69_counter_enabled_ = mapper69_irq_value_ = 0;
        vrc4_irq_value_ = vrc4_irq_control_ = vrc4_irq_latch_ = 0;
        vrc4_irq_prescaler_ = vrc4_irq_prescaler_counter_ = 0;
        vrc3_irq_value_ = vrc3_irq_control_ = vrc3_irq_latch_ = 0;
        mapper42_irq_enabled_ = mapper42_irq_value_ = 0;
        mapper83_irq_enabled_latch_ = mapper83_irq_enabled_ = mapper83_irq_counter_ = 0;
        mapper90_xor_ = 0;
        mapper67_irq_enabled_ = mapper67_irq_latch_ = mapper67_irq_counter_ = 0;
        flash_state_ = cfi_mode_ = 0;
        flash_buffer_a_.fill(0);
        flash_buffer_v_.fill(0);
        a12_ = irq_ = false;
        a12_low_m2_ = ppu_idle_m2_ = 0;
        ppu_nt_read_count_ = ppu_scanline_ = 0;
        new_screen_ = new_screen_clear_ = false;
    }

    std::size_t legacy_work_ram_size(const RomHeader&) const override { return 32 * 1024; }

    void configure_memory(CartridgeMemory& memory) const override {
        if (!save_flash_) return;
        memory.add_board_region(MemoryRegion::PrgFlash, save_flash_size, true);
        for (std::size_t i = 0; i < save_flash_size; ++i)
            memory.write({MemoryRegion::PrgFlash, i, MemoryAccess::Write}, 0xff);
    }

    std::size_t prg_index(std::uint16_t a) const override { return bank_index(prg_bank(a), 0x2000, a); }

    MemoryMapping cpu_mapping(std::uint16_t a, const CartridgeMemory& memory, MemoryOperation op) const override {
        if (a >= 0x8000) {
            if (cfi_mode_ && save_flash_) return {};
            const auto bank = prg_bank(a);
            if (save_flash_ && bank >= save_flash_first_bank)
                return {MemoryRegion::PrgFlash, bank_index(bank - save_flash_first_bank, 0x2000, a) % save_flash_size};
            return Mapper::cpu_mapping(a, memory, op);
        }
        if (a < 0x6000) return {};
        if (map_rom_on_6000_) {
            if (memory.bytes(MemoryRegion::PrgRom).empty()) return {};
            return {MemoryRegion::PrgRom, rom_offset(memory, prg_bank(a), a)};
        }
        if (!sram_enabled_) return {};
        const auto region = work_ram(memory);
        const auto size = memory.bytes(region).size();
        if (!size) return {};
        return {region, bank_index(sram_page_, 0x2000, a) % size, MemoryAccess::ReadWrite};
    }

    CpuBusValue cpu_peek(std::uint16_t a, CpuBusValue mapped) const override {
        if (const auto value = register_read(a)) return {*value, 0xff};
        if (a >= 0x8000 && cfi_mode_ && save_flash_) return {cfi_data[(a & 0xff) >> 1], 0xff};
        return mapped;
    }

    CpuBusValue cpu_read(std::uint16_t a, CpuBusValue mapped) override {
        const auto value = cpu_peek(a, mapped);
        if (mapper_ == 0b001111 && a == 0x5204) {
            irq_ = false;
            mmc5_irq_out_ = 0;
        }
        return value;
    }

    MemoryMapping chr_mapping(std::uint16_t a, const CartridgeMemory& memory, MemoryOperation) const override {
        if (!memory.bytes(MemoryRegion::ChrRom).empty()) return Mapper::chr_mapping(a, memory, MemoryOperation::Read);
        const auto region = pattern_ram(memory);
        const auto size = memory.bytes(region).size();
        if (!size) return {};
        const std::size_t window = ((((~(chr_mask_ >> 13) & 0x3f) + 1) * 0x2000 - 1) & (size - 1)) + 1;
        return {region, chr_index(a) % window, can_write_chr_ ? MemoryAccess::ReadWrite : MemoryAccess::Read};
    }

    std::size_t chr_index(std::uint16_t a) const override { return bank_index(chr_bank(a), 0x400, a); }

    MemoryMapping nametable_mapping(std::uint16_t a, MemoryOperation op) const override {
        if (four_screen_) return {MemoryRegion::ChrRam, chr_ram_size_ - 0x1000 + (a & 0x0fff), MemoryAccess::ReadWrite};
        if (mapper_ == 0b010100 && (flags_ & 1))
            return {MemoryRegion::Ciram, bank_index((chr_bank(a & 0x1fff) >> 7) & 1, 0x400, a), MemoryAccess::ReadWrite};
        return Mapper::nametable_mapping(a, op);
    }

    Mirror mirror() const override {
        static constexpr std::array modes{Mirror::Vertical, Mirror::Horizontal, Mirror::Lower, Mirror::Upper};
        return four_screen_ ? Mirror::Four : modes[mirroring_ & 3];
    }

    bool irq() const override { return irq_; }

    void write_memory_register(std::uint16_t a, std::uint8_t v, std::uint64_t cycle, CartridgeMemory& memory) override {
        if (save_flash_ && can_write_flash_ && a >= 0x8000) flash_write(a, v, memory);
        // The CPLD ignores a register write on the cycle right after another one (RMW dummy writes).
        if (cycle < lreset_ + 2) return;
        lreset_ = cycle;
        if (a >= 0x5000 && a < 0x6000 && !lockout_)
        {
            switch (a & 7)
            {
            case 0:
                // {prg_base_[26:22]} = cpu_data_in[4:0];
                // use bits 29-27 to simulate flash memory
                set_bits(prg_base_, "29:22", v, "7:0");
                break;
            case 1:
                // prg_base_[21:14] = cpu_data_in[7:0];
                set_bits(prg_base_, "21:14", v, "7:0");
                break;
            case 2:
                // {chr_mask_[18], prg_mask_[20:14]} = cpu_data_in[7:0];
                set_bits(chr_mask_, "18", v, "7");
                set_bits(prg_mask_, "20:14", v, "6:0");
                break;
            case 3:
                // {prg_mode_[2:0], chr_bank_a_[7:3]} = cpu_data_in[7:0];
                set_bits(prg_mode_, "2:0", v, "7:5");
                set_bits(chr_bank_a_, "7:3", v, "4:0");
                break;
            case 4:
                // {chr_mode_[2:0], chr_mask_[17:13]} = cpu_data_in[7:0];
                set_bits(chr_mode_, "2:0", v, "7:5");
                set_bits(chr_mask_, "17:13", v, "4:0");
                break;
            case 5:
                // {chr_bank_a_[8], prg_bank_a_[5:1], sram_page_[1:0]} = cpu_data_in[7:0];
                set_bits(chr_bank_a_, "8", v, "7");
                set_bits(prg_bank_a_, "5:1", v, "6:2");
                set_bits(sram_page_, "1:0", v, "1:0");
                break;
            case 6:
                // {flags_[2:0], mapper_[4:0]} = cpu_data_in[7:0];
                set_bits(flags_, "2:0", v, "7:5");
                set_bits(mapper_, "4:0", v, "4:0");
                break;
            case 7:
                // {lockout_, mapper_[5], four_screen_, mirroring_[1:0], prg_write_enabled, chr_write_enabled, sram_enabled_} = cpu_data_in[7:0];
                set_bits(lockout_, "0", v, "7");
                set_bits(mapper_, "5", v, "6");
                set_bits(four_screen_, "0", v, "5");
                set_bits(mirroring_, "1:0", v, "4:3");
                set_bits(can_write_flash_, "0", v, "2");
                set_bits(can_write_chr_, "0", v, "1");
                set_bits(sram_enabled_, "0", v, "0");
                if (mapper_ == 0b010001) prg_bank_b_ = ~2; // if (USE_MAPPER_009_010 && mapper_ == 6'b010001) prg_bank_b_ = 8'b11111101;
                if (mapper_ == 0b010111) map_rom_on_6000_ = 1; // if (ENABLE_MAPPER_042 && (mapper_ == 6'b010111)) map_rom_on_6000_ <= 1;
                if (mapper_ == 0b001110) prg_bank_b_ = 1; // if (USE_MAPPER_065 && mapper_ == 6'b001110) prg_bank_b_ = 1;
                break;
            }
        }

        if (a < 0x8000) // $0000-$7FFF
        {
            // Mapper #163
            if (mapper_ == 0b000110)
            {
                if (a == 0x5101) // if (cpu_addr_in[14:0] == 15'h5101)
                {
                    if (mapper163_r4_ && !v) // if ((mapper163_r4_ != 0) && (cpu_data_in == 0))
                        mapper163_r5_ ^= 1; // mapper163_r5_[0] = ~mapper163_r5_[0];
                    mapper163_r4_ = v;
                }
                else if (a == 0x5100 && v == 6) // if ((cpu_addr_in[14:0] == 15'h5100) && (cpu_data_in == 6))
                {
                    set_bits(prg_mode_, "0", 0, "0"); // prg_mode_[0] = 0;
                    prg_bank_b_ = 0b1100; // prb_bank_b = 4'b1100;
                }
                else {
                    if (get_bits(a, "14:12") == 0b101) // if (cpu_addr_in[14:12] == 3'b101) begin
                    {
                        switch (get_bits(a, "9:8")) // case (cpu_addr_in[9:8])
                        {
                        case 2:
                            set_bits(prg_mode_, "0", 1, "0"); // prg_mode_[0] = 1;
                            set_bits(prg_bank_a_, "7:6", v, "1:0"); // prg_bank_a_[7:6] = cpu_data_in[1:0];
                            mapper163_r0_ = v;
                            break;
                        case 0:
                            set_bits(prg_mode_, "0", 1, "0"); // prg_mode_[0] = 1;
                            set_bits(prg_bank_a_, "5:2", v, "3:0"); // prg_bank_a_[5:2] = cpu_data_in[3:0];
                            set_bits(chr_mode_, "0", v, "7"); // chr_mode_[0] = cpu_data_in[7];
                            mapper163_r1_ = v;
                            break;
                        case 3:
                            mapper163_r2_ = v; // mapper163_r2_ = cpu_data_in;
                            break;
                        case 1:
                            mapper163_r3_ = v; // mapper163_r3_ = cpu_data_in;
                            break;
                        }
                    }
                }
            }

            // Mapper #87
            if (mapper_ == 0b001100)
            {
                if (get_bits(a, "14:13") == 0b11) // if (cpu_addr_in[14:13] == 2'b11) // $6000-$7FFF
                {
                    // chr_bank_a_[4:3] = {cpu_data_in[0], cpu_data_in[1]};
                    set_bits(chr_bank_a_, "4:3", v, "0,1");
                }
            }

            // Mapper #90 - JY
            /*
            if (mapper_ == 0b001101)
            {
                switch (a)
                {
                case 0x5800: mul1_ = v; break;
                case 0x5801: mul2_ = v; break;
                }
            }
            */

            // MMC5 (not really)
            if (mapper_ == 0b001111)
            {
                // case (cpu_addr_in[14:0])
                switch (get_bits(a, "14:0"))
                {
                case 0x5105:
                    if (v == 0xFF)
                    {
                        four_screen_ = 1;
                    }
                    else {
                        four_screen_ = 0;
                        // case ({cpu_data_in[4], cpu_data_in[2]})
                        switch (get_bits(v, "4,2"))
                        {
                        case 0b00: // 2'b00: mirroring_ = 2'b10;
                            mirroring_ = 0b10; break;
                        case 0b01: // 2'b01: mirroring_ = 2'b00;
                            mirroring_ = 0b00; break;
                        case 0b10: // 2'b10: mirroring_ = 2'b01;
                            mirroring_ = 0b01; break;
                        case 0b11: // 2'b11: mirroring_ = 2'b11;
                            mirroring_ = 0b11; break;
                        }
                    }
                    break;
                case 0x5115:
                    // prg_bank_a_[4:0] = { cpu_data_in[4:1], 1'b0};
                    set_bits(prg_bank_a_, "4:1", v, "4:1");
                    set_bits(prg_bank_a_, "0", 0, "0");
                    // prg_bank_b_[4:0] = { cpu_data_in[4:1], 1'b1};
                    set_bits(prg_bank_b_, "4:1", v, "4:1");
                    set_bits(prg_bank_b_, "0", 1, "0");
                    break;
                case 0x5116:
                    // prg_bank_c_[4:0] = cpu_data_in[4:0];
                    set_bits(prg_bank_c_, "4:0", v, "4:0");
                    break;
                case 0x5117:
                    // prg_bank_d_[4:0] = cpu_data_in[4:0];
                    set_bits(prg_bank_d_, "4:0", v, "4:0");
                    break;
                case 0x5120:
                    // chr_bank_a_[7:0] = cpu_data_in[7:0];
                    set_bits(chr_bank_a_, "7:0", v, "7:0");
                    break;
                case 0x5121:
                    // chr_bank_b_[7:0] = cpu_data_in[7:0];
                    set_bits(chr_bank_b_, "7:0", v, "7:0");
                    break;
                case 0x5122:
                    // chr_bank_c_[7:0] = cpu_data_in[7:0];
                    set_bits(chr_bank_c_, "7:0", v, "7:0");
                    break;
                case 0x5123:
                    // chr_bank_d_[7:0] = cpu_data_in[7:0];
                    set_bits(chr_bank_d_, "7:0", v, "7:0");
                    break;
                case 0x5128:
                    // chr_bank_e_[7:0] = cpu_data_in[7:0];
                    set_bits(chr_bank_e_, "7:0", v, "7:0");
                    break;
                case 0x5129:
                    // chr_bank_f_[7:0] = cpu_data_in[7:0];
                    set_bits(chr_bank_f_, "7:0", v, "7:0");
                    break;
                case 0x512A:
                    // chr_bank_g_[7:0] = cpu_data_in[7:0];
                    set_bits(chr_bank_g_, "7:0", v, "7:0");
                    break;
                case 0x512B:
                    // chr_bank_h_[7:0] = cpu_data_in[7:0];
                    set_bits(chr_bank_h_, "7:0", v, "7:0");
                    break;
                case 0x5203:
                    // mmc5_irq_ack = 1;
                    irq_ = false;
                    mmc5_irq_out_ = 0;
                    // mmc5_irq_line_[7:0] = cpu_data_in[7:0];
                    set_bits(mmc5_irq_line_, "7:0", v, "7:0");
                    break;
                case 0x5204:
                    // mmc5_irq_ack = 1;
                    irq_ = false;
                    mmc5_irq_out_ = 0;
                    // mmc5_irq_enabled_ = cpu_data_in[7];
                    mmc5_irq_enabled_ = get_bits(v, "7");
                    break;
                }
            }

            // Mapper #189
            if ((mapper_ == 0b010100) && (flags_ & 2))
            {
                if (a >= 0x4120) // if (cpu_addr_in[14:0] >= 15'h4120) // $4120-$7FFF
                {
                    // prg_bank_a_[5:2] = cpu_data_in[3:0] | cpu_data_in[7:4];
                    prg_bank_a_ = with_bits(prg_bank_a_, "5:2",
                        get_bits(v, "7:4") | get_bits(v, "3:0"));
                }
            }

            // Mappers #79 and #146 - NINA-03/06 and Sachen 3015: (flag0 = 1)
            if (mapper_ == 0b011011)
            {
                // if ({cpu_addr_in[14:13], cpu_addr_in[8]} == 3'b101)
                if (get_bits(a, "14:13,8") == 0b101)
                {
                    //chr_bank_a_[5:3] = cpu_data_in[2:0];
                    set_bits(chr_bank_a_, "5:3", v, "2:0");
                    //prg_bank_a_[2] = cpu_data_in[3];
                    set_bits(prg_bank_a_, "2", v, "3");
                }
            }

            // Mapper #133
            if (mapper_ == 0b011100)
            {
                // if ({cpu_addr_in[14:13], cpu_addr_in[8]} == 3'b101)
                if (get_bits(a, "14:13,8") == 0b101)
                {
                    //chr_bank_a_[4:3] = cpu_data_in[1:0];
                    set_bits(chr_bank_a_, "4:3", v, "1:0");
                    //prg_bank_a_[2] = cpu_data_in[2];
                    set_bits(prg_bank_a_, "2", v, "2");
                }
            }

            // Mapper #184
            if (mapper_ == 0b011111)
            {
                if (get_bits(a, "14:13") == 0b11) // if (cpu_addr_in[14:13] == 2'b11)
                {
                    // chr_bank_a_[4:2] = cpu_data_in[2:0];
                    set_bits(chr_bank_a_, "4:2", v, "2:0");
                    // chr_bank_e_[4:2] = {1'b1, cpu_data_in[5:4]};
                    set_bits(chr_bank_e_, "3:2", v, "5:4");
                    set_bits(chr_bank_e_, "4", 1, "0");
                }
            }

            // Mapper #38
            if (mapper_ == 0b100000)
            {
                // if (cpu_addr_in[14:12] == 3'b111)
                if (get_bits(a, "14:12") == 0b111)
                {
                    // prg_bank_a_[3:2] = cpu_data_in[1:0];
                    set_bits(prg_bank_a_, "3:2", v, "1:0");
                    // chr_bank_a_[4:3] = cpu_data_in[3:2];
                    set_bits(chr_bank_a_, "4:3", v, "3:2");
                }
            }
        }
        else // $8000-$FFFF
        {
            // Mapper #2 - UxROM
            // flag0 - mapper #71 - for Fire Hawk only.
            // other mapper #71 games are UxROM
            if (mapper_ == 0b000001)
            {
                // if (!ENABLE_MAPPER_071 | ~flags_[0] | (cpu_addr_in[14:12] != 3'b001))
                if (!(flags_ & 1) || (get_bits(a, "14:12") != 0b001))
                {
                    // prg_bank_a_[UxROM_BITSIZE+1:1] = cpu_data_in[UxROM_BITSIZE:0];
                    // UxROM_BITSIZE = 4
                    set_bits(prg_bank_a_, "5:1", v, "4:0");
                    // if (ENABLE_MAPPER_030 && flags_[1])
                    if (flags_ & 2)
                    {
                        // One screen mirroring_ select, CHR RAM bank, PRG ROM bank
                        // mirroring_[1:0] = { 1'b1, cpu_data_in[7]};
                        set_bits(mirroring_, "1", 1, "0");
                        set_bits(mirroring_, "0", v, "7");
                        // chr_bank_a_[1:0] = cpu_data_in[6:5];
                        set_bits(chr_bank_a_, "1:0", v, "6:5");
                    }
                }
                else {
                    // CodeMasters, blah. Mirroring control used only by Fire Hawk
                    // mirroring_[1:0] = {1'b1, cpu_data_in[4]};
                    set_bits(mirroring_, "1", 1, "0");
                    set_bits(mirroring_, "0", v, "4");
                }
            }

            // Mapper #3 - CNROM
            if (mapper_ == 0b000010)
            {
                // chr_bank_a_[7:3] = cpu_data_in[4:0];
                set_bits(chr_bank_a_, "7:3", v, "4:0");
            }

            // Mapper #78 - Holy Diver
            if (mapper_ == 0b000011)
            {
                // prg_bank_a_[3:1] = cpu_data_in[2:0];
                set_bits(prg_bank_a_, "3:1", v, "2:0");
                // chr_bank_a_[6:3] = cpu_data_in[7:4];
                set_bits(chr_bank_a_, "6:3", v, "7:4");
                // mirroring_ = { 1'b0, ~cpu_data_in[3]};
                mirroring_ = get_bits(v, "3") ^ 1;
            }

            // Mapper #97 - Irem's TAM-S1
            if (mapper_ == 0b000100)
            {
                // prg_bank_a_[5:1] = cpu_data_in[4:0];
                set_bits(prg_bank_a_, "5:1", v, "4:0");
                // mirroring_ = { 1'b0, ~cpu_data_in[7]};
                mirroring_ = get_bits(v, "7") ^ 1;
            }

            // Mapper #93 - Sunsoft-2
            if (mapper_ == 0b000101)
            {
                // prg_bank_a_[3:1] = { cpu_data_in[6:4] };
                set_bits(prg_bank_a_, "3:1", v, "6:4");
                // chr_write_enabled = cpu_data_in[0];
                can_write_chr_ = v & 1;
            }

            // Mapper #18
            if (mapper_ == 0b000111)
            {
                // case ({cpu_addr_in[14:12], cpu_addr_in[1:0]})
                switch (get_bits(a, "14:12,1:0"))
                {
                case 0b00000: // 5'b00000: prg_bank_a_[3:0] = cpu_data_in[3:0]; // $8000
                    set_bits(prg_bank_a_, "3:0", v, "3:0"); break;
                case 0b00001: // 5'b00001: prg_bank_a_[7:4] = cpu_data_in[3:0]; // $8001
                    set_bits(prg_bank_a_, "7:4", v, "3:0"); break;
                case 0b00010: // 5'b00010: prg_bank_b_[3:0] = cpu_data_in[3:0]; // $8002
                    set_bits(prg_bank_b_, "3:0", v, "3:0"); break;
                case 0b00011: // 5'b00011: prg_bank_b_[7:4] = cpu_data_in[3:0]; // $8003
                    set_bits(prg_bank_b_, "7:4", v, "3:0"); break;
                case 0b00100: // 5'b00100: prg_bank_c_[3:0] = cpu_data_in[3:0]; // $9000
                    set_bits(prg_bank_c_, "3:0", v, "3:0"); break;
                case 0b00101: // 5'b00101: prg_bank_c_[7:4] = cpu_data_in[3:0]; // $9001
                    set_bits(prg_bank_c_, "7:4", v, "3:0"); break;
                case 0b00110:
                    break;
                case 0b00111:
                    break;
                case 0b01000: // 5'b01000: chr_bank_a_[3:0] = cpu_data_in[3:0]; // $A000
                    set_bits(chr_bank_a_, "3:0", v, "3:0"); break;
                case 0b01001: // 5'b01001: chr_bank_a_[7:4] = cpu_data_in[3:0]; // $A001
                    set_bits(chr_bank_a_, "7:4", v, "3:0"); break;
                case 0b01010: // 5'b01010: chr_bank_b_[3:0] = cpu_data_in[3:0]; // $A002
                    set_bits(chr_bank_b_, "3:0", v, "3:0"); break;
                case 0b01011: // 5'b01011: chr_bank_b_[7:4] = cpu_data_in[3:0]; // $A003
                    set_bits(chr_bank_b_, "7:4", v, "3:0"); break;
                case 0b01100: // 5'b01100: chr_bank_c_[3:0] = cpu_data_in[3:0]; // $B000
                    set_bits(chr_bank_c_, "3:0", v, "3:0"); break;
                case 0b01101: // 5'b01101: chr_bank_c_[7:4] = cpu_data_in[3:0]; // $B001
                    set_bits(chr_bank_c_, "7:4", v, "3:0"); break;
                case 0b01110: // 5'b01110: chr_bank_d_[3:0] = cpu_data_in[3:0]; // $B002
                    set_bits(chr_bank_d_, "3:0", v, "3:0"); break;
                case 0b01111: // 5'b01111: chr_bank_d_[7:4] = cpu_data_in[3:0]; // $B003
                    set_bits(chr_bank_d_, "7:4", v, "3:0"); break;
                case 0b10000: // 5'b10000: chr_bank_e_[3:0] = cpu_data_in[3:0]; // $C000
                    set_bits(chr_bank_e_, "3:0", v, "3:0"); break;
                case 0b10001: // 5'b10001: chr_bank_e_[7:4] = cpu_data_in[3:0]; // $C001
                    set_bits(chr_bank_e_, "7:4", v, "3:0"); break;
                case 0b10010: // 5'b10010: chr_bank_f_[3:0] = cpu_data_in[3:0]; // $C002
                    set_bits(chr_bank_f_, "3:0", v, "3:0"); break;
                case 0b10011: // 5'b10011: chr_bank_f_[7:4] = cpu_data_in[3:0]; // $C003
                    set_bits(chr_bank_f_, "7:4", v, "3:0"); break;
                case 0b10100: // 5'b10100: chr_bank_g_[3:0] = cpu_data_in[3:0]; // $D000
                    set_bits(chr_bank_g_, "3:0", v, "3:0"); break;
                case 0b10101: // 5'b10101: chr_bank_g_[7:4] = cpu_data_in[3:0]; // $D001
                    set_bits(chr_bank_g_, "7:4", v, "3:0"); break;
                case 0b10110: // 5'b10110: chr_bank_h_[3:0] = cpu_data_in[3:0]; // $D002
                    set_bits(chr_bank_h_, "3:0", v, "3:0"); break;
                case 0b10111: // 5'b10111: chr_bank_h_[7:4] = cpu_data_in[3:0]; // $D003
                    set_bits(chr_bank_h_, "7:4", v, "3:0"); break;
                case 0b11000: // 5'b11000: mapper18_irq_latch_[3:0] = cpu_data_in[3:0]; // $E000
                    set_bits(mapper18_irq_latch_, "3:0", v, "3:0"); break;
                case 0b11001: // 5'b11001: mapper18_irq_latch_[7:4] = cpu_data_in[3:0]; // $E001
                    set_bits(mapper18_irq_latch_, "7:4", v, "3:0"); break;
                case 0b11010: // 5'b11010: mapper18_irq_latch_[11:8] = cpu_data_in[3:0]; // $E002
                    set_bits(mapper18_irq_latch_, "11:8", v, "3:0"); break;
                case 0b11011: // 5'b11011: mapper18_irq_latch_[15:12] = cpu_data_in[3:0]; // $E003
                    set_bits(mapper18_irq_latch_, "15:12", v, "3:0"); break;
                case 0b11100: // 5'b11100: begin // $F000
                    // mapper18_irq_out = 0; // ack
                    irq_ = false;
                    // mapper18_irq_value_[15:0] = mapper18_irq_latch_[15:0];
                    mapper18_irq_value_ = mapper18_irq_latch_; break; // irq_cpu_out = 0;
                case 0b11101: // 5'b11101: begin // $F001
                    irq_ = false; // irq_cpu_control[3:0] = cpu_data_in[3:0];
                    set_bits(mapper18_irq_control_, "3:0", v, "3:0"); break;
                case 0b11110: // 5'b11110
                    switch (get_bits(v, "1:0")) // case (cpu_data_in[1:0])
                    {
                    case 0b00: mirroring_ = 0b01; break; //2'b00: mirroring_ = 2'b01; // Horz
                    case 0b01: mirroring_ = 0b00; break;	//2'b01: mirroring_ = 2'b00; // Vert
                    case 0b10: mirroring_ = 0b10; break;	//2'b10: mirroring_ = 2'b10; // 1SsA
                    case 0b11: mirroring_ = 0b11; break;	//2'b11: mirroring_ = 2'b11; // 1SsB
                    }
                case 0b11111:
                    break; // sound
                }
            }

            // Mapper #7 - AxROM, mapper #241 - BNROM
            if (mapper_ == 0b001000)
            {
                // AxROM_BxROM_BITSIZE = 3
                //prg_bank_a_[AxROM_BxROM_BITSIZE + 2:2] = cpu_data_in[AxROM_BxROM_BITSIZE:0];
                set_bits(prg_bank_a_, "5:2", v, "3:0");
                //if (!ENABLE_MAPPER_034_241_BxROM || !flags_[0]) // BxROM?
                //	mirroring_ = { 1'b1, cpu_data_in[4]};
                if (!(flags_ & 1))
                    mirroring_ = (1 << 1) | get_bits(v, "4");
            }

            // Mapper #228 - Cheetahmen II
            if (mapper_ == 0b001001)
            {
                // prg_bank_a_[5:2] = cpu_addr_in[10:7];
                set_bits(prg_bank_a_, "5:2", a, "10:7");
                // chr_bank_a_[7:3] = { cpu_addr_in[2:0], cpu_data_in[1:0] }; // only 256k, sorry
                set_bits(chr_bank_a_, "7:5", a, "2:0");
                set_bits(chr_bank_a_, "4:3", v, "1:0");
                // mirroring_ = { 1'b0, cpu_addr_in[13]};
                mirroring_ = get_bits(a, "13");
            }

            // Mapper #11 - ColorDreams
            if (mapper_ == 0b001010)
            {
                // prg_bank_a_[3:2] = cpu_data_in[1:0];
                set_bits(prg_bank_a_, "3:2", v, "1:0");
                // chr_bank_a_[6:3] = cpu_data_in[7:4];
                set_bits(chr_bank_a_, "6:3", v, "7:4");
            }

            // Mapper #66 - GxROM
            if (mapper_ == 0b001011)
            {
                // prg_bank_a_[3:2] = cpu_data_in[5:4];
                set_bits(prg_bank_a_, "3:2", v, "5:4");
                // chr_bank_a_[4:3] = cpu_data_in[1:0];
                set_bits(chr_bank_a_, "4:3", v, "1:0");
            }

            // Mapper #90 - JY
            if (mapper_ == 0b001101)
            {
                // if (cpu_addr_in[14:12] == 3'b000) // $800x
                if (get_bits(a, "14:12") == 0b000)
                {
                    // case (cpu_addr_in[1:0])
                    switch (get_bits(a, "1:0"))
                    {
                        // 2'b00: prg_bank_a_[5:0] = cpu_data_in[5:0];
                    case 0b00: set_bits(prg_bank_a_, "5:0", v, "5:0"); break;
                        // 2'b01: prg_bank_b_[5:0] = cpu_data_in[5:0];
                    case 0b01: set_bits(prg_bank_b_, "5:0", v, "5:0"); break;
                        // 2'b10: prg_bank_c_[5:0] = cpu_data_in[5:0];
                    case 0b10: set_bits(prg_bank_c_, "5:0", v, "5:0"); break;
                        // 2'b11: prg_bank_d_[5:0] = cpu_data_in[5:0];
                    case 0b11: set_bits(prg_bank_d_, "5:0", v, "5:0"); break;
                    }
                }

                // if (cpu_addr_in[14:12] == 3'b001) // $900x
                if (get_bits(a, "14:12") == 0b001)
                {
                    // case (cpu_addr_in[2:0])
                    switch (get_bits(a, "2:0"))
                    {
                    case 0b000: // 3'b000: chr_bank_a_[7:0] = cpu_data_in[7:0]; // $9000
                        set_bits(chr_bank_a_, "7:0", v, "7:0"); break;
                    case 0b001: // 3'b001: chr_bank_b_[7:0] = cpu_data_in[7:0]; // $9001
                        set_bits(chr_bank_b_, "7:0", v, "7:0"); break;
                    case 0b010: // 3'b010: chr_bank_c_[7:0] = cpu_data_in[7:0]; // $9002
                        set_bits(chr_bank_c_, "7:0", v, "7:0"); break;
                    case 0b011: // 3'b011: chr_bank_d_[7:0] = cpu_data_in[7:0]; // $9003
                        set_bits(chr_bank_d_, "7:0", v, "7:0"); break;
                    case 0b100: // 3'b100: chr_bank_e_[7:0] = cpu_data_in[7:0]; // $9004
                        set_bits(chr_bank_e_, "7:0", v, "7:0"); break;
                    case 0b101: // 3'b101: chr_bank_f_[7:0] = cpu_data_in[7:0]; // $9005
                        set_bits(chr_bank_f_, "7:0", v, "7:0"); break;
                    case 0b110: // 3'b110: chr_bank_g_[7:0] = cpu_data_in[7:0]; // $9006
                        set_bits(chr_bank_g_, "7:0", v, "7:0"); break;
                    case 0b111: // 3'b111: chr_bank_h_[7:0] = cpu_data_in[7:0]; // $9007
                        set_bits(chr_bank_h_, "7:0", v, "7:0"); break;
                    }
                }

                // if ({cpu_addr_in[14:12], cpu_addr_in[1:0]} == 5'b10101) // $D001
                if (get_bits(a, "14:12,1:0") == 0b10101)
                {
                    // mirroring_ = cpu_data_in[1:0];
                    set_bits(mirroring_, "1:0", v, "1:0");
                }

                // use MMC3's IRQs
                // if (cpu_addr_in[14:12] == 3'b100) // $C00x
                if (get_bits(a, "14:12") == 0b100)
                {
                    // case (cpu_addr_in[2:0])
                    switch (get_bits(a, "2:0"))
                    {
                    case 0b000:
                        // 3'b000: mmc3_irq_enabled_ = cpu_data_in[0];
                        if (v & 1)
                        {
                            mmc3_irq_enabled_ = 1;
                        }
                        else {
                            irq_ = false;
                            mmc3_irq_enabled_ = 0;
                        }
                        break;
                    case 0b001:
                        break; // who cares about this shit?
                    case 0b010:
                        // 3'b010: mmc3_irq_enabled_ = 0;
                        mmc3_irq_enabled_ = 0;
                        irq_ = false;
                        break;
                    case 0b011:
                        // 3'b011: mmc3_irq_enabled_ = 1;
                        mmc3_irq_enabled_ = 1;
                        break;
                    case 0b100:
                        break; // prescaler? who cares?
                    case 0b101:
                        // mmc3_irq_latch_ = cpu_data_in ^ mapper90_xor_;
                        mmc3_irq_latch_ = v ^ mapper90_xor_;
                        mmc3_irq_reload_ = 1;
                        break;
                    case 0b110:
                        // mapper90_xor_ = cpu_data_in;
                        mapper90_xor_ = v;
                        break;
                    case 0b111:
                        break; // meh
                    }
                }
            }

            // Mapper #65 - Irem's H3001
            if (mapper_ == 0b001110)
            {
                // case ({cpu_addr_in[14:12], cpu_addr_in[2:0]})
                switch (get_bits(a, "14:12,2:0"))
                {
                case 0b000000:
                    // 6'b000000: prg_bank_a_[5:0] = cpu_data_in[5:0]; // $8000
                    set_bits(prg_bank_a_, "5:0", v, "5:0");
                    break;
                case 0b001001:
                    // 6'b001001: mirroring_ = {1'b0, cpu_data_in[7]}; // $9001, mirroring_
                    mirroring_ = get_bits(v, "7");
                    break;
                case 0b001011:
                    // mapper65_irq_out = 0; // ack
                    irq_ = false; // irq_cpu_out = 0;
                    // mapper65_irq_enabled_ = cpu_data_in[7]; // $9003, enable IRQ
                    mapper65_irq_enabled_ = get_bits(v, "7");
                    break;
                case 0b001100:
                    irq_ = false; // mapper65_irq_out = 0; // ack
                    mapper65_irq_value_ = mapper65_irq_latch_; // $9004, IRQ reload
                    break;
                case 0b001101: // mapper65_irq_latch_[15:8] = cpu_data_in; // $9005, IRQ high value
                    set_bits(mapper65_irq_latch_, "15:8", v, "7:0"); break;
                case 0b001110: // mapper65_irq_latch_[7:0] = cpu_data_in; // $9006, IRQ low value
                    set_bits(mapper65_irq_latch_, "7:0", v, "7:0"); break;
                case 0b010000: // prg_bank_b_[5:0] = cpu_data_in[5:0]; // $A000
                    prg_bank_b_ = (prg_bank_b_ & 0b11000000) | (v & 0b00111111); break;
                case 0b011000: // chr_bank_a_[7:0] = cpu_data_in; // $B000
                    set_bits(chr_bank_a_, "7:0", v, "7:0"); break;
                case 0b011001: // chr_bank_b_[7:0] = cpu_data_in[7:0]; // $B001
                    set_bits(chr_bank_b_, "7:0", v, "7:0"); break;
                case 0b011010: // chr_bank_c_[7:0] = cpu_data_in[7:0]; // $B002
                    set_bits(chr_bank_c_, "7:0", v, "7:0"); break;
                case 0b011011: // chr_bank_d_[7:0] = cpu_data_in[7:0]; // $B003
                    set_bits(chr_bank_d_, "7:0", v, "7:0"); break;
                case 0b011100: // chr_bank_e_[7:0] = cpu_data_in[7:0]; // $B004
                    set_bits(chr_bank_e_, "7:0", v, "7:0"); break;
                case 0b011101: // chr_bank_f_[7:0] = cpu_data_in[7:0]; // $B005
                    set_bits(chr_bank_f_, "7:0", v, "7:0"); break;
                case 0b011110: // chr_bank_g_[7:0] = cpu_data_in[7:0]; // $B006
                    set_bits(chr_bank_g_, "7:0", v, "7:0"); break;
                case 0b011111: // chr_bank_h_[7:0] = cpu_data_in[7:0]; // $B007
                    set_bits(chr_bank_h_, "7:0", v, "7:0"); break;
                case 0b100000: // 6'b100000: prg_bank_c_[5:0] = cpu_data_in[5:0]; // $C000
                    set_bits(prg_bank_c_, "5:0", v, "5:0"); break;
                }
            }

            // Mapper #1 - MMC1
            /*
            flag0 - 16KB of SRAM (SOROM)
            */
            if (mapper_ == 0b010000)
            {
                if (v & 0x80) // reset
                {
                    mmc1_load_register_ = with_bits(mmc1_load_register_, "5:0", 0b100000); // mmc1_load_register_[5:0] = 6'b100000;
                    prg_mode_ = 0; // 0x4000 (a) + fixed last (C)
                    prg_bank_c_ = with_bits(prg_bank_c_, "4:0", 0b11110); // prg_bank_c_[4:0] = 5'b11110;
                }
                else {
                    // mmc1_load_register_[5:0] = { cpu_data_in[0], mmc1_load_register_[5:1] };
                    set_bits(mmc1_load_register_, "4:0", mmc1_load_register_, "5:1");
                    set_bits(mmc1_load_register_, "5", v, "0");
                    // if (mmc1_load_register_[0] == 1)
                    if (mmc1_load_register_ & 1)
                    {
                        switch ((a >> 13) & 3)
                        {
                        case 0b00: // 2'b00: begin // $8000-$9FFF
                            if (get_bits(mmc1_load_register_, "4:3") == 0b11) // if (mmc1_load_register_[4:3] == 2'b11)
                            {
                                prg_mode_ = 0; // prg_mode_ = 3'b000;   // 0x4000 (a) + fixed last (C)
                                prg_bank_c_ = with_bits(prg_bank_c_, "4:1", 0b1111); // prg_bank_c_[4:1] = 4'b1111;
                            }
                            //else if (mmc1_load_register_[4:3] == 2'b10)
                            else if (get_bits(mmc1_load_register_, "4:3") == 0b10)
                            {
                                prg_mode_ = 0b001; // prg_mode_ = 3'b001;   // fixed first (C) + 0x4000 (a)
                                prg_bank_c_ = with_bits(prg_bank_c_, "4:1", 0b0000); // prg_bank_c_[4:0] = 4'b0000;
                            }
                            else
                                prg_mode_ = 0b111; // prg_mode_ = 3'b111;   // 0x8000 (a)
                            if (get_bits(mmc1_load_register_, "5"))
                                chr_mode_ = 0b100;
                            else
                                chr_mode_ = 0b000;
                            mirroring_ = with_bits(mirroring_, "1:0", get_bits(mmc1_load_register_, "2:1") ^ 0b10);
                            break;
                        case 0b01: // 2'b01
                            set_bits(chr_bank_a_, "6:2", mmc1_load_register_, "5:1"); // chr_bank_a_[6:2] = mmc1_load_register_[5:1];
                            if (flags_ & 1) // (flags_[0]) - 16KB of SRAM
                            {
                                // PRG RAM page #2 is battery backed
                                sram_page_ = 2 | (get_bits(mmc1_load_register_, "4") ^ 1); // sram_page_ <= {1'b1, ~mmc1_load_register_[4]};
                            }
                            set_bits(prg_bank_a_, "5", mmc1_load_register_, "5"); // prg_bank_a_[5] = mmc1_load_register_[5]; // for SUROM, 512k PRG support
                            set_bits(prg_bank_c_, "5", mmc1_load_register_, "5"); // prg_bank_c_[5] = mmc1_load_register_[5]; // for SUROM, 512k PRG support
                            break;
                        case 0b10: // 2'b10: chr_bank_e_[6:2] = mmc1_load_register_[5:1]; // $C000-$DFFF
                            set_bits(chr_bank_e_, "6:2", mmc1_load_register_, "5:1");
                            break;
                        case 0b11: // 2'b11
                            // prg_bank_a_[4:1] = mmc1_load_register_[4:1];
                            set_bits(prg_bank_a_, "4:1", mmc1_load_register_, "4:1");
                            // sram_enabled_ = ~mmc1_load_register_[5];
                            sram_enabled_ = get_bits(mmc1_load_register_, "5") ^ 1;
                            break;
                        }
                        mmc1_load_register_ = 0b100000; // mmc1_load_register_[5:0] = 6'b100000;
                    }
                }
            }

            // Mapper #9 and #10 - MMC2 and MMC4
            // flag0 - 0=MMC2, 1=MMC4
            if (mapper_ == 0b010001)
            {
                switch ((a >> 12) & 7)
                {
                case 2:  // $A000-$AFFF
                    if (!(flags_ & 1)) {
                        // MMC2
                        set_bits(prg_bank_a_, "3:0", v, "3:0");
                    }
                    else {
                        // MMC4
                        set_bits(prg_bank_a_, "4:1", v, "3:0"); // prg_bank_a_[4:0] = { cpu_data_in[3:0], 1'b0};
                        prg_bank_a_ &= ~1;
                    }
                    break;
                case 3: // $B000-$BFFF
                    set_bits(chr_bank_a_, "6:2", v, "4:0"); // chr_bank_a_[6:2] = cpu_data_in[4:0];
                    break;
                case 4: // $C000-$CFFF
                    set_bits(chr_bank_b_, "6:2", v, "4:0"); // chr_bank_b_[6:2] = cpu_data_in[4:0];
                    break;
                case 5: // $D000-$DFFF
                    set_bits(chr_bank_e_, "6:2", v, "4:0"); // chr_bank_e_[6:2] = cpu_data_in[4:0];
                    break;
                case 6: // $E000-$EFFF
                    set_bits(chr_bank_f_, "6:2", v, "4:0"); // chr_bank_f_[6:2] = cpu_data_in[4:0];
                    break;
                case 7: // $F000-$FFFF
                    mirroring_ = v & 1;
                    break;
                }
            }

            // Mapper #152
            if (mapper_ == 0b010010)
            {
                set_bits(chr_bank_a_, "6:3", v, "3:0"); // chr_bank_a_[6:3] = cpu_data_in[3:0];
                set_bits(prg_bank_a_, "3:1", v, "6:4"); // prg_bank_a_[3:1] = cpu_data_in[6:4];
                if (flags_ & 1)
                    mirroring_ = 2 | get_bits(v, "7"); // mirroring_ = {1'b1, cpu_data_in[7]}; // Mapper #152
                else
                    set_bits(prg_bank_a_, "4", v, "7"); //prg_bank_a_[4] <= cpu_data_in[7]; // Mapper #70
            }

            // Mapper #73 - VRC3
            if (mapper_ == 0b010011)
            {
                switch (get_bits(a, "14:12")) // case (cpu_addr_in[14:12])
                {
                case 0b000: // 3'b000: vrc3_irq_latch_[3:0] = cpu_data_in[3:0]; // $8000-$8FFF
                    set_bits(vrc3_irq_latch_, "3:0", v, "3:0");
                    break;
                case 0b001: // 3'b001: vrc3_irq_latch_[7:4] = cpu_data_in[3:0]; // $9000-$9FFF
                    set_bits(vrc3_irq_latch_, "7:4", v, "3:0");
                    break;
                case 0b010: // 3'b010: vrc3_irq_latch_[11:8] = cpu_data_in[3:0]; // $A000-$AFFF
                    set_bits(vrc3_irq_latch_, "11:8", v, "3:0");
                    break;
                case 0b011: // 3'b011: vrc3_irq_latch_[15:12] = cpu_data_in[3:0]; // $B000-$BFFF
                    set_bits(vrc3_irq_latch_, "15:12", v, "3:0");
                    break;
                case 0b100: // // $C000-$CFFF
                    irq_ = false; // vrc3_irq_out = 0; // ack
                    set_bits(vrc3_irq_control_, "2:0", v, "2:0"); // vrc3_irq_control_[2:0] = cpu_data_in[2:0]; // mode, enabled, enabled after ack
                    if (vrc3_irq_control_ & 2) // if (vrc3_irq_control_[1]) // if E is set
                        vrc3_irq_value_ = vrc3_irq_latch_; // vrc3_irq_value_[15:0] = vrc3_irq_latch_[15:0]; // reload with latch
                    break;
                case 0b101: // // $D000-$DFFF
                    irq_ = false; // vrc3_irq_out = 0; // ack
                    set_bits(vrc3_irq_control_, "1", vrc3_irq_control_, "0"); // vrc3_irq_control_[1] = vrc3_irq_control_[0];
                    break;
                case 0b110: // $E000-$EFFF
                    break;
                case 0b111: // 3'b111: prg_bank_a_[3:1] = cpu_data_in[2:0]; // $F000-$FFFF
                    set_bits(prg_bank_a_, "3:1", v, "2:0");
                    break;
                }
            }

            // Mapper #4 - MMC3/MMC6
            /*
            flag0 - TxSROM
            flag1 - mapper #189
            */
            if (mapper_ == 0b010100)
            {
                // case ({cpu_addr_in[14:13], cpu_addr_in[0]})
                switch (get_bits(a, "14:13,0"))
                {
                case 0b000: // $8000-$9FFE, even
                    set_bits(mmc3_internal_, "2:0", v, "2:0"); // mmc3_internal_[2:0] = cpu_data_in[2:0];
                    if (!(flags_ & 2) && !(flags_ & 4)) // if ((!USE_MAPPER_189 | ~flags_[1]) & (!USE_MAPPER_206 | ~flags_[2]))
                    {
                        if (get_bits(v, "6")) // if (cpu_data_in[6])
                            prg_mode_ = 0b101;
                        else
                            prg_mode_ = 0b100;
                    }
                    if (!(flags_ & 4)) // if (!USE_MAPPER_206 | ~flags_[2]) // disabled for mapper #206
                    {
                        if (v & 0x80) // if (cpu_data_in[7])
                            chr_mode_ = 0b011;
                        else
                            chr_mode_ = 0b010;
                    }
                    break;
                case 0b001: // $8001-$9FFF, odd
                    switch (get_bits(mmc3_internal_, "2:0"))
                    {
                    case 0b000: // 3'b000: chr_bank_a_[7:0] = cpu_data_in[7:0];
                        set_bits(chr_bank_a_, "7:0", v, "7:0"); break;
                    case 0b001: // 3'b001: chr_bank_c_[7:0] = cpu_data_in[7:0];
                        set_bits(chr_bank_c_, "7:0", v, "7:0"); break;
                    case 0b010: // 3'b010: chr_bank_e_[7:0] = cpu_data_in[7:0];
                        set_bits(chr_bank_e_, "7:0", v, "7:0"); break;
                    case 0b011: // 3'b011: chr_bank_f_[7:0] = cpu_data_in[7:0];
                        set_bits(chr_bank_f_, "7:0", v, "7:0"); break;
                    case 0b100: // 3'b100: chr_bank_g_[7:0] = cpu_data_in[7:0];
                        set_bits(chr_bank_g_, "7:0", v, "7:0"); break;
                    case 0b101: // 3'b101: chr_bank_h_[7:0] = cpu_data_in[7:0];
                        set_bits(chr_bank_h_, "7:0", v, "7:0"); break;
                    case 0b110: // 3'b110: if (!ENABLE_MAPPER_189 | ~flags_[1]) prg_bank_a_[(MMC3_BITSIZE-1):0] = cpu_data_in[(MMC3_BITSIZE-1):0];
                        if (!(flags_ & 2))
                            set_bits(prg_bank_a_, "7:0", v, "7:0");
                        break;
                    case 0b111: // 3'b111: if (!ENABLE_MAPPER_189 | ~flags_[1]) prg_bank_b_[(MMC3_BITSIZE-1):0] = cpu_data_in[(MMC3_BITSIZE-1):0];
                        if (!(flags_ & 2))
                            set_bits(prg_bank_b_, "7:0", v, "7:0");
                        break;
                    }
                    break;
                case 0b010: // $A000-$BFFE, even (mirroring_)
                    // if (!ENABLE_MAPPER_206 | ~flags_[2]) // disabled for mapper #206
                    if (!(flags_ & 4))
                        mirroring_ = v & 1; // mirroring_ = {1'b0, cpu_data_in[0]};
                    break;
                case 0b011: // RAM protect... no
                    break;
                case 0b100: // 3'b100: mmc3_irq_latch_ = cpu_data_in; // $C000-$DFFE, even (IRQ latch)
                    mmc3_irq_latch_ = v; break;
                case 0b101: // 3'b101: mmc3_irq_reload_ = 1; // $C001-$DFFF, odd
                    mmc3_irq_reload_ = 1; break;
                case 0b110: // 3'b110: mmc3_irq_enabled_ = 0; // $E000-$FFFE, even
                    irq_ = false;
                    mmc3_irq_enabled_ = 0;
                    break;
                case 0b111: // $E001-$FFFF, odd
                    if (!(flags_ & 4)) // if (!USE_MAPPER_206 | ~flags_[2]) // disabled for mapper #206
                        mmc3_irq_enabled_ = 1; // mmc3_irq_enabled_ = 1;
                    break;
                }
            }

            // Mapper #112
            if (mapper_ == 0b010101)
            {
                switch (get_bits(a, "14:13"))
                {
                case 0b00: // $8000-$9FFF
                    set_bits(mapper112_internal_, "2:0", v, "2:0"); // mapper112_internal_[2:0] = cpu_data_in[2:0];
                    break;
                case 0b01: // $A000-BFFF
                    switch (get_bits(mapper112_internal_, "2:0"))
                    {
                    case 0b000: // 3'b000: prg_bank_a_[5:0] = cpu_data_in[5:0];
                        set_bits(prg_bank_a_, "5:0", v, "5:0"); break;
                    case 0b001: // 3'b001: prg_bank_b_[5:0] = cpu_data_in[5:0];
                        set_bits(prg_bank_b_, "5:0", v, "5:0"); break;
                    case 0b010: // 3'b010: chr_bank_a_[7:0] = cpu_data_in[7:0];
                        set_bits(chr_bank_a_, "7:0", v, "7:0"); break;
                    case 0b011: // 3'b011: chr_bank_c_[7:0] = cpu_data_in[7:0];
                        set_bits(chr_bank_c_, "7:0", v, "7:0"); break;
                    case 0b100: // 3'b100: chr_bank_e_[7:0] = cpu_data_in[7:0];
                        set_bits(chr_bank_e_, "7:0", v, "7:0"); break;
                    case 0b101: // 3'b101: chr_bank_f_[7:0] = cpu_data_in[7:0];
                        set_bits(chr_bank_f_, "7:0", v, "7:0"); break;
                    case 0b110: // 3'b110: chr_bank_g_[7:0] = cpu_data_in[7:0];
                        set_bits(chr_bank_g_, "7:0", v, "7:0"); break;
                    case 0b111: // 3'b111: chr_bank_h_[7:0] = cpu_data_in[7:0];
                        set_bits(chr_bank_h_, "7:0", v, "7:0"); break;
                    }
                    break;
                case 0b10: // $C000-$DFFF
                    break;
                case 0b11: // 2'b11: mirroring_ = {1'b0, cpu_data_in[0]}; // $E000-$FFFF
                    mirroring_ = v & 1; break;
                }
            }

            // Mappers #33 + #48 - Taito
            // flag0=0 - #33, flag0=1 - #48
            if (mapper_ == 0b010110)
            {
                // case ({cpu_addr_in[14:13], cpu_addr_in[1:0]})
                switch (get_bits(a, "14:13,1:0"))
                {
                case 0b0000:
                    set_bits(prg_bank_a_, "5:0", v, "5:0"); // prg_bank_a_[5:0] = cpu_data_in[5:0]; // $8000, PRG Reg 0 (8k @ $8000)
                    if (!(flags_ & 1)) // if (~flags_[0]) // 33
                        mirroring_ = get_bits(v, "6"); // mirroring_ = {1'b0, cpu_data_in[6]};
                    break;
                case 0b0001: // 4'b0001: prg_bank_b_[5:0] = cpu_data_in[5:0]; // $8001, PRG Reg 1 (8k @ $A000)
                    set_bits(prg_bank_b_, "5:0", v, "5:0"); break;
                case 0b0010: // 4'b0010: chr_bank_a_[7:1] = cpu_data_in[6:0]; // $8002, CHR Reg 0 (2k @ $0000)
                    set_bits(chr_bank_a_, "7:1", v, "6:0"); break;
                case 0b0011: // 4'b0011: chr_bank_c_[7:1] = cpu_data_in[6:0]; // $8003, CHR Reg 1 (2k @ $0800)
                    set_bits(chr_bank_c_, "7:1", v, "6:0"); break;
                case 0b0100: // 4'b0100: chr_bank_e_[7:0] = cpu_data_in[7:0]; // $A000, CHR Reg 2 (1k @ $1000)
                    set_bits(chr_bank_e_, "7:0", v, "7:0"); break;
                case 0b0101: // 4'b0101: chr_bank_f_[7:0] = cpu_data_in[7:0]; // $A001, CHR Reg 2 (1k @ $1400)
                    set_bits(chr_bank_f_, "7:0", v, "7:0"); break;
                case 0b0110: // 4'b0110: chr_bank_g_[7:0] = cpu_data_in[7:0]; // $A002, CHR Reg 2 (1k @ $1800)
                    set_bits(chr_bank_g_, "7:0", v, "7:0"); break;
                case 0b0111: // 4'b0111: chr_bank_h_[7:0] = cpu_data_in[7:0]; // $A003, CHR Reg 2 (1k @ $1C00)
                    set_bits(chr_bank_h_, "7:0", v, "7:0"); break;
                case 0b1100: // 4'b1100: if (flags_[0]) mirroring_ = {1'b0, cpu_data_in[6]};	// $E000, mirroring_, for mapper #48
                    if (flags_ & 1) // 48
                        mirroring_ = get_bits(v, "6"); // mirroring_ = cpu_data_in[6];
                    break;
                case 0b1000: // 4'b1000: irq_scanline_latch = ~cpu_data_in; // $C000, IRQ latch
                    mmc3_irq_latch_ = with_bits(mmc3_irq_latch_, "7:0", get_bits(v, "7:0") ^ 0b11111111);
                    break;
                case 0b1001: // 4'b1001: mmc3_irq_reload_ = 1; // $C001, IRQ reload
                    mmc3_irq_reload_ = 1; break;
                case 0b1010: // 4'b1010: mmc3_irq_enabled_ = 1; // $C002, IRQ enable
                    mmc3_irq_enabled_ = 1; break;
                case 0b1011: // 4'b1011: mmc3_irq_enabled_ = 0; // $C003, IRQ disable & ack
                    mmc3_irq_enabled_ = 0;
                    irq_ = false; // irq_cpu_out = 0; // ack
                    break;
                }
            }

            // Mapper #42
            if (mapper_ == 0b010111)
            {
                // case ({cpu_addr_in[14], cpu_addr_in[1:0]})
                switch (get_bits(a, "14,1:0"))
                {
                case 0: // 3'b000: chr_bank_a_[7:3] = cpu_data_in[4:0]; // $8000, CHR Reg (8k @ $8000)
                    set_bits(chr_bank_a_, "7:3", v, "4:0");
                    break;
                case 4: // 3'b100: prg_bank_6000_[3:0] = cpu_data_in[3:0]; // $E000, PRG Reg (8k @ $6000)
                    set_bits(prg_bank_6000_, "3:0", v, "3:0");
                    break;
                case 5: // 3'b101: mirroring_ = {1'b0, cpu_data_in[3]}; // Mirroring
                    mirroring_ = get_bits(v, "3");
                    break;
                case 6: // 3'b110: ... // IRQ
                    mapper42_irq_enabled_ = get_bits(v, "1"); // mapper42_irq_enabled_ = cpu_data_in[1];
                    if (!mapper42_irq_enabled_) // if (!mapper42_irq_enabled_)
                    {
                        irq_ = false; // irq_cpu_out = 0;
                        mapper42_irq_value_ = 0; // mapper42_irq_value_ = 0;
                    }
                    break;
                }
            }

            // Mapper #23 - VRC2/4
            /*
            flag0 - switches A0 and A1 lines. 0=A0,A1 like VRC2b (mapper #23), 1=A1,A0 like VRC2a(#22), VRC2c(#25)
            flag1 - divides CHR bank select by two (mapper #22, VRC2a)
            */
            if (mapper_ == 0b011000)
            {
                std::uint8_t vrc_2b_hi =
                    (flags_ & 5) == 0 ? // (!flags_[0] && !flags_[2]) ?
                    (get_bits(a, "7") | get_bits(a, "2")) // | cpu_addr_in[7] | cpu_addr_in[2]) // mapper #21
                    : (flags_ & 5) == 1 ? //: (flags_[0] && !flags_[2]) ?
                    get_bits(a, "0") // (cpu_addr_in[0]) // mapper #22
                    : (flags_ & 5) == 4 ? // : (!flags_[0] && flags_[2]) ?
                    (get_bits(a, "5") | get_bits(a, "3") | get_bits(a, "1")) // (cpu_addr_in[5] | cpu_addr_in[3] | cpu_addr_in[1]) // mapper #23
                    : (get_bits(a, "2") | get_bits(a, "0")); // : (cpu_addr_in[2] | cpu_addr_in[0]); // mapper #25
                std::uint8_t vrc_2b_low =
                    (flags_ & 5) == 0 ? // (!flags_[0] && !flags_[2]) ?
                    (get_bits(a, "6") | get_bits(a, "1")) // (cpu_addr_in[6] | cpu_addr_in[1]) // mapper #21
                    : (flags_ & 5) == 1 ? // : (flags_[0] && !flags_[2]) ?
                    get_bits(a, "1") // (cpu_addr_in[1]) // mapper #22
                    : (flags_ & 5) == 4 ?// : (!flags_[0] && flags_[2]) ?
                    (get_bits(a, "4") | get_bits(a, "2") | get_bits(a, "0")) // (cpu_addr_in[4] | cpu_addr_in[2] | cpu_addr_in[0]) // mapper #23
                    : (get_bits(a, "3") | get_bits(a, "1")); // : (cpu_addr_in[3] | cpu_addr_in[1]); // mapper #25

                // case ({ cpu_addr_in[14:12], vrc_2b_hi, vrc_2b_low })
                switch ((get_bits(a, "14:12") << 2) | (vrc_2b_hi << 1) | vrc_2b_low)
                {
                case 0b00000: // $8000-$8003, PRG0
                case 0b00001:
                case 0b00010:
                case 0b00011:
                    set_bits(prg_bank_a_, "4:0", v, "4:0"); // prg_bank_a_[4:0] = cpu_data_in[4:0];
                    break;
                case 0b00100: // $9000-$9001, mirroring_
                case 0b00101:
                    // VRC2 - using games are usually well - behaved and only write 0 or 1 to this register,
                    // but Wai Wai World in one instance writes $FF instead
                    if (v != 0b11111111) // if (cpu_data_in != 8'b11111111) mirroring_ = cpu_data_in[1:0]; // $9000-$9001, mirroring_
                        set_bits(mirroring_, "1:0", v, "1:0");
                    break;
                case 0b00110: // $9002-$9004, PRG swap
                case 0b00111:
                    set_bits(prg_mode_, "0", v, "1"); // prg_mode_[0] = cpu_data_in[1];
                    break;
                case 0b01000:	// $A000-$A003, PRG1
                case 0b01001:
                case 0b01010:
                case 0b01011:
                    set_bits(prg_bank_b_, "4:0", v, "4:0"); // prg_bank_b_[4:0] = cpu_data_in[4:0];
                    break;
                case 0b01100: // 5'b01100: chr_bank_a_[3:0] = cpu_data_in[3:0];  // $B000, CHR0 low
                    set_bits(chr_bank_a_, "3:0", v, "3:0"); break;
                case 0b01101: // 5'b01101: chr_bank_a_[7:4] = cpu_data_in[3:0];  // $B001, CHR0 hi
                    set_bits(chr_bank_a_, "7:4", v, "3:0"); break;
                case 0b01110: // 5'b01110: chr_bank_b_[3:0] = cpu_data_in[3:0];  // $B002, CHR1 low
                    set_bits(chr_bank_b_, "3:0", v, "3:0"); break;
                case 0b01111: // 5'b01111: chr_bank_b_[7:4] = cpu_data_in[3:0];  // $B003, CHR1 hi
                    set_bits(chr_bank_b_, "7:4", v, "3:0"); break;
                case 0b10000: // 5'b10000: chr_bank_c_[3:0] = cpu_data_in[3:0];  // $C000, CHR2 low
                    set_bits(chr_bank_c_, "3:0", v, "3:0"); break;
                case 0b10001: // 5'b10001: chr_bank_c_[7:4] = cpu_data_in[3:0];  // $C001, CHR2 hi
                    set_bits(chr_bank_c_, "7:4", v, "3:0"); break;
                case 0b10010: // 5'b10010: chr_bank_d_[3:0] = cpu_data_in[3:0];  // $C002, CHR3 low
                    set_bits(chr_bank_d_, "3:0", v, "3:0"); break;
                case 0b10011: // 5'b10011: chr_bank_d_[7:4] = cpu_data_in[3:0];  // $C003, CHR3 hi
                    set_bits(chr_bank_d_, "7:4", v, "3:0"); break;
                case 0b10100: // 5'b10100: chr_bank_e_[3:0] = cpu_data_in[3:0];  // $D000, CHR4 low
                    set_bits(chr_bank_e_, "3:0", v, "3:0"); break;
                case 0b10101: // 5'b10101: chr_bank_e_[7:4] = cpu_data_in[3:0];  // $D001, CHR4 hi
                    set_bits(chr_bank_e_, "7:4", v, "3:0"); break;
                case 0b10110: // 5'b10110: chr_bank_f_[3:0] = cpu_data_in[3:0];  // $D002, CHR5 low
                    set_bits(chr_bank_f_, "3:0", v, "3:0"); break;
                case 0b10111: // 5'b10111: chr_bank_f_[7:4] = cpu_data_in[3:0];  // $D003, CHR5 hi
                    set_bits(chr_bank_f_, "7:4", v, "3:0"); break;
                case 0b11000: // 5'b11000: chr_bank_g_[3:0] = cpu_data_in[3:0];  // $E000, CHR6 low
                    set_bits(chr_bank_g_, "3:0", v, "3:0"); break;
                case 0b11001: // 5'b11001: chr_bank_g_[7:4] = cpu_data_in[3:0];  // $E001, CHR6 hi
                    set_bits(chr_bank_g_, "7:4", v, "3:0"); break;
                case 0b11010: // 5'b11010: chr_bank_h_[3:0] = cpu_data_in[3:0];  // $E002, CHR7 low
                    set_bits(chr_bank_h_, "3:0", v, "3:0"); break;
                case 0b11011: // 5'b11011: chr_bank_h_[7:4] = cpu_data_in[3:0];  // $E003, CHR7 hi
                    set_bits(chr_bank_h_, "7:4", v, "3:0"); break;
                }

                // if (cpu_addr_in[14:12] == 3'b111)
                if (get_bits(a, "14:12") == 0b111)
                {
                    // case (vrc_2b_hi, vrc_2b_low})
                    switch ((vrc_2b_hi << 1) | vrc_2b_low)
                    {
                    case 0b00: // 2'b00: vrc4_irq_latch_[3:0] = cpu_data_in[3:0];  // IRQ latch low
                        set_bits(vrc4_irq_latch_, "3:0", v, "3:0"); break;
                    case 0b01: // 2'b01: vrc4_irq_latch_[7:4] = cpu_data_in[3:0];  // IRQ latch hi
                        set_bits(vrc4_irq_latch_, "7:4", v, "3:0"); break;
                    case 0b10: // 2'b10 // IRQ control
                        irq_ = false; // vrc4_irq_out = 0; // ack
                        set_bits(vrc4_irq_control_, "2:0", v, "2:0"); // vrc4_irq_control_[2:0] = cpu_data_in[2:0]; // mode, enabled, enabled after ack
                        if (vrc4_irq_control_ & 2) // if (vrc4_irq_control_[1]) begin // if E is set
                        {
                            vrc4_irq_prescaler_counter_ = 0; // vrc4_irq_prescaler_counter_[1:0] = 2'b00; // reset prescaler
                            vrc4_irq_prescaler_ = 0; // vrc4_irq_prescaler_[6:0] = 7'b0000000;
                            set_bits(vrc4_irq_value_, "7:0", vrc4_irq_latch_, "7:0"); // vrc4_irq_value_[7:0] = vrc4_irq_latch_[7:0]; // reload with latch
                        }
                        break;
                    case 0b11: // 2'b11 // IRQ ack
                        irq_ = false; // vrc4_irq_out = 0;
                        set_bits(vrc4_irq_control_, "1", vrc4_irq_control_, "0"); // vrc4_irq_control_[1] = vrc4_irq_control_[0];
                        break;
                    }
                }
            }

            // Mapper #69 - Sunsoft FME-7
            if (mapper_ == 0b011001)
            {
                // if (cpu_addr_in[14:13] == 2'b00) mapper69_internal_[3:0] = cpu_data_in[3:0];
                if (get_bits(a, "14:13") == 0b00) set_bits(mapper69_internal_, "3:0", v, "3:0");
                // if (cpu_addr_in[14:13] == 2'b01)
                if (get_bits(a, "14:13") == 0b01)
                {
                    switch (get_bits(mapper69_internal_, "3:0")) // case (mapper69_internal_[3:0])
                    {
                    case 0b0000: // 4'b0000: chr_bank_a_[7:0] = cpu_data_in[7:0]; // CHR0
                        set_bits(chr_bank_a_, "7:0", v, "7:0"); break;
                    case 0b0001: // 4'b0001: chr_bank_b_[7:0] = cpu_data_in[7:0]; // CHR1
                        set_bits(chr_bank_b_, "7:0", v, "7:0"); break;
                    case 0b0010: // 4'b0010: chr_bank_c_[7:0] = cpu_data_in[7:0]; // CHR2
                        set_bits(chr_bank_c_, "7:0", v, "7:0"); break;
                    case 0b0011: // 4'b0011: chr_bank_d_[7:0] = cpu_data_in[7:0]; // CHR3
                        set_bits(chr_bank_d_, "7:0", v, "7:0"); break;
                    case 0b0100: // 4'b0100: chr_bank_e_[7:0] = cpu_data_in[7:0]; // CHR4
                        set_bits(chr_bank_e_, "7:0", v, "7:0"); break;
                    case 0b0101: // 4'b0101: chr_bank_f_[7:0] = cpu_data_in[7:0]; // CHR5
                        set_bits(chr_bank_f_, "7:0", v, "7:0"); break;
                    case 0b0110: // 4'b0110: chr_bank_g_[7:0] = cpu_data_in[7:0]; // CHR6
                        set_bits(chr_bank_g_, "7:0", v, "7:0"); break;
                    case 0b0111: // 4'b0111: chr_bank_h_[7:0] = cpu_data_in[7:0]; // CHR7
                        set_bits(chr_bank_h_, "7:0", v, "7:0"); break;
                    case 0b1000: // 4'b1000: {sram_enabled_, map_rom_on_6000_, prg_bank_6000_} = {cpu_data_in[7], ~cpu_data_in[6], cpu_data_in[5:0]}; // PRG0
                        sram_enabled_ = (v >> 7) & 1;
                        map_rom_on_6000_ = ((v >> 6) & 1) ^ 1;
                        prg_bank_6000_ = v & 0x3F;
                        break;
                    case 0b1001: // 4'b1001: prg_bank_a_[5:0] = cpu_data_in[5:0]; // PRG1
                        set_bits(prg_bank_a_, "5:0", v, "5:0"); break;
                    case 0b1010: // 4'b1010: prg_bank_b_[5:0] = cpu_data_in[5:0]; // PRG2
                        set_bits(prg_bank_b_, "5:0", v, "5:0"); break;
                    case 0b1011: // 4'b1011: prg_bank_c_[5:0] = cpu_data_in[5:0]; // PRG3
                        set_bits(prg_bank_c_, "5:0", v, "5:0"); break;
                    case 0b1100: // 4'b1100: mirroring_[1:0] = cpu_data_in[1:0]; // mirroring_
                        set_bits(mirroring_, "1:0", v, "1:0"); break;
                    case 0b1101: // 4'b1101
                        irq_ = false; // fme7_irq_out = 0; // ack
                        mapper69_counter_enabled_ = get_bits(v, "7"); // fme7_counter_enabled = cpu_data_in[7];
                        mapper69_irq_enabled_ = get_bits(v, "0"); // fme7_irq_enabled = cpu_data_in[0];
                        break;
                    case 0b1110: // 4'b1110: fme7_irq_value[7:0] = cpu_data_in[7:0]; // IRQ low
                        set_bits(mapper69_irq_value_, "7:0", v, "7:0"); break;
                    case 0b1111: // fme7_irq_value[15:8] = cpu_data_in[7:0]; // IRQ high
                        set_bits(mapper69_irq_value_, "15:8", v, "7:0"); break;
                    }
                }
            }

            // Mapper #32 - Irem's G-101
            if (mapper_ == 0b011010)
            {
                switch (get_bits(a, "14:12"))
                {
                case 0b000: // 2'b00: prg_bank_a_[5:0] = cpu_data_in[5:0]; // $8000-$8FFF, PRG0
                    set_bits(prg_bank_a_, "5:0", v, "5:0");
                    break;
                case 0b001: // 2'b01: {prg_mode_[0], mirroring_} = {cpu_data_in[1], 1'b0, cpu_data_in[0]}; // $9000-$9FFF, PRG mode, mirroring_
                    set_bits(prg_mode_, "0", v, "1");
                    mirroring_ = v & 1;
                    break;
                case 0b010: // 2'b10: prg_bank_b_[5:0] = cpu_data_in[5:0]; // $A000-$AFFF, PRG1
                    set_bits(prg_bank_b_, "5:0", v, "5:0");
                    break;
                case 0b011: // $B000-$BFFF, CHR regs
                    switch (get_bits(a, "2:0"))
                    {
                    case 0b000: // 3'b000: chr_bank_a_[7:0] = cpu_data_in[7:0];
                        set_bits(chr_bank_a_, "7:0", v, "7:0"); break;
                    case 0b001: // 3'b001: chr_bank_b_[7:0] = cpu_data_in[7:0];
                        set_bits(chr_bank_b_, "7:0", v, "7:0"); break;
                    case 0b010: // 3'b010: chr_bank_c_[7:0] = cpu_data_in[7:0];
                        set_bits(chr_bank_c_, "7:0", v, "7:0"); break;
                    case 0b011: // 3'b011: chr_bank_d_[7:0] = cpu_data_in[7:0];
                        set_bits(chr_bank_d_, "7:0", v, "7:0"); break;
                    case 0b100: // 3'b100: chr_bank_e_[7:0] = cpu_data_in[7:0];
                        set_bits(chr_bank_e_, "7:0", v, "7:0"); break;
                    case 0b101: // 3'b101: chr_bank_f_[7:0] = cpu_data_in[7:0];
                        set_bits(chr_bank_f_, "7:0", v, "7:0"); break;
                    case 0b110: // 3'b110: chr_bank_g_[7:0] = cpu_data_in[7:0];
                        set_bits(chr_bank_g_, "7:0", v, "7:0"); break;
                    case 0b111: // 3'b111: chr_bank_h_[7:0] = cpu_data_in[7:0];
                        set_bits(chr_bank_h_, "7:0", v, "7:0"); break;
                    }
                    break;
                }
            }

            // Mapper #36 is assigned to TXC's PCB 01-22000-400
            if (mapper_ == 0b011101)
            {
                if (get_bits(a, "14:1") != 0b11111111111111) // (cpu_addr_in[14:1] != 14'b11111111111111)
                {
                    // prg_bank_a_[5:2] = cpu_data_in[7:4];
                    set_bits(prg_bank_a_, "5:2", v, "7:4");
                    // chr_bank_a_[6:3] = cpu_data_in[3:0];
                    set_bits(chr_bank_a_, "6:3", v, "3:0");
                }
            }

            // Mapper #70
            if (mapper_ == 0b011110)
            {
                // prg_bank_a_[4:1] = cpu_data_in[7:4];
                set_bits(prg_bank_a_, "4:1", v, "7:4");
                // chr_bank_a_[6:3] = cpu_data_in[3:0];
                set_bits(chr_bank_a_, "6:3", v, "3:0");
            }

            // Mapper #75 - VRC1
            if (mapper_ == 0b100010)
            {
                // case (cpu_addr_in[14:12])
                switch (get_bits(a, "14:12"))
                {
                case 0b000: // 3'b000: prg_bank_a_[3:0] = cpu_data_in[3:0]; // $8000-$8FFF
                    set_bits(prg_bank_a_, "3:0", v, "3:0"); break;
                case 0b001:
                    mirroring_ = v & 1; // mirroring_ = {1'b0, cpu_data_in[0]};
                    set_bits(chr_bank_a_, "6", v, "1"); // chr_bank_a_[6] = cpu_data_in[1];
                    set_bits(chr_bank_e_, "6", v, "2"); // chr_bank_e_[6] = cpu_data_in[2];
                    break;
                case 0b010: // 3'b010: prg_bank_b_[3:0] = cpu_data_in[3:0]; // $A000-$AFFF
                    set_bits(prg_bank_b_, "3:0", v, "3:0"); break;
                case 0b100: // 3'b100: prg_bank_c_[3:0] = cpu_data_in[3:0]; // $C000-$CFFF
                    set_bits(prg_bank_c_, "3:0", v, "3:0"); break;
                case 0b110: // 3'b110: �hr_bank_a[5:2] = cpu_data_in[3:0]; // $E000-$EFFF
                    set_bits(chr_bank_a_, "5:2", v, "3:0"); break;
                case 0b111: // 3'b111: chr_bank_e_[5:2] = cpu_data_in[3:0]; // $F000-$FFFF
                    set_bits(chr_bank_e_, "5:2", v, "3:0"); break;
                }
            }

            // Mapper #83 - Cony/Yoko
            if (mapper_ == 0b100011)
            {
                // case (cpu_addr_in[9:8])
                switch (get_bits(a, "9:8"))
                {
                case 0b00: // $80xx
                    set_bits(prg_bank_a_, "4:1", v, "3:0");
                    break;
                case 0b01: // $81xx
                    mirroring_ = get_bits(v, "1:0"); // mirroring_ <= cpu_data_in[1:0];
                    set_bits(prg_mode_, "2", v, "4"); // prg_mode_[2] <= cpu_data_in[4];
                    map_rom_on_6000_ = get_bits(v, "5"); // map_rom_on_6000_ <= cpu_data_in[5];
                    mapper83_irq_enabled_latch_ = get_bits(v, "7"); // mapper83_irq_enabled_latch_ <= cpu_data_in[7];
                    break;
                case 0b10: // 82xx
                    if (!get_bits(a, "0")) // if (!cpu_addr_in[0])
                    {
                        irq_ = false; // mapper83_irq_out <= 0;
                        set_bits(mapper83_irq_counter_, "7:0", v, "7:0"); // mapper83_irq_counter_[7:0] <= cpu_data_in[7:0];
                    }
                    else {
                        mapper83_irq_enabled_ = mapper83_irq_enabled_latch_; //mapper83_irq_enabled_ <= mapper83_irq_enabled_latch_;
                        set_bits(mapper83_irq_counter_, "15:8", v, "7:0"); // mapper83_irq_counter_[15:8] <= cpu_data_in[7:0];
                    }
                    break;
                case 0b11:
                    if (!get_bits(a, "4")) // if (!cpu_addr_in[4])
                    {
                        switch (get_bits(a, "1:0")) // case (cpu_addr_in[1:0])
                        {
                        case 0b00: set_bits(prg_bank_a_, "7:0", v, "7:0"); break; // 2'b00: prg_bank_a_[7:0] <= cpu_data_in[7:0];
                        case 0b01: set_bits(prg_bank_b_, "7:0", v, "7:0"); break; // 2'b01: prg_bank_b_[7:0] <= cpu_data_in[7:0];
                        case 0b10: set_bits(prg_bank_c_, "7:0", v, "7:0"); break; // 2'b10: prg_bank_c_[7:0] <= cpu_data_in[7:0];
                        case 0b11: set_bits(prg_bank_6000_, "7:0", v, "7:0"); break; //2'b11: prg_bank_6000_[7:0] <= cpu_data_in[7:0];
                        }
                    }
                    else {
                        if (!(flags_ & 0b100))
                        {
                            switch (get_bits(a, "2:0")) // case (cpu_addr_in[2:0])
                            {
                            case 0b000: set_bits(chr_bank_a_, "7:0", v, "7:0"); break; // 3'b000: chr_bank_a_[7:0] <= cpu_data_in[7:0];
                            case 0b001: set_bits(chr_bank_b_, "7:0", v, "7:0"); break; // 3'b001: chr_bank_b_[7:0] <= cpu_data_in[7:0];
                            case 0b010: set_bits(chr_bank_c_, "7:0", v, "7:0"); break; // 3'b010: chr_bank_c_[7:0] <= cpu_data_in[7:0];
                            case 0b011: set_bits(chr_bank_d_, "7:0", v, "7:0"); break; // 3'b011: chr_bank_d_[7:0] <= cpu_data_in[7:0];
                            case 0b100: set_bits(chr_bank_e_, "7:0", v, "7:0"); break; // 3'b100: chr_bank_e_[7:0] <= cpu_data_in[7:0];
                            case 0b101: set_bits(chr_bank_f_, "7:0", v, "7:0"); break; // 3'b101: chr_bank_f_[7:0] <= cpu_data_in[7:0];
                            case 0b110: set_bits(chr_bank_g_, "7:0", v, "7:0"); break; // 3'b110: chr_bank_g_[7:0] <= cpu_data_in[7:0];
                            case 0b111: set_bits(chr_bank_h_, "7:0", v, "7:0"); break; // 3'b111: chr_bank_h_[7:0] <= cpu_data_in[7:0];
                            }
                        }
                        else {
                            switch (get_bits(a, "2:0")) // case (cpu_addr_in[2:0])
                            {
                            case 0b000:
                                set_bits(chr_bank_a_, "8:1", v, "7:0"); break; // 3'b000: chr_bank_a_[8:1] <= cpu_data_in[7:0];
                            case 0b001:
                                set_bits(chr_bank_c_, "8:1", v, "7:0"); break; // 3'b001: chr_bank_c_[8:1] <= cpu_data_in[7:0];
                            case 0b110:
                                set_bits(chr_bank_e_, "8:1", v, "7:0"); break; // 3'b110: chr_bank_e_[8:1] <= cpu_data_in[7:0];
                            case 0b111:
                                set_bits(chr_bank_g_, "8:1", v, "7:0"); break; // 3'b111: chr_bank_g_[8:1] <= cpu_data_in[7:0];
                            }
                        }
                    }
                    break;
                }
            }

            // Mapper #67 - Sunsoft-3
            if (mapper_ == 0b100100)
            {
                if (get_bits(a, "11")) // if (cpu_addr_in[11])
                {
                    switch (get_bits(a, "14:12")) // case (cpu_addr_in[14:12])
                    {
                    case 0b000: // 3'b000: chr_bank_a_[6:1] <= cpu_data_in[5:0]; // $8800
                        set_bits(chr_bank_a_, "6:1", v, "5:0"); break;
                    case 0b001: // 3'b001: chr_bank_c_[6:1] <= cpu_data_in[5:0]; // $9800
                        set_bits(chr_bank_c_, "6:1", v, "5:0"); break;
                    case 0b010: // 3'b010: chr_bank_e_[6:1] <= cpu_data_in[5:0]; // $A800
                        set_bits(chr_bank_e_, "6:1", v, "5:0"); break;
                    case 0b011: // 3'b011: chr_bank_g_[6:1] <= cpu_data_in[5:0]; // $B800
                        set_bits(chr_bank_g_, "6:1", v, "5:0"); break;
                    case 0b100: // 3'b100: begin // $C800, IRQ load
                        mapper67_irq_latch_ = ~mapper67_irq_latch_;
                        if (mapper67_irq_latch_)
                            set_bits(mapper67_irq_counter_, "15:8", v, "7:0"); // mapper67_irq_counter_[15:8] <= cpu_data_in[7:0];
                        else
                            set_bits(mapper67_irq_counter_, "7:0", v, "7:0"); // mapper67_irq_counter_[7:0] <= cpu_data_in[7:0];
                        break;
                    case 0b101: // 3'b101: begin // $D800, IRQ enable
                        mapper67_irq_latch_ = 0; // mapper67_irq_latch_ <= 0;
                        set_bits(mapper67_irq_enabled_, "0", v, "4"); // mapper67_irq_enabled_ <= cpu_data_in[4];
                        break;
                    case 0b110: // 3'b110: mirroring_[1:0] <= cpu_data_in[1:0];  // $E800
                        set_bits(mirroring_, "1:0", v, "1:0");
                        break;
                    case 0b111: // 3'b111: prg_bank_a_[4:1] <= cpu_data_in[3:0]; // $F800
                        set_bits(prg_bank_a_, "4:1", v, "3:0");
                        break;
                    }
                }
                else {
                    // Interrupt Acknowledge ($8000)
                    irq_ = false; // mapper67_irq_out <= 0;
                }
            }

            // Mapper #89 - Sunsoft-2 chip on the Sunsoft-3 board
            if (mapper_ == 0b100101)
            {
                // prg_bank_a_[3:1] <= cpu_data_in[6:4];
                set_bits(prg_bank_a_, "3:1", v, "6:4");
                // chr_bank_a_[6:3] <= {cpu_data_in[7], cpu_data_in[2:0]};
                set_bits(chr_bank_a_, "6:3", v, "7,2:0");
                // mirroring_[1:0] <= {1'b1, cpu_data_in[3]};
                set_bits(mirroring_, "1", 1, "0");
                set_bits(mirroring_, "0", v, "3");
            }
        }
    }

    void clock_m2(std::uint64_t) override {
        if (!a12_ && a12_low_m2_ < 3) ++a12_low_m2_;
        if (ppu_idle_m2_ < 15) ++ppu_idle_m2_;
        else new_screen_ = true;
        // Mapper #23 - VRC4
        if (vrc4_irq_control_ & 2) // if (ENABLE_MAPPER_021_022_023_025 & ENABLE_VRC4_INTERRUPTS & (vrc4_irq_control_[1]))
        {
            vrc4_irq_prescaler_++; // vrc4_irq_prescaler_ = vrc4_irq_prescaler_ + 1'b1; // count prescaler
            // if ((vrc4_irq_prescaler_counter_[1] == 0 && vrc4_irq_prescaler_ == 114)
            //   || (vrc4_irq_prescaler_counter_[1] == 1 && vrc4_irq_prescaler_ == 113)) // 114, 114, 113
            if ((!(vrc4_irq_prescaler_counter_ & 2) && vrc4_irq_prescaler_ == 114) || ((vrc4_irq_prescaler_counter_ & 2) && vrc4_irq_prescaler_ == 113))
            {
                vrc4_irq_prescaler_ = 0; // vrc4_irq_prescaler_ = 0;
                vrc4_irq_prescaler_counter_++; // vrc4_irq_prescaler_counter_ = vrc4_irq_prescaler_counter_ + 1'b1;
                if (vrc4_irq_prescaler_counter_ == 0b11) vrc4_irq_prescaler_counter_ = 0; // if (vrc4_irq_prescaler_counter_ == 2'b11) vrc4_irq_prescaler_counter_ =  2'b00;
                vrc4_irq_value_++; // {carry, vrc4_irq_value_[7:0]} = vrc4_irq_value_[7:0] + 1'b1;
                if (vrc4_irq_value_ == 0) // f (carry)
                {
                    irq_ = true;
                    vrc4_irq_value_ = vrc4_irq_latch_; // irq_cpu_value[7:0] = vrc4_irq_latch_[7:0];
                }
            }
        }

        // Mapper #73 - VRC3
        if (vrc3_irq_control_ & 2)
        {
            if (vrc3_irq_control_ & 4) // if (vrc3_irq_control_[2])
            {  // 8-bit mode
                //vrc3_irq_value_ = set_bits(vrc3_irq_value_, "7:0", get_bits(vrc3_irq_value_, "7:0") + 1); // vrc3_irq_value_[7:0] = vrc3_irq_value_[7:0] + 1'b1;
                vrc3_irq_value_ = (vrc3_irq_value_ & 0xFF00) | ((vrc3_irq_value_ + 1) & 0xFF);
                //if (get_bits(vrc3_irq_value_, "7:0") == 0) // if (vrc3_irq_value_[7:0] == 0)
                if ((vrc3_irq_value_ & 0xFF) == 0)
                {
                    irq_ = true; // vrc3_irq_out = 1;
                    //SET_BITS(vrc3_irq_value_, "7:0", vrc3_irq_latch_, "7:0"); // vrc3_irq_value_[7:0] = vrc3_irq_latch_[7:0];
                    vrc3_irq_value_ = (vrc3_irq_value_ & 0xFF00) | (vrc3_irq_latch_ & 0xFF);
                }
            }
            else { // 16-bit
                //vrc3_irq_value_ = set_bits(vrc3_irq_value_, "15:0", get_bits(vrc3_irq_value_, "15:0") + 1); // vrc3_irq_value_[15:0] = vrc3_irq_value_[15:0] + 1'b1;
                vrc3_irq_value_ += 1;
                if (vrc3_irq_value_ == 0) // if (vrc3_irq_value_[15:0] == 0)
                {
                    irq_ = true; // vrc3_irq_out = 1;
                    //SET_BITS(vrc3_irq_value_, "15:0", vrc3_irq_latch_, "15:0"); // vrc3_irq_value_[15:0] = vrc3_irq_latch_[15:0];
                    vrc3_irq_value_ = vrc3_irq_latch_;
                }
            }
        }

        // Mapper #69 - Sunsoft FME-7
        // if (ENABLE_MAPPER_069 & fme7_counter_enabled)
        if (mapper69_counter_enabled_)
        {
            // {carry, fme7_irq_value[15:0]} = {0'b0, fme7_irq_value[15:0]} - 1'b1;
            mapper69_irq_value_--;
            // if (fme7_irq_enabled && carry) fme7_irq_out = 1;
            if (mapper69_irq_enabled_ && mapper69_irq_value_ == 0xFFFF) irq_ = true;
        }

        // Mapper #18
        if (mapper18_irq_control_ & 1) // if (mapper18_irq_control_[0])
        {
            std::uint8_t carry;
            //carry = get_bits(mapper18_irq_value_, "3:0") - 1;
            carry = (mapper18_irq_value_ & 0x0F) - 1;
            //SET_BITS(mapper18_irq_value_, "3:0", carry, "3:0");
            mapper18_irq_value_ = (mapper18_irq_value_ & 0xFFF0) | (carry & 0x0F);
            carry = (carry >> 4) & 1;
            // if (mapper18_irq_control_[3] == 1'b0)
            if (!(mapper18_irq_control_ & 0b1000))
            {
                //carry = get_bits(mapper18_irq_value_, "7:4") - carry;
                carry = ((mapper18_irq_value_ >> 4) & 0x0F) - carry;
                //SET_BITS(mapper18_irq_value_, "7:4", carry, "3:0");
                mapper18_irq_value_ = (mapper18_irq_value_ & 0xFF0F) | ((carry & 0x0F) << 4);
                carry = (carry >> 4) & 1;
            }
            // if (mapper18_irq_control_[3:2] == 2'b00)
            if (!(mapper18_irq_control_ & 0b1100))
            {
                //carry = get_bits(mapper18_irq_value_, "11:8") - carry;
                carry = ((mapper18_irq_value_ >> 8) & 0x0F) - carry;
                //SET_BITS(mapper18_irq_value_, "11:8", carry, "3:0");
                mapper18_irq_value_ = (mapper18_irq_value_ & 0xF0FF) | ((carry & 0x0F) << 8);
                carry = (carry >> 4) & 1;
            }
            // if (mapper18_irq_control_[3:1] == 3'b000)
            if (!(mapper18_irq_control_ & 0b1110))
            {
                //carry = get_bits(mapper18_irq_value_, "15:12") - carry;
                carry = ((mapper18_irq_value_ >> 12) & 0x0F) - carry;
                //SET_BITS(mapper18_irq_value_, "15:12", carry, "3:0");
                mapper18_irq_value_ = (mapper18_irq_value_ & 0x0FFF) | ((carry & 0x0F) << 12);
                carry = (carry >> 4) & 1;
            }
            if (carry)
                irq_ = true;
        }

        // Mapper #65 - Irem's H3001
        // if (mapper65_irq_enabled_)
        if (mapper65_irq_enabled_)
        {
            if (mapper65_irq_value_ != 0) // if (mapper65_irq_value_[15:0] != 0)
            {
                mapper65_irq_value_--; // mapper65_irq_value_[15:0] = mapper65_irq_value_[15:0] - 1;
                if (!mapper65_irq_value_)
                    irq_ = true; // if (mapper65_irq_value_[15:0] == 0) irq_cpu_out = 1;
            }
        }

        // Mapper #42
        if (mapper42_irq_enabled_)
        {
            //mapper42_irq_value_ = set_bits(mapper42_irq_value_, "14:0", get_bits(mapper42_irq_value_, "14:0") + 1);
            //if (get_bits(mapper42_irq_value_, "14:13") == 0b11)
            mapper42_irq_value_++;
            if (mapper42_irq_value_ >> 15) mapper42_irq_value_ = 0;
            if (((mapper42_irq_value_ >> 13) & 0b11) == 0b11)
                irq_ = true;
            else
                irq_ = false;
        }

        // Mapper #83 - Cony/Yoko
        if (mapper83_irq_enabled_)
        {
            if (mapper83_irq_counter_ == 0) // if (mapper83_irq_counter_ == 0)
                irq_ = true; // mapper83_irq_out <= 1;
            mapper83_irq_counter_--; // mapper83_irq_counter_ = mapper83_irq_counter_ - 1'b1;
        }

        // Mapper #67 - Sunsoft-3
        if (mapper67_irq_enabled_)
        {
            mapper67_irq_counter_--; // mapper67_irq_counter_ = mapper67_irq_counter_ - 1'b1;
            if (mapper67_irq_counter_ == 0xFFFF) // if (mapper67_irq_counter_ == 16'hFFFF)
            {
                irq_ = true; // mapper67_irq_out <= 1; // fire IRQ
                mapper67_irq_enabled_ = 0; // mapper67_irq_enabled_ <= 0; // disable IRQ
            }
        }
    }

    void ppu_bus(const PpuBusEvent& event) override {
        const auto a = event.address & 0x3fff;
        const bool high = a & 0x1000;
        if (high && !a12_) {
            if (a12_low_m2_ == 3) clock_mmc3_irq();
            a12_low_m2_ = 0;
        }
        a12_ = high;
        if (event.phase != PpuBusPhase::Read) return;
        ppu_idle_m2_ = 0;
        const bool leave_vblank = new_screen_clear_;
        if (!new_screen_ && new_screen_clear_) new_screen_clear_ = false;
        if (new_screen_ && !new_screen_clear_) {
            ppu_scanline_ = 0;
            new_screen_clear_ = true;
            mapper_163_latch_ = 0;
        } else if ((a & 0x3000) == 0x2000) {
            if (ppu_nt_read_count_ < 3) {
                ++ppu_nt_read_count_;
            } else {
                ++ppu_scanline_;
                if (mmc5_irq_enabled_ && ppu_scanline_ == static_cast<std::uint8_t>(mmc5_irq_line_ + 1)) {
                    irq_ = true;
                    mmc5_irq_out_ = 1;
                }
                if (ppu_scanline_ == 129) mapper_163_latch_ = 1;
            }
        } else {
            ppu_nt_read_count_ = 0;
        }
        if (leave_vblank) new_screen_ = false;
    }

    void chr_read(std::uint16_t a) override {
        if (mapper_ != 0b010001) return;
        switch (a & 0x3ff8) {
        case 0x0fd8: ppu_latch0_ = 0; break;
        case 0x0fe8: ppu_latch0_ = 1; break;
        case 0x1fd8: ppu_latch1_ = 0; break;
        case 0x1fe8: ppu_latch1_ = 1; break;
        default: break;
        }
    }

protected:
    std::uint16_t state_version() const override { return 1; }

    void sync_state(StateArchive& state) override {
        state.fields(sram_enabled_, sram_page_, can_write_chr_, map_rom_on_6000_, flags_, mapper_, can_write_flash_,
                     mirroring_, four_screen_, lockout_, prg_base_, prg_mask_, prg_mode_, prg_bank_6000_, prg_bank_a_,
                     prg_bank_b_, prg_bank_c_, prg_bank_d_, chr_mask_, chr_mode_, chr_bank_a_, chr_bank_b_,
                     chr_bank_c_, chr_bank_d_, chr_bank_e_, chr_bank_f_, chr_bank_g_, chr_bank_h_, ppu_latch0_,
                     ppu_latch1_, lreset_, mmc1_load_register_, mmc3_internal_, mapper69_internal_,
                     mapper112_internal_, mapper_163_latch_, mapper163_r0_, mapper163_r1_, mapper163_r2_,
                     mapper163_r3_, mapper163_r4_, mapper163_r5_, mul1_, mul2_, mmc3_irq_enabled_,
                     mmc3_irq_latch_, mmc3_irq_counter_, mmc3_irq_reload_, mmc5_irq_enabled_, mmc5_irq_line_,
                     mmc5_irq_out_, mapper18_irq_value_, mapper18_irq_control_, mapper18_irq_latch_,
                     mapper65_irq_enabled_, mapper65_irq_value_, mapper65_irq_latch_, mapper69_irq_enabled_,
                     mapper69_counter_enabled_, mapper69_irq_value_, vrc4_irq_value_, vrc4_irq_control_,
                     vrc4_irq_latch_, vrc4_irq_prescaler_, vrc4_irq_prescaler_counter_, vrc3_irq_value_,
                     vrc3_irq_control_, vrc3_irq_latch_, mapper42_irq_enabled_, mapper42_irq_value_,
                     mapper83_irq_enabled_latch_, mapper83_irq_enabled_, mapper83_irq_counter_, mapper90_xor_,
                     mapper67_irq_enabled_, mapper67_irq_latch_, mapper67_irq_counter_, flash_state_,
                     flash_buffer_a_, flash_buffer_v_, cfi_mode_, a12_, irq_, a12_low_m2_, ppu_idle_m2_,
                     ppu_nt_read_count_, ppu_scanline_, new_screen_, new_screen_clear_);
        state.valid &= mirroring_ < 4 && prg_mode_ < 8 && chr_mode_ < 8 && mapper_ < 64 && flags_ < 8 &&
                       sram_page_ < 4 && flash_state_ <= flash_buffer_a_.size() && a12_low_m2_ <= 3;
    }

private:
    std::uint32_t mapped_prg_bank(std::uint8_t bank) const {
        return (prg_base_ >> 13) | (bank & ((~(prg_mask_ >> 13) & 0xfe) | 1));
    }

    std::uint32_t prg_bank(std::uint16_t a) const {
        if (a < 0x8000) return mapped_prg_bank(prg_bank_6000_);
        const unsigned slot = (a >> 13) & 3;
        switch (prg_mode_ & 7) {
        case 1: return (mapped_prg_bank(slot < 2 ? prg_bank_c_ : prg_bank_a_) & ~1u) | (slot & 1);
        case 4: return mapped_prg_bank(std::array{prg_bank_a_, prg_bank_b_, prg_bank_c_, prg_bank_d_}[slot]);
        case 5: return mapped_prg_bank(std::array{prg_bank_c_, prg_bank_b_, prg_bank_a_, prg_bank_d_}[slot]);
        case 6: return (mapped_prg_bank(prg_bank_b_) & ~3u) | slot;
        case 7: return (mapped_prg_bank(prg_bank_a_) & ~3u) | slot;
        default: return (mapped_prg_bank(slot < 2 ? prg_bank_a_ : prg_bank_c_) & ~1u) | (slot & 1);
        }
    }

    static std::size_t rom_offset(const CartridgeMemory& memory, std::uint32_t bank, std::uint16_t a) {
        const auto size = memory.bytes(MemoryRegion::PrgRom).size();
        return size ? bank_index(bank, 0x2000, a) % size : 0;
    }

    // 1 KiB CHR bank for a pattern-table address, before the CHR mask is applied.
    std::uint32_t chr_bank(std::uint16_t a) const {
        const unsigned slot = (a >> 10) & 7;
        const unsigned shift = mapper_ == 0b011000 && (flags_ & 0b010) ? 1 : 0;
        const auto one = [&](std::uint32_t bank) { return bank >> shift; };
        const auto two = [&](std::uint32_t bank) { return ((bank >> 1 >> shift) << 1) | (slot & 1); };
        const auto four = [&](std::uint32_t bank) { return ((bank >> 2 >> shift) << 2) | (slot & 3); };
        const std::array<std::uint32_t, 4> pairs{chr_bank_a_, chr_bank_c_, chr_bank_e_, chr_bank_g_};
        const std::array<std::uint32_t, 4> singles{chr_bank_e_, chr_bank_f_, chr_bank_g_, chr_bank_h_};
        switch (chr_mode_ & 7) {
        case 1: return ((mapper_163_latch_ >> shift) << 2) | (slot & 3);
        case 2: return slot < 4 ? two(pairs[slot >> 1]) : one(singles[slot & 3]);
        case 3: return slot < 4 ? one(singles[slot]) : two(pairs[(slot >> 1) & 1]);
        case 4: return four(slot < 4 ? chr_bank_a_ : chr_bank_e_);
        case 5:
            return slot < 4 ? four(ppu_latch0_ ? chr_bank_b_ : chr_bank_a_) : four(ppu_latch1_ ? chr_bank_f_ : chr_bank_e_);
        case 6: return two(pairs[slot >> 1]);
        case 7:
            return one(std::array<std::uint32_t, 8>{chr_bank_a_, chr_bank_b_, chr_bank_c_, chr_bank_d_, chr_bank_e_,
                                                    chr_bank_f_, chr_bank_g_, chr_bank_h_}[slot]);
        default: return ((chr_bank_a_ >> 3 >> shift) << 3) | slot;
        }
    }

    std::optional<std::uint8_t> register_read(std::uint16_t a) const {
        if (a < 0x4020 || a >= 0x6000) return std::nullopt;
        if (mapper_ == 0b000000 && a >= 0x5000) return 0;
        if (mapper_ == 0b000110 && (a & 0x7700) == 0x5100)
            return static_cast<std::uint8_t>(mapper163_r2_ | mapper163_r0_ | mapper163_r1_ | ~mapper163_r3_);
        if (mapper_ == 0b000110 && (a & 0x7700) == 0x5500) return mapper163_r5_ & 1 ? mapper163_r2_ : mapper163_r1_;
        if (mapper_ == 0b001111 && a == 0x5204)
            return static_cast<std::uint8_t>(mmc5_irq_out_ << 7 | (new_screen_ ? 0 : 0x40));
        if (mapper_ == 0b011101 && (a & 0xe100) == 0x4100) return static_cast<std::uint8_t>((prg_bank_a_ & 0x0c) << 2);
        if (mapper_ == 0b100011 && (a & 0x7000) == 0x5000) return flags_ & 3;
        if (mapper_ == 0b001101 && a == 0x5800) return static_cast<std::uint8_t>(mul1_ * mul2_);
        if (mapper_ == 0b001101 && a == 0x5801) return static_cast<std::uint8_t>((mul1_ * mul2_) >> 8);
        return std::nullopt;
    }

    void clock_mmc3_irq() {
        if (mmc3_irq_reload_ || !mmc3_irq_counter_) {
            mmc3_irq_counter_ = mmc3_irq_latch_;
            mmc3_irq_reload_ = 0;
        } else {
            --mmc3_irq_counter_;
        }
        if (!mmc3_irq_counter_ && mmc3_irq_enabled_) irq_ = true;
    }

    void flash_write(std::uint16_t a, std::uint8_t v, CartridgeMemory& memory) {
        const auto command = static_cast<std::uint16_t>(a & 0x0fff);
        if (flash_state_ < flash_buffer_a_.size()) {
            flash_buffer_a_[flash_state_] = command;
            flash_buffer_v_[flash_state_] = v;
            ++flash_state_;
            const auto matches = [&](std::initializer_list<std::pair<std::uint16_t, std::uint8_t>> sequence) {
                std::size_t i{};
                for (const auto& [address, value] : sequence) {
                    if (flash_buffer_a_[i] != address || flash_buffer_v_[i] != value) return false;
                    ++i;
                }
                return true;
            };
            const auto flash_offset = [&](std::uint16_t address) {
                return bank_index(prg_bank(address) - save_flash_first_bank, 0x2000, address) % save_flash_size;
            };
            if (flash_state_ == 1 && matches({{0x0aaa, 0x98}})) {
                cfi_mode_ = 1;
                flash_state_ = 0;
            } else if (flash_state_ == 6 && flash_buffer_v_[5] == 0x30 &&
                       matches({{0x0aaa, 0xaa}, {0x0555, 0x55}, {0x0aaa, 0x80}, {0x0aaa, 0xaa}, {0x0555, 0x55}})) {
                const auto sector = flash_offset(a) / flash_sector_size * flash_sector_size;
                for (auto i = sector; i < sector + flash_sector_size; ++i)
                    memory.write({MemoryRegion::PrgFlash, i, MemoryAccess::Write}, 0xff);
                flash_state_ = 0;
            } else if (flash_state_ == 4 && matches({{0x0aaa, 0xaa}, {0x0555, 0x55}, {0x0aaa, 0xa0}})) {
                const auto offset = flash_offset(a);
                memory.write({MemoryRegion::PrgFlash, offset, MemoryAccess::Write},
                             memory.bytes(MemoryRegion::PrgFlash)[offset] & v);
                flash_state_ = 0;
            }
        }
        if (command != 0x0aaa && command != 0x0555) flash_state_ = 0;
        if (v == 0xf0) flash_state_ = cfi_mode_ = 0;
    }

    const bool save_flash_;
    std::uint8_t sram_enabled_{};
    std::uint8_t sram_page_{};
    std::uint8_t can_write_chr_{};
    std::uint8_t map_rom_on_6000_{};
    std::uint8_t flags_{};
    std::uint8_t mapper_{};
    std::uint8_t can_write_flash_{};
    std::uint8_t mirroring_{};
    std::uint8_t four_screen_{};
    std::uint8_t lockout_{};
    std::uint32_t prg_base_{};
    std::uint32_t prg_mask_{};
    std::uint8_t prg_mode_{};
    std::uint8_t prg_bank_6000_{};
    std::uint8_t prg_bank_a_{};
    std::uint8_t prg_bank_b_{};
    std::uint8_t prg_bank_c_{};
    std::uint8_t prg_bank_d_{};
    std::uint32_t chr_mask_{};
    std::uint8_t chr_mode_{};
    std::uint16_t chr_bank_a_{};
    std::uint16_t chr_bank_b_{};
    std::uint16_t chr_bank_c_{};
    std::uint16_t chr_bank_d_{};
    std::uint16_t chr_bank_e_{};
    std::uint16_t chr_bank_f_{};
    std::uint16_t chr_bank_g_{};
    std::uint16_t chr_bank_h_{};
    std::uint8_t ppu_latch0_{};
    std::uint8_t ppu_latch1_{};
    std::uint64_t lreset_{};
    std::uint8_t mmc1_load_register_{};
    std::uint8_t mmc3_internal_{};
    std::uint8_t mapper69_internal_{};
    std::uint8_t mapper112_internal_{};
    std::uint8_t mapper_163_latch_{};
    std::uint8_t mapper163_r0_{};
    std::uint8_t mapper163_r1_{};
    std::uint8_t mapper163_r2_{};
    std::uint8_t mapper163_r3_{};
    std::uint8_t mapper163_r4_{};
    std::uint8_t mapper163_r5_{};
    std::uint8_t mul1_{};
    std::uint8_t mul2_{};
    std::uint8_t mmc3_irq_enabled_{};
    std::uint8_t mmc3_irq_latch_{};
    std::uint8_t mmc3_irq_counter_{};
    std::uint8_t mmc3_irq_reload_{};
    std::uint8_t mmc5_irq_enabled_{};
    std::uint8_t mmc5_irq_line_{};
    std::uint8_t mmc5_irq_out_{};
    std::uint16_t mapper18_irq_value_{};
    std::uint8_t mapper18_irq_control_{};
    std::uint16_t mapper18_irq_latch_{};
    std::uint8_t mapper65_irq_enabled_{};
    std::uint16_t mapper65_irq_value_{};
    std::uint16_t mapper65_irq_latch_{};
    std::uint8_t mapper69_irq_enabled_{};
    std::uint8_t mapper69_counter_enabled_{};
    std::uint16_t mapper69_irq_value_{};
    std::uint8_t vrc4_irq_value_{};
    std::uint8_t vrc4_irq_control_{};
    std::uint8_t vrc4_irq_latch_{};
    std::uint8_t vrc4_irq_prescaler_{};
    std::uint8_t vrc4_irq_prescaler_counter_{};
    std::uint16_t vrc3_irq_value_{};
    std::uint8_t vrc3_irq_control_{};
    std::uint16_t vrc3_irq_latch_{};
    std::uint8_t mapper42_irq_enabled_{};
    std::uint16_t mapper42_irq_value_{};
    std::uint8_t mapper83_irq_enabled_latch_{};
    std::uint8_t mapper83_irq_enabled_{};
    std::uint16_t mapper83_irq_counter_{};
    std::uint8_t mapper90_xor_{};
    std::uint8_t mapper67_irq_enabled_{};
    std::uint8_t mapper67_irq_latch_{};
    std::uint16_t mapper67_irq_counter_{};
    std::uint8_t flash_state_{};
    std::array<std::uint16_t, 10> flash_buffer_a_{};
    std::array<std::uint8_t, 10> flash_buffer_v_{};
    std::uint8_t cfi_mode_{};
    bool a12_{}, irq_{};
    bool new_screen_{}, new_screen_clear_{};
    std::uint8_t a12_low_m2_{}, ppu_idle_m2_{}, ppu_nt_read_count_{}, ppu_scanline_{};
};

}

std::span<const MapperRegistration> coolgirl_registrations() {
    static constexpr MapperRegistration entries[]{{{342, 0}, "COOLGIRL", make_mapper<Coolgirl>}};
    return entries;
}

}
