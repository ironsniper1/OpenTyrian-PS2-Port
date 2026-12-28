# OpenTyrian for PlayStation 2

A port of [OpenTyrian](https://github.com/opentyrian/opentyrian) to the
PlayStation 2, using the [PS2DEV](https://github.com/ps2dev/ps2dev) homebrew
toolchain. OpenTyrian is the open-source port of *Tyrian*, the 1995 DOS
vertical-scrolling shooter.

The game logic is upstream's. Video output, controller input, sound conversion,
storage and the music synthesizer have been rewritten or adapted for the
console's hardware.

| | |
|---|---|
| ![Title screen](doc/ps2/title.png) | ![Game menu](doc/ps2/menu.png) |
| ![Gameplay in Tyrian](doc/ps2/level1.png) | ![Gameplay in Torm](doc/ps2/level2.png) |

*Screenshots taken in PCSX2.*

**Contents:**
[Status](#status) ·
[Quick start](#quick-start) ·
[Controls](#controls) ·
[Video options](#video-options) ·
[Saved games](#saved-games) ·
[Building](#building) ·
[How it works](#how-it-works) ·
[Performance](#performance) ·
[Troubleshooting](#troubleshooting) ·
[Known limitations](#known-limitations) ·
[License](#license-and-credits)

## Status

The game is playable from the title screen through the levels. Everything below
was tested in the PCSX2 emulator. **This version has not been tested on a real
PlayStation 2 yet**; reports are welcome.

| Feature | State |
|---|---|
| Booting from a disc image (ISO) | Works in PCSX2 |
| Booting as an ELF with a `data` folder next to it | Works in PCSX2 (`host:`); USB not tested |
| Title screen, menus, weapon shop | Works |
| Levels (full game and arcade mode), built-in demo | Works; short sessions tested, not a full playthrough |
| D-pad, Cross, Circle, Start, Select | Works |
| Analog stick, shoulder buttons, second controller | Implemented, not tested |
| Interlaced, 240p and 480p output | Works on an NTSC console; PAL not tested |
| Music and sound effects | Running, and the mixer is checked against upstream; not judged by ear |
| Settings and saved games on memory card | Works |
| Entering names with the controller | Works for saved games; high score entry not tested |
| Network play | Not included |

This replaces an earlier version of the port, based on OpenTyrian 2.1.20130907
and SDL 1.2, that reached the title screen but had no working input. That code is
still in this repository's history.

## Quick start

You need the Tyrian 2.1 data files. They are freeware, but are not part of this
repository: [tyrian21.zip](https://camanis.net/tyrian/tyrian21.zip). The files of
Tyrian 1.x and Tyrian 2000 do not work.

### Disc image

1. [Build](#building) `opentyrian.iso`.
2. Open it in PCSX2, or use it with whatever your console boots discs or images
   with.

Use a formatted memory card in slot 1 if you want to save.

### ELF

Put the data files, with lowercase names, in a folder named `data` next to the
program:

```
OPENTYRIAN/
├── opentyrian.elf
└── data/
    ├── tyrian1.lvl
    ├── tyrian.shp
    ├── palette.dat
    ├── music.mus
    └── ... (all other files of tyrian21.zip)
```

Then start `opentyrian.elf`, for example with uLaunchELF from a FAT32 USB drive.
In PCSX2, turn on the *Host Filesystem* option and open the ELF.
Settings and saved games are written next to the ELF.

## Controls

| Button | In the game | In menus |
|---|---|---|
| D-pad / left stick | Move | Move |
| Cross, Square | Fire | Select |
| Circle, Triangle | Change rear weapon mode | Cancel |
| L1, L2 | Left sidekick | |
| R1, R2 | Right sidekick | |
| Start | In-game menu | Select |
| Select | Pause | Cancel |

- Buttons can be reassigned under *Options > Joystick* in the game menu.
- Both controller ports are always available, so controllers can be plugged in or
  swapped at any time.
- **Entering names:** Up and Down change the current letter, Right adds a letter,
  Left erases one, Cross confirms.

## Video options

In *Setup > Graphics*:

| Setting | Choices |
|---|---|
| Display | *Interlaced* (480i, or 576i on PAL consoles), *240p/288p*, *480p* |
| Scaler | *Sharp* (nearest) or *Smooth* (bilinear) |
| Scaling Mode | *Center* (1x), *Integer* (2x), *Fit 8:5*, *Fit 4:3* (whole picture) |

240p suits CRT televisions. 480p needs a component cable and a display that
accepts it.

> **No picture after changing the mode?** Hold **Triangle** while the game starts
> to go back to interlaced.

## Saved games

| Started from | Location |
|---|---|
| Disc | `mc0:/OPENTYRIAN` (memory card in slot 1) |
| Anywhere else | The folder of `opentyrian.elf` |

The files are `opentyrian.cfg`, `tyrian.cfg` and `tyrian.sav`, a few kilobytes
together. They are written when you save a game or start a level, when you leave
the setup menu, and after entering a high score, because consoles are switched
off, not quit.

The memory card must already be formatted. Without a usable card the game still
runs, but doesn't save.

## Building

### Requirements

- [PS2DEV](https://github.com/ps2dev/ps2dev), including ps2sdk, gsKit and the
  ps2sdk ports (SDL2 and ps2_drivers). Tested with EE GCC 15.2 and SDL 2.32.10.
- GNU make
- Python 3, for the disc image (standard library only)
- `curl` and `unzip`, for `get_data.sh`

On Windows, use WSL. The environment has to be set up, for example:

```bash
export PS2DEV=/usr/local/ps2dev
export PS2SDK=$PS2DEV/ps2sdk
export GSKIT=$PS2DEV/gsKit
export PATH=$PATH:$PS2DEV/bin:$PS2DEV/ee/bin:$PS2DEV/iop/bin:$PS2DEV/dvp/bin:$PS2SDK/bin
```

### Commands

```bash
make -f Makefile.ps2 -j4      # opentyrian.elf
bash get_data.sh              # download the game data into ./data
make -f Makefile.ps2 iso      # opentyrian.iso
```

| Command | Result |
|---|---|
| `make -f Makefile.ps2` | `opentyrian.elf` |
| `make -f Makefile.ps2 iso` | `opentyrian.iso`, with the data files in `./data` |
| `make -f Makefile.ps2 iso DATA=/some/folder` | The same with data files from elsewhere |
| `make -f Makefile.ps2 PROFILE=1` | A build that prints timings to the EE console |
| `make -f Makefile.ps2 clean` | Removes the build output |

Run `clean` when switching between profiling and normal builds.

`make_ps2_iso.py` writes the disc image by itself; mkisofs isn't needed. The
DOS programs in the archive are left out of the image.

## How it works

### Added files

| File | Purpose |
|---|---|
| `Makefile.ps2` | PS2 build |
| `make_ps2_iso.py` | Bootable ISO 9660 image builder |
| `src/ps2/ps2_main.c` | Startup, I/O processor drivers, paths, fatal error screen, sound effect resampler, profiling |
| `src/ps2/ps2_video.c` | Video output; replaces `video.c` and `video_scale*.c` |
| `src/ps2/ps2_pad.c` | Controllers, through libpad |
| `src/ps2/ps2.h` | Interface of the above |

Changes to the other source files are mostly small and inside `#ifdef PS2`. The
exceptions are the music emulator (`opl.c`) and the mixer (`loudness.c`), which
work differently on every platform but are meant to give the same output there.

### Video

The game draws 320x200 frames with 8 bits per pixel. The Graphics Synthesizer
(GS) can draw paletted textures, so the frame is not converted on the CPU:

1. The 64,000 bytes of the frame and its 256-color palette go to the GS in a
   single DMA chain.
2. The GS looks up the colors and scales the picture while drawing one textured
   rectangle.
3. The result goes to one of three frame buffers, and the vertical blank
   interrupt puts it on screen. That avoids tearing without making the game wait.

gsKit is only used to program the display mode.

### Music

Tyrian's music is made for the AdLib's OPL2 chip, which OpenTyrian emulates in
double precision floating point. The PS2's main processor, the Emotion Engine
(EE), has no double precision hardware, and software emulation of it is far too
slow for real time. Here:

- Exponentials come from tables instead of `pow()`.
- Sound is generated in blocks, one operator at a time.
- On the PS2, envelopes are single precision with error compensation, and phase
  is fixed point, so that notes don't drift.

With double precision, as on other platforms, the output was identical to
upstream's in every sample of the comparison (12 random register sequences of
882,000 samples each). In single precision there are small differences.

### Sound effects

Effects are resampled from 11 kHz once, while loading, with an 8-tap windowed
sinc filter in fixed point. Mixing works in blocks, one channel at a time; its
output was compared with upstream's over 400 random cases and was identical.

### Storage

- Only the drivers for the boot device and the memory card are loaded, since
  looking for other devices takes seconds.
- Every read is a request to the I/O processor, so files have 32 KiB buffers.
  Short forward seeks read through the buffer instead of discarding it.

### Drawing

The EE has 64-bit registers but 32-bit pointers, so upstream's check for a 64-bit
machine fails. The port enables the 8-pixels-at-a-time code paths regardless.

## Performance

Measured in PCSX2, which doesn't model the console's caches and memory timing
fully. Expect a real console to be somewhat slower.

| | |
|---|---|
| Frame rate in levels | 34.8 fps, the game's normal rate |
| Game logic and drawing | About 1 to 2 ms of the 28.7 ms per frame |
| Sending a frame to the GS | About 0.05 ms |
| Music and mixing at 44.1 kHz | About 28% of the EE |
| OPL2 emulation, nine voices | 1,820 cycles per sample, from 35,387 with upstream's code |

A `PROFILE=1` build prints a line like this every 70 frames:

```
PROFILE fps=34.7 game_us avg=1512 max=1680 audio=27.8% samples=89088
```

`game_us` is the time spent per frame without audio and waiting, in microseconds.

## Troubleshooting

| Problem | What to do |
|---|---|
| "The Tyrian data files were not found" | The screen shows the folder that was searched. Check that `tyrian1.lvl` is in it and that the names are lowercase. |
| "Tyrian v1.0/v1.1" or "Tyrian 2000 data files were found" | Use the files of Tyrian 2.1. |
| "Failed to open file ..." | That data file is missing. Copy all files of the archive. |
| Black screen after changing the display mode | Hold Triangle while the game starts. |
| Games aren't saved | Format the memory card in slot 1 with the console's browser. |
| "Activate Christmas?" at startup | Not an error: the game offers its Christmas mode in December, going by the console's clock. |

## Known limitations

- Not tested on a real console; see [Status](#status).
- No network play.
- The save folder has no icon, so the console's browser may list it as corrupted
  data. The game reads it regardless.
- Discs always save to slot 1.
- Loading sounds takes about a second at startup.

## Desktop versions

The rest of the source tree is upstream's, from commit
[`26e40a2`](https://github.com/opentyrian/opentyrian/commit/26e40a2012903812f16aae5dd6af2be50b96b5cb). For Windows, macOS and
Linux, use the [official releases](https://github.com/opentyrian/opentyrian/releases).
Upstream's documentation is in [README-OpenTyrian.md](README-OpenTyrian.md).
Upstream's GitHub Actions workflows are not included.

## License and credits

- **OpenTyrian** is made by the OpenTyrian Development Team, and is licensed under
  the GNU General Public License, version 2 or later. The PS2 code is under the
  same license; see [COPYING](COPYING).
- **The OPL2 emulator** (`src/opl.c`, `src/opl.h`) is by the DOSBox Team, based on
  ADLIBEMU by Ken Silverman, and is licensed under the GNU Lesser General Public
  License, version 2.1 or later.
- **Tyrian** was created by Eclipse Software and published by Epic MegaGames. The
  data files are freeware with their own
  [license](doc/tyrian-freeware-license.txt), and are not covered by the GPL.
- **PS2DEV**, ps2sdk, gsKit and the PS2 port of SDL2 are made by the PS2 homebrew
  community.

This is an unofficial fan project, not affiliated with Sony or the makers of
Tyrian.
