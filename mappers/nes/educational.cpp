#include "nes/educational_peripherals.hpp"
#include "nes/board.hpp"
#include "nes/lpc_speech.hpp"
#include "nes/mapper_registry.hpp"
#include "nes/pattern_latch.hpp"
#include "nes/state_archive.hpp"

#include <utility>

namespace nespole::nes {
namespace {

class TapeLines final : public CartridgeTape {
public:
    std::string_view name() const override { return "Cassette tape"; }
    void set_input(bool level) override { input_ = level; }
    bool output() const override { return output_; }
    void set_output(bool level) { output_ = level; }
    bool input() const { return input_; }

private:
    void sync_state(StateArchive& state) override { state.fields(input_, output_); }
    bool input_{}, output_{};
};

class PecKeyboardMatrix final : public Pec586Keyboard {
public:
    std::string_view name() const override { return "PEC-586 keyboard"; }
    bool set_key(unsigned row, unsigned column, bool pressed) override {
        if (row >= keys_.size() || column >= 8) return false;
        const auto bit = 1u << column;
        keys_[row] = (keys_[row] & ~bit) | (pressed ? bit : 0);
        return true;
    }

    void write(std::uint8_t value) {
        if (~strobe_ & value & 2) row_ = 0;
        if (strobe_ & ~value & 1) column_ = 0;
        if (strobe_ & ~value & 4) row_ = (row_ + 1) % keys_.size();
        strobe_ = value & 7;
    }
    std::uint8_t read() const { return ((keys_[row_] >> (7 - column_)) & 1) << 1; }
    void advance() { column_ = (column_ + 1) & 7; }
    void reset_scan() { strobe_ = row_ = column_ = 0; }

private:
    void sync_state(StateArchive& state) override {
        state.fields(keys_, strobe_, row_, column_);
        state.valid &= strobe_ < 8 && row_ < keys_.size() && column_ < 8;
    }
    std::array<std::uint8_t, 13> keys_{};
    std::uint8_t strobe_{}, row_{}, column_{};
};

class TransformerScancode final : public TransformerKeyboard {
public:
    std::string_view name() const override { return "Keyboard Transformer"; }
    bool submit_scancode(std::uint8_t code) override {
        if (pending) return false;
        scancode = code;
        pending = true;
        return true;
    }
    std::uint8_t scancode{};
    bool pending{};

private:
    void sync_state(StateArchive& state) override { state.fields(scancode, pending); }
};

class HenggeDianzi final : public CloneableMapper<HenggeDianzi> {
public:
    using CloneableMapper::CloneableMapper;

    void power() override { reset(); }
    void reset() override {
        latch_ = chr_bank_ = 0;
        a13_ = false;
        speech_ = {};
    }
    bool legacy_work_ram() const override { return true; }
    bool accepts_memory_layout(const RomHeader& h) const override {
        return h.prg_rom_size >= 0x8000 && h.prg_rom_size % 0x8000 == 0 && !h.chr_rom_size;
    }
    Mirror mirror() const override { return submapper_ ? initial_mirror_ : hv_mirror(latch_ >> 5); }
    std::size_t prg_index(std::uint16_t a) const override { return bank_index(latch_ & 31, 0x8000, a); }
    std::size_t chr_index(std::uint16_t a) const override {
        return extended_chr() ? bank_index(a & 0x1000 ? 3 : chr_bank_, 0x1000, a) : a;
    }
    MemoryMapping cpu_mapping(std::uint16_t a, const CartridgeMemory& memory, MemoryOperation op) const override {
        if (a < 0x6000 || a >= 0x8000) return Mapper::cpu_mapping(a, memory, op);
        constexpr std::array regions{MemoryRegion::PrgNvram, MemoryRegion::PrgRam, MemoryRegion::TrainerRam};
        std::size_t total{};
        for (auto region : regions) total += memory.bytes(region).size();
        if (!total) return {};
        auto index = bank_index(latch_ >> 6, 0x2000, a) % total;
        for (auto region : regions) {
            const auto size = memory.bytes(region).size();
            if (index < size) return {region, index, MemoryAccess::ReadWrite};
            index -= size;
        }
        return {};
    }

    void write_prg(std::uint16_t, std::uint8_t value, std::uint64_t) override { latch_ = value; }
    void ppu_bus(const PpuBusEvent& event) override {
        const bool a13 = event.address & 0x2000;
        if (extended_chr() && a13 && !a13_) chr_bank_ = (event.address >> 8) & 3;
        a13_ = a13;
    }
    CpuBusValue cpu_peek(std::uint16_t a, CpuBusValue mapped) const override {
        if ((a & 0xf000) == 0x5000) return {std::uint8_t(speech_.ready() ? 0x80 : 0), 0x80};
        return mapped;
    }
    void write_memory_register(std::uint16_t a, std::uint8_t value, std::uint64_t cycle,
                               CartridgeMemory& memory) override {
        if ((a & 0xf000) == 0x5000) speech_.write(value);
        else Mapper::write_memory_register(a, value, cycle, memory);
    }
    void clock_m2(std::uint64_t) override { speech_.clock(); }
    float audio() const override { return speech_.sample(); }

private:
    bool extended_chr() const { return submapper_ == 1 && (latch_ & 0x20); }
    void sync_state(StateArchive& state) override {
        state.fields(latch_, chr_bank_, a13_);
        state.valid &= chr_bank_ < 4;
        speech_.sync_state(state);
    }
    std::uint8_t latch_{}, chr_bank_{};
    bool a13_{};
    LpcSpeech<1789773, 640000 / 80> speech_;
};

class KeyboardTransformer final : public CloneableMapper<KeyboardTransformer> {
public:
    using CloneableMapper::CloneableMapper;
    void power() override { reset(); }
    void reset() override { keyboard_ = {}; tape_.set_output(false); }
    std::optional<std::size_t> fixed_prg_ram_size() const override { return 0x2000; }
    std::size_t prg_index(std::uint16_t a) const override {
        return bank_index(a < 0xc000 ? 0 : prg_size_ / 0x4000 - 1, 0x4000, a);
    }
    const Peripheral* peripheral(PeripheralKind kind) const override {
        if (kind == PeripheralKind::Keyboard) return &keyboard_;
        if (kind == PeripheralKind::Tape) return &tape_;
        return nullptr;
    }
    CpuBusValue cpu_peek(std::uint16_t a, CpuBusValue mapped) const override {
        if (a == 0x5000) return {std::uint8_t((keyboard_.scancode & 15) | (tape_.input() ? 16 : 0)), 0x1f};
        if (a == 0x5001) return {std::uint8_t(keyboard_.scancode >> 4), 0x0f};
        return mapped;
    }
    void cpu_read_strobe(std::uint16_t a) override {
        if (a == 0x5000) tape_.set_output(false);
        if (a == 0x5002) keyboard_ = {};
        if (a == 0x5004) tape_.set_output(true);
    }
    bool irq() const override { return keyboard_.pending; }

private:
    TapeLines tape_;
    TransformerScancode keyboard_;
};

constexpr std::array<std::uint8_t, 16> protection{
    0, 9, 0, 0, 0, 0, 0, 0x20, 4, 0, 0, 0, 0, 0, 0, 2,
};

enum class DongdaBoard { Small, Large, Spanish, Sonic };

class Dongda final : public CloneableMapper<Dongda> {
public:
    explicit Dongda(const RomHeader& h)
        : CloneableMapper(h), board_(h.mapper == 371 ? DongdaBoard::Spanish :
                                     h.mapper == 440 ? DongdaBoard::Sonic :
                                     h.submapper == 2 || (!h.submapper && h.prg_rom_size >= 0x80000) ?
                                         DongdaBoard::Large : DongdaBoard::Small) {}

    void power() override { reset(); }
    void reset() override {
        mode_ = board_ == DongdaBoard::Small || board_ == DongdaBoard::Sonic ? 0x0e : 0;
        aux_ = board_ == DongdaBoard::Spanish ? 3 : 0;
        index_ = 0;
        last_nt_ = 0;
        pattern_ = {};
        sonic_readback_ = reset_pending_ = false;
        keyboard_.reset_scan();
        tape_.set_output(board_ == DongdaBoard::Spanish);
    }
    std::optional<std::size_t> fixed_prg_ram_size() const override { return 0x2000; }
    bool accepts_memory_layout(const RomHeader& h) const override {
        if (h.chr_rom_size || h.prg_rom_size % 0x4000) return false;
        switch (board_) {
        case DongdaBoard::Small: return h.prg_rom_size >= 0x20000;
        case DongdaBoard::Large: return h.prg_rom_size >= 0x80000;
        case DongdaBoard::Spanish: return h.prg_rom_size == 0x90000;
        case DongdaBoard::Sonic: return h.prg_rom_size >= 0x18000;
        }
        return false;
    }
    std::size_t prg_index(std::uint16_t a) const override {
        switch (board_) {
        case DongdaBoard::Small: {
            const auto mode = mode_ & 0x7f;
            if (mode & 0x10)
                return bank_index(a < 0xc000 ? 4 | (mode & 1) << 1 : (mode & 0x21) ? 7 : 5, 0x4000, a);
            return bank_index(a < 0xc000 ? mode & 3 : mode >= 0x6c ? 0 : mode & 0x40 ? 2 : 3, 0x4000, a);
        }
        case DongdaBoard::Large:
            if (mode_ & 0x10) return bank_index(mode_ & 7, 0x8000, a);
            if ((mode_ & 0x40) && a < 0xa000)
                return bank_index(0x20 | ((mode_ >> 1) & 0x10) | (mode_ & 0x0f), 0x2000, a);
            return 0x41c00 + ((a & 0x7c00) << 3) + (a & 0x03ff);
        case DongdaBoard::Spanish:
            if (source() == 5)
                return bank_index(4 + ((aux_ & 1) << 4) + (mode_ & 15), 0x4000, a);
            return bank_index(a < 0xc000 ? mode_ & 3 : 3, 0x4000, a);
        case DongdaBoard::Sonic:
            return bank_index(((mode_ >> 5) & 3) | (mode_ & 1), 0x8000, a);
        }
        return 0;
    }
    MemoryMapping cpu_mapping(std::uint16_t a, const CartridgeMemory& memory, MemoryOperation op) const override {
        if (a >= 0x8000 && board_ == DongdaBoard::Spanish && source() != 0 && source() != 5) return {};
        return Mapper::cpu_mapping(a, memory, op);
    }
    Mirror mirror() const override {
        if (board_ == DongdaBoard::Large) return hv_mirror(mode_ >> 3);
        if (board_ == DongdaBoard::Small) return Mirror::Vertical;
        return hv_mirror((aux_ >> 1) ^ 1);
    }

    const Peripheral* peripheral(PeripheralKind kind) const override {
        if (kind == PeripheralKind::Keyboard) return &keyboard_;
        if (kind == PeripheralKind::Tape) return &tape_;
        return nullptr;
    }
    bool cpu_write(std::uint16_t a, std::uint8_t value, std::uint64_t) override {
        if (a == 0x4016) {
            keyboard_.write(value);
            tape_.set_output(value & 2);
        }
        return false;
    }
    std::uint8_t expansion_port_read(unsigned port) const override {
        return port == 1 ? keyboard_.read() : tape_.input() ? 6 : 0;
    }
    void expansion_port_read_strobe(unsigned port) override { if (port == 1) keyboard_.advance(); }

    CpuBusValue cpu_peek(std::uint16_t a, CpuBusValue mapped) const override {
        const auto reg = decode(a);
        if ((board_ == DongdaBoard::Spanish || board_ == DongdaBoard::Small) && reg == 0x5500)
            return {std::uint8_t(tape_.input() ? 4 : 0), 4};
        if (board_ == DongdaBoard::Large && reg == 0x5300)
            return {std::uint8_t(tape_.input() ? 2 : 0), 2};
        if (board_ == DongdaBoard::Sonic && reg == 0x5300)
            return {std::uint8_t(!sonic_readback_ ? 4 : 0), 0xff};
        if (reg == 0x5500 && (board_ == DongdaBoard::Large || board_ == DongdaBoard::Sonic))
            return {protection[index_ >> 4], std::uint8_t(board_ == DongdaBoard::Large ? 0xff : 0x27)};
        return mapped;
    }
    CpuBusValue cpu_read(std::uint16_t a, CpuBusValue mapped) override {
        const auto result = cpu_peek(a, mapped);
        if (board_ == DongdaBoard::Sonic && decode(a) == 0x5300) sonic_readback_ = !sonic_readback_;
        return result;
    }
    void cpu_read_strobe(std::uint16_t a) override {
        if (board_ == DongdaBoard::Spanish && source() == 5 && !(aux_ & 1) && (a & 0xff00) == 0xd100)
            reset_pending_ = true;
    }
    bool take_reset_request() override { return std::exchange(reset_pending_, false); }
    void write_memory_register(std::uint16_t a, std::uint8_t value, std::uint64_t, CartridgeMemory&) override {
        switch (decode(a)) {
        case 0x5000: mode_ = value; break;
        case 0x5100:
            aux_ = value;
            if (board_ == DongdaBoard::Small || (board_ == DongdaBoard::Spanish && source() == 0))
                tape_.set_output(value & 1);
            if (board_ == DongdaBoard::Large) tape_.set_output(value & 2);
            break;
        case 0x5400: index_ = value; break;
        }
    }
    void ppu_bus(const PpuBusEvent& event) override {
        if (board_ == DongdaBoard::Large) pattern_.observe(event.address);
        else if (event.phase == PpuBusPhase::Read && event.address >= 0x2000 && event.address < 0x3f00 &&
                 (event.address & 0x3ff) < 0x3c0)
            last_nt_ = event.address & 0x201;
    }
    std::optional<MemoryMapping> ppu_read_mapping(const PpuBusEvent& event,
                                                 const CartridgeMemory& memory) override {
        if (event.address >= 0x2000 || !(mode_ & 0x80)) return std::nullopt;
        const auto addr = board_ == DongdaBoard::Large ? pattern_.pattern(event.address, true) :
            (event.address & 0xff7) | ((last_nt_ & 1) << 3) | ((last_nt_ & 0x200) << 3);
        return chr_mapping(addr, memory, MemoryOperation::Read);
    }

private:
    unsigned source() const { return (mode_ >> 4) & 7; }
    unsigned decode(std::uint16_t a) const { return a & (board_ == DongdaBoard::Spanish ? 0xff00 : 0xf700); }
    void sync_state(StateArchive& state) override {
        state.fields(mode_, aux_, index_, last_nt_, sonic_readback_, reset_pending_);
        state.valid &= !(last_nt_ & ~0x201);
        pattern_.sync_state(state);
    }
    const DongdaBoard board_;
    std::uint8_t mode_{}, aux_{}, index_{};
    std::uint16_t last_nt_{};
    bool sonic_readback_{}, reset_pending_{};
    PatternLatch pattern_;
    TapeLines tape_;
    PecKeyboardMatrix keyboard_;
};

// Golden Key: 32 KiB PRG banks and the PEC-586 1bpp pattern mode on a Dongda PEC-586 keyboard.
class GoldenKey final : public CloneableMapper<GoldenKey> {
public:
    using CloneableMapper::CloneableMapper;

    void power() override { reset(); }
    void reset() override {
        mode_ = 0;
        pattern_ = {};
        keyboard_.reset_scan();
    }
    std::optional<std::size_t> fixed_prg_ram_size() const override { return 0x2000; }
    bool accepts_memory_layout(const RomHeader& h) const override {
        return h.prg_rom_size >= 0x8000 && h.prg_rom_size % 0x8000 == 0 && !h.chr_rom_size;
    }
    std::size_t prg_index(std::uint16_t a) const override {
        return bank_index(((mode_ >> 1) & 0x20) | (mode_ & 0x1f), 0x8000, a);
    }

    const Peripheral* peripheral(PeripheralKind kind) const override {
        return kind == PeripheralKind::Keyboard ? &keyboard_ : nullptr;
    }
    bool cpu_write(std::uint16_t a, std::uint8_t value, std::uint64_t) override {
        if (a == 0x4016) keyboard_.write(value);
        return false;
    }
    // The keyboard echoes its data bit (D1) on D6 of $4017.
    std::uint8_t expansion_port_read(unsigned port) const override {
        if (port != 1) return 0;
        const auto key = keyboard_.read();
        return key | (key << 5);
    }
    std::uint8_t expansion_port_driven_bits(unsigned port) const override { return port == 1 ? 0x40 : 0; }
    void expansion_port_read_strobe(unsigned port) override { if (port == 1) keyboard_.advance(); }

    void write_memory_register(std::uint16_t a, std::uint8_t value, std::uint64_t cycle,
                               CartridgeMemory& memory) override {
        if ((a & 0xf700) == 0x5000) mode_ = value;
        else Mapper::write_memory_register(a, value, cycle, memory);
    }
    void ppu_bus(const PpuBusEvent& event) override { pattern_.observe(event.address); }
    std::optional<MemoryMapping> ppu_read_mapping(const PpuBusEvent& event,
                                                 const CartridgeMemory& memory) override {
        if (event.address >= 0x2000 || !(mode_ & 0x80)) return std::nullopt;
        return chr_mapping(pattern_.pattern(event.address, true), memory, MemoryOperation::Read);
    }

private:
    void sync_state(StateArchive& state) override {
        state.field(mode_);
        pattern_.sync_state(state);
    }
    std::uint8_t mode_{};
    PatternLatch pattern_;
    PecKeyboardMatrix keyboard_;
};

}

std::span<const MapperRegistration> educational_registrations() {
    static constexpr MapperRegistration entries[]{
        {{177, 0}, "Hengge Dianzi", make_mapper<HenggeDianzi>},
        {{177, 1}, "Nikita PC Vivaz", make_mapper<HenggeDianzi>},
        {{257, 0}, "Dongda PEC-586 (auto)", make_mapper<Dongda>},
        {{257, 1}, "Dongda PEC-586 (Russian)", make_mapper<Dongda>},
        {{257, 2}, "Dongda PEC-586 (Chinese)", make_mapper<Dongda>},
        {{329, 0}, "Keyboard Transformer", make_mapper<KeyboardTransformer>},
        {{371, 0}, "Dongda PEC-586 (Spanish)", make_mapper<Dongda>},
        {{440, 0}, "Dongda Sonic REC-9388", make_mapper<Dongda>},
        {{442, 0}, "Golden Key", make_mapper<GoldenKey>},
    };
    return entries;
}

}
