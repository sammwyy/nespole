#include "nes/board.hpp"
#include "nes/mapper_registry.hpp"
#include "nes/state_archive.hpp"

namespace nespole::nes {
namespace {

constexpr auto low_chr = MemoryRegion::Board;
constexpr auto high_chr = static_cast<MemoryRegion>(static_cast<unsigned>(low_chr) + 1);
constexpr std::size_t chip_size = 0x8000;

class Racermate final : public CloneableMapper<Racermate> {
public:
    explicit Racermate(const RomHeader& header)
        : CloneableMapper(header), both_chips_backed_(header.chr_nvram_size == 2 * chip_size) {}

    bool accepts_memory_layout(const RomHeader& header) const override {
        return header.prg_rom_size == 0x10000 && !header.chr_rom_size;
    }
    bool uses_header_ram() const override { return false; }
    bool ram_enabled() const override { return false; }
    Mirror mirror() const override { return Mirror::Vertical; }

    void configure_memory(CartridgeMemory& memory) const override {
        memory.add_board_region(low_chr, chip_size, both_chips_backed_);
        memory.add_board_region(high_chr, chip_size, true);
    }

    void power(CartridgeMemory& memory) override {
        latch_ = 0;
        irq_counter_ = 0;
        irq_disabled_ = false;
        ram_protected_ = true;
        if (!both_chips_backed_)
            for (std::size_t offset = 0; offset < chip_size; ++offset)
                memory.write({low_chr, offset, MemoryAccess::Write}, 0);
    }

    std::size_t prg_index(std::uint16_t address) const override {
        return bank_index(address < 0xc000 ? latch_ >> 6 : 3, 0x4000, address);
    }

    MemoryMapping chr_mapping(std::uint16_t address, const CartridgeMemory&, MemoryOperation) const override {
        const unsigned bank = address & 0x1000 ? latch_ & 15 : 0;
        const bool upper_chip = bank >= 8;
        return {upper_chip ? high_chr : low_chr, bank_index(bank & 7, 0x1000, address),
                ram_protected_ && (upper_chip || both_chips_backed_) ? MemoryAccess::None : MemoryAccess::ReadWrite};
    }

    void write_prg(std::uint16_t address, std::uint8_t value, std::uint64_t) override {
        if (address < 0xc000) {
            latch_ = value;
            return;
        }
        const bool disable_irq = value & 4;
        if (disable_irq) irq_counter_ = 0;
        else if (irq_disabled_) ram_protected_ = false;
        irq_disabled_ = disable_irq;
    }

    void clock_m2(std::uint64_t) override {
        if (!irq_disabled_) irq_counter_ = (irq_counter_ + 1) & 0xfff;
    }
    bool irq() const override { return irq_counter_ & 0x400; }

private:
    void sync_state(StateArchive& state) override {
        state.fields(latch_, irq_counter_, irq_disabled_, ram_protected_);
        state.valid &= irq_counter_ < 0x1000 && (!irq_disabled_ || irq_counter_ == 0);
    }

    const bool both_chips_backed_;
    std::uint8_t latch_{};
    std::uint16_t irq_counter_{};
    bool irq_disabled_{}, ram_protected_{true};
};

}

std::span<const MapperRegistration> racermate_registrations() {
    static constexpr MapperRegistration entries[]{{{168, 0}, "Racermate Challenge II", make_mapper<Racermate>}};
    return entries;
}

}
