# Emulation Accuracy & Test Suites

Nespole models the NES/Famicom CPU, PPU, APU, DMA unit, and cartridge bus on a cycle-by-cycle basis (3 PPU dots per CPU cycle on NTSC, 3.2 dots/cycle via 5-subcycle accumulator on PAL, and 15:5 hybrid timing on Dendy). Every push to GitHub Actions runs **AccuracyCoin** and the internal CTest hardware/mapper regression suites.

## Summary Results

| Test Suite | Author | Subsystems Covered | Result |
| :--- | :--- | :--- | ---: |
| **AccuracyCoin** (`fa5e134`) | 100thCoin | Official & unofficial 6502 opcodes, dummy R/W, open bus, OAM/DMC DMA conflicts & aborts, APU counters/DMC, PPU VBlank/NMI/OAM/BG/scrolling | **147 / 147** (100%) |
| **instr_test-v5** (`all_instrs`) | blargg | All 256 official and unofficial 6502 opcodes, flags, and addressing modes | **16 / 16** (100%) |
| **instr_misc** | blargg | Absolute-X/branch page wraparound, dummy reads on RMW/indexed ops | **4 / 4** (100%) |
| **cpu_interrupts_v2** | blargg | CLI/SEI/PLP latency, NMI/BRK/IRQ hijacking, DMA + IRQ interaction | **5 / 5** (100%) |
| **ppu_vbl_nmi** | blargg | Single-dot VBlank flag set/clear, NMI suppression, even/odd frame skip | **10 / 10** (100%) |
| **apu_test** | blargg | Length counters, 4-step & 5-step frame counter jitter, IRQ timing, DMC rates | **8 / 8** (100%) |
| **mmc3_test** & **mmc3_test_2** | blargg | PPU A12 edge qualification, scanline timing, MMC3 rev A/B & MMC6 behavior | **12 / 12** (100%) |
| **Internal Core & Mapper Suite** | Nespole | Synthetic cycle-trace tests for CPU/PPU/APU, FDS RP2C33, NSF2, VS DualSystem, SNES, TAS, and 480 mapper IDs | **25 / 25** CTest targets |

*(Note: AccuracyCoin also includes 5 ungraded `DRAW` inspection screens on Page 12 showing power-on register/RAM state; all 147 graded tests pass.)*

## Hardware Timing Details

### CPU, Bus & DMA (`RP2A03G` / `RP2A07`)
- Instruction-cycle accurate 6502 core including all unofficial opcodes (`SLO`, `RLA`, `SRE`, `RRA`, `SAX`, `LAX`, `DCP`, `ISC`, `ANC`, `ASR`, `ARR`, `ANE`, `LXA` with `$FF` magic constant, `AXS`, `SHA`/`SHX`/`SHY`/`SHS`, `LAE`, and `KIL` jam state).
- Separate internal CPU data bus (`$4015`) vs. external CPU open bus, including partial pin driving by expansion hardware and controller ports.
- Exact OAM DMA (`$4014`) + DMC sample DMA cycle stealing, alignment/dummy cycles, bus conflicts with `$2002`/`$2007`/`$4015`/`$4016`, and explicit/implicit DMC DMA aborts.
- Optional decimal mode (`SED`/`CLD`) enabled only when requested by NES 2.0 extended famiclone headers.

### PPU (`RP2C02G` / `RP2C07` / VS RGB PPUs)
- Dot-accurate rendering pipeline: background tile/attribute fetches, shift registers, secondary OAM evaluation, sprite-0 hit timing, hardware sprite overflow bug, and odd-frame idle dot skip.
- Single-dot VBlank suppression and NMI edge/control timing around scanline 241 and pre-render scanline 261 (311 on PAL/Dendy).
- Immediate `PPUMASK` render/layer muxing paired with the 2-dot DAC greyscale/emphasis delay pipeline for mid-scanline writes.
- Second-write `$2006` (`t -> v`) wired-AND scroll collision when landing on coarse-X or fine-Y increment dots.
- Hardware palette tables for VS. System RGB PPUs (`RP2C03B`, `RP2C04-0001..0004`, `RC2C05-01..05`) including `$2000`/`$2001` swap and `$2002` security bits.

### Optional Hardware Revision Quirks
Configurable from **Preferences -> Emulation** or via CLI flags:
- `--dmc-duplication 1`: `RP2A03H` 1-byte DMC sample buffer duplication glitch.
- `--oam-decay 1`: `RP2C02` OAM DRAM row decay to `$FF` after extended forced blanking (>9,000 PPU dots).
- `--ppu-2000-glitch 1`: Dot-257 `$2000` bus-conflict horizontal nametable glitch.
- `--ram-init zeros|ones|stripe`: Power-on 6116 SRAM fill pattern.

### Console Regions & Subsystems
- **NES NTSC** (`60.0988 Hz`, `1.789773 MHz`, 262 scanlines, 3:1 PPU:CPU)
- **Famicom** (NTSC timing + cartridge expansion audio routing, P2 microphone on `$4016.D2`, and 15-pin expansion port)
- **NES PAL** (`50.0070 Hz`, `1.662607 MHz`, 312 scanlines, 3.2:1 PPU:CPU, `RP2C07` forced OAM refresh, PAL APU period/DMC tables)
- **Dendy** (`50.0070 Hz`, `1.773448 MHz`, 312 scanlines, 3:1 PPU:CPU with VBlank on scanline 291)
- **Famicom Disk System (`RP2C33`)**: Cycle-stepped GCR disk byte scanner, CRC state machine, `$4022`/`$4023` IRQ timer & disk/sound I/O reset, `$4030.D3` mirroring bit, DRAM refresh watchdog, and non-destructive `.sav` write deltas.
- **VS. DualSystem**: Dual synchronized 2A03 + 2C02 units with 512x240 stitched output, `$4016` OUT1 shared 2 KiB WRAM arbitration, and cross-CPU IRQ signaling.
- **SNES**: Backed by an adapted LakeSnes C11 core (`core/snes/lakesnes/`) covering 65816 CPU, DMA/HDMA, S-PPU modes 0-7, and SPC700 + S-DSP audio.

## Full AccuracyCoin Breakdown (147 / 147 Passed)

Reproduce locally with:
```sh
./build/linux/nespole accuracycoin AccuracyCoin.nes --json accuracycoin.json --png accuracycoin.png
```

| Category | Passed | Tests Verified |
| :--- | ---: | :--- |
| **CPU Behavior & Addressing** | 15 / 15 | ROM not writable, RAM mirroring, PC wraparound, Decimal flag, B flag, dummy R/W cycles, CPU open bus, all NOPs, Absolute/ZeroPage/Indirect/Relative indexing |
| **Unofficial Opcodes** | 66 / 66 | Full addressing coverage for `SLO`, `RLA`, `SRE`, `RRA`, `SAX`, `LAX`, `DCP`, `ISC`, `SHA`, `SHS`, `SHY`, `SHX`, `LAE`, `ANC`, `ASR`, `ARR`, `ANE`, `LXA`, `AXS`, `$EB SBC` |
| **CPU Interrupts & Timing** | 9 / 9 | Interrupt flag latency, NMI overlap BRK, NMI overlap IRQ, instruction timing, implied/branch dummy reads, `JSR` edge cases, internal data bus |
| **OAM & DMC DMA** | 12 / 12 | DMA + open bus, DMA + `$2002`/`$2007`/`$4015`/`$4016`, DMC DMA bus conflicts, DMC + OAM DMA overlap, explicit & implicit DMA aborts, DMA landing on write, DMC reload & playback rate |
| **APU Registers & Counters** | 9 / 9 | Length counter & table, frame counter IRQ, 4-step & 5-step modes, DMC channel, APU register activation, controller strobing & clocking |
| **PPU Memory, VBlank & NMI** | 12 / 12 | CHR ROM protection, PPU register mirroring & open bus, `$2007` read buffer, palette RAM quirks, VBlank start/end, NMI control/timing/suppression/disable |
| **Sprites & OAM Quirks** | 12 / 12 | Sprite 0 hit, sprite overflow, `$2002` flag timing, mid-frame sprite resize, misaligned OAM & OAM DMA, arbitrary sprite 0, OAM corruption, `$2004` behavior, `INC $4014`, sprites on scanline 0, stale sprite shifters, frozen/misaligned OAM2 |
| **Background & Scroll Pipeline** | 12 / 12 | `t` register quirks, rendering flag behavior, `$2007` read during rendering, `$2004` & `$2007` stress tests, attributes as tiles, stale BG shifters, BG serial-in, ALE + read, hybrid addresses |

## Running External Test Suites

1. **CTest suite (built-in synthetic & CLI fixtures)**:
   ```sh
   ctest --test-dir build/linux --output-on-failure --parallel
   ```
2. **AccuracyCoin**:
   ```sh
   ./build/linux/nespole accuracycoin /path/to/AccuracyCoin.nes --json out.json --png out.png
   ```
3. **Blargg `$6000`-protocol ROMs**:
   ```sh
   ./build/linux/nespole-mapper-tests blargg /path/to/test.nes 3000
   ```
4. **Optional external MMC3 hardware fixtures via CMake**:
   ```sh
   cmake -S . -B build/linux -DNESPOLE_MAPPER_FIXTURE_DIR=/path/to/fixtures
   ctest --test-dir build/linux -R nes-mapper-fixture
   ```
