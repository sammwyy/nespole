# Nespole

Nespole is a cross-platform **NES**, **Famicom**, **Famicom Disk System (FDS)**, and **SNES** emulator written in C++20. It pairs a cycle-accurate 8-bit hardware core and broad cartridge mapper library with a native **wxWidgets** desktop interface, hardware inspection tools, and a headless CLI in a single executable.

- **Formats**: `.nes` (iNES & NES 2.0), `.fds` / `.qd` (FDS), `.nsf` / `.nsfe` (NSF & NSF2), `.sfc` / `.smc` (SNES)
- **Patches & Movies**: Non-destructive `.ips`, `.bps`, `.ups` soft-patching; `.fm2` and `.bk2` TAS playback
- **Platforms**: Linux (GTK3) and Windows (Win32)

## Features

### Desktop Application
- **ROM Library**: Sortable table view and frameless cover grid with background Libretro boxart fetching, search/system filtering, play time tracking, favorites, and an optional cartridge inspector sidebar.
- **Display & Audio**: Scanline-LUT nearest-neighbor and bilinear scaling, `8:7 NTSC`, `4:3 CRT`, `1:1`, and stretch aspect modes, per-axis overscan crop, on-screen telemetry HUD, live controller input overlay, and low-latency `miniaudio` output with per-channel APU/S-DSP mute controls.
- **Controllers & Peripherals**: Interactive visual key mapper (`NES-004`, `SNS-005`, 12-sensor Power Pad / Family Trainer mat, pointer/light-gun deck), adjustable rapid-fire (`3` to `30 Hz`), host gamepad support, and full peripheral emulation:
  - *NES Ports*: Standard Joypad, Four Score (4P), Zapper, Arkanoid Vaus, Power Pad, SNES Pad/Mouse, Virtual Boy Pad.
  - *Famicom 15-pin Expansion*: Hori 4P, Family BASIC Keyboard (with host keyboard passthrough), Family Trainer, Exciting Boxing, Famicom Zapper/Vaus, Subor Mouse, P2 Microphone.
  - *SNES Ports*: Joypad, SNES Mouse, Super Scope.
  - *Cartridge Hardware Hub*: Datach barcode scanner, Sunsoft-4 & Karaoke Studio sub-cartridge slots, PEC-586 / XT keyboards, cassette tape I/O, and on-cartridge RGB565 LCD preview.
- **Session Tools**: 9 quick save-state slots with undo (`Ctrl+Z`), optional auto-resume on close, non-destructive per-ROM patch stacks with isolated `.sav` files, and per-ROM Game Genie / Pro Action Replay / raw cheats.

### Debugging & Reverse-Engineering Windows
- **CPU Debugger**: Live 6502 / 65816 disassembler, register and status flag view, hardware stack (`$0100`), execution breakpoints, `Step Into` / `Step Over` / `Step Scanline` / `Step Frame`, and execution trace logging.
- **Memory Inspector**: Live hex/ASCII viewer across CPU bus, WRAM, PPU/VRAM, OAM, Palettes/CGRAM, and SPC700 ARAM, with hex byte search, pinned watchpoints, live byte pokes, and binary dumps.
- **PPU Visual Inspector**: Pattern tables, 4-screen nametables with scroll viewport overlay, SNES BG1-BG4 tilemaps, OAM table with 12x magnified sprite preview, palette swatches, pixel/address hover inspection, and PNG export.
- **APU Oscilloscope & Mixer**: Zero-crossing triggered waveform scope, per-channel level meters, frequency/MIDI note readouts, and audio ringbuffer telemetry.
- **Static Disassembler & Asset Extractor**: Control-flow label recovery (`vec_reset`, `sub_XXXX`, `loc_XXXX`), optional structured Pseudo-C view, and one-click PRG/CHR/tile-sheet/nametable/listing bundle export.

## Accuracy

Nespole's NES core models CPU/PPU/APU/DMA interactions down to individual master clock cycles, including DMA bus conflicts, single-dot VBlank/NMI suppression, `PPUMASK` 2-dot DAC pipelining, `$2006` scroll collisions, and configurable revision quirks (`2A03H` DMC duplication, OAM decay, `$2000` scroll glitch, SRAM init patterns).

| Suite | Scope | Score |
| :--- | :--- | ---: |
| **AccuracyCoin** | 6502 official/unofficial opcodes, DMA conflicts/aborts, CPU/PPU/APU edge cases | **147 / 147** (100%) |
| **blargg `instr_test-v5` & `instr_misc`** | Official + unofficial instructions, page wrap, dummy reads | **20 / 20** (100%) |
| **blargg `cpu_interrupts_v2`** | Interrupt polling latency, NMI/BRK/IRQ hijacking | **5 / 5** (100%) |
| **blargg `ppu_vbl_nmi`** | VBlank flag timing, NMI suppression, odd-frame dot skip | **10 / 10** (100%) |
| **blargg `apu_test`** | Frame counter 4/5-step jitter, length counters, IRQ | **8 / 8** (100%) |
| **blargg `mmc3_test` & `mmc3_test_2`** | MMC3 rev A/B & MMC6 A12 IRQ clocking and scanline timing | **12 / 12** (100%) |

Full breakdown, hardware notes, and reproduction commands: **[docs/ACCURACY.md](docs/ACCURACY.md)**.

## Cartridge & Mapper Support

Nespole supports **480 unique NES/Famicom mapper IDs** (**691 `(mapper, submapper)` registrations**), plus FDS, NSF/NSF2/NSFE, VS. UniSystem/DualSystem, OneBus, and SNES cartridges:

- **Nintendo**: NROM, UxROM, CNROM, AxROM, GxROM, CPROM, MMC1 (`SxROM`/`SUROM`/`SOROM`), MMC2 (`PxROM`), MMC3 (`TxROM`/`TQROM`/`TxSROM`/MMC6), MMC4 (`FxROM`), MMC5 (`ExROM`), FDS (`RP2C33`), VS. System
- **Licensed ASICs**: Konami `VRC1`/`VRC2`/`VRC3`/`VRC4`/`VRC6`/`VRC7` (Nuked-OPLL), Sunsoft `1`-`4` & `FME-7`/`5B`, Namco `108`/`163`/`175`/`340`, Bandai `FCG`/`LZ93D50`/Datach/Karaoke, Jaleco (`SS88006` + uPD775x speech), Taito `TC0190`/`TC0690`/`X1-005`/`X1-017`, Irem `G-101`/`H3001`, Tengen `RAMBO-1`
- **Homebrew**: Action 53 (`28`), UNROM 512 (`30` with SST39SF040 flash), GTROM (`111`), COOLGIRL (`342`), Magic Floor (`218`), Drip (`284`), 8-BIT XMAS LED/LCD boards
- **Unlicensed, Asian & Multicarts**: Camerica, AVE, Color Dreams, Sachen (`8259`/`74LS374N`/`JV001`), NTDEC, TXC, J.Y. Company ASIC, Waixing, Nanjing, Subor / PEC-586, C&E, Kaiser/Whirlwind FDS conversions, VT02/VT03 OneBus, and ~300 BMC/FK23/outer-latch multicart boards
- **SNES**: `LoROM`, `HiROM`, and `ExHiROM` with battery SRAM

Complete mapper table by number and submapper: **[docs/MAPPERS.md](docs/MAPPERS.md)**.

## Quick Start & Default Controls

Launch `nespole` with no arguments to open the ROM library, or pass a cartridge path directly (`nespole Contra.nes`). For Famicom Disk System games (`.fds` / `.qd`), place `disksys.rom` (8 KiB) in your config folder or select it under **Preferences -> Paths & BIOS**.

| Action | NES / Famicom (Port 1) | SNES (Port 1) | Global Hotkey |
| :--- | :--- | :--- | :--- |
| **D-Pad** | Arrow Keys | Arrow Keys | `Esc` Pause / Resume |
| **A / B** | `X` / `Z` (Turbo: `S` / `A`) | `X` / `Z` | `Tab` Fast-Forward (hold) |
| **X / Y** | - | `S` / `A` | `Shift+F5` / `F7` Save / Load State |
| **L / R** | - | `Q` / `W` | `Ctrl+Z` Undo State Save/Load |
| **Start / Select** | `Enter` / `Right Shift` | `Enter` / `Right Shift` | `F6` Next FDS Disk Side |
| **Fullscreen / Shot** | - | - | `F11` Fullscreen, `F12` Screenshot |
| **Close to Library** | - | - | `Ctrl+W` |

All controller profiles, rapid-fire rates, and global shortcuts can be rebound under **Preferences -> Controllers** and **Preferences -> Shortcuts**.

## Command-Line Interface

`nespole` acts as both the desktop launcher and a scriptable headless runner:

```sh
# Launch desktop UI with runtime overrides or open studio windows directly
nespole game.nes --fullscreen --scale 4 --model auto --cheat SXIOPO
nespole game.nes --paused --debugger --ppu-viewer

# Run headless for N frames and capture a PNG screenshot
nespole run game.nes --frames 600 --png snap.png --patch translation.bps --movie run.fm2

# Hardware & accuracy options in headless mode
nespole run game.nes --frames 300 --model pal --port2 zapper --oam-decay 1

# Run AccuracyCoin and emit structured JSON + final screen PNG
nespole accuracycoin AccuracyCoin.nes --json report.json --png accuracycoin.png

# Inspect ROM headers, disassemble CPU ranges (ASM or Pseudo-C), or extract PRG/CHR/tiles
nespole inspect game.nes
nespole disasm game.nes --start 8000 --end 83FF --pseudo-c
nespole extract game.nes --frames 60 --out ./extracted
```

Run `nespole --help` for the full list of desktop and headless flags.

## Building from Source

Requires **CMake 3.25+** and a **C++20** compiler (`GCC 13+`, `Clang 16+`, or `MSVC 2022`). Third-party libraries (`wxWidgets 3.2.8`, `miniaudio`, `nlohmann/json`, `stb`, `miniz`, `Nuked-OPLL`) are fetched and pinned by SHA-256 via CMake `FetchContent`.

### Linux
```sh
# Debian / Ubuntu
sudo apt-get install build-essential ninja-build pkg-config libgtk-3-dev libpcre2-dev \
  zlib1g-dev libjpeg-dev libpng-dev libtiff-dev libcurl4-openssl-dev

./scripts/build.sh linux
./build/linux/nespole
```

### Windows (MSYS2 MinGW64 or MSVC)
```sh
# Git Bash / MSYS2 MinGW64 with Ninja
./scripts/build.sh windows -DBUILD_SHARED_LIBS=OFF
```
```powershell
# Visual Studio (MSVC)
cmake -S . -B build/windows -A x64 -DBUILD_SHARED_LIBS=OFF
cmake --build build/windows --config Release --parallel
ctest --test-dir build/windows -C Release --output-on-failure
```

### Emulation Core & Mappers Only (No GUI Dependencies)
```sh
./scripts/build.sh linux --core-only
```

## License

Released under the [GNU General Public License v3.0](LICENSE). Third-party component licenses and hardware behavioral references are listed in [THIRD-PARTY.md](THIRD-PARTY.md).
