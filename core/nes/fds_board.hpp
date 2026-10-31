#pragma once

#include "nes/fds_disk.hpp"
#include "nes/mapper.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>

namespace nespole::nes {

class FdsBoard final : public CloneableMapper<FdsBoard> {
public:
    FdsBoard(const RomHeader& header, FdsDisk disk);

    void power() override;
    void reset() override;
    FdsDisk* fds_disk() override { return &disk_; }
    const FdsDisk* fds_disk() const override { return &disk_; }
    Mirror mirror() const override { return mirror_; }
    bool irq() const override { return timer_irq_ || watchdog_irq_ || (disk_irq_ && disk_irq_enable_); }
    float audio() const override;

    MemoryMapping cpu_mapping(std::uint16_t address, const CartridgeMemory& memory,
                              MemoryOperation op) const override;
    MemoryMapping chr_mapping(std::uint16_t address, const CartridgeMemory& memory,
                              MemoryOperation op) const override;

    CpuBusValue cpu_peek(std::uint16_t address, CpuBusValue mapped) const override;
    CpuBusValue cpu_read(std::uint16_t address, CpuBusValue mapped) override;
    bool cpu_write(std::uint16_t address, std::uint8_t value, std::uint64_t cycle) override;
    void clock_m2(std::uint64_t cycle) override;
    void clock_m2(std::uint64_t cycle, CartridgeMemory& memory, std::uint16_t address) override;

protected:
    std::uint16_t state_version() const override { return 3; }
    void sync_state(StateArchive& archive) override;

private:
    void reset_drive_state();
    void update_crc(std::uint8_t byte);
    void clock_timer();
    void clock_watchdog(std::uint16_t address);
    void clock_drive();
    void clock_audio();
    void step_drive_byte();
    bool disk_present() const;
    std::uint8_t disk_status_0() const;
    std::uint8_t drive_status() const;

    FdsDisk disk_;
    Mirror mirror_{Mirror::Vertical};

    // Master I/O enable ($4023) & external connector ($4026/$4033)
    bool disk_io_enable_{true};
    bool sound_io_enable_{true};
    bool watchdog_enable_{};
    bool watchdog_irq_{};
    std::uint8_t refresh_counter_{};
    std::uint16_t watchdog_timer_{4095};
    std::uint8_t ext_out_{};

    // Timer IRQ ($4020-$4022)
    std::uint16_t irq_reload_{};
    std::uint16_t irq_counter_{};
    bool irq_repeat_{};
    bool irq_enable_{};
    bool timer_irq_{};

    // Disk control & transfer ($4024, $4025, $4030-$4032)
    bool motor_on_{};
    bool transfer_reset_{true};
    bool read_mode_{true};
    bool crc_control_{};
    bool drive_ready_{};
    bool disk_irq_enable_{};

    bool disk_irq_{};
    bool byte_transfer_flag_{};
    bool data_ready_{};
    bool crc_error_{};
    bool end_of_head_{true};
    bool scanning_{};
    bool scan_finished_{};
    bool gap_ended_{};

    std::uint8_t read_data_{};
    std::uint8_t write_data_{};
    std::uint16_t crc_{};
    std::uint16_t crc_read_expected_{};
    std::uint8_t crc_bytes_remaining_{};
    std::uint32_t drive_delay_{};
    std::uint32_t disk_pos_{};
    std::uint32_t block_remaining_{};
    std::uint16_t last_file_size_{};
    std::uint8_t current_block_type_{};
    bool block_crc_pending_{};

    // Tracks direct side-to-side swaps so BIOS polling $4032 sees a brief eject pulse
    std::optional<unsigned> observed_side_;
    std::uint32_t swap_eject_cycles_{};

    // Audio unit ($4040-$407F, $4080-$408A, $4090, $4092)
    std::array<std::uint8_t, 64> wave_{};
    std::array<std::uint8_t, 32> mod_table_{};
    std::uint8_t vol_gain_{};
    std::uint8_t vol_speed_{};
    bool vol_halt_{true};
    bool vol_increase_{};
    std::uint32_t vol_timer_{};

    std::uint8_t mod_gain_{};
    std::uint8_t mod_speed_{};
    bool mod_halt_{true};
    bool mod_increase_{};
    std::uint32_t mod_timer_{};

    std::uint16_t wave_freq_{};
    bool wave_halt_{true};
    bool env_halt_{true};
    std::uint32_t wave_accum_{};
    std::uint8_t wave_pos_{};

    std::int8_t mod_counter_{};
    std::uint16_t mod_freq_{};
    bool mod_disabled_{true};
    std::uint32_t mod_accum_{};
    std::uint8_t mod_pos_{};
    std::uint8_t mod_write_pos_{};

    bool wave_write_enable_{};
    std::uint8_t master_vol_{};
    std::uint8_t master_env_speed_{};
    float audio_raw_{};
    float audio_filtered_{};
};

}
