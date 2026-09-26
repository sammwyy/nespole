#include "common/patch.hpp"
#include "nes/board.hpp"
#include "nes/mapper_registry.hpp"
#include "nes/state_archive.hpp"

namespace nespole::nes {
namespace {

class Mapper240 final : public CloneableMapper<Mapper240> {
public:
    using CloneableMapper::CloneableMapper;

    void power() override { latch_ = 0; }
    std::optional<std::size_t> fixed_prg_ram_size() const override { return 0x2000; }
    std::size_t prg_index(std::uint16_t a) const override { return bank_index(latch_ >> 4, 0x8000, a); }
    std::size_t chr_index(std::uint16_t a) const override { return bank_index(latch_ & 15, 0x2000, a); }

    void identify_rom(const RomHeader& header, std::span<const std::uint8_t> payload) override {
        // Both PCBs use submapper 0. The Taiwan Sheng Huo Lie Zhuan dump selects the A8 decode.
        sheng_huo_ = sheng_huo_ || (header.prg_rom_size == 0x20000 && header.chr_rom_size == 0x20000 &&
                                   crc32(payload) == 0xdddc56b8u);
    }

    void write_memory_register(std::uint16_t a, std::uint8_t v, std::uint64_t, CartridgeMemory&) override {
        if (sheng_huo_ ? (a & 0xe100) == 0x4100 : (a & 0xe800) == 0x4800) latch_ = v;
    }

private:
    void sync_state(StateArchive& state) override { state.fields(latch_); }

    bool sheng_huo_{};
    std::uint8_t latch_{};
};

class Mapper244 final : public CloneableMapper<Mapper244> {
public:
    using CloneableMapper::CloneableMapper;

    void power() override { prg_ = chr_ = 0; }
    bool ram_enabled() const override { return false; }
    std::size_t prg_index(std::uint16_t a) const override { return bank_index(prg_, 0x8000, a); }
    std::size_t chr_index(std::uint16_t a) const override { return bank_index(chr_, 0x2000, a); }

    void write_prg(std::uint16_t, std::uint8_t v, std::uint64_t) override {
        // Decathlon's data permutations as implemented by Mesen2 and FCEUmm.
        static constexpr std::uint8_t prg_permutations[4][4]{
            {0, 1, 2, 3}, {3, 2, 1, 0}, {0, 2, 1, 3}, {3, 1, 2, 0},
        };
        static constexpr std::uint8_t chr_permutations[8][8]{
            {0, 1, 2, 3, 4, 5, 6, 7}, {0, 2, 1, 3, 4, 6, 5, 7},
            {0, 1, 4, 5, 2, 3, 6, 7}, {0, 4, 1, 5, 2, 6, 3, 7},
            {0, 4, 2, 6, 1, 5, 3, 7}, {0, 2, 4, 6, 1, 3, 5, 7},
            {7, 6, 5, 4, 3, 2, 1, 0}, {7, 6, 5, 4, 3, 2, 1, 0},
        };
        if (v & 8) chr_ = chr_permutations[(v >> 4) & 7][v & 7];
        else prg_ = prg_permutations[(v >> 4) & 3][v & 3];
    }

private:
    void sync_state(StateArchive& state) override {
        state.fields(prg_, chr_);
        state.valid &= prg_ < 4 && chr_ < 8;
    }

    std::uint8_t prg_{}, chr_{};
};

class Mapper246 final : public CloneableMapper<Mapper246> {
public:
    using CloneableMapper::CloneableMapper;

    void power() override {
        prg_ = {0, 0, 0, 0xff};
        chr_ = {};
    }
    std::optional<std::size_t> fixed_prg_ram_size() const override { return 0x800; }

    MemoryMapping cpu_mapping(std::uint16_t a, const CartridgeMemory& memory, MemoryOperation op) const override {
        if (a >= 0x8000) return Mapper::cpu_mapping(a, memory, op);
        if (a < 0x6800 || a >= 0x7000) return {};
        const auto ram = memory.bytes(MemoryRegion::PrgNvram).empty() ? MemoryRegion::PrgRam : MemoryRegion::PrgNvram;
        return {ram, std::size_t(a & 0x7ff), MemoryAccess::ReadWrite};
    }

    std::size_t prg_index(std::uint16_t a) const override {
        unsigned bank = prg_[(a >> 13) & 3] & 0x3f;
        if ((a & 0xffe4) == 0xffe4) bank |= 0x10;
        return bank_index(bank, 0x2000, a);
    }
    std::size_t chr_index(std::uint16_t a) const override { return bank_index(chr_[(a >> 11) & 3], 0x800, a); }

    void write_memory_register(std::uint16_t a, std::uint8_t v, std::uint64_t, CartridgeMemory&) override {
        if ((a & 0xffe0) != 0x6000) return;
        if (a & 4) chr_[a & 3] = v;
        else prg_[a & 3] = v;
    }

private:
    void sync_state(StateArchive& state) override { state.fields(prg_, chr_); }

    std::array<std::uint8_t, 4> prg_{0, 0, 0, 0xff}, chr_{};
};

}

std::span<const MapperRegistration> cne_registrations() {
    static constexpr MapperRegistration entries[]{
        {{240, 0}, "C&E Jing Ke Xin Zhuan / Sheng Huo Lie Zhuan", make_mapper<Mapper240>},
        {{244, 0}, "C&E Decathlon", make_mapper<Mapper244>},
        {{246, 0}, "C&E G0151-1", make_mapper<Mapper246>},
    };
    return entries;
}

}
