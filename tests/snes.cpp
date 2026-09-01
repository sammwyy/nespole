#include "snes/snes.hpp"

#include <algorithm>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <iterator>
#include <string_view>

extern "C" {
#include "snes/lakesnes/snes.h"
}

namespace {
void require(bool ok, const char* reason) {
    if (!ok) { std::cerr << reason << '\n'; std::exit(1); }
}

std::vector<std::uint8_t> rom(unsigned layout = 0, bool copier = false) {
    const unsigned prefix = copier ? 512 : 0;
    const unsigned header = prefix + (layout == 0 ? 0x7fc0 : layout == 1 ? 0xffc0 : 0x40ffc0);
    std::vector<std::uint8_t> image(header + 64);
    auto* h = image.data() + header;
    std::fill_n(h,21,'A');
    h[21] = 0x20 | layout;
    h[22] = 2;
    h[23] = 5;
    h[24] = 1;
    h[28] = h[29] = 255;
    h[61] = 0x80;
    const std::uint8_t program[]{
        0x18,0xfb,0xc2,0x30,0xa9,0x34,0x12,0x85,0x10,0xe2,0x20,
        0xa9,0x04,0x8d,0x33,0x21,                 // overscan
        0xa9,0x05,0x8d,0x05,0x21,                 // mode 5
        0xa9,0x02,0x8d,0x02,0x42,0xa9,0x64,0x8d,0x03,0x42,
        0xea,0xea,0xea,0xea,0xea,
        0xad,0x16,0x42,0x85,0x12,                 // multiplication result
        0xa9,0x01,0x8d,0x00,0x42,0x80,0xfe        // auto-read enabled
    };
    std::copy(std::begin(program),std::end(program),image.begin() + header - 0x7fc0);
    return image;
}

void write_path_fixture() {
    auto image = rom();
    // Store $42 in cartridge SRAM, then loop.
    const std::uint8_t program[]{0xa9,0x42,0x8f,0x00,0x00,0x70,0x80,0xfe};
    std::copy(std::begin(program), std::end(program), image.begin());
    std::ofstream cartridge("fixture.sfc", std::ios::binary);
    cartridge.write(reinterpret_cast<const char*>(image.data()), image.size());
    cartridge.close();
    const unsigned char ips[]{'P','A','T','C','H', 0,0,1, 0,1,0xa5, 'E','O','F'};
    std::ofstream patch("fixture.ips", std::ios::binary);
    patch.write(reinterpret_cast<const char*>(ips), sizeof ips);
    patch.close();
    require(bool(cartridge) && bool(patch), "Write Unicode path test fixtures");
}

void hidden_background_keeps_cgram_latch() {
    Snes hardware{};
    auto* ppu = ppu_init(&hardware);
    ppu_reset(ppu);
    hardware.hPos = 100;
    hardware.vPos = 1;
    ppu->evenFrame = true;
    ppu->forcedBlank = false;
    ppu->brightness = 15;
    ppu->layer[0].mainScreenEnabled = true;
    ppu->bgLayer[0].tileAdr = 0x1000;
    ppu->vram[0x1001] = 0xff;
    ppu->cgram[1] = 0x7c00;
    ppu_runLine(ppu, 1);
    require(ppu->pixelBuffer[0] == 255, "Visible background uses its tile palette entry");
    ppu->hostHiddenLayers = 1;
    ppu_runLine(ppu, 1);
    require(ppu->pixelBuffer[0] == 0, "Hidden background draws only the backdrop");
    ppu_write(ppu, 0x21, 0x42);
    ppu_write(ppu, 0x22, 0x34);
    ppu_write(ppu, 0x22, 0x12);
    require(ppu->cgram[1] == 0x1234 && ppu->cgram[0] == 0 && ppu->cgram[0x42] == 0,
            "Active-display CGRAM write still targets the hidden background pixel");
    ppu_free(ppu);
}
}

int main(int argc, char** argv) {
    if (argc == 2 && std::string_view(argv[1]) == "--path-fixture") {
        write_path_fixture();
        return 0;
    }
    using namespace nespole;
    hidden_background_keeps_cgram_latch();
    snes::Snes s;
    std::string error;
    s.run_frame();
    require(s.debug_state().cycles == 0 && s.audio_samples().empty() && s.save_state().empty(), "Empty system");
    require(!s.load_rom({},error) && !error.empty(), "Empty ROM is rejected");
    for (unsigned layout : {1u,5u}) {
        require(s.load_rom(rom(layout),error) && s.mapper() == (layout == 1 ? 2u : 3u) &&
                s.peek(0x8000) == 0x18, "HiROM and ExHiROM reset bank");
    }
    auto image = rom(0,true);
    require(s.load_rom(image,error) && s.mapper() == 1 && s.peek(0x8000) == 0x18, "Copier header is stripped");
    for (unsigned type : {0x03u,0x13u,0x34u}) {
        image[512 + 0x7fd6] = type;
        require(!s.load_rom(image,error) && error.find("Unsupported SNES chip") != std::string::npos,
                "Unsupported coprocessors are rejected");
    }
    auto previous = s.debug_state().cycles;
    s.run_frame([](const DebugState&) { return false; });
    require(previous == s.debug_state().cycles, "Break before instruction");
    const CpuWidths narrow{true,true,false};
    const auto wide = s.disassemble(0x8002,&narrow).next_widths;
    require(!wide.accumulator8 && !wide.index8 && s.disassemble(0x8004,&wide).size == 3 &&
            s.disassemble(0x8004,&narrow).size == 2, "Immediate widths follow REP");
    s.set_input(0,0x101);
    s.run_frame();
    s.run_frame();
    require(s.peek(0x7e0010) == 0x34 && s.peek(0x11) == 0x12 && s.peek(0x12) == 200,
            "65816 arithmetic, WRAM mapping and multiplier");
    require(s.peek(0x4218) == 0x80 && s.peek(0x4219) == 0x80, "Auto-read sees both B and A");
    require(s.width() == 512 && s.height() == 239 && s.framebuffer().size() == 512 * 239 * 4 &&
            s.framebuffer()[3] == 255, "Dynamic RGBA framebuffer");
    require(s.sample_channels() == 2 && s.sample_rate() == 32000 &&
            s.audio_samples().size() >= 1062 && s.audio_samples().size() <= 1068, "Stereo frame sample count");
    require(s.debug_write(MemorySpace::Aram,0xffff,0x42) && s.debug_read(MemorySpace::Aram,0xffff) == 0x42 &&
            !s.debug_write(MemorySpace::Aram,0x10000,0xff) && !s.debug_write(MemorySpace::Cpu,0x8000,0xff),
            "Memory writes respect boundaries and ROM");
    const auto state = s.save_state();
    const auto clock = s.debug_state().cycles;
    s.set_video_layers(false,false);
    require(s.save_state() == state, "Display layer preferences are not part of SNES state");
    s.set_video_layers(true,true);
    s.step(Step::Scanline);
    require(s.debug_state().cycles > clock && s.load_state(state,error) && s.debug_state().cycles == clock &&
            s.save_state() == state, "SNES state round-trip");
    auto corrupt = state;
    corrupt.back() ^= 1;
    require(!s.load_state({},error) && !s.load_state(corrupt,error) && s.save_state() == state, "Reject damaged states");
    auto invalid = state;
    constexpr unsigned wram_port = 32 + 12 + 3 + 12 * 2 + 4;
    invalid[wram_port + 2] = 2; // $20000 is just past WRAM.
    std::uint64_t hash = 14695981039346656037ull;
    for (std::size_t i = 0; i < invalid.size() - 8; ++i)
        hash = (hash ^ invalid[i]) * 1099511628211ull;
    for (unsigned i = 0; i < 8; ++i)
        invalid[invalid.size() - 8 + i] = static_cast<std::uint8_t>(hash >> (i * 8));
    require(!s.load_state(invalid,error) && error.find("out-of-range") != std::string::npos &&
            s.save_state() == state, "Reject an invalid WRAM index even with a valid checksum");
    require(s.battery_ram().size() == 2048 && !s.load_battery({}), "Battery RAM size");
    const std::vector<std::uint8_t> save(2048,0x62);
    require(s.load_battery(save) && s.peek(0x700000) == 0x62, "SRAM is mapped into cartridge space");
    s.power();
    require(s.peek(0x700000) == 0x62 && s.peek(0x10) == 0, "Power preserves SRAM and clears WRAM");
    image = rom();
    image[0x200] = 1;
    require(s.load_rom(image,error) && !s.load_state(state,error), "State stays bound to its cartridge");
}
