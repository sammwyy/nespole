#include "nes/board.hpp"
#include "nes/mapper_registry.hpp"
#include "nes/mmc3.hpp"
#include "nes/sachen.hpp"
#include "nes/state_archive.hpp"

namespace nespole::nes {
namespace {

constexpr auto extra_chr = MemoryRegion::Board;
constexpr auto extra_vram = static_cast<MemoryRegion>(static_cast<unsigned>(MemoryRegion::Board) + 1);

MemoryRegion chr_ram_region(const CartridgeMemory& memory, std::size_t capacity) {
    for (auto region : {MemoryRegion::ChrRam, MemoryRegion::ChrNvram})
        if (memory.bytes(region).size() >= capacity) return region;
    return extra_chr;
}

class StreetHeroes final : public CloneableMapper<StreetHeroes, Mmc3> {
public:
    explicit StreetHeroes(const RomHeader& header) : CloneableMapper(header) {
        initial_mirror_ = Mirror::Four;
    }

    void power() override {
        Mmc3::power();
        latch_ = 0;
    }

    void configure_memory(CartridgeMemory& memory) const override {
        if (chr_ram_region(memory, 0x2000) == extra_chr) memory.add_board_region(extra_chr, 0x2000, false);
    }

    unsigned dip_count() const override { return 1; }

    CpuBusValue cpu_peek(std::uint16_t a, CpuBusValue mapped) const override {
        return a == 0x4100 ? CpuBusValue{std::uint8_t(dip_value() << 7), 0x80} : mapped;
    }

    void write_memory_register(std::uint16_t a, std::uint8_t value, std::uint64_t cycle,
                               CartridgeMemory& memory) override {
        if (a == 0x4100) latch_ = value & 0x4f;
        else Mmc3::write_memory_register(a, value, cycle, memory);
    }

    std::size_t chr_index(std::uint16_t a) const override {
        constexpr unsigned chr_high_pins[]{3, 2, 0, 1};
        const auto high = (latch_ >> chr_high_pins[(a >> 11) & 3]) & 1;
        return bank_index(chr_bank(a) | (high << 8), 0x400, a);
    }

    MemoryMapping chr_mapping(std::uint16_t a, const CartridgeMemory& memory, MemoryOperation op) const override {
        if (!(latch_ & 0x40)) return Mmc3::chr_mapping(a, memory, op);
        return {chr_ram_region(memory, 0x2000), a & 0x1fffu, MemoryAccess::ReadWrite};
    }

private:
    void sync_state(StateArchive& state) override {
        Mmc3::sync_state(state);
        state.field(latch_);
        state.valid &= !(latch_ & ~0x4f);
    }

    std::uint8_t latch_{};
};

class Sachen89433 final : public CloneableMapper<Sachen89433> {
public:
    explicit Sachen89433(const RomHeader& header) : CloneableMapper(header) {
        chr_ram_size_ = 0x8000;
    }

    void power() override { reset(); }
    void reset() override { prg_ = chr_ = mode_ = 0; }
    bool ram_enabled() const override { return false; }
    Mirror mirror() const override { return hv_mirror(mode_ >> 4); }

    std::size_t prg_index(std::uint16_t a) const override {
        return (mode_ & 1) ? bank_index(prg_ >> 1, 0x4000, a) : bank_index(prg_ >> 2, 0x8000, a);
    }

    std::size_t chr_index(std::uint16_t a) const override { return bank_index(chr_, 0x2000, a); }

    MemoryMapping cpu_mapping(std::uint16_t a, const CartridgeMemory& memory, MemoryOperation op) const override {
        if (a >= 0x6000 && a < 0x8000) return {MemoryRegion::Fill, 0, MemoryAccess::Read};
        return Mapper::cpu_mapping(a, memory, op);
    }

    void write_memory_register(std::uint16_t a, std::uint8_t value, std::uint64_t, CartridgeMemory&) override {
        if (sachen_expansion_selected(a)) {
            switch (a & 3) {
            case 0: prg_ = value & 0x7e; break;
            case 1: chr_ = value & 3; break;
            case 2: mode_ = value & 0x15; break;
            }
        } else if (a >= 0x8000 && (mode_ & 4)) chr_ = value & 3;
    }

private:
    void sync_state(StateArchive& state) override {
        state.fields(prg_, chr_, mode_);
        state.valid &= !(prg_ & ~0x7e) && chr_ < 4 && !(mode_ & ~0x15);
    }

    std::uint8_t prg_{}, chr_{}, mode_{};
};

class ZhongguoDaheng final : public CloneableMapper<ZhongguoDaheng, Mmc3> {
public:
    explicit ZhongguoDaheng(const RomHeader& header) : CloneableMapper(header) {
        initial_mirror_ = Mirror::Vertical;
    }

    void power() override {
        Mmc3::power();
        banks_ = {0, 2, 4, 5, 6, 7, 0, 1};
        mode_ = 0;
    }

    void reset() override { power(); }
    bool ram_enabled() const override { return true; }
    std::optional<std::size_t> fixed_prg_ram_size() const override { return 0x2000; }
    Mirror mirror() const override { return mode_ == 1 ? Mirror::Four : Mmc3::mirror(); }

    void configure_memory(CartridgeMemory& memory) const override {
        if (chr_ram_region(memory, 0x1000) == extra_chr) memory.add_board_region(extra_chr, 0x1000, false);
        memory.add_board_region(extra_vram, 0x1000, false);
    }

    void write_memory_register(std::uint16_t a, std::uint8_t value, std::uint64_t cycle,
                               CartridgeMemory& memory) override {
        if (a >= 0x4020 && a < 0x6000 && (a & 0x100)) mode_ = value;
        else Mmc3::write_memory_register(a, value, cycle, memory);
    }

    MemoryMapping chr_mapping(std::uint16_t a, const CartridgeMemory& memory, MemoryOperation op) const override {
        if (!(mode_ & 2)) return Mmc3::chr_mapping(a, memory, op);
        return {chr_ram_region(memory, 0x1000), a & 0xfffu, MemoryAccess::ReadWrite};
    }

    MemoryMapping nametable_mapping(std::uint16_t a, MemoryOperation op) const override {
        if (mode_ != 1) return Mmc3::nametable_mapping(a, op);
        return {extra_vram, a & 0xfffu, MemoryAccess::ReadWrite};
    }

private:
    void sync_state(StateArchive& state) override {
        Mmc3::sync_state(state);
        state.field(mode_);
    }

    std::uint8_t mode_{};
};

class SachenSa9602b final : public CloneableMapper<SachenSa9602b, Mmc3> {
public:
    explicit SachenSa9602b(const RomHeader& header)
        : CloneableMapper(header), use_header_nvram_(header.chr_nvram_size == 0x8000 &&
              !header.chr_ram_size && !header.prg_ram_size && !header.prg_nvram_size) {}

    void power() override {
        Mmc3::power();
        outer_ = 0;
    }

    bool uses_header_ram() const override { return use_header_nvram_; }
    bool ram_enabled() const override { return false; }

    void configure_memory(CartridgeMemory& memory) const override {
        if (!use_header_nvram_) memory.add_board_region(extra_chr, 0x8000, true);
    }

    std::size_t prg_index(std::uint16_t a) const override {
        const auto fixed = a >= 0xe000 || ((a & 0xe000) == ((select_ & 0x40) ? 0x8000 : 0xc000));
        const auto outer = outer_ == 3 && prg_size_ == 0x180000 ? 2 : outer_;
        return bank_index(prg_bank(a, 0x3f) | (fixed ? 0 : outer << 6), 0x2000, a);
    }

    MemoryMapping chr_mapping(std::uint16_t a, const CartridgeMemory&, MemoryOperation) const override {
        return {use_header_nvram_ ? MemoryRegion::ChrNvram : extra_chr,
                bank_index(chr_bank(a) & 0x1f, 0x400, a), MemoryAccess::ReadWrite};
    }

    void write_prg(std::uint16_t a, std::uint8_t value, std::uint64_t cycle) override {
        if ((a & 0xe001) == 0x8001 && (select_ & 7) < 6) outer_ = value >> 6;
        Mmc3::write_prg(a, value, cycle);
    }

private:
    void sync_state(StateArchive& state) override {
        Mmc3::sync_state(state);
        state.field(outer_);
        state.valid &= outer_ < 4;
    }

    const bool use_header_nvram_;
    std::uint8_t outer_{};
};

class Sachen3014 final : public CloneableMapper<Sachen3014> {
public:
    using CloneableMapper::CloneableMapper;

    void power() override { latch_ = 0; }
    bool ram_enabled() const override { return false; }
    bool bus_conflicts() const override { return true; }
    std::size_t chr_index(std::uint16_t a) const override { return bank_index(latch_ & 1, 0x2000, a); }
    void write_prg(std::uint16_t, std::uint8_t value, std::uint64_t) override { latch_ = value >> 4; }

    CpuBusValue cpu_peek(std::uint16_t a, CpuBusValue mapped) const override {
        if ((a & 0xf000) == 0xe000) return {std::uint8_t((mapped.value & 0xf0) | latch_), 0xff};
        return mapped;
    }

private:
    void sync_state(StateArchive& state) override {
        state.field(latch_);
        state.valid &= latch_ < 16;
    }

    std::uint8_t latch_{};
};

class Sachen3013 final : public CloneableMapper<Sachen3013> {
public:
    using CloneableMapper::CloneableMapper;

    bool ram_enabled() const override { return false; }
    std::size_t prg_index(std::uint16_t a) const override { return a & 0x3fff; }

    MemoryMapping cpu_mapping(std::uint16_t a, const CartridgeMemory& memory, MemoryOperation op) const override {
        if (a >= 0x8000 && a < 0xc000) return {MemoryRegion::Fill, 0x3a, MemoryAccess::Read};
        return Mapper::cpu_mapping(a, memory, op);
    }
};

}

std::span<const MapperRegistration> sachen_later_registrations() {
    static constexpr MapperRegistration entries[]{
        {{262, 0}, "Sachen Street Heroes (SHERO)", make_mapper<StreetHeroes>},
        {{403, 0}, "Sachen 89433", make_mapper<Sachen89433>},
        {{512, 0}, "Sachen Zhongguo Daheng", make_mapper<ZhongguoDaheng>},
        {{513, 0}, "Sachen SA-9602B", make_mapper<SachenSa9602b>},
        {{533, 0}, "Sachen 3014", make_mapper<Sachen3014>},
        {{553, 0}, "Sachen 3013", make_mapper<Sachen3013>},
    };
    return entries;
}

}
