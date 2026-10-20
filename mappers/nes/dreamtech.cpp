#include "nes/board.hpp"
#include "nes/mapper_registry.hpp"
#include "nes/state_archive.hpp"

namespace nespole::nes {
namespace {

class N46 final : public CloneableMapper<N46> {
public:
    using CloneableMapper::CloneableMapper;

    void power() override {
        prg_ = {};
        chr_ = {};
        fe_ = {};
    }
    bool ram_enabled() const override { return false; }
    std::size_t prg_index(std::uint16_t a) const override {
        const auto slot = (a >> 13) & 3;
        return bank_index(slot == 3 ? prg_size_ / 0x2000 - 1 : prg_[slot], 0x2000, a);
    }
    std::size_t chr_index(std::uint16_t a) const override {
        return bank_index(selected_chr((a >> 12) & 1) & 0x1f, 0x1000, a);
    }
    MemoryMapping nametable_mapping(std::uint16_t a, MemoryOperation) const override {
        static constexpr std::array mirrors{Mirror::Lower, Mirror::Horizontal, Mirror::Vertical, Mirror::Upper};
        const auto mode = selected_chr((a >> 12) & 1) >> 6;
        const auto offset = mode ? nametable_index(mirrors[mode], a) : a & 0x3ff;
        const auto page = mode == 0 && (a & 0x0c00) == 0x0c00 ? 0x400 : 0;
        return {MemoryRegion::Ciram, offset + page, MemoryAccess::ReadWrite};
    }
    void write_prg(std::uint16_t a, std::uint8_t v, std::uint64_t) override {
        if (a < 0xe000) prg_[(a >> 13) & 3] = v & 0x0f;
        else chr_[(a >> 10) & 3] = v;
    }
    void chr_read(std::uint16_t a) override {
        if (const auto fe = trigger(a)) fe_[(a >> 12) & 1] = *fe;
    }
    std::optional<MemoryMapping> ppu_read_mapping(const PpuBusEvent& event, const CartridgeMemory& memory) override {
        const auto a = event.address;
        const auto fe = trigger(a);
        if (event.phase != PpuBusPhase::Read || !fe) return std::nullopt;
        const auto mapping = a < 0x2000 ? chr_mapping(a, memory, MemoryOperation::Read) :
                                         nametable_mapping(a, MemoryOperation::Read);
        fe_[(a >> 12) & 1] = *fe;
        return mapping;
    }

private:
    static std::optional<bool> trigger(std::uint16_t a) {
        switch (a & 0x0ff0) {
        case 0x0fd0: return false;
        case 0x0fe0: return true;
        default: return std::nullopt;
        }
    }
    std::uint8_t selected_chr(unsigned half) const { return chr_[half * 2 + fe_[half]]; }
    void sync_state(StateArchive& state) override {
        state.fields(prg_, chr_, fe_);
        state.valid &= std::ranges::all_of(prg_, [](auto bank) { return bank <= 0x0f; });
    }

    std::array<std::uint8_t, 3> prg_{};
    std::array<std::uint8_t, 4> chr_{};
    std::array<bool, 2> fe_{};
};

class Dreamtech01 final : public CloneableMapper<Dreamtech01> {
public:
    using CloneableMapper::CloneableMapper;

    void power() override { bank_ = 0; }
    bool ram_enabled() const override { return false; }
    bool accepts_memory_layout(const RomHeader& header) const override {
        return header.prg_rom_size >= 0x8000 && header.prg_rom_size % 0x4000 == 0;
    }
    std::size_t prg_index(std::uint16_t a) const override {
        const auto switchable_banks = prg_size_ / 0x4000 - 1;
        return bank_index(a < 0xc000 ? bank_ % switchable_banks : switchable_banks, 0x4000, a);
    }
    void write_memory_register(std::uint16_t a, std::uint8_t v, std::uint64_t, CartridgeMemory&) override {
        if ((a & 0xf030) == 0x5020) bank_ = v & 0x0f;
    }

private:
    void sync_state(StateArchive& state) override {
        state.field(bank_);
        state.valid &= bank_ <= 0x0f;
    }

    std::uint8_t bank_{};
};

}

std::span<const MapperRegistration> dreamtech_registrations() {
    static constexpr MapperRegistration entries[]{
        {{495, 0}, "N-46", make_mapper<N46>},
        {{521, 0}, "DREAMTECH01", make_mapper<Dreamtech01>},
    };
    return entries;
}

}
