#pragma once

#include "nes/mapper.hpp"

#include <array>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace nespole::nes {

struct NsfHeader {
    std::uint8_t version{1};
    unsigned total_songs{1};
    unsigned starting_song{0}; // 0-based
    std::uint16_t load_addr{0x8000};
    std::uint16_t init_addr{0x8000};
    std::uint16_t play_addr{0x8000};
    std::string title;
    std::string artist;
    std::string copyright;
    std::uint16_t ntsc_speed{16666};
    std::uint16_t pal_speed{20000};
    std::array<std::uint8_t, 8> banks{};
    std::uint8_t region_flags{};
    std::uint8_t sound_chips{};
    std::uint8_t nsf2_flags{};
    bool bankswitched{};
    std::vector<std::uint8_t> rom_data;
};

bool is_nsf_image(std::span<const std::uint8_t> image);
std::optional<NsfHeader> parse_nsf_image(std::span<const std::uint8_t> image, std::string& error);

class NsfBoard final : public CloneableMapper<NsfBoard> {
public:
    NsfBoard(const RomHeader& header, NsfHeader nsf, bool pal_mode);
    NsfBoard(const NsfBoard&);
    NsfBoard& operator=(const NsfBoard&);

    void power() override;
    void reset() override;
    bool overrides_apu_test_window() const override { return (nsf_.nsf2_flags & 0x10) != 0; }
    Mirror mirror() const override { return Mirror::Horizontal; }
    bool irq() const override;
    bool poll_nmi() override;
    float audio() const override;

    MemoryMapping cpu_mapping(std::uint16_t address, const CartridgeMemory& memory,
                              MemoryOperation op) const override;
    MemoryMapping chr_mapping(std::uint16_t address, const CartridgeMemory& memory,
                              MemoryOperation op) const override;

    CpuBusValue cpu_peek(std::uint16_t address, CpuBusValue mapped) const override;
    CpuBusValue cpu_read(std::uint16_t address, CpuBusValue mapped) override;
    bool cpu_write(std::uint16_t address, std::uint8_t value, std::uint64_t cycle) override;
    void clock_m2(std::uint64_t cycle, CartridgeMemory& memory, std::uint16_t address) override;

protected:
    std::uint16_t state_version() const override { return 1; }
    void sync_state(StateArchive& archive) override;

private:
    struct ChipInstance {
        std::unique_ptr<Mapper> mapper;
        CartridgeMemory memory;
        std::uint8_t bit{};
    };

    void build_driver_rom();
    void build_chips();
    void prepare_song();

    NsfHeader nsf_;
    bool pal_mode_{};
    std::array<std::uint8_t, 256> driver_{};
    std::vector<std::uint8_t> prg_pages_;
    std::vector<std::uint8_t> fds_ram_; // 40 KiB ($6000-$FFFF) when FDS chip active
    std::array<std::uint8_t, 8192> wram_{};
    std::array<std::uint8_t, 10> active_banks_{}; // [0..1]=$6000-$7FFF (FDS), [2..9]=$8000-$FFFF
    std::array<std::uint8_t, 2> irq_vector_{0xaf, 0x41};

    std::uint8_t current_song_{};
    bool reset_vector_active_{true};
    bool play_enabled_{};
    bool play_nmi_pending_{};
    std::uint32_t play_counter_{};
    std::uint32_t play_period_{29780};

    // NSF2 IRQ timer ($401B-$401D)
    std::uint16_t irq_reload_{};
    std::uint16_t irq_counter_{};
    bool irq_enabled_{};
    bool nsf_irq_{};

    // Controller track switch edge detector
    std::uint8_t prev_buttons_{};
    bool track_switch_requested_{};

    std::vector<ChipInstance> chips_;
};

}
