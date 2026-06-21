#include "nes/mmc3.hpp"
#include "nes/board.hpp"
#include "nes/mapper_registry.hpp"
#include "nes/state_archive.hpp"

namespace nespole::nes {
namespace {

enum class Multicart { Mapper37, Mapper47 };

template<Multicart Board>
class Mmc3Multicart final : public CloneableMapper<Mmc3Multicart<Board>, Mmc3> {
    static constexpr unsigned outer_mask = Board == Multicart::Mapper37 ? 7 : 1;

public:
    using CloneableMapper<Mmc3Multicart<Board>, Mmc3>::CloneableMapper;

    void power() override {
        Mmc3::power();
        outer_ = 0;
    }

    void reset() override { outer_ = 0; }
    bool legacy_work_ram() const override { return false; }

    std::size_t prg_index(std::uint16_t a) const override {
        const auto bank = this->prg_bank(a, 0x3f);
        if constexpr (Board == Multicart::Mapper37) {
            const unsigned a17 = (outer_ & 4) << 2;
            const unsigned a16 = (outer_ & 3) == 3 ? 8 : (outer_ & 4) ? bank & 8 : 0;
            return bank_index(a17 | a16 | (bank & 7), 0x2000, a);
        } else {
            return bank_index((outer_ << 4) | (bank & 0x0f), 0x2000, a);
        }
    }

    std::size_t chr_index(std::uint16_t a) const override {
        const unsigned block = Board == Multicart::Mapper37 ? outer_ >> 2 : outer_;
        return bank_index((block << 7) | (this->chr_bank(a) & 0x7f), 0x400, a);
    }

    MemoryMapping cpu_mapping(std::uint16_t a, const CartridgeMemory& memory, MemoryOperation op) const override {
        return a < 0x8000 ? MemoryMapping{} : Mmc3::cpu_mapping(a, memory, op);
    }

    void write_memory_register(std::uint16_t a, std::uint8_t value, std::uint64_t cycle,
                               CartridgeMemory& memory) override {
        if (a >= 0x6000 && a < 0x8000) {
            if (this->ram_enabled() && !this->ram_write_protected()) outer_ = value & outer_mask;
        } else {
            Mmc3::write_memory_register(a, value, cycle, memory);
        }
    }

protected:
    void sync_state(StateArchive& state) override {
        Mmc3::sync_state(state);
        state.field(outer_);
        state.valid &= outer_ <= outer_mask;
    }

private:
    std::uint8_t outer_{};
};

class SuperBig7 final : public CloneableMapper<SuperBig7, Mmc3> {
public:
    using CloneableMapper::CloneableMapper;

    void power() override {
        Mmc3::power();
        reset();
    }

    void reset() override { block_ = 0; }

    std::size_t prg_index(std::uint16_t a) const override {
        return bank_index((block_ << 4) | (prg_bank(a, 0x3f) & (block_ == 6 ? 0x1f : 0x0f)), 0x2000, a);
    }

    std::size_t chr_index(std::uint16_t a) const override {
        return bank_index((block_ << 7) | (chr_bank(a) & (block_ == 6 ? 0xff : 0x7f)), 0x400, a);
    }

    void write_prg(std::uint16_t a, std::uint8_t value, std::uint64_t cycle) override {
        if ((a & 0xe001) == 0xa001) block_ = std::min(value & 7, 6);
        Mmc3::write_prg(a, value, cycle);
    }

protected:
    void sync_state(StateArchive& state) override {
        Mmc3::sync_state(state);
        state.field(block_);
        state.valid &= block_ <= 6;
    }

private:
    std::uint8_t block_{};
};

enum class Ga23cBoard { Standard, Rockman, Sfc12, Sfc13, Jy302 };

template<Ga23cBoard Board>
class Ga23c final : public CloneableMapper<Ga23c<Board>, Mmc3> {
    static constexpr bool rockman = Board == Ga23cBoard::Rockman;
    using IrqRevision = Mmc3::IrqRevision;
    static constexpr unsigned chr_ram_bit = Board == Ga23cBoard::Sfc12 ? 0x20 :
                                           Board == Ga23cBoard::Jy302 ? 0x40 : 0;
public:
    explicit Ga23c(const RomHeader& header)
        : CloneableMapper<Ga23c<Board>, Mmc3>(header, rockman ? IrqRevision::Ax5202p : IrqRevision::Standard),
          chr_ram_(header.chr_ram_size), chr_nvram_(header.chr_nvram_size) {
        this->set_dip(8);
        if constexpr (rockman) {
            if (this->initial_mirror_ == Mirror::Four) this->initial_mirror_ = Mirror::Vertical;
            if (!header.chr_rom_size && !chr_ram_ && !chr_nvram_) chr_ram_ = 0x2000;
        }
    }

    void power() override {
        Mmc3::power();
        reset();
    }

    void reset() override {
        outer_ = {0, 0, 0x0f, 0};
        next_ = 0;
    }

    unsigned dip_count() const override { return Board == Ga23cBoard::Jy302 ? 0 : 4; }

    std::size_t prg_index(std::uint16_t a) const override {
        const unsigned base = outer_[1] | (rockman ? 0 : (outer_[2] & 0xc0) << 2);
        const unsigned mask = ~outer_[3] & 0x3f;
        if constexpr (Board == Ga23cBoard::Sfc13) {
            if (outer_[2] & 0x20) {
                // The MMC3 sees A14 low; the board drives PRG A14 directly from CPU A14.
                const auto bank = base | (this->prg_bank(a & ~0x4000, 0x3f) & mask);
                return bank_index((bank & ~2u) | ((a >> 13) & 2), 0x2000, a);
            }
        }
        return bank_index(base | (this->prg_bank(a, 0x3f) & mask), 0x2000, a);
    }

    std::size_t chr_index(std::uint16_t a) const override {
        if constexpr (Board == Ga23cBoard::Standard) {
            if (this->chr_ram_size_ == 0x2000) return a;
        }
        constexpr unsigned base_mask = rockman ? 0x10 : Board == Ga23cBoard::Sfc13 ? 0xd0 : 0xf0 & ~chr_ram_bit;
        const unsigned base = outer_[0] | ((outer_[2] & base_mask) << 4);
        const unsigned mask = 0xffu >> (15 - (outer_[2] & 0x0f));
        return bank_index(base | (this->chr_bank(a) & mask), 0x400, a);
    }

    void configure_memory(CartridgeMemory& memory) const override {
        Mmc3::configure_memory(memory);
        if constexpr (rockman) {
            const auto size = chr_ram_ + chr_nvram_;
            if (size < 0x2000) memory.add_board_region(MemoryRegion::Board, 0x2000 - size, false);
        } else if constexpr (chr_ram_bit) {
            const auto size = memory.bytes(MemoryRegion::ChrRam).size() + memory.bytes(MemoryRegion::ChrNvram).size();
            if (size < 0x2000) memory.add_board_region(MemoryRegion::Board, 0x2000 - size, false);
        }
    }

    MemoryMapping chr_mapping(std::uint16_t a, const CartridgeMemory& memory, MemoryOperation op) const override {
        if constexpr (rockman) {
            if (!(outer_[2] & 0x20)) return rockman_ram_mapping(a & 0x1fff);
        } else if constexpr (chr_ram_bit) {
            if (outer_[2] & chr_ram_bit) {
                std::size_t offset = a & 0x1fff;
                for (auto region : {MemoryRegion::ChrRam, MemoryRegion::ChrNvram, MemoryRegion::Board}) {
                    const auto size = memory.bytes(region).size();
                    if (offset < size) return {region, offset, MemoryAccess::ReadWrite};
                    offset -= size;
                }
                return {};
            }
        }
        return Mmc3::chr_mapping(a, memory, op);
    }

    Mirror mirror() const override {
        if constexpr (rockman) {
            if (outer_[2] & 0x40) return Mirror::Four;
        }
        return Mmc3::mirror();
    }

    MemoryMapping nametable_mapping(std::uint16_t a, MemoryOperation op) const override {
        if constexpr (rockman) {
            // Four-screen mode maps the first half of the same chip used for CHR RAM.
            if (outer_[2] & 0x40) return rockman_ram_mapping(a & 0x0fff);
        }
        return Mmc3::nametable_mapping(a, op);
    }

    CpuBusValue cpu_peek(std::uint16_t a, CpuBusValue mapped) const override {
        if constexpr (Board != Ga23cBoard::Jy302) {
            if ((a & 0xf000) == 0x5000 && this->dip_value() < 8)
                return {std::uint8_t((a >> (this->dip_value() + 4)) & 1), 1};
        }
        return mapped;
    }

    MemoryMapping cpu_mapping(std::uint16_t a, const CartridgeMemory& memory, MemoryOperation op) const override {
        if (a >= 0x8000 && !prg_selected()) return {};
        if ((a & 0xf001) == 0x6000 && op == MemoryOperation::Write && !(outer_[3] & 0x40)) return {};
        return Mmc3::cpu_mapping(a, memory, op);
    }

    void write_memory_register(std::uint16_t a, std::uint8_t value, std::uint64_t cycle,
                               CartridgeMemory& memory) override {
        switch (a & 0xf001) {
        case 0x6000:
            if (!(outer_[3] & 0x40)) {
                outer_[next_] = value;
                next_ = (next_ + 1) & 3;
            }
            return;
        case 0x6001: reset(); return;
        default: Mmc3::write_memory_register(a, value, cycle, memory);
        }
    }

protected:
    void sync_state(StateArchive& state) override {
        Mmc3::sync_state(state);
        state.fields(outer_, next_);
        state.valid &= next_ < outer_.size();
    }

private:
    bool prg_selected() const {
        if constexpr (Board == Ga23cBoard::Jy302) return true;
        // DIP positions 0–7 drive the menu input; 8–12 select the PRG /CE wiring.
        switch (this->dip_value()) {
        case 9: return !(outer_[1] & 0x80);
        case 10: return rockman || !(outer_[2] & 0x40);
        case 11: return !(outer_[1] & 0x40);
        case 12: return Board != Ga23cBoard::Standard || !(outer_[2] & 0x20);
        default: return true;
        }
    }

    MemoryMapping rockman_ram_mapping(std::size_t offset) const {
        if (offset < chr_ram_) return {MemoryRegion::ChrRam, offset, MemoryAccess::ReadWrite};
        offset -= chr_ram_;
        if (offset < chr_nvram_) return {MemoryRegion::ChrNvram, offset, MemoryAccess::ReadWrite};
        return {MemoryRegion::Board, offset - chr_nvram_, MemoryAccess::ReadWrite};
    }

    std::size_t chr_ram_, chr_nvram_;
    std::array<std::uint8_t, 4> outer_{0, 0, 0x0f, 0};
    std::uint8_t next_{};
};

enum class OuterLatch { Hik4, Jc016, AddressJc016 };

template<OuterLatch Board>
class Mmc3OuterLatch final : public CloneableMapper<Mmc3OuterLatch<Board>, Mmc3> {
public:
    using CloneableMapper<Mmc3OuterLatch<Board>, Mmc3>::CloneableMapper;

    void power() override {
        Mmc3::power();
        reset();
    }

    void reset() override { outer_ = 0; }
    bool legacy_work_ram() const override { return false; }
    unsigned dip_count() const override { return Board == OuterLatch::Hik4 ? 0 : 1; }

    std::size_t prg_index(std::uint16_t a) const override {
        const auto bank = this->prg_bank(a, 0x3f);
        if constexpr (Board == OuterLatch::Hik4) {
            if (!(outer_ & 1)) return bank_index((outer_ >> 4) & 3, 0x8000, a);
            return bank_index(((outer_ & 0xc0) >> 2) | (bank & 0x0f), 0x2000, a);
        } else {
            return bank_index((outer_ << 4) | (bank & (outer_ & 2 ? 0x0f : 0x1f)), 0x2000, a);
        }
    }

    std::size_t chr_index(std::uint16_t a) const override {
        const auto bank = this->chr_bank(a);
        if constexpr (Board == OuterLatch::Hik4)
            return bank_index(((outer_ & 0xc0) << 1) | (bank & 0x7f), 0x400, a);
        else
            return bank_index((outer_ << 7) | (bank & (outer_ & 2 ? 0x7f : 0xff)), 0x400, a);
    }

    MemoryMapping cpu_mapping(std::uint16_t a, const CartridgeMemory& memory, MemoryOperation op) const override {
        return a < 0x8000 ? MemoryMapping{} : Mmc3::cpu_mapping(a, memory, op);
    }

    void write_memory_register(std::uint16_t a, std::uint8_t value, std::uint64_t cycle,
                               CartridgeMemory& memory) override {
        if (a >= 0x6000 && a < 0x8000) {
            if constexpr (Board == OuterLatch::Hik4) {
                if (this->ram_enabled() && !this->ram_write_protected()) outer_ = value & 0xf1;
            } else {
                outer_ = (Board == OuterLatch::AddressJc016 ? a : value) & 3;
                if ((outer_ & 1) && this->dip_value()) outer_ |= 2;
            }
        } else {
            Mmc3::write_memory_register(a, value, cycle, memory);
        }
    }

protected:
    void sync_state(StateArchive& state) override {
        Mmc3::sync_state(state);
        state.field(outer_);
        if constexpr (Board == OuterLatch::Hik4) state.valid &= !(outer_ & 0x0e);
        else state.valid &= outer_ < 4;
    }

private:
    std::uint8_t outer_{};
};

class Realtec8213 final : public CloneableMapper<Realtec8213, Mmc3> {
public:
    using CloneableMapper::CloneableMapper;

    void power() override {
        Mmc3::power();
        reset();
    }

    void reset() override { outer_ = 0; }

    std::size_t prg_index(std::uint16_t a) const override {
        const unsigned mask = outer_ & 0x08 ? 0x0f : 0x1f;
        const unsigned base = (outer_ & 7) << 4;
        return bank_index((base & ~mask) | (prg_bank(a, 0x3f) & mask), 0x2000, a);
    }

    std::size_t chr_index(std::uint16_t a) const override {
        const unsigned mask = outer_ & 0x40 ? 0x7f : 0xff;
        const unsigned base = submapper_ == 14 ? ((outer_ & 0x10) << 3) | ((outer_ & 6) << 7) :
                                                ((outer_ & 0x30) << 3) | ((outer_ & 4) << 7);
        return bank_index((base & ~mask) | (chr_bank(a) & mask), 0x400, a);
    }

    MemoryMapping chr_mapping(std::uint16_t a, const CartridgeMemory& memory, MemoryOperation op) const override {
        if ((submapper_ == 13 && (outer_ & 3) == 3) || (submapper_ == 14 && (outer_ & 0x20))) {
            const auto ram = memory.bytes(MemoryRegion::ChrRam).size();
            const auto nvram = memory.bytes(MemoryRegion::ChrNvram).size();
            if (ram || nvram) {
                const auto offset = (a & 0x1fff) % (ram + nvram);
                return offset < ram ? MemoryMapping{MemoryRegion::ChrRam, offset, MemoryAccess::ReadWrite} :
                     MemoryMapping{MemoryRegion::ChrNvram, offset - ram, MemoryAccess::ReadWrite};
            }
        }
        return Mmc3::chr_mapping(a, memory, op);
    }

    MemoryMapping cpu_mapping(std::uint16_t a, const CartridgeMemory& memory, MemoryOperation op) const override {
        if (a >= 0x6000 && a < 0x8000 && op == MemoryOperation::Write && !(outer_ & 0x80)) return {};
        return Mmc3::cpu_mapping(a, memory, op);
    }

    void write_memory_register(std::uint16_t a, std::uint8_t value, std::uint64_t cycle,
                               CartridgeMemory& memory) override {
        if (a >= 0x6000 && a < 0x8000) {
            if (!(outer_ & 0x80) && ram_enabled() && !ram_write_protected()) outer_ = value;
        } else {
            Mmc3::write_memory_register(a, value, cycle, memory);
        }
    }

protected:
    void sync_state(StateArchive& state) override {
        Mmc3::sync_state(state);
        state.field(outer_);
    }

private:
    std::uint8_t outer_{};
};

class ResetTxrom final : public CloneableMapper<ResetTxrom, Mmc3> {
public:
    using CloneableMapper::CloneableMapper;

    void power() override {
        Mmc3::power();
        game_ = 0;
    }

    void reset() override {
        Mmc3::power();
        game_ = (game_ + 1) & 3;
    }

    std::size_t prg_index(std::uint16_t a) const override {
        const unsigned size = (submapper_ & 1) || (submapper_ == 4 && !game_) ? 32 : 16;
        const unsigned base = submapper_ == 4 && game_ ? (game_ + 1) * 16 : game_ * size;
        return bank_index(base | (prg_bank(a, 0x3f) & (size - 1)), 0x2000, a);
    }

    std::size_t chr_index(std::uint16_t a) const override {
        const unsigned size = submapper_ & 2 ? 256 : 128;
        return bank_index(game_ * size | (chr_bank(a) & (size - 1)), 0x400, a);
    }

protected:
    void sync_state(StateArchive& state) override {
        Mmc3::sync_state(state);
        state.field(game_);
        state.valid &= game_ < 4;
    }

private:
    std::uint8_t game_{};
};

class Txsrom : public CloneableMapper<Txsrom, Mmc3> {
public:
    using CloneableMapper::CloneableMapper;

    MemoryMapping nametable_mapping(std::uint16_t a, MemoryOperation) const override {
        const auto page = chr_bank(a & 0x1fff) >> 7;
        return {MemoryRegion::Ciram, bank_index(page, 0x400, a), MemoryAccess::ReadWrite};
    }
};

class F600 final : public CloneableMapper<F600, Txsrom> {
public:
    explicit F600(const RomHeader& header) : CloneableMapper(header) {
        set_dip(1);
    }

    void power() override {
        Mmc3::power();
        outer_ = 0;
    }

    void reset() override { power(); }

    unsigned dip_count() const override { return 1; }

    std::size_t prg_index(std::uint16_t a) const override {
        const unsigned base = (outer_ & 0x38) << 1;
        const unsigned mask = outer_ & 0x20 ? 0x1f : 0x0f;
        return bank_index(base | (prg_bank(a, 0x3f) & mask), 0x2000, a);
    }

    std::size_t chr_index(std::uint16_t a) const override {
        const unsigned base = (outer_ & 7) << 7;
        const unsigned mask = outer_ & 4 ? 0xff : 0x7f;
        return bank_index(base | (chr_bank(a) & mask), 0x400, a);
    }

    MemoryMapping nametable_mapping(std::uint16_t a, MemoryOperation op) const override {
        return (outer_ & 7) == 1 ? Txsrom::nametable_mapping(a, op) : Mmc3::nametable_mapping(a, op);
    }

    CpuBusValue cpu_peek(std::uint16_t a, CpuBusValue mapped) const override {
        if ((a & 0xf000) == 0x5000) return {std::uint8_t(dip_value() << 7), 0x80};
        return mapped;
    }

    void write_memory_register(std::uint16_t a, std::uint8_t value, std::uint64_t cycle,
                               CartridgeMemory& memory) override {
        if ((a & 0xf000) == 0x5000) outer_ = a & 0x3f;
        else Mmc3::write_memory_register(a, value, cycle, memory);
    }

protected:
    void sync_state(StateArchive& state) override {
        Mmc3::sync_state(state);
        state.field(outer_);
        state.valid &= outer_ < 0x40;
    }

private:
    std::uint8_t outer_{};
};

class Tqrom final : public CloneableMapper<Tqrom, Mmc3> {
public:
    explicit Tqrom(const RomHeader& header)
        : CloneableMapper(header), legacy_(header.format != RomFormat::Nes2) {}

    bool legacy_work_ram() const override { return false; }

    void configure_memory(CartridgeMemory& memory) const override {
        if (legacy_ && !memory.bytes(MemoryRegion::ChrRom).empty())
            memory.add_board_region(MemoryRegion::Board, chr_ram_capacity, false);
    }

    std::size_t chr_index(std::uint16_t a) const override {
        const auto bank = chr_bank(a);
        return bank_index(((bank & 0x80) >> 1) | (bank & 0x3f), 0x400, a);
    }

    MemoryMapping chr_mapping(std::uint16_t a, const CartridgeMemory& memory, MemoryOperation) const override {
        const auto bank = chr_bank(a);
        if (!(bank & 0x40)) {
            const auto size = memory.bytes(MemoryRegion::ChrRom).size();
            return size ? MemoryMapping{MemoryRegion::ChrRom, chr_index(a) % size, MemoryAccess::Read} :
                          MemoryMapping{};
        }

        constexpr std::array ram_regions{MemoryRegion::ChrRam, MemoryRegion::ChrNvram, MemoryRegion::Board};
        std::size_t size{};
        for (auto region : ram_regions) size += memory.bytes(region).size();
        if (!size) return {};
        auto offset = bank_index(bank & 7, 0x400, a) % size;
        for (auto region : ram_regions) {
            const auto region_size = memory.bytes(region).size();
            if (offset < region_size) return {region, offset, MemoryAccess::ReadWrite};
            offset -= region_size;
        }
        return {};
    }

private:
    static constexpr std::size_t chr_ram_capacity = 0x2000;
    bool legacy_;
};

}

std::span<const MapperRegistration> mmc3_board_registrations() {
    static constexpr MapperRegistration entries[]{
        {{37, 0}, "MMC3 multicart (Mario / Tetris / World Cup)", make_mapper<Mmc3Multicart<Multicart::Mapper37>>},
        {{44, 0}, "Super Big 7-in-1", make_mapper<SuperBig7>},
        {{45, 0}, "GA23C", make_mapper<Ga23c<Ga23cBoard::Standard>>},
        {{47, 0}, "MMC3 multicart (Super Spike / World Cup)", make_mapper<Mmc3Multicart<Multicart::Mapper47>>},
        {{49, 0}, "Super HiK 4-in-1", make_mapper<Mmc3OuterLatch<OuterLatch::Hik4>>},
        {{52, 0}, "Realtec 8213", make_mapper<Realtec8213>},
        {{52, 13}, "Realtec 8213 (mixed CHR)", make_mapper<Realtec8213>},
        {{52, 14}, "AB892", make_mapper<Realtec8213>},
        {{118, 0}, "TxSROM", make_mapper<Txsrom>},
        {{119, 0}, "TQROM", make_mapper<Tqrom>},
        {{205, 0}, "JC-016-2", make_mapper<Mmc3OuterLatch<OuterLatch::Jc016>>},
        {{356, 0}, "JY-208", make_mapper<Ga23c<Ga23cBoard::Rockman>>},
        {{367, 0}, "Address-latched 7-in-1", make_mapper<Mmc3OuterLatch<OuterLatch::AddressJc016>>},
        {{370, 0}, "F600", make_mapper<F600>},
        {{372, 0}, "SFC-12", make_mapper<Ga23c<Ga23cBoard::Sfc12>>},
        {{373, 0}, "SFC-13", make_mapper<Ga23c<Ga23cBoard::Sfc13>>},
        {{410, 0}, "JY-302", make_mapper<Ga23c<Ga23cBoard::Jy302>>},
        {{313, 0}, "Reset-TxROM (128 KiB PRG / 128 KiB CHR)", make_mapper<ResetTxrom>},
        {{313, 1}, "Reset-TxROM (256 KiB PRG / 128 KiB CHR)", make_mapper<ResetTxrom>},
        {{313, 2}, "Reset-TxROM (128 KiB PRG / 256 KiB CHR)", make_mapper<ResetTxrom>},
        {{313, 3}, "Reset-TxROM (256 KiB PRG / 256 KiB CHR)", make_mapper<ResetTxrom>},
        {{313, 4}, "Reset-TxROM (mixed PRG sizes)", make_mapper<ResetTxrom>},
    };
    return entries;
}

}
