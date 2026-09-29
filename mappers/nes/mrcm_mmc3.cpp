#include "common/patch.hpp"
#include "nes/board.hpp"
#include "nes/mapper_registry.hpp"
#include "nes/mmc3.hpp"
#include "nes/state_archive.hpp"

namespace nespole::nes {
namespace {

class KashengA98402 final : public CloneableMapper<KashengA98402, Mmc3> {
public:
    using CloneableMapper::CloneableMapper;

    void power() override {
        Mmc3::power();
        mode_ = 0;
    }

    bool legacy_work_ram() const override { return false; }

    std::size_t prg_index(std::uint16_t a) const override {
        if (!(mode_ & 0x80)) return Mmc3::prg_index(a);
        const unsigned bank = (mode_ >> 1) & 0x0f;
        return bank_index(mode_ & 0x20 ? (bank & ~1u) | ((a >> 14) & 1) : bank, 0x4000, a);
    }

    std::size_t chr_index(std::uint16_t a) const override {
        return bank_index(chr_bank(a) | ((a & 0x1000u) >> 4), 0x400, a);
    }

    CpuBusValue cpu_peek(std::uint16_t a, CpuBusValue mapped) const override {
        return (a & 0xf000) == 0x5000 ? CpuBusValue{0x80, 0x80} : mapped;
    }

    void write_memory_register(std::uint16_t a, std::uint8_t value, std::uint64_t cycle,
                               CartridgeMemory& memory) override {
        if ((a & 0xf001) == 0x5000) mode_ = value;
        else Mmc3::write_memory_register(a, value, cycle, memory);
    }

private:
    void sync_state(StateArchive& state) override {
        Mmc3::sync_state(state);
        state.field(mode_);
    }

    std::uint8_t mode_{};
};

class Mrcm196 final : public CloneableMapper<Mrcm196, Mmc3> {
public:
    explicit Mrcm196(const RomHeader& header) : CloneableMapper(header, IrqRevision::Ax5202p) {}

    void power() override {
        Mmc3::power();
        override_prg_ = submapper_ == 3;
        outer_ = 0;
    }

    bool legacy_work_ram() const override { return !has_prg_latch(); }

    std::size_t prg_index(std::uint16_t a) const override {
        return override_prg_ ? bank_index(outer_, 0x8000, a) : Mmc3::prg_index(a);
    }

    MemoryMapping cpu_mapping(std::uint16_t a, const CartridgeMemory& memory, MemoryOperation op) const override {
        if (a < 0x8000 && has_prg_latch()) return {};
        return Mmc3::cpu_mapping(a, memory, op);
    }

    void write_memory_register(std::uint16_t a, std::uint8_t value, std::uint64_t cycle,
                               CartridgeMemory& memory) override {
        if (a >= 0x6000 && a < 0x8000 && has_prg_latch()) {
            override_prg_ = true;
            outer_ = (value >> 4) | (submapper_ == 0 ? value & 0x0f : 0);
        } else Mmc3::write_memory_register(a, value, cycle, memory);
    }

    void write_prg(std::uint16_t a, std::uint8_t value, std::uint64_t cycle) override {
        const auto odd = submapper_ == 0 ? (a & 0x0e) && !(a & 1) : (a >> (submapper_ == 2 ? 2 : 1)) & 1;
        Mmc3::write_prg((a & 0xe000) | odd, value, cycle);
    }

private:
    bool has_prg_latch() const { return submapper_ == 0 || submapper_ == 3; }

    void sync_state(StateArchive& state) override {
        Mmc3::sync_state(state);
        state.fields(outer_, override_prg_);
        state.valid &= outer_ < 16 && (has_prg_latch() || !override_prg_) && (submapper_ != 3 || override_prg_);
    }

    std::uint8_t outer_{};
    bool override_prg_{submapper_ == 3};
};

class Sakano238 final : public CloneableMapper<Sakano238, Mmc3> {
public:
    using CloneableMapper::CloneableMapper;

    void power() override {
        Mmc3::power();
        protection_ = 0;
    }

    bool legacy_work_ram() const override { return false; }

    MemoryMapping cpu_mapping(std::uint16_t a, const CartridgeMemory& memory, MemoryOperation op) const override {
        return a >= 0x8000 ? Mmc3::cpu_mapping(a, memory, op) : MemoryMapping{};
    }

    CpuBusValue cpu_peek(std::uint16_t a, CpuBusValue mapped) const override {
        return a < 0x8000 ? CpuBusValue{protection_, 0xff} : mapped;
    }

    void write_memory_register(std::uint16_t a, std::uint8_t value, std::uint64_t cycle,
                               CartridgeMemory& memory) override {
        if (a < 0x8000) {
            constexpr std::uint8_t protection_values[]{0, 2, 2, 3};
            protection_ = protection_values[value & 3];
        } else Mmc3::write_memory_register(a, value, cycle, memory);
    }

private:
    void sync_state(StateArchive& state) override {
        Mmc3::sync_state(state);
        state.field(protection_);
        state.valid &= protection_ <= 3 && protection_ != 1;
    }

    std::uint8_t protection_{};
};

class Nitra250 final : public CloneableMapper<Nitra250, Mmc3> {
public:
    using CloneableMapper::CloneableMapper;

    void power(CartridgeMemory& memory) override {
        Mmc3::power();
        // Either ROM can identify the mux-equipped board if a patch changed the other.
        const auto prg = memory.bytes(MemoryRegion::PrgRom);
        const auto chr = memory.bytes(MemoryRegion::ChrRom);
        has_prg_mux_ = (prg.size() == 0x20000 && crc32(prg) == 0x7992a04au) ||
                       (chr.size() == 0x20000 && crc32(chr) == 0xd1303f8du);
    }

    std::size_t prg_index(std::uint16_t a) const override {
        auto index = Mmc3::prg_index(a);
        if (has_prg_mux_ && a >= 0xc000) index = (index & ~std::size_t{0x2000}) | (a & 0x2000);
        return index;
    }

    void write_prg(std::uint16_t a, std::uint8_t, std::uint64_t cycle) override {
        Mmc3::write_prg((a & 0xe000) | ((a >> 10) & 1), static_cast<std::uint8_t>(a), cycle);
    }

private:
    bool has_prg_mux_{};
};

}

std::span<const MapperRegistration> mrcm_mmc3_registrations() {
    static constexpr MapperRegistration entries[]{
        {{187, 0}, "Kasheng A98402", make_mapper<KashengA98402>},
        {{196, 0}, "MRCM (legacy)", make_mapper<Mrcm196>},
        {{196, 1}, "MRCM (A1)", make_mapper<Mrcm196>},
        {{196, 2}, "MRCM (A2)", make_mapper<Mrcm196>},
        {{196, 3}, "MRCM (NROM)", make_mapper<Mrcm196>},
        {{238, 0}, "Sakano MMC3", make_mapper<Sakano238>},
        {{250, 0}, "Nitra L4015", make_mapper<Nitra250>},
    };
    return entries;
}

}
