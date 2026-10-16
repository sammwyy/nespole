#include "nes/address_latch.hpp"
#include "nes/board.hpp"
#include "nes/mapper_registry.hpp"
#include "nes/vrc2_vrc4.hpp"

namespace nespole::nes {
namespace {

// RCM GS-2015 / Bonza / Magic Jewelry II.
class Mapper216 final : public AddressLatch<Mapper216> {
public:
    using AddressLatch::AddressLatch;

    std::size_t prg_index(std::uint16_t a) const override { return bank_index(latch_ & 1, 0x8000, a); }
    std::size_t chr_index(std::uint16_t a) const override { return bank_index((latch_ >> 1) & 7, 0x2000, a); }
    CpuBusValue cpu_peek(std::uint16_t a, CpuBusValue mapped) const override {
        if (a == 0x5000) return {0, 0xff};
        return mapped;
    }
};

// BMC 31-in-1.
class Mapper229 final : public AddressLatch<Mapper229> {
public:
    using AddressLatch::AddressLatch;

    Mirror mirror() const override { return hv_mirror(latch_ >> 5); }
    std::size_t prg_index(std::uint16_t a) const override {
        if (!(latch_ & 0x1e)) return bank_index(0, 0x8000, a);
        return bank_index(latch_ & 0x1f, 0x4000, a);
    }
    std::size_t chr_index(std::uint16_t a) const override { return bank_index(latch_ & 0x1f, 0x2000, a); }
};

// 20-in-1 address-latch multicart.
class Mapper231 final : public AddressLatch<Mapper231> {
public:
    using AddressLatch::AddressLatch;

    void reset() override { power(); }
    Mirror mirror() const override { return hv_mirror(latch_ >> 7); }
    std::size_t prg_index(std::uint16_t a) const override {
        const unsigned bank = (latch_ & 0x1e) | ((latch_ >> 5) & 1);
        return bank_index(a & 0x4000 ? bank : bank & 0x1e, 0x4000, a);
    }
};

// Bootleg Akumajo Special: Boku Dracula-kun (VRC2 + PAL PA13/84 IRQ & one-screen mirroring).
class Mapper272 final : public CloneableMapper<Mapper272, Vrc2Vrc4> {
public:
    explicit Mapper272(const RomHeader& header)
        : CloneableMapper(header, {{0x01, 0x02}, VrcChip::Vrc2}) {}

    void power() override { reset(); }
    void reset() override {
        Vrc2Vrc4::reset();
        pal_mirror_ = 0;
        irq_counter_ = 0;
        irq_enabled_ = false;
        irq_ = false;
        last_pa13_ = false;
    }

    Mirror mirror() const override {
        if (pal_mirror_ == 2) return Mirror::Lower;
        if (pal_mirror_ == 3) return Mirror::Upper;
        return Vrc2Vrc4::mirror();
    }

    bool irq() const override { return irq_; }

    void write_prg(std::uint16_t a, std::uint8_t value, std::uint64_t cycle) override {
        Vrc2Vrc4::write_prg(a, value, cycle);
        switch (a & 0xc00c) {
        case 0x8004: pal_mirror_ = value & 3; break;
        case 0x800c: irq_ = true; break;
        case 0xc004: irq_ = false; break;
        case 0xc008: irq_enabled_ = true; break;
        case 0xc00c:
            irq_enabled_ = false;
            irq_counter_ = 0;
            irq_ = false;
            break;
        }
    }

    void ppu_bus(const PpuBusEvent& event) override {
        const bool pa13 = (event.address & 0x2000) != 0;
        if (last_pa13_ && !pa13 && irq_enabled_) {
            if (++irq_counter_ == 84) {
                irq_counter_ = 0;
                irq_ = true;
            }
        }
        last_pa13_ = pa13;
    }

private:
    void sync_state(StateArchive& state) override {
        Vrc2Vrc4::sync_state(state);
        state.fields(pal_mirror_, irq_counter_, irq_enabled_, irq_, last_pa13_);
        state.valid &= pal_mirror_ <= 3 && irq_counter_ < 84;
    }

    std::uint8_t pal_mirror_{}, irq_counter_{};
    bool irq_enabled_{}, irq_{}, last_pa13_{};
};

// Bootleg Gremlins 2 (VRC2 A2/A3 + custom M2 prescaler/counter IRQ).
class Mapper273 final : public CloneableMapper<Mapper273, Vrc2Vrc4> {
public:
    explicit Mapper273(const RomHeader& header)
        : CloneableMapper(header, {{0x04, 0x08}, VrcChip::Vrc2}) {}

    void power() override { reset(); }
    void reset() override {
        Vrc2Vrc4::reset();
        irq_enabled_ = false;
        irq_counter_ = 0;
        irq_prescaler_ = 0;
        irq_mask_ = 0;
        irq_ = false;
    }

    bool irq() const override { return irq_; }

    void write_prg(std::uint16_t a, std::uint8_t value, std::uint64_t cycle) override {
        if (a >= 0xf000) {
            if (!(a & 8)) {
                irq_counter_ = value;
                irq_ = false;
            } else {
                irq_enabled_ = value & 1;
                if (!irq_enabled_) {
                    irq_prescaler_ = 0;
                    irq_mask_ = 0x7f;
                    irq_ = false;
                }
            }
            return;
        }
        Vrc2Vrc4::write_prg(a, value, cycle);
    }

    void clock_m2(std::uint64_t) override {
        if (!irq_enabled_) return;
        ++irq_prescaler_;
        if ((irq_prescaler_ & irq_mask_) == 0) {
            irq_mask_ = 0xff;
            ++irq_counter_;
            irq_ = irq_counter_ == 0;
        }
    }

private:
    void sync_state(StateArchive& state) override {
        Vrc2Vrc4::sync_state(state);
        state.fields(irq_enabled_, irq_counter_, irq_prescaler_, irq_mask_, irq_);
        state.valid &= irq_mask_ == 0 || irq_mask_ == 0x7f || irq_mask_ == 0xff;
    }

    bool irq_enabled_{}, irq_{};
    std::uint8_t irq_counter_{}, irq_prescaler_{}, irq_mask_{};
};

// BMC-09-078 / BMC-DS-201 (6-in-1 Contra).
class Mapper277 final : public CloneableMapper<Mapper277> {
public:
    using CloneableMapper::CloneableMapper;

    void power() override { latch_ = 0x08; }
    void reset() override { power(); }
    bool ram_enabled() const override { return false; }
    Mirror mirror() const override { return latch_ & 0x08 ? hv_mirror(latch_ >> 4) : initial_mirror_; }
    std::size_t prg_index(std::uint16_t a) const override {
        const unsigned bank = latch_ & 0x0f;
        if (latch_ & 0x08) {
            if (!(latch_ & 1)) return bank_index(bank >> 1, 0x8000, a);
            return bank_index(bank, 0x4000, a);
        }
        return bank_index(a & 0x4000 ? bank | 7 : bank, 0x4000, a);
    }
    void write_prg(std::uint16_t, std::uint8_t value, std::uint64_t) override {
        if (!(latch_ & 0x20)) latch_ = value;
    }

private:
    void sync_state(StateArchive& state) override { state.fields(latch_); }

    std::uint8_t latch_{0x08};
};

}

std::span<const MapperRegistration> bootleg_latch_registrations() {
    static constexpr MapperRegistration entries[]{
        {{216, 0}, "RCM GS-2015 / Bonza", make_mapper<Mapper216>},
        {{229, 0}, "BMC 31-in-1", make_mapper<Mapper229>},
        {{231, 0}, "20-in-1 address-latch multicart", make_mapper<Mapper231>},
        {{272, 0}, "Akumajo Special: Boku Dracula-kun bootleg", make_mapper<Mapper272>},
        {{273, 0}, "Gremlins 2 bootleg", make_mapper<Mapper273>},
        {{277, 0}, "BMC-09-078 / BMC-DS-201", make_mapper<Mapper277>},
    };
    return entries;
}

}
