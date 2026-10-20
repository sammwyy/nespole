#include "nes/board.hpp"
#include "nes/mapper_registry.hpp"
#include "nes/mmc1.hpp"
#include "nes/mmc3.hpp"
#include "nes/vrc2_vrc4.hpp"
#include "nes/state_archive.hpp"

namespace nespole::nes {
namespace {

class HuangVrc2 : public Vrc2Vrc4 {
public:
    explicit HuangVrc2(const RomHeader& header) : Vrc2Vrc4(header, {{1, 2}, VrcChip::Vrc2}) {}

    void initialize(bool somari) {
        reset();
        prg_banks_[1] = 1;
        for (unsigned i = 0; i < chr_banks_.size(); ++i) chr_banks_[i] = somari ? 0xff : i;
    }

    using Vrc2Vrc4::prg_bank;
    using Vrc2Vrc4::sync_state;
};

class HuangMmc1 : public Mmc1 {
public:
    using Mmc1::Mmc1;
    using Mmc1::sync_state;

    unsigned prg_page(std::uint16_t a) const {
        const auto selected = banks_[2] & 15;
        const auto bank = prg_bank(a, selected, 15);
        return banks_[2] & 16 ? (bank & 7) | (selected & 8) : bank;
    }
};

class Huang final : public CloneableMapper<Huang, Mmc3> {
public:
    explicit Huang(const RomHeader& header)
        : CloneableMapper(header), vrc2_(header), mmc1_(header), sl1632_(header.mapper == 14),
          huang2_(!sl1632_ && (submapper_ == 2 ||
              (header.format == RomFormat::INes && prg_size_ == 0x20000 && header.chr_rom_size == 0x20000))) {
        power();
    }

    bool accepts_memory_layout(const RomHeader& header) const override {
        return header.prg_rom_size >= 0x4000 && Mapper::accepts_memory_layout(header);
    }

    void power() override {
        game_ = 0;
        initialize_chips();
    }

    void reset() override {
        if (multicart()) {
            game_ = (game_ + 1) % 5;
            initialize_chips();
        }
    }

    std::size_t prg_index(std::uint16_t a) const override {
        const auto chip = mode();
        const auto mask = multicart() ? (game_ ? 0x0fu : 0x1fu) :
                          sl1632_ && chip == Mode::Vrc2 ? 0x1fu : 0x3fu;
        const auto base = game_ ? (game_ + 1) * 0x10u : 0;
        if (chip == Mode::Mmc1) {
            auto bank = mmc1_.prg_page(a);
            if (huang2_) bank >>= 1;
            return bank_index((base >> 1) | (bank & (mask >> 1)), 0x4000, a);
        }
        const auto last = prg_size_ / 0x2000 - 1;
        const auto bank = chip == Mode::Mmc3 ? prg_bank(a, last) : vrc2_.prg_bank(a, last);
        return bank_index(base | (bank & mask), 0x2000, a);
    }

    std::size_t chr_index(std::uint16_t a) const override {
        const auto mask = game_ ? 0x7fu : 0xffu;
        const auto base = game_ ? (game_ + 1) * 0x80u : 0;
        if (mode() == Mode::Mmc1) {
            const auto bank = mmc1_.chr_index(a) >> 10;
            return bank_index(base | (bank & mask), 0x400, a);
        }
        const auto bank = mode() == Mode::Mmc3 ? chr_bank(a) : vrc2_.chr_index(a) >> 10;
        const unsigned outer_pin = sl1632_ ? (a < 0x1000 ? 3 : a < 0x1800 ? 5 : 7) : 2;
        const auto outer = ((latch_ >> outer_pin) & 1u) << 8;
        return bank_index(base | outer | (bank & mask), 0x400, a);
    }

    Mirror mirror() const override {
        switch (mode()) {
        case Mode::Vrc2: return vrc2_.mirror();
        case Mode::Mmc3: return Mmc3::mirror();
        case Mode::Mmc1: return mmc1_.mirror();
        }
        return initial_mirror_;
    }

    bool legacy_work_ram() const override { return false; }
    bool ram_enabled() const override { return mode() != Mode::Mmc3 || Mmc3::ram_enabled(); }
    bool ram_write_protected() const override { return mode() == Mode::Mmc3 && Mmc3::ram_write_protected(); }

    void write_memory_register(std::uint16_t a, std::uint8_t v, std::uint64_t cycle,
                               CartridgeMemory& memory) override {
        if (!sl1632_ && (a & 0xe100) == 0x4100) {
            latch_ = v;
            if (mode() == Mode::Mmc1 && submapper_ != 1) mmc1_.write_prg(0x8000, 0x80, cycle);
            return;
        }
        Mmc3::write_memory_register(a, v, cycle, memory);
    }

    void write_prg(std::uint16_t a, std::uint8_t v, std::uint64_t cycle) override {
        if (sl1632_ && a == 0xa131) {
            latch_ = v;
            return;
        }
        switch (mode()) {
        case Mode::Vrc2: vrc2_.write_prg(a, v, cycle); break;
        case Mode::Mmc3: Mmc3::write_prg(a, v, cycle); break;
        case Mode::Mmc1: mmc1_.write_prg(a, v, cycle); break;
        }
    }

    void clock_m2(std::uint64_t cycle) override {
        if (mode() == Mode::Mmc3) Mmc3::clock_m2(cycle);
    }

    void ppu_bus(const PpuBusEvent& event) override {
        if (mode() == Mode::Mmc3) Mmc3::ppu_bus(event);
    }

    bool irq() const override { return mode() == Mode::Mmc3 && Mmc3::irq(); }

private:
    enum class Mode { Vrc2, Mmc3, Mmc1 };

    Mode mode() const {
        if (!sl1632_ && (latch_ & 2)) return Mode::Mmc1;
        const unsigned mmc3_select = sl1632_ ? 0x02 : 0x01;
        return (latch_ & mmc3_select) ? Mode::Mmc3 : Mode::Vrc2;
    }

    bool multicart() const { return !sl1632_ && submapper_ == 3; }

    void initialize_chips() {
        Mmc3::power();
        banks_ = {0, 2, 4, 5, 6, 7, 0, 1};
        vrc2_.initialize(!sl1632_);
        mmc1_.power();
        latch_ = sl1632_ ? 0 : 1;
    }

    void sync_state(StateArchive& state) override {
        Mmc3::sync_state(state);
        vrc2_.sync_state(state);
        if (!sl1632_) mmc1_.sync_state(state);
        state.fields(latch_, game_);
        state.valid &= game_ <= (multicart() ? 4 : 0);
    }

    HuangVrc2 vrc2_;
    HuangMmc1 mmc1_;
    const bool sl1632_, huang2_;
    std::uint8_t latch_{}, game_{};
};

constexpr std::uint8_t protection_xor[256]{
    0x59, 0x59, 0x59, 0x59, 0x59, 0x59, 0x59, 0x59, 0x59, 0x49, 0x19, 0x09, 0x59, 0x49, 0x19, 0x09,
    0x59, 0x59, 0x59, 0x59, 0x59, 0x59, 0x59, 0x59, 0x51, 0x41, 0x11, 0x01, 0x51, 0x41, 0x11, 0x01,
    0x59, 0x59, 0x59, 0x59, 0x59, 0x59, 0x59, 0x59, 0x59, 0x49, 0x19, 0x09, 0x59, 0x49, 0x19, 0x09,
    0x59, 0x59, 0x59, 0x59, 0x59, 0x59, 0x59, 0x59, 0x51, 0x41, 0x11, 0x01, 0x51, 0x41, 0x11, 0x01,
    0x00, 0x10, 0x40, 0x50, 0x00, 0x10, 0x40, 0x50, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x08, 0x18, 0x48, 0x58, 0x08, 0x18, 0x48, 0x58, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x10, 0x40, 0x50, 0x00, 0x10, 0x40, 0x50, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x08, 0x18, 0x48, 0x58, 0x08, 0x18, 0x48, 0x58, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x59, 0x59, 0x59, 0x59, 0x59, 0x59, 0x59, 0x59, 0x58, 0x48, 0x18, 0x08, 0x58, 0x48, 0x18, 0x08,
    0x59, 0x59, 0x59, 0x59, 0x59, 0x59, 0x59, 0x59, 0x50, 0x40, 0x10, 0x00, 0x50, 0x40, 0x10, 0x00,
    0x59, 0x59, 0x59, 0x59, 0x59, 0x59, 0x59, 0x59, 0x58, 0x48, 0x18, 0x08, 0x58, 0x48, 0x18, 0x08,
    0x59, 0x59, 0x59, 0x59, 0x59, 0x59, 0x59, 0x59, 0x50, 0x40, 0x10, 0x00, 0x50, 0x40, 0x10, 0x00,
    0x01, 0x11, 0x41, 0x51, 0x01, 0x11, 0x41, 0x51, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x09, 0x19, 0x49, 0x59, 0x09, 0x19, 0x49, 0x59, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x01, 0x11, 0x41, 0x51, 0x01, 0x11, 0x41, 0x51, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x09, 0x19, 0x49, 0x59, 0x09, 0x19, 0x49, 0x59, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
};

class Gouder37017 final : public CloneableMapper<Gouder37017, Mmc3> {
public:
    using CloneableMapper::CloneableMapper;

    void power() override {
        Mmc3::power();
        bank_latch_ = 0x11;
        protection_index_ = 0;
        protection_data_.fill(0);
    }

    bool legacy_work_ram() const override { return false; }

    std::size_t prg_index(std::uint16_t a) const override {
        const auto bank = submapper_ == 1 ? banks_[6] >> 2 : (bank_latch_ & 1u) | ((bank_latch_ >> 3) & 2u);
        return bank_index(bank, 0x8000, a);
    }

    Mirror mirror() const override {
        return submapper_ == 1 ? Mmc3::mirror() : hv_mirror(bank_latch_ >> 5);
    }

    CpuBusValue cpu_peek(std::uint16_t a, CpuBusValue mapped) const override {
        if (!submapper_ && (a & 0xf800) == 0x5800) return {protection_data_[a & 3], 0xff};
        return mapped;
    }

    bool cpu_write(std::uint16_t a, std::uint8_t v, std::uint64_t) override {
        if (submapper_) return false;
        switch (a & 0xf800) {
        case 0x4800: case 0x6800: bank_latch_ = v; return true;
        case 0x5000: protection_index_ = v; return true;
        case 0x5800: protection_data_[a & 3] = v ^ protection_xor[protection_index_]; return true;
        default: return false;
        }
    }

private:
    void sync_state(StateArchive& state) override {
        Mmc3::sync_state(state);
        if (!submapper_) state.fields(bank_latch_, protection_index_, protection_data_);
    }

    std::uint8_t bank_latch_{0x11}, protection_index_{};
    std::array<std::uint8_t, 4> protection_data_{};
};

}

std::span<const MapperRegistration> supertone_registrations() {
    static constexpr MapperRegistration entries[]{
        {{14, 0}, "Gouder SL-1632", make_mapper<Huang>},
        {{116, 0}, "SOMARI-W (Huang-1)", make_mapper<Huang>},
        {{116, 1}, "SOMARI-P (Huang-1)", make_mapper<Huang>},
        {{116, 2}, "SOMARI (Huang-2)", make_mapper<Huang>},
        {{116, 3}, "Gouder SL-FC5-1", make_mapper<Huang>},
        {{208, 0}, "Gouder SL-37017", make_mapper<Gouder37017>},
        {{208, 1}, "Gouder Street Fighter IV (32 KiB MMC3)", make_mapper<Gouder37017>},
    };
    return entries;
}

}
