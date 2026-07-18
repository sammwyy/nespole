#include "nes/board.hpp"
#include "nes/mapper_registry.hpp"
#include "nes/state_archive.hpp"

namespace nespole::nes {
namespace {

constexpr std::array<std::uint8_t, 3> x1017_passwords{0xca, 0x69, 0x84};

class TaitoX1 final : public CloneableMapper<TaitoX1> {
public:
    explicit TaitoX1(const RomHeader& header) : CloneableMapper(header), mapper_(header.mapper) { power(); }

    void power() override {
        prg_ = {0, 1, 2};
        chr_ = {0, 2, 4, 5, 6, 7};
        mirror_ = initial_mirror_;
        invert_chr_ = false;
        permissions_.fill(0);
    }

    std::optional<std::size_t> fixed_prg_ram_size() const override { return x1017() ? 0x1400 : 0x80; }
    void configure_memory(CartridgeMemory& memory) const override {
        if (mapper_ == 80) memory.set_padded_raw_prg_size(0x100);
        if (mapper_ == 82) memory.set_padded_raw_prg_size(0x2000);
    }
    std::uint8_t cpu_open_bus(std::uint8_t bus) const override { return x1017() ? 0 : bus; }

    MemoryMapping cpu_mapping(std::uint16_t address, const CartridgeMemory& memory, MemoryOperation op) const override {
        if (address >= 0x8000) return Mapper::cpu_mapping(address, memory, op);
        const auto region = memory.bytes(MemoryRegion::PrgNvram).empty() ? MemoryRegion::PrgRam : MemoryRegion::PrgNvram;
        if (!x1017()) {
            if (address >= 0x7f00 && permissions_[0] == 0xa3)
                return {region, static_cast<std::size_t>(address & 0x7f), MemoryAccess::ReadWrite};
        } else if (address >= 0x6000 && address < 0x7400) {
            const std::size_t offset = address - 0x6000;
            const auto bank = offset >> 11;
            if (permissions_[bank] == x1017_passwords[bank]) return {region, offset, MemoryAccess::ReadWrite};
        }
        return {};
    }

    std::size_t prg_index(std::uint16_t address) const override {
        const unsigned slot = (address - 0x8000) >> 13;
        return bank_index(slot < 3 ? prg_[slot] : prg_size_ / 0x2000 - 1, 0x2000, address);
    }

    std::size_t chr_index(std::uint16_t address) const override {
        const unsigned slot = (address >> 10) ^ (invert_chr_ ? 4 : 0);
        const auto bank = slot < 4 ? (chr_[slot >> 1] & 0xfe) | (slot & 1) : chr_[slot - 2];
        return bank_index(bank, 0x400, address);
    }

    Mirror mirror() const override { return mirror_; }

    MemoryMapping nametable_mapping(std::uint16_t address, MemoryOperation op) const override {
        if (mapper_ != 207) return Mapper::nametable_mapping(address, op);
        const auto bank = chr_[(address >> 11) & 1] >> 7;
        return {MemoryRegion::Ciram, bank_index(bank, 0x400, address), MemoryAccess::ReadWrite};
    }

    void write_memory_register(std::uint16_t address, std::uint8_t value, std::uint64_t, CartridgeMemory&) override {
        if (!x1017()) address |= 0x80;
        if (address < 0x7ef0 || address > 0x7eff) return;
        if (address <= 0x7ef5) {
            chr_[address - 0x7ef0] = value;
        } else if (address == 0x7ef6) {
            if (mapper_ != 207) mirror_ = (value & 1) ? Mirror::Vertical : Mirror::Horizontal;
            invert_chr_ = x1017() && (value & 2);
        } else if (x1017()) {
            if (address <= 0x7ef9) permissions_[address - 0x7ef7] = value;
            else if (address <= 0x7efc) prg_[address - 0x7efa] = x1017_prg_bank(value);
        } else if (address >= 0x7efa) {
            prg_[(address - 0x7efa) >> 1] = value & 0x3f;
        } else if (address >= 0x7ef8) {
            permissions_[0] = value;
        }
    }

protected:
    void sync_state(StateArchive& state) override {
        state.fields(prg_, chr_, permissions_, mirror_, invert_chr_);
        state.valid &= mirror_ == Mirror::Horizontal || mirror_ == Mirror::Vertical || mirror_ == Mirror::Four;
        state.valid &= x1017() || !invert_chr_;
        for (auto bank : prg_) state.valid &= bank < (mapper_ == 82 ? 16 : 64);
    }

private:
    bool x1017() const { return mapper_ == 82 || mapper_ == 552; }

    std::uint8_t x1017_prg_bank(std::uint8_t value) const {
        if (mapper_ == 82) return (value >> 2) & 0x0f;
        unsigned bank = 0;
        for (unsigned bit = 0; bit < 6; ++bit) bank = (bank << 1) | ((value >> bit) & 1);
        return bank;
    }

    unsigned mapper_;
    std::array<std::uint8_t, 3> prg_{}, permissions_{};
    std::array<std::uint8_t, 6> chr_{};
    Mirror mirror_{};
    bool invert_chr_{};
};

}

std::span<const MapperRegistration> taito_x1_registrations() {
    static constexpr MapperRegistration entries[]{
        {{80, 0}, "Taito X1-005", make_mapper<TaitoX1>},
        {{82, 0}, "Taito X1-017 (legacy PRG order)", make_mapper<TaitoX1>},
        {{207, 0}, "Taito X1-005 (CHR-controlled CIRAM)", make_mapper<TaitoX1>},
        {{552, 0}, "Taito X1-017", make_mapper<TaitoX1>},
    };
    return entries;
}

}
