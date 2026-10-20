#include "nes/board.hpp"
#include "nes/mapper_registry.hpp"
#include "nes/pic16c54.hpp"
#include "nes/state_archive.hpp"

namespace nespole::nes {
namespace {

template<class Board>
class FineBanking : public CloneableMapper<Board> {
public:
    using CloneableMapper<Board>::CloneableMapper;

    std::size_t prg_index(std::uint16_t a) const override {
        const unsigned slot = (a >> 13) & 3;
        return bank_index(slot == 3 ? this->prg_size_ / 0x2000 - 1 : prg_[slot], 0x2000, a);
    }
    std::size_t chr_index(std::uint16_t a) const override {
        return bank_index(chr_[(a >> 10) & 7], 0x400, a);
    }
    MemoryMapping nametable_mapping(std::uint16_t a, MemoryOperation) const override {
        return {MemoryRegion::Ciram, bank_index(nt_[(a >> 10) & 3], 0x400, a), MemoryAccess::ReadWrite};
    }

protected:
    void sync_state(StateArchive& state) override {
        state.fields(prg_, chr_, nt_);
        for (auto page : nt_) state.valid &= page <= 1;
    }

    std::array<std::uint8_t, 3> prg_{};
    std::array<std::uint8_t, 8> chr_{};
    std::array<std::uint8_t, 4> nt_{};
};

class Gryzor final : public FineBanking<Gryzor> {
public:
    using FineBanking::FineBanking;

    void power() override {
        prg_ = {12, 13, 14};
        chr_ = {0, 1, 2, 3, 4, 5, 6, 7};
        nt_ = {0, 1, 0, 1};
    }
    bool ram_enabled() const override { return false; }
    void write_prg(std::uint16_t a, std::uint8_t v, std::uint64_t) override {
        if (a & 0x10) {
            if (!(a & 8)) chr_[a & 7] = v & 0x7f;
            else if (!(a & 4)) nt_[a & 3] = v & 1;
        } else {
            const unsigned slot = (a >> 13) & 3;
            if (slot < 3) prg_[slot] = v & 0x0f;
        }
    }
};

class Rt01 final : public CloneableMapper<Rt01> {
public:
    using CloneableMapper::CloneableMapper;

    bool ram_enabled() const override { return false; }
    void power() override { random_ = 1; }
    CpuBusValue cpu_peek(std::uint16_t a, CpuBusValue mapped) const override {
        if (weak_bits(a)) return {std::uint8_t(0xf2 | (random_ & 0x0d)), 0xff};
        return mapped;
    }
    CpuBusValue cpu_read(std::uint16_t a, CpuBusValue mapped) override {
        if (weak_bits(a)) {
            random_ ^= random_ << 13;
            random_ ^= random_ >> 17;
            random_ ^= random_ << 5;
        }
        return cpu_peek(a, mapped);
    }

private:
    static bool weak_bits(std::uint16_t a) {
        const auto page = a & 0xff80;
        return page == 0xce80 || page == 0xfe80;
    }
    void sync_state(StateArchive& state) override {
        state.fields(random_);
        state.valid &= random_ != 0;
    }
    std::uint32_t random_{1};
};

class SangokushiBootleg final : public FineBanking<SangokushiBootleg> {
public:
    using FineBanking::FineBanking;

    void power() override {
        prg_ = {0, 1, 2};
        chr_ = {0, 1, 2, 3, 4, 5, 6, 7};
        nt_ = {0, 0, 1, 1};
        counter_ = 0;
        irq_ = false;
    }
    std::optional<std::size_t> fixed_prg_ram_size() const override { return 0x2000; }
    void write_prg(std::uint16_t a, std::uint8_t v, std::uint64_t) override {
        switch (a & 0xe400) {
        case 0x8400: counter_ = (counter_ & 0xff00) | v; return;
        case 0xa400: counter_ = (counter_ & 0xff) | (v << 8); irq_ = false; return;
        }
        if (a & 0x400) return;
        if (a < 0xc000) chr_[(a >> 11) & 7] = v;
        else if (a < 0xe000) nt_[(a >> 11) & 3] = v & 1;
        else if (a < 0xf800) prg_[(a >> 11) & 3] = v & 0x1f;
    }
    void clock_m2(std::uint64_t) override {
        if ((counter_ & 0x8000) && !++counter_) irq_ = true;
    }
    bool irq() const override { return irq_; }

private:
    void sync_state(StateArchive& state) override {
        FineBanking::sync_state(state);
        state.fields(counter_, irq_);
    }
    std::uint16_t counter_{};
    bool irq_{};
};

class FineStudio final : public FineBanking<FineStudio> {
public:
    using FineBanking::FineBanking;

    void power() override {
        prg_.fill(0);
        chr_.fill(0);
        nt_.fill(0);
        counter_ = 0;
        enabled_ = irq_ = false;
    }
    bool ram_enabled() const override { return false; }
    void write_prg(std::uint16_t a, std::uint8_t v, std::uint64_t) override {
        const unsigned slot = a & 3;
        switch (a & 0x8070) {
        case 0x8000: if (slot < 3) prg_[slot] = v; break;
        case 0x8010:
            chr_[slot] = v;
            if (submapper_ == 1) nt_[slot] = v >> 7;
            break;
        case 0x8020: chr_[4 + slot] = v; break;
        case 0x8030: counter_ = 0; enabled_ = true; break;
        case 0x8040: enabled_ = irq_ = false; break;
        case 0x8050: if (submapper_ == 0) nt_[slot] = v & 1; break;
        }
    }
    void clock_m2(std::uint64_t) override {
        counter_ = (counter_ + 1) & counter_mask();
        if (enabled_ && !counter_) irq_ = true;
    }
    bool irq() const override { return irq_; }

private:
    unsigned counter_mask() const { return submapper_ == 1 ? 0xfff : 0x3ff; }
    void sync_state(StateArchive& state) override {
        FineBanking::sync_state(state);
        state.fields(counter_, enabled_, irq_);
        state.valid &= counter_ <= counter_mask();
    }
    std::uint16_t counter_{};
    bool enabled_{}, irq_{};
};

class Block3d final : public CloneableMapper<Block3d> {
public:
    using CloneableMapper::CloneableMapper;

    bool accepts_memory_layout(const RomHeader& header) const override {
        return header.prg_rom_size == 0x8000 && !header.chr_rom_size;
    }
    bool ram_enabled() const override { return false; }
    std::string_view misc_rom_layout_error(unsigned count, std::size_t size) const override {
        if (count != 1 || size != Pic16c54::program_bytes)
            return "NES mapper 355 requires one 1024-byte PIC16C54 program declared as a Misc ROM";
        return {};
    }
    void load_misc_rom(std::span<const std::uint8_t> bytes) override { pic_.load(bytes); }
    void power() override {
        pic_.power();
        divider_ = 0;
    }
    void clock_m2(std::uint64_t, CartridgeMemory&, std::uint16_t a) override {
        divider_ = (divider_ + 1) & 3;
        if (divider_) return;
        const std::uint8_t port_a = 1 | ((a >> 5) & 2) | ((a >> 3) & 4) | ((a >> 1) & 8);
        const std::uint8_t port_b = ((a >> 12) & 1) | ((a >> 6) & 2) | ((a >> 8) & 0xc) |
                                    ((a >> 5) & 0x10) | ((a >> 3) & 0x20) | ((a >> 7) & 0xc0);
        pic_.clock(port_a, port_b);
    }
    bool irq() const override { return pic_.port_a_low(1); }

private:
    void sync_state(StateArchive& state) override {
        state.fields(divider_);
        state.valid &= divider_ < 4;
        pic_.sync_state(state);
    }
    Pic16c54 pic_;
    std::uint8_t divider_{};
};

class CroakyKaraoke final : public CloneableMapper<CroakyKaraoke> {
public:
    using CloneableMapper::CloneableMapper;

    bool accepts_memory_layout(const RomHeader& header) const override {
        return Mapper::accepts_memory_layout(header) && !header.chr_rom_size;
    }
    bool ram_enabled() const override { return false; }
    void power() override { bank_ = mode_ = 0; }
    void reset() override { power(); }
    Mirror mirror() const override { return hv_mirror(mode_); }
    std::size_t prg_index(std::uint16_t a) const override {
        return bank_index(bank_, mode_ & 4 ? 0x8000 : 0x4000, a);
    }
    void write_memory_register(std::uint16_t a, std::uint8_t v, std::uint64_t, CartridgeMemory&) override {
        switch (a & 0xf300) {
        case 0x5000: bank_ = v; break;
        case 0x5200: mode_ = v; break;
        }
    }

private:
    void sync_state(StateArchive& state) override { state.fields(bank_, mode_); }
    std::uint8_t bank_{}, mode_{};
};

}

std::span<const MapperRegistration> bootleg_asic_registrations() {
    static constexpr MapperRegistration entries[]{
        {{326, 0}, "Gryzor bootleg", make_mapper<Gryzor>},
        {{328, 0}, "RT-01", make_mapper<Rt01>},
        {{330, 0}, "Sangokushi II bootleg", make_mapper<SangokushiBootleg>},
        {{355, 0}, "3D-BLOCK", make_mapper<Block3d>},
        {{417, 0}, "Fine Studio Batman", make_mapper<FineStudio>},
        {{417, 1}, "Fine Studio RoboCop", make_mapper<FineStudio>},
        {{476, 0}, "Croaky Karaoke", make_mapper<CroakyKaraoke>},
    };
    return entries;
}

}
