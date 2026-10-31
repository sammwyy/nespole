#include "nes/fds_board.hpp"
#include "nes/expansion_audio.hpp"
#include "nes/state_archive.hpp"

#include <algorithm>
#include <cmath>
#include <utility>

namespace nespole::nes {

namespace {

constexpr std::uint32_t kCyclesPerByte = 149;
constexpr std::uint32_t kMotorStartDelay = 1200;
constexpr std::uint32_t kSwapEjectCycles = 150000;
constexpr float kAudioLpfAlpha = 0.00702f;

constexpr std::array<float, 4> kMasterVolScale{
    1.0f,
    2.0f / 3.0f,
    0.5f,
    0.4f,
};

constexpr std::array<int, 8> kModDelta{0, 1, 2, 4, 0, -4, -2, -1};

std::int8_t sign_extend_7bit(int value) {
    value &= 0x7f;
    if (value >= 64) value -= 128;
    return static_cast<std::int8_t>(value);
}

}

FdsBoard::FdsBoard(const RomHeader& header, FdsDisk disk)
    : CloneableMapper<FdsBoard>(header), disk_(std::move(disk)), mirror_(initial_mirror_) {
    power();
}

void FdsBoard::power() {
    mirror_ = initial_mirror_;
    disk_io_enable_ = true;
    sound_io_enable_ = true;
    watchdog_enable_ = false;
    watchdog_irq_ = false;
    refresh_counter_ = 0;
    watchdog_timer_ = 4095;
    ext_out_ = 0;

    irq_reload_ = 0;
    irq_counter_ = 0;
    irq_repeat_ = false;
    irq_enable_ = false;
    timer_irq_ = false;

    motor_on_ = false;
    transfer_reset_ = true;
    read_mode_ = true;
    crc_control_ = false;
    drive_ready_ = false;
    disk_irq_enable_ = false;

    reset_drive_state();
    observed_side_ = disk_.inserted_side();
    swap_eject_cycles_ = 0;

    wave_.fill(0);
    mod_table_.fill(0);
    vol_gain_ = 0;
    vol_speed_ = 0;
    vol_halt_ = true;
    vol_increase_ = false;
    vol_timer_ = 0;

    mod_gain_ = 0;
    mod_speed_ = 0;
    mod_halt_ = true;
    mod_increase_ = false;
    mod_timer_ = 0;

    wave_freq_ = 0;
    wave_halt_ = true;
    env_halt_ = true;
    wave_accum_ = 0;
    wave_pos_ = 0;

    mod_counter_ = 0;
    mod_freq_ = 0;
    mod_disabled_ = true;
    mod_accum_ = 0;
    mod_pos_ = 0;
    mod_write_pos_ = 0;

    wave_write_enable_ = false;
    master_vol_ = 0;
    master_env_speed_ = 0;
    audio_raw_ = 0.f;
    audio_filtered_ = 0.f;
}

void FdsBoard::reset() {
    irq_enable_ = false;
    timer_irq_ = false;
    watchdog_irq_ = false;
    motor_on_ = false;
    transfer_reset_ = true;
    drive_ready_ = false;
    disk_irq_enable_ = false;
    crc_control_ = false;
    reset_drive_state();
}

void FdsBoard::reset_drive_state() {
    disk_irq_ = false;
    byte_transfer_flag_ = false;
    data_ready_ = false;
    crc_error_ = false;
    end_of_head_ = true;
    scanning_ = false;
    scan_finished_ = false;
    gap_ended_ = false;
    read_data_ = 0;
    write_data_ = 0;
    crc_ = 0;
    crc_read_expected_ = 0;
    crc_bytes_remaining_ = 0;
    drive_delay_ = 0;
    disk_pos_ = 0;
    block_remaining_ = 0;
    last_file_size_ = 0;
    current_block_type_ = 0;
    block_crc_pending_ = false;
}

bool FdsBoard::disk_present() const {
    return disk_.is_inserted() && swap_eject_cycles_ == 0;
}

void FdsBoard::update_crc(std::uint8_t byte) {
    for (int bit = 0; bit < 8; ++bit) {
        const bool carry = (crc_ & 1u) != 0;
        crc_ = static_cast<std::uint16_t>((crc_ >> 1) | ((static_cast<std::uint16_t>(byte) & 1u) << 15));
        if (carry) crc_ ^= 0x8408u;
        byte >>= 1;
    }
}

std::uint8_t FdsBoard::disk_status_0() const {
    std::uint8_t status = 0;
    if (timer_irq_) status |= 0x01;
    if (watchdog_irq_) status |= 0x02;
    if (mirror_ == Mirror::Horizontal) status |= 0x08;
    if (crc_error_) status |= 0x10;
    if (end_of_head_) status |= 0x40;
    if (data_ready_) status |= 0x80;
    return status;
}

std::uint8_t FdsBoard::drive_status() const {
    std::uint8_t status = 0;
    if (!disk_present()) status |= 0x01 | 0x02 | 0x04;
    else if (!scanning_) status |= 0x02;
    return status;
}

MemoryMapping FdsBoard::cpu_mapping(std::uint16_t address, const CartridgeMemory&, MemoryOperation) const {
    if (address >= 0xe000) return {MemoryRegion::PrgRom, static_cast<std::size_t>(address - 0xe000), MemoryAccess::Read};
    if (address >= 0x6000) return {MemoryRegion::PrgRam, static_cast<std::size_t>(address - 0x6000), MemoryAccess::ReadWrite};
    return {};
}

MemoryMapping FdsBoard::chr_mapping(std::uint16_t address, const CartridgeMemory&, MemoryOperation) const {
    return {MemoryRegion::ChrRam, static_cast<std::size_t>(address & 0x1fff), MemoryAccess::ReadWrite};
}

CpuBusValue FdsBoard::cpu_peek(std::uint16_t address, CpuBusValue mapped) const {
    if (address >= 0x4040 && address <= 0x407f) {
        if (!sound_io_enable_) return {};
        const std::size_t index = wave_write_enable_ ? static_cast<std::size_t>(address & 0x3f)
                                                     : static_cast<std::size_t>(wave_pos_ & 0x3f);
        return {static_cast<std::uint8_t>(wave_[index] & 0x3f), 0x3f};
    }
    switch (address) {
    case 0x4030:
        return CpuBusValue{disk_status_0(), 0xdb};
    case 0x4031:
        return CpuBusValue{read_data_, 0xff};
    case 0x4032:
        return CpuBusValue{drive_status(), 0x07};
    case 0x4033:
        return CpuBusValue{static_cast<std::uint8_t>(0x80u | (ext_out_ & 0x7fu)), 0xff};
    case 0x4090:
        return sound_io_enable_ ? CpuBusValue{static_cast<std::uint8_t>(vol_gain_ & 0x3f), 0x3f} : CpuBusValue{};
    case 0x4092:
        return sound_io_enable_ ? CpuBusValue{static_cast<std::uint8_t>(mod_gain_ & 0x3f), 0x3f} : CpuBusValue{};
    default:
        return mapped;
    }
}

CpuBusValue FdsBoard::cpu_read(std::uint16_t address, CpuBusValue mapped) {
    const auto result = cpu_peek(address, mapped);
    if (address == 0x4030) {
        timer_irq_ = false;
        watchdog_irq_ = false;
        disk_irq_ = false;
        byte_transfer_flag_ = false;
    } else if (address == 0x4031) {
        disk_irq_ = false;
        byte_transfer_flag_ = false;
        data_ready_ = false;
    }
    return result;
}

bool FdsBoard::cpu_write(std::uint16_t address, std::uint8_t value, std::uint64_t) {
    if (address >= 0x4040 && address <= 0x407f) {
        if (sound_io_enable_ && wave_write_enable_) {
            wave_[address & 0x3f] = value & 0x3f;
        }
        return true;
    }

    switch (address) {
    case 0x4020:
        irq_reload_ = static_cast<std::uint16_t>((irq_reload_ & 0xff00u) | value);
        return true;
    case 0x4021:
        irq_reload_ = static_cast<std::uint16_t>((irq_reload_ & 0x00ffu) | (static_cast<std::uint16_t>(value) << 8));
        return true;
    case 0x4022:
        irq_repeat_ = (value & 0x01) != 0;
        irq_enable_ = (value & 0x02) != 0 && disk_io_enable_;
        if (irq_enable_) irq_counter_ = irq_reload_;
        else timer_irq_ = false;
        return true;
    case 0x4023:
        disk_io_enable_ = (value & 0x01) != 0;
        sound_io_enable_ = (value & 0x02) != 0;
        watchdog_enable_ = (value & 0x80) != 0;
        if (!watchdog_enable_) watchdog_irq_ = false;
        if (!disk_io_enable_) {
            mirror_ = Mirror::Vertical;
            irq_enable_ = false;
            timer_irq_ = false;
            watchdog_irq_ = false;
            refresh_counter_ = 0;
            watchdog_timer_ = 4095;
            motor_on_ = false;
            transfer_reset_ = true;
            read_mode_ = true;
            drive_ready_ = false;
            disk_irq_enable_ = false;
            crc_control_ = false;
            reset_drive_state();
        }
        return true;
    case 0x4024:
        if (!disk_io_enable_) return true;
        write_data_ = value;
        disk_irq_ = false;
        byte_transfer_flag_ = false;
        data_ready_ = false;
        return true;
    case 0x4025: {
        if (!disk_io_enable_) return true;
        const bool prev_crc_control = crc_control_;
        motor_on_ = (value & 0x01) != 0;
        transfer_reset_ = (value & 0x02) != 0;
        read_mode_ = (value & 0x04) != 0;
        mirror_ = (value & 0x08) ? Mirror::Horizontal : Mirror::Vertical;
        crc_control_ = (value & 0x10) != 0;
        drive_ready_ = (value & 0x40) != 0;
        disk_irq_enable_ = (value & 0x80) != 0;
        disk_irq_ = false;

        if (!motor_on_ || transfer_reset_) {
            scanning_ = false;
            scan_finished_ = false;
            end_of_head_ = true;
            data_ready_ = false;
            drive_delay_ = 0;
        }

        if (!prev_crc_control && crc_control_) {
            if (read_mode_) {
                if (block_crc_pending_) {
                    // Check the CRC that was computed over the completed block
                    crc_error_ = (crc_ != crc_read_expected_);
                    block_crc_pending_ = false;
                    crc_bytes_remaining_ = 2;
                } else if (crc_bytes_remaining_ > 0) {
                    // BIOS already read the first CRC byte before asserting $4025.4:
                    // validate the completed block's CRC without restarting CRC byte emission
                    crc_error_ = (crc_ != crc_read_expected_);
                } else {
                    // CRC asserted mid-block or outside block: finalize CRC with 2 zero bytes
                    update_crc(0);
                    update_crc(0);
                    crc_error_ = (crc_ != 0);
                    crc_bytes_remaining_ = 2;
                }
            } else {
                // Write mode: finalize CRC-16 and emit 2 CRC bytes
                update_crc(0);
                update_crc(0);
                crc_bytes_remaining_ = 2;
                crc_error_ = false;
            }
        }
        if (!drive_ready_) {
            gap_ended_ = false;
            crc_ = 0;
            crc_read_expected_ = 0;
            block_crc_pending_ = false;
            crc_bytes_remaining_ = 0;
        }
        if (transfer_reset_ || !motor_on_) {
            scanning_ = false;
            end_of_head_ = true;
            disk_pos_ = 0;
            gap_ended_ = false;
            block_remaining_ = 0;
            block_crc_pending_ = false;
            crc_bytes_remaining_ = 0;
            drive_delay_ = 0;
        }
        return true;
    }
    case 0x4026:
        ext_out_ = value;
        return true;

    // FDS Audio registers ($4080-$408A)
    case 0x4080:
        if (!sound_io_enable_) return true;
        vol_halt_ = (value & 0x80) != 0;
        vol_increase_ = (value & 0x40) != 0;
        vol_speed_ = value & 0x3f;
        if (vol_halt_) vol_gain_ = vol_speed_;
        vol_timer_ = 8u * (static_cast<std::uint32_t>(vol_speed_) + 1u) * master_env_speed_;
        return true;
    case 0x4082:
        if (!sound_io_enable_) return true;
        wave_freq_ = static_cast<std::uint16_t>((wave_freq_ & 0x0f00u) | value);
        return true;
    case 0x4083:
        if (!sound_io_enable_) return true;
        wave_freq_ = static_cast<std::uint16_t>((wave_freq_ & 0x00ffu) | (static_cast<std::uint16_t>(value & 0x0f) << 8));
        env_halt_ = (value & 0x40) != 0;
        wave_halt_ = (value & 0x80) != 0;
        if (wave_halt_) {
            wave_accum_ = 0;
            wave_pos_ = 0;
        }
        if (env_halt_) {
            vol_timer_ = 8u * (static_cast<std::uint32_t>(vol_speed_) + 1u) * master_env_speed_;
            mod_timer_ = 8u * (static_cast<std::uint32_t>(mod_speed_) + 1u) * master_env_speed_;
        }
        return true;
    case 0x4084:
        if (!sound_io_enable_) return true;
        mod_halt_ = (value & 0x80) != 0;
        mod_increase_ = (value & 0x40) != 0;
        mod_speed_ = value & 0x3f;
        if (mod_halt_) mod_gain_ = mod_speed_;
        mod_timer_ = 8u * (static_cast<std::uint32_t>(mod_speed_) + 1u) * master_env_speed_;
        return true;
    case 0x4085:
        if (!sound_io_enable_) return true;
        mod_counter_ = sign_extend_7bit(value);
        return true;
    case 0x4086:
        if (!sound_io_enable_) return true;
        mod_freq_ = static_cast<std::uint16_t>((mod_freq_ & 0x0f00u) | value);
        return true;
    case 0x4087:
        if (!sound_io_enable_) return true;
        mod_freq_ = static_cast<std::uint16_t>((mod_freq_ & 0x00ffu) | (static_cast<std::uint16_t>(value & 0x0f) << 8));
        mod_disabled_ = (value & 0x80) != 0;
        if (mod_disabled_) {
            mod_accum_ = 0;
            mod_pos_ = 0;
        }
        return true;
    case 0x4088:
        if (!sound_io_enable_) return true;
        if (mod_disabled_) {
            mod_table_[mod_write_pos_ & 0x1f] = value & 0x07;
            mod_write_pos_ = static_cast<std::uint8_t>((mod_write_pos_ + 1) & 0x1f);
        }
        return true;
    case 0x4089:
        if (!sound_io_enable_) return true;
        wave_write_enable_ = (value & 0x80) != 0;
        master_vol_ = value & 0x03;
        return true;
    case 0x408a:
        if (!sound_io_enable_) return true;
        master_env_speed_ = value;
        vol_timer_ = 8u * (static_cast<std::uint32_t>(vol_speed_) + 1u) * master_env_speed_;
        mod_timer_ = 8u * (static_cast<std::uint32_t>(mod_speed_) + 1u) * master_env_speed_;
        return true;
    default:
        return address < 0x6000;
    }
}

void FdsBoard::clock_timer() {
    if (!irq_enable_) return;
    if (irq_counter_ == 0) {
        timer_irq_ = true;
        irq_counter_ = irq_reload_;
        if (!irq_repeat_) irq_enable_ = false;
    } else {
        --irq_counter_;
    }
}

void FdsBoard::clock_watchdog(std::uint16_t address) {
    if (!disk_io_enable_) {
        refresh_counter_ = 0;
        watchdog_timer_ = 4095;
        return;
    }
    const bool in_dram = address >= 0x6000 && address < 0xe000;
    bool reloaded = false;
    if (!in_dram) {
        refresh_counter_ = (refresh_counter_ + 1) & 0x7f;
        if (refresh_counter_ == 0) {
            watchdog_timer_ = 3245;
            reloaded = true;
        }
    }
    if (!reloaded) {
        if (watchdog_timer_ == 0) {
            watchdog_timer_ = 4095;
            if (watchdog_enable_) watchdog_irq_ = true;
        } else {
            --watchdog_timer_;
        }
    }
}

void FdsBoard::step_drive_byte() {
    const auto side = disk_.inserted_side_data();
    if (side.empty()) {
        end_of_head_ = true;
        scanning_ = false;
        scan_finished_ = true;
        return;
    }

    if (read_mode_) {
        if (crc_bytes_remaining_ > 0) {
            --crc_bytes_remaining_;
            const std::uint8_t crc_byte = (crc_bytes_remaining_ == 1)
                ? static_cast<std::uint8_t>(crc_read_expected_ & 0xffu)
                : static_cast<std::uint8_t>(crc_read_expected_ >> 8);
            read_data_ = crc_byte;
            if (crc_bytes_remaining_ == 0) {
                gap_ended_ = false;
                block_remaining_ = 0;
            }
            byte_transfer_flag_ = true;
            data_ready_ = true;
            if (disk_irq_enable_) disk_irq_ = true;
            return;
        }

        if (!drive_ready_) {
            // Skipping gap while waiting for BIOS to assert drive_ready_ ($4025.6)
            return;
        }

        if (!gap_ended_) {
            // Skip any zero padding between blocks until the next block type (1..4)
            while (disk_pos_ < side.size() && side[disk_pos_] == 0x00) ++disk_pos_;
            if (disk_pos_ >= side.size()) {
                end_of_head_ = true;
                scanning_ = false;
                scan_finished_ = true;
                return;
            }
            // Virtual $80 start mark immediately before the block
            gap_ended_ = true;
            crc_ = 0;
            crc_error_ = false;
            block_crc_pending_ = false;
            update_crc(0x80);
            current_block_type_ = side[disk_pos_];
            switch (current_block_type_) {
            case 1: block_remaining_ = 56; break;
            case 2: block_remaining_ = 2; break;
            case 3: block_remaining_ = 16; break;
            case 4: block_remaining_ = static_cast<std::uint32_t>(last_file_size_) + 1u; break;
            default: block_remaining_ = static_cast<std::uint32_t>(side.size() - disk_pos_); break;
            }
            return;
        }

        if (block_remaining_ > 0) {
            if (disk_pos_ >= side.size()) {
                end_of_head_ = true;
                scanning_ = false;
                scan_finished_ = true;
                return;
            }
            const std::uint8_t byte = side[disk_pos_];
            if (current_block_type_ == 3) {
                // Capture file size (offsets 13..14 within 16-byte block 3)
                const std::uint32_t offset = 16u - block_remaining_;
                if (offset == 13) last_file_size_ = static_cast<std::uint16_t>((last_file_size_ & 0xff00u) | byte);
                else if (offset == 14) last_file_size_ = static_cast<std::uint16_t>((last_file_size_ & 0x00ffu) | (static_cast<std::uint16_t>(byte) << 8));
            }
            read_data_ = byte;
            update_crc(byte);
            ++disk_pos_;
            --block_remaining_;
            if (block_remaining_ == 0) {
                // Pre-compute the expected CRC-16 for this block
                const auto saved_crc = crc_;
                update_crc(0);
                update_crc(0);
                crc_read_expected_ = crc_;
                crc_ = saved_crc;
                // Finalize crc_ as if the 2 valid CRC bytes were also read -> matches crc_read_expected_
                crc_ = crc_read_expected_;
                block_crc_pending_ = true;
            }
            byte_transfer_flag_ = true;
            data_ready_ = true;
            if (disk_irq_enable_) disk_irq_ = true;
            return;
        }

        // If BIOS keeps reading past block without asserting $4025.4, stream the 2 CRC bytes
        if (block_crc_pending_) {
            block_crc_pending_ = false;
            crc_bytes_remaining_ = 2;
            step_drive_byte();
        }
    } else {
        // Write mode ($4025.2 == 0)
        if (crc_bytes_remaining_ > 0) {
            --crc_bytes_remaining_;
            if (crc_bytes_remaining_ == 0) {
                gap_ended_ = false;
                crc_ = 0;
            }
            byte_transfer_flag_ = true;
            data_ready_ = true;
            if (disk_irq_enable_) disk_irq_ = true;
            return;
        }

        if (!drive_ready_) {
            // Writing gap bytes ($00)
            byte_transfer_flag_ = true;
            data_ready_ = true;
            if (disk_irq_enable_) disk_irq_ = true;
            return;
        }

        if (!gap_ended_) {
            if (write_data_ == 0x80) {
                gap_ended_ = true;
                crc_ = 0;
                update_crc(0x80);
            }
            byte_transfer_flag_ = true;
            data_ready_ = true;
            if (disk_irq_enable_) disk_irq_ = true;
            return;
        }

        // Active block payload write -> persists into FdsDisk delta without modifying base image
        if (disk_pos_ >= fds_side_size) {
            end_of_head_ = true;
            scanning_ = false;
            scan_finished_ = true;
            return;
        }
        disk_.write_inserted(disk_pos_++, write_data_);
        update_crc(write_data_);
        byte_transfer_flag_ = true;
        data_ready_ = true;
        if (disk_irq_enable_) disk_irq_ = true;
    }
}

void FdsBoard::clock_drive() {
    const auto current_side = disk_.inserted_side();
    if (current_side != observed_side_) {
        if (observed_side_.has_value() && current_side.has_value()) {
            // Direct side-to-side swap: briefly report ejected so BIOS notices the new side
            swap_eject_cycles_ = kSwapEjectCycles;
        } else {
            swap_eject_cycles_ = 0;
        }
        observed_side_ = current_side;
        scanning_ = false;
        scan_finished_ = false;
        end_of_head_ = true;
        data_ready_ = false;
        disk_pos_ = 0;
        gap_ended_ = false;
        block_remaining_ = 0;
        block_crc_pending_ = false;
        crc_bytes_remaining_ = 0;
        drive_delay_ = 0;
    }

    if (swap_eject_cycles_ > 0) {
        --swap_eject_cycles_;
        return;
    }

    if (!disk_io_enable_ || !disk_present() || !motor_on_ || transfer_reset_) {
        scanning_ = false;
        scan_finished_ = false;
        end_of_head_ = true;
        data_ready_ = false;
        return;
    }

    if (scan_finished_) {
        return;
    }

    if (!scanning_) {
        if (drive_delay_ == 0) {
            drive_delay_ = kMotorStartDelay;
        }
        if (--drive_delay_ > 0) return;
        scanning_ = true;
        end_of_head_ = false;
        disk_pos_ = 0;
        gap_ended_ = false;
        block_remaining_ = 0;
        block_crc_pending_ = false;
        crc_bytes_remaining_ = 0;
        drive_delay_ = kCyclesPerByte;
        return;
    }

    if (drive_delay_ > 0 && --drive_delay_ > 0) return;
    drive_delay_ = kCyclesPerByte;
    step_drive_byte();
}

void FdsBoard::clock_audio() {
    if (!sound_io_enable_) {
        audio_filtered_ += kAudioLpfAlpha * (0.f - audio_filtered_);
        return;
    }

    // Envelopes
    if (!wave_halt_ && !env_halt_ && master_env_speed_ != 0) {
        if (!vol_halt_) {
            if (vol_timer_ == 0) {
                vol_timer_ = 8u * (static_cast<std::uint32_t>(vol_speed_) + 1u) * master_env_speed_;
                if (vol_increase_) {
                    if (vol_gain_ < 32) ++vol_gain_;
                } else {
                    if (vol_gain_ > 0) --vol_gain_;
                }
            } else {
                --vol_timer_;
            }
        }
        if (!mod_halt_) {
            if (mod_timer_ == 0) {
                mod_timer_ = 8u * (static_cast<std::uint32_t>(mod_speed_) + 1u) * master_env_speed_;
                if (mod_increase_) {
                    if (mod_gain_ < 32) ++mod_gain_;
                } else {
                    if (mod_gain_ > 0) --mod_gain_;
                }
            } else {
                --mod_timer_;
            }
        }
    }

    // Modulation unit
    if (!mod_disabled_ && mod_freq_ != 0) {
        mod_accum_ += mod_freq_;
        if (mod_accum_ >= 0x10000u) {
            mod_accum_ &= 0xffffu;
            const std::uint8_t entry = mod_table_[(mod_pos_ >> 1) & 0x1f] & 0x07;
            mod_pos_ = static_cast<std::uint8_t>((mod_pos_ + 1) & 0x3f);
            if (entry == 4) mod_counter_ = 0;
            else mod_counter_ = sign_extend_7bit(static_cast<int>(mod_counter_) + kModDelta[entry]);
        }
    }

    // Pitch modulation
    int pitch = static_cast<int>(wave_freq_);
    if (!mod_disabled_ && mod_gain_ != 0 && wave_freq_ != 0) {
        int temp = static_cast<int>(mod_counter_) * static_cast<int>(mod_gain_);
        const int remainder = temp & 0x0f;
        temp >>= 4;
        if (remainder > 0 && (temp & 0x80) == 0) {
            temp += (mod_counter_ < 0) ? -1 : 2;
        }
        if (temp >= 192) temp -= 256;
        else if (temp < -64) temp += 256;
        pitch += (static_cast<int>(wave_freq_) * temp) >> 6;
        if (pitch < 0) pitch = 0;
    }

    // Wave table accumulator
    if (!wave_halt_ && !wave_write_enable_) {
        wave_accum_ = (wave_accum_ + static_cast<std::uint32_t>(pitch)) & 0x3fffffu;
        wave_pos_ = static_cast<std::uint8_t>((wave_accum_ >> 16) & 0x3f);
    }
    if (!wave_write_enable_) {
        const unsigned gain = std::min<unsigned>(vol_gain_, 32u);
        const float level = static_cast<float>(wave_[wave_pos_ & 0x3f] * gain) / 2016.0f;
        audio_raw_ = level * kMasterVolScale[master_vol_ & 0x03];
    }

    audio_filtered_ += kAudioLpfAlpha * (audio_raw_ - audio_filtered_);
}

void FdsBoard::clock_m2(std::uint64_t cycle) {
    CartridgeMemory dummy;
    clock_m2(cycle, dummy, 0);
}

void FdsBoard::clock_m2(std::uint64_t, CartridgeMemory&, std::uint16_t address) {
    clock_timer();
    clock_watchdog(address);
    clock_drive();
    clock_audio();
}

float FdsBoard::audio() const {
    return expansion_audio::fds.apply(audio_filtered_);
}

void FdsBoard::sync_state(StateArchive& archive) {
    archive.field(mirror_);
    if (!archive.output && (mirror_ < Mirror::Horizontal || mirror_ > Mirror::Four)) {
        archive.valid = false;
        return;
    }

    archive.field(disk_io_enable_);
    archive.field(sound_io_enable_);
    archive.field(watchdog_enable_);
    archive.field(watchdog_irq_);
    archive.field(refresh_counter_);
    archive.field(watchdog_timer_);
    archive.field(ext_out_);

    archive.field(irq_reload_);
    archive.field(irq_counter_);
    archive.field(irq_repeat_);
    archive.field(irq_enable_);
    archive.field(timer_irq_);

    archive.field(motor_on_);
    archive.field(transfer_reset_);
    archive.field(read_mode_);
    archive.field(crc_control_);
    archive.field(drive_ready_);
    archive.field(disk_irq_enable_);

    archive.field(disk_irq_);
    archive.field(byte_transfer_flag_);
    archive.field(data_ready_);
    archive.field(crc_error_);
    archive.field(end_of_head_);
    archive.field(scanning_);
    archive.field(scan_finished_);
    archive.field(gap_ended_);

    archive.field(read_data_);
    archive.field(write_data_);
    archive.field(crc_);
    archive.field(crc_read_expected_);
    archive.field(crc_bytes_remaining_);
    archive.field(drive_delay_);
    archive.field(disk_pos_);
    archive.field(block_remaining_);
    archive.field(last_file_size_);
    archive.field(current_block_type_);
    archive.field(block_crc_pending_);

    archive.field(swap_eject_cycles_);

    archive.field(wave_);
    archive.field(mod_table_);
    archive.field(vol_gain_);
    archive.field(vol_speed_);
    archive.field(vol_halt_);
    archive.field(vol_increase_);
    archive.field(vol_timer_);

    archive.field(mod_gain_);
    archive.field(mod_speed_);
    archive.field(mod_halt_);
    archive.field(mod_increase_);
    archive.field(mod_timer_);

    archive.field(wave_freq_);
    archive.field(wave_halt_);
    archive.field(env_halt_);
    archive.field(wave_accum_);
    archive.field(wave_pos_);

    archive.field(mod_counter_);
    archive.field(mod_freq_);
    archive.field(mod_disabled_);
    archive.field(mod_accum_);
    archive.field(mod_pos_);
    archive.field(mod_write_pos_);

    archive.field(wave_write_enable_);
    archive.field(master_vol_);
    archive.field(master_env_speed_);
    archive.field(audio_raw_);
    archive.field(audio_filtered_);
    if (!archive.output) {
        if (!std::isfinite(audio_raw_) || !std::isfinite(audio_filtered_) ||
            wave_pos_ >= wave_.size() || mod_pos_ >= 64 ||
            mod_write_pos_ >= mod_table_.size() || disk_pos_ > fds_side_size ||
            crc_bytes_remaining_ > 2 || refresh_counter_ >= 128 || watchdog_timer_ > 4095) {
            archive.valid = false;
            return;
        }
        vol_gain_ &= 0x3fu;
        mod_gain_ &= 0x3fu;
        master_vol_ &= 0x03u;
    }

    disk_.sync_state(archive);
    bool has_observed_side = observed_side_.has_value();
    std::uint8_t observed_side_idx = has_observed_side ? static_cast<std::uint8_t>(*observed_side_) : 0;
    archive.field(has_observed_side);
    archive.field(observed_side_idx);
    if (!archive.output && archive.valid) {
        if (has_observed_side) {
            if (observed_side_idx >= disk_.side_count()) {
                archive.valid = false;
                return;
            }
            observed_side_ = observed_side_idx;
        } else {
            observed_side_.reset();
        }
    }
}

}
