# Raidou PS2 recomp (work in progress)

A native PC build of **Shin Megami Tensei: Devil Summoner - Raidou Kuzunoha vs. the Soulless Army** (PS2, USA,
SLUS-21431), made by statically recompiling the game's code with [PS2Recomp](https://github.com/ran-j/PS2Recomp).

> **No game files are included.** This repo holds only our tools, configuration and notes. Everything game-specific
> is built on your PC from **your own disc image**.

Status: early bring-up. See [NOTES.md](NOTES.md).

## Playing

Run `RaidouLauncher.exe` (after building; see below). It has the play options (4:3 or 16:9, render resolution,
fullscreen, smooth motion, volume, renderer), shows the controls and your saves / logs folders, and can make a desktop
shortcut that starts the game straight away. `PLAY_RAIDOU.bat` still starts the game with the default options.
Saves go to `saves\mc0`; the log is `logs\play_err.txt` (include it with bug reports). Field, battles, menus and
movies run at the full 60 frames per second when the build includes the compiled VU1 code (see "VU1 compiler" in
NOTES.md: generated locally from your own disc with `PS2X_VU1_EMIT=1`).

| PS2 | Keyboard | Game pad (Xbox layout) |
|---|---|---|
| D-pad | Arrow keys or W A S D | D-pad |
| Left / right stick | (none) | Left / right stick |
| Cross / Circle / Square / Triangle | X or Space / C or Esc / Z or Numpad 0 / V or Numpad 1 | A / B / X / Y |
| L1 / R1, L2 / R2 | Q / E, Left Shift / Right Shift | LB / RB, LT / RT |
| L3 / R3 | (none) | Click the left / right stick |
| Start / Select | Enter / Tab | Menu / View |

While a game pad is connected only the pad is read. F11 toggles fullscreen; the window can be resized (the picture
keeps its aspect). The 3D is drawn at a multiple of the PS2's resolution picked from your monitor; the painted
backgrounds and text stay as on the PS2.

Known issues: see "What's missing" in [NOTES.md](NOTES.md).

### Building the launcher

`RaidouLauncher.exe` is a small Win32 program in `launcher/` (no dependencies). From the repo root:

    cmake -S launcher -B build/launcher -G "Visual Studio 18 2026" -A x64
    cmake --build build/launcher --config Release -j 12

The build copies `RaidouLauncher.exe` into the repo root. Its settings live in `launcher.ini` next to it.
`RaidouLauncher.exe --play` starts the game with the saved settings (what the desktop shortcut runs).

## Layout

| Path | What |
|---|---|
| `launcher/` | `RaidouLauncher.exe` source (Win32 + GDI+; its icon is drawn by `tools/make_launcher_icon.py`) |
| `tools/extract_iso.py` | Extracts your disc image into `game/` |
| `config/` | PS2Recomp configuration for SLUS-21431 (function addresses and runtime bindings) |
| `overrides/` | Game-specific runtime overrides (copied into `ps2xRuntime/src/runner`) |
| `patches/` | Our changes to PS2Recomp, as diffs against upstream `e563698` |
| `NOTES.md` | Development log |
| `game/`, `recompiled/`, `build/`, `deps/` | Your game files, generated code, builds, tools: git-ignored, never published |

## Licence

Our own code is GPL-3.0, to match PS2Recomp. The game belongs to its owners; you need your own copy.
