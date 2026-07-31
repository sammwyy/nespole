#include "nes/datach.hpp"
#include "nes/board.hpp"
#include "nes/mapper_registry.hpp"
#include "nes/state_archive.hpp"

namespace nespole::nes {
namespace {

enum class BandaiProfile { Legacy, X24C01, Datach, Jump2, Fcg, Lz93d50 };

BandaiProfile profile(const RomHeader& header) {
    switch (header.mapper) {
    case 153: return BandaiProfile::Jump2;
    case 157: return BandaiProfile::Datach;
    case 159: return BandaiProfile::X24C01;
    default: return static_cast<BandaiProfile>(header.submapper);
    }
}

class SerialEeprom {
public:
    enum class Chip { None, X24C01, X24C02 };

    SerialEeprom(Chip chip, MemoryRegion region) : chip_(chip), region_(region) {}

    explicit operator bool() const { return chip_ != Chip::None; }
    std::size_t size() const { return !*this ? 0 : chip_ == Chip::X24C01 ? 128 : 256; }
    bool released() const { return released_; }

    void power() {
        mode_ = next_ = Mode::Idle;
        address_ = shift_ = bits_ = dirty_ = page_base_ = 0;
        busy_ = 0;
        page_.fill(0);
        scl_ = false;
        sda_ = released_ = true;
    }

    void pins(bool scl, bool sda, CartridgeMemory& memory) {
        if (!*this) return;
        if (!busy_ && scl_ && scl && sda_ != sda) {
            if (sda && dirty_) {
                for (unsigned i = 0; i < page_.size(); ++i)
                    if (dirty_ & (1u << i))
                        memory.write({region_, page_base_ + std::size_t(i), MemoryAccess::Write}, page_[i]);
                busy_ = write_cycles;
            }
            dirty_ = bits_ = shift_ = 0;
            mode_ = sda ? Mode::Idle : Mode::Command;
            released_ = true;
        } else if (!busy_ && !scl_ && scl) rising(sda);
        else if (!busy_ && scl_ && !scl) falling(memory);
        scl_ = scl;
        sda_ = sda;
    }

    void clock() { if (busy_) --busy_; }

    void sync(StateArchive& state) {
        state.fields(mode_, next_, address_, shift_, bits_, dirty_, page_base_, busy_, page_, scl_, sda_, released_);
        state.valid &= mode_ <= Mode::AckIn && next_ <= Mode::AckIn && bits_ <= 9 &&
                       address_ < size() && page_base_ < size() && page_base_ % page_.size() == 0 &&
                       dirty_ < (1u << page_.size()) && busy_ <= write_cycles &&
                       (mode_ != Mode::DataOut || bits_ <= 8);
    }

private:
    enum class Mode : std::uint8_t { Idle, Command, Address, DataIn, AckOut, DataOut, AckIn };

    static constexpr unsigned cpu_hz = 1'789'773;
    static constexpr unsigned write_cycles = (cpu_hz + 199) / 200;

    void ack(Mode next) {
        mode_ = Mode::AckOut;
        next_ = next;
    }

    void rising(bool sda) {
        switch (mode_) {
        case Mode::Command:
        case Mode::Address:
        case Mode::DataIn:
            shift_ = (shift_ << 1) | sda;
            if (++bits_ != 8) break;
            if (mode_ == Mode::Command) {
                if (chip_ == Chip::X24C01) {
                    address_ = shift_ >> 1;
                    ack(shift_ & 1 ? Mode::DataOut : Mode::DataIn);
                } else if ((shift_ & 0xfe) == 0xa0) ack(shift_ & 1 ? Mode::DataOut : Mode::Address);
                else mode_ = Mode::Idle;
            } else if (mode_ == Mode::Address) {
                address_ = shift_;
                ack(Mode::DataIn);
            } else {
                const auto offset = address_ % page_.size();
                page_base_ = address_ - offset;
                page_[offset] = shift_;
                dirty_ |= 1u << offset;
                address_ = page_base_ + (offset + 1) % page_.size();
                ack(Mode::DataIn);
            }
            break;
        case Mode::AckOut:
        case Mode::DataOut: ++bits_; break;
        case Mode::AckIn:
            mode_ = sda ? Mode::Idle : Mode::DataOut;
            break;
        default: break;
        }
    }

    void falling(const CartridgeMemory& memory) {
        if (mode_ == Mode::AckOut && bits_ == 8) {
            released_ = false;
            return;
        }
        if (mode_ == Mode::AckOut && bits_ == 9) {
            mode_ = next_;
            shift_ = bits_ = 0;
        }
        released_ = true;
        if (mode_ != Mode::DataOut) return;
        if (bits_ == 8) {
            address_ = (address_ + 1) % size();
            bits_ = 0;
            mode_ = Mode::AckIn;
        } else {
            const auto byte = memory.bytes(region_)[address_];
            released_ = (byte >> (7 - bits_)) & 1;
        }
    }

    const Chip chip_;
    const MemoryRegion region_;
    Mode mode_{}, next_{};
    std::uint8_t address_{}, shift_{}, bits_{}, dirty_{}, page_base_{};
    std::uint16_t busy_{};
    std::array<std::uint8_t, 4> page_{};
    bool scl_{}, sda_{true}, released_{true};
};

using Chip = SerialEeprom::Chip;

Chip primary_chip(const RomHeader& header, BandaiProfile board) {
    if (board == BandaiProfile::X24C01) return Chip::X24C01;
    if (board == BandaiProfile::Datach) return Chip::X24C02;
    if ((board == BandaiProfile::Legacy || board == BandaiProfile::Lz93d50) &&
        (header.format == RomFormat::Nes2 ? header.prg_nvram_size == 256 : header.battery)) return Chip::X24C02;
    return Chip::None;
}

Chip child_chip(const RomHeader& header, BandaiProfile board) {
    if (board == BandaiProfile::Datach &&
        (header.format != RomFormat::Nes2 || header.prg_nvram_size == 128)) return Chip::X24C01;
    return Chip::None;
}

class DatachBarcode final : public BarcodeReader {
public:
    std::string_view name() const override { return "Datach barcode reader"; }

    bool scan(std::string_view digits) override {
        if ((digits.size() != 7 && digits.size() != 8 && digits.size() != 12 && digits.size() != 13) ||
            !std::ranges::all_of(digits, [](char c) { return c >= '0' && c <= '9'; })) return false;
        const bool ean13 = digits.size() >= 12;
        const unsigned length = ean13 ? 13 : 8;
        std::array<unsigned, 13> code{};
        unsigned sum{};
        for (unsigned i = 0; i + 1 < length; ++i) {
            code[i] = digits[i] - '0';
            sum += code[i] * ((length - i) & 1 ? 1 : 3);
        }
        code[length - 1] = (10 - sum % 10) % 10;
        constexpr std::string_view odd[]{"0001101", "0011001", "0010011", "0111101", "0100011",
                                        "0110001", "0101111", "0111011", "0110111", "0001011"};
        constexpr std::string_view parity[]{"OOOOOO", "OOEOEE", "OOEEOE", "OOEEEO", "OEOOEE",
                                           "OEEOOE", "OEEEOO", "OEOEOE", "OEOEEO", "OEEOEO"};
        cells_.fill(false);
        size_ = 33;
        auto emit = [&](std::string_view bits, bool invert = false, bool reverse = false) {
            for (std::size_t i = 0; i < bits.size(); ++i)
                cells_[size_++] = (bits[reverse ? bits.size() - i - 1 : i] == '1') != invert;
        };
        emit("101");
        const unsigned half = ean13 ? 7 : 4;
        for (unsigned i = ean13 ? 1 : 0; i < half; ++i) {
            const bool even = ean13 && parity[code[0]][i - 1] == 'E';
            emit(odd[code[i]], even, even);
        }
        emit("01010");
        for (unsigned i = half; i < length; ++i) emit(odd[code[i]], true);
        emit("101");
        size_ += 32;
        cell_ = timer_ = 0;
        return true;
    }

    void power() { size_ = timer_ = cell_ = 0; cells_.fill(false); }

    std::uint8_t output() const { return cell_ < size_ && !cells_[cell_] ? 8 : 0; }

    void clock() {
        if (cell_ < size_ && ++timer_ == 1000) {
            timer_ = 0;
            ++cell_;
        }
    }

private:
    void sync_state(StateArchive& state) override {
        state.fields(cells_, size_, cell_, timer_);
        state.valid &= (size_ == 0 || size_ == 132 || size_ == cells_.size()) &&
                       cell_ <= size_ && timer_ < 1000;
    }

    std::array<bool, 160> cells_{};
    std::uint16_t size_{}, cell_{}, timer_{};
};

class Bandai final : public CloneableMapper<Bandai> {
public:
    explicit Bandai(const RomHeader& header)
        : CloneableMapper(header), profile_(profile(header)), chr_rom_(header.chr_rom_size != 0), trainer_(header.trainer),
          primary_region_(datach() ? datach_base_eeprom_region :
              header.format == RomFormat::Nes2 && header.prg_nvram_size == (profile_ == BandaiProfile::X24C01 ? 128u : 256u)
                  ? MemoryRegion::PrgNvram : serial_region),
          child_region_(header.format == RomFormat::Nes2 ? MemoryRegion::PrgNvram : serial_region),
          primary_(primary_chip(header, profile_), primary_region_), child_(child_chip(header, profile_), child_region_) {
        power();
    }

    void power() override {
        prg_ = ppu_slot_ = 0;
        chr_.fill(0);
        mirror_ = initial_mirror_;
        irq_counter_ = irq_latch_ = 0;
        irq_enabled_ = irq_ = ram_enabled_ = false;
        sda_ = true;
        primary_.power();
        child_.power();
        barcode_.power();
    }

    void configure_memory(CartridgeMemory& memory) const override {
        if (profile_ == BandaiProfile::Jump2) {
            // Famicom Jump II hangs on first boot with all-zero SRAM.
            std::size_t offset{};
            for (auto region : {MemoryRegion::PrgNvram, MemoryRegion::PrgRam}) {
                for (std::size_t i = 0; i < memory.bytes(region).size(); ++i, ++offset) {
                    if (!trainer_ || offset < 0x1000 || offset >= 0x1000 + RomHeader::trainer_size)
                        memory.write({region, i, MemoryAccess::Write}, 0xff);
                }
            }
        }
        const auto configure = [&](const SerialEeprom& chip, MemoryRegion region, bool persistent) {
            if (!chip) return;
            if (region != MemoryRegion::PrgNvram) memory.add_board_region(region, chip.size(), persistent);
            for (std::size_t i = 0; i < chip.size(); ++i) memory.write({region, i, MemoryAccess::Write}, 0xff);
        };
        configure(primary_, primary_region_, !datach());
        configure(child_, child_region_, true);
    }

    bool accepts_memory_layout(const RomHeader& header) const override {
        const auto prg_limit = profile_ == BandaiProfile::Jump2 ? 0x80000u : 0x40000u;
        return header.prg_rom_size >= 0x4000 && header.prg_rom_size % 0x4000 == 0 &&
               header.prg_rom_size <= prg_limit &&
               header.chr_rom_size <= (unbanked_chr() ? 0u : 0x40000u) && header.chr_rom_size % 0x400 == 0;
    }

    std::size_t prg_index(std::uint16_t a) const override {
        if (profile_ == BandaiProfile::Jump2)
            return bank_index(((chr_[ppu_slot_] & 1) << 4) | (a < 0xc000 ? prg_ : 15), 0x4000, a);
        return bank_index(a < 0xc000 ? prg_ : prg_size_ / 0x4000 - 1, 0x4000, a);
    }

    std::size_t chr_index(std::uint16_t a) const override {
        return !chr_rom_ ? a : bank_index(chr_[a >> 10], 0x400, a);
    }

    Mirror mirror() const override { return mirror_; }
    bool ram_enabled() const override { return profile_ == BandaiProfile::Jump2 && ram_enabled_; }
    bool legacy_work_ram() const override { return profile_ == BandaiProfile::Jump2; }
    std::size_t legacy_work_ram_size(const RomHeader& header) const override {
        return legacy_work_ram() ? Mapper::legacy_work_ram_size(header) : 0;
    }
    bool irq() const override { return irq_; }

    const Peripheral* peripheral(PeripheralKind kind) const override {
        return datach() && kind == PeripheralKind::BarcodeReader ? &barcode_ : nullptr;
    }

    CpuBusValue cpu_peek(std::uint16_t a, CpuBusValue mapped) const override {
        if (a < 0x6000 || a >= 0x8000 || !primary_) return mapped;
        const auto serial = primary_.released() && child_.released() && sda_ ? 0x10 : 0;
        return {std::uint8_t(serial | barcode_.output()), std::uint8_t(datach() ? 0x18 : 0x10)};
    }

    void ppu_bus(const PpuBusEvent& event, CartridgeMemory& memory) override {
        if (unbanked_chr()) {
            ppu_slot_ = (event.address >> 10) & 3;
            child_.pins(child_clock(), sda_, memory);
        }
    }

    void write_memory_register(std::uint16_t a, std::uint8_t value, std::uint64_t, CartridgeMemory& memory) override {
        const bool low = a < 0x8000;
        if (low ? a < 0x6000 || (profile_ != BandaiProfile::Fcg && profile_ != BandaiProfile::Legacy)
                : profile_ == BandaiProfile::Fcg) return;
        auto& target = low ? irq_counter_ : irq_latch_;
        const auto reg = a & 15;
        switch (reg) {
        case 8: prg_ = value & 15; break;
        case 9: {
            constexpr Mirror modes[]{Mirror::Vertical, Mirror::Horizontal, Mirror::Lower, Mirror::Upper};
            mirror_ = modes[value & 3];
            break;
        }
        case 10:
            if (!low) irq_counter_ = irq_latch_;
            irq_enabled_ = value & 1;
            irq_ = irq_enabled_ && !irq_counter_;
            break;
        case 11: target = (target & 0xff00) | value; break;
        case 12: target = (target & 0xff) | (value << 8); break;
        case 13:
            if (profile_ == BandaiProfile::Jump2) ram_enabled_ = value & 0x20;
            else if (!low && primary_) {
                sda_ = value & 0xc0;
                primary_.pins(value & 0x20, sda_, memory);
                child_.pins(child_clock(), sda_, memory);
            }
            break;
        default:
            if (reg < (unbanked_chr() ? 4 : 8)) {
                chr_[reg] = value;
                if (reg == ppu_slot_) child_.pins(child_clock(), sda_, memory);
            }
            break;
        }
    }

    void clock_m2(std::uint64_t) override {
        if (irq_enabled_ && irq_counter_-- == 0) irq_ = true;
        primary_.clock();
        child_.clock();
        if (datach()) barcode_.clock();
    }

private:
    bool datach() const { return profile_ == BandaiProfile::Datach; }
    bool unbanked_chr() const { return profile_ == BandaiProfile::Jump2 || datach(); }
    bool child_clock() const { return chr_[ppu_slot_] & 8; }

    void sync_state(StateArchive& state) override {
        state.fields(prg_, ppu_slot_, chr_, mirror_, irq_counter_, irq_latch_, irq_enabled_, irq_, ram_enabled_, sda_);
        if (primary_) primary_.sync(state);
        if (child_) child_.sync(state);
        state.valid &= prg_ <= 15 && ppu_slot_ <= 3 && mirror_ >= Mirror::Horizontal && mirror_ <= Mirror::Four;
    }

    static constexpr auto serial_region = static_cast<MemoryRegion>(static_cast<unsigned>(MemoryRegion::Board) + 1);
    const BandaiProfile profile_;
    const bool chr_rom_, trainer_;
    const MemoryRegion primary_region_, child_region_;
    SerialEeprom primary_, child_;
    DatachBarcode barcode_;
    Mirror mirror_{};
    std::array<std::uint8_t, 8> chr_{};
    std::uint8_t prg_{}, ppu_slot_{};
    std::uint16_t irq_counter_{}, irq_latch_{};
    bool irq_enabled_{}, irq_{}, ram_enabled_{}, sda_{};
};

}

std::span<const MapperRegistration> bandai_registrations() {
    static constexpr MapperRegistration entries[]{
        {{16, 0}, "Bandai FCG/LZ93D50", make_mapper<Bandai>},
        {{16, 1}, "Bandai LZ93D50 + X24C01", make_mapper<Bandai>},
        {{16, 2}, "Bandai Datach", make_mapper<Bandai>},
        {{16, 3}, "Bandai LZ93D50 + SRAM", make_mapper<Bandai>},
        {{16, 4}, "Bandai FCG-1/2", make_mapper<Bandai>},
        {{16, 5}, "Bandai LZ93D50", make_mapper<Bandai>},
        {{153, 0}, "Bandai LZ93D50 + SRAM", make_mapper<Bandai>},
        {{157, 0}, "Bandai Datach", make_mapper<Bandai>},
        {{159, 0}, "Bandai LZ93D50 + X24C01", make_mapper<Bandai>},
    };
    return entries;
}

}
