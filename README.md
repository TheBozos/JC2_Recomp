<div align="center">

<img src="docs/branding/jc2_banner.png" alt="Jade Cocoon 2, native PC port by The Bozos" width="100%">

# JC2_Recomp

**A native Windows and Linux port of *Jade Cocoon 2* (NTSC-U, `SLUS-20309`), made by statically recompiling the game's PlayStation 2 code to C++.**<br>
Not an emulator: the game's own MIPS R5900 code, rebuilt as a native program on [BozoEngine](https://github.com/TheBozos/BozoEngine), with no PS2 hardware at any level.

![Platform](https://img.shields.io/badge/platform-Windows%20%7C%20Linux-1b8cff)
![Compiler](https://img.shields.io/badge/compiler-GCC%20%7C%20Clang-1b8cff)
![Engine](https://img.shields.io/badge/engine-BozoEngine-17a35b)
![Status](https://img.shields.io/badge/status-bring--up-d01f3c)

</div>

> [!IMPORTANT]
> No game files are included: no ELF, IRX modules, data archives, or code generated from them.
> You need **your own copy** of the North American release, PS2 ID **`SLUS-20309`**. The port is built against that disc's executable:
>
> | File | SHA-1 |
> |---|---|
> | `SLUS_203.09` | `fa778a8dcb5a16e8146976fe4ab444856f04c47b` |

## Play (the release)

1. Download `JC2_Recomp-<version>-bozo.zip` from the [releases](https://github.com/TheBozos/JC2_Recomp/releases) and
   check its SHA-256 against the release page (`Get-FileHash` in PowerShell).
2. Unzip it anywhere except Program Files (about 15 GB free) and start **Jade Cocoon 2 Launcher.exe**.
3. Select your disc image of the North American release (`SLUS-20309`: a .iso, or a .bin with its .cue), **Prepare
   the game** (once: the game is built on your PC from your disc with the bundled tools, offline), then **Play**.

Nothing of the game is in the download. Saves (the memory cards) and settings stay in `%APPDATA%\JC2_Recomp`, with
the game's `logs` and, if it crashed, a report in `crashes`: attach both to a bug report. The launcher offers updates. The video settings (widescreen, resolution, anti-aliasing, full screen) are in the game's
Options > **Video**, or the settings window (F2).

**Linux.** Download `JC2_Recomp-<version>-linux.tar.gz` and check it (`sha256sum`). It holds the same launcher
(`jc2-launcher`), the code and the SDL3 and Dear ImGui sources, but no compiler: the game is built with your system's.
Install GCC, CMake, Ninja, pkg-config, Python 3, FFmpeg (`libavcodec`, `libavutil`), and the X11 or Wayland, OpenGL
and audio development files; on Debian or Ubuntu:

```bash
sudo apt install build-essential cmake ninja-build pkg-config python3 libavcodec-dev libavutil-dev libx11-dev \
  libxext-dev libxrandr-dev libxcursor-dev libxi-dev libxss-dev libxtst-dev libxfixes-dev libxkbcommon-dev \
  libwayland-dev libdecor-0-dev libegl-dev libgl-dev libpipewire-0.3-dev libpulse-dev libasound2-dev libudev-dev
```

On Fedora, Arch or openSUSE, **Prepare the game** names the packages when one is missing. Then `tar xzf` it anywhere
with about 15 GB free, run `JC2_Recomp_Bozo/jc2-launcher`, select your disc image, **Prepare the game**, then **Play**.
Preparing needs about 3 GB of memory per compiler job: it runs as many as the free memory allows. Saves and settings
are in `~/.local/share/jc2-recomp`.

**Steam Deck, or Linux without installing packages.** Download
`JC2_Recomp-<version>-x86_64.AppImage` instead: the same Linux version with the compiler and every library the build
needs inside. Put it in a folder with about 15 GB free (on a Steam Deck, in Desktop Mode), make it executable
(`chmod +x`, or its Properties) and open it: it unpacks `JC2_Recomp_Bozo/` beside itself, once, and starts the launcher.
For Gaming Mode, add the AppImage to Steam as a non-Steam game with `--play` as its launch options. Not tried on a real
Steam Deck yet.

[RecompLauncher](https://recomplauncher.com) can install the download too (`recomplauncher.json`). What changed in
each release: [CHANGELOG.md](CHANGELOG.md). How a release is made: `tools/make_release.py`, `tools/make_build_kit.py`,
`.github/workflows/release.yml` and [docs/RELEASE_CHECKLIST.md](docs/RELEASE_CHECKLIST.md) (the other BozoEngine
ports' scheme, adapted from YuGiOh_The_Duelists_Of_The_Roses_Recomp; the launcher in `launcher/`, the build driver
`tools/jc2_build.py`, which also builds a game folder from a disc image in one command for a developer).

## Status

**Bring-up, the story plays to the end.** The port builds on [BozoEngine](https://github.com/TheBozos/BozoEngine),
The Bozos' own toolchain: the game's calls are answered by native libraries and JC2's own port code, with no GS state
machine and no IOP in between (the forest map's few GS packets are read into native draws; no GS is emulated). The story has been played from the intro **to the ending credits**: the hub, the Arena,
the four Forests with their bosses and Orbs, Kalma's Dark Summoning and the anime cut that follows, the Forest of
Darkness's four dark dungeons with their crystals, gates and bosses, then Lilith's Lair, Levant and the ending, all
drawn natively from the game's own data (played with the debug battle cheat and teleports). Some
effects are still being ported, one draw family at a time. It builds and runs on Windows and Linux.

| Milestone | |
|---|:---:|
| Main ELF recompiled offline from the player's disc at build time | ✅ |
| Code overlays: the 1,383 CodeWarrior modules loaded at run time, each compiled as an image of its own | ✅ |
| Sound driver (the game's own IOP modules) compiled offline to native C++ over host services | ✅ |
| Movies (START skips them, as on a PS2), title screen, main menu, the save list; the boot, the title and the save list checked against PCSX2 | ✅ |
| New game: opening movie, first scenes and dialogue, the Jade Throne Room, the forests; the training forests, the first hatching and the naming screen checked against PS2 footage; the hub's rooms (candle flames, the Room of Life's orbs), the Arena's lesson, Kikinak & Co. (the shop, the Warehouse and their backdrop) and the Lounge, the Wind Forest's ground cover and Nico (the fairy at Levant's side, missing until now), the new game's light burst (no longer four times as bright as the PS2's, its rings soft as the PS2 draws them), the forest arrival (the falling star's rays fading to their tips, the forest map's frame and markers), the Kumari Gate's forest picker and the four forests' arrivals checked against PCSX2 | ✅ |
| Battles drawn (stage, monsters, effects; Burn Hit and the results screen's backdrop checked against PS2 footage; the Arena's advancement test, its menus' backdrop and the arena's rings checked against PCSX2; a forest encounter's entry swirl, its full 120 frames, and the battle after it checked against PCSX2; effects that play an IPU animation into their texture, such as an enemy spell's beam of light, drawn with its frames; the game's own random numbers, so encounters, damage and the enemies' choices draw what the PS2 draws, a forest encounter met on the same frame as in PCSX2, and with the test aids that play a pad script by the game's own pad reads and give the field's disc loads PCSX2's length, the Water Forest's wandering enemy walking PCSX2's path read for read and the battle after it played turn for turn as PCSX2 plays it) | ✅ |
| HUD: the battle's formation panels, SHIELD gauges and portraits; the forest map (Options' Auto-map); the speakers' portraits beside the dialogue boxes, checked against PS2 footage | ✅ |
| Story: the Water, Earth, Fire and Wind Forests and their Orbs, the Dark Summoning, through the Kaya Gate (chapter 18) | ✅ |
| Story: the Forest of Darkness's four dark dungeons (crystals, gates, bosses), to chapter 25 | ✅ |
| Story: Lilith's Lair, the last battles and the ending credits | ✅ |
| Sound streams (voice lines, cut-scene audio) ending through the SPU2 interrupt, as on a PS2 | ✅ |
| Colours computed as the PS2's graphics chip computes them (texture x colour, the models' fog and alpha blends rounded down, BozoEngine's GS arithmetic): the hub's rooms within a fifth of a level of PCSX2, where they were 1.7 levels brighter; the Wind Forest's dust within half a level; the vertices' lighting as the VU1 programs compute it (scaled scenery lit as unscaled, the characters' bone-light term, truncated colours, the fog by depth), checked vertex by vertex against a PCSX2 GS dump: the Water, Earth, Fire and Wind forests and the Arena within a third of a level; the field menu and its Items, Formation, Status and Options screens against PCSX2 | ✅ |
| Animated IPU textures decoded natively (D001's water) | ✅ |
| Forest and town effects (VU1 program D: water, rain, spores, fireflies, dust, motes, Nico's glow and trail; program E: the Fire Forest's heat haze; the Wind Forest's drifting dust (puffs into a texture page, squares into an image of their own laid over the frame), checked against PCSX2; the forest arrival's light pillar, checked against PS2 footage; the Fire Forest creatures' glowing eyes, checked against PCSX2; the Fire Forest's heat haze, the Earth Forest's spores, Nico's glow and Lilith's Nest's fireflies with their violet trails, checked against PCSX2 at each stage) | 🔧 |
| Debug teleport (`--scene`, `--warp`), battle launcher (`--battle`, `--battle-group`), story state (`--chapter`, `--subarea`...), `--win-battles` | ✅ |
| Memory card saves (save at the hub, Continue from the title) | ✅ |
| Linux build (headless runs match Windows byte for byte; checked in WSL) | ✅ |
| Widescreen (16:9, wider view, HUD at the edges), higher internal resolution (render scale), video settings (in the game's Options page and F2) | ✅ |

✅ works · 🔧 in progress · ⏳ not reached yet

[docs/RECOMP_NOTES.md](docs/RECOMP_NOTES.md) records how the port is brought up, every fix and how it was found, and
what remains open.

## Screenshots

The intro movie, the title and the main menu, drawn natively:

| | |
|---|---|
| ![The title screen](docs/screenshots/bozo-title.png) | ![The main menu](docs/screenshots/bozo-main-menu.png) |

The first in-game scenes, from an earlier build, up to the Wormhole Forest:

| | | |
|---|---|---|
| ![The hero in the first room](docs/screenshots/first-scene-room.png) | ![First dialogue line](docs/screenshots/first-scene-dialogue.png) | ![Dialogue with Levant](docs/screenshots/first-scene-levant.png) |
| ![Free control in the Jade Throne Room](docs/screenshots/jade-throne-room.png) | ![The Wormhole Forest](docs/screenshots/wormhole-forest.png) | |

The four Forests and their Orbs, chapters 10 to 14:

| | | |
|---|---|---|
| ![The Kumari Gate's forest picker](docs/screenshots/kumari-gate-forests.png) | ![The Water Forest's boss](docs/screenshots/water-forest-boss.png) | ![Level-ups after a battle](docs/screenshots/battle-level-up.png) |
| ![The king after the first Orb](docs/screenshots/first-orb-king.png) | ![A level of the Earth Forest](docs/screenshots/earth-forest.png) | ![The Earth Forest's duel with Cocona](docs/screenshots/earth-forest-duel.png) |
| ![The Sweet Knights after the duel](docs/screenshots/sweet-knights.png) | ![A level of the Fire Forest](docs/screenshots/fire-forest.png) | ![A level of the Wind Forest](docs/screenshots/wind-forest.png) |

Chapters 14 to the end: the four Orbs in the Throne Room, the anime cut after the Dark Summoning, the Entrance of
Darkness, two of the dark dungeons' bosses (Cure's soul in the dark Water forest, Wu in the dark Fire forest) and the ending
credits:

| | | |
|---|---|---|
| ![Kahu before the four Orbs](docs/screenshots/orbs-throne-room.png) | ![The anime cut of chapter 17](docs/screenshots/chapter17-anime-cut.png) | ![The Entrance of Darkness](docs/screenshots/entrance-of-darkness.png) |
| ![Cure's soul in the dark Water forest](docs/screenshots/dark-water-cure.png) | ![Wu's battle in the dark Fire forest](docs/screenshots/dark-fire-wu-battle.png) | ![The ending credits](docs/screenshots/ending-credits.png) |


Widescreen (16:9): a Wind Forest battle with the enemy and party panels at the new edges, and the field menu with its edge pieces at the new edges:

| | |
|---|---|
| ![A battle in widescreen](docs/screenshots/widescreen-battle.png) | ![The field menu in widescreen](docs/screenshots/widescreen-menu.png) |

The Options page with the port's entries: Video, and Cheats (here in widescreen):

| | |
|---|---|
| ![Options > Video](docs/screenshots/options-video.png) | ![Options > Cheats, in widescreen](docs/screenshots/options-cheats.png) |

## Goal

A fully playable *Jade Cocoon 2* as a native executable on Windows and Linux, from the intro to the end of the story.
Accuracy first, with widescreen and higher internal resolution as options.

## How it works

```
disc files (game/) ──► tools/jc2_bozo_prepare.py (code spans, entry points; recomp/ghidra/jc2_functions.csv)
                   ──► bozo-recomp ──► the main ELF as C++ (build/bozo_game/jc2_gen)
   CDDATA.000 overlays ──► tools/jc2_bozo_overlays.py ──► bozo-recomp per module (1,383 modules)
   the game's sound IRX ──► tools/jc2_bozo_audio.py ──► BozoEngine's native_irx ──► native C++
   3D models ──► tools/jc2_mesh_pack.py ──► BozoEngine mesh pack
                                           │
             CMakeLists.txt ──► BozoEngine + generated code + runtime/jc2_*.cpp ──► jc2 (window), jc2-headless
```

- The retail executable is stripped, and its code and data share a single segment. `recomp/ghidra/jc2_functions.csv`
  is the function map (Ghidra with the Emotion Engine extension, entries on data dropped by
  `tools/filter_ghidra_map.py`); `recomp/jc2_symbols.txt` names the functions BozoEngine's libraries answer.
- Everything derived from the disc is produced at build time into `build/`, never committed.
- `runtime/` holds JC2's port code: draws from the game's own data, the scene and battle debug tools, save states.

## Requirements

- Windows 10/11 with [MSYS2](https://www.msys2.org/) (UCRT64, see below) or Linux
- CMake 3.21+, Ninja, GCC 13+ or Clang with C++20
- FFmpeg development libraries (`libavcodec`, `libavformat`, `libavutil`, `libswresample`, `libswscale`) and `pkg-config`
- `bsdtar` (libarchive) to extract the disc, Python 3
- A CPU with AVX2
- Your own copy of `SLUS-20309` (check the hash above)

## Build and run

```bash
git clone https://github.com/TheBozos/JC2_Recomp.git
cd JC2_Recomp
scripts/extract_iso.sh "/path/to/Jade Cocoon 2 (USA).iso"   # disc files -> game/
cmake -S . -B build/bozo_game -G Ninja -DJC2_WINDOW=ON   # fetches the pinned BozoEngine release
cmake --build build/bozo_game -j 4
build/bozo_game/jc2                                          # the game window
build/bozo_game/jc2-headless --frames 600                    # no window (checks, scripted runs)
```

`--help` lists the options: save states (`--load-state`, `--save-state`), teleport (`--scene N`, `--warp X,Z` to a
point of the current field, `--warp-exit` beside a forest level's exit, `--open-exits`), the story (`--chapter`,
`--story-flag`, `--scene-done`, `--forest-stage`, `--subarea`), the battle launcher (`--battle N`), `--win-battles` (a
debug cheat: each of your hits takes the enemy's last HP, and your side takes no damage), scripted input
(`--pad-script`), hidden-window captures (`--hidden`, silent too, `--window-size WxH` for their size: reproducible, a capture frame is that frame's picture and the game keeps
the EE's clock, `JC2_NO_LOCKSTEP=1` to run as a shown window does) and `--mute`.

Video settings: in the game's own Options page (Options > **Video**, drawn in the game's
look under its four entries, with **Cheats** and **Quit Game**), or F2 > Video. They are saved in `video.ini` in the user
folder: window size and mode, render scale (the 3D's resolution against the window's), anti-aliasing, texture filtering
and upscaling, frame rate, and **Widescreen**. Widescreen shows
a 16:9 picture: the game's view is wider (the cameras cull against the wider frustum, so nothing pops in at the sides),
the HUD's edge pieces, the speakers' portraits and the battle's panels move to the new edges, and menus and movies stay centred. In a window, the window takes the picture's shape: a 4:3 window
becomes 16:9 at the same height (960x720 to 1280x720) and goes back when widescreen is off; other sizes stay as set. `PS2X_WIDESCREEN=1` turns it
on from the environment (also for `--hidden` runs, which ignore `video.ini`).

The engine is a BozoEngine release, pinned by version and SHA-256 in `cmake/bozo_engine.json` and fetched into
`BozoEngine/` when configuring (`cmake -P cmake/bozo_engine_fetch.cmake` does it alone; nothing is downloaded while
`BozoEngine/.release` matches the pin). An engine update changes that pin to a newer release. To build on engine work
not yet released, point `-DBOZO_ENGINE_DIR=<a BozoEngine checkout>` at it.

### Windows

Build in an MSYS2 **UCRT64** shell, with MSYS2's GCC (MSVC is not supported for this port).

```bash
pacman -S --needed mingw-w64-ucrt-x86_64-{gcc,cmake,ninja,pkgconf,ffmpeg,libarchive,python} git
```

### Linux

Checked on Ubuntu 26.04 (GCC 15, in WSL). The packages, then the same commands as above:

```bash
sudo apt install cmake ninja-build pkg-config g++ python3 libarchive-tools libavcodec-dev libavutil-dev   libx11-dev libxext-dev libxrandr-dev libxcursor-dev libxi-dev libxss-dev libxtst-dev libxfixes-dev   libxkbcommon-dev libwayland-dev wayland-protocols libegl-dev libgl-dev libdrm-dev libgbm-dev libdecor-0-dev   libpulse-dev libasound2-dev libpipewire-0.3-dev libudev-dev libdbus-1-dev libibus-1.0-dev
```

The X11, Wayland, OpenGL and audio headers are SDL3's: it is built from source with the window (`-DJC2_WINDOW=ON`).
`jc2-headless` needs none of them. With the same save state and frames, the Linux and Windows builds end with the same
game RAM, byte for byte. The window's pictures match to within rounding. In WSL the game draws on the GPU through
Mesa's Direct3D 12 driver, which it picks itself there (`GALLIUM_DRIVER=d3d12`); on the CPU it ran below 60 frames
a second and its sound crackled.

## Disc facts

| | |
|---|---|
| Boot ELF | `SLUS_203.09`, entry `0x100008`, one segment at `0x100000` (6 MB of code and data), stripped |
| Code | `0x100000-0x4E3E80` and `0x6B2B00-0x6B9310` (static constructors, table at `0x6B9310`) |
| Overlays | ~1,390 zero-size LOAD segments at `0x940000`, filled at run time |
| Video mode | NTSC |
| IOP modules | `IRX/*.IRX`: ATAD, DEV9, HDD, PFS, IMODEDRV, IMODEMAN, M2IMODE, M2IOPSYS, M2SOUND, MODHSYN, MODMIDI, LIBSD, MCMAN, MCSERV, MTAPMAN, PADMAN, SIO2MAN, UAMAN |
| IOP image | `IRX/IOPRP23.IMG` |
| Data | `CDDATA.000` (1.3 GB archive) with its index `CDDATA.LOC`, `MOV/`, `VOICE/` |

## Sharing the machine with other ports

Several ports are developed on the same machine. A timed game run, benchmark or heavy build takes the shared bench
lock (BozoEngine's `tools/bench_lock.sh`, file `D:/ps2recomp_bench.lock`) first, so that another port's build or game
does not skew it:

```bash
scripts/bench_run.sh 5 "boot timing" build/bozo_game/jc2-headless --frames 600   # one slot
scripts/bench_run.sh --alone 60 "JC2 build" cmake --build build/bozo_game -j 4      # the bench alone
```

## Repository layout

| Path | Contents |
|---|---|
| `recomp/` | The Ghidra function map and the symbol names |
| `runtime/` | JC2's port code (draws, debug tools, save states, the game window's entry point) |
| `scripts/` | Disc extraction, the bench lock wrapper |
| `tools/` | Build-time converters (`jc2_bozo_*.py`, `jc2_mesh_pack.py`), the release's build driver (`jc2_build.py`) and packaging (`make_release.py`, `make_build_kit.py`), analysis helpers |
| `launcher/` | Jade Cocoon 2 Launcher: checks the player's disc, builds the game from it, starts it |
| `tests/` | The release tools' tests |
| `docs/` | Bring-up notes, branding |
| `cmake/` | The BozoEngine release the port builds on (`bozo_engine.json`: version and SHA-256) and its fetch |
| `BozoEngine/` | The engine (MIT): the pinned release, fetched when configuring, not committed |

Everything derived from the game (`game/`, `generated/`, `build/`, disc images, captures) is git-ignored. Never commit or
redistribute it.

## Credits

- [BozoEngine](https://github.com/TheBozos/BozoEngine) by The Bozos, the engine this port is built on.
- The *Twisted Metal: Black*, *The Third Age*, *Valkyrie Profile 2: Silmeria* and *Drakengard* ports, developed on the same engine; fixes are shared.
- *Jade Cocoon 2* © Genki, published by Ubisoft in North America. This is an unofficial fan project, not affiliated with or endorsed by them.
