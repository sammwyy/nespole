#include "nes/board.hpp"
#include "nes/fds_prg.hpp"
#include "nes/mapper_registry.hpp"
#include "nes/state_archive.hpp"

namespace nespole::nes {
namespace {

template<class Board>
class LowPrgMapper : public CloneableMapper<Board> {
public:
    using CloneableMapper<Board>::CloneableMapper;

    MemoryMapping cpu_mapping(std::uint16_t address, const CartridgeMemory& memory,
                              MemoryOperation operation) const override {
        if (address >= 0x6000 && address < 0x8000)
            return {MemoryRegion::PrgRom, this->prg_index(address) % this->prg_size_, MemoryAccess::Read};
        return Mapper::cpu_mapping(address, memory, operation);
    }

    std::optional<std::size_t> fixed_prg_ram_size() const override { return 0; }
};

class Mapper40 final : public LowPrgMapper<Mapper40> {
public:
    using LowPrgMapper::LowPrgMapper;

    void power() override {
        prg_ = outer_ = 0;
        timer_ = {};
    }

    std::size_t prg_index(std::uint16_t address) const override {
        if (nrom_mode()) {
            if (outer_ & 0x10) return bank_index(2 | ((outer_ >> 6) & 1), 0x8000, address);
            return bank_index(4 | ((outer_ >> 5) & 3), 0x4000, address);
        }
        const std::array banks{6, 4, 5, int(prg_), 7};
        return bank_index(banks[(address - 0x6000) >> 13], 0x2000, address);
    }

    MemoryMapping cpu_mapping(std::uint16_t address, const CartridgeMemory& memory,
                              MemoryOperation operation) const override {
        if (nrom_mode() && address < 0x8000) return {};
        return LowPrgMapper::cpu_mapping(address, memory, operation);
    }

    std::size_t chr_index(std::uint16_t address) const override {
        return bank_index((outer_ >> 1) & 3, 0x2000, address);
    }

    Mirror mirror() const override { return submapper_ == 1 ? hv_mirror(outer_) : initial_mirror_; }

    void write_prg(std::uint16_t address, std::uint8_t value, std::uint64_t) override {
        switch (address & 0xe000) {
        case 0x8000: timer_.enable(false); break;
        case 0xa000: timer_.enable(true); break;
        case 0xc000: if (submapper_ == 1) outer_ = address & 0x7f; break;
        case 0xe000: prg_ = value & 7; break;
        }
    }

    void clock_m2(std::uint64_t) override { timer_.clock(); }
    bool irq() const override { return timer_.pending(); }

private:
    bool nrom_mode() const { return outer_ & 8; }

    void sync_state(StateArchive& state) override {
        state.fields(prg_, outer_);
        timer_.sync(state);
        state.valid &= prg_ < 8 && outer_ < 0x80 && (submapper_ == 1 || outer_ == 0);
    }

    std::uint8_t prg_{};
    std::uint16_t outer_{};
    M2Irq<0x1000, 0x2000> timer_;
};

class Mapper42 final : public LowPrgMapper<Mapper42> {
public:
    explicit Mapper42(const RomHeader& header)
        : LowPrgMapper(header), ks018_(submapper_ == 2 ||
              (!header.chr_rom_size && header.prg_rom_size > 0x20000)) {}

    bool accepts_memory_layout(const RomHeader& header) const override {
        if (ks018_ && (header.chr_rom_size || header.prg_rom_size <= 0x20000)) return false;
        return header.prg_rom_size >= 0x8000 && Mapper::accepts_memory_layout(header);
    }

    void power() override {
        prg_ = ks018_ ? 3 : 0;
        chr_ = select_ = 0;
        horizontal_ = !ks018_ && initial_mirror_ == Mirror::Horizontal;
        timer_ = {};
    }

    std::size_t prg_index(std::uint16_t address) const override {
        if (address < 0x8000) return bank_index(prg_, 0x2000, address);
        return prg_size_ - 0x8000 + (address & 0x7fff);
    }

    std::size_t chr_index(std::uint16_t address) const override {
        return bank_index(chr_, 0x2000, address);
    }

    Mirror mirror() const override { return hv_mirror(horizontal_); }

    bool cpu_write(std::uint16_t address, std::uint8_t value, std::uint64_t) override {
        if (ks018_ && address == 0x4025) {
            horizontal_ = value & 8;
            return true;
        }
        return false;
    }

    void write_prg(std::uint16_t address, std::uint8_t value, std::uint64_t) override {
        if (ks018_) {
            if ((address & 0xe000) == 0x8000) {
                if (!(address & 1)) select_ = value & 7;
                else if (select_ == 5) prg_ = (value >> 1) & 15;
            }
            return;
        }
        switch (address & 0xe003) {
        case 0x8000: if (!chr_ram_size_) chr_ = value & 15; break;
        case 0xe000: prg_ = value & 15; break;
        case 0xe001: horizontal_ = value & 8; break;
        case 0xe002: timer_.enable(value & 2); break;
        }
    }

    void clock_m2(std::uint64_t) override { timer_.clock(); }
    bool irq() const override { return timer_.pending(); }

private:
    void sync_state(StateArchive& state) override {
        state.fields(prg_, chr_, horizontal_);
        if (ks018_) {
            state.field(select_);
            state.valid &= select_ < 8;
        } else {
            timer_.sync(state);
        }
        state.valid &= prg_ < 16 && chr_ < 16 && (!chr_ram_size_ || !chr_);
    }

    const bool ks018_;
    std::uint8_t prg_{}, chr_{}, select_{};
    bool horizontal_{};
    M2Irq<0x6000, 0x8000> timer_;
};

class Mapper43 final : public LowPrgMapper<Mapper43> {
public:
    using LowPrgMapper::LowPrgMapper;

    bool accepts_memory_layout(const RomHeader& header) const override {
        return header.prg_rom_size >= 0x14000 && Mapper::accepts_memory_layout(header);
    }

    void power() override {
        select_ = 0;
        timer_ = {};
    }

    std::size_t prg_index(std::uint16_t address) const override {
        static constexpr std::array bank_select{4, 3, 4, 4, 4, 7, 5, 6};
        const std::array banks{2, 1, 0, bank_select[select_], 9};
        return bank_index(banks[(address - 0x6000) >> 13], 0x2000, address);
    }

    MemoryMapping cpu_mapping(std::uint16_t address, const CartridgeMemory& memory,
                              MemoryOperation operation) const override {
        if (address >= 0x5000 && address < 0x6000)
            return {MemoryRegion::PrgRom, bank_index(32, 0x800, address), MemoryAccess::Read};
        return LowPrgMapper::cpu_mapping(address, memory, operation);
    }

    bool cpu_write(std::uint16_t address, std::uint8_t value, std::uint64_t) override {
        if (address < 0x4020) return false;
        switch (address & 0x71ff) {
        case 0x4022: select_ = value & 7; return true;
        case 0x4122:
        case 0x8122 & 0x71ff: timer_.enable(value & 1); return true;
        default: return false;
        }
    }

    void clock_m2(std::uint64_t) override { timer_.clock(); }
    bool irq() const override { return timer_.pending(); }

private:
    void sync_state(StateArchive& state) override {
        state.field(select_);
        timer_.sync(state);
        state.valid &= select_ < 8;
    }

    std::uint8_t select_{};
    M2Irq<0x1000> timer_;
};

class Mapper50 final : public LowPrgMapper<Mapper50> {
public:
    using LowPrgMapper::LowPrgMapper;

    void power() override {
        prg_ = 0;
        timer_ = {};
    }

    std::size_t prg_index(std::uint16_t address) const override {
        const std::array banks{15, 8, 9, int(prg_), 11};
        return bank_index(banks[(address - 0x6000) >> 13], 0x2000, address);
    }

    bool cpu_write(std::uint16_t address, std::uint8_t value, std::uint64_t) override {
        if (address < 0x4020 || address >= 0x6000) return false;
        switch (address & 0x4120) {
        case 0x4020: prg_ = (value & 8) | ((value & 1) << 2) | ((value & 6) >> 1); return true;
        case 0x4120: timer_.enable(value & 1); return true;
        default: return false;
        }
    }

    void clock_m2(std::uint64_t) override { timer_.clock(); }
    bool irq() const override { return timer_.pending(); }

private:
    void sync_state(StateArchive& state) override {
        state.field(prg_);
        timer_.sync(state);
        state.valid &= prg_ < 16;
    }

    std::uint8_t prg_{};
    M2Irq<0x1000> timer_;
};

class Mapper55 final : public CloneableMapper<Mapper55> {
public:
    using CloneableMapper::CloneableMapper;

    bool accepts_memory_layout(const RomHeader& header) const override {
        return header.prg_rom_size == 0xc000;
    }

    std::optional<std::size_t> fixed_prg_ram_size() const override { return 0x800; }

    MemoryMapping cpu_mapping(std::uint16_t address, const CartridgeMemory& memory,
                              MemoryOperation operation) const override {
        if (address >= 0x6000 && address < 0x7000)
            return {MemoryRegion::PrgRom, bank_index(16, 0x800, address), MemoryAccess::Read};
        return Mapper::cpu_mapping(address, memory, operation);
    }
};

class Mapper539 final : public CloneableMapper<Mapper539, FdsPrg> {
public:
    using CloneableMapper::CloneableMapper;

    bool accepts_memory_layout(const RomHeader& header) const override {
        return header.prg_rom_size == 0x20000 && !header.chr_rom_size &&
               header.chr_ram_size <= 0x2000 && !header.battery &&
               !header.prg_nvram_size && !header.chr_nvram_size;
    }

    void power() override {
        prg_ = 0;
        horizontal_ = false;
    }

    std::optional<std::size_t> fixed_prg_ram_size() const override { return 0x2000; }
    Mirror mirror() const override { return hv_mirror(horizontal_); }

    MemoryMapping cpu_mapping(std::uint16_t address, const CartridgeMemory& memory,
                              MemoryOperation operation) const override {
        switch (address >> 8) {
        case 0x60: case 0x62: case 0x64: case 0x65:
            return {MemoryRegion::PrgRam, 0x1800u | (address & 0x7ffu), MemoryAccess::ReadWrite};
        case 0x82:
            return {MemoryRegion::PrgRam, 0x1200u | (address & 0xffu), MemoryAccess::ReadWrite};
        default:
            if ((address >= 0xc000 && address < 0xd200) || (address >> 8) == 0xdf)
                return {MemoryRegion::PrgRam, address & 0x1fffu, MemoryAccess::ReadWrite};
            return FdsPrg::cpu_mapping(address, memory, operation);
        }
    }

    std::size_t prg_index(std::uint16_t address) const override {
        const std::array banks{13, 12, int(prg_), 14, 15};
        return bank_index(banks[(address - 0x6000) >> 13], 0x2000, address);
    }

    void write_prg(std::uint16_t address, std::uint8_t value, std::uint64_t) override {
        if ((address & 0xf000) == 0xa000) prg_ = value & 15;
        else if ((address & 0xf025) == 0xf025) horizontal_ = value & 8;
    }

private:
    void sync_state(StateArchive& state) override {
        state.fields(prg_, horizontal_);
        state.valid &= prg_ < 16;
    }

    std::uint8_t prg_{};
    bool horizontal_{};
};

class Mapper354 final : public LowPrgMapper<Mapper354> {
public:
    using LowPrgMapper::LowPrgMapper;

    void power() override { address_ = data_ = 0; }
    void reset() override { power(); }

    std::size_t prg_index(std::uint16_t address) const override {
        const unsigned bank = (data_ & 0x3f) | ((address_ & 0x10) << 2) |
                              (submapper_ == 1 ? (address_ >> 5) & 0x80 : 0);
        const unsigned bank_8k = bank << 1 | data_ >> 7;
        const bool upper = address & 0x4000;
        switch (mode()) {
        case 0: case 4: return bank_index((bank & ~1u) | upper, 0x4000, address);
        case 1: return bank_index(upper ? bank | 7 : bank, 0x4000, address);
        case 2: case 6: return bank_index(bank_8k, 0x2000, address);
        case 5:
            if (address < 0x8000) return bank_index(bank_8k, 0x2000, address);
            return bank_index((bank & ~1u) | 6 | upper, 0x4000, address);
        default: return bank_index(bank, 0x4000, address);
        }
    }

    MemoryMapping cpu_mapping(std::uint16_t address, const CartridgeMemory& memory,
                              MemoryOperation operation) const override {
        if (mode() != 5 && address < 0x8000) return {};
        return LowPrgMapper::cpu_mapping(address, memory, operation);
    }

    MemoryMapping chr_mapping(std::uint16_t address, const CartridgeMemory& memory,
                              MemoryOperation operation) const override {
        auto mapping = Mapper::chr_mapping(address, memory, operation);
        if (address_ & 8) mapping.access = MemoryAccess::Read;
        return mapping;
    }

    Mirror mirror() const override { return hv_mirror(data_ >> 6); }

    void write_prg(std::uint16_t address, std::uint8_t value, std::uint64_t) override {
        if (address < (submapper_ == 1 ? 0xe000 : 0xf000)) return;
        address_ = address & 0x101f;
        data_ = value;
    }

private:
    unsigned mode() const { return address_ & 7; }

    void sync_state(StateArchive& state) override {
        state.fields(address_, data_);
        state.valid &= !(address_ & ~0x101f);
    }

    std::uint16_t address_{};
    std::uint8_t data_{};
};

class Mapper368 final : public LowPrgMapper<Mapper368> {
public:
    using LowPrgMapper::LowPrgMapper;

    bool accepts_memory_layout(const RomHeader& header) const override {
        return header.prg_rom_size >= 0x12000 && Mapper::accepts_memory_layout(header);
    }

    void power() override {
        select_ = latch_ = 0;
        timer_ = {};
    }

    std::size_t prg_index(std::uint16_t address) const override {
        static constexpr std::array bank_select{4, 3, 5, 3, 6, 3, 7, 3};
        const std::array banks{2, 1, 0, bank_select[select_], 8};
        return bank_index(banks[(address - 0x6000) >> 13], 0x2000, address);
    }

    CpuBusValue cpu_peek(std::uint16_t address, CpuBusValue mapped) const override {
        if ((address & 0xf1ff) != 0x4122) return mapped;
        return {std::uint8_t(0x8a | latch_), 0xff};
    }

    bool cpu_write(std::uint16_t address, std::uint8_t value, std::uint64_t) override {
        switch (address & 0xf1ff) {
        case 0x4022: select_ = value & 7; return true;
        case 0x4122:
            latch_ = value & 0x35;
            timer_.enable(value & 1);
            return true;
        default: return false;
        }
    }

    void clock_m2(std::uint64_t) override { timer_.clock(); }
    bool irq() const override { return timer_.pending(); }

private:
    void sync_state(StateArchive& state) override {
        state.fields(select_, latch_);
        timer_.sync(state);
        state.valid &= select_ < 8 && !(latch_ & ~0x35);
    }

    std::uint8_t select_{}, latch_{};
    M2Irq<0x1000> timer_;
};

class Mapper402 final : public CloneableMapper<Mapper402> {
public:
    using CloneableMapper::CloneableMapper;

    void power() override { latch_ = 0; }
    void reset() override { power(); }
    std::optional<std::size_t> fixed_prg_ram_size() const override { return 0; }

    std::size_t prg_index(std::uint16_t address) const override {
        const unsigned bank = latch_ & 0x1f;
        if (latch_ & 0x40) return bank_index(bank, 0x4000, address);
        return bank_index((bank & ~1u) | ((address >> 14) & 1), 0x4000, address);
    }

    MemoryMapping cpu_mapping(std::uint16_t address, const CartridgeMemory& memory,
                              MemoryOperation operation) const override {
        if (address >= 0x6000 && address < 0x8000) {
            if (!(latch_ & 0x800)) return {};
            return {MemoryRegion::PrgRom, prg_index(address | 0xe000) % prg_size_, MemoryAccess::Read};
        }
        return Mapper::cpu_mapping(address, memory, operation);
    }

    MemoryMapping chr_mapping(std::uint16_t address, const CartridgeMemory& memory,
                              MemoryOperation operation) const override {
        auto mapping = Mapper::chr_mapping(address, memory, operation);
        if (!(latch_ & 0x400)) mapping.access = MemoryAccess::Read;
        return mapping;
    }

    Mirror mirror() const override { return hv_mirror(latch_ >> 7); }
    void write_prg(std::uint16_t address, std::uint8_t, std::uint64_t) override { latch_ = address & 0xcdf; }

private:
    void sync_state(StateArchive& state) override {
        state.field(latch_);
        state.valid &= !(latch_ & ~0xcdf);
    }

    std::uint16_t latch_{};
};

class Mapper415 final : public LowPrgMapper<Mapper415> {
public:
    using LowPrgMapper::LowPrgMapper;

    bool accepts_memory_layout(const RomHeader& header) const override {
        return header.prg_rom_size >= 0x8000 && Mapper::accepts_memory_layout(header);
    }

    void power() override { latch_ = 0; }

    std::size_t prg_index(std::uint16_t address) const override {
        if (address < 0x8000) return bank_index(latch_ & 15, 0x2000, address);
        return prg_size_ - 0x8000 + (address & 0x7fff);
    }

    Mirror mirror() const override { return hv_mirror(latch_ >> 4); }
    void write_prg(std::uint16_t, std::uint8_t value, std::uint64_t) override { latch_ = value & 0x1f; }

private:
    void sync_state(StateArchive& state) override {
        state.field(latch_);
        state.valid &= latch_ < 0x20;
    }

    std::uint8_t latch_{};
};

class Mapper538 final : public LowPrgMapper<Mapper538> {
public:
    using LowPrgMapper::LowPrgMapper;

    bool accepts_memory_layout(const RomHeader& header) const override {
        return header.prg_rom_size >= 0x20000 && Mapper::accepts_memory_layout(header);
    }

    void power() override { bank_ = 0; }

    std::size_t prg_index(std::uint16_t address) const override {
        const unsigned low = (bank_ & 1) && !(bank_ & 8) ? 10u : bank_ & ~1u;
        const std::array banks{bank_ | 1u, low, 13u, 14u, 15u};
        return bank_index(banks[(address - 0x6000) >> 13], 0x2000, address);
    }

    Mirror mirror() const override { return Mirror::Vertical; }

    void write_prg(std::uint16_t address, std::uint8_t value, std::uint64_t) override {
        if ((address & 0xe000) == 0xc000) bank_ = value & 15;
    }

private:
    void sync_state(StateArchive& state) override {
        state.field(bank_);
        state.valid &= bank_ < 16;
    }

    std::uint8_t bank_{};
};

}

std::span<const MapperRegistration> fds_port_registrations() {
    static constexpr MapperRegistration entries[]{
        {{40, 0}, "NTDEC 2722", make_mapper<Mapper40>},
        {{40, 1}, "NTDEC 2752", make_mapper<Mapper40>},
        {{42, 0}, "Mapper 42 FDS conversion", make_mapper<Mapper42>},
        {{42, 2}, "Kaiser KS-018", make_mapper<Mapper42>},
        {{43, 0}, "TONY-I / YS-612", make_mapper<Mapper43>},
        {{50, 0}, "N-32", make_mapper<Mapper50>},
        {{55, 0}, "BTL-MARIO1-MALEE2", make_mapper<Mapper55>},
        {{354, 0}, "FAM250 / 810139C", make_mapper<Mapper354>},
        {{354, 1}, "810331C / SCHI-24", make_mapper<Mapper354>},
        {{368, 0}, "Yung-08", make_mapper<Mapper368>},
        {{402, 0}, "J-2282", make_mapper<Mapper402>},
        {{415, 0}, "0353", make_mapper<Mapper415>},
        {{538, 0}, "60-1064-16L", make_mapper<Mapper538>},
        {{539, 0}, "Kid Icarus FDS conversion", make_mapper<Mapper539>},
    };
    return entries;
}

}
