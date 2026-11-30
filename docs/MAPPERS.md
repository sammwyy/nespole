# Mapper & Cartridge Reference

Nespole implements **480 unique iNES / NES 2.0 mapper IDs** (**691 `(mapper, submapper)` board registrations**),
alongside Famicom Disk System (`FDS` / `.qd`), `NSF` / `NSF2` / `NSFE` music images, VS. UniSystem / DualSystem
arcade cabinets, VT02/VT03 OneBus systems, and SNES `LoROM` / `HiROM` / `ExHiROM` cartridges.

## Expansion Audio

| Chip | Mappers / Formats | Notes |
| :--- | :--- | :--- |
| Konami VRC6 | 24, 26, NSF | Two 8-duty pulse channels + 1 sawtooth channel |
| Konami VRC7 | 85, NSF | YM2413-derivative FM synthesis via Nuked-OPLL |
| RP2C33 (FDS) | FDS (`.fds`, `.qd`), NSF | 6-bit 64-step wavetable channel with phase modulation |
| Nintendo MMC5 | 5, NSF | Two pulse channels + 8-bit PCM (`$5010`-`$5011`) |
| Namco 163 | 19, NSF | 1 to 8 time-multiplexed wavetable channels + 16 kHz low-pass |
| Sunsoft 5B | 69, NSF | YM2149F / AY-3-8910 3-channel SSG + envelope |
| Jaleco Speech | 18, 72, 86, 92 | External uPD7755C / uPD7756C ADPCM sample playback |
| Daou 2413 | 515 | Family Noraebang OPLL FM audio + microphone |

## SNES Cartridge Boards

| Layout | Header Offset | Description |
| :--- | :--- | :--- |
| LoROM | `$7FC0` | 32 KiB banks mapped at `$8000-$FFFF`, optional battery SRAM |
| HiROM | `$FFC0` | 64 KiB linear banks across `$C00000-$FFFFFF` and `$400000-$7DFFFF` |
| ExHiROM | `$40FFC0` | Extended >4 MiB HiROM layout up to 8 MiB |

*(Coprocessor cartridges such as SuperFX, SA-1, DSP-n, and CX4 are not currently emulated.)*

## NES / Famicom Mapper Table

| Mapper | Submappers & Registered Boards |
| ---: | :--- |
| 0 | NROM |
| 1 | `.0` MMC1; `.1` MMC1 (SUROM); `.2` MMC1 (SOROM); `.3` MMC1A; `.4` MMC1 (SXROM); `.5` MMC1 (SEROM/SHROM/SH1ROM); `.6` MMC1 (2ME); `.7` MMC1 (KS-7058) |
| 2 | `.0` UxROM; `.1` UxROM (no bus conflicts); `.2` UxROM (bus conflicts) |
| 3 | `.0` CNROM; `.1` CNROM (no bus conflicts); `.2` CNROM (bus conflicts) |
| 4 | `.0` MMC3; `.1` MMC6; `.2` MMC3C (hardwired mirroring); `.3` MC-ACC; `.4` MMC3 (NEC IRQ); `.5` MMC3 with T9552 |
| 5 | MMC5 |
| 6 | `.0` FFE Magic Card (UNROM); `.1` FFE Magic Card (UN1ROM+CHRSW); `.2` FFE Magic Card (UOROM); `.3` FFE Magic Card (reverse UOROM+CHRSW); `.4` FFE Magic Card (GNROM); `.5` FFE Magic Card (CNROM-256); `.6` FFE Magic Card (CNROM-128); `.7` FFE Magic Card (NROM-256) |
| 7 | `.0` AxROM; `.1` AxROM (no bus conflicts); `.2` AxROM (bus conflicts) |
| 8 | FFE Magic Card (GNROM alias) |
| 9 | MMC2 |
| 10 | MMC4 |
| 11 | `.0` Color Dreams; `.1` Color Dreams (no bus conflicts); `.2` Color Dreams (bus conflicts) |
| 12 | `.0` SL-5020B; `.1` FFE Magic Card 4M |
| 13 | CPROM |
| 14 | Gouder SL-1632 |
| 15 | K-1029 / K-1030P |
| 16 | `.0` Bandai FCG/LZ93D50; `.1` Bandai LZ93D50 + X24C01; `.2` Bandai Datach; `.3` Bandai LZ93D50 + SRAM; `.4` Bandai FCG-1/2; `.5` Bandai LZ93D50 |
| 17 | `.0` FFE Super Magic Card; `.1` FFE Super Magic Card ($5D00 trainer); `.2` FFE Super Magic Card ($5E00 trainer); `.3` FFE Super Magic Card ($5F00 trainer) |
| 18 | Jaleco SS88006 |
| 19 | `.0` Namco 129/163; `.1` Namco 129/163; `.2` Namco 129/163; `.3` Namco 163; `.4` Namco 163; `.5` Namco 163 |
| 21 | `.0` VRC4a/c; `.1` VRC4a; `.2` VRC4c |
| 22 | VRC2a |
| 23 | `.0` VRC2b/VRC4e/f; `.1` VRC4f; `.2` VRC4e; `.3` VRC2b |
| 24 | Konami VRC6a |
| 25 | `.0` VRC2c/VRC4b/d; `.1` VRC4b; `.2` VRC4d; `.3` VRC2c |
| 26 | Konami VRC6b |
| 27 | CC-21 / legacy VRC4 |
| 28 | Action 53 |
| 29 | Sealie Computing RET-CUFROM |
| 30 | `.0` UNROM 512; `.1` UNROM 512 (no bus conflicts); `.2` UNROM 512 (bus conflicts); `.3` UNROM 512 (switchable H/V); `.4` UNROM 512 (LEDs) |
| 31 | NSF cart |
| 32 | `.0` Irem G-101; `.1` Irem G-101 (Major League) |
| 33 | Taito TC0190/TC0350 |
| 34 | `.0` BNROM / NINA-001; `.1` NINA-001/NINA-002; `.2` BNROM |
| 35 | J.Y. Company ASIC (WRAM) |
| 36 | TXC 01-22000-400 |
| 37 | MMC3 multicart (Mario / Tetris / World Cup) |
| 38 | Bit Corp PCI556 |
| 40 | `.0` NTDEC 2722; `.1` NTDEC 2752 |
| 41 | Caltron 6-in-1 |
| 42 | `.0` Mapper 42 FDS conversion; `.2` Kaiser KS-018 |
| 43 | TONY-I / YS-612 |
| 44 | Super Big 7-in-1 |
| 45 | GA23C |
| 46 | Rumble Station |
| 47 | MMC3 multicart (Super Spike / World Cup) |
| 48 | `.0` Taito TC0690/TC0190+PAL16R4; `.1` Taito TC0690 (alternate IRQ timing) |
| 49 | Super HiK 4-in-1 |
| 50 | N-32 |
| 51 | `.0` 11-in-1 Ball Games; `.1` 11-in-1 Ball Games (JY-010) |
| 52 | `.0` Realtec 8213; `.13` Realtec 8213 (mixed CHR); `.14` AB892 |
| 53 | Supervision 16-in-1 |
| 54 | Novel Diamond |
| 55 | BTL-MARIO1-MALEE2 |
| 56 | Kaiser SMB3 |
| 57 | Super GK |
| 58 | NROM / CNROM multicart |
| 59 | T3H53 / D1038 |
| 60 | Reset-based NROM-128 |
| 61 | `.0` NTDEC 0324 / GS-2017; `.1` NTDEC BS-N032 |
| 62 | Super 700-in-1 |
| 63 | `.0` NTDEC TH2291-3 / CH-011; `.1` NTDEC 82AB |
| 64 | Tengen RAMBO-1 |
| 65 | Irem H3001 |
| 66 | `.0` GxROM; `.2` GxROM (legacy alias) |
| 67 | Sunsoft-3 |
| 68 | `.0` Sunsoft-4; `.1` Sunsoft-4 (Dual Cartridge System) |
| 69 | Sunsoft FME-7 / 5B |
| 70 | Bandai discrete |
| 71 | `.0` Camerica BF9093; `.1` Camerica BF9097 (Fire Hawk) |
| 72 | Jaleco JF-17 |
| 73 | VRC3 |
| 74 | Waixing 43-393 / 860908C |
| 75 | VRC1 |
| 76 | Namcot 3446 |
| 77 | Irem LROG017 |
| 78 | `.0` Mapper 78 (unspecified); `.1` Cosmo Carrier; `.3` Holy Diver |
| 79 | AVE NINA-03/NINA-06 |
| 80 | Taito X1-005 |
| 81 | NTDEC N715021 |
| 82 | Taito X1-017 (legacy PRG order) |
| 83 | `.0` Cony; `.1` Cony NC-24; `.2` Cony N-C88; `.3` Cony N-C44 |
| 85 | `.0` Konami VRC7; `.1` Konami VRC7b (no FM); `.2` Konami VRC7a |
| 86 | `.0` Jaleco JF-13; `.1` Jaleco JF-13 (UM5100) |
| 87 | Jaleco J87 |
| 88 | Namco 118 (CHR A16) |
| 89 | Sunsoft-2 (Sunsoft-3 PCB) |
| 90 | J.Y. Company ASIC (standard mirroring) |
| 91 | `.0` J.Y. JY830623C/YY840238C; `.1` Super Fighter III EJ-006-1 |
| 92 | Jaleco JF-19 |
| 93 | Sunsoft-2 (Sunsoft-3R PCB) |
| 94 | UN1ROM |
| 95 | Namcot 3425 |
| 96 | Oeka Kids |
| 97 | Irem TAM-S1 |
| 99 | VS Unisystem |
| 103 | Doki Doki Panic FDS conversion |
| 104 | Golden Five (Pegasus 5-in-1) |
| 105 | MMC1 (NES-EVENT) |
| 106 | 890418 |
| 107 | Magic Dragon |
| 108 | `.0` Mapper 108 FDS conversions (legacy); `.1` Whirlwind Manu DH-08; `.2` Whirlwind Manu LH31 (CHR-ROM); `.3` Whirlwind Manu LH28/LH54; `.4` Whirlwind Manu LE05 |
| 111 | GTROM / parallel MMC1 |
| 112 | NTDEC 112 |
| 113 | HES NTD-8 |
| 114 | `.0` Sugar Softec/Hosenkan; `.1` Sugar Softec (Boogerman) |
| 115 | Kasheng SFC-02B/03/004 |
| 116 | `.0` SOMARI-W (Huang-1); `.1` SOMARI-P (Huang-1); `.2` SOMARI (Huang-2); `.3` Gouder SL-FC5-1 |
| 117 | Future Media |
| 118 | TxSROM |
| 119 | TQROM |
| 120 | Whirlwind Manu LH15 |
| 121 | Kasheng A9711/A9713 |
| 122 | JY043 |
| 123 | Kasheng H2288 |
| 124 | Super Game Mega Type III |
| 125 | Whirlwind Manu LH32 |
| 126 | `.0` TEC9719; `.1` TEC9719 (PRG A21 chip select); `.2` TEC9719 ($6001 chip select) |
| 127 | Double Dragon II pirate |
| 128 | Super HiK 4-in-1 |
| 132 | TXC 22211 |
| 133 | Sachen 72008 |
| 134 | T4A54A / WX-KB4K / BS-5652 |
| 136 | Sachen 3011 |
| 137 | Sachen 8259D |
| 138 | Sachen 8259B |
| 139 | Sachen 8259C |
| 140 | Jaleco JF-11/JF-14 |
| 141 | Sachen 8259A |
| 142 | Kaiser KS7032 |
| 143 | Sachen TCA-01 |
| 144 | AGCI 50282 |
| 145 | Sachen 72007 |
| 146 | Sachen 3015/SA-016 (NINA-03 alias) |
| 147 | Sachen 3018 |
| 148 | Sachen SA-008-A/Tengen 800008 |
| 149 | Sachen SA-0036 |
| 150 | Sachen SA-015/SA-630 (74LS374N) |
| 151 | VRC1 (VS System legacy alias) |
| 152 | Bandai discrete (single-screen) |
| 153 | Bandai LZ93D50 + SRAM |
| 154 | Namcot 3453 |
| 155 | `.0` MMC1A; `.5` MMC1A (SEROM/SHROM/SH1ROM); `.6` MMC1A (2ME); `.7` MMC1A (KS-7058) |
| 156 | Daou DIS23C01 |
| 157 | Bandai Datach |
| 158 | Tengen RAMBO-1 (CHR-controlled CIRAM) |
| 159 | Bandai LZ93D50 + X24C01 |
| 162 | Waixing FS304 |
| 163 | Nanjing FC-001 |
| 164 | Dongda PEC-9588 / Yancheng cy2000-3 |
| 165 | MMC3 with latched CHR |
| 166 | Subor Learning Machine (legacy dump) |
| 167 | Subor Learning Machine IV |
| 168 | Racermate Challenge II |
| 170 | Shiko Game Syu |
| 172 | Super Mega P-4070 (JV001) |
| 173 | Idea-Tek ET-xx (05-00002-010) |
| 174 | NTDEC 5-in-1 |
| 175 | Kaiser KS-122 |
| 176 | `.0` 8025 (LP-8002KB / SFC-12B); `.1` 8025 (FK23C / FK23CA); `.2` 8025 (Waixing FS005 / FS006); `.3` 8025 (JX9003B); `.4` 8025 (GameStar Smart Genius Deluxe); `.5` 8025 (HST-162) |
| 177 | `.0` Hengge Dianzi; `.1` Nikita PC Vivaz |
| 178 | `.0` Waixing FS305 / Nanjing NJ0430; `.1` Waixing FS305 (infrared); `.2` Waixing FS305 (LPC speech); `.3` Waixing FS305 (solder pads) |
| 180 | Nichibutsu UNROM |
| 182 | YH-001 |
| 183 | Shui Guan Pipe |
| 184 | Sunsoft-1 |
| 185 | `.0` CNROM (unknown CHR chip select); `.4` CNROM (CHR chip select 0); `.5` CNROM (CHR chip select 1); `.6` CNROM (CHR chip select 2); `.7` CNROM (CHR chip select 3) |
| 186 | Fukutake StudyBox BIOS |
| 187 | Kasheng A98402 |
| 188 | Karaoke Studio |
| 189 | TXC 01-22017-000 / Thunder Warrior |
| 190 | Zemina Magic Kid GooGoo |
| 191 | `.0` Xianfeng Cartoon mixed CHR; `.1` Xianfeng Cartoon mixed CHR multicart |
| 192 | Waixing FS308 |
| 193 | NTDEC TC-112 |
| 194 | Waixing FS30x |
| 195 | Waixing FS303 |
| 196 | `.0` MRCM (legacy); `.1` MRCM (A1); `.2` MRCM (A2); `.3` MRCM (NROM) |
| 197 | `.0` Kasheng MMC3 (CHR PA11 low); `.1` Kasheng MMC3 (CHR PA11 high); `.2` Kasheng MMC3 (CHR PA11 tied to PPU A11); `.3` Kasheng 2B20 |
| 198 | Xiangfeng Cartoon TNROM-640 |
| 199 | Waixing FS309 |
| 200 | `.0` NROM-128 multicart (A3 mirroring); `.1` NROM-128 multicart (A2 mirroring) |
| 201 | NROM-256 address-latch multicart |
| 202 | 150-in-1 address latch |
| 203 | 35-in-1 data latch |
| 204 | 64-in-1 address-latch multicart |
| 205 | JC-016-2 |
| 206 | `.0` Namco 108 / DxROM; `.1` Namco 118 (unbanked PRG) |
| 207 | Taito X1-005 (CHR-controlled CIRAM) |
| 208 | `.0` Gouder SL-37017; `.1` Gouder Street Fighter IV (32 KiB MMC3) |
| 209 | J.Y. Company ASIC |
| 210 | `.0` Namco 175/340; `.1` Namco 175; `.2` Namco 340 |
| 211 | J.Y. Company ASIC (extended nametables) |
| 212 | Super HiK 300-in-1 |
| 214 | Super Gun 20-in-1 |
| 215 | `.0` UNL-8237; `.1` UNL-8237A |
| 216 | RCM GS-2015 / Bonza |
| 217 | 500-in-1/2000-in-1 address-latch multicart |
| 218 | Magic Floor |
| 219 | Kasheng A9461 |
| 221 | `.0` NTDEC N625092; `.1` NTDEC N625092 (variant) |
| 222 | CTC-31 / Super Bros. 8 |
| 224 | Jncota KT-008 |
| 225 | ET-4310/K-1010 |
| 226 | 42/63/76-in-1 multicart |
| 227 | `.0` 810449-C-A1 / FW-01; `.1` 810449-C-A1 with solder pads; `.2` 810449-C-A1 with fixed outer bank |
| 228 | Active Enterprises Action 52 / Cheetahmen II |
| 229 | BMC 31-in-1 |
| 230 | CTC-43A Contra multicart |
| 231 | 20-in-1 address-latch multicart |
| 232 | `.0` Camerica BF9096 (Quattro); `.1` Aladdin Deck Enhancer (Quattro) |
| 233 | 42-in-1 Reset Switch |
| 234 | AVE Maxi 15 |
| 235 | `.0` Golden Game; `.1` Golden Game (fixed upper bank); `.2` Golden Game / Contra 4-in-1 |
| 236 | Realtec 8031/8155/8099/8106 |
| 237 | Teletubbies 420-in-1 |
| 238 | Sakano MMC3 |
| 240 | C&E Jing Ke Xin Zhuan / Sheng Huo Lie Zhuan |
| 241 | `.0` BxROM with WRAM; `.1` BxROM with CHR-RAM pattern latch |
| 242 | Waixing Latch / UNL-43272 / ET-113 |
| 243 | Sachen SA-020A (74LS374N) |
| 244 | C&E Decathlon |
| 245 | Waixing F003 |
| 246 | C&E G0151-1 |
| 250 | Nitra L4015 |
| 252 | Waixing VRC4 (Sangokushi) |
| 253 | Waixing VRC4 (Dragon Ball Z) |
| 254 | Pikachu Y2K MMC3 |
| 255 | 110-in-1 multicart |
| 256 | `.0` OneBus; `.1` OneBus Waixing VT03; `.2` OneBus Power Joy Supermax; `.3` OneBus Zechess/Hummer Team; `.4` OneBus Qishenglong; `.5` OneBus Waixing VT02; `.11` OneBus Vibes; `.12` OneBus Cheertone; `.13` OneBus Taikee; `.14` OneBus Karaoto; `.15` OneBus Jungletac |
| 257 | `.0` Dongda PEC-586 (auto); `.1` Dongda PEC-586 (Russian); `.2` Dongda PEC-586 (Chinese) |
| 258 | UNL-158B |
| 259 | BMC-F-15 |
| 260 | BMC-HPxx |
| 261 | 810544-C-A1 / NTDEC 2746 |
| 262 | Sachen Street Heroes (SHERO) |
| 263 | UNL-KOF97 |
| 264 | Yoko NC-14 |
| 265 | T-262 |
| 266 | UNL-CITYFIGHT |
| 267 | JY-119 |
| 268 | `.0` Coolboy AA6023; `.1` Mindkids AA6023; `.2` Coolboy AA6023B; `.3` Mindkids AA6023B; `.4` KP-6022 / LD622D ($6000); `.5` KP-6022 / LD622D ($5000); `.6` J-852C ($6000); `.7` J-852C ($5000); `.8` SMD72A_V5S_V01 ($6000); `.9` SMD72A_V5S_V01 ($5000); `.10` SMD172C-L1 ($6000); `.11` SMD172C-L1 ($5000) |
| 269 | Games Xplosion / 15000-in-1 / 18000-in-1 |
| 270 | `.0` OneBus UIO multicart; `.1` Game Prince RS-16; `.2` Family Pocket 638-in-1; `.3` Bittboy 300-in-1 |
| 271 | TXC 22026 (MGC-026) |
| 272 | Akumajo Special: Boku Dracula-kun bootleg |
| 273 | Gremlins 2 bootleg |
| 274 | RCM Cartridge Story |
| 277 | BMC-09-078 / BMC-DS-201 |
| 280 | `.0` K-3017; `.1` 235-in-1 |
| 281 | J.Y. Company multicart (281) |
| 282 | J.Y. Company multicart (282) |
| 283 | Block Family GS-2004/GS-2013 |
| 284 | UNL-DRIPGAME |
| 285 | `.0` A65AS; `.1` JY-066 |
| 286 | Benshieng BMC-BS-5 |
| 287 | BMC-411120-C / BMC-K-3088 |
| 288 | GKCX1 |
| 289 | BMC-60311C |
| 290 | Asder NTD-03 / 20-in-1 |
| 291 | Kasheng 2-in-1 |
| 292 | BMW8544 (Dragon Fighter) |
| 293 | NewStar 12-in-1/76-in-1 |
| 294 | 63-1601 |
| 295 | J.Y. Company multicart (295) |
| 296 | VT32 multicart |
| 297 | TXC 01-22110-000 (MGC-002) |
| 298 | NTDEC TF1201 (unlicensed Lethal Weapon) |
| 299 | TXC 11160 (MGC-023) |
| 300 | Golden 190-in-1 |
| 301 | GG1 / BMC-8157 |
| 302 | Kaiser KS7057 |
| 303 | Kaiser KS7017 |
| 304 | Whirlwind Manu 09-034A |
| 305 | Kaiser KS7031 |
| 306 | Kaiser KS7016 |
| 307 | Kaiser KS7037 |
| 308 | UNL-TH2131-1 |
| 309 | Whirlwind Manu LH51 |
| 310 | K-1053 |
| 312 | Kaiser KS7013B |
| 313 | `.0` Reset-TxROM (128 KiB PRG / 128 KiB CHR); `.1` Reset-TxROM (256 KiB PRG / 128 KiB CHR); `.2` Reset-TxROM (128 KiB PRG / 256 KiB CHR); `.3` Reset-TxROM (256 KiB PRG / 256 KiB CHR); `.4` Reset-TxROM (mixed PRG sizes) |
| 314 | PB011003-3x1 |
| 315 | BMC-830134C |
| 319 | HP-898F / KD-7/9-E |
| 320 | 830425C-4391T |
| 321 | BMC-820310-C |
| 322 | BMC-K-3033 (35-in-1) |
| 323 | Farid SLROM 8-in-1 |
| 324 | Farid UNROM 8-in-1 |
| 325 | UNL-MALISB (Super Mali Splash Bomb) |
| 326 | Gryzor bootleg |
| 327 | BMC-10-24-C-A1 (6-in-1) |
| 328 | RT-01 |
| 329 | Keyboard Transformer |
| 330 | Sangokushi II bootleg |
| 331 | NS03 |
| 332 | BMC-WS |
| 333 | BMC-NEWSTAR-GRM070-8IN1 |
| 334 | 5/20-in-1 1993 Copyright |
| 335 | CTC-09 |
| 336 | `.0` BMC-K-3046; `.1` BMC-K-3046 (M1K30); `.2` BMC-K-3046 (YH-218) |
| 337 | BMC-CTC-12IN1 |
| 338 | BMC-SA005-A |
| 339 | `.0` BMC-K-3006; `.1` K-3006 (unmarked PCB); `.2` Realtec 8058; `.3` K-3091 / GN-16; `.4` GR-002-31 |
| 340 | BMC-K-3036 |
| 341 | BMC-TJ-03 |
| 342 | COOLGIRL |
| 343 | `.0` I030 (NROM/UNROM); `.1` I030 (UNROM) |
| 344 | BMC-GN-26 |
| 345 | BMC-L6IN1 |
| 346 | Kaiser KS7012 |
| 347 | Kaiser KS7030 |
| 348 | BMC-830118C |
| 349 | BMC-G-146 |
| 350 | BMC-891227 |
| 351 | Techline XB |
| 352 | Reset-based NROM-256 |
| 353 | 81-03-05-C (92 Super Mario Family) |
| 354 | `.0` FAM250 / 810139C; `.1` 810331C / SCHI-24 |
| 355 | 3D-BLOCK |
| 356 | JY-208 |
| 357 | Bit Corp 4-in-1 (4602) |
| 358 | J.Y. Company multicart (358) |
| 359 | BMC-SB-5013 |
| 360 | Bit Corp 31-in-1 (3150) |
| 361 | YY841101C |
| 362 | J.Y. 830506C |
| 364 | JY830832C |
| 366 | GN-45 |
| 367 | Address-latched 7-in-1 |
| 368 | Yung-08 |
| 369 | BMC-N49C-300 |
| 370 | F600 |
| 371 | Dongda PEC-586 (Spanish) |
| 372 | SFC-12 |
| 373 | SFC-13 |
| 374 | Reset-based SLROM multicart |
| 375 | 2 MiB address/data-latch multicart |
| 376 | YY841155C |
| 377 | JY-111 / EL860947C |
| 378 | 8-in-1 AxROM/UNROM multicart |
| 379 | 35BH-1 |
| 380 | `.0` 970630C; `.1` KN-35A |
| 381 | KN-42 |
| 382 | 830928C |
| 383 | YY840708C |
| 384 | L1A16 |
| 385 | NTDEC 2779 |
| 386 | YY860729C |
| 387 | YY850735C / YY850817C |
| 388 | YY841145C / YY850835C |
| 389 | Caltron 9-in-1 |
| 390 | Realtec 8031 (alias) |
| 391 | BS-110 |
| 392 | 00202650 |
| 393 | 820720C |
| 394 | `.0` Realtec HSK007 (shared A18); `.1` Realtec HSK007 (separate A18) |
| 395 | Realtec 8210 |
| 396 | `.0` YY850437C / GN-51; `.1` YY850437C; `.2` Realtec GN-51; `.3` Realtec 8030 |
| 397 | J.Y. Company multicart (397) |
| 398 | YY840820C |
| 399 | BATMAP-000 |
| 400 | retroUSB 8-BIT XMAS 2017 |
| 401 | KC885 |
| 402 | J-2282 |
| 403 | Sachen 89433 |
| 404 | JY012005 |
| 406 | `.0` Haradius Zero (AXR); `.1` Haradius Zero (INL) |
| 407 | `.15` Win, Lose or Draw |
| 408 | Konami Arcade Advanced |
| 409 | retroUSB DPCMcart |
| 410 | JY-302 |
| 411 | A88S-1 |
| 412 | Henggedianzi MMC3 + NROM |
| 413 | BATMAP-SRR-X |
| 414 | 9999999-in-1 |
| 415 | 0353 |
| 416 | N-32 4-in-1 |
| 417 | `.0` Fine Studio Batman; `.1` Fine Studio RoboCop |
| 418 | Highway Star LH42 |
| 419 | `.0` Taikee TK-8007; `.1` Taikee TK-8007 Waixing VT03; `.2` Taikee TK-8007 Power Joy Supermax; `.3` Taikee TK-8007 Zechess/Hummer Team; `.4` Taikee TK-8007 Qishenglong; `.5` Taikee TK-8007 Waixing VT02; `.11` Taikee TK-8007 Vibes; `.12` Taikee TK-8007 Cheertone; `.13` Taikee TK-8007 Taikee; `.14` Taikee TK-8007 Karaoto; `.15` Taikee TK-8007 Jungletac |
| 420 | Kasheng A971210 |
| 421 | SC871115C |
| 422 | `.0` ING003C; `.1` ING003C (PRG A21 chip select); `.2` ING003C ($6001 chip select) |
| 425 | `.0` Cube Tech VT369; `.13` Cube Tech VT369 (encrypted opcodes) |
| 426 | VT369 serial ROM |
| 428 | KB-46/FL-14A |
| 429 | `.0` Milowork FCFC1; `.1` Milowork FCFC1 DIY; `.2` 810831 PCB |
| 430 | 831031C / T-308 |
| 432 | `.0` Realtec 8043/8086/8090/GN-30C; `.1` Realtec 8023; `.2` Realtec 8085; `.3` Realtec 8145; `.4` Realtec 940702 |
| 433 | Realtec NC-20MB |
| 434 | S-009 |
| 435 | F-1002 |
| 436 | ZLX-08 |
| 437 | NTDEC TH2348 |
| 438 | K-3071 |
| 439 | YS2309 |
| 440 | Dongda Sonic REC-9388 |
| 441 | 841026C / 850335C |
| 442 | Golden Key |
| 443 | NC3000M |
| 444 | `.0` NC7000M (pads 0); `.1` NC7000M (pads 1); `.2` NC7000M (pads 2); `.3` NC7000M (pads 3); `.4` NC8000M (pads 0); `.5` NC8000M (pads 1); `.6` NC8000M (pads 2); `.7` NC8000M (pads 3) |
| 445 | DG574B |
| 446 | `.0` Mindkids SMD172B FPGA (SKROM); `.1` Mindkids SMD172B FPGA; `.2` Mindkids SMD172B FPGA (inverted mask); `.3` Mindkids SMD172B FPGA (H3001) |
| 447 | KL-06 |
| 448 | 830768C |
| 449 | Super Games King |
| 450 | YY841157C |
| 451 | Haratyler HG/MP |
| 452 | `.0` RCM DS-9-27; `.1` RCM DS-9-16 |
| 453 | Realtec 8042 |
| 454 | 110-in-1 |
| 455 | NTDEC N625836 |
| 456 | Realtec K6C3001A |
| 457 | 810431C |
| 458 | `.0` K-3102; `.1` GN-23 |
| 459 | Kasheng VQ-168 |
| 460 | FC-29-40 / K-3101 |
| 461 | CM-9309 6-in-1 |
| 462 | BMC-971107-00G |
| 463 | YH810X1 |
| 467 | 47-2 |
| 468 | `.0` BlazePro (Nintendo); `.1` BlazePro (MMC3); `.2` BlazePro (VRC2/VRC4); `.3` BlazePro (VRC6); `.4` BlazePro (VRC1/VRC3/VRC7); `.5` BlazePro (FME-7) |
| 470 | INX_007T_V01 |
| 471 | Impact Soft IM1 |
| 472 | Hengge FK-206 JG |
| 473 | KJ01A-18 |
| 476 | Croaky Karaoke |
| 479 | `.0` CoolX-Lite; `.1` CoolX-Lite; `.2` CoolX-Lite; `.3` CoolX-Lite |
| 481 | Subor 045N |
| 487 | `.0` AVE NINA-08; `.1` AVE NINA-08 prototype |
| 493 | AVE Maxivision prototype |
| 495 | N-46 |
| 497 | Subor LOGO |
| 512 | Sachen Zhongguo Daheng |
| 513 | Sachen SA-9602B |
| 514 | Subor Karaoke |
| 515 | Family Noraebang |
| 516 | Brilliant Com Cocoma Pack |
| 517 | Kkachi-wa Nolae Chingu |
| 518 | Subor V / Dance 2000 |
| 519 | UNL-EH8813A |
| 520 | Datach 2-in-1 |
| 521 | DREAMTECH01 |
| 522 | Whirlwind Manu LH10 |
| 523 | Jncota KT-xxx |
| 524 | BTL-900218 |
| 525 | Kaiser KS7021A |
| 526 | UNL-BJ-56 |
| 527 | UNL-AX-40G |
| 528 | UNL-831128C |
| 529 | YY0807/J-2148/T-230 |
| 530 | UNL-AX5705 |
| 532 | CHINA_ER_SAN2 |
| 533 | Sachen 3014 |
| 534 | `.0` ING-022; `.1` ING-022 (PRG A21 chip select); `.2` ING-022 ($6001 chip select) |
| 535 | Whirlwind Manu LH53 |
| 536 | Waixing FS303 (former Columbus assignment) |
| 537 | Waixing FS303 (former Captain Tsubasa II assignment) |
| 538 | 60-1064-16L |
| 539 | Kid Icarus FDS conversion |
| 540 | UNL-82112C |
| 541 | LittleCom 160-in-1 |
| 542 | Mao Zedong's Birthday VRC4 |
| 543 | CH-501 5-in-1 |
| 544 | Waixing FS306 |
| 545 | ST-80 |
| 546 | 10-in-1 Tenchi wo Kurau |
| 548 | Co Tung CTC-15 |
| 549 | Kaiser KS7016B |
| 550 | JY820845C |
| 551 | Jncota KT (CHR-ROM) |
| 552 | Taito X1-017 |
| 553 | Sachen 3013 |
| 554 | Kaiser KS7010 |
| 556 | JY-215 / 3600049 |
| 557 | NTDEC 2718 |
| 558 | Yancheng YC-03-09 / Waixing 558 |
| 595 | NES-4MROM-512 |
