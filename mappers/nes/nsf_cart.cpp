#include "nes/board.hpp"
#include "nes/mapper_registry.hpp"
#include "nes/state_archive.hpp"

#include <bit>

namespace nespole::nes {
namespace {

class NsfCart final : public CloneableMapper<NsfCart> {
public:
    using CloneableMapper::CloneableMapper;

    bool accepts_memory_layout(const RomHeader& header) const override {
        const auto size = header.prg_rom_size;
        return size && size <= 256 * page_size && size % page_size == 0;
    }

    void power() override {
        slots_.fill(0);
        slots_.back() = 0xff;
    }

    std::size_t prg_index(std::uint16_t address) const override {
        auto pages = prg_size_ / page_size;
        auto bank = slots_[(address >> 12) & 7] & (std::bit_ceil(pages) - 1);
        std::size_t base = 0;
        // In uneven ROMs, the smaller upper segment mirrors within its address range.
        while (bank >= pages) {
            const auto lower = std::bit_floor(pages);
            pages -= lower;
            base += lower;
            bank = (bank - lower) & (std::bit_ceil(pages) - 1);
        }
        return bank_index(base + bank, page_size, address);
    }

    void write_memory_register(std::uint16_t address, std::uint8_t value, std::uint64_t,
                               CartridgeMemory&) override {
        if (address >= 0x5000 && address < 0x6000) slots_[address & 7] = value;
    }

private:
    void sync_state(StateArchive& state) override { state.field(slots_); }

    static constexpr std::size_t page_size = 0x1000;
    std::array<std::uint8_t, 8> slots_{};
};

}

std::span<const MapperRegistration> nsf_cart_registrations() {
    static constexpr MapperRegistration entries[]{{{31, 0}, "NSF cart", make_mapper<NsfCart>}};
    return entries;
}

}
