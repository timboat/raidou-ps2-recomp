# Raidou PS2 recomp: development notes

Shin Megami Tensei: Devil Summoner - Raidou Kuzunoha vs. the Soulless Army (USA, **SLUS-21431**, disc v1.00, NTSC),
statically recompiled with [PS2Recomp](https://github.com/ran-j/PS2Recomp) (GPL-3.0). Built from the user's own disc
image only; nothing from the game is in this repo.

Power safety on this PC (RTX 4090 + 7950X3D, a failing power supply): builds and the recompiler run with at most 12
jobs / workers, one game copy at a time with vsync or a frame cap, no stress tests.

## 1. Setup (2026-11-23)

- **Disc:** `../Shin Megami Tensei - Devil Summoner - Raidou Kuzunoha vs. the Soulless Army (USA).iso` (3,186,098,176
  bytes). `SYSTEM.CNF`: `BOOT2 = cdrom0:\SLUS_214.31;1`, `VER = 1.00`, `VMODE = NTSC`.
- **Extracted** with `tools/extract_iso.py` (our own ISO9660 reader) into `game/` (git-ignored): 47 files, 3,018 MB.
  - `SLUS_214.31`: the main ELF, 3,624,592 bytes, MIPS-III (R5900), statically linked, stripped.
  - `IRX/`, `SOUNDIRX/`, `USERIRX/`: IOP modules.
  - `DDS3.IMG` + `DDS3.DDT`: the game's data archive and its table.
  - `SMOVIE/`, `SMOVIE2/`: movies.
  - `ZZZ100MB.DAT`, `ZZZ200MB.DAT`: padding.
- **Tooling:** PS2Recomp cloned into `deps/PS2Recomp` (git-ignored), upstream `e563698` (2026-10-23). Tools built
  with Visual Studio 18 2026 (Release, `-j 12`): `build/tools/.../ps2_recomp.exe`, `ps2_analyzer.exe`.
  - Ghidra 12.1.3 (with JDK 21) is on this PC, but stock Ghidra has no R5900 / Emotion Engine processor. The preferred
    Ghidra function-map export (`ps2xRecomp/tools/ghidra/ExportPS2Functions.java`) needs an EE language add-on, so
    the first pass uses PS2Recomp's own analyzer (its documented fallback).

## 2. First recompile (2026-11-23)

- `ps2_analyzer game/SLUS_214.31 config/raidou_analyzer.toml`:
  - 213 Sony library functions matched to runtime handlers (bound by address, e.g. `sceGsResetGraph@0x00377660`);
  - 218 library-like functions without a runtime handler (informational);
  - 263 jump tables; 0 instruction patches.
- Config edits: `output = "recompiled/"`, `output_worker_threads = 12`.
- `ps2_recomp config/raidou_analyzer.toml`:
  - 10,428 functions found; 10,278 recompiled, 150 stubs, 0 skipped, **0 decode failures, 0 errors**;
  - 992 warnings, nearly all "unresolved JR/JALR" (computed jumps: switch tables and function pointers). Their
    targets get "fallback entries", and at run time an unresolved jump goes through `runtime->lookupFunction`;
  - output: 10,441 C++ files (185 MB) + `ps2_recompiled_functions.h`, `ps2_recompiled_stubs.h`,
    `register_functions.cpp` in `recompiled/` (git-ignored).
- Runtime build: the generated files are hard-linked into `deps/PS2Recomp/ps2xRuntime/src/runner` (.cpp) and
  `include` (.h), PS2Recomp's documented way, then `ps2xRuntime` is built as `ps2EntryRunner`.
  `PS2X_ENABLE_FFMPEG=OFF`: the upstream default downloads a third-party prebuilt FFmpeg; without it, MPEG movies
  show stub frames.

## Open / next

- See the boot report at the end of this file once the first run is in.
