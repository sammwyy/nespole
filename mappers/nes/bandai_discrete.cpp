#include "nes/bandai_peripherals.hpp"
#include "nes/board.hpp"
#include "nes/mapper_registry.hpp"
#include "nes/state_archive.hpp"

namespace nespole::nes {
namespace {

class BandaiBankLatch final : public CloneableMapper<BandaiBankLatch> {
public:
    explicit BandaiBankLatch(const RomHeader& header)
        : CloneableMapper(header),
          single_screen_(header.mapper == 152 ||
              (header.format != RomFormat::Nes2 && header.nametable_layout == NametableLayout::FourScreen)) {}

    void power() override { latch_ = 0; }
    bool bus_conflicts() const override { return true; }
    bool ram_enabled() const override { return false; }
    bool accepts_memory_layout(const RomHeader& header) const override {
        return header.prg_rom_size >= 0x4000 && header.prg_rom_size % 0x4000 == 0;
    }
    std::size_t prg_index(std::uint16_t a) const override {
        const auto bank = (latch_ >> 4) & (single_screen_ ? 7 : 15);
        return bank_index(a < 0xc000 ? bank : prg_size_ / 0x4000 - 1, 0x4000, a);
    }
    std::size_t chr_index(std::uint16_t a) const override { return bank_index(latch_ & 15, 0x2000, a); }
    Mirror mirror() const override {
        return single_screen_ ? (latch_ & 0x80 ? Mirror::Upper : Mirror::Lower) : initial_mirror_;
    }
    void write_prg(std::uint16_t, std::uint8_t v, std::uint64_t) override { latch_ = v; }

private:
    void sync_state(StateArchive& state) override { state.field(latch_); }

    bool single_screen_;
    std::uint8_t latch_{};
};

class Tablet final : public OekaKidsTablet {
public:
    void set_input(std::uint8_t x, std::uint8_t y, bool touching, bool click) override {
        input_ = (std::uint32_t(std::min<unsigned>(x, 239)) << 10) |
                 (std::uint32_t(y) << 2) | (unsigned(touching) << 1) | unsigned(click);
    }

    void power() {
        report_ = 0;
        lines_ = position_ = 0;
        acknowledge_ = 0;
        output_ = 4;
    }

    void write(std::uint8_t v) {
        v &= 3;
        if (!(v & 1)) {
            power();
        } else if (v != lines_) {
            if (!(lines_ & 1)) report_ = input_;
            // The MCU normally acknowledges the rising clock faster than the falling clock.
            acknowledge_ = (v & 2) ? 100 : 300;
        }
        lines_ = v;
    }

    void clock() {
        if (!acknowledge_ || --acknowledge_) return;
        if (lines_ & 2) {
            const bool bit = position_ < 18 && (report_ & (1u << (17 - position_)));
            output_ = bit ? 4 : 12;
            if (position_ < 18) ++position_;
        } else {
            output_ &= 8;
        }
    }

    std::uint8_t read() const { return output_; }

private:
    void sync_state(StateArchive& state) override {
        state.fields(input_, report_, lines_, position_, acknowledge_, output_);
        state.valid &= input_ < (240u << 10) && report_ < (240u << 10) && lines_ < 4 &&
                       position_ <= 18 && acknowledge_ <= 300 && !(output_ & ~12);
    }

    std::uint32_t input_{}, report_{};
    std::uint16_t acknowledge_{};
    std::uint8_t lines_{}, position_{}, output_{4};
};

class OekaKids final : public CloneableMapper<OekaKids> {
public:
    using CloneableMapper::CloneableMapper;

    void power() override {
        outer_ = inner_ = 0;
        nametable_address_ = false;
        tablet_.power();
    }
    bool bus_conflicts() const override { return true; }
    bool ram_enabled() const override { return false; }
    Mirror mirror() const override { return Mirror::Vertical; }
    bool accepts_memory_layout(const RomHeader& header) const override {
        return header.prg_rom_size >= 0x8000 && header.prg_rom_size <= 0x20000 &&
               header.prg_rom_size % 0x8000 == 0 && !header.chr_rom_size;
    }
    void configure_memory(CartridgeMemory& memory) const override {
        if (chr_ram_size_ < 0x8000) memory.add_board_region(extra_chr_ram, 0x8000 - chr_ram_size_, false);
    }
    const Peripheral* peripheral(PeripheralKind kind) const override {
        return kind == PeripheralKind::Sensor ? &tablet_ : nullptr;
    }
    std::uint8_t expansion_port_read(unsigned port) const override { return port == 1 ? tablet_.read() : 0; }
    bool cpu_write(std::uint16_t a, std::uint8_t v, std::uint64_t) override {
        if (a == 0x4016) tablet_.write(v);
        return false;
    }
    void clock_m2(std::uint64_t) override { tablet_.clock(); }
    std::size_t prg_index(std::uint16_t a) const override { return bank_index(outer_ & 3, 0x8000, a); }
    void write_prg(std::uint16_t, std::uint8_t v, std::uint64_t) override { outer_ = v & 7; }
    void ppu_bus(const PpuBusEvent& event) override {
        const bool nametable_address = (event.address & 0x3000) == 0x2000;
        if (nametable_address && !nametable_address_) inner_ = (event.address >> 8) & 3;
        nametable_address_ = nametable_address;
    }
    std::size_t chr_index(std::uint16_t a) const override {
        return bank_index((outer_ & 4) | (a & 0x1000 ? 3 : inner_), 0x1000, a);
    }
    MemoryMapping chr_mapping(std::uint16_t a, const CartridgeMemory& memory,
                              MemoryOperation operation) const override {
        const auto index = chr_index(a);
        if (index >= chr_ram_size_) return {extra_chr_ram, index - chr_ram_size_, MemoryAccess::ReadWrite};
        return Mapper::chr_mapping(a, memory, operation);
    }

private:
    static constexpr auto extra_chr_ram = MemoryRegion::Board;

    void sync_state(StateArchive& state) override {
        state.fields(outer_, inner_, nametable_address_);
        state.valid &= outer_ < 8 && inner_ < 4;
    }

    Tablet tablet_;
    std::uint8_t outer_{}, inner_{};
    bool nametable_address_{};
};

class Microphone final : public KaraokeStudioMicrophone {
public:
    void set_input(bool signal, bool button_a, bool button_b) override {
        pins_ = (unsigned(signal) << 2) | (unsigned(!button_b) << 1) | unsigned(!button_a);
    }
    std::uint8_t pins() const { return pins_; }

private:
    void sync_state(StateArchive& state) override {
        state.field(pins_);
        state.valid &= pins_ < 8;
    }

    std::uint8_t pins_{3};
};

class SubCartridge final : public KaraokeStudioSubCartridge {
public:
    explicit SubCartridge(bool bundled) : bundled_(bundled) {}

    bool insert(std::span<const std::uint8_t> prg) override {
        if (prg.empty() || prg.size() > 0x40000 || prg.size() % 0x4000 != 0) return false;
        prg_.assign(prg.begin(), prg.end());
        bundled_ = false;
        identity_ = 14695981039346656037ull;
        for (const auto byte : prg_) identity_ = (identity_ ^ byte) * 1099511628211ull;
        return true;
    }
    void eject() override {
        bundled_ = false;
        prg_.clear();
        identity_ = 0;
    }
    bool inserted() const override { return bundled_ || !prg_.empty(); }

    MemoryMapping mapping(std::size_t index) const {
        if (bundled_) return {MemoryRegion::PrgRom, 0x20000 + (index % 0x20000), MemoryAccess::Read};
        if (prg_.empty()) return {};
        return {MemoryRegion::Fill, prg_[index % prg_.size()], MemoryAccess::Read};
    }

private:
    void sync_state(StateArchive& state) override {
        auto bundled = bundled_;
        auto size = std::uint32_t(prg_.size());
        auto identity = identity_;
        state.fields(bundled, size, identity);
        state.valid &= bundled == bundled_ && size == prg_.size() && identity == identity_;
    }

    bool bundled_;
    std::vector<std::uint8_t> prg_;
    std::uint64_t identity_{};
};

class KaraokeStudio final : public CloneableMapper<KaraokeStudio> {
public:
    explicit KaraokeStudio(const RomHeader& header)
        : CloneableMapper(header), sub_cartridge_(header.format == RomFormat::INes && prg_size_ == 0x40000),
          internal_size_(sub_cartridge_.inserted() ? 0x20000 : prg_size_) {}

    void power() override { latch_ = 0; }
    bool bus_conflicts() const override { return true; }
    Mirror mirror() const override { return hv_mirror(latch_ >> 5); }
    bool accepts_memory_layout(const RomHeader& header) const override {
        return header.prg_rom_size >= 0x4000 && header.prg_rom_size <= 0x40000 &&
               header.prg_rom_size % 0x4000 == 0 && !header.chr_rom_size;
    }
    const Peripheral* peripheral(PeripheralKind kind) const override {
        if (kind == PeripheralKind::Sensor) return &microphone_;
        if (kind == PeripheralKind::SubCartridge) return &sub_cartridge_;
        return nullptr;
    }
    MemoryMapping cpu_mapping(std::uint16_t a, const CartridgeMemory&, MemoryOperation) const override {
        if (a < 0x8000) return {};
        if (a < 0xc000 && !(latch_ & 0x10))
            return sub_cartridge_.mapping(bank_index(latch_ & 15, 0x4000, a));
        const auto bank = a >= 0xc000 ? internal_size_ / 0x4000 - 1 : latch_ & 15;
        return {MemoryRegion::PrgRom, bank_index(bank, 0x4000, a) % internal_size_, MemoryAccess::Read};
    }
    CpuBusValue cpu_peek(std::uint16_t a, CpuBusValue mapped) const override {
        return a >= 0x6000 && a < 0x8000 ? CpuBusValue{microphone_.pins(), 7} : mapped;
    }
    void write_prg(std::uint16_t, std::uint8_t v, std::uint64_t) override { latch_ = v; }

private:
    void sync_state(StateArchive& state) override { state.field(latch_); }

    Microphone microphone_;
    SubCartridge sub_cartridge_;
    std::size_t internal_size_;
    std::uint8_t latch_{};
};

}

std::span<const MapperRegistration> bandai_discrete_registrations() {
    static constexpr MapperRegistration entries[]{
        {{70, 0}, "Bandai discrete", make_mapper<BandaiBankLatch>},
        {{96, 0}, "Oeka Kids", make_mapper<OekaKids>},
        {{152, 0}, "Bandai discrete (single-screen)", make_mapper<BandaiBankLatch>},
        {{188, 0}, "Karaoke Studio", make_mapper<KaraokeStudio>},
    };
    return entries;
}

}
