<div align="center">

<img src="launcher/art/logo.png" alt="Grand Theft Auto: Liberty City Stories" width="340">

# Liberty City Stories — Native PC Port

**GTA: Liberty City Stories (PS2) recompiled into a native PC game.**<br>
Widescreen, high frame rates, keyboard & mouse, gamepad, a trainer and a launcher that does the setup for you.

[![Release](https://img.shields.io/github/v/release/emptystill/gta-lcs-recomp?label=release&color=f5a623)](../../releases/latest)
[![Downloads](https://img.shields.io/github/downloads/emptystill/gta-lcs-recomp/total?color=c0392b)](../../releases)
![Windows](https://img.shields.io/badge/Windows-D3D11-2b5797)
![Linux](https://img.shields.io/badge/Linux-Vulkan-e95420)
![macOS](https://img.shields.io/badge/macOS-Metal_(Apple_Silicon)-555555)
[![License](https://img.shields.io/badge/license-GPL--3.0-blue)](#license)

[**Download**](../../releases/latest) · [What you get](#what-you-get) · [Getting started](#getting-started) · [Controls](#controls) · [How it works](#how-it-works) · [Build from source](#build-from-source) · [Problems](#problems)

<img src="docs/images/launcher-home.jpg" alt="The launcher's home screen" width="860">

</div>

> [!IMPORTANT]
> **This repository contains no game code and no game data.** You need your own copy of the game: the PS2 disc,
> USA release (**SLUS-21423**), as an `.iso`. The build reads the game's program from your disc, and the game reads
> everything else from it while it runs.

## Status

**Version 0.1.4 — playable from start to finish.** The story plays from the opening cutscene on, with every feature
below. Some things are still being worked on:

| | Area | Where it stands |
|:-:|---|---|
| ✅ | Story, missions, cutscenes | Playable. One freeze found by players so far (Driving Mr. Leone) is fixed |
| ✅ | Widescreen, high frame rates | 4:3 to 32:9, up to 240 fps or uncapped, steady in the busiest views |
| ✅ | Keyboard, mouse, gamepad | Everything can be rebound; the mouse works in the pause menu too |
| ✅ | Launcher, updates, save backups | Windows, Linux and macOS |
| 🟡 | Things that count frames instead of time | Above 30 fps a few mission timers and effects may run faster than they should. Being fixed one by one |
| 🟡 | Trainer → Missions page | Works, still in development: no side jobs yet |
| 🟡 | Sound | Played by an emulated PS2 sound chip: it works, a native sound driver is planned |

The full, detailed list is in [docs/LCS.md](docs/LCS.md); what changed in each version is in [Releases](../../releases).

## What you get

<table>
<tr>
<td width="50%" valign="top">

### 🖥️ Picture
- **Widescreen without stretching** (Hor+): 16:9, 16:10, 21:9, 32:9 or the window's own shape
- The **HUD at the screen edges**, kept at 4:3, or stretched
- Resolution scale, **MSAA**, texture filtering
- The game's own models drawn by the PC's graphics card: D3D11 on Windows, Vulkan on Linux, Metal on macOS
- Full screen or windowed (**Alt+Enter**)

</td>
<td width="50%" valign="top">

### ⚡ Frame rate
- **30 (original), 60, 120, 144, 165, 240**, your monitor's refresh rate, or uncapped
- **Game speed independent of the frame rate**: the city runs at its real speed at any fps
- **Frame pacing**: *Smooth* (steady frames) or *Low input delay*
- **Vertical sync** on, off, or off with VRR (G-Sync / FreeSync)

</td>
</tr>
<tr>
<td valign="top">

### 🎮 Controls
- **Keyboard and mouse**: a free mouse camera on foot and in vehicles, mouse aiming
- **Any gamepad** plays like the PS2 pad
- **Button prompts follow your device**: keyboard keys, Xbox or PlayStation buttons
- Every key and button can be rebound
- The pause menu works with the mouse: point, click, scroll

</td>
<td valign="top">

### 🛠️ Trainer (F5)
- Weapons and weapon sets, unlimited ammo, no reload
- Spawn any vehicle, repair, flip, random paint, invincible vehicle
- Teleports, saved positions
- God mode, wanted level, money, time, weather, game speed
- **Missions**: start any of the 70 story missions at their marker
- A **free camera** (F6) to look around the city

</td>
</tr>
<tr>
<td valign="top">

### 🌆 World
- **Traffic density** and **pedestrian density** (25–100%): calmer streets and more fps
- **Draw distance** (100–200%)
- The game's own values by default: authentic unless you change something

</td>
<td valign="top">

### 🚀 Launcher
- Finds your disc, downloads the build tools and builds the game for you
- **Updates itself and the game** from this page's releases (Windows)
- **Backs up your saves** before every change, and restores them in one click
- The game's settings with a description of each one
- English and Spanish

</td>
</tr>
</table>

<p align="center">
<img src="docs/images/launcher-display.jpg" alt="The launcher's game settings: Display" width="49%">
<img src="docs/images/launcher-enhancements.jpg" alt="The launcher's game settings: Enhancements" width="49%">
</p>

## Getting started

```
 1. Download            2. Extract              3. Start LCSLauncher      4. Play
 ───────────            ──────────              ────────────────────      ───────
 Releases page  ──────▶ into a folder   ──────▶ choose your .iso;   ──────▶ Play.
 (zip / AppImage        of its own              it gets the tools           Your saves stay
  / .dmg)                                       and builds the game         between updates
```

1. **Download** the latest release from [Releases](../../releases/latest):
   - **Windows:** `LCS-Recomp-<version>-windows.zip`
   - **Linux:** `LCS-Recomp-<version>-x86_64.AppImage` (see [docs/LINUX.md](docs/LINUX.md) for the packages it needs)
   - **macOS (Apple Silicon):** `LCS-Recomp-<version>-macos-arm64.dmg` (see [docs/MACOS.md](docs/MACOS.md))
2. **Extract** it into a folder of its own (on Windows, not inside `Program Files`).
3. **Start `LCSLauncher`.** It asks for your disc image, checks that it's the USA release, downloads the build tools
   and builds the game from your disc. The first build takes a while (several minutes); later updates are faster.
4. **Play.** The launcher shows updates on its home page: one click updates and rebuilds. Your saves are never
   touched, and they're backed up before every change.

> [!TIP]
> For a steady picture, set a frame rate cap your PC can always hold. On a 120 Hz, 144 Hz or 180 Hz screen, 120 is a
> good start. If your screen has G-Sync or FreeSync, set **Vertical sync** to *Off, allow tearing (VRR)*: every cap
> looks even then. At 1440p and above, MSAA 4x looks almost the same as 8x and costs much less.

## Controls

<table>
<tr><th>On foot</th><th>Keyboard &amp; mouse</th><th>In a vehicle</th><th>Keyboard &amp; mouse</th></tr>
<tr><td>Move</td><td><kbd>W</kbd> <kbd>A</kbd> <kbd>S</kbd> <kbd>D</kbd></td><td>Accelerate / brake, reverse</td><td><kbd>W</kbd> / <kbd>S</kbd></td></tr>
<tr><td>Look around</td><td>Mouse</td><td>Steer</td><td><kbd>A</kbd> <kbd>D</kbd></td></tr>
<tr><td>Sprint</td><td><kbd>Shift</kbd></td><td>Handbrake</td><td><kbd>Space</kbd></td></tr>
<tr><td>Jump</td><td><kbd>Space</kbd></td><td>Fire (drive-by)</td><td>Left click</td></tr>
<tr><td>Attack / fire</td><td>Left click or <kbd>Ctrl</kbd></td><td>Look left / right</td><td><kbd>Z</kbd> / <kbd>X</kbd></td></tr>
<tr><td>Aim / lock on</td><td>Right click or <kbd>E</kbd></td><td>Horn</td><td><kbd>C</kbd></td></tr>
<tr><td>Enter / leave vehicle</td><td><kbd>F</kbd></td><td>Camera</td><td>Mouse</td></tr>
<tr><td>Pause menu</td><td><kbd>Esc</kbd></td><td colspan="2"><i>Any gamepad works as the PS2 pad, with no setup</i></td></tr>
</table>

| Key | What it does |
|:-:|---|
| <kbd>F5</kbd> | The trainer |
| <kbd>F6</kbd> | Free camera |
| <kbd>F8</kbd> | Screenshot |
| <kbd>F3</kbd> | Performance overlay |
| <kbd>Alt</kbd>+<kbd>Enter</kbd> | Full screen / window |

Everything can be rebound in the launcher (**Game → Keyboard** and **Gamepad**). Aspect ratio, widescreen HUD,
frame rate cap and master volume are also in the game's own pause menu (Display / Audio).

## How it works

The PS2 ran the game on its own processor (the "Emotion Engine", MIPS) and drew it with its own graphics chip. This
port doesn't emulate that processor: it **translates the game's program into C++ once**, on your machine, and
compiles it into a normal PC program.

```mermaid
flowchart LR
    A[("Your disc<br/>.iso")] --> B["Game program<br/>SLUS_214.23"]
    B --> C["PS2Recomp<br/>MIPS → C++"]
    C --> D["Generated C++<br/>(stays on your PC)"]
    D --> E["Compiler<br/>clang / LLVM"]
    F["This repository<br/>runtime, renderer,<br/>controls, settings, fixes"] --> E
    E --> G(["lcs.exe"])
    A -. "models, textures,<br/>sound, missions<br/>(read while playing)" .-> G
```

- **The runtime** stands in for the rest of the PS2: memory, timers, the DMA and vector units, the memory card, the
  disc, the pad.
- **The renderer** draws the game's 3D models, which the PS2 drew with its vector unit and graphics chip, directly
  with the PC's graphics card. That's what makes widescreen, high resolutions and high frame rates possible.
- **The game's own code is changed in small, documented places**: the camera for widescreen, timing for frame rates
  above 30, the controls, the menus. Each change can be switched off, and the authentic behaviour is the default.

Nothing from the game is in this repository, and nothing from it is put into the releases: the C++ is generated on
your machine from your disc.

## Build from source

<details>
<summary><b>Windows, Linux, macOS: build without the launcher</b></summary>

### 1. Tools (once)

**Windows:** Python 3 ([python.org](https://www.python.org/downloads/), tick *Add python.exe to PATH*) and Git
([git-scm.com](https://git-scm.com/download/win)). There's no compiler to install: the first build downloads
[llvm-mingw](https://github.com/mstorsjo/llvm-mingw) (~190 MB, into `build\build-tools`), and CMake / Ninja when none
is found.

**Linux:** Python 3 and Git, then `python3 tools/build.py --check-deps` lists what is missing (clang 19+, lld,
glslang, FFmpeg and SDL3 development packages) and the command that installs it ([docs/LINUX.md](docs/LINUX.md)).

**macOS (Apple Silicon):** the Xcode Command Line Tools; see [docs/MACOS.md](docs/MACOS.md).

### 2. Your disc

Put your disc image in the repository folder or its `iso/` folder. It must be the USA release (SLUS-21423), and its
file name must contain `Liberty City Stories`. Check it with:

```bash
python tools/vcs_disc.py info "iso/Grand Theft Auto - Liberty City Stories (USA).iso"
```

### 3. Build and play

```bash
python tools/build.py --recompile        # disc -> C++ -> build/lcs.exe (the first time takes a while)
python tools/run.py 0 play               # play, with the output logged to build/run/play.log
python tools/build.py --launcher         # the launcher (LCSLauncher.exe), the same pipeline with buttons
```

Or start `build\lcs.exe` directly: the build already told it where your disc is (`iso=` in `build\lcs.ini`).
Saves (the memory card) live in `%LOCALAPPDATA%\LCSRecomp` on Windows and `~/.local/share/LCSRecomp` on Linux.

</details>

## Problems

| What you see | What to do |
|---|---|
| `no disc image` | Put the `.iso` in the repository folder or `iso/`, or give its path after `--recompile`. |
| `unsupported executable build` / `SLUS_214.23 not found on disc` | The disc isn't the USA release (SLUS-21423). Other regions aren't supported. |
| The frame rate goes up and down, or the picture stutters | Set a cap your PC holds (see the tip above), keep **Frame pacing** on *Smooth*, try MSAA 4x instead of 8x, or lower traffic / pedestrian density. |
| Linux: the game crashes right after the intro movies, the log's crash lines in `libvulkan_radeon` (or another Vulkan driver) | A test version of Mesa (e.g. the kisak PPA) caused it: go back to your distribution's own Mesa ([docs/LINUX.md](docs/LINUX.md)). |
| `lcs.exe` does nothing when started | It can't find the disc: put `iso=C:\path\to\your.iso` in `lcs.ini` next to `lcs.exe`. |
| The game stops with `[guest-branch:missing-target]` in the log | A function the analysis missed: one line in `game/lcs/manual_functions.csv` ([docs/LCS.md](docs/LCS.md)). |

The launcher's **Help** page has a button that zips your logs for a bug report (no game files, no saves); from a
terminal, `python tools/report.py` does the same and `python tools/doctor.py` checks everything at once. Please attach
it to a [new issue](../../issues).

## For developers

[AGENTS.md](AGENTS.md) is the guide to working on the code; [docs/LCS.md](docs/LCS.md) is where Liberty City Stories
stands and how each part was found and brought up, with addresses.

| Path | What |
|---|---|
| `third_party/PS2Recomp` | Vendored PS2 recompiler + runtime (GPL-3.0), changes marked `[gta-recomp]` |
| `game/lcs` | Recompiler config and function map for SLUS_214.23 |
| `src/game/lcs_*` | Liberty City Stories' own hooks |
| `src/game/vcs_*`, `game/vcs` | The Vice City Stories port's game code: off for LCS, replaced part by part |
| `src` (the rest) | Renderer, platform layer, settings, sound, debugging |
| `tools` | Disc reader, build pipeline, launcher back end, test and analysis scripts |
| `launcher` | The launcher (its own renderer and UI; runs the tools) |
| `docs` | LCS status, the platforms, the runtime's patches; `docs/vcs-reference` for VCS |

## Credits

- **[GTA: Vice City Stories native port](https://github.com/gothamor/gta-vcs-recomp)** by gothamor: this port started
  as a copy of it (the two games share Rockstar Leeds' engine). Its runtime changes, renderer, platform layer,
  settings, launcher and tools are the base of everything here, and its documentation is kept in
  [docs/vcs-reference/](docs/vcs-reference) as the map of what to look for in Liberty City Stories. The code that
  still carries `vcs_` in its name comes from it.
- **[PS2Recomp](https://github.com/ran-j/PS2Recomp)** by ran-j and its contributors: the PS2 static recompiler and
  runtime (vendored and modified in `third_party/PS2Recomp`; the changes are listed in
  [docs/PS2RECOMP_PATCHES.md](docs/PS2RECOMP_PATCHES.md)).

This project is not affiliated with or endorsed by Rockstar Games or Take-Two Interactive.

## License

GPL-3.0 (inherited from PS2Recomp and the Vice City Stories port). Grand Theft Auto and all game content are property
of Rockstar Games / Take-Two Interactive.
