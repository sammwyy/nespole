#include "nes/board.hpp"
#include "nes/mapper_registry.hpp"
#include "nes/mmc1.hpp"
#include "nes/onebus.hpp"
#include "nes/state_archive.hpp"

namespace nespole::nes {
namespace {

constexpr auto video_ram = MemoryRegion::Board;
constexpr std::size_t a23 = 1 << 23, a24 = 1 << 24, a25 = 1 << 25;

class OneBusBoard : public Mapper {
public:
    explicit OneBusBoard(const RomHeader& header, unsigned wiring)
        : OneBusBoard(header, wiring, OneBus::Profile::Vt02Vt03) {}

    void power() override { reset(); }
    void reset() override { soc_.reset(); }
    bool extended_ppu_register(std::uint16_t address) const override {
        return OneBus::extended_ppu_register(address);
    }
    void write_extended_ppu(std::uint16_t address, std::uint8_t value) override {
        soc_.write(address, value);
    }
    void write_prg(std::uint16_t address, std::uint8_t value, std::uint64_t) override {
        soc_.write(address, value);
    }
    bool cpu_write(std::uint16_t address, std::uint8_t value, std::uint64_t) override {
        return address >= 0x4000 && address < 0x8000 && soc_.write(address, value);
    }
    void clock_m2(std::uint64_t) override { soc_.clock_m2(); }
    void ppu_bus(const PpuBusEvent& event) override { soc_.ppu_bus(event); }
    void ppu_hsync(bool rendering) override { soc_.hsync(rendering); }
    bool irq() const override { return soc_.irq(); }
    Mirror mirror() const override { return soc_.horizontal() ? Mirror::Horizontal : Mirror::Vertical; }
    std::uint8_t decode_opcode(std::uint8_t value) const override { return soc_.opcode(value); }
    std::uint8_t video_dma_control() const override { return soc_.dma_control(); }
    std::size_t prg_index(std::uint16_t address) const override {
        return rom_address(soc_.prg_address(address));
    }
    std::size_t chr_index(std::uint16_t address) const override {
        return rom_address(soc_.chr_address(address));
    }
    MemoryMapping chr_mapping(std::uint16_t address, const CartridgeMemory& memory,
                              MemoryOperation operation) const override {
        if (chr_ram_selected()) return {video_ram, std::size_t(address & 0x1fff), MemoryAccess::ReadWrite};
        if (split_) return Mapper::chr_mapping(address, memory, operation);
        return {MemoryRegion::PrgRom, chr_index(address) % prg_size_, MemoryAccess::Read};
    }
    std::string_view misc_rom_layout_error(unsigned count, std::size_t) const override {
        return count ? "OneBus embedded ROM requires a VT369 core" : std::string_view{};
    }

protected:
    OneBusBoard(const RomHeader& header, unsigned wiring, OneBus::Profile profile)
        : Mapper(header), soc_(wiring, profile), split_(header.chr_rom_size != 0) {}

    void sync_state(StateArchive& state) override { soc_.sync_state(state); }
    virtual std::size_t rom_address(std::size_t address) const { return address; }
    virtual bool chr_ram_selected() const { return false; }
    OneBus soc_;

private:
    bool split_;
};

class OneBus256 final : public CloneableMapper<OneBus256, OneBusBoard> {
public:
    explicit OneBus256(const RomHeader& header) : CloneableMapper(header, header.submapper) {}
};

class Vt3xBoard : public OneBusBoard {
public:
    using OneBusBoard::power;

    void configure_memory(CartridgeMemory& memory) const override {
        memory.add_board_region(extra_cpu_ram, 2048, false);
    }
    void power(CartridgeMemory& memory) override {
        power();
        const auto size = memory.bytes(extra_cpu_ram).size();
        for (std::size_t i = 0; i < size; ++i)
            memory.write({extra_cpu_ram, i, MemoryAccess::Write}, 0);
    }
    bool overrides_cpu_ram_mirrors(std::uint16_t address) const override {
        return vt369_ || (address & 0x0800);
    }
    MemoryMapping cpu_mapping(std::uint16_t address, const CartridgeMemory& memory,
                              MemoryOperation operation) const override {
        if (address >= 0x0800 && address < 0x2000 && overrides_cpu_ram_mirrors(address))
            return address >= 0x1000 && vt369_ ? MemoryMapping{} :
                   MemoryMapping{extra_cpu_ram, std::size_t(address & 0x7ff), MemoryAccess::ReadWrite};
        return OneBusBoard::cpu_mapping(address, memory, operation);
    }

protected:
    Vt3xBoard(const RomHeader& header, OneBus::Profile profile, unsigned wiring = 0)
        : OneBusBoard(header, wiring, profile), vt369_(profile == OneBus::Profile::Vt369) {}

private:
    static constexpr auto extra_cpu_ram = static_cast<MemoryRegion>(0x101);
    bool vt369_;
};

class Vt32Mmc1 final : public Mmc1 {
public:
    using Mmc1::Mmc1;
    using Mmc1::sync_state;

    unsigned bank(std::uint16_t address) const {
        const unsigned selected = banks_[2] & 15;
        const auto bank = prg_bank(address, selected, 15);
        return (banks_[2] & 16) ? (bank & 7) | (selected & 8) : bank;
    }
    Mirror mirror() const override {
        return std::array{Mirror::Lower, Mirror::Upper, Mirror::Vertical, Mirror::Horizontal}[control_ & 3];
    }
};

class OneBus296 final : public CloneableMapper<OneBus296, Vt3xBoard> {
public:
    explicit OneBus296(const RomHeader& header)
        : CloneableMapper(header, OneBus::Profile::Vt32), mmc1_(header) {}

    void power() override {
        Vt3xBoard::power();
        mmc1_.power();
        latch_ = 0;
    }
    void configure_memory(CartridgeMemory& memory) const override {
        Vt3xBoard::configure_memory(memory);
        memory.add_board_region(video_ram, 8192, false);
    }
    void write_prg(std::uint16_t address, std::uint8_t value, std::uint64_t cycle) override {
        switch (mode()) {
        case 0: Vt3xBoard::write_prg(address, value, cycle); break;
        case 1: mmc1_.write_prg(address, value, cycle); break;
        case 2: case 3: latch_ = value; break;
        }
    }
    std::size_t prg_index(std::uint16_t address) const override {
        if (mode() != 1 && mode() != 2) return Vt3xBoard::prg_index(address);
        const unsigned bank = mode() == 1 ? mmc1_.bank(address) : address < 0xc000 ? latch_ : 0xff;
        return soc_.prg_address(address, bank * 2 + ((address >> 13) & 1));
    }
    std::size_t chr_index(std::uint16_t address) const override {
        const auto inner = soc_.chr_inner_address(address);
        if (mode() == 1) return soc_.chr_address(address, mmc1_.chr_index(inner) >> 10);
        if (mode() == 3) return soc_.chr_address(address, std::uint8_t(latch_ * 8 + (inner >> 10)));
        return Vt3xBoard::chr_index(address);
    }
    Mirror mirror() const override { return mode() == 1 ? mmc1_.mirror() : Vt3xBoard::mirror(); }
    void cpu_jumped() override { soc_.cpu_jumped(); }
    std::uint8_t decode_pattern(std::uint8_t value) const override { return soc_.pattern(value); }

private:
    unsigned mode() const { return soc_.mapper_configuration() & 3; }
    bool chr_ram_selected() const override { return soc_.mapper_configuration() & 4; }
    void sync_state(StateArchive& state) override {
        Vt3xBoard::sync_state(state);
        mmc1_.sync_state(state);
        state.field(latch_);
    }
    Vt32Mmc1 mmc1_;
    std::uint8_t latch_{};
};

class OneBus407 final : public CloneableMapper<OneBus407, OneBusBoard> {
public:
    explicit OneBus407(const RomHeader& header) : CloneableMapper(header, 15) {}

    void configure_memory(CartridgeMemory& memory) const override {
        memory.add_board_region(shared_ram, ram_size, false);
    }
    bool cpu_write(std::uint16_t address, std::uint8_t value, std::uint64_t cycle) override {
        if (address >= 0x8000 && soc_.mmc3_forwarding()) {
            write_prg(address, value, cycle);
            return true;
        }
        return OneBusBoard::cpu_write(address, value, cycle);
    }
    MemoryMapping cpu_mapping(std::uint16_t address, const CartridgeMemory& memory,
                              MemoryOperation operation) const override {
        if (address >= 0x8000) {
            const auto offset = prg_index(address);
            if (offset & a24) return shared_mapping(offset);
        }
        if (address >= 0x6000 && address < 0x8000) return {};
        return OneBusBoard::cpu_mapping(address, memory, operation);
    }
    MemoryMapping chr_mapping(std::uint16_t address, const CartridgeMemory& memory,
                              MemoryOperation operation) const override {
        const auto offset = chr_index(address);
        if (offset & a24) return shared_mapping(offset);
        return OneBusBoard::chr_mapping(address, memory, operation);
    }

private:
    static constexpr auto shared_ram = MemoryRegion::Board;
    static constexpr std::size_t ram_size = 65536;
    static MemoryMapping shared_mapping(std::size_t offset) {
        return {shared_ram, offset & (ram_size - 1), MemoryAccess::ReadWrite};
    }
};

class OneBus425 final : public CloneableMapper<OneBus425, Vt3xBoard> {
public:
    explicit OneBus425(const RomHeader& header)
        : CloneableMapper(header, OneBus::Profile::Vt369, header.submapper) {}

    void reset() override {
        Vt3xBoard::reset();
        bank_ = 0;
    }
    CpuBusValue cpu_peek(std::uint16_t address, CpuBusValue mapped) const override {
        return address == 0x41e6 ? CpuBusValue{bank_, 0xff} : mapped;
    }
    bool cpu_write(std::uint16_t address, std::uint8_t value, std::uint64_t cycle) override {
        if (address != 0x41e6) return Vt3xBoard::cpu_write(address, value, cycle);
        bank_ = value & 3;
        return true;
    }

private:
    std::size_t rom_address(std::size_t address) const override { return address | (std::size_t(bank_) << 25); }
    void sync_state(StateArchive& state) override {
        Vt3xBoard::sync_state(state);
        state.field(bank_);
        state.valid &= bank_ <= 3;
    }
    std::uint8_t bank_{};
};

class OneBus426 final : public CloneableMapper<OneBus426, Vt3xBoard> {
public:
    explicit OneBus426(const RomHeader& header) : CloneableMapper(header, OneBus::Profile::Vt369) {}

    std::string_view misc_rom_layout_error(unsigned count, std::size_t size) const override {
        if (count == 1 && size == serial_rom_.size()) return {};
        if (count && size > serial_rom_.size()) return "Mapper 426 embedded ROM requires a VT369 core";
        return "Mapper 426 requires a 256-byte serial Misc. ROM";
    }
    void load_misc_rom(std::span<const std::uint8_t> rom) override {
        std::ranges::copy(rom, serial_rom_.begin());
    }
    void reset() override {
        Vt3xBoard::reset();
        direction_ = latch_ = command_ = command_bits_ = 0;
        position_ = 0;
        clock_ = output_ = true;
    }
    CpuBusValue cpu_peek(std::uint16_t address, CpuBusValue mapped) const override {
        switch (address) {
        case 0x4150: return {direction_, 0xff};
        case 0x4152: return {latch_, 0xff};
        case 0x4153: return {std::uint8_t(~direction_ & (output_ ? 0xff : ~data_pin)), 0xff};
        default: return mapped;
        }
    }
    bool cpu_write(std::uint16_t address, std::uint8_t value, std::uint64_t cycle) override {
        switch (address) {
        case 0x4150: direction_ = value; break;
        case 0x4152: case 0x4153: latch_ = value; break;
        default: return Vt3xBoard::cpu_write(address, value, cycle);
        }
        const auto pins = (latch_ & direction_) | ~direction_;
        const bool clock = pins & clock_pin;
        if (pins & select_pin) {
            command_ = command_bits_ = 0;
            position_ = 0;
        } else if (clock && !clock_) {
            if (command_bits_ < 8) {
                command_ = (command_ << 1) | bool(pins & data_pin);
                if (++command_bits_ == 8 && command_ != 0x30) command_bits_ = 0;
            } else {
                output_ = (serial_rom_[position_ / 8] >> (7 - (position_ & 7))) & 1;
                if (++position_ == serial_rom_.size() * 8) {
                    command_bits_ = 0;
                    position_ = 0;
                }
            }
        }
        clock_ = clock;
        return true;
    }

private:
    static constexpr auto select_pin = 0x10, clock_pin = 0x08, data_pin = 0x20;
    void sync_state(StateArchive& state) override {
        Vt3xBoard::sync_state(state);
        state.fields(direction_, latch_, command_, command_bits_, position_, clock_, output_);
        state.valid &= command_bits_ <= 8 && position_ < serial_rom_.size() * 8;
    }
    std::array<std::uint8_t, 256> serial_rom_{};
    std::uint8_t direction_{}, latch_{}, command_{}, command_bits_{};
    std::uint16_t position_{};
    bool clock_{}, output_{};
};

class OneBus270 final : public CloneableMapper<OneBus270, OneBusBoard> {
public:
    explicit OneBus270(const RomHeader& header) : CloneableMapper(header, 0) {}

    void reset() override {
        OneBusBoard::reset();
        direction_ = output_ = 0;
        ram_selected_ = false;
    }
    void configure_memory(CartridgeMemory& memory) const override {
        if (has_jumper()) memory.add_board_region(video_ram, 8192, false);
    }
    unsigned dip_count() const override { return has_jumper() ? 1 : 0; }
    CpuBusValue cpu_peek(std::uint16_t address, CpuBusValue mapped) const override {
        if (address == 0x412c && has_jumper() && !(direction_ & 8))
            return {std::uint8_t(dip_value() << 3), 8};
        return mapped;
    }
    bool cpu_write(std::uint16_t address, std::uint8_t value, std::uint64_t cycle) override {
        switch (address) {
        case 0x412b: direction_ = value; break;
        case 0x412c: output_ = (output_ & ~direction_) | (value & direction_); break;
        case 0x4242: if (has_jumper()) ram_selected_ = value & 1; break;
        default: return OneBusBoard::cpu_write(address, value, cycle);
        }
        return true;
    }

private:
    bool has_jumper() const { return submapper_ == 0 || submapper_ == 2; }
    bool chr_ram_selected() const override { return ram_selected_; }
    std::size_t rom_address(std::size_t address) const override {
        constexpr std::array a24_pins{6, 2, 2, 4};
        const auto output = output_ & direction_;
        return (address & (a24 - 1)) | ((output & a24_pins[submapper_]) ? a24 : 0) |
               ((has_jumper() && (output & 1)) ? a25 : 0);
    }
    void sync_state(StateArchive& state) override {
        OneBusBoard::sync_state(state);
        state.fields(direction_, output_, ram_selected_);
    }
    std::uint8_t direction_{}, output_{};
    bool ram_selected_{};
};

class OneBus408 final : public CloneableMapper<OneBus408, OneBusBoard> {
public:
    explicit OneBus408(const RomHeader& header) : CloneableMapper(header, 0) {}
    void configure_memory(CartridgeMemory& memory) const override {
        memory.add_board_region(video_ram, 8192, false);
    }

private:
    bool chr_ram_selected() const override { return soc_.outer() == 0x6a; }
};

class Tk8007Audio {
public:
    void data(std::uint8_t value) { nibble_ = value & 15; }
    void strobe(bool high) {
        if (high == high_) return;
        high_ = high;
        if (high) byte_ = nibble_ << 4;
        else receive(byte_ | nibble_);
    }
    std::uint8_t status() const {
        return (high_ ? 0 : 8) | (command_ == 0x06 && count_ < frames_.size() ? 0x10 : 0);
    }
    void clock() {
        if (!count_) return;
        phase_ += 16;
        const auto interval = unsigned(period_) * 7;
        while (phase_ >= interval && count_) {
            phase_ -= interval;
            const auto frame = frames_[head_];
            const bool silent = frame >> 63;
            if (!silent) decode((frame >> (sample_ * 3)) & 7);
            output_ = silent ? 0 : predictor_;
            if (++sample_ == 21) {
                sample_ = 0;
                head_ = (head_ + 1) % frames_.size();
                --count_;
            }
        }
        if (!count_) phase_ = 0;
    }
    float audio() const { return output_ / 255.f; }
    void sync_state(StateArchive& state) {
        state.fields(frames_, frame_, phase_, period_, head_, count_, sample_, received_, command_,
                     nibble_, byte_, previous_, period_low_, index_, predictor_, output_, high_);
        state.valid &= head_ < frames_.size() && count_ <= frames_.size() && sample_ < 21 &&
                       index_ <= 20 && received_ <= 96 && period_ != 0 &&
                       phase_ < unsigned(period_) * 7;
    }

private:
    void flush() {
        head_ = count_ = sample_ = index_ = 0;
        phase_ = 0;
        frame_ = 0;
        output_ = predictor_ = 0;
    }
    void receive(std::uint8_t byte) {
        if (previous_ == 0x55 && byte == 0xaa) {
            *this = {};
            return;
        }
        previous_ = byte;
        if (command_ == 0x03) {
            if (!received_++) period_low_ = byte;
            else {
                period_ = std::max(1, period_low_ | (byte << 8));
                phase_ = 0;
                command_ = 0;
            }
        } else if (command_ == 0x04 || (command_ == 0x06 && count_ < frames_.size())) {
            frame_ |= std::uint64_t(byte) << ((received_ % 8) * 8);
            if (++received_ % 8 == 0) {
                frames_[(head_ + count_) % frames_.size()] = frame_;
                ++count_;
                frame_ = 0;
            }
            if (command_ == 0x04 && received_ == 96) command_ = 0;
            if (command_ == 0x06) {
                received_ %= 8;
                if (count_ == frames_.size()) command_ = 0;
            }
        } else {
            command_ = byte == 0x06 && count_ == frames_.size() ? 0 : byte;
            received_ = 0;
            if (byte == 0x04 || byte == 0x07) flush();
        }
    }
    void decode(unsigned code) {
        constexpr std::int8_t steps[4][21]{
            {0, 1, 1, 1, 1, 1, 2, 2, 2, 3, 3, 4, 5, 5, 6, 7, 8, 10, 11, 13, 15},
            {1, 3, 3, 3, 4, 4, 6, 6, 7, 9, 10, 12, 15, 16, 19, 22, 25, 30, 34, 40, 46},
            {3, 5, 5, 6, 7, 8, 10, 11, 13, 16, 18, 21, 25, 28, 32, 38, 43, 51, 58, 68, 78},
            {4, 7, 7, 8, 10, 11, 14, 15, 18, 22, 25, 29, 35, 39, 45, 53, 60, 71, 81, 95, 109},
        };
        constexpr std::array changes{0, 0, 3, 5};
        predictor_ = std::clamp(predictor_ + steps[code & 3][index_] * ((code & 4) ? -1 : 1), -128, 127);
        index_ = std::clamp(index_ + changes[code & 3] - 1, 0, 20);
    }
    std::array<std::uint64_t, 12> frames_{};
    std::uint64_t frame_{};
    unsigned phase_{};
    std::uint16_t period_{512};
    std::uint8_t head_{}, count_{}, sample_{}, received_{}, command_{};
    std::uint8_t nibble_{}, byte_{}, previous_{}, period_low_{}, index_{};
    std::int8_t predictor_{}, output_{};
    bool high_{};
};

class OneBus419 final : public CloneableMapper<OneBus419, OneBusBoard> {
public:
    explicit OneBus419(const RomHeader& header) : CloneableMapper(header, header.submapper) {}
    void reset() override {
        OneBusBoard::reset();
        audio_ = {};
    }
    bool cpu_write(std::uint16_t address, std::uint8_t value, std::uint64_t cycle) override {
        if ((soc_.port_modes() & 0x30) == 0x30) {
            if (address == 0x410f) audio_.data(value);
            if (address == 0x4016) audio_.strobe(value & 4);
        }
        return OneBusBoard::cpu_write(address, value, cycle);
    }
    std::uint8_t expansion_port_read(unsigned port) const override { return port == 1 ? audio_.status() : 0; }
    bool apu_audio_enabled() const override { return false; }
    void clock_m2(std::uint64_t cycle) override {
        OneBusBoard::clock_m2(cycle);
        audio_.clock();
    }
    float audio() const override { return audio_.audio(); }

private:
    void sync_state(StateArchive& state) override {
        OneBusBoard::sync_state(state);
        audio_.sync_state(state);
    }
    Tk8007Audio audio_;
};

class OneBus436 final : public CloneableMapper<OneBus436, OneBusBoard> {
public:
    explicit OneBus436(const RomHeader& header) : CloneableMapper(header, 0) {}

private:
    std::size_t rom_address(std::size_t address) const override {
        const bool output = (soc_.port_modes() & 0xc0) == 0xc0;
        return (address & ~(a23 | a24)) | ((address & a23) << 1) |
               ((!output || (soc_.port23() & 0x20)) ? a23 : 0);
    }
};

}

std::span<const MapperRegistration> onebus_registrations() {
    static constexpr MapperRegistration entries[]{
        {{256, 0}, "OneBus", make_mapper<OneBus256>},
        {{256, 1}, "OneBus Waixing VT03", make_mapper<OneBus256>},
        {{256, 2}, "OneBus Power Joy Supermax", make_mapper<OneBus256>},
        {{256, 3}, "OneBus Zechess/Hummer Team", make_mapper<OneBus256>},
        {{256, 4}, "OneBus Qishenglong", make_mapper<OneBus256>},
        {{256, 5}, "OneBus Waixing VT02", make_mapper<OneBus256>},
        {{256, 11}, "OneBus Vibes", make_mapper<OneBus256>},
        {{256, 12}, "OneBus Cheertone", make_mapper<OneBus256>},
        {{256, 13}, "OneBus Taikee", make_mapper<OneBus256>},
        {{256, 14}, "OneBus Karaoto", make_mapper<OneBus256>},
        {{256, 15}, "OneBus Jungletac", make_mapper<OneBus256>},
        {{270, 0}, "OneBus UIO multicart", make_mapper<OneBus270>},
        {{270, 1}, "Game Prince RS-16", make_mapper<OneBus270>},
        {{270, 2}, "Family Pocket 638-in-1", make_mapper<OneBus270>},
        {{270, 3}, "Bittboy 300-in-1", make_mapper<OneBus270>},
        {{296, 0}, "VT32 multicart", make_mapper<OneBus296>},
        {{407, 15}, "Win, Lose or Draw", make_mapper<OneBus407>},
        {{408, 0}, "Konami Arcade Advanced", make_mapper<OneBus408>},
        {{419, 0}, "Taikee TK-8007", make_mapper<OneBus419>},
        {{419, 1}, "Taikee TK-8007 Waixing VT03", make_mapper<OneBus419>},
        {{419, 2}, "Taikee TK-8007 Power Joy Supermax", make_mapper<OneBus419>},
        {{419, 3}, "Taikee TK-8007 Zechess/Hummer Team", make_mapper<OneBus419>},
        {{419, 4}, "Taikee TK-8007 Qishenglong", make_mapper<OneBus419>},
        {{419, 5}, "Taikee TK-8007 Waixing VT02", make_mapper<OneBus419>},
        {{419, 11}, "Taikee TK-8007 Vibes", make_mapper<OneBus419>},
        {{419, 12}, "Taikee TK-8007 Cheertone", make_mapper<OneBus419>},
        {{419, 13}, "Taikee TK-8007 Taikee", make_mapper<OneBus419>},
        {{419, 14}, "Taikee TK-8007 Karaoto", make_mapper<OneBus419>},
        {{419, 15}, "Taikee TK-8007 Jungletac", make_mapper<OneBus419>},
        {{425, 0}, "Cube Tech VT369", make_mapper<OneBus425>},
        {{425, 13}, "Cube Tech VT369 (encrypted opcodes)", make_mapper<OneBus425>},
        {{426, 0}, "VT369 serial ROM", make_mapper<OneBus426>},
        {{436, 0}, "ZLX-08", make_mapper<OneBus436>},
    };
    return entries;
}

}
