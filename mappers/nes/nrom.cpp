#include "nes/nrom.hpp"
#include "nes/mapper_registry.hpp"

namespace nespole::nes {

std::span<const MapperRegistration> nrom_registrations() {
    static constexpr MapperRegistration entries[]{
        {{0, 0}, "NROM", make_mapper<Nrom>},
    };
    return entries;
}

}
