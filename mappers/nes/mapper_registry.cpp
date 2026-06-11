#include "nes/mapper_registry.hpp"
#include "nes/board.hpp"

#include <vector>

namespace nespole::nes {

std::span<const MapperRegistration> nrom_registrations();

std::span<const MapperRegistration> mapper_registry() {
    static const auto entries = [] {
        std::vector<MapperRegistration> result;
        for (auto family : {nrom_registrations}) {
            const auto regs = family();
            result.insert(result.end(), regs.begin(), regs.end());
        }
        return result;
    }();
    return entries;
}

const MapperRegistration* find_mapper(MapperKey key) {
    for (const auto& entry : mapper_registry())
        if (entry.key == key) return &entry;
    return nullptr;
}

std::unique_ptr<Mapper> create_mapper(const RomHeader& header, std::string& error) {
    const MapperKey key{header.mapper, header.format == RomFormat::Nes2 ? header.submapper : 0};
    if (const auto* entry = find_mapper(key)) {
        auto normalized = header;
        normalized.submapper = key.submapper;
        error.clear();
        return entry->factory(normalized);
    }
    error = "Unsupported NES mapper " + std::to_string(key.mapper);
    if (key.submapper) error += " submapper " + std::to_string(key.submapper);
    return {};
}

}
