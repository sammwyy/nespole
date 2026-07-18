#include "nes/board.hpp"
#include "nes/mapper_registry.hpp"
#include "nes/state_archive.hpp"

namespace nespole::nes {
namespace {

template<class Board, class Base = Mapper>
class AvBoard : public CloneableMapper<Board, Base> {
public:
    using CloneableMapper<Board, Base>::CloneableMapper;
    bool ram_enabled() const override { return false; }
};

template<bool Agci = false>
class ColorDreams final : public AvBoard<ColorDreams<Agci>, DiscreteMapper> {
public:
    using AvBoard<ColorDreams<Agci>, DiscreteMapper>::AvBoard;
    void power() override { latch_ = 0; }
    std::size_t prg_index(std::uint16_t a) const override { return bank_index(latch_ & 3, 0x8000, a); }
    std::size_t chr_index(std::uint16_t a) const override { return bank_index(latch_ >> 4, 0x2000, a); }
    void write_memory_register(std::uint16_t a, std::uint8_t v, std::uint64_t, CartridgeMemory& memory) override {
        if (a < 0x8000) return;
        if constexpr (Agci) v = (v | 1) & memory.read(this->cpu_mapping(a, memory, MemoryOperation::Read), 0xff);
        latch_ = v;
    }

private:
    void sync_state(StateArchive& state) override { state.fields(latch_); }
    std::uint8_t latch_{};
};

class Bxrom final : public CloneableMapper<Bxrom> {
public:
    using CloneableMapper::CloneableMapper;
    void power() override { bank_ = 0; }
    bool bus_conflicts() const override { return true; }
    std::size_t prg_index(std::uint16_t a) const override { return bank_index(bank_, 0x8000, a); }
    void write_prg(std::uint16_t, std::uint8_t v, std::uint64_t) override { bank_ = v; }

private:
    void sync_state(StateArchive& state) override { state.fields(bank_); }
    std::uint8_t bank_{};
};

class Nina001 final : public CloneableMapper<Nina001> {
public:
    using CloneableMapper::CloneableMapper;
    void power() override { prg_ = 0; chr_ = {0, 1}; }
    bool legacy_work_ram() const override { return true; }
    std::size_t prg_index(std::uint16_t a) const override { return bank_index(prg_, 0x8000, a); }
    std::size_t chr_index(std::uint16_t a) const override { return bank_index(chr_[(a >> 12) & 1], 0x1000, a); }
    void write_memory_register(std::uint16_t a, std::uint8_t v, std::uint64_t, CartridgeMemory&) override {
        if (a == 0x7ffd) prg_ = v & 1;
        if (a == 0x7ffe || a == 0x7fff) chr_[a & 1] = v & 15;
    }

private:
    void sync_state(StateArchive& state) override { state.fields(prg_, chr_); }
    std::uint8_t prg_{};
    std::array<std::uint8_t, 2> chr_{0, 1};
};

std::unique_ptr<Mapper> legacy_mapper34(const RomHeader& header) {
    if (header.chr_rom_size > 0x2000) return make_mapper<Nina001>(header);
    return make_mapper<Bxrom>(header);
}

class Pci556 final : public AvBoard<Pci556> {
public:
    using AvBoard::AvBoard;
    void power() override { latch_ = 0; }
    Mirror mirror() const override { return Mirror::Vertical; }
    std::size_t prg_index(std::uint16_t a) const override { return bank_index(latch_ & 3, 0x8000, a); }
    std::size_t chr_index(std::uint16_t a) const override { return bank_index((latch_ >> 2) & 3, 0x2000, a); }
    void write_memory_register(std::uint16_t a, std::uint8_t v, std::uint64_t, CartridgeMemory&) override {
        if (a >= 0x7000 && a < 0x8000) latch_ = v;
    }

private:
    void sync_state(StateArchive& state) override { state.fields(latch_); }
    std::uint8_t latch_{};
};

template<bool Maxivision>
class ColorDreamsMulticart final : public AvBoard<ColorDreamsMulticart<Maxivision>> {
public:
    using AvBoard<ColorDreamsMulticart<Maxivision>>::AvBoard;
    void power() override { outer_ = inner_ = 0; }
    void reset() override { power(); }
    bool bus_conflicts() const override { return Maxivision; }
    Mirror mirror() const override { return Maxivision ? Mirror::Vertical : this->initial_mirror_; }
    std::size_t prg_index(std::uint16_t a) const override {
        return bank_index(((outer_ & 15) << 1) | (inner_ & 1), 0x8000, a);
    }
    std::size_t chr_index(std::uint16_t a) const override {
        const auto outer_chr = (Maxivision ? outer_ : outer_ >> 4) & 15;
        return bank_index((outer_chr << 3) | ((inner_ >> 4) & 7), 0x2000, a);
    }
    void write_memory_register(std::uint16_t a, std::uint8_t v, std::uint64_t, CartridgeMemory&) override {
        if (a >= 0x8000) inner_ = v;
        else if (a >= 0x6000) outer_ = v;
    }

private:
    void sync_state(StateArchive& state) override { state.fields(outer_, inner_); }
    std::uint8_t outer_{}, inner_{};
};

template<bool Multicart>
class Nina03 final : public AvBoard<Nina03<Multicart>> {
public:
    using AvBoard<Nina03<Multicart>>::AvBoard;
    void power() override { latch_ = 0; }
    Mirror mirror() const override {
        if constexpr (Multicart) return (latch_ & 0x80) ? Mirror::Vertical : Mirror::Horizontal;
        return this->initial_mirror_;
    }
    std::size_t prg_index(std::uint16_t a) const override {
        return bank_index((latch_ >> 3) & (Multicart ? 7 : 1), 0x8000, a);
    }
    std::size_t chr_index(std::uint16_t a) const override {
        const auto bank = (latch_ & 7) | (Multicart ? (latch_ & 0x40) >> 3 : 0);
        return bank_index(bank, 0x2000, a);
    }
    void write_memory_register(std::uint16_t a, std::uint8_t v, std::uint64_t, CartridgeMemory&) override {
        if ((a & 0xe100) == 0x4100) latch_ = v;
    }

private:
    void sync_state(StateArchive& state) override { state.fields(latch_); }
    std::uint8_t latch_{};
};

class Nina08 final : public AvBoard<Nina08> {
public:
    using AvBoard::AvBoard;
    void power() override { outer_ = inner_ = 0; }
    void reset() override { power(); }
    Mirror mirror() const override { return hv_mirror(outer_ >> 7); }
    std::size_t prg_index(std::uint16_t a) const override {
        const auto a15 = wide_bank() ? (inner_ >> 3) & 1 : outer_ & 1;
        return bank_index(outer_bank() | a15, 0x8000, a);
    }
    std::size_t chr_index(std::uint16_t a) const override {
        const auto a15 = wide_bank() ? (inner_ >> 2) & 1 : outer_ & 1;
        return bank_index((outer_bank() << 2) | (a15 << 2) | (inner_ & 3), 0x2000, a);
    }
    void write_memory_register(std::uint16_t a, std::uint8_t v, std::uint64_t, CartridgeMemory&) override {
        if (a >= 0x8000) {
            if (color_dreams()) inner_ = ((v & 1) << 3) | ((v >> 4) & 7);
            return;
        }
        if (submapper_ == 1) {
            if (a < 0x4100) return;
            if (a & 0x0200) outer_ = v;
            else if (a & 0x0100) inner_ = v;
            return;
        }
        const auto port = a & 0xc180;
        if (port == 0x4180) outer_ = v;
        else if (port == 0x4100 && !color_dreams()) inner_ = v;
    }

private:
    bool wide_bank() const { return outer_ & 0x40; }
    bool color_dreams() const { return outer_ & 0x20; }
    // The dump packs the 1 MiB pair after the first 512 KiB chip, which has no A19.
    unsigned outer_bank() const { return color_dreams() ? 16 + (outer_ & 0x1e) : outer_ & 0x0e; }
    void sync_state(StateArchive& state) override { state.fields(outer_, inner_); }
    std::uint8_t outer_{}, inner_{};
};

class Maxi15 final : public AvBoard<Maxi15> {
public:
    using AvBoard::AvBoard;
    void power() override { outer_ = inner_ = 0; }
    void reset() override { power(); }
    bool bus_conflicts() const override { return true; }
    Mirror mirror() const override { return (outer_ & 0x80) ? Mirror::Horizontal : Mirror::Vertical; }
    std::size_t prg_index(std::uint16_t a) const override {
        const auto bank = nina_mode() ? (outer_ & 0x0e) | (inner_ & 1) : outer_ & 0x0f;
        return bank_index(bank | ((outer_ & 0x20) >> 1), 0x8000, a);
    }
    std::size_t chr_index(std::uint16_t a) const override {
        const auto bank = nina_mode() ? ((outer_ & 0x0e) << 2) | ((inner_ >> 4) & 7)
                                     : ((outer_ & 0x0f) << 2) | ((inner_ >> 4) & 3);
        return bank_index(bank | ((outer_ & 0x20) << 1), 0x2000, a);
    }
    MemoryMapping cpu_mapping(std::uint16_t a, const CartridgeMemory& memory, MemoryOperation op) const override {
        if (a >= 0x8000 && upper_rom() &&
            ((outer_ & 0x10) || prg_index(a) >= memory.bytes(MemoryRegion::PrgRom).size())) return {};
        return Mapper::cpu_mapping(a, memory, op);
    }
    MemoryMapping chr_mapping(std::uint16_t a, const CartridgeMemory& memory, MemoryOperation op) const override {
        if (upper_rom() && ((outer_ & 0x10) || chr_index(a) >= memory.bytes(MemoryRegion::ChrRom).size()))
            return {MemoryRegion::Fill, a & std::size_t{0xff}, MemoryAccess::Read};
        return Mapper::chr_mapping(a, memory, op);
    }
    CpuBusValue cpu_read(std::uint16_t a, CpuBusValue mapped) override {
        if (mapped.mask) latch(a, mapped.value);
        return mapped;
    }
    void write_prg(std::uint16_t a, std::uint8_t v, std::uint64_t) override { latch(a, v); }

private:
    bool nina_mode() const { return outer_ & 0x40; }
    bool upper_rom() const { return outer_ & 0x20; }
    void latch(std::uint16_t a, std::uint8_t v) {
        if (a >= 0xff80 && a <= 0xff9f && !(outer_ & 0x3f)) outer_ = v;
        if (a >= 0xffe8 && a <= 0xfff7) inner_ = v;
    }
    void sync_state(StateArchive& state) override { state.fields(outer_, inner_); }
    std::uint8_t outer_{}, inner_{};
};

}

std::span<const MapperRegistration> ave_registrations() {
    static constexpr MapperRegistration entries[]{
        {{11, 0}, "Color Dreams", make_mapper<ColorDreams<>>},
        {{11, 1}, "Color Dreams (no bus conflicts)", make_mapper<ColorDreams<>>},
        {{11, 2}, "Color Dreams (bus conflicts)", make_mapper<ColorDreams<>>},
        {{34, 0}, "BNROM / NINA-001", legacy_mapper34},
        {{34, 1}, "NINA-001/NINA-002", make_mapper<Nina001>},
        {{34, 2}, "BNROM", make_mapper<Bxrom>},
        {{38, 0}, "Bit Corp PCI556", make_mapper<Pci556>},
        {{46, 0}, "Rumble Station", make_mapper<ColorDreamsMulticart<false>>},
        {{79, 0}, "AVE NINA-03/NINA-06", make_mapper<Nina03<false>>},
        {{113, 0}, "HES NTD-8", make_mapper<Nina03<true>>},
        {{144, 0}, "AGCI 50282", make_mapper<ColorDreams<true>>},
        {{146, 0}, "Sachen 3015/SA-016 (NINA-03 alias)", make_mapper<Nina03<false>>},
        {{234, 0}, "AVE Maxi 15", make_mapper<Maxi15>},
        {{487, 0}, "AVE NINA-08", make_mapper<Nina08>},
        {{487, 1}, "AVE NINA-08 prototype", make_mapper<Nina08>},
        {{493, 0}, "AVE Maxivision prototype", make_mapper<ColorDreamsMulticart<true>>},
    };
    return entries;
}

}
