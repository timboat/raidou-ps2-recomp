# Raidou PS2 recomp (work in progress)

A native PC build of **Shin Megami Tensei: Devil Summoner - Raidou Kuzunoha vs. the Soulless Army** (PS2, USA,
SLUS-21431), made by statically recompiling the game's code with [PS2Recomp](https://github.com/ran-j/PS2Recomp).

> **No game files are included.** This repo holds only our tools, configuration and notes. Everything game-specific
> is built on your PC from **your own disc image**.

Status: early bring-up. See [NOTES.md](NOTES.md).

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
