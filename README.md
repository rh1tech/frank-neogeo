<a href="https://frank2350.com/"><img src="https://raw.githubusercontent.com/rh1tech/frank/master/.github/frank-banner.svg" alt="FRANK: small boards that run old computers and consoles. frank2350.com, rh1.tech, by Mikhail Matveev" width="100%"></a>

<p align="center"><a href="https://frank2350.com/"><b>frank2350.com</b></a> · <a href="https://frank2350.com/firmware">All firmware</a> · <a href="https://rh1.tech/">rh1.tech</a></p>

# frank-neogeo

The SNK Neo Geo (MVS / AES) for the RP2350: Geolith's machine, with its 68000,
Z80 and YM2610, made fast enough for 60 frames a second on both cores, the
picture identical to Geolith's frame for frame. HDMI (HSTX, or PIO on the
boards whose HDMI pins HSTX cannot reach), sound over HDMI or the board's DAC,
USB keyboards and pads, NES/SNES pads, PS/2, the games as `.neo` files on an
SD card. The boards (frank-sdk board files, 504 MHz):

| Board | Image | Video | Sound | USB | Tested |
|---|---|---|---|---|---|
| FRANK M2 (Murmulator 2.0) | `m2_frank-neogeo_A_BB.uf2` | HDMI (HSTX) | HDMI, TDA1387 I2S DAC, PWM | native port | yes |
| FRANK M2, PIO HDMI | `m2_frank-neogeo-pio_A_BB.uf2` | HDMI (PIO) | the same | native port | yes |
| FRANK PGA rev B | `pb_frank-neogeo_A_BB.uf2` | HDMI (HSTX) | HDMI, I2S DAC | native port | built, not run |
| Waveshare RP2350-PiZero | `z0_frank-neogeo_A_BB.uf2` | HDMI (PIO) | HDMI, a PCM5102A I2S module, or a PCM5122 HAT | both ports (native and PIO-USB) | yes |
| Murmulator 1 pinout, Pico 2 | `m1_frank-neogeo_A_BB.uf2` | HDMI (PIO) | HDMI, TDA1387 I2S DAC, PWM | native port | built, not run |
| Olimex PICO-PC, Pico 2 | `op_frank-neogeo_A_BB.uf2` | HDMI (HSTX) | HDMI, PWM | native port | built, not run |
| FRANK Nano | `fn_frank-neogeo_A_BB.uf2` | HDMI (HSTX) | HDMI | PIO-USB | built, not run |
| FRANK Z0 | `fz_frank-neogeo_A_BB.uf2` | HDMI (HSTX) | HDMI, TLV320 codec, or a PCM5122 HAT | PIO-USB | built, not run |
| FRANK Next rev A (the master) | `na_frank-neogeo_A_BB.uf2` | HDMI (HSTX) | HDMI, TLV320 codec | native port (its hub) | built, not run |
| FRANK Next rev B (the master) | `nb_frank-neogeo_A_BB.uf2` | HDMI (HSTX) | HDMI, TLV320 codec | native port (its hub) | built, not run |
| Olimex RP2350pc | `ol_frank-neogeo_A_BB.uf2` | HDMI (HSTX) | HDMI, ES8311 codec | native port (its hub) | built, not run |
| Adafruit Fruit Jam | `af_frank-neogeo_A_BB.uf2` | HDMI (HSTX) | HDMI, TLV320 codec | PIO-USB | built, not run |
| Pimoroni Pico DV Demo Base, Pico Plus 2 | `dv_frank-neogeo_A_BB.uf2` | HDMI (PIO) | HDMI, PCM5100A I2S DAC, PWM | native port | built, not run |

On the PiZero both USB sockets are hosts, so it has no PS/2 (PIO-USB takes
its PIO) and no console in its image. The RAM that second host takes
comes from the bytes the menus lend the PIO HDMI driver while a game runs.

The games that fit depend on the board's flash (its chip's own size, probed
at start: a Pico 2 has 4 MB, other modules 16 MB): with little of it a big
game runs with nothing in flash, all but its sprites in PSRAM and the sprites
read from the card, so a game whose program and samples need more than about
5.5 MB of PSRAM does not run there (Metal Slug and the bigger ones). On the
HSTX boards with PIO-USB (FN, FZ, AF) the sprite cache's tables may go to
the PSRAM, a little slower, as the second USB host takes the SRAM.

![Welcome screen](screenshots/welcome.png)
![The browser](screenshots/browser.png)
![Metal Slug](screenshots/mslug.png)
![Andro Dunos](screenshots/androdun.png)
![NAM-1975](screenshots/nam1975.png)
![The in-game menu](screenshots/ingame.png)
![Settings](screenshots/settings.png)
![Controls](screenshots/controls.png)
![A game into flash](screenshots/flashing.png)

The game pictures are the exact frames (the frame buffer, taken over the
console with `shot`, shown 2x); the menus are from an HDMI capture card, whose
colours are close, not exact. All from the PiZero.

| | |
|---|---|
| CPU | RP2350B at 504 MHz (1.65 V), both cores |
| Memory | 520 KB SRAM, 8 MB PSRAM, 16 MB flash; PSRAM and flash at 126 MHz by default (Settings > System, up to the board file's tuned speeds: the M2's PSRAM 168) |
| Video | the Neo Geo's 320x224 (its 304 visible columns) doubled to 640x480@60. HSTX: every colour exact (RGB555). PIO: 320x240 rows on a palette a frame, exact while a picture and the one before have no more than 254 colours between them (all the test games but The King of Fighters '98's busiest frames) |
| Sound | the YM2610 (FM, SSG, ADPCM-A and -B) at 55.5 kHz, resampled to 44.1 kHz: over HDMI, the I2S DAC or PWM |
| Input | USB keyboards and pads, NES/SNES pads, PS/2 keyboard (not on the PiZero) |
| Games | `.neo` files in `/neogeo/` on a FAT32/exFAT SD card, the BIOS in `/neogeo/bios/` |

Every emulated frame is run, one per display frame, so the sound always plays
at its rate; a frame that comes late is emulated but not drawn (at most three
in a row). Measured over 30 s windows of each game's attract mode (60 fps in
all; the share of frames drawn):

| Game | Size | Kept | M2 (HSTX) | PiZero (PIO) |
|---|---|---|---|---|
| Andro Dunos | 4 MB | PSRAM | 100% | |
| NAM-1975 | 6 MB | PSRAM | 99% | |
| Puzzle Bobble | 9 MB | sprites in flash | 100% | 100% |
| Super Sidekicks | 9 MB | sprites in flash | 97% | |
| Art of Fighting | 13 MB | sprites in flash | 97% | |
| Metal Slug | 26 MB | paged | 91% | |
| Metal Slug 2 | 43 MB | paged | 73% | 81% |
| Blazing Star | 43 MB | paged | 94% | 62% |
| Metal Slug X | 63 MB | paged | 56% | 63% |

The board's frames are checked against the host build's, and the host build's
against Geolith's: the ten test games give the same pictures, frame for frame,
and the same sound.

## Installing

1. **The BIOS:** `/neogeo/bios/neogeo.zip`, MAME's, with UniBIOS 4.0
   (`uni-bios_4_0.rom`) in it; or `/neogeo/bios/neogeo_min.zip` with only the
   four files the emulator reads (`uni-bios_4_0.rom`, `000-lo.lo`,
   `sfix.sfix`, `sm1.sm1`), which loads faster. The machine runs as an MVS
   (an arcade board): coins, then Start.
2. **The games:** `.neo` files (TerraOnion's NeoBuilder format, as Geolith
   and the NeoSD take) in `/neogeo/`, any file name. A MAME set becomes one
   with `tools/mame2neo` (the sets whose files need no decryption: not the
   CMC-encrypted later ones, The King of Fighters '99 and up, Metal Slug 3
   and up) or TerraOnion's NeoBuilder:
   ```
   cc -O2 -Itools -Isrc/ng -Isrc/ng_host -Ithird_party/miniz -DMINIZ_NO_ZLIB_COMPATIBLE_NAMES \
      tools/mame2neo.c src/ng_host/ngmame.c src/ng_host/ngo.c third_party/miniz/miniz.c -o mame2neo
   ./mame2neo mslug.zip "Metal Slug (mslug).neo"
   ```
3. **Box art** (optional): `/neogeo/metadata.bin`, made of libretro's Neo Geo
   thumbnails; a game is found by the title in its `.neo` header:
   ```
   git clone --depth 1 https://github.com/libretro-thumbnails/SNK_-_Neo_Geo
   tools/mkmeta.py SNK_-_Neo_Geo/Named_Boxarts metadata.bin            # every cover (257, 7 MB)
   tools/mkmeta.py SNK_-_Neo_Geo/Named_Boxarts metadata.bin /path/neo  # only these games'
   ```
4. **Flash** your board's `<board>_frank-neogeo_A_BB.uf2`: hold BOOTSEL, plug
   in, copy the UF2 to the drive.

A game that fits in the PSRAM is read into it. A bigger one is copied into the
flash once, the first time it is started (a progress bar shows it, up to a few
minutes for 15 MB; the board then starts again into the game): its sprites,
or for the biggest its samples, its program and as many sprites as fit, the
rest of its sprites then read from the card as they are needed, through a
cache in the PSRAM. The flash holds one game at a time: starting the same game
again takes no copy.

`/neogeo/settings.ini` holds the settings, `/neogeo/saves/` the save states
(four a game, each with its picture).

**Keys.** The keyboard: the arrows, Z X C V for A B C D, Enter Start, Tab
Select, 5 a coin. A USB pad: A on its left button, B the bottom, C the top, D
the right; Select a coin, L1 Select. An NES pad: B is A, A is B (a SNES pad's
Y and X are C and D), Select a coin. All of them changeable in **Controls**,
each input given to player 1 or 2.

**The menu:** F12 on a keyboard, Select + Start or Home on a pad. In a game:
resume, save state, load state, reset, settings, quit to the browser.

**Settings:**
- Picture: frame skip (Auto: a late frame not drawn; Off: every frame drawn,
  the game slower where it must), the CRT look (scanlines or a grille: HSTX
  only).
- Sound: the output (Board: the board's own DAC; HDMI; I2S; PWM; a PCM5122
  HAT; off), the volume; each of the YM2610's voices on or off.
- Controls: whose player each input is, the button mapping.
- System: the PSRAM and flash clocks, the welcome screen, every setting back
  to its default.

The picture starts as plain DVI, which every monitor shows, and becomes HDMI
(with its sound) when the sound is set to HDMI. The FRANK Nano has no sound
but HDMI's, so there the picture is HDMI from the start. The memory clocks take effect
from the next start: the board starts at a safe 66 MHz and moves to them once
the settings are read; a start that does not get through with them (a hang,
or the PSRAM failing a test) comes back at 126 / 126. **Del held at power-on**
gives plain DVI, the sound on the board's output and the clocks at 126 / 126,
saved (on the Nano: DVI and no sound for that start, HDMI again from the next).

## Building

Needs the Pico SDK 2.2.0 (`~/pico/pico-sdk` or `PICO_SDK_PATH`), the Arm GNU
toolchain 14, CMake, Ninja and Python 3.

```
./build.sh M2            # dev build: the USB CDC console on the native USB
./build.sh M2 -uart      # the console on the UART, the native USB a host (the release)
./build.sh M2 -pio       # PIO HDMI on the M2's pins
./build.sh Z0            # the PiZero: both USB ports hosts, no console
./build.sh Z0 -usb       # the PiZero's console build: the console on the native port
./build.sh FN            # any board: M2 PB Z0 M1 OP FN FZ NA NB OL AF DV
./release.sh [A.BB]      # the release UF2s in release/
```

Build directories are `build-<board>[-pio][-uart|-usb]`. The board code is
[frank-sdk (MURR)](https://github.com/rh1tech/murr), the `frank-sdk`
submodule; `FRANK_SDK=<dir>` builds against another checkout.

## How it works

- **The machine** is Geolith's (`src/geo`): its memory map, its LSPC (the
  video chip) with its line timing, its 68000 (Musashi) and YM2610
  (ymfm), its RTC, memory card and save states. Changed for speed, not for
  what it does: the run goes from one event to the next (a line's timer, the
  IRQ2 timer, the watchdog, the frame's end) instead of a line at a time; the
  Z80 is z80-core, in assembly (`-DNEO_Z80=GEO`: Geolith's own), and catches up only when the 68000 talks to it, and an idle Z80 loop is
  skipped exactly; Musashi has its tables in flash, its hottest handlers in
  SRAM and a dispatch cache there (`tools/gen_geo68k.py`).
- **The picture.** Sprites are drawn by our own renderer, line by line under
  Geolith's timing: lists of the sprites per band of lines, rebuilt only where
  they change, the sprite rows fetched and the lines put together on core 1,
  a line whose inputs did not change not drawn again. Each picture is drawn a
  frame ahead, row by row just behind the display's beam, into a frame buffer
  in SRAM that the display reads (HSTX: as RGB555 lines; PIO: as palette rows,
  the palette staged before the vertical blank, see `src/neo_video.c`).
- **The sound.** The YM2610 is split: core 0 runs the chip's registers and
  timers (what the game reads back) and logs every write; core 1 replays the
  writes into a second copy and makes the samples.
- **Memory.** The machine's biggest blocks (the picture, the 68000's RAM, the
  LSPC's state) share one 300 KB block of SRAM with the menus' 640x480 screen
  (`src/neo_arena.S`); around the in-game menu they are put aside in the PSRAM.
  The games' sprites are packed for the renderer as they are copied into
  flash or PSRAM.
- **The menus** (welcome screen, browser, settings, in-game menu, controls)
  are frank-genesis's (`src/ui`, `src/app`), restyled for the Neo Geo.

## Development and testing

The dev build has a console on the native USB (CDC): `./flash.sh M2` reboots
the board into BOOTSEL with `~BOOT~` and flashes it with picotool, nobody at
the board. A firmware that hangs or crashes three boots in a row goes to
BOOTSEL by itself. Console commands (`~C NAME ARGS~`, `~C help~` lists them):

| | |
|---|---|
| `run NAME` | start `/neogeo/NAME.neo` |
| `stat` | frame rate, frames drawn and not, the sound, the sprite cache, core 1's idle time |
| `shot` | the next drawn frame to `/neogeo/shot.raw` (304x224 BGR555) |
| `k NAME...` | pad presses (`up down left right a b c d start select coin`, `a+b`, `a:2000`) |
| `clocks [P F]` | the memory clocks, or new ones and a restart |
| `fskip 0\|1\|2`, `crt N` | frame skip off / on / nothing drawn; the CRT look |
| `pio` | the PIO picture's colours: in use, missed, staging time |
| `prof US`, `prof1 US` | sample core 0's / core 1's PC |

On the host:
- `tools/nc_host_build.sh`, `tools/nc_host.c`: the same core, headless; it
  writes frames as PPM (and `NC_WAV` the sound) and has switches for the
  board's memory layouts (`NC_PAGED`, `NC_PFLASH`) and for save states
  (`NC_SAVE`, `NC_LOAD`).
- `tools/lr_ref.c`: Geolith itself, as a libretro core, run headless: the
  reference.
- `tools/ref_check.sh FRAMES STEP game...`: each game's frames against
  Geolith's (0 frames differ in all ten test games).
- `tools/mkmeta.py`, `tools/mame2neo.c`: the box art; MAME sets as `.neo`.

## Credits

The Neo Geo
- **SNK**: the Neo Geo (1990)

The emulation
- **Rupert Carmichael**: Geolith (of the jgemu project), the machine: the LSPC and its timing, the memory map, the `.neo`
  loader, the mixer, RTC, memory card and save states, and its ports of the
  chips below
- **Karl Stenerud**: [Musashi](https://github.com/kstenerud/Musashi), the 68000
- **Nicolas Allemand** (with Rupert Carmichael and rofl0r): Geolith's Z80, now a build option
- [z80-core](https://github.com/rh1tech/z80-core): the Z80, in assembly
- **Aaron Giles**: [ymfm](https://github.com/aaronsgiles/ymfm), the YM2610
- **Richard Geldreich** and contributors: [miniz](https://github.com/richgel999/miniz);
  **Jean-Marc Valin and Thorvald Natvig**: the Speex resampler
- **pico-neogeo** (Frank Hoedemakers and contributors): the MAME set loader
  kept in `src/ng_host` (for `tools/mame2neo`) and the first core, still
  buildable as `NEO_CORE=pico`

The board
- **Raspberry Pi Ltd**: the [Pico SDK](https://github.com/raspberrypi/pico-sdk)
- [frank-sdk (MURR)](https://github.com/rh1tech/murr): the board code (clocks,
  PSRAM, flash, the console, recovery, HDMI over HSTX and PIO with its sound,
  I2S and PWM, the SD card, USB, PIO-USB, PS/2 and NES pad input); its own
  credits are in its README and `docs/provenance.md`
- **libretro-thumbnails**: the box art (data, not in the firmware)

RP2350 port
- **Mikhail Matveev** ([rh1.tech](https://rh1.tech), xtreme@rh1.tech): the
  port, the renderer and the speed work, the menus (from
  [frank-genesis](https://github.com/rh1tech/frank-genesis)).

## Licenses

- Our code is **GPL-3.0-or-later** (`LICENSE`).
- `src/geo` is Geolith's, **BSD-3-Clause** (`src/geo/LICENSE`), with Musashi
  (MIT), its Z80 (MIT) and ymfm (BSD-3-Clause) inside it; z80-core
  (`src/geo/z80_core`) is **GPL-3.0-or-later**.
- `third_party`: miniz (MIT), the Speex resampler (BSD-3-Clause).
- `frank-sdk` (the submodule) is MIT; its third-party code keeps its own
  licences, listed in its LICENSE.
- The Neo Geo's BIOS and the games are SNK's and others' and are not included.
