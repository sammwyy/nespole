#include "nes/board.hpp"
#include "nes/mapper_registry.hpp"
#include "nes/sst39sf040.hpp"

namespace nespole::nes {
namespace {

class Unrom512 final : public CloneableMapper<Unrom512> {
public:
    explicit Unrom512(const RomHeader& header)
        : CloneableMapper(header), flashable_(header.battery && (submapper_ <= 1 || submapper_ == 4)),
          full_decode_(submapper_ == 2 || (submapper_ == 0 && !header.battery)),
          single_screen_(initial_mirror_ == Mirror::Four && !header.nametable_vertical_bit),
          chr_nvram_(header.chr_nvram_size) {
        if (!header.chr_rom_size && (header.format != RomFormat::Nes2 || mirror() == Mirror::Four))
            chr_ram_size_ = std::max<std::size_t>(chr_ram_size_, 0x8000);
        chr_ram_ = header.chr_ram_size + chr_nvram_ ? header.chr_ram_size : chr_ram_size_;
    }

    bool accepts_memory_layout(const RomHeader& header) const override {
        return !header.chr_rom_size && prg_size_ >= 0x4000 && prg_size_ <= 0x80000 && prg_size_ % 0x4000 == 0;
    }
    std::size_t legacy_work_ram_size(const RomHeader&) const override { return 0; }
    bool bus_conflicts() const override { return full_decode_; }
    void power() override {
        latch_ = leds_ = 0;
        flash_.power();
    }
    void configure_memory(CartridgeMemory& memory) const override {
        if (flashable_) flash_.configure_memory(memory);
    }

    std::size_t prg_index(std::uint16_t a) const override {
        return bank_index(a < 0xc000 ? latch_ & 31 : prg_size_ / 0x4000 - 1, 0x4000, a);
    }
    std::size_t chr_index(std::uint16_t a) const override { return bank_index((latch_ >> 5) & 3, 0x2000, a); }
    Mirror mirror() const override {
        if (submapper_ == 3) return latch_ & 0x80 ? Mirror::Vertical : Mirror::Horizontal;
        if (single_screen_) return latch_ & 0x80 ? Mirror::Upper : Mirror::Lower;
        return initial_mirror_;
    }
    std::uint8_t cartridge_leds() const override { return submapper_ == 4 ? std::uint8_t(~leds_) : 0; }

    MemoryMapping nametable_mapping(std::uint16_t a, MemoryOperation op) const override {
        if (mirror() != Mirror::Four) return Mapper::nametable_mapping(a, op);
        auto offset = bank_index(3, 0x2000, a);
        if (offset < chr_ram_) return {MemoryRegion::ChrRam, offset, MemoryAccess::ReadWrite};
        offset -= chr_ram_;
        if (offset < chr_nvram_) return {MemoryRegion::ChrNvram, offset, MemoryAccess::ReadWrite};
        return {MemoryRegion::ChrCompatRam, offset - chr_nvram_, MemoryAccess::ReadWrite};
    }

    MemoryMapping cpu_mapping(std::uint16_t a, const CartridgeMemory&, MemoryOperation op) const override {
        if (a < 0x8000 || op == MemoryOperation::Write) return {};
        const auto index = prg_index(a);
        return flashable_ ? MemoryMapping{MemoryRegion::PrgFlash, index}
                          : MemoryMapping{MemoryRegion::PrgRom, index % prg_size_};
    }
    CpuBusValue cpu_peek(std::uint16_t a, CpuBusValue mapped) const override {
        if (flashable_ && a >= 0x8000)
            if (auto id = flash_.read_id(a)) return {*id, 0xff};
        return mapped;
    }
    void write_memory_register(std::uint16_t a, std::uint8_t value, std::uint64_t, CartridgeMemory& memory) override {
        if (a >= 0xc000 || (a >= 0x8000 && full_decode_)) latch_ = value;
        else if (a >= 0x8000) {
            if (submapper_ == 4) leds_ = value;
            if (flashable_) flash_.write(prg_index(a), value, memory);
        }
    }

private:
    void sync_state(StateArchive& state) override {
        state.fields(latch_, leds_);
        flash_.sync_state(state);
    }

    Sst39sf040 flash_;
    const bool flashable_, full_decode_, single_screen_;
    const std::size_t chr_nvram_;
    std::size_t chr_ram_{};
    std::uint8_t latch_{}, leds_{};
};

}

std::span<const MapperRegistration> unrom512_registrations() {
    static constexpr MapperRegistration entries[]{
        {{30, 0}, "UNROM 512", make_mapper<Unrom512>},
        {{30, 1}, "UNROM 512 (no bus conflicts)", make_mapper<Unrom512>},
        {{30, 2}, "UNROM 512 (bus conflicts)", make_mapper<Unrom512>},
        {{30, 3}, "UNROM 512 (switchable H/V)", make_mapper<Unrom512>},
        {{30, 4}, "UNROM 512 (LEDs)", make_mapper<Unrom512>},
    };
    return entries;
}

}
