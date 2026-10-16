#include "nes/address_latch.hpp"
#include "nes/board.hpp"
#include "nes/mapper_registry.hpp"

namespace nespole::nes {
namespace {

template<bool Large>
class UnromNromMulticart final : public AddressLatch<UnromNromMulticart<Large>> {
    using Base = AddressLatch<UnromNromMulticart<Large>>;
    using Base::latch_;
    using Base::submapper_;

public:
    using Base::Base;

    void reset() override { this->power(); }
    unsigned dip_count() const override { return !Large && submapper_ == 0 ? 4 : 0; }
    Mirror mirror() const override { return hv_mirror(latch_ >> 1); }
    std::size_t prg_index(std::uint16_t a) const override {
        unsigned bank = (latch_ >> 2) & 0x1f;
        if constexpr (Large) bank |= ((latch_ >> 3) & 0x20) | ((latch_ >> 4) & 0x40);
        const bool upper = a & 0x4000;
        if (!(latch_ & 0x200)) {
            if (upper) {
                bank |= 7;
                if (!Large && submapper_ == 1 && (latch_ & 0x100)) bank |= 8;
            }
        } else if (!(latch_ & 1)) {
            bank = (bank & ~1u) | upper;
        }
        if (!Large && submapper_ == 0 && (latch_ & 0x100))
            a = (a & 0xfff0) | this->dip_value();
        return bank_index(bank, 0x4000, a);
    }
    MemoryMapping chr_mapping(std::uint16_t a, const CartridgeMemory& memory, MemoryOperation op) const override {
        if ((latch_ & (Large ? 0x800 : 0x80)) && op == MemoryOperation::Write) return {};
        return Mapper::chr_mapping(a, memory, op);
    }
};

class N32Multicart final : public CloneableMapper<N32Multicart> {
public:
    using CloneableMapper::CloneableMapper;

    void power() override {
        latch_ = smb_bank_ = counter_ = 0;
        counting_ = irq_ = false;
    }
    void reset() override { power(); }
    std::size_t prg_index(std::uint16_t a) const override {
        if (a < 0x8000) return bank_index(7, 0x2000, a);
        if (smb_mode()) {
            const unsigned slot = (a >> 13) & 3;
            return bank_index(slot == 2 ? smb_bank_ : slot, 0x2000, a);
        }
        const unsigned bank = 4 | ((latch_ >> 5) & 1) | ((latch_ >> 6) & 2);
        if (latch_ & 0x80) return bank_index(bank >> 1, 0x8000, a);
        if (latch_ & 0x40) return bank_index(bank, 0x4000, a);
        return bank_index(bank << 1, 0x2000, a);
    }
    std::size_t chr_index(std::uint16_t a) const override { return bank_index((latch_ >> 1) & 3, 0x2000, a); }
    Mirror mirror() const override { return hv_mirror(latch_ >> 2); }
    MemoryMapping cpu_mapping(std::uint16_t a, const CartridgeMemory&, MemoryOperation) const override {
        if (a < 0x6000) return {};
        return {MemoryRegion::PrgRom, prg_index(a) % prg_size_, MemoryAccess::Read};
    }
    void write_memory_register(std::uint16_t a, std::uint8_t v, std::uint64_t, CartridgeMemory&) override {
        if (a >= 0x8000) {
            latch_ = v;
        } else if (smb_mode()) {
            switch (a & 0xd160) {
            case 0x4020:
                smb_bank_ = ((v & 1) << 2) | ((v >> 1) & 3);
                break;
            case 0x4120:
                counting_ = v & 1;
                if (!counting_) {
                    counter_ = 0;
                    irq_ = false;
                }
                break;
            }
        }
    }
    void clock_m2(std::uint64_t) override {
        if (smb_mode() && counting_) {
            counter_ = (counter_ + 1) & 0xfff;
            if (!counter_) irq_ = true;
        }
    }
    bool irq() const override { return smb_mode() && irq_; }

private:
    bool smb_mode() const { return !(latch_ & 8); }
    void sync_state(StateArchive& state) override { state.fields(latch_, smb_bank_, counter_, counting_, irq_); }

    std::uint8_t latch_{}, smb_bank_{};
    std::uint16_t counter_{};
    bool counting_{}, irq_{};
};

class Kb46 final : public CloneableMapper<Kb46> {
public:
    using CloneableMapper::CloneableMapper;

    void power() override { mode_ = chr_mask_ = chr_inner_ = 0; }
    void reset() override { power(); }
    unsigned dip_count() const override { return 2; }
    bool ram_enabled() const override { return false; }
    Mirror mirror() const override { return hv_mirror(mode_ >> 3); }
    std::size_t prg_index(std::uint16_t a) const override {
        if (mode_ & 0x10) return bank_index(mode_ >> 6, 0x8000, a);
        return bank_index(mode_ >> 5, 0x4000, a);
    }
    std::size_t chr_index(std::uint16_t a) const override {
        const unsigned mask = chr_mask_ >> 6;
        return bank_index((mode_ & 7 & ~mask) | (chr_inner_ & mask), 0x2000, a);
    }
    CpuBusValue cpu_peek(std::uint16_t a, CpuBusValue mapped) const override {
        if ((a & 0xe000) == 0x6000) return {static_cast<std::uint8_t>(dip_value()), 3};
        return mapped;
    }
    void write_memory_register(std::uint16_t a, std::uint8_t v, std::uint64_t, CartridgeMemory&) override {
        if (a >= 0x8000) {
            chr_inner_ = v;
        } else if (a >= 0x6000) {
            if ((a & 3) == 1) mode_ = v;
            if ((a & 3) == 2) chr_mask_ = v;
        }
    }

private:
    void sync_state(StateArchive& state) override { state.fields(mode_, chr_mask_, chr_inner_); }

    std::uint8_t mode_{}, chr_mask_{}, chr_inner_{};
};

class S009 final : public CloneableMapper<S009> {
public:
    using CloneableMapper::CloneableMapper;

    void power() override { outer_ = inner_ = 0; }
    void reset() override { power(); }
    bool ram_enabled() const override { return false; }
    bool bus_conflicts() const override { return true; }
    Mirror mirror() const override { return hv_mirror((outer_ >> 5) ^ 1); }
    std::size_t prg_index(std::uint16_t a) const override {
        return bank_index(((outer_ & 7) << 3) | (a & 0x4000 ? 7 : inner_), 0x4000, a);
    }
    void write_memory_register(std::uint16_t a, std::uint8_t v, std::uint64_t, CartridgeMemory&) override {
        if (a >= 0x8000) inner_ = v & 7;
        else if (a >= 0x6000) outer_ = v;
    }

private:
    void sync_state(StateArchive& state) override { state.fields(outer_, inner_); }

    std::uint8_t outer_{}, inner_{};
};

class K3071 final : public AddressLatch<K3071> {
public:
    using AddressLatch::AddressLatch;

    void power() override {
        AddressLatch::power();
        data_ = 0;
    }
    void reset() override { power(); }
    std::size_t prg_index(std::uint16_t a) const override {
        if (latch_ & 1) return bank_index((latch_ >> 2) & 15, 0x8000, a);
        return bank_index((latch_ >> 1) & 31, 0x4000, a);
    }
    std::size_t chr_index(std::uint16_t a) const override { return bank_index((data_ >> 1) & 31, 0x2000, a); }
    Mirror mirror() const override { return hv_mirror(data_); }
    void write_prg(std::uint16_t a, std::uint8_t v, std::uint64_t cycle) override {
        AddressLatch::write_prg(a, v, cycle);
        data_ = v;
    }

private:
    void sync_state(StateArchive& state) override {
        AddressLatch::sync_state(state);
        state.field(data_);
    }

    std::uint8_t data_{};
};

}

std::span<const MapperRegistration> kn35a_multicart_registrations() {
    static constexpr MapperRegistration entries[]{
        {{380, 0}, "970630C", make_mapper<UnromNromMulticart<false>>},
        {{380, 1}, "KN-35A", make_mapper<UnromNromMulticart<false>>},
        {{416, 0}, "N-32 4-in-1", make_mapper<N32Multicart>},
        {{428, 0}, "KB-46/FL-14A", make_mapper<Kb46>},
        {{434, 0}, "S-009", make_mapper<S009>},
        {{435, 0}, "F-1002", make_mapper<UnromNromMulticart<true>>},
        {{438, 0}, "K-3071", make_mapper<K3071>},
    };
    return entries;
}

}
