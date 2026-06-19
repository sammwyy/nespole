#include "nes/axrom.hpp"
#include "nes/mapper_registry.hpp"
#include "nes/state_archive.hpp"

namespace nespole::nes {

std::span<const MapperRegistration> axrom_registrations() {
    static constexpr MapperRegistration entries[]{
        {{7, 0}, "AxROM", make_mapper<Axrom>},
        {{7, 1}, "AxROM (no bus conflicts)", make_mapper<Axrom>},
        {{7, 2}, "AxROM (bus conflicts)", make_mapper<Axrom>},
    };
    return entries;
}

void Axrom::write_prg(std::uint16_t, std::uint8_t value, std::uint64_t) {
    bank_ = value & 7;
    mirror_ = (value & 0x10) ? Mirror::Upper : Mirror::Lower;
}

void Axrom::sync_state(StateArchive& state) {
    state.fields(bank_, mirror_);
    state.valid &= mirror_ == Mirror::Lower || mirror_ == Mirror::Upper;
}

}
