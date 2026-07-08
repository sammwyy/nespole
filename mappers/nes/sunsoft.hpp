#pragma once

#include "nes/peripheral.hpp"

#include <memory>
#include <span>
#include <vector>

namespace nespole::nes {

class Sunsoft4SubCartridge final : public Peripheral {
public:
    std::string_view name() const override { return "Sunsoft 4 Option Cartridge"; }
    bool insert(std::span<const std::uint8_t> prg);
    void eject();

private:
    friend class Sunsoft4;
    void sync_state(StateArchive&) override;

    std::shared_ptr<const std::vector<std::uint8_t>> prg_;
    std::uint64_t identity_{};
    std::uint32_t timer_{};
};

}
