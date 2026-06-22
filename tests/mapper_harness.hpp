#pragma once

#include "nes/nes.hpp"

#include <bit>
#include <limits>
#include <stdexcept>
#include <string_view>

namespace mapper_test {

using nespole::MemorySpace;
using nespole::Step;
using nespole::nes::Nes;
using nespole::nes::RomConsole;
using nespole::nes::RomFormat;
using Bytes = std::vector<std::uint8_t>;

inline void require(bool condition, std::string_view reason) {
    if (!condition) throw std::runtime_error(std::string(reason));
}

struct RomSpec {
    unsigned mapper{}, submapper{};
    std::size_t prg_size{0x8000}, chr_size{0x2000};
    RomFormat format{RomFormat::Nes2};
    unsigned flags{}, prg_ram{}, chr_ram{};
    RomConsole console{RomConsole::NesFamicom};
    unsigned vs_type{}, expansion_device{};
};

struct RomImage {
    Bytes bytes;
    std::size_t prg_size;

    std::span<std::uint8_t> prg() { return std::span(bytes).subspan(16, prg_size); }
    std::span<std::uint8_t> chr() { return std::span(bytes).subspan(16 + prg_size); }
};

inline RomImage make_rom(const RomSpec& spec) {
    const bool nes2 = spec.format == RomFormat::Nes2;
    require(nes2 || spec.format == RomFormat::INes, "Unsupported synthetic header format");
    require(spec.mapper <= (nes2 ? 0xfff : 0xff) && spec.submapper <= (nes2 ? 15u : 0u),
            "Mapper identity does not fit the synthetic header");
    require(!(spec.flags & ~0xbu) && spec.prg_ram <= 0xff && spec.chr_ram <= 0xff &&
            (nes2 || (!spec.prg_ram && !spec.chr_ram)), "Invalid synthetic header flags or RAM sizes");
    require(spec.vs_type <= 0xff && spec.expansion_device <= 0x3f &&
            (nes2 || (!spec.vs_type && !spec.expansion_device)), "Invalid synthetic NES 2.0 console options");
    const auto encode = [nes2](std::size_t size, unsigned unit) -> unsigned {
        if (size % unit == 0 && size / unit <= (nes2 ? 0xeffu : 0xffu)) return unsigned(size / unit);
        require(nes2, "ROM size does not fit iNES");
        const auto exponent = std::countr_zero(size);
        const auto multiplier = size >> exponent;
        require(exponent < 64 && multiplier <= 7, "ROM size does not fit NES 2.0");
        return 0xf00 | (unsigned(exponent) << 2) | unsigned(multiplier >> 1);
    };
    const auto prg = encode(spec.prg_size, 0x4000);
    const auto chr = encode(spec.chr_size, 0x2000);
    constexpr auto max = std::numeric_limits<std::size_t>::max();
    require(spec.prg_size <= max - 16 && spec.chr_size <= max - 16 - spec.prg_size,
            "Synthetic ROM size overflows");
    RomImage image{Bytes(16 + spec.prg_size + spec.chr_size), spec.prg_size};
    auto& rom = image.bytes;
    rom[0] = 'N'; rom[1] = 'E'; rom[2] = 'S'; rom[3] = 0x1a;
    rom[4] = prg & 0xff;
    rom[5] = chr & 0xff;
    rom[6] = ((spec.mapper & 15) << 4) | spec.flags;
    rom[7] = (spec.mapper & 0xf0) | (nes2 ? 8 : 0) | static_cast<unsigned>(spec.console);
    if (nes2) {
        rom[8] = (spec.submapper << 4) | (spec.mapper >> 8);
        rom[9] = ((chr >> 8) << 4) | (prg >> 8);
        rom[10] = spec.prg_ram;
        rom[11] = spec.chr_ram;
        rom[13] = spec.vs_type;
        rom[15] = spec.expansion_device;
    }
    for (std::size_t i = 0; i < spec.prg_size; ++i) image.prg()[i] = (i / 0x2000) & 0xff;
    for (std::size_t i = 0; i < spec.chr_size; ++i) image.chr()[i] = (i / 0x400) & 0xff;
    return image;
}

struct BusWrite {
    std::uint64_t cycle;
    std::uint16_t address;
    std::uint8_t value;
    bool operator==(const BusWrite&) const = default;
};

struct IrqEdge {
    std::uint64_t cycle;
    bool asserted;
    bool operator==(const IrqEdge&) const = default;
};

struct Trace {
    std::vector<BusWrite> writes;
    std::vector<IrqEdge> irq_edges;
    std::uint64_t audio_hash{14695981039346656037ull};
    std::size_t samples{};
    bool initial_irq{}, final_irq{};
    bool operator==(const Trace&) const = default;
};

class Runner {
public:
    explicit Runner(std::span<const std::uint8_t> image) {
        std::string error;
        const auto loaded = nes.load_rom(image, error);
        require(loaded, error);
    }

    // The CPU and PPU advance together. A cycle budget stops at the first
    // instruction boundary at or beyond the requested cycle (including DMA).
    Trace cycles(std::uint64_t count) { return advance(count, false); }
    Trace frames(std::uint64_t count) { return advance(count, true); }

    std::uint8_t cpu(std::uint16_t address) const { return nes.peek(address); }
    std::uint8_t ppu(std::uint16_t address) const { return nes.debug_read(MemorySpace::Ppu, address); }
    Bytes save() const { return nes.save_state(); }
    void restore(std::span<const std::uint8_t> state) {
        std::string error;
        const auto loaded = nes.load_state(state, error);
        require(loaded, error);
    }

    Nes nes;

private:
    Trace advance(std::uint64_t count, bool by_frame) {
        Trace result;
        result.initial_irq = result.final_irq = nes.mapper_irq();
        struct ClearHook {
            Nes& nes;
            ~ClearHook() { nes.set_cycle_hook({}); }
        } clear{nes};
        nes.set_cycle_hook([&](auto cycle, auto irq, auto write) {
            if (write) result.writes.push_back({cycle, write->address, write->value});
            if (irq != result.final_irq) result.irq_edges.push_back({cycle, irq});
            result.final_irq = irq;
        });
        const auto start = nes.debug_state().cycles;
        while (by_frame ? count != 0 : nes.debug_state().cycles - start < count) {
            nes.step(by_frame ? Step::Frame : Step::Instruction);
            if (by_frame) --count;
            for (const auto sample : nes.audio_samples()) {
                const auto bits = std::bit_cast<std::uint32_t>(sample);
                for (unsigned shift = 0; shift < 32; shift += 8)
                    result.audio_hash = (result.audio_hash ^ ((bits >> shift) & 255)) * 1099511628211ull;
                ++result.samples;
            }
        }
        return result;
    }
};

}
