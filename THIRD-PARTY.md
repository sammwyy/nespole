# Third-Party Notices & References

- [TriCNES](https://github.com/100thCoin/TriCNES), by 100thCoin (MIT), is a behavioral
  reference for NTSC timing, including CPU bus behavior, PPU timing and APU interrupts.
- [AccuracyCoin](https://github.com/100thCoin/AccuracyCoin), by 100thCoin, is an
  external test ROM. Supply your own copy to the CLI; the ROM is not bundled.
- [wxWidgets](https://github.com/wxWidgets/wxWidgets) (wxWindows Library Licence) powers
  the multi-window desktop frontend in `desktop/ui/`.
- [miniaudio](https://github.com/mackron/miniaudio) (MIT-0 / Public Domain) drives
  cross-platform low-latency audio playback.
- [nlohmann/json](https://github.com/nlohmann/json) (MIT) handles desktop settings,
  per-ROM registry, and per-ROM cheat persistence.
- [stb_image](https://github.com/nothings/stb) (MIT / Public Domain) decodes PNG cover art.
- The SNES hardware backend in `core/snes/lakesnes/` is adapted from
  [LakeSnes](https://github.com/dinkc64/LakeSnes/tree/048a0d72568668f74e0cdf371dcd9e8efd614965)
  (MIT), by angelo_wf and contributors, including its 65816 disassembly tables
  used in `core/snes/disassembly.cpp`. See `core/snes/lakesnes/LICENSE.txt`.
- [ares](https://github.com/ares-emulator/ares) (ISC) is a behavioral reference
  for SNES arithmetic timing, 65816 addressing, and PPU memory access.
- [miniz](https://github.com/richgel999/miniz/tree/3.1.2) (MIT) reads BizHawk
  BK2 ZIP archives. Movie readers follow the
  [FCEUX FM2 specification](https://fceux.com/web/help/fm2.html) and the
  [BizHawk BK2 format documentation](https://tasvideos.org/Bizhawk/BK2Format).
- [Nuked-OPLL](https://github.com/nukeykt/Nuked-OPLL/tree/1269cf5a783b65583b50fa2464d08be75830aaa0)
  (GPL-2.0-or-later), by Nuke.YKT, supplies the die-shot-based Konami VRC7 FM core and instrument ROM.
- The uPD775x ADPCM step table in `mappers/nes/jaleco_speech.cpp` uses
  the values documented by [MAME's uPD775x device](https://github.com/mamedev/mame/blob/e352a302104d1bcc5755169da44131c854329971/src/devices/sound/upd7759.cpp)
  (BSD-3-Clause).

### MAME uPD775x device notice

Copyright Juergen Buchmueller, Mike Balfour, Howie Cohen, Olivier Galibert, and Aaron Giles.

Redistribution and use in source and binary forms, with or without
modification, are permitted provided that the following conditions are met:

1. Redistributions of source code must retain the above copyright notice, this
   list of conditions and the following disclaimer.
2. Redistributions in binary form must reproduce the above copyright notice,
   this list of conditions and the following disclaimer in the documentation
   and/or other materials provided with the distribution.
3. Neither the name of the copyright holder nor the names of its contributors
   may be used to endorse or promote products derived from this software
   without specific prior written permission.

THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS "AS IS"
AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE
IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE ARE
DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT HOLDER OR CONTRIBUTORS BE LIABLE
FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR CONSEQUENTIAL
DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR
SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER
CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY,
OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE
OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
