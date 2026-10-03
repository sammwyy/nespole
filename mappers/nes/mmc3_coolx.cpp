#include "nes/board.hpp"
#include "nes/mapper_registry.hpp"
#include "nes/mmc3.hpp"
#include "nes/waixing_memory.hpp"
#include "nes/state_archive.hpp"

namespace nespole::nes {
namespace {

class CoolxLite final : public CloneableMapper<CoolxLite, Mmc3> {
public:
    explicit CoolxLite(const RomHeader& header) : CloneableMapper(header, IrqRevision::Ax5202p) {}

    void power() override {
        Mmc3::power();
        normal_mirror_ = false;
        reset();
    }

    void reset() override {
        outer_ = {};
        outer_[4] = submapper_ ? (0x1f | (submapper_ << 6)) : 0;
        outer_[5] = submapper_ ? 0x1f : 3;
    }

    bool cpu_write(std::uint16_t a, std::uint8_t value, std::uint64_t) override {
        if (a < 0x4ff0 || a > 0x4ff5) return false;
        if (!(outer_[3] & 2)) outer_[a & 7] = value;
        return true;
    }

    void write_prg(std::uint16_t a, std::uint8_t value, std::uint64_t cycle) override {
        if (prg_mode()) {
            banks_[6] = value;
        } else {
            if ((a & 0xe001) == 0xa000) normal_mirror_ = value & 2;
            Mmc3::write_prg(a, value, cycle);
        }
    }

    std::size_t prg_index(std::uint16_t a) const override {
        const unsigned mask = ((outer_[5] & 0x1f) << 1) | 1;
        const unsigned base = ((outer_[1] & 0x1f) << 1) | (outer_[2] << 6);
        if (prg_mode() == 4 || (outer_[4] & 0x80))
            return bank_index((banks_[6] & (mask >> 2)) | (base >> 2), 0x8000, a);
        if (prg_mode() & 8) {
            const auto bank = (a & 0x4000 ? 0xffu : banks_[6]) & (mask >> 1);
            return bank_index(bank | (base >> 1), 0x4000, a);
        }
        return bank_index((prg_bank(a, 0x3f) & mask) | base, 0x2000, a);
    }

    std::size_t chr_index(std::uint16_t a) const override {
        const unsigned mask = ((outer_[4] & 0x1f) << 3) | 7;
        return bank_index(chr_bank(a) & mask, 0x400, a);
    }

    MemoryMapping cpu_mapping(std::uint16_t a, const CartridgeMemory& memory, MemoryOperation op) const override {
        if (a < 0x6000 || a >= 0x8000) return Mmc3::cpu_mapping(a, memory, op);
        return waixing::map(memory, waixing::prg_ram_regions, bank_index(outer_[3] >> 6, 0x2000, a));
    }

    MemoryMapping chr_mapping(std::uint16_t a, const CartridgeMemory& memory, MemoryOperation op) const override {
        auto mapping = Mmc3::chr_mapping(a, memory, op);
        if ((outer_[3] & 1) && mapping.access == MemoryAccess::ReadWrite) mapping.access = MemoryAccess::Read;
        return mapping;
    }

    Mirror mirror() const override {
        if (prg_mode() == 4) return banks_[6] & 0x10 ? Mirror::Upper : Mirror::Lower;
        const auto mmc3 = Mmc3::mirror();
        if ((outer_[4] & 0x40) && !normal_mirror_)
            return mmc3 == Mirror::Horizontal ? Mirror::Upper : Mirror::Lower;
        return mmc3;
    }

private:
    unsigned prg_mode() const { return outer_[3] & 0x0c; }

    void sync_state(StateArchive& state) override {
        Mmc3::sync_state(state);
        state.fields(outer_, normal_mirror_);
    }

    std::array<std::uint8_t, 6> outer_{};
    bool normal_mirror_{};
};

class BrilliantCocoma final : public CloneableMapper<BrilliantCocoma, Mmc3> {
public:
    explicit BrilliantCocoma(const RomHeader& header) : CloneableMapper(header, IrqRevision::Ax5202p) {}

    void power() override {
        Mmc3::power();
        outer_ = 0;
    }

    void write_prg(std::uint16_t a, std::uint8_t value, std::uint64_t cycle) override {
        if (a & 0x10) outer_ = a & 0x0f;
        else Mmc3::write_prg(a, value, cycle);
    }

    std::size_t prg_index(std::uint16_t a) const override {
        return bank_index(((outer_ & 3) << 4) | (prg_bank(a, 0x0f) & 0x0f), 0x2000, a);
    }

    std::size_t chr_index(std::uint16_t a) const override {
        return bank_index(((outer_ & 0x0c) << 5) | (chr_bank(a) & 0x7f), 0x400, a);
    }

private:
    void sync_state(StateArchive& state) override {
        Mmc3::sync_state(state);
        state.field(outer_);
        state.valid &= outer_ < 0x10;
    }

    std::uint8_t outer_{};
};

class St80 final : public CloneableMapper<St80, Mmc3> {
public:
    explicit St80(const RomHeader& header) : CloneableMapper(header, IrqRevision::Ax5202p) {}

    void power() override {
        Mmc3::power();
        reset();
    }

    void reset() override { outer_ = 0; }

    void write_prg(std::uint16_t a, std::uint8_t value, std::uint64_t cycle) override {
        if ((a & 0xf120) == 0xf120) outer_ = value & 0x0f;
        else Mmc3::write_prg(a, value, cycle);
    }

    std::size_t prg_index(std::uint16_t a) const override {
        const auto inner = prg_bank(a, 0x3f);
        const unsigned base = (outer_ & 8) && !(inner & 0x10) ? 0x40 : (outer_ & 3) << 4;
        return bank_index(base | (inner & 0x0f), 0x2000, a);
    }

    std::size_t chr_index(std::uint16_t a) const override {
        const unsigned base = ((outer_ & 3) << 7) | ((outer_ & 4) ? 0 : 0x40);
        return bank_index(base | (chr_bank(a) & 0x7f), 0x400, a);
    }

private:
    void sync_state(StateArchive& state) override {
        Mmc3::sync_state(state);
        state.field(outer_);
        state.valid &= outer_ < 0x10;
    }

    std::uint8_t outer_{};
};

}

std::span<const MapperRegistration> mmc3_coolx_registrations() {
    static constexpr MapperRegistration entries[]{
        {{479, 0}, "CoolX-Lite", make_mapper<CoolxLite>},
        {{479, 1}, "CoolX-Lite", make_mapper<CoolxLite>},
        {{479, 2}, "CoolX-Lite", make_mapper<CoolxLite>},
        {{479, 3}, "CoolX-Lite", make_mapper<CoolxLite>},
        {{516, 0}, "Brilliant Com Cocoma Pack", make_mapper<BrilliantCocoma>},
        {{545, 0}, "ST-80", make_mapper<St80>},
    };
    return entries;
}

}
