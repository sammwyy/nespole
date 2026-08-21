#pragma once

#include "nes/cartridge_memory.hpp"
#include "nes/state_archive.hpp"

namespace nespole::nes {

class ParallelFlash {
public:
    struct Model {
        std::uint8_t manufacturer, device;
        std::size_t sector_size, command_mask, unlock_first, unlock_second, id_mask;
        bool timed_erase{};
    };

    explicit ParallelFlash(Model model) : model_(model) {}

    static constexpr std::size_t capacity = 0x80000;

    void configure_memory(CartridgeMemory& memory) const {
        const auto rom = memory.bytes(MemoryRegion::PrgRom);
        memory.add_board_region(MemoryRegion::PrgFlash, capacity, true);
        for (std::size_t i = 0; i < capacity; ++i)
            memory.write({MemoryRegion::PrgFlash, i, MemoryAccess::Write}, i < rom.size() ? rom[i] : 0xff);
    }

    void power() {
        phase_ = Phase::Ready;
        id_ = false;
        erase_cycles_ = 0;
    }

    std::optional<std::uint8_t> read_id(std::uint16_t address) const {
        if (!id_) return std::nullopt;
        switch (address & model_.id_mask) {
        case 0: return model_.manufacturer;
        case 1: return model_.device;
        default: return 0xff;
        }
    }

    std::uint8_t read_array(std::uint8_t value) const {
        return erase_cycles_ ? (value ^ (erase_cycles_ & 1 ? 0x40 : 0)) & ~0x88 : value;
    }

    void clock() {
        if (erase_cycles_) --erase_cycles_;
    }

    void write(std::size_t address, std::uint8_t value, CartridgeMemory& memory) {
        if (erase_cycles_) return;
        address &= capacity - 1;
        const auto command_address = address & model_.command_mask;
        const bool first = command_address == model_.unlock_first && value == 0xaa;
        const bool second = command_address == model_.unlock_second && value == 0x55;
        const auto phase = phase_;
        phase_ = Phase::Ready;
        if (phase == Phase::Program) {
            const auto flash = memory.bytes(MemoryRegion::PrgFlash);
            memory.write({MemoryRegion::PrgFlash, address, MemoryAccess::Write}, flash[address] & value);
        } else if (value == 0xf0) {
            id_ = false;
        } else if (phase == Phase::Ready && first) {
            phase_ = Phase::Unlock;
        } else if (phase == Phase::Unlock && second) {
            phase_ = Phase::Command;
        } else if (phase == Phase::Command && command_address == model_.unlock_first) {
            switch (value) {
            case 0x90: id_ = true; break;
            case 0xa0: if (!id_) phase_ = Phase::Program; break;
            case 0x80: if (!id_) phase_ = Phase::EraseUnlock; break;
            }
        } else if (phase == Phase::EraseUnlock && first) {
            phase_ = Phase::EraseConfirm;
        } else if (phase == Phase::EraseConfirm && second) {
            phase_ = Phase::Erase;
        } else if (phase == Phase::Erase) {
            const auto sector = address & ~(model_.sector_size - 1);
            if (value == 0x30) erase(memory, sector, model_.sector_size);
            if (value == 0x10 && command_address == model_.unlock_first) erase(memory, 0, capacity);
        }
    }

    void sync_state(StateArchive& state) {
        state.fields(phase_, id_);
        if (model_.timed_erase) state.field(erase_cycles_);
        if (phase_ > Phase::Erase) state.valid = false;
        if (erase_cycles_ > capacity) state.valid = false;
    }

private:
    enum class Phase : std::uint8_t { Ready, Unlock, Command, Program, EraseUnlock, EraseConfirm, Erase };

    void erase(CartridgeMemory& memory, std::size_t begin, std::size_t size) {
        if (model_.timed_erase) erase_cycles_ = static_cast<std::uint32_t>(size);
        for (std::size_t i = 0; i < size; ++i)
            memory.write({MemoryRegion::PrgFlash, begin + i, MemoryAccess::Write}, 0xff);
    }

    Model model_;
    Phase phase_{Phase::Ready};
    bool id_{};
    std::uint32_t erase_cycles_{};
};

}
