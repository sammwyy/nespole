#include "nes/fds_prg.hpp"
#include "nes/mapper_registry.hpp"
#include "nes/state_archive.hpp"

namespace nespole::nes {
namespace {

class Ks202Irq {
public:
    void write(unsigned page, std::uint8_t value) {
        if (page >= 8 && page <= 11) {
            const auto shift = (page - 8) * 4;
            reload_ = (reload_ & ~(0xf << shift)) | ((value & 0xf) << shift);
            return;
        }
        switch (page) {
        case 0xc:
            enabled_ = value & 0x06;
            if (enabled_) counter_ = reload_;
            irq_ = false;
            break;
        case 0xd: irq_ = false; break;
        }
    }

    void clock() {
        if (enabled_ && ++counter_ == 0xffff) {
            enabled_ = false;
            irq_ = true;
        }
    }
    bool pending() const { return irq_; }

    void sync(StateArchive& state) {
        state.fields(reload_, counter_, enabled_, irq_);
        state.valid &= !(enabled_ && irq_);
    }

private:
    std::uint16_t reload_{}, counter_{};
    bool enabled_{}, irq_{};
};

class KaiserSmb3 final : public CloneableMapper<KaiserSmb3> {
public:
    using CloneableMapper::CloneableMapper;

    void power() override {
        prg_ = {16, 16, 16, 31};
        chr_ = {};
        selected_ = 0;
        vertical_ = false;
        timer_ = {};
    }

    std::optional<std::size_t> fixed_prg_ram_size() const override { return 0x2000; }
    std::size_t prg_index(std::uint16_t address) const override {
        return bank_index(prg_[(address >> 13) & 3], 0x2000, address);
    }
    std::size_t chr_index(std::uint16_t address) const override {
        return bank_index(chr_[(address >> 10) & 7], 0x400, address);
    }
    Mirror mirror() const override { return vertical_ ? Mirror::Vertical : Mirror::Horizontal; }
    void clock_m2(std::uint64_t) override { timer_.clock(); }
    bool irq() const override { return timer_.pending(); }

    void write_prg(std::uint16_t address, std::uint8_t value, std::uint64_t) override {
        const auto page = address >> 12;
        if (page < 0xe) {
            timer_.write(page, value);
        } else if (page == 0xe) {
            selected_ = value & 7;
        } else {
            // All PAL register writes also reach the KS202 bank data register.
            if (selected_ >= 1 && selected_ <= 3) {
                auto& bank = prg_[selected_ - 1];
                bank = (bank & 0x10) | (value & 0x0f);
            }
            switch (address & 0xfc00) {
            case 0xf000: {
                auto& bank = prg_[address & 3];
                bank = (bank & 0x0f) | (value & 0x10);
                break;
            }
            case 0xf800: vertical_ = value & 1; break;
            case 0xfc00: chr_[address & 7] = value & 0x7f; break;
            }
        }
    }

private:
    void sync_state(StateArchive& state) override {
        state.fields(prg_, chr_, selected_, vertical_);
        timer_.sync(state);
        state.valid &= selected_ < 8 && (prg_[3] & 0xf) == 0xf;
        for (auto bank : prg_) state.valid &= bank < 32;
        for (auto bank : chr_) state.valid &= bank < 128;
    }

    std::array<std::uint8_t, 4> prg_{};
    std::array<std::uint8_t, 8> chr_{};
    std::uint8_t selected_{};
    bool vertical_{};
    Ks202Irq timer_;
};

class Ks122 final : public CloneableMapper<Ks122> {
public:
    using CloneableMapper::CloneableMapper;

    void power() override {
        bank_ = pending_bank_ = 0;
        horizontal_ = false;
    }

    bool ram_enabled() const override { return false; }
    std::size_t prg_index(std::uint16_t address) const override { return bank_index(bank_, 0x4000, address); }
    std::size_t chr_index(std::uint16_t address) const override { return bank_index(bank_, 0x2000, address); }
    Mirror mirror() const override { return hv_mirror(horizontal_); }

    void write_prg(std::uint16_t address, std::uint8_t value, std::uint64_t) override {
        switch (address >> 12) {
        case 8: horizontal_ = value & 4; break;
        case 0xa: pending_bank_ = value & 0xf; break;
        }
    }

    void cpu_read_strobe(std::uint16_t address) override {
        if (address >= 0xf000) bank_ = pending_bank_;
    }

private:
    void sync_state(StateArchive& state) override {
        state.fields(bank_, pending_bank_, horizontal_);
        state.valid &= bank_ < 16 && pending_bank_ < 16;
    }

    std::uint8_t bank_{}, pending_bank_{};
    bool horizontal_{};
};

class Ks7032 final : public CloneableMapper<Ks7032, FdsPrg> {
public:
    using CloneableMapper::CloneableMapper;

    void power() override {
        banks_ = {};
        selected_ = 0;
        timer_ = {};
    }

    std::size_t prg_index(std::uint16_t address) const override {
        const auto bank = address >= 0xe000 ? prg_size_ / 0x2000 - 1 :
                          banks_[address < 0x8000 ? 3 : (address >> 13) & 3];
        return bank_index(bank, 0x2000, address);
    }

    void write_prg(std::uint16_t address, std::uint8_t value, std::uint64_t) override {
        const auto page = address >> 12;
        if (page < 0xe) timer_.write(page, value);
        else if (page == 0xe) selected_ = value & 7;
        else if (selected_ >= 1 && selected_ <= 4) banks_[selected_ - 1] = value & 0xf;
    }

    void clock_m2(std::uint64_t) override { timer_.clock(); }
    bool irq() const override { return timer_.pending(); }

private:
    void sync_state(StateArchive& state) override {
        state.fields(banks_, selected_);
        timer_.sync(state);
        state.valid &= selected_ < 8;
        for (auto bank : banks_) state.valid &= bank < 16;
    }

    std::array<std::uint8_t, 4> banks_{};
    std::uint8_t selected_{};
    Ks202Irq timer_;
};

class Ks7013B final : public CloneableMapper<Ks7013B> {
public:
    using CloneableMapper::CloneableMapper;

    void power() override {
        bank_ = 0;
        horizontal_ = false;
    }

    bool ram_enabled() const override { return false; }
    std::size_t prg_index(std::uint16_t address) const override {
        return bank_index(address < 0xc000 ? bank_ : 7, 0x4000, address);
    }
    Mirror mirror() const override { return hv_mirror(horizontal_); }

    bool cpu_write(std::uint16_t address, std::uint8_t value, std::uint64_t) override {
        if (address < 0x6000) return false;
        if (address < 0x8000) bank_ = value & 7;
        else horizontal_ = value & 1;
        return true;
    }

private:
    void sync_state(StateArchive& state) override {
        state.fields(bank_, horizontal_);
        state.valid &= bank_ < 8;
    }

    std::uint8_t bank_{};
    bool horizontal_{};
};

class Ks7021A final : public CloneableMapper<Ks7021A> {
public:
    using CloneableMapper::CloneableMapper;

    void power() override {
        prg_ = 0;
        chr_ = {};
        horizontal_ = false;
    }

    bool ram_enabled() const override { return false; }
    std::size_t prg_index(std::uint16_t address) const override {
        return bank_index(address < 0xc000 ? prg_ : 7, 0x4000, address);
    }
    std::size_t chr_index(std::uint16_t address) const override {
        return bank_index(chr_[(address >> 10) & 7], 0x400, address);
    }
    Mirror mirror() const override { return hv_mirror(horizontal_); }

    void write_prg(std::uint16_t address, std::uint8_t value, std::uint64_t) override {
        switch (address >> 12) {
        case 8: prg_ = (value >> 1) & 7; break;
        case 9: horizontal_ = value & 1; break;
        case 0xb: chr_[address & 7] = value & 0x7f; break;
        }
    }

private:
    void sync_state(StateArchive& state) override {
        state.fields(prg_, chr_, horizontal_);
        state.valid &= prg_ < 8;
        for (auto bank : chr_) state.valid &= bank < 128;
    }

    std::uint8_t prg_{};
    std::array<std::uint8_t, 8> chr_{};
    bool horizontal_{};
};

class Ks7057 final : public CloneableMapper<Ks7057, FdsPrg> {
public:
    using CloneableMapper::CloneableMapper;

    void power() override {
        banks_ = {};
        vertical_ = initial_mirror_ == Mirror::Vertical;
    }

    std::size_t prg_index(std::uint16_t address) const override {
        if (address >= 0xa000) return bank_index(0x34 + ((address - 0xa000) >> 11), 0x800, address);
        return bank_index(banks_[(address >> 11) & 7], 0x800, address);
    }

    Mirror mirror() const override { return vertical_ ? Mirror::Vertical : Mirror::Horizontal; }

    void write_prg(std::uint16_t address, std::uint8_t value, std::uint64_t) override {
        const auto page = address >> 12;
        if (page == 8 || page == 9) {
            vertical_ = value & 1;
        } else if (page >= 0xb && page <= 0xe) {
            auto& bank = banks_[(page - 0xb) * 2 + ((address >> 1) & 1)];
            if (address & 1) bank = (bank & 0x0f) | ((value & 0xf) << 4);
            else bank = (bank & 0xf0) | (value & 0xf);
        }
    }

private:
    void sync_state(StateArchive& state) override { state.fields(banks_, vertical_); }

    std::array<std::uint8_t, 8> banks_{};
    bool vertical_{};
};

class Ks7017 final : public CloneableMapper<Ks7017> {
public:
    using CloneableMapper::CloneableMapper;

    void power() override {
        bank_ = latch_ = 0;
        counter_ = 0;
        horizontal_ = enabled_ = irq_ = false;
    }

    std::optional<std::size_t> fixed_prg_ram_size() const override { return 0x2000; }
    std::size_t prg_index(std::uint16_t address) const override {
        return bank_index(address < 0xc000 ? bank_ : 2, 0x4000, address);
    }
    Mirror mirror() const override { return hv_mirror(horizontal_); }

    bool cpu_write(std::uint16_t address, std::uint8_t value, std::uint64_t) override {
        switch (address >> 8) {
        case 0x4a: latch_ = ((address >> 4) & 4) | ((address >> 2) & 3); return true;
        case 0x51: bank_ = latch_; return true;
        }
        switch (address) {
        case 0x4020: counter_ = (counter_ & 0xff00) | value; irq_ = false; return true;
        case 0x4021:
            counter_ = (counter_ & 0x00ff) | (value << 8);
            enabled_ = true;
            irq_ = false;
            return true;
        case 0x4025: horizontal_ = value & 8; return true;
        }
        return false;
    }

    CpuBusValue cpu_peek(std::uint16_t address, CpuBusValue mapped) const override {
        return address == 0x4030 ? CpuBusValue{std::uint8_t(irq_), 1} : mapped;
    }
    CpuBusValue cpu_read(std::uint16_t address, CpuBusValue mapped) override {
        const auto result = cpu_peek(address, mapped);
        if (address == 0x4030) irq_ = false;
        return result;
    }
    void clock_m2(std::uint64_t) override {
        if (enabled_ && counter_ && --counter_ == 0) {
            enabled_ = false;
            irq_ = true;
        }
    }
    bool irq() const override { return irq_; }

private:
    void sync_state(StateArchive& state) override {
        state.fields(bank_, latch_, counter_, horizontal_, enabled_, irq_);
        state.valid &= bank_ < 8 && latch_ < 8 && !(enabled_ && irq_);
    }

    std::uint8_t bank_{}, latch_{};
    std::uint16_t counter_{};
    bool horizontal_{}, enabled_{}, irq_{};
};

class Ks7031 final : public CloneableMapper<Ks7031, FdsPrg> {
public:
    using CloneableMapper::CloneableMapper;

    void power() override { banks_ = {}; }
    Mirror mirror() const override { return Mirror::Vertical; }

    std::size_t prg_index(std::uint16_t address) const override {
        const auto slot = (address >> 11) & 15;
        return bank_index(address < 0x8000 ? banks_[slot & 3] : 15 - slot, 0x800, address);
    }
    void write_prg(std::uint16_t address, std::uint8_t value, std::uint64_t) override {
        banks_[(address >> 11) & 3] = value;
    }

private:
    void sync_state(StateArchive& state) override { state.field(banks_); }

    std::array<std::uint8_t, 4> banks_{};
};

class Ks7016 final : public CloneableMapper<Ks7016, FdsPrg> {
public:
    using CloneableMapper::CloneableMapper;

    void power() override { bank_ = 8; }
    Mirror mirror() const override { return Mirror::Vertical; }

    std::size_t prg_index(std::uint16_t address) const override {
        return address < 0x8000 ? bank_index(bank_, 0x2000, address) : bank_index(3, 0x8000, address);
    }
    void write_prg(std::uint16_t address, std::uint8_t, std::uint64_t) override {
        if ((address & 0xd903) != 0xd903) return;
        const auto low = (address >> 2) & 3;
        const auto high = (address >> 4) & 3;
        if (address & 0x40) bank_ = high == 3 ? 11 : (high << 2) | low;
        else bank_ = high == 3 ? 8 | low : 11;
    }

private:
    void sync_state(StateArchive& state) override {
        state.field(bank_);
        state.valid &= bank_ < 12;
    }

    std::uint8_t bank_{8};
};

class Ks7037 final : public CloneableMapper<Ks7037, FdsPrg> {
public:
    using CloneableMapper::CloneableMapper;

    void power() override {
        banks_ = {};
        selected_ = 0;
    }

    std::optional<std::size_t> fixed_prg_ram_size() const override { return 0x2000; }
    MemoryMapping cpu_mapping(std::uint16_t address, const CartridgeMemory& memory,
                              MemoryOperation operation) const override {
        const auto slot = address >> 12;
        if (slot == 6 || slot == 0xb) {
            const auto region = memory.bytes(MemoryRegion::PrgNvram).empty() ?
                                MemoryRegion::PrgRam : MemoryRegion::PrgNvram;
            return {region, bank_index(slot == 6 ? 0 : 1, 0x1000, address), MemoryAccess::ReadWrite};
        }
        return FdsPrg::cpu_mapping(address, memory, operation);
    }

    std::size_t prg_index(std::uint16_t address) const override {
        switch (address >> 12) {
        case 7: return bank_index(15, 0x1000, address);
        case 8: case 9: return bank_index(banks_[6], 0x2000, address);
        case 0xa: return bank_index(28, 0x1000, address);
        case 0xc: case 0xd: return bank_index(banks_[7], 0x2000, address);
        default: return bank_index(15, 0x2000, address);
        }
    }

    MemoryMapping nametable_mapping(std::uint16_t address, MemoryOperation) const override {
        constexpr std::array<unsigned, 4> regs{2, 4, 3, 5};
        const auto bank = banks_[regs[(address >> 10) & 3]] & 1;
        return {MemoryRegion::Ciram, bank_index(bank, 0x400, address), MemoryAccess::ReadWrite};
    }

    void write_prg(std::uint16_t address, std::uint8_t value, std::uint64_t) override {
        if ((address & 0xe000) != 0x8000) return;
        if (address & 1) banks_[selected_] = value;
        else selected_ = value & 7;
    }

private:
    void sync_state(StateArchive& state) override {
        state.fields(banks_, selected_);
        state.valid &= selected_ < 8;
    }

    std::array<std::uint8_t, 8> banks_{};
    std::uint8_t selected_{};
};

class Ks7012 final : public CloneableMapper<Ks7012> {
public:
    using CloneableMapper::CloneableMapper;

    void power() override { upper_bank_ = true; }
    void reset() override { power(); }

    std::optional<std::size_t> fixed_prg_ram_size() const override { return 0x2000; }

    std::size_t prg_index(std::uint16_t address) const override {
        return bank_index(upper_bank_, 0x8000, address);
    }

    void write_prg(std::uint16_t address, std::uint8_t, std::uint64_t) override {
        if (address == 0xe0a0) upper_bank_ = false;
        else if (address == 0xee36) upper_bank_ = true;
    }

private:
    void sync_state(StateArchive& state) override { state.field(upper_bank_); }

    bool upper_bank_{true};
};

class Ks7030 final : public CloneableMapper<Ks7030, FdsPrg> {
public:
    using CloneableMapper::CloneableMapper;

    void power() override {
        bank_7000_ = 7;
        split_bank_ = 15;
        horizontal_ = false;
    }

    std::optional<std::size_t> fixed_prg_ram_size() const override { return 0x2000; }
    Mirror mirror() const override { return hv_mirror(horizontal_); }

    MemoryMapping cpu_mapping(std::uint16_t address, const CartridgeMemory& memory,
                              MemoryOperation operation) const override {
        if (address >= 0x6000 && address < 0x6c00)
            return Mapper::cpu_mapping(address, memory, operation);
        if (address >= 0xb800 && address < 0xc000)
            return Mapper::cpu_mapping(0x6c00 + (address - 0xb800), memory, operation);
        if (address >= 0xcc00 && address < 0xd800)
            return Mapper::cpu_mapping(0x7400 + (address - 0xcc00), memory, operation);
        return FdsPrg::cpu_mapping(address, memory, operation);
    }

    std::size_t prg_index(std::uint16_t address) const override {
        if (address < 0x7000) return bank_index(split_bank_, 0x1000, address);
        if (address < 0x8000) return bank_index(16 + bank_7000_, 0x1000, address);
        if (address >= 0xc000 && address < 0xcc00) return bank_index(split_bank_, 0x1000, address);
        return bank_index(3, 0x8000, address);
    }

    void write_prg(std::uint16_t address, std::uint8_t, std::uint64_t) override {
        if (address < 0x9000) {
            bank_7000_ = address & 7;
            horizontal_ = address & 8;
        } else if (address < 0xa000) {
            split_bank_ = address & 15;
        }
    }

private:
    void sync_state(StateArchive& state) override {
        state.fields(bank_7000_, split_bank_, horizontal_);
        state.valid &= bank_7000_ < 8 && split_bank_ < 16;
    }

    std::uint8_t bank_7000_{}, split_bank_{};
    bool horizontal_{};
};

class Ks7016B final : public CloneableMapper<Ks7016B, FdsPrg> {
public:
    using CloneableMapper::CloneableMapper;

    void power() override { reset(); }
    void reset() override { address_ = 0; }

    std::size_t prg_index(std::uint16_t address) const override {
        if (address >= 0x8000) return bank_index(2, 0x8000, address);
        return bank_index((address_ >> 2) | ((address_ >> 3) & 4), 0x2000, address);
    }

    void write_prg(std::uint16_t address, std::uint8_t, std::uint64_t) override { address_ = address; }

private:
    void sync_state(StateArchive& state) override {
        state.field(address_);
        state.valid &= address_ == 0 || address_ >= 0x8000;
    }

    std::uint16_t address_{};
};

class Ks7010 final : public CloneableMapper<Ks7010, FdsPrg> {
public:
    using CloneableMapper::CloneableMapper;

    void power() override { bank_ = 0; }
    Mirror mirror() const override { return Mirror::Vertical; }

    std::size_t prg_index(std::uint16_t address) const override {
        constexpr std::array banks{10, 11, 6, 7};
        return bank_index(address < 0x8000 ? bank_ : banks[(address >> 13) & 3], 0x2000, address);
    }

    std::size_t chr_index(std::uint16_t address) const override { return bank_index(bank_, 0x2000, address); }

    CpuBusValue cpu_read(std::uint16_t address, CpuBusValue mapped) override {
        const auto pair = address & 0xfffe;
        if ((address >= 0xcab6 && address <= 0xcad7) || pair == 0xebe2 || pair == 0xee32 || pair == 0xfffc)
            bank_ = (address >> 2) & 15;
        return mapped;
    }

private:
    void sync_state(StateArchive& state) override {
        state.field(bank_);
        state.valid &= bank_ < 16;
    }

    std::uint8_t bank_{};
};

class Ntdec2718 final : public CloneableMapper<Ntdec2718> {
public:
    using CloneableMapper::CloneableMapper;

    void power() override {
        banks_ = {0, 1};
        selected_ = 0;
        horizontal_ = false;
    }

    std::optional<std::size_t> fixed_prg_ram_size() const override { return 0x2000; }
    Mirror mirror() const override { return hv_mirror(horizontal_); }

    std::size_t prg_index(std::uint16_t address) const override {
        const auto slot = (address >> 13) & 3;
        return bank_index(slot < 2 ? banks_[slot] : 14 + (slot & 1), 0x2000, address);
    }

    void write_prg(std::uint16_t address, std::uint8_t value, std::uint64_t) override {
        if ((address & 0xe000) != 0x8000) return;
        if (!(address & 1)) selected_ = value & 7;
        else if (selected_ >= 6) banks_[selected_ - 6] = value & 15;
        else if (selected_ == 5) horizontal_ = value & 0x20;
    }

private:
    void sync_state(StateArchive& state) override {
        state.fields(banks_, selected_, horizontal_);
        state.valid &= selected_ < 8 && banks_[0] < 16 && banks_[1] < 16;
    }

    std::array<std::uint8_t, 2> banks_{};
    std::uint8_t selected_{};
    bool horizontal_{};
};

}

std::span<const MapperRegistration> kaiser_fds_registrations() {
    static constexpr MapperRegistration entries[]{
        {{56, 0}, "Kaiser SMB3", make_mapper<KaiserSmb3>},
        {{142, 0}, "Kaiser KS7032", make_mapper<Ks7032>},
        {{175, 0}, "Kaiser KS-122", make_mapper<Ks122>},
        {{302, 0}, "Kaiser KS7057", make_mapper<Ks7057>},
        {{303, 0}, "Kaiser KS7017", make_mapper<Ks7017>},
        {{305, 0}, "Kaiser KS7031", make_mapper<Ks7031>},
        {{306, 0}, "Kaiser KS7016", make_mapper<Ks7016>},
        {{307, 0}, "Kaiser KS7037", make_mapper<Ks7037>},
        {{312, 0}, "Kaiser KS7013B", make_mapper<Ks7013B>},
        {{346, 0}, "Kaiser KS7012", make_mapper<Ks7012>},
        {{347, 0}, "Kaiser KS7030", make_mapper<Ks7030>},
        {{525, 0}, "Kaiser KS7021A", make_mapper<Ks7021A>},
        {{549, 0}, "Kaiser KS7016B", make_mapper<Ks7016B>},
        {{554, 0}, "Kaiser KS7010", make_mapper<Ks7010>},
        {{557, 0}, "NTDEC 2718", make_mapper<Ntdec2718>},
    };
    return entries;
}

}
