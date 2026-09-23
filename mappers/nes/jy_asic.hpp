#pragma once

#include "nes/mapper.hpp"

namespace nespole::nes {

struct JyBankWindow {
    unsigned base, mask;

    constexpr unsigned select(unsigned inner_bank) const { return base | (inner_bank & mask); }
};

struct JyOuterBanks {
    JyBankWindow prg; // 8 KiB pages
    JyBankWindow chr; // 1 KiB pages
};

constexpr JyOuterBanks jy_base_outer_banks(std::uint8_t d003, unsigned) {
    const auto chr_base = unsigned(d003 & 0x18) << 6;
    return {{unsigned(d003 & 6) << 5, 0x3f},
            (d003 & 0x20) ? JyBankWindow{chr_base, 0x1ff} :
                            JyBankWindow{chr_base | (unsigned(d003 & 1) << 8), 0xff}};
}

enum class JyNametables { Configurable, Disabled, AlwaysExtended };

struct JyBoardConfig {
    // The decoder receives $D003 and the current CHR mode (0 through 3).
    JyOuterBanks (*outer_banks)(std::uint8_t, unsigned) = jy_base_outer_banks;
    JyNametables nametables = JyNametables::Configurable;
    bool legacy_work_ram = false;
    bool bank_rom_nametables = false;
    bool reset_chr_latches_and_irq = false;
    bool rom_nametables_read_only = false;
};

std::unique_ptr<Mapper> make_jy_asic(const RomHeader&, JyBoardConfig);

}
