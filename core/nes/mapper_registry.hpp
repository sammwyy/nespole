#pragma once

#include "nes/mapper.hpp"

#include <string>
#include <string_view>

namespace nespole::nes {

struct MapperKey {
    unsigned mapper{}, submapper{};
    bool operator==(const MapperKey&) const = default;
};

struct MapperRegistration {
    MapperKey key;
    std::string_view name;
    std::unique_ptr<Mapper> (*factory)(const RomHeader&);
};

std::span<const MapperRegistration> mapper_registry();
const MapperRegistration* find_mapper(MapperKey key);
std::unique_ptr<Mapper> create_mapper(const RomHeader& header, std::string& error);

template<class Board>
std::unique_ptr<Mapper> make_mapper(const RomHeader& header) {
    return std::make_unique<Board>(header);
}

}
