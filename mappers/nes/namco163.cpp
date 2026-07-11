#include "nes/board.hpp"
#include "nes/mapper_registry.hpp"
#include "nes/state_archive.hpp"

#include <cmath>

namespace nespole::nes {
namespace {

constexpr auto chip_ram = MemoryRegion::Board;
constexpr std::uint16_t irq_limit = 0x7fff;
constexpr int dac_min = -8 * 15, dac_max = 7 * 15;
constexpr unsigned slot_cycles = 15;
constexpr float mix_limit = 4.f;

struct LowPassCoefficients { float band_feedback, coupling, low_feedback; };

constexpr LowPassCoefficients low_pass(float damping) {
    constexpr float g = 0.02809223f; // tan(pi * 16000 / 1789773), at the NTSC CPU rate.
    const float a = 1.f / (1.f + g * (g + damping));
    return {a, g * a, g * g * a};
}

// Three state-variable sections form a 16 kHz Butterworth low-pass before resampling.
constexpr std::array dac_low_pass{low_pass(1.93185165f), low_pass(1.41421356f), low_pass(0.51763809f)};

ExpansionAudioLevel audio_level(unsigned submapper) {
    switch (submapper) {
    case 1: case 2: return {};
    case 4: return expansion_audio::namco163(16.5f);
    case 5: return expansion_audio::namco163(18.75f);
    default: return expansion_audio::namco163(12.f);
    }
}

class Namco163 final : public CloneableMapper<Namco163> {
public:
    explicit Namco163(const RomHeader& header)
        : CloneableMapper(header), battery_(header.battery || submapper_ == 1),
          chr_rom_(header.chr_rom_size), chr_ram_(header.chr_ram_size), chr_nvram_(header.chr_nvram_size),
          level_(audio_level(submapper_)) {}

    bool accepts_memory_layout(const RomHeader& header) const override {
        return Mapper::accepts_memory_layout(header) && header.prg_rom_size <= 0x80000 &&
               chr_rom_ <= 0x40000 && (!chr_rom_ || chr_ram_ + chr_nvram_ <= 0x8000) &&
               (submapper_ != 1 || !(header.prg_ram_size || header.prg_nvram_size));
    }

    bool legacy_work_ram() const override { return true; }

    void configure_memory(CartridgeMemory& memory) const override {
        memory.add_board_region(chip_ram, 0x80, battery_);
    }

    void power(CartridgeMemory& memory) override {
        prg_banks_ = {};
        ppu_banks_ = {};
        for (unsigned page = 0; page < 4; ++page)
            ppu_banks_[8 + page] = 0xe0 | ((nametable_index(initial_mirror_, page * 0x400) >> 10) & 1);
        ram_latch_ = ram_address_ = 0;
        irq_counter_ = 0;
        irq_enabled_ = irq_ = false;
        sound_halted_ = false;
        slot_timer_ = channel_ = 0;
        dac_ = 0;
        filter_ = {};
        mix_cycles_ = 0;
        mix_sum_ = 0;
        if (!battery_) {
            for (std::size_t address = 0; address < 0x80; ++address)
                memory.write({chip_ram, address, MemoryAccess::Write}, 0);
        }
    }

    std::size_t prg_index(std::uint16_t address) const override {
        const auto slot = (address - 0x8000) >> 13;
        return bank_index(slot == 3 ? prg_size_ / 0x2000 - 1 : prg_banks_[slot] & 0x3f, 0x2000, address);
    }

    MemoryMapping cpu_mapping(std::uint16_t address, const CartridgeMemory& memory,
                              MemoryOperation operation) const override {
        if ((address & 0xf800) == 0x4800) return {chip_ram, ram_address_, MemoryAccess::ReadWrite};
        auto mapping = Mapper::cpu_mapping(address, memory, operation);
        if (address >= 0x6000 && address < 0x8000 &&
            ((ram_latch_ & 0xf0) != 0x40 || (ram_latch_ & (1 << ((address >> 11) & 3)))))
            mapping.access = MemoryAccess::Read;
        return mapping;
    }

    CpuBusValue cpu_peek(std::uint16_t address, CpuBusValue mapped) const override {
        switch (address & 0xf800) {
        case 0x5000: return {static_cast<std::uint8_t>(irq_counter_), 0xff};
        // Pin 22 is tied low on commercial boards, regardless of its direction in $E000.
        case 0x5800: return {static_cast<std::uint8_t>(irq_counter_ >> 8), 0xff};
        default: return mapped;
        }
    }

    CpuBusValue cpu_read(std::uint16_t address, CpuBusValue mapped) override {
        if ((address & 0xf800) == 0x4800) advance_ram_address();
        return cpu_peek(address, mapped);
    }

    void write_memory_register(std::uint16_t address, std::uint8_t value, std::uint64_t,
                               CartridgeMemory&) override {
        switch (address & 0xf800) {
        case 0x4800: advance_ram_address(); break;
        case 0x5000: irq_counter_ = (irq_counter_ & 0x7f00) | value; irq_ = false; break;
        case 0x5800:
            irq_counter_ = (irq_counter_ & 0x00ff) | ((value & 0x7f) << 8);
            irq_enabled_ = (value & 0x80) != 0;
            irq_ = false;
            break;
        case 0xe000:
            prg_banks_[0] = value;
            sound_halted_ = (value & 0x40) != 0;
            if (sound_halted_) dac_ = 0;
            break;
        case 0xe800: prg_banks_[1] = value; break;
        case 0xf000: prg_banks_[2] = value; break;
        case 0xf800:
            ram_latch_ = value;
            ram_address_ = value & 0x7f;
            break;
        default:
            if (address >= 0x8000) ppu_banks_[(address - 0x8000) >> 11] = value;
            break;
        }
    }

    MemoryMapping chr_mapping(std::uint16_t address, const CartridgeMemory&, MemoryOperation) const override {
        return ppu_mapping(address);
    }

    MemoryMapping nametable_mapping(std::uint16_t address, MemoryOperation) const override {
        return ppu_mapping(0x2000 | (address & 0x0fff));
    }

    void clock_m2(std::uint64_t, CartridgeMemory& memory) override {
        if (irq_enabled_ && irq_counter_ < irq_limit && ++irq_counter_ == irq_limit) irq_ = true;
        if (!sound_halted_ && ++slot_timer_ == slot_cycles) {
            slot_timer_ = 0;
            clock_channel(memory);
        }
        if (level_.gain != 0.f) {
            mix_sum_ += filter_dac();
            ++mix_cycles_;
        }
    }

    bool irq() const override { return irq_; }
    float audio() const override { return level_.apply(static_cast<float>(dac_) / (dac_max - dac_min)); }

    float sample_audio() override {
        if (!mix_cycles_) return audio();
        const auto out = level_.apply(mix_sum_ / static_cast<float>(mix_cycles_));
        mix_cycles_ = 0;
        mix_sum_ = 0;
        // Discard inaudible tails before they decay into subnormal floats.
        for (auto& section : filter_)
            for (auto& value : section)
                if (std::abs(value) < 1e-12f) value = 0.f;
        return out;
    }

private:
    float filter_dac() {
        float input = static_cast<float>(dac_) / (dac_max - dac_min);
        for (std::size_t i = 0; i < dac_low_pass.size(); ++i) {
            const auto [a, b, c] = dac_low_pass[i];
            auto& [band_state, low_state] = filter_[i];
            const auto delta = input - low_state;
            const auto band = a * band_state + b * delta;
            const auto low = low_state + b * band_state + c * delta;
            band_state = 2.f * band - band_state;
            low_state = 2.f * low - low_state;
            input = low;
        }
        return input;
    }

    void advance_ram_address() {
        if ((ram_latch_ & 0x80) && ram_address_ < 0x7f) ++ram_address_;
    }

    MemoryMapping ppu_mapping(std::uint16_t address) const {
        const auto bank = ppu_banks_[address >> 10];
        const auto force_chr = address < 0x2000 && (prg_banks_[1] & (address < 0x1000 ? 0x40 : 0x80));
        const auto special_bank = bank >= 0xe0 && !force_chr;
        const auto offset = bank_index(bank, 0x400, address);
        if (special_bank && !(chr_rom_ && (chr_ram_ || chr_nvram_)))
            return {MemoryRegion::Ciram, offset & 0x7ff, MemoryAccess::ReadWrite};
        if (chr_rom_ && !special_bank)
            return {MemoryRegion::ChrRom, offset % chr_rom_, MemoryAccess::Read};

        if (!chr_ram_ && !chr_nvram_)
            return {MemoryRegion::ChrRam, offset % chr_ram_size_, MemoryAccess::ReadWrite};
        const auto index = (special_bank ? offset - 0xe0 * 0x400 : offset) % (chr_ram_ + chr_nvram_);
        if (index < chr_ram_) return {MemoryRegion::ChrRam, index, MemoryAccess::ReadWrite};
        return {MemoryRegion::ChrNvram, index - chr_ram_, MemoryAccess::ReadWrite};
    }

    void clock_channel(CartridgeMemory& memory) {
        const auto ram = memory.bytes(chip_ram);
        const auto last_channel = (ram[0x7f] >> 4) & 7;
        if (channel_ > last_channel) channel_ = 0;
        const auto base = 0x78u - channel_ * 8u;
        const auto frequency = ram[base] | (ram[base + 2] << 8) | ((ram[base + 4] & 3) << 16);
        const auto length = 256 - (ram[base + 4] & 0xfc);
        auto phase = ram[base + 1] | (ram[base + 3] << 8) | (ram[base + 5] << 16);
        phase = (phase + frequency) % (length << 16);
        const auto sample_index = ((phase >> 16) + ram[base + 6]) & 0xff;
        const auto sample = (ram[sample_index >> 1] >> ((sample_index & 1) * 4)) & 15;
        dac_ = static_cast<std::int16_t>((sample - 8) * (ram[base + 7] & 15));
        for (unsigned byte = 0; byte < 3; ++byte)
            memory.write({chip_ram, base + 1 + byte * 2, MemoryAccess::Write}, phase >> (byte * 8));
        channel_ = channel_ == last_channel ? 0 : channel_ + 1;
    }

    void sync_state(StateArchive& state) override {
        state.fields(prg_banks_, ppu_banks_, ram_latch_, ram_address_, irq_counter_, irq_enabled_, irq_,
                     sound_halted_, slot_timer_, channel_, dac_, filter_, mix_sum_, mix_cycles_);
        state.valid &= ram_address_ < 0x80 && irq_counter_ <= irq_limit &&
                       (!irq_ || (irq_enabled_ && irq_counter_ == irq_limit)) &&
                       slot_timer_ < slot_cycles && channel_ < 8 && dac_ >= dac_min && dac_ <= dac_max &&
                       std::abs(mix_sum_) <= mix_limit * static_cast<float>(mix_cycles_);
        for (const auto& section : filter_)
            for (const auto value : section) state.valid &= std::abs(value) <= mix_limit;
    }

    bool battery_;
    std::size_t chr_rom_, chr_ram_, chr_nvram_;
    ExpansionAudioLevel level_;
    std::array<std::uint8_t, 3> prg_banks_{};
    std::array<std::uint8_t, 12> ppu_banks_{};
    std::uint8_t ram_latch_{}, ram_address_{}, slot_timer_{}, channel_{};
    std::uint16_t irq_counter_{};
    bool irq_enabled_{}, irq_{}, sound_halted_{};
    std::int16_t dac_{};
    std::array<std::array<float, 2>, dac_low_pass.size()> filter_{};
    float mix_sum_{};
    std::uint32_t mix_cycles_{};
};

}

std::span<const MapperRegistration> namco163_registrations() {
    static constexpr MapperRegistration entries[]{
        {{19, 0}, "Namco 129/163", make_mapper<Namco163>},
        {{19, 1}, "Namco 129/163", make_mapper<Namco163>},
        {{19, 2}, "Namco 129/163", make_mapper<Namco163>},
        {{19, 3}, "Namco 163", make_mapper<Namco163>},
        {{19, 4}, "Namco 163", make_mapper<Namco163>},
        {{19, 5}, "Namco 163", make_mapper<Namco163>},
        {{532, 0}, "CHINA_ER_SAN2", make_mapper<Namco163>},
    };
    return entries;
}

}
