#include "common/patch.hpp"
#include "nes/board.hpp"
#include "nes/lpc_speech.hpp"
#include "nes/mapper_registry.hpp"
#include "nes/mmc1.hpp"
#include "nes/mmc3.hpp"
#include "nes/pattern_latch.hpp"
#include "nes/txc_chip.hpp"
#include "nes/state_archive.hpp"

namespace nespole::nes {
namespace {

// TXC 01-22000-400 (mapper 36): 74138+74175 8 KiB CHR latch at $4200 and
// 05-00002-010 ASIC wired to CPU D4..D5 for 32 KiB PRG banking.
class Txc22000 final : public CloneableMapper<Txc22000> {
public:
    using CloneableMapper::CloneableMapper;

    void power() override {
        chip_.power();
        chr_ = 0;
    }

    bool ram_enabled() const override { return false; }
    std::size_t prg_index(std::uint16_t a) const override { return bank_index(chip_.output() & 3, 0x8000, a); }
    std::size_t chr_index(std::uint16_t a) const override { return bank_index(chr_, 0x2000, a); }

    CpuBusValue cpu_peek(std::uint16_t a, CpuBusValue mapped) const override {
        if ((a & 0xe100) == 0x4100) return {static_cast<std::uint8_t>((chip_.read() & 3) << 4), 0x30};
        return mapped;
    }

    void write_memory_register(std::uint16_t a, std::uint8_t value, std::uint64_t, CartridgeMemory&) override {
        if ((a & 0xe200) == 0x4200) chr_ = value & 0x0f;
        if ((a & 0xe100) == 0x4100) chip_.write_register(a & 3, (value >> 4) & 3);
        if (a >= 0x8000) chip_.latch_output();
    }

private:
    void sync_state(StateArchive& state) override {
        chip_.sync_state(state);
        state.field(chr_);
        state.valid &= chr_ < 16;
    }

    Txc0500002010 chip_{};
    std::uint8_t chr_{};
};

// Mapper 61 (GS-2017 / NTDEC 0324 submapper 0 / NTDEC BS-N032 submapper 1).
// Address latch at $8000-$FFFF: A~[1... CCCC McpN PPPP].
class Ntdec61 final : public CloneableMapper<Ntdec61> {
public:
    using CloneableMapper::CloneableMapper;

    void power() override { latch_ = 0; }
    void reset() override { power(); }
    bool ram_enabled() const override { return false; }
    Mirror mirror() const override { return hv_mirror(latch_ >> 7); }

    std::size_t prg_index(std::uint16_t a) const override {
        const unsigned p = latch_ & 0x0f;
        if (latch_ & 0x10) return bank_index((p << 1) | ((latch_ >> 5) & 1), 0x4000, a);
        return bank_index(p, 0x8000, a);
    }

    std::size_t chr_index(std::uint16_t a) const override {
        const unsigned c = (latch_ >> 8) & 0x0f;
        return bank_index(submapper_ == 1 ? ((c << 1) | ((latch_ >> 6) & 1)) : c, 0x2000, a);
    }

    void write_prg(std::uint16_t a, std::uint8_t, std::uint64_t) override { latch_ = a & 0x0fff; }

private:
    void sync_state(StateArchive& state) override {
        state.field(latch_);
        state.valid &= latch_ <= 0x0fff;
    }

    std::uint16_t latch_{};
};

// TXC 01-22003-400 / 01-22111-100 / 01-22270-000 (mapper 132, UNL-22211).
class Txc22211 final : public CloneableMapper<Txc22211> {
public:
    using CloneableMapper::CloneableMapper;

    void power() override { chip_.power(); }
    bool ram_enabled() const override { return false; }
    std::size_t prg_index(std::uint16_t a) const override { return bank_index((chip_.output() >> 2) & 1, 0x8000, a); }
    std::size_t chr_index(std::uint16_t a) const override { return bank_index(chip_.output() & 3, 0x2000, a); }

    CpuBusValue cpu_peek(std::uint16_t a, CpuBusValue mapped) const override {
        if ((a & 0xe100) == 0x4100) return {chip_.read(), 0x0f};
        return mapped;
    }

    void write_memory_register(std::uint16_t a, std::uint8_t value, std::uint64_t, CartridgeMemory&) override {
        if ((a & 0xe100) == 0x4100) chip_.write_register(a & 3, value & 0x0f);
        if (a >= 0x8000) chip_.latch_output();
    }

private:
    void sync_state(StateArchive& state) override { chip_.sync_state(state); }

    Txc0500002010 chip_{};
};

// Super Mega P-4070 (mapper 172): JV001 ASIC with software-controlled mirroring on $8000-$FFFF write.
class SuperMega172 final : public CloneableMapper<SuperMega172> {
public:
    using CloneableMapper::CloneableMapper;

    void power() override {
        chip_.power();
        mirror_ = initial_mirror_;
    }

    bool ram_enabled() const override { return false; }
    std::size_t prg_index(std::uint16_t a) const override { return bank_index(0, 0x8000, a); }
    std::size_t chr_index(std::uint16_t a) const override { return bank_index(chip_.output() & 3, 0x2000, a); }
    Mirror mirror() const override { return mirror_; }

    CpuBusValue cpu_peek(std::uint16_t a, CpuBusValue mapped) const override {
        if ((a & 0xe100) == 0x4100) return {chip_.read(), 0x3f};
        return mapped;
    }

    void write_memory_register(std::uint16_t a, std::uint8_t value, std::uint64_t, CartridgeMemory&) override {
        if ((a & 0xe100) == 0x4100) chip_.write_register(a & 3, value);
        if (a >= 0x8000) {
            chip_.latch_output();
            mirror_ = chip_.invert() ? Mirror::Vertical : Mirror::Horizontal;
        }
    }

private:
    void sync_state(StateArchive& state) override {
        chip_.sync_state(state);
        state.field(mirror_);
        state.valid &= static_cast<unsigned>(mirror_) <= static_cast<unsigned>(Mirror::Four);
    }

    TxcJv001 chip_{};
    Mirror mirror_{};
};

// Idea-Tek ET-xx board (mapper 173): 05-00002-010 with ~Invert wired directly to CHR A14.
class IdeaTek173 final : public CloneableMapper<IdeaTek173> {
public:
    explicit IdeaTek173(const RomHeader& header) : CloneableMapper(header), chr_rom_size_(header.chr_rom_size) {}

    void power() override { chip_.power(); }
    bool ram_enabled() const override { return false; }
    std::size_t prg_index(std::uint16_t a) const override { return bank_index(0, 0x8000, a); }

    std::size_t chr_index(std::uint16_t a) const override {
        const unsigned bank = (chip_.output() & 1) | (chip_.invert() ? 0u : 2u) | ((chip_.output() & 2) << 1);
        return bank_index(bank, 0x2000, a);
    }

    MemoryMapping chr_mapping(std::uint16_t a, const CartridgeMemory& memory, MemoryOperation op) const override {
        // 8 KiB UVEPROM (Xiao Mali) wires pin 27 as /PGM instead of A14; Invert=1 disables CHR-ROM.
        if (chr_rom_size_ == 0x2000 && chip_.invert())
            return {MemoryRegion::Fill, a & std::size_t{0xff}, MemoryAccess::Read};
        return Mapper::chr_mapping(a, memory, op);
    }

    CpuBusValue cpu_peek(std::uint16_t a, CpuBusValue mapped) const override {
        if ((a & 0xe100) == 0x4100) return {chip_.read(), 0x0f};
        return mapped;
    }

    void write_memory_register(std::uint16_t a, std::uint8_t value, std::uint64_t, CartridgeMemory&) override {
        if ((a & 0xe100) == 0x4100) chip_.write_register(a & 3, value & 0x0f);
        if (a >= 0x8000) chip_.latch_output();
    }

private:
    void sync_state(StateArchive& state) override { chip_.sync_state(state); }

    const std::size_t chr_rom_size_;
    Txc0500002010 chip_{};
};

// TXC 01-22017-000 / 01-22018-400 / FC-001EM / MACP 811023 / pirate variants (mapper 189):
// MMC3 CHR banking, mirroring, and IRQ with a 32 KiB PRG bank register across $4020-$7FFF.
class Txc189 final : public CloneableMapper<Txc189, Mmc3> {
public:
    using CloneableMapper::CloneableMapper;

    void power() override {
        Mmc3::power();
        prg_bank_ = 0;
    }

    bool legacy_work_ram() const override { return false; }
    bool ram_enabled() const override { return false; }
    std::size_t prg_index(std::uint16_t a) const override { return bank_index(prg_bank_, 0x8000, a); }

    MemoryMapping cpu_mapping(std::uint16_t a, const CartridgeMemory& memory, MemoryOperation op) const override {
        return a < 0x8000 ? MemoryMapping{} : Mmc3::cpu_mapping(a, memory, op);
    }

    void write_memory_register(std::uint16_t a, std::uint8_t value, std::uint64_t cycle,
                               CartridgeMemory& memory) override {
        if (a >= 0x4020 && a < 0x8000) prg_bank_ = static_cast<std::uint8_t>((value >> 4) | (value & 0x0f));
        else Mmc3::write_memory_register(a, value, cycle, memory);
    }

private:
    void sync_state(StateArchive& state) override {
        Mmc3::sync_state(state);
        state.field(prg_bank_);
        state.valid &= prg_bank_ < 16;
    }

    std::uint8_t prg_bank_{};
};

class Bxrom241 final : public CloneableMapper<Bxrom241> {
public:
    using CloneableMapper::CloneableMapper;

    void power(CartridgeMemory& memory) override {
        constexpr auto zhong_tian_speech_educational = 0xf5c08affu;
        speech_present_ = submapper_ == 1 ||
            crc32(memory.bytes(MemoryRegion::PrgRom)) == zhong_tian_speech_educational;
        reset();
    }

    void reset() override {
        bank_ = 0;
        pattern_ = {};
        speech_ = {};
    }

    bool legacy_work_ram() const override { return true; }
    std::size_t prg_index(std::uint16_t a) const override { return bank_index(bank_, 0x8000, a); }
    void write_prg(std::uint16_t, std::uint8_t value, std::uint64_t) override { bank_ = value; }

    CpuBusValue cpu_peek(std::uint16_t a, CpuBusValue mapped) const override {
        if (speech_present_ && a >= 0x5000 && a < 0x6000)
            return {std::uint8_t(speech_.ready() ? 0x40 : 0), 0x40};
        return mapped;
    }

    bool cpu_write(std::uint16_t a, std::uint8_t value, std::uint64_t) override {
        if (!speech_present_ || a < 0x5000 || a >= 0x6000) return false;
        speech_.write(value);
        return true;
    }

    void clock_m2(std::uint64_t) override { if (speech_present_) speech_.clock(); }
    float audio() const override { return speech_present_ ? speech_.sample() : 0.f; }

    void ppu_bus(const PpuBusEvent& event) override {
        if (submapper_ == 1) pattern_.observe(event.address);
    }

    std::optional<MemoryMapping> ppu_read_mapping(const PpuBusEvent& event,
                                                 const CartridgeMemory& memory) override {
        if (submapper_ != 1 || event.address >= 0x2000 || !(bank_ & 0xc0)) return std::nullopt;
        return chr_mapping(pattern_.pattern(event.address, !(bank_ & 0x40)), memory, MemoryOperation::Read);
    }

private:
    void sync_state(StateArchive& state) override {
        state.field(bank_);
        if (submapper_ == 1) pattern_.sync_state(state);
        if (speech_present_) speech_.sync_state(state);
    }

    std::uint8_t bank_{};
    bool speech_present_{};
    PatternLatch pattern_{};
    LpcSpeech<1789773, 768000 / 80> speech_{};
};

// MGC-026 (22026) and MGC-023 (11160) are discrete latches, not TXC protection ASICs.
template<bool Mgc026>
class TxcGxrom final : public CloneableMapper<TxcGxrom<Mgc026>> {
public:
    using CloneableMapper<TxcGxrom<Mgc026>>::CloneableMapper;

    void power() override { latch_ = 0; }
    void reset() override { if constexpr (!Mgc026) power(); }
    bool ram_enabled() const override { return false; }
    bool bus_conflicts() const override { return Mgc026; }

    Mirror mirror() const override {
        return latch_ & (Mgc026 ? 0x20 : 0x80) ? Mirror::Vertical : Mirror::Horizontal;
    }

    std::size_t prg_index(std::uint16_t a) const override {
        return bank_index(prg_bank(), 0x8000, a);
    }

    std::size_t chr_index(std::uint16_t a) const override {
        const auto bank = Mgc026 ? latch_ & 0x0f : (prg_bank() << 2) | (latch_ & 3);
        return bank_index(bank, 0x2000, a);
    }

    void write_prg(std::uint16_t, std::uint8_t value, std::uint64_t) override {
        latch_ = value & (Mgc026 ? 0x3f : 0xb3);
    }

private:
    unsigned prg_bank() const { return (latch_ >> 4) & 3; }

    void sync_state(StateArchive& state) override {
        state.field(latch_);
        state.valid &= !(latch_ & (Mgc026 ? 0xc0 : 0x4c));
    }

    std::uint8_t latch_{};
};

// MGC-002 uses a 52S MMC1-compatible chip and a separate Mapper 70 latch.
class Txc22110 final : public CloneableMapper<Txc22110, Mmc1> {
public:
    using CloneableMapper::CloneableMapper;

    void power() override {
        Mmc1::power();
        mode_ = latch_ = 0;
    }

    bool legacy_work_ram() const override { return false; }
    bool ram_enabled() const override { return false; }
    Mirror mirror() const override { return Mirror::Vertical; }

    std::size_t prg_index(std::uint16_t a) const override {
        if (mmc1_mode()) return bank_index(8 | prg_bank(a, banks_[2] & 7, 7), 0x4000, a);
        const unsigned bank = a >= 0xc000 ? 3 : (latch_ >> 4) & 3;
        return bank_index(((mode_ & 2) << 1) | bank, 0x4000, a);
    }

    std::size_t chr_index(std::uint16_t a) const override {
        return mmc1_mode() ? Mmc1::chr_index(a) : bank_index(latch_ & 0x0f, 0x2000, a);
    }

    void write_memory_register(std::uint16_t a, std::uint8_t value, std::uint64_t cycle,
                               CartridgeMemory&) override {
        if ((a & 0xe100) == 0x4100) mode_ = value & 3;
        else if (a >= 0x8000) {
            if (mmc1_mode()) Mmc1::write_prg(a, value, cycle);
            else latch_ = value & 0x3f;
        }
    }

protected:
    std::size_t map_chr_bank(std::size_t bank) const override { return 0x20 | (bank & 0x1f); }

    void sync_state(StateArchive& state) override {
        Mmc1::sync_state(state);
        state.fields(mode_, latch_);
        state.valid &= mode_ < 4 && latch_ < 0x40;
    }

private:
    bool mmc1_mode() const { return mode_ & 1; }

    std::uint8_t mode_{}, latch_{};
};


}

std::span<const MapperRegistration> txc_registrations() {
    static constexpr MapperRegistration entries[]{
        {{36, 0}, "TXC 01-22000-400", make_mapper<Txc22000>},
        {{61, 0}, "NTDEC 0324 / GS-2017", make_mapper<Ntdec61>},
        {{61, 1}, "NTDEC BS-N032", make_mapper<Ntdec61>},
        {{132, 0}, "TXC 22211", make_mapper<Txc22211>},
        {{172, 0}, "Super Mega P-4070 (JV001)", make_mapper<SuperMega172>},
        {{173, 0}, "Idea-Tek ET-xx (05-00002-010)", make_mapper<IdeaTek173>},
        {{189, 0}, "TXC 01-22017-000 / Thunder Warrior", make_mapper<Txc189>},
        {{241, 0}, "BxROM with WRAM", make_mapper<Bxrom241>},
        {{241, 1}, "BxROM with CHR-RAM pattern latch", make_mapper<Bxrom241>},
        {{271, 0}, "TXC 22026 (MGC-026)", make_mapper<TxcGxrom<true>>},
        {{297, 0}, "TXC 01-22110-000 (MGC-002)", make_mapper<Txc22110>},
        {{299, 0}, "TXC 11160 (MGC-023)", make_mapper<TxcGxrom<false>>},
    };
    return entries;
}

}
