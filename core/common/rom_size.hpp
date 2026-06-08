#pragma once

#include <cstddef>

namespace nespole {

// Mapper 296 can address 256 MiB of OneBus ROM. Allow another 8 MiB for misc ROM,
// plus the 16-byte NES header and 512-byte trainer.
inline constexpr std::size_t max_rom_file_size = (256 + 8) * 1024 * 1024 + 16 + 512;

}
