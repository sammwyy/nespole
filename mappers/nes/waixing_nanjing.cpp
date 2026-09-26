#include "nes/board.hpp"
#include "nes/lpc_speech.hpp"
#include "nes/mapper_registry.hpp"
#include "nes/microwire_eeprom.hpp"
#include "nes/pattern_latch.hpp"
#include "nes/state_archive.hpp"
#include "nes/waixing_peripherals.hpp"

namespace nespole::nes {
namespace {

class Fs304Fc001 final : public CloneableMapper<Fs304Fc001> {
public:
    explicit Fs304Fc001(const RomHeader& header) : CloneableMapper(header), fc001_(header.mapper == 163) {}

    void power() override { reset(); }
    void reset() override {
        regs_ = {};
        latch_ = {};
    }
    bool legacy_work_ram() const override { return true; }
    bool accepts_memory_layout(const RomHeader& header) const override {
        return header.prg_rom_size >= 0x8000 && header.prg_rom_size % 0x8000 == 0 && !header.chr_rom_size;
    }

    std::size_t prg_index(std::uint16_t a) const override {
        unsigned bank = (fc001_ && prg_size_ == 0x100000 ? unsigned((regs_[2] & 3) != 0) : regs_[2] & 3) << 4;
        if (fc001_) bank |= (regs_[0] & 15) | (regs_[3] & 4 ? 0 : 3);
        else {
            bank |= (regs_[0] & 12) | (regs_[3] & 4 ? regs_[0] & 2 : 2);
            bank |= (regs_[3] & 1) ? (regs_[3] & 4 ? regs_[0] & 1 : 1) : (regs_[1] >> 1) & 1;
        }
        return bank_index(bank, 0x8000, a);
    }

    CpuBusValue cpu_peek(std::uint16_t a, CpuBusValue mapped) const override {
        if (fc001_ && (a & 0xf300) == 0x5100) return {std::uint8_t(~regs_[1] & 4), 4};
        if (!fc001_ && a >= 0x5000 && a < 0x5800) return {0, 0xff};
        return mapped;
    }

    void write_memory_register(std::uint16_t a, std::uint8_t v, std::uint64_t, CartridgeMemory&) override {
        if (a < 0x5000 || a >= 0x5400) return;
        const auto reg = (a >> 8) & 3;
        if (fc001_ && (regs_[3] & 1) && (reg < 2 || (reg == 2 && prg_size_ != 0x100000)))
            v = (v & ~3) | ((v >> 1) & 1) | ((v << 1) & 2);
        if (fc001_ && reg == 1 && (a & 1)) {
            if (regs_[1] & 1) regs_[1] ^= 4;
        } else regs_[reg] = v;
    }

    void ppu_bus(const PpuBusEvent& event) override { latch_.observe(event.address); }

    std::optional<MemoryMapping> ppu_read_mapping(const PpuBusEvent& event,
                                                 const CartridgeMemory& memory) override {
        if (event.address >= 0x2000 || !(regs_[0] & 0x80)) return std::nullopt;
        return chr_mapping(latch_.pattern(event.address, false), memory, MemoryOperation::Read);
    }

private:
    void sync_state(StateArchive& state) override {
        state.field(regs_);
        latch_.sync_state(state);
    }

    const bool fc001_;
    std::array<std::uint8_t, 4> regs_{};
    PatternLatch latch_;
};

class Pec9588 final : public CloneableMapper<Pec9588> {
public:
    explicit Pec9588(const RomHeader& header)
        : CloneableMapper(header), header_eeprom_(header.format == RomFormat::Nes2 && header.prg_nvram_size == 512),
          legacy_eeprom_(header.format != RomFormat::Nes2 && header.battery), trainer_(header.trainer),
          legacy_wram_size_(legacy_eeprom_ ? header.prg_nvram_size : 0) {}

    void configure_memory(CartridgeMemory& memory) const override {
        if (header_eeprom_) eeprom_.initialize(memory);
        if (legacy_eeprom_ && memory.add_board_region(MemoryRegion::Board, 512, true))
            legacy_chip_.initialize(memory);
        if (legacy_wram_size_) memory.add_board_region(legacy_wram, legacy_wram_size_, false);
        if (trainer_ && (legacy_wram_size_ || header_eeprom_)) {
            std::array<std::uint8_t, RomHeader::trainer_size> trainer{};
            for (std::size_t i = 0; i < trainer.size(); ++i) {
                const auto source = Mapper::cpu_mapping(0x7000 + i, memory, MemoryOperation::Write);
                trainer[i] = memory.read(source, 0);
                memory.write(source, 0);
            }
            for (std::size_t i = 0; i < trainer.size(); ++i)
                memory.write(cpu_mapping(0x7000 + i, memory, MemoryOperation::Write), trainer[i]);
        }
    }

    void power() override { reset(); }
    void reset() override {
        bank_low_ = bank_high_ = mirror_reg_ = 0;
        latch_ = {};
        pins_ = 0;
        eeprom_.reset();
        legacy_chip_.reset();
    }
    bool accepts_memory_layout(const RomHeader& header) const override {
        return header.prg_rom_size >= 0x4000 && header.prg_rom_size % 0x4000 == 0 && !header.chr_rom_size;
    }
    std::size_t legacy_work_ram_size(const RomHeader& header) const override { return header.prg_ram_size; }

    std::size_t prg_index(std::uint16_t a) const override {
        const auto outer = (bank_high_ & 3) << 5;
        const auto low = bank_low_ & 15;
        if (bank_low_ & 0x10) return bank_index((outer >> 1) | low, 0x8000, a);
        const auto fixed = bank_low_ & 0x40 ? 0x1c | ((low & 1) << 1) : 0x1f;
        return bank_index(outer | (a < 0xc000 ? low | ((bank_low_ >> 1) & 16) : fixed), 0x4000, a);
    }

    MemoryMapping cpu_mapping(std::uint16_t a, const CartridgeMemory& memory, MemoryOperation op) const override {
        if (a < 0x6000 || a >= 0x8000 || (!header_eeprom_ && !legacy_wram_size_))
            return Mapper::cpu_mapping(a, memory, op);
        const auto region = header_eeprom_ ? MemoryRegion::PrgRam : legacy_wram;
        const auto size = memory.bytes(region).size();
        if (size) return {region, (a - 0x6000) % size, MemoryAccess::ReadWrite};
        const auto fallback = Mapper::cpu_mapping(a, memory, op);
        return fallback.region == MemoryRegion::TrainerRam ? fallback : MemoryMapping{};
    }

    Mirror mirror() const override {
        return (bank_low_ & 0x10) && !(mirror_reg_ & 0x80) ? Mirror::Horizontal : Mirror::Vertical;
    }

    CpuBusValue cpu_peek(std::uint16_t a, CpuBusValue mapped) const override {
        if ((a & 0xff00) != 0x5500) return mapped;
        const bool low = (pins_ & 0x10) &&
            ((header_eeprom_ && eeprom_.drives_output() && !eeprom_.output()) ||
             (legacy_eeprom_ && legacy_chip_.drives_output() && !legacy_chip_.output()));
        return {std::uint8_t(low ? 4 : 0), 4};
    }

    void write_memory_register(std::uint16_t a, std::uint8_t v, std::uint64_t, CartridgeMemory& memory) override {
        switch (a >> 8) {
        case 0x50: bank_low_ = v; break;
        case 0x51: bank_high_ = v; break;
        case 0x52:
            if (header_eeprom_) eeprom_.write_pins(pins_ & 16, pins_ & 4, v & 16, v & 4, v & 1, memory);
            if (legacy_eeprom_) legacy_chip_.write_pins(pins_ & 16, pins_ & 4, v & 16, v & 4, v & 1, memory);
            pins_ = v & 0x14;
            break;
        case 0x53: mirror_reg_ = v; break;
        }
    }

    void ppu_bus(const PpuBusEvent& event) override { latch_.observe(event.address); }

    std::optional<MemoryMapping> ppu_read_mapping(const PpuBusEvent& event,
                                                 const CartridgeMemory& memory) override {
        if (event.address >= 0x2000 || !(bank_low_ & 0x80)) return std::nullopt;
        return chr_mapping(latch_.pattern(event.address, true), memory, MemoryOperation::Read);
    }

private:
    static constexpr auto legacy_wram = static_cast<MemoryRegion>(static_cast<unsigned>(MemoryRegion::Board) + 1);

    void sync_state(StateArchive& state) override {
        state.fields(bank_low_, bank_high_, mirror_reg_, pins_);
        state.valid &= !(pins_ & ~0x14);
        latch_.sync_state(state);
        if (header_eeprom_) eeprom_.sync_state(state);
        if (legacy_eeprom_) legacy_chip_.sync_state(state);
    }

    const bool header_eeprom_, legacy_eeprom_, trainer_;
    const std::size_t legacy_wram_size_;
    std::uint8_t bank_low_{}, bank_high_{}, mirror_reg_{}, pins_{};
    PatternLatch latch_;
    MicrowireEeprom<9, MemoryRegion::PrgNvram, 8> eeprom_;
    MicrowireEeprom<9, MemoryRegion::Board, 8> legacy_chip_;
};

class InfraredSensor final : public WaixingInfraredSensor {
public:
    void reset() { enabled_ = true; pending_ = false; }
    void set_input(bool signal) override {
        if (enabled_ && signal && !signal_) pending_ = true;
        signal_ = signal;
    }
    void enable(bool enabled) {
        enabled_ = enabled;
        if (!enabled_) pending_ = false;
    }
    void acknowledge() { pending_ = false; }
    bool signal() const { return signal_; }
    bool pending() const { return pending_; }

private:
    void sync_state(StateArchive& state) override { state.fields(signal_, enabled_, pending_); }

    bool signal_{}, enabled_{true}, pending_{};
};

class Fs305Jncota final : public CloneableMapper<Fs305Jncota> {
public:
    explicit Fs305Jncota(const RomHeader& header) : CloneableMapper(header), jncota_(header.mapper == 551) {}

    void power() override { reset(); }
    void reset() override {
        regs_ = {};
        ir_.reset();
        speech_ = {};
        read_pad_ = false;
    }
    bool legacy_work_ram() const override { return true; }
    bool accepts_memory_layout(const RomHeader& header) const override {
        return header.prg_rom_size >= 0x4000 && header.prg_rom_size % 0x4000 == 0 &&
               (jncota_ ? header.chr_rom_size && header.chr_rom_size % 0x2000 == 0 : !header.chr_rom_size);
    }

    std::size_t prg_index(std::uint16_t a) const override {
        auto inner = regs_[1] & 7;
        const bool upper = a >= 0xc000;
        switch ((regs_[0] >> 1) & 3) {
        case 0: inner = (inner & 6) | upper; break;
        case 1: if (upper) inner = 7; break;
        case 3: if (upper) inner |= 6; break;
        }
        return bank_index((regs_[2] << 3) | inner, 0x4000, a);
    }

    std::size_t chr_index(std::uint16_t a) const override { return bank_index(jncota_ ? regs_[3] : 0, 0x2000, a); }
    Mirror mirror() const override { return jncota_ ? initial_mirror_ : hv_mirror(regs_[0]); }

    MemoryMapping cpu_mapping(std::uint16_t a, const CartridgeMemory& memory, MemoryOperation op) const override {
        if (jncota_ || a < 0x6000 || a >= 0x8000) return Mapper::cpu_mapping(a, memory, op);
        constexpr std::array regions{MemoryRegion::PrgNvram, MemoryRegion::PrgRam, MemoryRegion::TrainerRam};
        std::size_t total{};
        for (auto region : regions) total += memory.bytes(region).size();
        if (!total) return {};
        auto index = bank_index(regs_[3], 0x2000, a) % total;
        for (auto region : regions) {
            const auto size = memory.bytes(region).size();
            if (index < size) return {region, index, MemoryAccess::ReadWrite};
            index -= size;
        }
        return {};
    }

    const Peripheral* peripheral(PeripheralKind kind) const override {
        return submapper_ == 1 && kind == PeripheralKind::Sensor ? &ir_ : nullptr;
    }
    unsigned dip_count() const override { return submapper_ == 3 ? 2 : 0; }
    bool irq() const override { return submapper_ == 1 && ir_.pending(); }
    float audio() const override { return submapper_ == 2 ? speech_.sample() : 0.f; }
    void clock_m2(std::uint64_t) override {
        if (submapper_ == 2) speech_.clock();
    }

    CpuBusValue cpu_peek(std::uint16_t a, CpuBusValue mapped) const override {
        if (a >= 0x5000 && a < 0x6000) {
            if (submapper_ == 1) return {std::uint8_t(ir_.signal()), 1};
            if (submapper_ == 2) return {std::uint8_t(speech_.ready() ? 0x40 : 0), 0x40};
        }
        if (submapper_ == 3 && read_pad_ && a >= 0x8000) {
            mapped.value = (mapped.value & 0xfc) | dip_value();
            mapped.mask |= 3;
        }
        return mapped;
    }

    CpuBusValue cpu_read(std::uint16_t a, CpuBusValue mapped) override {
        if (submapper_ == 1 && a >= 0x5000 && a < 0x6000) ir_.acknowledge();
        return cpu_peek(a, mapped);
    }

    bool cpu_write(std::uint16_t a, std::uint8_t v, std::uint64_t) override {
        if (a >= 0x4800 && a < 0x5000) {
            regs_[a & 3] = v;
            return true;
        }
        if (submapper_ == 2 && a >= 0x5000 && a < 0x6000) {
            speech_.write(v);
            return true;
        }
        if (a >= 0x6000 && a < 0x8000) {
            if (submapper_ == 1) {
                ir_.enable(v & 0x80);
                return true;
            }
            if (submapper_ == 3) {
                read_pad_ = v & 1;
                return true;
            }
        }
        return false;
    }

private:
    void sync_state(StateArchive& state) override {
        state.field(regs_);
        if (submapper_ == 2) speech_.sync_state(state);
        if (submapper_ == 3) state.field(read_pad_);
    }

    const bool jncota_;
    std::array<std::uint8_t, 4> regs_{};
    InfraredSensor ir_;
    LpcSpeech<224> speech_;
    bool read_pad_{};
};

}

std::span<const MapperRegistration> waixing_nanjing_registrations() {
    static constexpr MapperRegistration entries[]{
        {{162, 0}, "Waixing FS304", make_mapper<Fs304Fc001>},
        {{163, 0}, "Nanjing FC-001", make_mapper<Fs304Fc001>},
        {{164, 0}, "Dongda PEC-9588 / Yancheng cy2000-3", make_mapper<Pec9588>},
        {{178, 0}, "Waixing FS305 / Nanjing NJ0430", make_mapper<Fs305Jncota>},
        {{178, 1}, "Waixing FS305 (infrared)", make_mapper<Fs305Jncota>},
        {{178, 2}, "Waixing FS305 (LPC speech)", make_mapper<Fs305Jncota>},
        {{178, 3}, "Waixing FS305 (solder pads)", make_mapper<Fs305Jncota>},
        {{551, 0}, "Jncota KT (CHR-ROM)", make_mapper<Fs305Jncota>},
    };
    return entries;
}

}
