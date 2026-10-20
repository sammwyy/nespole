#include "nes/board.hpp"
#include "nes/mapper_registry.hpp"
#include "nes/mmc3.hpp"
#include "nes/vrc2_vrc4.hpp"
#include "nes/state_archive.hpp"

namespace nespole::nes {
namespace {

class FpgaMmc3 final : public CloneableMapper<FpgaMmc3, Mmc3> {
public:
    explicit FpgaMmc3(const RomHeader& header, bool txsrom)
        : CloneableMapper(header), txsrom_(txsrom) {}

    Mirror mirror() const override {
        if (txsrom_) return chr_bank(0) & 0x80 ? Mirror::Upper : Mirror::Lower;
        return Mmc3::mirror();
    }

private:
    unsigned prg_register_mask() const override { return 0xff; }

    const bool txsrom_;
};

class Smd172b final : public CloneableMapper<Smd172b> {
public:
    explicit Smd172b(const RomHeader& header) : CloneableMapper(header), header_(header) {
        if (header.format != RomFormat::Nes2 && !header.chr_rom_size) chr_ram_size_ = 0x40000;
    }

    Smd172b(const Smd172b& other)
        : CloneableMapper(other), header_(other.header_), regs_(other.regs_), bank189_(other.bank189_),
          inner_(other.inner_ ? other.inner_->clone() : nullptr) {}

    void power() override { reset(); }

    void reset() override {
        regs_ = {};
        bank189_ = 0;
        inner_.reset();
    }

    bool legacy_work_ram() const override { return true; }

    void configure_memory(CartridgeMemory& memory) const override {
        if (submapper_ == 1 || submapper_ == 2) {
            auto header = header_;
            header.format = RomFormat::Nes2;
            header.mapper = 4;
            header.submapper = 1;
            header.trainer = false;
            Mmc3(header).configure_memory(memory);
        }
    }

    std::size_t prg_index(std::uint16_t a) const override {
        const unsigned base = regs_[1] | (regs_[2] << 8);
        const unsigned slot = (a >> 13) & 3;
        if (!locked()) {
            const unsigned bank = slot < 2 ? base + slot : (submapper_ == 3 ? 0x1c : 0x3c) + slot;
            return bank_index(bank, 0x2000, a);
        }
        const unsigned mask = regs_[3] ^ (submapper_ == 2 ? 0 : 0xff);
        const auto bank = mode() == 0x0f ? (bank189_ << 2) | slot :
                          inner_ ? inner_->prg_index(a) >> 13 : slot;
        return bank_index((base & ~mask) | (bank & mask), 0x2000, a);
    }

    std::size_t chr_index(std::uint16_t a) const override {
        const unsigned base = (regs_[6] & 0x1f) << 3;
        if (!inner_ || (multimode() && (mode() == 0 || mode() == 2 || mode() == 4)))
            return bank_index(base | (a >> 10), 0x400, a);
        const unsigned size = (regs_[4] >> 4) & 3;
        unsigned mask = size < 2 ? 0xff : size == 2 ? 0x7f : 0x1f;
        if (multimode() && mode() == 0x0e) mask &= 0x7f;
        const auto bank = inner_->chr_index(a) >> 10;
        return bank_index((base & ~mask) | (bank & mask), 0x400, a);
    }

    Mirror mirror() const override {
        return uses_supervisor_mirror() ? hv_mirror(regs_[4] ^ 1) : inner_->mirror();
    }

    MemoryMapping nametable_mapping(std::uint16_t a, MemoryOperation op) const override {
        if (multimode() && inner_ && mode() == 0x10) return inner_->nametable_mapping(a, op);
        return Mapper::nametable_mapping(a, op);
    }

    MemoryMapping chr_mapping(std::uint16_t a, const CartridgeMemory& memory, MemoryOperation op) const override {
        auto mapping = Mapper::chr_mapping(a, memory, op);
        if ((regs_[5] & 4) && mapping.access == MemoryAccess::ReadWrite) mapping.access = MemoryAccess::Read;
        return mapping;
    }

    MemoryMapping cpu_mapping(std::uint16_t a, const CartridgeMemory& memory, MemoryOperation op) const override {
        if (a >= 0x8000) return Mapper::cpu_mapping(a, memory, op);
        if (a < 0x6000 || !uses_wram()) return {};
        if (multimode() && mode() == 0x0a) return inner_->cpu_mapping(a, memory, op);
        if (!inner_->ram_enabled()) return {};

        const auto access = inner_->ram_write_protected() ? MemoryAccess::Read : MemoryAccess::ReadWrite;
        constexpr std::array regions{MemoryRegion::PrgNvram, MemoryRegion::PrgRam, MemoryRegion::TrainerRam};
        std::size_t size = 0;
        for (const auto region : regions) size += memory.bytes(region).size();
        if (!size) return {};
        auto offset = bank_index(regs_[5] & 3, 0x2000, a) % size;
        for (const auto region : regions) {
            const auto length = memory.bytes(region).size();
            if (offset < length) return {region, offset, access};
            offset -= length;
        }
        return {};
    }

    void write_memory_register(std::uint16_t a, std::uint8_t value, std::uint64_t cycle,
                               CartridgeMemory& memory) override {
        if (!locked() && (a & 0xf000) == 0x5000) {
            const unsigned reg = a & 7;
            if (reg < regs_.size()) regs_[reg] = value;
            if (locked()) select_inner();
        } else if (inner_) {
            if (multimode() && mode() == 0x0f) {
                if ((a & 0xe100) == 0x4100) bank189_ = (value >> 4) & 3;
                else if (a >= 0x6000 && a < 0x8000) bank189_ = a & 3;
            }
            inner_->write_memory_register(a, value, cycle, memory);
        }
    }

    void chr_read(std::uint16_t a) override { if (inner_) inner_->chr_read(a); }
    void ppu_bus(const PpuBusEvent& event) override { if (inner_) inner_->ppu_bus(event); }
    void clock_m2(std::uint64_t cycle) override { if (inner_) inner_->clock_m2(cycle); }
    bool irq() const override { return inner_ && inner_->irq(); }
    float sample_audio() override { return inner_ ? inner_->sample_audio() : 0.f; }

private:
    bool locked() const { return regs_[0] & 0x80; }
    unsigned mode() const { return regs_[0] & 0x1f; }
    bool multimode() const { return submapper_ == 1 || submapper_ == 2; }

    bool uses_wram() const {
        if (!inner_) return false;
        if (!multimode()) return submapper_ == 0;
        switch (mode()) {
        case 0x01: case 0x05: case 0x06: case 0x07: case 0x0a: case 0x0d:
        case 0x0e: case 0x10: case 0x12: case 0x15: case 0x18: return true;
        default: return false;
        }
    }

    bool uses_supervisor_mirror() const {
        if (!inner_) return true;
        return multimode() && (mode() <= 3 ? mode() != 1 : mode() == 8);
    }

    void select_inner() {
        auto header = header_;
        header.format = RomFormat::Nes2;
        header.prg_rom_size = 0x200000;
        header.submapper = 0;
        header.nametable_layout = (regs_[4] & 1) ? NametableLayout::Vertical : NametableLayout::Horizontal;
        if (submapper_ == 0 && mode() == 1) {
            header.mapper = 1;
            header.prg_rom_size = 0x40000;
        } else if (submapper_ == 3 && mode() == 1) {
            header.mapper = 65;
        } else if (multimode()) {
            switch (mode()) {
            case 0x00: header.mapper = 2; break;
            case 0x02: header.mapper = 34; header.submapper = 2; break;
            case 0x03: header.mapper = 3; break;
            case 0x04: header.mapper = 7; break;
            case 0x05: case 0x06: case 0x07:
                header.mapper = 1;
                header.submapper = mode() == 7 ? 1 : 0;
                header.prg_rom_size = mode() == 7 ? 0x80000 : 0x40000;
                if (mode() == 6) header.chr_ram_size = 0x2000;
                if (mode() == 7) {
                    header.chr_rom_size = 0;
                    header.chr_ram_size = 0x2000;
                    header.chr_nvram_size = 0;
                }
                break;
            case 0x08: header.mapper = 66; break;
            case 0x09:
                header.mapper = submapper_ == 1 ? 9 : 4;
                break;
            case 0x0b: header.mapper = 152; break;
            case 0x10: header.mapper = 26; break;
            case 0x12: header.mapper = 22; break;
            case 0x15: case 0x18: {
                const VrcPins pins = mode() == 0x15 ? VrcPins{0x0a, 0x05} : VrcPins{0x05, 0x0a};
                inner_ = std::make_unique<Vrc2Vrc4>(header, VrcBoard{pins, VrcChip::Vrc4});
                return;
            }
            case 0x1a: header.mapper = 75; break;
            case 0x0d:
                if (submapper_ != 2) return;
                [[fallthrough]];
            case 0x01: case 0x0a: case 0x0e: case 0x0f: header.mapper = 4; break;
            default: return;
            }
        } else {
            return;
        }
        if (header.mapper == 4) {
            header.submapper = mode() == 0x0a ? 1 : 0;
            inner_ = std::make_unique<FpgaMmc3>(header, mode() == 0x0e);
        } else if (const auto* entry = find_mapper({header.mapper, header.submapper})) {
            inner_ = entry->factory(header);
        }
        if (inner_) inner_->power();
    }

    void sync_state(StateArchive& state) override {
        state.fields(regs_, bank189_);
        state.valid &= bank189_ <= 3;
        if (!state.output && state.valid) {
            inner_.reset();
            if (locked()) select_inner();
        }
        if (state.valid && inner_) state.device_record(*inner_);
    }

    const RomHeader header_;
    std::array<std::uint8_t, 7> regs_{};
    std::uint8_t bank189_{};
    std::unique_ptr<Mapper> inner_;
};

}

std::span<const MapperRegistration> smd172b_registrations() {
    static constexpr MapperRegistration entries[]{
        {{446, 0}, "Mindkids SMD172B FPGA (SKROM)", make_mapper<Smd172b>},
        {{446, 1}, "Mindkids SMD172B FPGA", make_mapper<Smd172b>},
        {{446, 2}, "Mindkids SMD172B FPGA (inverted mask)", make_mapper<Smd172b>},
        {{446, 3}, "Mindkids SMD172B FPGA (H3001)", make_mapper<Smd172b>},
    };
    return entries;
}

}
