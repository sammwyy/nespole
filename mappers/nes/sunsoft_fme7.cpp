#include "nes/board.hpp"
#include "nes/mapper_registry.hpp"
#include "nes/state_archive.hpp"

namespace nespole::nes {
namespace {

// Nominal per-channel gain in native pulse units; the board amplifier is modeled as linear.
constexpr ExpansionAudioLevel sunsoft_5b_level{2.f, false};
constexpr auto volume = [] {
    std::array<float, 32> levels{};
    levels.back() = 1.f;
    for (unsigned i = 31; i > 2; --i) levels[i - 1] = levels[i] * 0.84139514f; // -1.5 dB/step
    return levels;
}();

class Sunsoft5b {
public:
    void select(std::uint8_t value) { selected_ = value; }

    void write(std::uint8_t value) {
        if (selected_ >= registers_.size()) return;
        registers_[selected_] = value;
        if (selected_ == 13) {
            envelope_divider_ = envelope_count_ = envelope_step_ = 0;
            envelope_rising_ = (value & 4) != 0;
            envelope_holding_ = false;
        }
    }

    void clock() {
        divider_ = (divider_ + 1) & 31;
        if (!(divider_ & 15)) {
            for (unsigned channel = 0; channel < tone_count_.size(); ++channel) {
                const auto period = registers_[channel * 2] | ((registers_[channel * 2 + 1] & 15) << 8);
                if (++tone_count_[channel] >= period) {
                    tone_count_[channel] = 0;
                    tone_high_[channel] = !tone_high_[channel];
                }
            }
        }
        if (!divider_ && ++noise_count_ >= (registers_[6] & 31)) {
            noise_count_ = 0;
            const auto feedback = ((noise_shift_ >> 16) ^ (noise_shift_ >> 13)) & 1;
            noise_shift_ = ((noise_shift_ << 1) | feedback) & 0x1ffff;
        }
        if (!envelope_holding_ && ++envelope_divider_ == 16) {
            envelope_divider_ = 0;
            const auto period = registers_[11] | (registers_[12] << 8);
            if (++envelope_count_ >= period) {
                envelope_count_ = 0;
                step_envelope();
            }
        }
    }

    float output() const {
        const auto mixer = registers_[7];
        const bool noise_high = (noise_shift_ >> 16) != 0;
        const unsigned envelope_level = envelope_rising_ ? envelope_step_ : 31 - envelope_step_;
        float signal = 0.f;
        for (unsigned channel = 0; channel < tone_high_.size(); ++channel) {
            if (!(tone_high_[channel] || (mixer & (1 << channel))) ||
                !(noise_high || (mixer & (8 << channel)))) continue;
            const auto control = registers_[8 + channel];
            const unsigned level = (control & 16) ? envelope_level : (control & 15) * 2 + 1;
            signal += volume[level];
        }
        return sunsoft_5b_level.apply(signal);
    }

    void sync_state(StateArchive& state) {
        state.fields(selected_, registers_, divider_, tone_count_, tone_high_, noise_count_, noise_shift_,
                     envelope_divider_, envelope_count_, envelope_step_, envelope_rising_, envelope_holding_);
        state.valid &= divider_ < 32 && noise_count_ < 31 && noise_shift_ && noise_shift_ <= 0x1ffff &&
                       envelope_divider_ < 16 && envelope_count_ < 0xffff && envelope_step_ < 32;
        for (auto count : tone_count_) state.valid &= count < 0xfff;
    }

private:
    void step_envelope() {
        if (envelope_step_ != 31) {
            ++envelope_step_;
            return;
        }
        const auto shape = registers_[13];
        if (!(shape & 8)) {
            envelope_rising_ = false;
            envelope_holding_ = true;
        } else {
            if (shape & 2) envelope_rising_ = !envelope_rising_;
            if (shape & 1) envelope_holding_ = true;
            else envelope_step_ = 0;
        }
    }

    std::array<std::uint8_t, 16> registers_{};
    std::array<std::uint16_t, 3> tone_count_{};
    std::array<bool, 3> tone_high_{};
    std::uint32_t noise_shift_{1};
    std::uint16_t envelope_count_{};
    std::uint8_t selected_{}, divider_{}, noise_count_{}, envelope_divider_{}, envelope_step_{};
    bool envelope_rising_{}, envelope_holding_{};
};

class SunsoftFme7 final : public CloneableMapper<SunsoftFme7> {
public:
    explicit SunsoftFme7(const RomHeader& header)
        : CloneableMapper(header),
          // Mapper 69 has no variant flag. Allow 5B software unless the PRG
          // layout needs an address pin the 5B repurposes for audio.
          has_psg_(header.prg_rom_size <= 0x40000 &&
                   header.prg_ram_size + header.prg_nvram_size <= 0x40000) {}

    void power() override {
        command_ = prg_window_ = irq_control_ = 0;
        irq_counter_ = 0;
        irq_pending_ = false;
        prg_banks_.fill(0);
        chr_banks_.fill(0);
        mirroring_ = initial_mirror_ == Mirror::Horizontal ? 1 : 0;
        psg_ = {};
    }

    bool accepts_memory_layout(const RomHeader& header) const override {
        return Mapper::accepts_memory_layout(header) && header.prg_rom_size <= 0x80000 &&
               header.chr_rom_size <= 0x40000 && header.prg_ram_size + header.prg_nvram_size <= 0x80000;
    }

    bool legacy_work_ram() const override { return true; }

    std::size_t prg_index(std::uint16_t address) const override {
        const unsigned slot = (address - 0x8000) / 0x2000;
        return bank_index(slot < 3 ? prg_banks_[slot] : prg_size_ / 0x2000 - 1, 0x2000, address);
    }

    std::size_t chr_index(std::uint16_t address) const override {
        return bank_index(chr_banks_[(address >> 10) & 7], 0x400, address);
    }

    MemoryMapping cpu_mapping(std::uint16_t address, const CartridgeMemory& memory,
                              MemoryOperation operation) const override {
        if (address >= 0x8000) return Mapper::cpu_mapping(address, memory, operation);
        if (address < 0x6000) return {};
        auto offset = bank_index(prg_window_ & 0x3f, 0x2000, address);
        if (!(prg_window_ & 0x40)) return {MemoryRegion::PrgRom, offset % prg_size_, MemoryAccess::Read};

        constexpr std::array regions{MemoryRegion::PrgNvram, MemoryRegion::PrgRam, MemoryRegion::TrainerRam};
        const auto total = memory.bytes(regions[0]).size() + memory.bytes(regions[1]).size() +
                           memory.bytes(regions[2]).size();
        if (!total) return {};
        offset %= total;
        for (auto region : regions) {
            const auto size = memory.bytes(region).size();
            if (offset < size) {
                // 6116, 62256 and 512 KiB SRAMs lack the 6264's active-high CE.
                const bool no_enable_pin = size == 0x800 || size == 0x8000 || size == 0x80000;
                if ((prg_window_ & 0x80) || no_enable_pin) return {region, offset, MemoryAccess::ReadWrite};
                return {};
            }
            offset -= size;
        }
        return {};
    }

    Mirror mirror() const override {
        constexpr std::array modes{Mirror::Vertical, Mirror::Horizontal, Mirror::Lower, Mirror::Upper};
        return modes[mirroring_];
    }

    void write_prg(std::uint16_t address, std::uint8_t value, std::uint64_t) override {
        switch (address & 0xe000) {
        case 0x8000: command_ = value & 15; break;
        case 0xa000: parameter(value); break;
        case 0xc000: if (has_psg_) psg_.select(value); break;
        case 0xe000: if (has_psg_) psg_.write(value); break;
        }
    }

    void clock_m2(std::uint64_t) override {
        if ((irq_control_ & 0x80) && --irq_counter_ == 0xffff && (irq_control_ & 1)) irq_pending_ = true;
        if (has_psg_) psg_.clock();
    }

    bool irq() const override { return irq_pending_; }
    float audio() const override { return has_psg_ ? psg_.output() : 0.f; }

private:
    void parameter(std::uint8_t value) {
        if (command_ < 8) chr_banks_[command_] = value;
        else if (command_ == 8) prg_window_ = value;
        else if (command_ <= 11) prg_banks_[command_ - 9] = value & 0x3f;
        else if (command_ == 12) mirroring_ = value & 3;
        else if (command_ == 13) {
            irq_control_ = value & 0x81;
            irq_pending_ = false;
        } else if (command_ == 14) irq_counter_ = (irq_counter_ & 0xff00) | value;
        else irq_counter_ = (irq_counter_ & 0xff) | (value << 8);
    }

    void sync_state(StateArchive& state) override {
        state.fields(command_, prg_window_, prg_banks_, chr_banks_, mirroring_, irq_control_, irq_counter_, irq_pending_);
        state.valid &= command_ < 16 && mirroring_ < 4 && !(irq_control_ & 0x7e) &&
                       (!irq_pending_ || irq_control_ == 0x81);
        for (auto bank : prg_banks_) state.valid &= bank < 64;
        if (has_psg_) psg_.sync_state(state);
    }

    const bool has_psg_;
    Sunsoft5b psg_;
    std::array<std::uint8_t, 3> prg_banks_{};
    std::array<std::uint8_t, 8> chr_banks_{};
    std::uint16_t irq_counter_{};
    std::uint8_t command_{}, prg_window_{}, mirroring_{}, irq_control_{};
    bool irq_pending_{};
};

}

std::span<const MapperRegistration> sunsoft_fme7_registrations() {
    static constexpr MapperRegistration entries[]{
        {{69, 0}, "Sunsoft FME-7 / 5B", make_mapper<SunsoftFme7>},
    };
    return entries;
}

}
