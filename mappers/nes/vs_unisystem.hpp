#pragma once

#include "nes/mapper.hpp"

namespace nespole::nes {

class VsUnisystem final : public CloneableMapper<VsUnisystem> {
public:
    explicit VsUnisystem(const RomHeader&);
    void power() override { reset(); }
    void reset() override { bank_select_ = false; }
    bool accepts_memory_layout(const RomHeader&) const override;
    void configure_memory(CartridgeMemory&) const override;
    MemoryMapping cpu_mapping(std::uint16_t, const CartridgeMemory&, MemoryOperation) const override;
    MemoryMapping chr_mapping(std::uint16_t, const CartridgeMemory&, MemoryOperation) const override;
    bool cpu_write(std::uint16_t, std::uint8_t, std::uint64_t) override;

private:
    void sync_state(StateArchive&) override;
    bool battery_{}, trainer_{}, bank_select_{};
};

}
