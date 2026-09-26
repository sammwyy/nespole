#include "nes/board.hpp"
#include "nes/mapper_registry.hpp"
#include "nes/state_archive.hpp"

namespace nespole::nes {
namespace {

template<bool Legacy>
class SuborLearningMachine final : public CloneableMapper<SuborLearningMachine<Legacy>> {
public:
    using CloneableMapper<SuborLearningMachine<Legacy>>::CloneableMapper;

    void power() override { registers_ = {}; }
    std::optional<std::size_t> fixed_prg_ram_size() const override { return 0x2000; }
    Mirror mirror() const override { return registers_[0] & 1 ? Mirror::Vertical : Mirror::Horizontal; }
    std::size_t prg_index(std::uint16_t address) const override {
        const bool upper = address >= 0xc000;
        const auto bank = (((registers_[0] ^ registers_[1]) & 0x10) << 1) |
                          ((registers_[2] ^ registers_[3]) & 0x1f);
        const auto mode = registers_[1] & 0x0c;
        if (mode & 8) return bank_index((bank & ~1) | (upper == Legacy), 0x4000, address);
        if (mode & 4) return bank_index(upper ? bank : 0x1f, 0x4000, address);
        return bank_index(upper ? (Legacy ? 7 : 0x20) : bank, 0x4000, address);
    }
    void write_prg(std::uint16_t address, std::uint8_t value, std::uint64_t) override {
        registers_[(address >> 13) & 3] = value;
    }

private:
    void sync_state(StateArchive& state) override { state.field(registers_); }
    std::array<std::uint8_t, 4> registers_{};
};

class Subor045N final : public CloneableMapper<Subor045N> {
public:
    using CloneableMapper::CloneableMapper;

    void power() override { bank_ = 0; }
    bool ram_enabled() const override { return false; }
    std::size_t prg_index(std::uint16_t address) const override {
        return bank_index((bank_ & 8) | (address >= 0xc000 ? 7 : bank_ & 7), 0x4000, address);
    }
    void write_prg(std::uint16_t, std::uint8_t value, std::uint64_t) override {
        bank_ = (value & 7) | ((value & 0x80) >> 4);
    }

private:
    void sync_state(StateArchive& state) override {
        state.field(bank_);
        state.valid &= bank_ < 16;
    }
    std::uint8_t bank_{};
};

class NametableLatch {
public:
    bool rising_a13(const PpuBusEvent& event) {
        const bool high = event.address & 0x2000;
        const bool rising = high && !a13_;
        a13_ = high;
        return rising;
    }
    bool rising_tile_address(const PpuBusEvent& event) {
        return rising_a13(event) && (event.address & 0x03ff) < 0x03c0;
    }
    void sync(StateArchive& state) { state.field(a13_); }

private:
    bool a13_{};
};

class SuborLogo final : public CloneableMapper<SuborLogo> {
public:
    explicit SuborLogo(const RomHeader& header) : CloneableMapper(header) {
        chr_ram_size_ = std::max<std::size_t>(chr_ram_size_, 0x8000);
    }
    void power() override {
        mode_ = quadrant_ = 0;
        latch_ = {};
    }
    bool ram_enabled() const override { return false; }
    std::size_t chr_index(std::uint16_t address) const override {
        if (address < 0x1000) return address;
        const auto bank = mode_ < 2 || (mode_ == 3 && quadrant_ == 3) ? 1 : quadrant_ + 2;
        return bank_index(bank, 0x1000, address);
    }
    void write_prg(std::uint16_t, std::uint8_t value, std::uint64_t) override { mode_ = value & 3; }
    void ppu_bus(const PpuBusEvent& event) override {
        if (latch_.rising_tile_address(event)) quadrant_ = (event.address >> 8) & 3;
    }

private:
    void sync_state(StateArchive& state) override {
        state.fields(mode_, quadrant_);
        latch_.sync(state);
        state.valid &= mode_ < 4 && quadrant_ < 4;
    }
    std::uint8_t mode_{}, quadrant_{};
    NametableLatch latch_;
};

template<bool Educational>
class SuborSplitChr final : public CloneableMapper<SuborSplitChr<Educational>> {
    using Base = CloneableMapper<SuborSplitChr<Educational>>;

public:
    explicit SuborSplitChr(const RomHeader& header) : Base(header),
        has_secondary_ram_(Educational && header.prg_ram_size + header.prg_nvram_size >= 0x22000) {}

    void power() override { reset(); }
    void reset() override {
        bank_ = mode_ = chr_page_ = 0;
        latch_ = {};
    }
    std::optional<std::size_t> fixed_prg_ram_size() const override {
        if constexpr (Educational) {
            if (has_secondary_ram_) return std::nullopt;
        }
        return 0x2000;
    }
    bool accepts_memory_layout(const RomHeader& header) const override {
        return header.prg_rom_size >= 0x8000 && header.prg_rom_size % (Educational ? 0x4000 : 0x8000) == 0;
    }
    Mirror mirror() const override {
        return mode_ & (Educational ? 1 : 0x40) ? Mirror::Horizontal : Mirror::Vertical;
    }
    std::size_t prg_index(std::uint16_t address) const override {
        if constexpr (!Educational) return bank_index(mode_ & 0x3f, 0x8000, address);
        if (!switchable_prg(address)) return bank_index(0, 0x4000, address);
        const auto size = prg_bank_size();
        const auto bank = bank_ & (0x100000 / size - 1);
        return ((bank_ & 0x40) ? 0x100000 : 0) + bank_index(bank, size, address);
    }
    MemoryMapping cpu_mapping(std::uint16_t address, const CartridgeMemory& memory,
                              MemoryOperation operation) const override {
        if constexpr (Educational) {
            if (has_secondary_ram_ && address >= 0x8000 && switchable_prg(address) && (bank_ & 0x80)) {
                auto offset = 0x2000 + bank_index(bank_ & 0x3f, prg_bank_size(), address) % 0x20000;
                for (const auto region : {MemoryRegion::PrgNvram, MemoryRegion::PrgRam}) {
                    const auto size = memory.bytes(region).size();
                    if (offset < size) return {region, offset, MemoryAccess::ReadWrite};
                    offset -= size;
                }
                return {};
            }
        }
        return Base::cpu_mapping(address, memory, operation);
    }
    void write_memory_register(std::uint16_t address, std::uint8_t value, std::uint64_t, CartridgeMemory&) override {
        if constexpr (Educational) {
            switch (address & 0xff00) {
            case 0x5000: bank_ = value; break;
            case 0x5200: mode_ = value; break;
            }
        } else if (address >= 0x8000) {
            mode_ = value;
        }
    }
    CpuBusValue cpu_peek(std::uint16_t address, CpuBusValue mapped) const override {
        if constexpr (Educational) {
            // Idle speech status and absent disk controller; no speech or disk device is attached.
            if ((address & 0xff00) == 0x5300) return {0x8f, 0x8f};
            if (address == 0x5604 || address == 0x5605) return {0, 0xff};
        }
        return mapped;
    }
    void ppu_bus(const PpuBusEvent& event) override {
        const bool rising = Educational ? latch_.rising_a13(event) : latch_.rising_tile_address(event);
        if (rising) chr_page_ = nametable_index(mirror(), event.address) >> 10;
    }
    std::optional<MemoryMapping> ppu_read_mapping(const PpuBusEvent& event,
                                                  const CartridgeMemory& memory) override {
        if (event.phase == PpuBusPhase::Read && event.address < 0x1000 &&
            (mode_ & (Educational ? 2 : 0x80)) && chr_page_)
            return this->chr_mapping(event.address | 0x1000, memory, MemoryOperation::Read);
        return std::nullopt;
    }

private:
    bool switchable_prg(std::uint16_t address) const { return address < 0xc000 || (mode_ & 4); }
    std::size_t prg_bank_size() const { return mode_ & 4 ? 0x8000 : 0x4000; }
    void sync_state(StateArchive& state) override {
        state.fields(bank_, mode_, chr_page_);
        latch_.sync(state);
        state.valid &= chr_page_ < 2;
    }

    bool has_secondary_ram_;
    std::uint8_t bank_{}, mode_{}, chr_page_{};
    NametableLatch latch_;
};

}

std::span<const MapperRegistration> subor_registrations() {
    static constexpr MapperRegistration entries[]{
        {{166, 0}, "Subor Learning Machine (legacy dump)", make_mapper<SuborLearningMachine<true>>},
        {{167, 0}, "Subor Learning Machine IV", make_mapper<SuborLearningMachine<false>>},
        {{481, 0}, "Subor 045N", make_mapper<Subor045N>},
        {{497, 0}, "Subor LOGO", make_mapper<SuborLogo>},
        {{514, 0}, "Subor Karaoke", make_mapper<SuborSplitChr<false>>},
        {{518, 0}, "Subor V / Dance 2000", make_mapper<SuborSplitChr<true>>},
    };
    return entries;
}

}
