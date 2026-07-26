#include "nes/fds_prg.hpp"
#include "nes/mapper_registry.hpp"
#include "nes/state_archive.hpp"

namespace nespole::nes {
namespace {

template<class Board, std::uint16_t RamBase>
class WhirlwindPort : public CloneableMapper<Board, FdsPrg> {
public:
    using CloneableMapper<Board, FdsPrg>::CloneableMapper;

    std::optional<std::size_t> fixed_prg_ram_size() const override { return 0x2000; }

    MemoryMapping cpu_mapping(std::uint16_t address, const CartridgeMemory& memory,
                              MemoryOperation operation) const override {
        if (address >= RamBase && address < RamBase + 0x2000)
            return Mapper::cpu_mapping(0x6000 + (address - RamBase), memory, operation);
        return FdsPrg::cpu_mapping(address, memory, operation);
    }
};

class Lh32 final : public WhirlwindPort<Lh32, 0xc000> {
public:
    using WhirlwindPort::WhirlwindPort;

    void power() override { bank_ = 0; }
    Mirror mirror() const override { return Mirror::Vertical; }

    std::size_t prg_index(std::uint16_t address) const override {
        return address < 0x8000 ? bank_index(bank_, 0x2000, address) : bank_index(3, 0x8000, address);
    }

    bool cpu_write(std::uint16_t address, std::uint8_t value, std::uint64_t) override {
        if ((address & 0xe000) != 0x6000) return false;
        bank_ = value & 15;
        return true;
    }

private:
    void sync_state(StateArchive& state) override {
        state.field(bank_);
        state.valid &= bank_ < 16;
    }

    std::uint8_t bank_{};
};

class Lh10 final : public WhirlwindPort<Lh10, 0xc000> {
public:
    using WhirlwindPort::WhirlwindPort;

    bool accepts_memory_layout(const RomHeader& header) const override {
        return header.prg_rom_size >= 0x4000 && Mapper::accepts_memory_layout(header);
    }

    void power() override {
        banks_ = {};
        selected_ = 0;
    }
    Mirror mirror() const override { return Mirror::Vertical; }

    std::size_t prg_index(std::uint16_t address) const override {
        const auto count = prg_size_ / 0x2000;
        switch (address >> 13) {
        case 3: return bank_index(count - 2, 0x2000, address);
        case 4: return bank_index(banks_[0], 0x2000, address);
        case 5: return bank_index(banks_[1], 0x2000, address);
        default: return bank_index(count - 1, 0x2000, address);
        }
    }

    void write_prg(std::uint16_t address, std::uint8_t value, std::uint64_t) override {
        if ((address & 0xe000) != 0x8000) return;
        if (!(address & 1)) selected_ = value & 7;
        else if (selected_ >= 6) banks_[selected_ - 6] = value;
    }

private:
    void sync_state(StateArchive& state) override {
        state.fields(banks_, selected_);
        state.valid &= selected_ < 8;
    }

    std::array<std::uint8_t, 2> banks_{};
    std::uint8_t selected_{};
};

class Lh53 final : public WhirlwindPort<Lh53, 0xb800> {
public:
    using WhirlwindPort::WhirlwindPort;

    void power() override {
        bank_ = 0;
        counter_ = 0;
        counting_ = false;
    }

    std::size_t prg_index(std::uint16_t address) const override {
        return address < 0x8000 ? bank_index(bank_, 0x2000, address) : bank_index(3, 0x8000, address);
    }

    void write_prg(std::uint16_t address, std::uint8_t value, std::uint64_t) override {
        switch (address >> 12) {
        case 0xe:
            counter_ = 0;
            counting_ = value & 2;
            break;
        case 0xf:
            bank_ = value;
            break;
        }
    }

    void clock_m2(std::uint64_t) override {
        if (counting_ && counter_ < irq_delay) ++counter_;
    }
    bool irq() const override { return counter_ == irq_delay; }

private:
    static constexpr unsigned irq_delay = 7560;

    void sync_state(StateArchive& state) override {
        state.fields(bank_, counter_, counting_);
        state.valid &= counter_ <= irq_delay && (counting_ || counter_ == 0);
    }

    std::uint8_t bank_{};
    std::uint16_t counter_{};
    bool counting_{};
};

}

std::span<const MapperRegistration> whirlwind_manu_registrations() {
    static constexpr MapperRegistration entries[]{
        {{125, 0}, "Whirlwind Manu LH32", make_mapper<Lh32>},
        {{522, 0}, "Whirlwind Manu LH10", make_mapper<Lh10>},
        {{535, 0}, "Whirlwind Manu LH53", make_mapper<Lh53>},
    };
    return entries;
}

}
