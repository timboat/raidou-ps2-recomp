# Raidou PS2 recomp (work in progress)

A native PC build of **Shin Megami Tensei: Devil Summoner - Raidou Kuzunoha vs. the Soulless Army** (PS2, USA,
SLUS-21431), made by statically recompiling the game's code with [PS2Recomp](https://github.com/ran-j/PS2Recomp).

> **No game files are included.** This repo holds only our tools, configuration and notes. Everything game-specific
> is built on your PC from **your own disc image**.

Status: early bring-up. See [NOTES.md](NOTES.md).

## Playing

Run `PLAY_RAIDOU.bat` (after building). Saves go to `saves\mc0`; the log is `logs\play_err.txt` (include it with
bug reports). Field, battles, menus and movies run at the full 60 frames per second when the build includes the
compiled VU1 code (see "VU1 compiler" in NOTES.md: generated locally from your own disc with `PS2X_VU1_EMIT=1`);
one heavy event scene still drops to 31-45 (the game slows down rather than skipping).

| PS2 | Keyboard |
|---|---|
| D-pad | Arrow keys |
| Left stick | W A S D |
| Cross / Circle / Square / Triangle | X / C / Z / V |
| L1 / R1, L2 / R2 | Q / E, 1 / 3 |
| Start / Select | Enter / Right Shift |
| L3 / R3 | Left Ctrl / Right Ctrl |

A game pad also works (Xbox layout: A = Cross, B = Circle, X = Square, Y = Triangle). F11 toggles fullscreen;
the window can be resized (the picture stays 4:3). The 3D is drawn at a multiple of the PS2's resolution picked
from your monitor (`set PS2X_RES_SCALE=1` before running for the PS2's own, or 2-6 for a fixed one); the painted
backgrounds and text stay as on the PS2.

Known issues: see "What's missing" in [NOTES.md](NOTES.md) (saving untested). `PLAY_RAIDOU.bat` draws with the GPU (OpenGL 3.3)
renderer; `set PS2X_GS=cpu` first to use the software one.

## Layout

| Path | What |
|---|---|
| `tools/extract_iso.py` | Extracts your disc image into `game/` |
| `config/` | PS2Recomp configuration for SLUS-21431 (function addresses and runtime bindings) |
| `overrides/` | Game-specific runtime overrides (copied into `ps2xRuntime/src/runner`) |
| `patches/` | Our changes to PS2Recomp, as diffs against upstream `e563698` |
| `NOTES.md` | Development log |
| `game/`, `recompiled/`, `build/`, `deps/` | Your game files, generated code, builds, tools: git-ignored, never published |

## Licence

Our own code is GPL-3.0, to match PS2Recomp. The game belongs to its owners; you need your own copy.
