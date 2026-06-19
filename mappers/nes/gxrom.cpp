#include "nes/gxrom.hpp"
#include "nes/mapper_registry.hpp"
#include "nes/state_archive.hpp"

namespace nespole::nes {

std::span<const MapperRegistration> gxrom_registrations() {
    static constexpr MapperRegistration entries[]{
        {{66, 0}, "GxROM", make_mapper<Gxrom>},
        {{66, 2}, "GxROM (legacy alias)", make_mapper<Gxrom>},
    };
    return entries;
}

void Gxrom::write_prg(std::uint16_t, std::uint8_t value, std::uint64_t) {
    prg_bank_ = (value >> 4) & 3;
    chr_bank_ = value & 3;
}

void Gxrom::sync_state(StateArchive& state) { state.fields(prg_bank_, chr_bank_); }

}
