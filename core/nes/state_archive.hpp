#pragma once

#include <bit>
#include <cstdint>
#include <span>
#include <type_traits>
#include <vector>

namespace nespole::nes {

class Apu;
class Cartridge;
class Nes;

struct StateArchive {
    enum class Layout { FixedMapper, MapperRecord, MemoryRegions, Controls, VsSystem };
    std::vector<std::uint8_t>* output{};
    std::span<const std::uint8_t> input{};
    bool valid{true};
    bool legacy_board_memory{};

    template<class T> void field(T& value) {
        if constexpr (std::is_same_v<T, bool>) {
            std::uint8_t byte = value;
            field(byte);
            valid &= byte <= 1;
            value = byte != 0;
        } else if constexpr (std::is_same_v<T, float>) {
            auto bits = std::bit_cast<std::uint32_t>(value);
            field(bits);
            value = std::bit_cast<float>(bits);
        } else if constexpr (std::is_enum_v<T>) {
            auto byte = static_cast<std::underlying_type_t<T>>(value);
            field(byte);
            value = static_cast<T>(byte);
        } else if constexpr (std::is_integral_v<T>) {
            using U = std::make_unsigned_t<T>;
            if (output) {
                auto bits = static_cast<U>(value);
                for (unsigned i = 0; i < sizeof(T); ++i)
                    output->push_back(static_cast<std::uint8_t>(bits >> (i * 8)));
            } else if (valid && input.size() >= sizeof(T)) {
                U bits{};
                for (unsigned i = 0; i < sizeof(T); ++i) bits |= U(input[i]) << (i * 8);
                value = std::bit_cast<T>(bits);
                input = input.subspan(sizeof(T));
            } else valid = false;
        } else {
            for (auto& item : value) field(item);
        }
    }

    template<class... T> void fields(T&... args) { (field(args), ...); }

    template<class Device> void device_record(Device& device) {
        const auto expected_version = device.state_version();
        if (output) {
            std::vector<std::uint8_t> bytes;
            StateArchive record{&bytes};
            device.sync_state(record);
            auto version = expected_version;
            auto length = static_cast<std::uint32_t>(bytes.size());
            fields(version, length);
            output->insert(output->end(), bytes.begin(), bytes.end());
        } else {
            std::uint16_t version{};
            std::uint32_t length{};
            fields(version, length);
            if (!valid || version != expected_version || length > input.size()) {
                valid = false;
                return;
            }
            StateArchive record{nullptr, input.first(length)};
            device.sync_state(record);
            valid = record.valid && record.input.empty();
            legacy_board_memory = record.legacy_board_memory;
            input = input.subspan(length);
        }
    }

    void cartridge(Cartridge& cart, Layout layout);
    void payload(Nes& n, Layout layout);
    static bool bounds(const Nes& n);
};

}
