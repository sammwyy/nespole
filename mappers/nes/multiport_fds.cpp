#include "nes/fds_prg.hpp"
#include "nes/mapper_registry.hpp"
#include "nes/state_archive.hpp"

namespace nespole::nes {
namespace {

class DokiDokiPanic final : public CloneableMapper<DokiDokiPanic, FdsPrg> {
public:
    using CloneableMapper::CloneableMapper;

    void power() override {
        bank_ = 0;
        rom_visible_ = horizontal_ = false;
    }
    std::optional<std::size_t> fixed_prg_ram_size() const override { return 0x4000; }
    Mirror mirror() const override { return hv_mirror(horizontal_); }

    MemoryMapping cpu_mapping(std::uint16_t address, const CartridgeMemory& memory,
                              MemoryOperation operation) const override {
        const bool low = address >= 0x6000 && address < 0x8000;
        const bool high = address >= 0xb800 && address < 0xd800;
        if ((low || high) && (!rom_visible_ || operation == MemoryOperation::Write)) {
            const auto region = memory.bytes(MemoryRegion::PrgNvram).empty() ?
                                MemoryRegion::PrgRam : MemoryRegion::PrgNvram;
            return {region, std::size_t(low ? address - 0x6000 : 0x2000 + (address - 0xb800)), MemoryAccess::ReadWrite};
        }
        return FdsPrg::cpu_mapping(address, memory, operation);
    }

    std::size_t prg_index(std::uint16_t address) const override {
        return address < 0x8000 ? bank_index(bank_, 0x2000, address) : bank_index(3, 0x8000, address);
    }
    void write_prg(std::uint16_t address, std::uint8_t value, std::uint64_t) override {
        switch (address >> 12) {
        case 8: bank_ = value & 15; break;
        case 0xe: horizontal_ = value & 8; break;
        case 0xf: rom_visible_ = value & 0x10; break;
        }
    }

private:
    void sync_state(StateArchive& state) override {
        state.fields(bank_, rom_visible_, horizontal_);
        state.valid &= bank_ < 16;
    }

    std::uint8_t bank_{};
    bool rom_visible_{}, horizontal_{};
};

class Mapper108 final : public CloneableMapper<Mapper108, FdsPrg> {
public:
    using CloneableMapper::CloneableMapper;

    void power() override {
        prg_bank_ = submapper_ ? 0 : 0xff;
        chr_bank_ = 0;
    }
    std::size_t prg_index(std::uint16_t address) const override {
        const auto count = prg_size_ / 0x2000;
        if (address < 0x8000)
            return bank_index(submapper_ == 4 ? count - 1 : prg_bank_, 0x2000, address);
        return bank_index(count - std::min<std::size_t>(count, 4) + ((address >> 13) & 3), 0x2000, address);
    }
    std::size_t chr_index(std::uint16_t address) const override { return bank_index(chr_bank_, 0x2000, address); }

    void write_prg(std::uint16_t address, std::uint8_t value, std::uint64_t) override {
        switch (submapper_) {
        case 0:
            if ((address & 0x9000) == 0x8000 || address >= 0xf000) prg_bank_ = chr_bank_ = value;
            else chr_bank_ = value & 1;
            break;
        case 1: if (address >= 0xf000) prg_bank_ = value; break;
        case 2: if (address >= 0xe000) prg_bank_ = chr_bank_ = value; break;
        case 3: prg_bank_ = value; break;
        case 4: chr_bank_ = value; break;
        }
    }

private:
    void sync_state(StateArchive& state) override { state.fields(prg_bank_, chr_bank_); }

    std::uint8_t prg_bank_{}, chr_bank_{};
};

class Lh15 final : public CloneableMapper<Lh15, FdsPrg> {
public:
    using CloneableMapper::CloneableMapper;

    void power() override { bank_ = 0; }
    Mirror mirror() const override { return Mirror::Vertical; }
    std::size_t prg_index(std::uint16_t address) const override {
        return address < 0x8000 ? bank_index(bank_, 0x2000, address) : bank_index(2, 0x8000, address);
    }
    bool cpu_write(std::uint16_t address, std::uint8_t value, std::uint64_t) override {
        if ((address & 0xe100) != 0x4100) return false;
        bank_ = value & 7;
        return true;
    }

private:
    void sync_state(StateArchive& state) override {
        state.field(bank_);
        state.valid &= bank_ < 8;
    }

    std::uint8_t bank_{};
};

class Whirlwind09034A final : public CloneableMapper<Whirlwind09034A, FdsPrg> {
public:
    using CloneableMapper::CloneableMapper;

    void power() override { bank_select_ = false; }
    std::size_t prg_index(std::uint16_t address) const override {
        return address < 0x8000 ? bank_index(4 + bank_select_, 0x2000, address) : bank_index(0, 0x8000, address);
    }
    CpuBusValue cpu_peek(std::uint16_t address, CpuBusValue mapped) const override {
        return address >= 0x4042 && address <= 0x4055 ? CpuBusValue{0xff, 0xff} : mapped;
    }
    bool cpu_write(std::uint16_t address, std::uint8_t value, std::uint64_t) override {
        if (address != 0x4027) return false;
        bank_select_ = value & 1;
        return true;
    }

private:
    void sync_state(StateArchive& state) override { state.field(bank_select_); }

    bool bank_select_{};
};

class Lh51 final : public CloneableMapper<Lh51> {
public:
    using CloneableMapper::CloneableMapper;

    void power() override {
        bank_ = 0;
        horizontal_ = initial_mirror_ == Mirror::Horizontal;
    }
    std::optional<std::size_t> fixed_prg_ram_size() const override { return 0x2000; }
    Mirror mirror() const override { return hv_mirror(horizontal_); }
    std::size_t prg_index(std::uint16_t address) const override {
        const auto slot = (address >> 13) & 3;
        return bank_index(slot ? 12 + slot : bank_, 0x2000, address);
    }
    void write_prg(std::uint16_t address, std::uint8_t value, std::uint64_t) override {
        switch (address & 0xe000) {
        case 0x8000: bank_ = value & 15; break;
        case 0xe000: horizontal_ = value & 8; break;
        }
    }

private:
    void sync_state(StateArchive& state) override {
        state.fields(bank_, horizontal_);
        state.valid &= bank_ < 16;
    }

    std::uint8_t bank_{};
    bool horizontal_{};
};

class Ctc15 final : public CloneableMapper<Ctc15> {
public:
    using CloneableMapper::CloneableMapper;

    void power() override {
        latch_ = bank_ = 7;
        counter_ = 0;
        counting_ = false;
    }
    std::optional<std::size_t> fixed_prg_ram_size() const override { return 0x2000; }
    Mirror mirror() const override { return Mirror::Horizontal; }
    bool bus_conflicts() const override { return true; }
    std::size_t prg_index(std::uint16_t address) const override {
        return bank_index(address < 0xc000 ? bank_ : 3, 0x4000, address);
    }
    bool cpu_write(std::uint16_t address, std::uint8_t, std::uint64_t) override {
        switch (address & 0xf800) {
        case 0x4800:
            latch_ = ((address >> 3) & 4) | ((address >> 2) & 3);
            counting_ = !(address & 4);
            if (!counting_) counter_ = 0;
            return true;
        case 0x5000:
            bank_ = latch_ ^ 5;
            return true;
        }
        return false;
    }
    void clock_m2(std::uint64_t) override {
        if (counting_ && ++counter_ == period) counter_ = 0;
    }
    bool irq() const override { return ((counter_ / 640) & 37) == 37; }

private:
    static constexpr unsigned period = 40960;

    void sync_state(StateArchive& state) override {
        state.fields(latch_, bank_, counter_, counting_);
        state.valid &= latch_ < 8 && bank_ < 8 && counter_ < period && (counting_ || counter_ == 0);
    }

    std::uint8_t latch_{}, bank_{};
    std::uint16_t counter_{};
    bool counting_{};
};

}

std::span<const MapperRegistration> multiport_fds_registrations() {
    static constexpr MapperRegistration entries[]{
        {{103, 0}, "Doki Doki Panic FDS conversion", make_mapper<DokiDokiPanic>},
        {{108, 0}, "Mapper 108 FDS conversions (legacy)", make_mapper<Mapper108>},
        {{108, 1}, "Whirlwind Manu DH-08", make_mapper<Mapper108>},
        {{108, 2}, "Whirlwind Manu LH31 (CHR-ROM)", make_mapper<Mapper108>},
        {{108, 3}, "Whirlwind Manu LH28/LH54", make_mapper<Mapper108>},
        {{108, 4}, "Whirlwind Manu LE05", make_mapper<Mapper108>},
        {{120, 0}, "Whirlwind Manu LH15", make_mapper<Lh15>},
        {{304, 0}, "Whirlwind Manu 09-034A", make_mapper<Whirlwind09034A>},
        {{309, 0}, "Whirlwind Manu LH51", make_mapper<Lh51>},
        {{548, 0}, "Co Tung CTC-15", make_mapper<Ctc15>},
    };
    return entries;
}

}
